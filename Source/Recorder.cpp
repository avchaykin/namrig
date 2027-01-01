#include "Engine.h"

#include <lame.h>

using juce::File;
using juce::String;

RecorderProcessor::RecorderProcessor() : RigProcessor ("recorder", "Recorder", 1, 1, Bypass::none)
{
    addToggle ("trim", "Trim silence", true);
    addParam ("threshold", "Below", "dB", -80, -20, -50);
}

RecorderProcessor::~RecorderProcessor()
{
    stop();
    if (isSaved())
        take.deleteFile();
    if (job != nullptr)
    {
        job->alone = true;
        if (job->done && job->error.isEmpty())
            job->from.deleteFile();
        jobsLeft().push_back (std::move (job));
    }
}

std::vector<std::unique_ptr<RecorderProcessor::Job>>& RecorderProcessor::jobsLeft()
{
    static std::vector<std::unique_ptr<Job>> jobs;
    return jobs;
}

void RecorderProcessor::finishSaving() { jobsLeft().clear(); }

/** A file that tells when it can't be written. */
struct WatchedFile final : public juce::FileOutputStream
{
    WatchedFile (const File& f, std::atomic<bool>& flag) : FileOutputStream (f), failed (flag) {}
    bool write (const void* data, size_t size) override
    {
        const bool ok = FileOutputStream::write (data, size);
        if (! ok)
            failed = true;
        return ok;
    }
    void flush() override
    {
        FileOutputStream::flush();
        if (getStatus().failed())
            failed = true;
    }
    std::atomic<bool>& failed;
};

void RecorderProcessor::prepare (double sampleRate, int)
{
    // A file has one sample rate. The audio is not running now; tick() closes the file.
    if (active.load() != nullptr && sampleRate != takeRate)
    {
        active = nullptr;
        rateChanged = true;
    }
    rate = sampleRate;
}

void RecorderProcessor::render (juce::AudioBuffer<float>& b)
{
    writing = true;             // stop() waits for this before it deletes the writer
    if (auto* w = active.load())
    {
        if (w->write (b.getArrayOfReadPointers(), b.getNumSamples()))
            written += b.getNumSamples();
        else
            lost = true;
    }
    writing = false;
}

bool RecorderProcessor::start (const String& rig)
{
    if (isRecording() || isSaving())
        return false;
    error.clear();
    note.clear();
    if (isSaved())
        take.deleteFile();      // an unsaved one stays in the folder
    take = saved = File();

    started = juce::Time::getCurrentTime();
    const auto name = started.formatted ("%Y-%m-%d %H-%M-%S");
    auto file = folder.getChildFile (name + ".wav");
    for (int i = 2; file.exists() || file.withFileExtension ("mp3").exists(); ++i)
        file = folder.getChildFile (name + " (" + String (i) + ").wav");

    takeRate = rate;
    diskFailed = false;
    std::unique_ptr<juce::OutputStream> stream;
    if (folder.createDirectory())
        if (auto s = std::make_unique<WatchedFile> (file, diskFailed); s->openedOk())
            stream = std::move (s);
    std::unique_ptr<juce::AudioFormatWriter> writer;
    if (stream != nullptr)
        writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                     .withSampleRate (takeRate).withNumChannels (2).withBitsPerSample (32)
                     .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint)
                     .withMetadataValues ({ { juce::WavAudioFormat::riffInfoComment, rig } }));
    if (writer == nullptr)
    {
        error = "Can't write to " + folder.getFullPathName();
        return false;
    }

    take = file;
    rigAtStart = description = rig;
    written = 0;
    lost = rateChanged = false;
    disk.startThread();
    threaded = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (writer.release(), disk, 1 << 18);
    threaded->setFlushInterval ((int) takeRate * 2);        // keeps the file readable after a crash
    active = threaded.get();
    return true;
}

void RecorderProcessor::stop (const String& rig)
{
    if (! isRecording())
        return;
    active = nullptr;
    while (writing)
        juce::Thread::yield();
    threaded.reset();           // writes what is left
    disk.stopThread (2000);

    if (rig.isNotEmpty() && rig != rigAtStart)
        description = rigAtStart + "\n\nChanged while recording. At the end:\n" + rig;
    if (diskFailed)
    {
        // Only what really is in the file counts.
        std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (take), true));
        written = reader != nullptr ? juce::jmin (written.load(), (juce::int64) reader->lengthInSamples) : 0;
        error = "Stopped: can't write to the disk. Is it full?";
    }
    else if (lost)
        error = "Some sound is missing: the disk was too slow";
    if (written == 0)
    {
        take.deleteFile();
        take = File();
        if (! diskFailed)
            error = "Nothing recorded: no audio is running";
    }
}

double RecorderProcessor::seconds() const { return (double) written.load() / takeRate; }

void RecorderProcessor::discard()
{
    if (! hasTake() || isSaving())
        return;
    if (isSaved())
        take.deleteFile();      // the MP3 stays
    else if (! take.moveToTrash())
    {
        error = "Can't delete " + take.getFileName();
        return;
    }
    take = saved = File();
    error.clear();
    note.clear();
}

RecorderProcessor::Take RecorderProcessor::unsavedTake() const
{
    if (! hasTake() || isSaved() || isSaving())
        return {};
    return { take, started, description, written, takeRate };
}

void RecorderProcessor::setTake (const Take& t)
{
    if (isRecording() || isSaving() || ! t.file.existsAsFile())
        return;
    take = t.file;
    saved = File();
    started = t.started;
    rigAtStart = description = t.description;
    written = t.length;
    takeRate = t.rate;
}

void RecorderProcessor::save()
{
    if (! hasTake() || isSaving())
        return;
    error.clear();
    note.clear();
    saved = File();             // the WAV is needed again until this is done

    job = std::make_unique<Job>();
    job->from = take;
    job->to = take.withFileExtension ("mp3");
    const bool trim = param ("trim")->on();
    const auto threshold = juce::Decibels::decibelsToGain (param ("threshold")->get());
    const Mp3Info tags { take.getFileNameWithoutExtension(), description, started };
    job->thread = std::thread ([j = job.get(), trim, threshold, tags]
    {
        {
            std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (j->from), true));
            if (reader == nullptr)
                j->error = "Can't read " + j->from.getFileName();
            else
            {
                juce::Range<juce::int64> part (0, reader->lengthInSamples);
                if (trim)
                {
                    if (const auto loud = withoutSilence (*reader, threshold); ! loud.isEmpty())
                        part = loud;
                    else
                        j->note = "only silence, so not trimmed";
                }
                j->error = writeMp3 (*reader, part.getStart(), part.getEnd(), j->to, tags, [j] (float p) { j->progress = p; return true; });
            }
        }
        j->done = true;
        if (j->alone && j->error.isEmpty())
            j->from.deleteFile();
    });
}

bool RecorderProcessor::tick()
{
    bool changed = false;
    std::erase_if (jobsLeft(), [] (auto& j) { return j->done.load(); });
    if (diskFailed && isRecording())
    {
        stop();
        changed = true;
    }
    if (rateChanged.exchange (false))
    {
        stop();
        note = "stopped: the sample rate changed";
        changed = true;
    }
    if (job != nullptr && job->done)
    {
        error = job->error;
        note = job->note;
        if (error.isEmpty())
            saved = job->to;
        job.reset();
        changed = true;
    }
    return changed;
}

String RecorderProcessor::status() const
{
    const auto length = [this]
    {
        const auto s = (int) seconds();
        return String (s / 60).paddedLeft ('0', 2) + ":" + String (s % 60).paddedLeft ('0', 2);
    };
    if (isRecording())
        return "recording " + length();
    if (isSaving())
        return "saving " + String (juce::roundToInt (job->progress * 100)) + "%";
    if (note.isNotEmpty())
        return note;
    if (isSaved())
        return "saved " + saved.getFileName();
    return hasTake() ? "take of " + length() + ", not saved as mp3" : "ready";
}

//==============================================================================
juce::Range<juce::int64> withoutSilence (juce::AudioFormatReader& reader, float threshold)
{
    constexpr int size = 65536;
    juce::AudioBuffer<float> b (2, size);
    juce::int64 first = -1, last = -1;
    for (juce::int64 at = 0; at < reader.lengthInSamples; at += size)
    {
        const auto n = (int) juce::jmin ((juce::int64) size, reader.lengthInSamples - at);
        reader.read (&b, 0, n, at, true, true);
        if (b.getMagnitude (0, n) <= threshold)
            continue;
        for (int i = 0; i < n; ++i)
            if (std::abs (b.getSample (0, i)) > threshold || std::abs (b.getSample (1, i)) > threshold)
            {
                first = first < 0 ? at + i : first;
                last = at + i;
            }
    }
    if (first < 0)
        return {};
    // The very start of a note and its fading end are softer than the threshold.
    return { juce::jmax ((juce::int64) 0, first - (juce::int64) (reader.sampleRate * 0.05)),
             juce::jmin (reader.lengthInSamples, last + 1 + (juce::int64) (reader.sampleRate * 0.3)) };
}

/** An ID3 tag, version 2.3: every player can read that one. */
static juce::MemoryBlock id3Tag (const Mp3Info& info)
{
    juce::MemoryOutputStream frames;
    const auto utf16 = [] (juce::MemoryOutputStream& out, const String& s)
    {
        out.writeByte ((char) 0xff);
        out.writeByte ((char) 0xfe);
        const auto text = s.toUTF16();
        for (const auto* c = text.getAddress(); *c != 0; ++c)
            out.writeShort ((short) *c);        // little endian
    };
    const auto frame = [&frames] (const char* id, const juce::MemoryOutputStream& content)
    {
        frames.write (id, 4);
        frames.writeIntBigEndian ((int) content.getDataSize());
        frames.writeShort (0);
        frames.write (content.getData(), content.getDataSize());
    };
    const auto text = [&] (const char* id, const String& s)
    {
        juce::MemoryOutputStream content;
        content.writeByte (1);                  // UTF-16
        utf16 (content, s);
        frame (id, content);
    };
    text ("TIT2", info.title);
    text ("TYER", info.time.formatted ("%Y"));
    text ("TDAT", info.time.formatted ("%d%m"));
    text ("TIME", info.time.formatted ("%H%M"));
    text ("TENC", "NamRig");

    juce::MemoryOutputStream comment;
    comment.writeByte (1);
    comment.write ("eng", 3);
    utf16 (comment, {});
    comment.writeShort (0);
    utf16 (comment, info.comment);
    frame ("COMM", comment);

    juce::MemoryOutputStream tag;
    const auto size = (juce::uint32) frames.getDataSize();
    tag.write ("ID3\3\0\0", 6);
    for (int shift = 21; shift >= 0; shift -= 7)        // seven bits in each byte
        tag.writeByte ((char) ((size >> shift) & 127));
    tag.write (frames.getData(), frames.getDataSize());
    return tag.getMemoryBlock();
}

String writeMp3 (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 end, const File& file, const Mp3Info& info,
                 const std::function<bool (float)>& progress)
{
    constexpr int size = 1152 * 16;
    juce::AudioBuffer<float> b (2, size);

    // Recordings can be louder than an MP3 allows: then all of it becomes softer.
    float peak = 0;
    for (auto at = start; at < end; at += size)
    {
        const auto n = (int) juce::jmin ((juce::int64) size, end - at);
        reader.read (&b, 0, n, at, true, true);
        peak = juce::jmax (peak, b.getMagnitude (0, n));
    }
    const auto gain = peak > 0.98f ? 0.98f / peak : 1.0f;

    std::unique_ptr<lame_global_flags, decltype (&lame_close)> lame (lame_init(), lame_close);
    if (lame == nullptr)
        return "Can't make an MP3: not enough memory";
    const auto rate = juce::roundToInt (reader.sampleRate);
    lame_set_num_channels (lame.get(), 2);
    lame_set_in_samplerate (lame.get(), rate);
    lame_set_out_samplerate (lame.get(), rate % 11025 == 0 ? 44100 : 48000);
    lame_set_brate (lame.get(), 256);
    lame_set_quality (lame.get(), 2);
    lame_set_write_id3tag_automatic (lame.get(), 0);
    if (lame_init_params (lame.get()) < 0)
        return "Can't make an MP3 with " + String (rate) + " Hz";

    juce::TemporaryFile temporary (file);
    {
        juce::FileOutputStream out (temporary.getFile());
        if (! out.openedOk())
            return "Can't write to " + file.getParentDirectory().getFullPathName();
        const auto tag = id3Tag (info);
        out.write (tag.getData(), tag.getSize());

        std::vector<unsigned char> mp3 (1 << 18);      // enough for the lowest sample rates, which become longer
        for (auto at = start; at < end; at += size)
        {
            const auto n = (int) juce::jmin ((juce::int64) size, end - at);
            reader.read (&b, 0, n, at, true, true);
            b.applyGain (0, n, gain);
            const auto bytes = lame_encode_buffer_ieee_float (lame.get(), b.getReadPointer (0), b.getReadPointer (1), n, mp3.data(), (int) mp3.size());
            if (bytes < 0)
                return "Can't make an MP3: error " + String (bytes);
            out.write (mp3.data(), (size_t) bytes);
            if (progress && ! progress ((float) (at + n - start) / (float) (end - start)))
                return "Not saved as MP3";
        }
        if (const auto bytes = lame_encode_flush (lame.get(), mp3.data(), (int) mp3.size()); bytes > 0)
            out.write (mp3.data(), (size_t) bytes);

        // The first frame tells players the exact length. It's known only now.
        if (const auto bytes = lame_get_lametag_frame (lame.get(), mp3.data(), mp3.size()); bytes > 0 && bytes <= mp3.size())
        {
            out.setPosition ((juce::int64) tag.getSize());
            out.write (mp3.data(), bytes);
        }
        out.flush();
        if (out.getStatus().failed())
            return "Can't write " + file.getFileName() + ": " + out.getStatus().getErrorMessage();
    }
    return temporary.overwriteTargetFileWithTemporary() ? String() : "Can't write " + file.getFullPathName();
}

//==============================================================================
static String describeBlock (const Engine& e, NodeID id)
{
    auto* p = e.get (id);
    auto name = p->title;
    juce::StringArray settings;
    const auto channel = [] (int n) { return n < 0 ? String ("none") : String (n + 1); };

    if (auto* in = dynamic_cast<InputProcessor*> (p))
        settings.add (in->left == in->right ? "channel " + channel (in->left) : "channels " + channel (in->left) + " and " + channel (in->right));
    else if (auto* nam = dynamic_cast<NamProcessor*> (p))
        name << " \"" << (nam->getFile() == File() ? String ("empty") : nam->getFile().getFileNameWithoutExtension()) << "\"";
    else if (auto* cab = dynamic_cast<CabProcessor*> (p))
        name << " \"" << (cab->file == File() ? String ("empty") : cab->file.getFileNameWithoutExtension()) << "\"";
    else if (auto* plugin = dynamic_cast<PluginProcessor*> (p))
    {
        const auto& d = plugin->description;
        name = d.name + " (" + d.manufacturerName + ", " + (d.pluginFormatName == "AudioUnit" ? String ("AU") : d.pluginFormatName) + ")";
        if (auto* instance = plugin->getInstance())
        {
            // Only what was changed: some plugins have thousands of parameters.
            int more = 0;
            for (auto* q : instance->getParameters())
                if (std::abs (q->getValue() - q->getDefaultValue()) > 0.0005f)
                {
                    if (settings.size() < 200)
                        settings.add (q->getName (40) + " " + (q->getCurrentValueAsText() + " " + q->getLabel()).trim());
                    else
                        ++more;
                }
            if (more > 0)
                settings.add ("and " + String (more) + " more");
            if (settings.isEmpty())
                settings.add ("default settings");
        }
        else
            settings.add ("not loaded");
    }

    for (auto& q : p->params)
        if (p->kind != "recorder")
            settings.add (q->name + " " + (q->toggle ? String (q->on() ? "on" : "off") : q->text()));
    if (p->isOff())
        name << " (off)";
    return name + (settings.isEmpty() ? String() : ": " + settings.joinIntoString (", "));
}

String describeRig (const Engine& e, NodeID last)
{
    // Each block after everything that leads to it.
    std::vector<NodeID> order;
    const auto feeding = [&e] (NodeID id)
    {
        std::vector<Cable> into;
        const auto* chooser = dynamic_cast<const SwitchProcessor*> (e.get (id));
        for (auto& c : e.getCables())
            if (c.dst == id && (chooser == nullptr || ! chooser->choosesInput || c.dstPort == chooser->position()))
                into.push_back (c);
        std::stable_sort (into.begin(), into.end(), [] (auto& a, auto& b) { return a.dstPort < b.dstPort; });
        return into;
    };
    const std::function<void (NodeID)> visit = [&] (NodeID id)
    {
        if (std::find (order.begin(), order.end(), id) != order.end())
            return;
        for (auto& c : feeding (id))
            visit (c.src);
        order.push_back (id);
    };
    visit (last);

    juce::StringArray lines;
    const auto document = File::isAbsolutePath (e.document) ? File (e.document).getFileNameWithoutExtension() : String();
    lines.add ("Recorded with NamRig" + (document.isEmpty() ? String() : ", rig \"" + document + "\"") + ", " + String (juce::roundToInt (e.bpm.load())) + " bpm");

    const auto numberOf = [&order] (NodeID id) { return String ((int) (std::find (order.begin(), order.end(), id) - order.begin()) + 1); };
    for (size_t i = 0; i < order.size(); ++i)
    {
        const auto id = order[i];
        auto line = numberOf (id) + ". " + describeBlock (e, id);
        juce::StringArray from;
        bool simple = true;     // just the block before, and there is only one way out of it
        for (auto& c : feeding (id))
        {
            const auto* source = e.get (c.src);
            simple = simple && i > 0 && c.src == order[i - 1] && source->numOutPorts == 1;
            from.add (numberOf (c.src) + (source->kind == "split" ? String (c.srcPort == 0 ? " A" : " B") : String()));
        }
        if (! from.isEmpty() && ! (simple && from.size() == 1))
            line << " [from " << from.joinIntoString (" and ") << "]";
        if (id != last)
            lines.add (line);
        int n = 0;
        for (auto pedal : e.getPedals (id))
            lines.add ("   " + numberOf (id) + "." + String (++n) + " " + describeBlock (e, pedal));
    }
    return lines.joinIntoString ("\n");
}
