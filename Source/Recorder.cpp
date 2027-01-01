#include "Engine.h"

#include <lame.h>

#include <map>
#include <set>

using juce::File;
using juce::String;

RecorderProcessor::RecorderProcessor() : RigProcessor ("recorder", "Recorder", 1, 1, Bypass::none)
{
    addToggle ("trim", "Trim silence", true);
    addParam ("threshold", "Below", "dB", -80, -20, -50);
}

//==============================================================================
/** All that exist, also those of recorders. Message thread only. */
static std::vector<Mp3Job*>& allJobs()
{
    static std::vector<Mp3Job*> jobs;
    return jobs;
}

Mp3Job::~Mp3Job()
{
    if (thread.joinable())
        thread.join();
    std::erase (allJobs(), this);
}

void Mp3Job::leave (int attempts)
{
    if (error.isNotEmpty() || after == keep || left.exchange (true))
        return;
    for (; attempts > 0; --attempts)
    {
        if (RecorderProcessor::toTrash (from))
            return;
        if (attempts > 1)
            juce::Thread::sleep (300);
    }
    warning = "Can't move " + from.getFileName() + " to the trash. Is it open in another program?";
}

std::unique_ptr<Mp3Job> Mp3Job::start (const File& from, bool trim, float threshold, const Mp3Info& tags, After after)
{
    auto job = std::make_unique<Mp3Job>();
    job->from = from;
    job->to = from.withFileExtension ("mp3");
    job->after = after;
    job->thread = std::thread ([j = job.get(), trim, threshold, tags]
    {
        {
            std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (j->from), true));
            if (reader == nullptr)
                j->error = "Can't read " + j->from.getFileName();
            else
            {
                auto info = tags;
                if (info.comment.isEmpty())
                    info.comment = reader->metadataValues[juce::WavAudioFormat::riffInfoComment];
                juce::Range<juce::int64> part (0, reader->lengthInSamples);
                if (trim)
                {
                    if (const auto loud = withoutSilence (*reader, threshold); ! loud.isEmpty())
                        part = loud;
                    else
                        j->note = "only silence, so not trimmed";
                }
                j->error = writeMp3 (*reader, part.getStart(), part.getEnd(), j->to, info, [j] (float p) { j->progress = p; return true; });
            }
        }
        j->leave (5);
        j->done = true;
    });
    allJobs().push_back (job.get());
    return job;
}

/** Jobs without a recorder: of blocks that were removed, and from the list. */
static std::vector<std::unique_ptr<Mp3Job>>& looseJobs()
{
    static std::vector<std::unique_ptr<Mp3Job>> jobs;
    return jobs;
}

RecorderProcessor::~RecorderProcessor()
{
    stop();
    if (isSaved() && take.existsAsFile())
        toTrash (take);
    if (job != nullptr)
    {
        job->after = Mp3Job::trash;
        if (job->done)
            job->leave (1);
        looseJobs().push_back (std::move (job));
    }
}

void RecorderProcessor::finishSaving() { looseJobs().clear(); }

//==============================================================================
namespace recordings
{
    static std::vector<Item> items;
    static std::set<File> busy;
    static juce::Time folderTime;
    static File lastFolder;
    static int count = 0;
    static String message;

    const std::vector<Item>& latest() { return items; }
    int generation() { return count; }
    String takeMessage() { return std::exchange (message, String()); }

    void setBusy (const File& f, bool is)
    {
        is ? (void) busy.insert (f) : (void) busy.erase (f);
        refresh (true);
    }

    /** NamRig names its files after the time: "2027-01-01 18-30-05 loop 1" */
    static juce::Time timeOf (const String& name)
    {
        const auto digits = name.substring (0, 19);
        const String pattern ("0000-00-00 00-00-00");
        for (int i = 0; i < pattern.length(); ++i)
            if (pattern[i] == '0' ? ! juce::CharacterFunctions::isDigit (digits[i]) : digits[i] != pattern[i])
                return {};
        const auto n = [&digits] (int at, int length) { return digits.substring (at, at + length).getIntValue(); };
        return juce::Time (n (0, 4), juce::jlimit (1, 12, n (5, 2)) - 1, juce::jlimit (1, 31, n (8, 2)), n (11, 2) % 24, n (14, 2) % 60, n (17, 2) % 60);
    }

    static double lengthOf (const File& f, bool isMp3)
    {
        if (isMp3)
            return (double) f.getSize() * 8 / 256000;       // exact enough
        const std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (f), true));
        return reader != nullptr && reader->sampleRate > 0 ? (double) reader->lengthInSamples / reader->sampleRate : 0;
    }

    void refresh (bool now)
    {
        for (auto& j : looseJobs())
            if (j->done && (j->error.isNotEmpty() || j->warning.isNotEmpty()))
                message = j->error.isNotEmpty() ? j->error : j->warning;
        now = std::erase_if (looseJobs(), [] (auto& j) { return j->done.load(); }) > 0 || now;

        const auto& folder = RecorderProcessor::folder;
        const auto changed = folder.getLastModificationTime();
        // Times have whole seconds, so look again for a moment after a change.
        if (! now && folder == lastFolder && changed == folderTime && juce::Time::getCurrentTime() - changed > juce::RelativeTime (3))
            return;
        folderTime = changed;
        lastFolder = folder;

        std::map<String, File> names;       // by name, which begins with the time
        for (auto& f : folder.findChildFiles (File::findFiles, false, "*.wav;*.mp3"))
            if (const auto name = f.getFileNameWithoutExtension(); timeOf (name) != juce::Time() && busy.count (f) == 0)
                if (auto& known = names[name]; known == File() || f.hasFileExtension ("mp3"))
                    known = f;

        std::vector<Item> next;
        for (auto i = names.rbegin(); i != names.rend() && (int) next.size() < shown; ++i)
        {
            Item item;
            item.file = i->second;
            item.isMp3 = item.file.hasFileExtension ("mp3");
            item.name = i->first.substring (5, 11) + i->first.substring (11, 19).replaceCharacter ('-', ':') + i->first.substring (19);
            const auto old = std::find_if (items.begin(), items.end(), [&] (auto& o) { return o.file == item.file; });
            item.size = item.file.getSize();
            item.changed = item.file.getLastModificationTime();
            item.seconds = old != items.end() && old->seconds > 0 && old->size == item.size && old->changed == item.changed ? old->seconds : lengthOf (item.file, item.isMp3);
            next.push_back (item);
        }
        const auto same = [] (const Item& a, const Item& b) { return a.file == b.file && a.size == b.size && juce::approximatelyEqual (a.seconds, b.seconds); };
        if (! std::equal (next.begin(), next.end(), items.begin(), items.end(), same))
        {
            items = std::move (next);
            ++count;
        }
    }

    void convert (const File& wav, bool trim, float threshold)
    {
        if (progress (wav) >= 0 || ! wav.existsAsFile())
            return;
        const auto name = wav.getFileNameWithoutExtension();
        looseJobs().push_back (Mp3Job::start (wav, trim, threshold, { name, {}, timeOf (name) }, Mp3Job::trash));
    }

    float progress (const File& f)
    {
        for (auto* j : allJobs())
            if (j->from == f && ! j->done)
                return j->progress;
        return -1;
    }
}

/** Adds a second description, which replaces the one from the start of the recording. */
static void addDescription (const File& wav, const String& text)
{
    juce::MemoryOutputStream chunk;
    const auto length = (int) text.getNumBytesAsUTF8() + 1;
    chunk.write ("LIST", 4);
    chunk.writeInt (4 + 2 * (8 + length + length % 2));
    chunk.write ("INFO", 4);
    for (auto* id : { juce::WavAudioFormat::riffInfoComment, juce::WavAudioFormat::riffInfoComment2 })     // of JUCE, and of everyone else
    {
        chunk.write (id, 4);
        chunk.writeInt (length);
        chunk.write (text.toRawUTF8(), (size_t) length);
        if (length % 2 != 0)
            chunk.writeByte (0);
    }

    const auto end = wav.getSize();
    int size = 0;
    {
        juce::FileInputStream in (wav);
        char id[4] {};
        if (! in.openedOk() || in.read (id, 4) != 4 || std::memcmp (id, "RIFF", 4) != 0)
            return;             // larger than 4 GB: the first description stays
        size = in.readInt();
    }
    if (end % 2 != 0 || (juce::int64) (juce::uint32) size + 8 != end || end + (juce::int64) chunk.getDataSize() > 0xffffffffLL)
        return;
    juce::FileOutputStream out (wav);
    if (out.openedOk() && out.setPosition (end) && out.write (chunk.getData(), chunk.getDataSize()) && out.setPosition (4))
        out.writeInt (size + (int) chunk.getDataSize());
}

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
    if (isSaved() && take.existsAsFile())
        toTrash (take);         // an unsaved one stays in the folder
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
                     .withMetadataValues ({ { juce::WavAudioFormat::riffInfoComment, rig }, { juce::WavAudioFormat::riffInfoComment2, rig } }));
    if (writer == nullptr)
    {
        error = "Can't write to " + folder.getFullPathName();
        return false;
    }

    take = file;
    recordings::setBusy (file, true);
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
    {
        description = rigAtStart + "\n\nChanged while recording. At the end:\n" + rig;
        if (! diskFailed)
            addDescription (take, description);
    }
    if (diskFailed)
    {
        // Only what really is in the file counts.
        std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (take), true));
        written = reader != nullptr ? juce::jmin (written.load(), (juce::int64) reader->lengthInSamples) : 0;
        error = "Stopped: can't write to the disk. Is it full?";
    }
    else if (lost)
        error = "Some sound is missing: the disk was too slow";
    const auto file = take;
    if (written == 0)
    {
        take.deleteFile();
        take = File();
        if (! diskFailed)
            error = "Nothing recorded: no audio is running";
    }
    recordings::setBusy (file, false);
}

double RecorderProcessor::seconds() const { return (double) written.load() / takeRate; }

void RecorderProcessor::discard()
{
    if (! hasTake() || isSaving())
        return;
    if (! toTrash (take))       // the MP3 stays
    {
        error = "Can't delete " + take.getFileName();
        return;
    }
    take = saved = File();
    error.clear();
    note.clear();
    recordings::refresh (true);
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

    job = Mp3Job::start (take, param ("trim")->on(), juce::Decibels::decibelsToGain (param ("threshold")->get()),
                         { take.getFileNameWithoutExtension(), description, started }, Mp3Job::keep);
}

bool RecorderProcessor::tick()
{
    bool changed = false;
    if (listSeen != recordings::generation() && ! isRecording() && ! isSaving())
    {
        listSeen = recordings::generation();
        if (take != File() && ! take.existsAsFile())      // converted by another recorder, or deleted elsewhere
        {
            take = saved = File();
            note.clear();
            changed = true;
        }
    }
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
        recordings::refresh (true);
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
        return "saving " + String (juce::roundToInt (juce::jmax (0.0f, recordings::progress (take)) * 100)) + "%";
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

    juce::TemporaryFile temporary (file, file.withFileExtension ("mp3.part"));     // not in the list of recordings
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
    else if (auto* keys = dynamic_cast<MidiInputProcessor*> (p))
        settings.add (keys->getDevice().isEmpty() ? String ("all devices") : keys->getDevice());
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
