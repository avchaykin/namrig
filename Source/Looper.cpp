#include "Looper.h"

#include <optional>

using juce::int64;
using juce::String;

//==============================================================================
int MidiFeed::keyOf (const juce::MidiMessage& m)
{
    const auto key = [&m] (int type, int number) { return type << 16 | m.getChannel() << 8 | number; };
    if (m.isNoteOn())                                           return key (1, m.getNoteNumber());
    if (m.isController() && m.getControllerValue() >= 64)       return key (2, m.getControllerNumber());
    if (m.isProgramChange())                                    return key (3, m.getProgramChangeNumber());
    return -1;
}

String MidiFeed::nameOf (int key)
{
    if (key < 0)
        return {};
    const auto type = key >> 16, channel = (key >> 8) & 255;
    return (type == 1 ? "note" : type == 2 ? "cc" : "pc") + String (key & 255) + (channel > 1 ? "/" + String (channel) : String());
}

void MidiFeed::add (int key)
{
    const juce::ScopedLock sl (writers);
    const auto at = count.load (std::memory_order_relaxed);
    keys[at % size].store (key, std::memory_order_relaxed);
    count.store (at + 1, std::memory_order_release);
}

//==============================================================================
/** A piece of a loop. The message thread adds pieces before the audio thread needs them. */
struct Chunk
{
    static constexpr int bits = 16, size = 1 << bits, peakBits = 10;
    float samples[2][size] {};
    std::array<std::atomic<float>, (size >> peakBits)> peaks {};
};

struct LooperProcessor::Track
{
    static constexpr int maxChunks = 900;       // five minutes at 192 kHz
    std::array<std::atomic<Chunk*>, maxChunks> chunks {};
    std::atomic<int> numChunks { 0 };
    ~Track() { for (auto& c : chunks) delete c.load(); }

    Chunk& chunk (int64 at) const { return *chunks[(size_t) (at >> Chunk::bits)].load (std::memory_order_relaxed); }
    float& sample (int side, int64 at) const { return chunk (at).samples[side][at & (Chunk::size - 1)]; }
    void grow (int wanted)
    {
        for (auto n = numChunks.load(); n < juce::jmin (wanted, maxChunks); ++n)
        {
            chunks[(size_t) n] = new Chunk();
            numChunks.store (n + 1, std::memory_order_release);
        }
    }

    /** Of an empty track that the audio thread doesn't use. */
    void shrink (int wanted)
    {
        for (auto n = numChunks.load(); n > wanted; --n)
        {
            numChunks = n - 1;
            delete chunks[(size_t) n - 1].exchange (nullptr);
        }
    }

    //=== Audio thread =========================================================
    /** One pass of the writer over the input. All times are those of the player's ears. */
    struct Session
    {
        bool dubs = false, replaces = false, open = true;
        int64 from = 0, to = 0, head = 0, base = 0;     // base: where the loop begins
        int64 last = 0, end = 0;        // of a new track: what was played, and its length with the silence behind it
        bool counted = false;           // it begins after some bars of clicks
        int latency = 0;
        int fadeIn = 0, fadeOut = 0;
    };
    std::array<Session, 4> sessions;
    int numSessions = 0;
    void dropSession() { for (int i = 1; i < numSessions; ++i) sessions[(size_t) i - 1] = sessions[(size_t) i]; --numSessions; }

    int channel = 0, order = 0;         // tracks with a higher order are below
    int moveTo = -1;                    // another channel, when it has faded out
    bool whole = false;                 // it began with a click, so it will be whole beats long
    int64 stop = -1;                    // where the recording will end, if that isn't simply now
    int64 loop = 0;                     // while it is recorded: what its length will be a multiple of, or 0
    int64 start = 0, length = 0, playFrom = 0;
    int64 sinceBar = 0;                 // how far behind a beginning of the bars that were heard then it starts
    int64 barsBegin() const { return (length > 0 ? start : sessions[0].from) - sinceBar; }
    bool playing = false, clearing = false;
    float gain = 0;
    std::array<std::array<float, 2048>, 2> before {};       // the sound just before the loop, for its seam
    bool hasBefore = false;

    bool isOpen() const { return numSessions > 0 && sessions[(size_t) numSessions - 1].open; }
    bool isNew() const  { return numSessions > 0 && ! sessions[0].dubs; }       // not written completely yet
    bool isUsed() const { return length > 0 || numSessions > 0; }
    bool isLoop() const { return length > 0 && ! clearing && moveTo < 0; }
    int64 recorded() const { return juce::jmax ((int64) 0, sessions[0].head - sessions[0].from); }

    /** Fills the rest of a new track with silence, as far as there is memory. True if it is done. */
    bool silence (int64 most)
    {
        auto& s = sessions[0];
        while (s.head < s.end)
        {
            const auto at = s.head - s.from;
            const auto count = juce::jmin ((int64) Chunk::size - (at & (Chunk::size - 1)), s.end - s.head, most);
            if (count <= 0 || (at >> Chunk::bits) >= numChunks.load (std::memory_order_acquire))
                return false;
            auto& c = chunk (at);
            const auto first = (int) (at & (Chunk::size - 1));
            for (auto& side : c.samples)
                std::fill_n (side + first, (size_t) count, 0.0f);
            for (auto i = (first + (1 << Chunk::peakBits) - 1) >> Chunk::peakBits; i <= (first + (int) count - 1) >> Chunk::peakBits; ++i)
                c.peaks[(size_t) i].store (0, std::memory_order_relaxed);
            s.head += count;
            most -= count;
        }
        return true;
    }
    /** The end leads into what came before the start. */
    void closeSeam (int fade)
    {
        for (int i = 0; i < fade && length >= fade; ++i)
            for (int side = 0; side < 2; ++side)
            {
                const auto x = (float) i / (float) fade;
                auto& v = sample (side, length - fade + i);
                v += (before[(size_t) side][(size_t) i] - v) * x;
            }
        ++version;
    }

    void reset()
    {
        numSessions = 0;
        length = 0;
        moveTo = -1;
        playing = clearing = false;
        gain = 0;
        beats = 0;
        ++version;
        savedVersion = version.load();      // nothing to lose
        wanted = 0;
        use = idle;
    }

    /** The message thread fills a few empty tracks with memory. The audio thread takes one of
        these for each recording, and gives it back when it is cleared. */
    enum Use { idle, ready, used };
    std::atomic<int> use { idle };
    std::atomic<int64> wanted { 0 };        // the length it needs memory for

    //=== For the display ======================================================
    std::atomic<State> state { State::empty };
    std::atomic<int> shownChannel { 0 }, shownOrder { 0 };
    std::atomic<int64> shownLength { 0 }, shownFilled { 0 }, shownBox { 0 }, shownOffset { 0 }, shownPosition { 0 }, shownBar { 0 }, shownStop { -1 }, shownStripe { 0 }, shownPhase { 0 }, shownWait { 0 };
    std::atomic<bool> shownCuts { false };
    std::atomic<int> beats { 0 }, version { 0 }, savedVersion { 0 };
    std::atomic<bool> busy { false };       // the writer is at work, maybe until the next beat
};

struct LooperProcessor::Loops
{
    std::array<Track, maxTracks> track;
    int orders = 0;             // given to tracks so far
    double rate = 0;
    int64 time = 0;             // of the output; what is heard now was played `latency` ago
    int64 origin = 0;           // a beat, and the first of a bar
    std::atomic<int64> beat { 24000 };      // whole samples, so that loops never drift apart
};

static int64 wrap (int64 v, int64 length)
{
    const auto r = v % length;
    return r < 0 ? r + length : r;
}

//==============================================================================
LooperProcessor::LooperProcessor (int n)
    : RigProcessor (n == maxChannels ? String ("looper") : "looper" + String (n), "Looper " + String (n) + "ch", n, n + 1, Bypass::none),
      channels (n), clickPort (n), loops (std::make_shared<Loops>())
{
    for (auto& k : keys)
        k = -1;
    for (int i = 0; i < channels; ++i)
    {
        const String number (i + 1);
        addParam ("level" + number, "Level " + number, "dB", -60, 12, 0, -6);
        modes[(size_t) i] = &addChoice ("mode" + number, "Mode " + number, { "overdub", "overwrite", "overtrack" }, 0);
    }
    snap = &addChoice ("snap", "Snap", { "off", "to beats", "to bars" }, 0);
    live = &addChoice ("live", "Live input", channels == 1 ? juce::StringArray { "off", "on" }
                                                         : juce::StringArray { "off", "through the selected channel", "each through its channel" }, 1);
    start = &addChoice ("start", "Recording starts", { "at once", "after 1 bar of clicks", "after 2 bars of clicks", "after 4 bars of clicks" }, 0);
    click = &addParam ("click", "Click level", "dB", -60, 0, -12, -20);
    clickStarts = &addChoice ("clicks", "Click starts", { "from first rec", "always" }, 0);
    clicking = &addToggle ("clicking", "Click", false);
}

void LooperProcessor::setKey (int action, int key)
{
    keysKnown = true;
    for (auto& k : keys)        // one pedal does one thing
        if (key >= 0 && k == key)
            k = -1;
    keys[(size_t) action] = key;
}

void LooperProcessor::switchClick()
{
    const bool on = ! clicking->on();
    clicking->value = on ? 1.0f : 0.0f;
    if (on && click->get() <= click->min)
        click->value = click->def;
}

void LooperProcessor::writeState (juce::ValueTree& t, bool heavy)
{
    keysKnown = true;       // from now on, this block only gets its own states back
    RigProcessor::writeState (t, heavy);
    juce::StringArray all;
    bool any = false;
    for (auto& k : keys)
    {
        all.add (String (k.load()));
        any = any || k >= 0;
    }
    if (any)
        t.setProperty ("midi", all.joinIntoString (" "), nullptr);
    t.setProperty ("channel", selected.load(), nullptr);
}

void LooperProcessor::readState (const juce::ValueTree& t)
{
    RigProcessor::readState (t);
    if (! t.hasProperty ("p_clicks"))       // before there was a choice, the level decided
    {
        clicking->value = click->get() > click->min ? 1.0f : 0.0f;
        clickStarts->value = clicking->value.load();
        if (click->get() <= click->min)
            click->value = click->def;
    }
    else if (! t.hasProperty ("p_clicking"))        // for a while there was one choice: off, from first rec, always
    {
        const auto old = (float) t["p_clicks"];
        clicking->value = old > 0.5f ? 1.0f : 0.0f;
        clickStarts->value = old > 1.5f ? 1.0f : 0.0f;
    }
    if (! t.hasProperty ("p_live") && t.hasProperty ("p_thru"))      // before channels could be selected
        live->value = (float) ((float) t["p_thru"] > 0.5f ? Live::all : Live::off);
    if (std::exchange (keysKnown, true))
        return;             // undo doesn't touch the pedals: choosing one is not a step of its own
    selected = juce::jlimit (0, channels - 1, (int) t["channel"]);
    const auto all = juce::StringArray::fromTokens (t["midi"].toString(), " ", {});
    for (int i = 0; i < numActions; ++i)
        keys[(size_t) i] = i < all.size() ? juce::jlimit (-1, 0x3ffff, all[i].getIntValue()) : -1;
}

void LooperProcessor::setConnected (int ins, int outs)
{
    connectedIns = ins;
    connectedOuts = outs;
}

bool LooperProcessor::tick()
{
    bool changed = false;
    if (const int action = learning; action >= 0)
    {
        int key = -1;
        midi.read (learnFrom, [&key] (int k, juce::uint32) { key = key < 0 ? k : key; });
        if (key >= 0)
        {
            setKey (action, key);
            learned = learnFrom;
            learning = -1;
            changed = true;
        }
    }

    // Ten seconds ahead of the writer, in case the user interface is busy.
    const auto ahead = (int) (rate * 10) / Chunk::size + 1;
    constexpr int reserve = maxChannels;        // tracks for what is recorded until the next tick
    int prepared = 0;
    for (auto& t : loops->track)
        if (const auto use = t.use.load (std::memory_order_acquire); use == Track::ready)
        {
            t.grow (ahead);
            ++prepared;
        }
        else if (use == Track::used)
        {
            const auto s = t.state.load();
            const bool grows = s == State::empty || s == State::waiting || s == State::recording || s == State::closing;
            t.grow (juce::jmax (grows ? (int) (t.shownFilled >> Chunk::bits) + ahead : 0, t.wanted > 0 ? (int) ((t.wanted - 1) >> Chunk::bits) + 1 : 0));
        }
    for (auto& t : loops->track)
        if (t.use.load (std::memory_order_acquire) == Track::idle)
        {
            t.shrink (prepared < reserve ? ahead : 0);
            if (prepared >= reserve)
                continue;
            t.grow (ahead);
            t.use.store (Track::ready, std::memory_order_release);
            ++prepared;
        }

    const auto what = problem.load();
    const String now = what == Problem::tooLong ? "The longest loop is 5 minutes" : what == Problem::tooMany ? "All " + String (maxTracks) + " tracks are in use"
                     : what == Problem::notReady ? "The looper was busy, press again" : "";
    changed = changed || now != error;
    error = now;
    return changed;
}

//==============================================================================
void LooperProcessor::setLoops (std::shared_ptr<Loops> l)
{
    loops = std::move (l);
    for (auto& t : loops->track)
        t.channel = juce::jmin (t.channel, channels - 1);
    settle (*loops);
}

/** Ends whatever the audio thread was doing with these loops. What is incomplete goes. */
void LooperProcessor::interrupt (Loops& l)
{
    // Loops that were to start with a recording don't start without it.
    for (auto& t : l.track)
        if (t.isOpen())
            if (const auto& s = t.sessions[(size_t) t.numSessions - 1]; s.counted && l.time < s.from + (s.dubs ? s.fadeIn : 0))
                for (auto& other : l.track)
                    if (other.channel == t.channel)
                        other.playing = false;

    for (auto& t : l.track)
    {
        if (t.isNew() && t.length > 0 && t.sessions[0].head >= t.sessions[0].to)
        {
            t.grow ((int) ((t.length - 1) >> Chunk::bits) + 1);
            if (t.silence (t.length))
                t.closeSeam (fadeOf (l.rate));
        }
        else if (t.isNew())
            t.reset();      // there is a hole in it
        if (t.clearing)
            t.reset();
        if (t.moveTo >= 0)
        {
            t.channel = t.moveTo;
            t.order = ++l.orders;
            t.moveTo = -1;
        }
        if (t.numSessions > 0 && ! t.isNew())
            ++t.version;        // some of the layer is there
        t.numSessions = 0;
        t.stop = -1;
        t.busy = false;
    }
}

void LooperProcessor::settle (Loops& l)
{
    interrupt (l);
    for (auto& t : l.track)
    {
        t.playing = false;
        t.gain = 0;
    }
    publish (l);
}

bool LooperProcessor::hasLoops() const
{
    for (auto& t : loops->track)
        if (t.state != State::empty)
            return true;
    return false;
}

bool LooperProcessor::hasUnsaved (const Loops& l)
{
    for (auto& t : l.track)
        if (const auto s = t.state.load(); s != State::empty && s != State::waiting && (t.busy || t.version != t.savedVersion))
            return true;
    return false;
}

std::vector<LooperProcessor::Picture> LooperProcessor::tracksOf (int channel) const
{
    std::vector<std::pair<int, Picture>> found;
    for (int i = 0; i < maxTracks; ++i)
    {
        auto& t = loops->track[(size_t) i];
        const auto state = t.state.load();
        if (state == State::empty || t.shownChannel != channel)
            continue;
        Picture p { i, state, juce::jmax ((int64) 1, t.shownLength.load()), t.shownFilled, juce::jmax ((int64) 1, t.shownBox.load()),
                    t.shownOffset, 0, juce::jmax ((int64) 1, loops->beat.load()), t.shownBar, t.shownStop, t.shownCuts, t.shownStripe, t.shownPhase, t.shownWait, t.beats, t.version };
        p.position = juce::jlimit ((int64) 0, p.box, t.shownPosition.load());
        found.push_back ({ t.shownOrder, p });
    }
    std::sort (found.begin(), found.end(), [] (auto& a, auto& b) { return a.first < b.first; });
    std::vector<Picture> result;
    for (auto& [order, p] : found)
        result.push_back (p);
    return result;
}

LooperProcessor::Shown LooperProcessor::show (int channel) const
{
    const auto all = tracksOf (channel);
    if (all.empty())
        return { State::empty, 0, 0, 0 };
    const auto* best = &all.front();
    for (const auto state : { State::closing, State::dubbing, State::waiting, State::recording })
        for (auto& p : all)
            if (p.state == state)
                best = &p;
    const bool grows = best->state == State::recording || best->state == State::waiting || best->state == State::closing;
    return { best->state, (double) (grows ? best->filled : best->length) / rate, (double) wrap (best->position + best->offset, best->length) / (double) best->length, best->beats };
}

float LooperProcessor::peakOf (const Picture& p, int64 from, int64 to) const
{
    auto& t = loops->track[(size_t) p.slot];
    constexpr auto step = (int64) 1 << Chunk::peakBits;
    float peak = -1;
    for (auto i = from; i < to; i += step)
        if (const auto at = wrap (i + p.offset, p.length); at < p.filled && (at >> Chunk::bits) < t.numChunks.load (std::memory_order_acquire))
            peak = juce::jmax (peak, t.chunk (at).peaks[(size_t) ((at & (Chunk::size - 1)) >> Chunk::peakBits)].load (std::memory_order_relaxed));
    return peak;
}

double LooperProcessor::tempo() const { return 60.0 * rate / (double) loops->beat.load(); }

String LooperProcessor::save (Loops& l, const juce::File& folder, const String& description, juce::Array<juce::File>& written)
{
    const auto name = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S") + " loop ";
    String unfinished;
    std::vector<Track*> all;
    for (auto& t : l.track)
        if (const auto state = t.state.load(); state != State::empty && state != State::waiting)
            all.push_back (&t);
    std::sort (all.begin(), all.end(), [] (auto* a, auto* b) { return std::pair (a->shownChannel.load(), a->shownOrder.load()) < std::pair (b->shownChannel.load(), b->shownOrder.load()); });
    for (size_t i = 0; i < all.size(); ++i)
    {
        auto& t = *all[i];
        const auto state = t.state.load();
        const int channel = t.shownChannel;
        int number = 1;             // of this track in its channel
        for (auto k = i; k > 0 && all[k - 1]->shownChannel == channel; --k)
            ++number;
        const bool several = number > 1 || (i + 1 < all.size() && all[i + 1]->shownChannel == channel);
        const auto label = String (channel + 1) + (several ? "-" + String (number) : String());
        if (t.busy || (state != State::playing && state != State::stopped))
        {
            unfinished = "Loop " + label + " is still being recorded";
            continue;
        }
        const int version = t.version;
        const auto length = t.shownLength.load(), offset = t.shownOffset.load();       // all tracks of a channel begin together

        const auto file = folder.getChildFile (name + label + ".wav").getNonexistentSibling();
        std::unique_ptr<juce::OutputStream> stream;
        if (folder.createDirectory())
            if (auto s = std::make_unique<juce::FileOutputStream> (file); s->openedOk())
                stream = std::move (s);
        std::unique_ptr<juce::AudioFormatWriter> writer;
        if (stream != nullptr)
            writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                         .withSampleRate (l.rate).withNumChannels (2).withBitsPerSample (32)
                         .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint)
                         .withMetadataValues ({ { juce::WavAudioFormat::riffInfoComment, description }, { juce::WavAudioFormat::riffInfoComment2, description } }));
        bool ok = writer != nullptr;
        for (int64 done = 0; ok && done < length;)
        {
            const auto at = wrap (done + offset, length);
            const auto first = at & (Chunk::size - 1);
            const auto count = juce::jmin (Chunk::size - first, length - at, length - done);
            auto& c = t.chunk (at);
            const float* sides[] = { c.samples[0] + first, c.samples[1] + first };
            ok = writer->writeFromFloatArrays (sides, 2, (int) count);
            done += count;
        }
        ok = ok && writer->flush();
        writer.reset();
        if (! ok)
        {
            file.deleteFile();
            return "Can't write to " + folder.getFullPathName();
        }
        if (t.busy || t.version != version)     // a pedal was pressed meanwhile
        {
            file.deleteFile();
            unfinished = "Loop " + label + " is still being recorded";
            continue;
        }
        written.add (file);
        t.savedVersion = version;
    }
    return unfinished.isNotEmpty() ? unfinished : written.isEmpty() ? "There are no loops to save" : String();
}

//==============================================================================
void LooperProcessor::prepare (double sampleRate, int)
{
    auto& l = *loops;
    const bool other = l.rate > 0 && std::abs (l.rate - sampleRate) > 0.5;
    rate = sampleRate;
    fade = fadeOf (sampleRate);
    ringSize = juce::nextPowerOfTwo ((int) (sampleRate * 4));
    ring.assign ((size_t) (ringSize * channels * 2), 0.0f);
    known = 0;
    pressesRead = presses.position();       // what was pressed without audio is forgotten
    midiRead = midi.position();
    learned = midiRead;
    for (int i = 0; i < channels; ++i)
        levels[(size_t) i].prepare (sampleRate, *params[(size_t) i * 2]);
    clickLevel.prepare (sampleRate, *click);
    clickStart = -1;
    clickGate = 0;

    // A recording that was interrupted can't go on: there is a hole in it.
    if (l.rate <= 0)
        l.rate = sampleRate;
    interrupt (l);

    // Loops from another sample rate would play at the wrong pitch.
    if (other)
    {
        const auto ratio = sampleRate / l.rate;
        const auto oldBeat = l.beat.load();
        l.beat = juce::jmax ((int64) 1, (int64) std::llround ((double) oldBeat * ratio));
        const auto oldOrigin = l.origin;
        l.origin = (int64) std::llround ((double) l.origin * ratio);
        l.time = (int64) std::llround ((double) l.time * ratio);
        std::vector<Track*> byLength;
        for (auto& t : l.track)
            if (t.length > 0)
                byLength.push_back (&t);
        std::sort (byLength.begin(), byLength.end(), [] (auto* a, auto* b) { return a->length < b->length; });
        std::vector<std::pair<int64, int64>> lengths;       // before and after
        for (auto* each : byLength)
        {
            auto& t = *each;
            const auto whole = t.length % oldBeat == 0;
            auto length = juce::jmax ((int64) 1, whole ? t.length / oldBeat * l.beat : (int64) std::llround ((double) t.length * ratio));
            if (! whole)        // what was a multiple of another loop stays one
                for (auto& [before, after] : lengths)
                    if (t.length % before == 0)
                    {
                        length = t.length / before * after;
                        break;
                    }
            lengths.push_back ({ t.length, length });
            auto fresh = std::make_unique<Track>();
            fresh->grow ((int) (length >> Chunk::bits) + 1);
            const auto available = juce::jmin (length, (int64) Track::maxChunks << Chunk::bits);
            for (int64 i = 0; i < available; ++i)
            {
                const auto at = (double) i * (double) t.length / (double) length;
                const auto n = (int64) at;
                const auto x = (float) (at - (double) n);
                for (int side = 0; side < 2; ++side)
                {
                    const auto y = [&] (int64 k) { return t.sample (side, wrap (n + k, t.length)); };
                    const auto a = y (-1), b = y (0), c = y (1), d = y (2);
                    const auto v = b + 0.5f * x * (c - a + x * (2 * a - 5 * b + 4 * c - d + x * (3 * (b - c) + d - a)));
                    fresh->sample (side, i) = v;
                    auto& peak = fresh->chunk (i).peaks[(size_t) ((i & (Chunk::size - 1)) >> Chunk::peakBits)];
                    peak = juce::jmax (peak.load(), std::abs (v));
                }
            }
            for (int i = 0; i < Track::maxChunks; ++i)
                fresh->chunks[(size_t) i] = t.chunks[(size_t) i].exchange (fresh->chunks[(size_t) i].load());
            fresh->numChunks = t.numChunks.exchange (fresh->numChunks.load());
            if (whole && t.beats > 0)       // as many beats behind the origin as before, and as far behind that beat
            {
                const auto since = t.start - oldOrigin, rest = wrap (since, oldBeat);
                t.start = l.origin + (since - rest) / oldBeat * l.beat + (int64) std::llround ((double) rest * ratio);
            }
            else
                t.start = (int64) std::llround ((double) t.start * ratio);
            t.sinceBar = t.sinceBar / oldBeat * l.beat + (int64) std::llround ((double) (t.sinceBar % oldBeat) * ratio);
            t.length = t.wanted = available;
            t.playFrom = l.time;
        }
    }
    l.rate = sampleRate;
    for (int i = 0; i < channels; ++i)
        liveGain[(size_t) i] = isLive (i, connectedIns) ? 1.0f : 0.0f;
    publish (l);
    tick();
}

//==============================================================================
int64 LooperProcessor::unit() const
{
    const auto s = (Snap) juce::roundToInt (snap->get());
    return s == Snap::off ? 0 : loops->beat.load (std::memory_order_relaxed) * (s == Snap::bar ? 4 : 1);
}

int64 LooperProcessor::nearest (int64 time) const
{
    const auto u = unit();
    if (u == 0)
        return time;
    const auto since = wrap (time - loops->origin, u);
    return time - since + (since * 2 >= u ? u : 0);
}

bool LooperProcessor::sounds (int channel) const
{
    for (auto& t : loops->track)
        if (t.channel == channel && (t.playing || t.isOpen()))
            return true;
    return false;
}

bool LooperProcessor::othersSound (int channel) const
{
    for (auto& t : loops->track)
        if (t.channel != channel && (t.playing || t.isOpen()))
            return true;
    return false;
}

/** The beat is given by the click or by another loop. Otherwise the first recording decides. */
bool LooperProcessor::gridIsFixed() const
{
    if (beatIsFree())
        return true;
    for (auto& t : loops->track)
        if (t.isUsed())
            return true;
    return false;
}

bool LooperProcessor::isLive (int channel, int inputs) const
{
    const auto mode = (Live) juce::roundToInt (live->get());
    return mode == Live::all ? (inputs >> channel & 1) != 0 : mode == Live::selected && channel == selected.load (std::memory_order_relaxed);
}

LooperProcessor::Track* LooperProcessor::claim()
{
    for (auto& t : loops->track)
        if (int expected = Track::ready; t.use.compare_exchange_strong (expected, Track::used, std::memory_order_acq_rel))
            return &t;
    problem = Problem::tooMany;
    for (auto& t : loops->track)
        if (t.use != Track::used)
            problem = Problem::notReady;
    return nullptr;
}

/** The track that is dubbed. */
LooperProcessor::Track* LooperProcessor::lowest (int channel) const
{
    Track* result = nullptr;
    for (auto& t : loops->track)
        if (t.channel == channel && t.isLoop() && (result == nullptr || t.order > result->order))
            result = &t;
    return result;
}

/** Where the time line of a channel begins: with its first track, but in the round of it in
    which the longest track begins. */
int64 LooperProcessor::beginningOf (const Loops& l, int channel)
{
    const Track *first = nullptr, *longestTrack = nullptr;
    for (auto& t : l.track)
        if (t.channel == channel && t.length > 0)
        {
            first = first == nullptr || t.order < first->order ? &t : first;
            longestTrack = longestTrack == nullptr || t.length > longestTrack->length || (t.length == longestTrack->length && t.order < longestTrack->order) ? &t : longestTrack;
        }
    return first == nullptr ? 0 : longestTrack->start - wrap (longestTrack->start - first->start, first->length);
}

/** The beat after this one, if it's longer ago than the history of the input reaches. */
int64 LooperProcessor::recent (int64 beat, int64 now) const
{
    return unit() > 0 && beat + latency - fade < now - known + kMaxBlock ? beat + unit() : beat;
}

float LooperProcessor::history (int channel, int side, int64 time) const
{
    return ring[(size_t) ((channel * 2 + side) * ringSize + (time & (ringSize - 1)))];
}

void LooperProcessor::begin (Track& t, int channel, int64 from, bool counted)
{
    problem = Problem::none;
    t.channel = channel;
    t.order = ++loops->orders;
    t.hasBefore = false;
    t.whole = counted || clickMode() != Click::off;
    t.loop = 0;
    t.sinceBar = 0;
    t.numSessions = 1;
    auto& s = t.sessions[0];
    s = {};
    s.from = s.head = from;
    s.counted = counted;
    s.latency = latency;
}

void LooperProcessor::dub (Track& t, int64 from, int64 ramp, bool counted)
{
    if (t.numSessions >= (int) t.sessions.size())
        return;
    auto& s = t.sessions[(size_t) t.numSessions++];
    s = {};
    s.dubs = true;
    s.replaces = modeOf (t.channel) == Mode::overwrite;
    s.from = s.head = from - ramp;      // at full level when the beat comes
    s.fadeIn = s.fadeOut = fade;
    s.base = t.start;
    s.counted = counted;
    s.latency = latency;
}

/** What the length of a recording is a multiple of; 0: nothing. */
int64 LooperProcessor::unitOf (const Track& t) const
{
    // With a click, whole beats even if nothing else snaps: the loop would drift away from it.
    const auto& s = t.sessions[(size_t) t.numSessions - 1];
    return unit() == 0 && ! s.dubs && t.loop == 0 && (t.whole || clickMode() != Click::off) ? loops->beat.load (std::memory_order_relaxed) : unit();
}

/** How much will be left of what is being recorded if it ends now. */
LooperProcessor::End LooperProcessor::endOf (const Track& t, int64 heard) const
{
    const auto& s = t.sessions[(size_t) t.numSessions - 1];
    const auto u = unitOf (t);
    if (s.dubs)
    {
        auto end = nearest (heard);
        if (u > 0 && end <= s.from + s.fadeIn)
            end = nearest (s.from) + u;     // at least one beat, or nothing would be left
        while (u > 0 && end < s.head)
            end += u;                       // in a very short loop, the writer can't stay far enough behind to take that back
        const auto played = juce::jmax (end - s.from, (int64) fade);
        return { played, played };
    }
    if (const auto loop = t.loop; loop > 0)
    {
        // Another track of a channel: as long as its loop, or a multiple. Nobody is exactly on time, unless beats take care of that.
        const auto played = u > 0 ? juce::jmax (nearest (heard), s.from + u) - s.from : heard - s.from;
        const bool free = u == 0 || loop % loops->beat.load (std::memory_order_relaxed) != 0;
        const auto counts = free ? heard - s.from : played;
        auto rounds = (counts + loop - 1) / loop;
        if (const auto extra = counts - (rounds - 1) * loop; rounds > 1 && free && extra <= juce::jmin (loop / 4, (int64) (rate * 0.35)))
            --rounds;
        const auto length = juce::jlimit ((int64) 1, juce::jmax ((int64) 1, (int64) (rate * longest) / loop), rounds) * loop;
        return { juce::jmin (played, length), length };
    }
    auto length = heard - s.from;
    if (u > 0)
    {
        const auto shortest = juce::jmax ((int64) fade * 4, (int64) s.latency + fade * 2);
        const auto room = juce::jmin ((int64) (rate * longest), (int64) t.numChunks.load (std::memory_order_acquire) << Chunk::bits);
        length = juce::jmax ((int64) 1, (length + u / 2) / u) * u;
        while (length < shortest)
            length += u;
        while (length > room && length > u)
            length -= u;
    }
    return { length, length };
}

/** For the display: where the recording would end if the button were pressed now, or where it will. */
int64 LooperProcessor::stopOf (const Track& t, int64 heard) const
{
    if (t.numSessions == 0 || t.clearing)
        return -1;
    const auto& s = t.sessions[(size_t) t.numSessions - 1];
    if (s.open)
        return heard > s.from && unitOf (t) > 0 ? s.from + endOf (t, heard).played : -1;
    const auto end = s.dubs ? s.to - s.fadeOut : s.last;
    return heard < end ? end : -1;
}

/** Ends what the writer does, at the nearest beat: what was played after it is cut off, or
    the recording goes on until the beat comes. */
void LooperProcessor::finish (Track& t, int64 now)
{
    if (! t.isOpen())
        return;
    auto& s = t.sessions[(size_t) t.numSessions - 1];
    const auto heard = now - s.latency;

    if (s.dubs)
    {
        if (heard <= s.from)
        {
            --t.numSessions;
            return;
        }
        s.to = juce::jmax (s.from + endOf (t, heard).played, s.head) + fade;
        s.open = false;
        return;
    }

    if (heard <= s.from)        // it hasn't begun yet
    {
        t.reset();
        return;
    }
    const auto shortest = juce::jmax ((int64) fade * 4, (int64) s.latency + fade * 2);
    const auto [played, length] = endOf (t, heard);
    if (t.loop > 0)
    {
        if (played < fade * 4)
        {
            t.reset();
            return;
        }
        s.last = s.from + played;
        s.end = s.to = s.from + length;
        if (played < length)
        {
            // What was played after the end is taken back, if it is still known.
            if (s.head > s.last && now - known + kMaxBlock - s.latency > s.last)
                s.last = juce::jmin (s.head, s.end);
            s.head = juce::jmin (s.head, s.last);
            s.to = juce::jmin (s.end, s.last + fade);
            s.fadeOut = (int) (s.to - s.last);
        }
    }
    else
    {
        const auto room = juce::jmin ((int64) (rate * longest), (int64) t.numChunks.load (std::memory_order_acquire) << Chunk::bits);
        if (length < shortest || length > room)
        {
            t.reset();
            return;
        }
        s.last = s.to = s.end = s.from + length;
        t.beats = unitOf (t) > 0 ? (int) (length / loops->beat.load()) : 0;
    }
    s.open = false;
    t.start = s.from;
    t.length = length;
    t.wanted = length;
    t.playing = true;
    t.playFrom = juce::jmax (now, s.last);
    t.gain = 0;
    if (t.loop > 0)
        t.beats = length % loops->beat == 0 ? (int) (length / loops->beat) : 0;
    ++t.version;
}

/** A loop begins at another time. What is still being written to it was heard at the old one, so it ends here. */
void LooperProcessor::moveStart (Track& t, int64 shift, int64 now)
{
    t.start += shift;
    if (shift == 0)
        return;
    for (int i = 0; i < t.numSessions; ++i)
    {
        auto& s = t.sessions[(size_t) i];
        const auto here = juce::jmax (s.head, now - s.latency);
        if (s.open)
            continue;
        if (s.dubs)
            s.to = juce::jmin (s.to, here + s.fadeOut);
        else if (here < s.last)
        {
            s.last = here;          // and silence behind it
            s.to = juce::jmin (s.end, here + fade);
            s.fadeOut = (int) (s.to - here);
        }
    }
}

void LooperProcessor::pressRecord (int channel, int64 now)
{
    auto& l = *loops;
    for (auto& t : l.track)
        if (t.channel == channel && t.clearing)
            t.reset();
    for (auto& t : l.track)
        if (t.channel == channel && t.isOpen())
        {
            if (waits (t, now))
                halt (channel, now);        // never mind, and nothing plays either
            else
                finish (t, now);
            return;
        }

    // The bars are counted in what is heard, so the first beat behind them is in time with the last click.
    const bool counted = start->get() > 0.5f && ! sounds (channel);
    const auto first = counted ? afterCount (channel, now) : 0;
    if (counted)
        countTo = first;

    const auto heard = now - latency;
    if (auto* below = lowest (channel))
    {
        auto* another = counted && modeOf (channel) == Mode::overtrack ? claim() : nullptr;
        if (counted && modeOf (channel) == Mode::overtrack && another == nullptr)
            return;         // nothing starts without the recording
        if (! sounds (channel))
            pressPlay (channel, now, counted ? first : now);
        const auto& s = below->sessions[0];
        const bool closes = below->isNew() && heard < s.last;       // the next one begins right behind it
        if (counted)
        {
            const auto from = closes ? juce::jmax (first, s.last) : first;
            if (another == nullptr)
                dub (*below, from, fade, true);
            else
            {
                const auto loop = shortestLoop (channel);
                begin (*another, channel, from, true);
                another->loop = loop;
            }
            return;
        }
        if (modeOf (channel) != Mode::overtrack)
        {
            auto from = closes ? s.last : recent (nearest (heard), now);
            auto& last = below->sessions[(size_t) juce::jmax (0, below->numSessions - 1)];
            if (below->numSessions > 0 && last.dubs && last.to > from && wrap (last.base - below->start, below->length) == 0)
            {
                // The layer before goes on until the beat. A second one would be there twice until then.
                if (last.head <= last.to - last.fadeOut && last.replaces == (modeOf (channel) == Mode::overwrite))
                {
                    last.open = true;
                    return;
                }
                from = last.to;
            }
            dub (*below, from, closes ? 0 : fade);
            return;
        }
        const auto from = closes ? s.last : recent (nearest (heard), now);
        if (const auto loop = shortestLoop (channel); auto* t = claim())
        {
            const auto bars = below->barsBegin();
            begin (*t, channel, from);
            t->loop = loop;
            t->sinceBar = from - bars;      // it may have been started between the beats
        }
        return;
    }

    const bool fixed = gridIsFixed();
    auto* t = claim();
    if (t == nullptr)
        return;
    auto from = heard;
    if (counted)
    {
        from = first;
        if (! othersSound (channel) && ! beatIsFree())
        {
            for (auto& other : l.track)
                moveStart (other, from - l.origin, now);
            l.origin = from;
        }
    }
    else if (fixed)
    {
        if ((unit() > 0 || clickMode() != Click::off) && ! othersSound (channel) && ! beatIsFree())
        {
            // The beat can't be heard, so it begins now. The loops stay aligned to each other.
            for (auto& other : l.track)
                moveStart (other, heard - l.origin, now);
            l.origin = heard;
            clickStart = now;
        }
        from = recent (nearest (heard), now);
    }
    else
    {
        l.origin = heard;
        clickStart = now;
    }
    begin (*t, channel, from, counted);
}

/** When a recording begins that is counted in. */
int64 LooperProcessor::afterCount (int channel, int64 now) const
{
    if (counts (now))
        return countTo;         // together with the other channel
    const auto& l = *loops;
    const auto beat = l.beat.load (std::memory_order_relaxed), bar = beat * 4;
    const auto count = bar << juce::jlimit (0, 2, juce::roundToInt (start->get()) - 1);
    bool inBeats = unit() > 0 || clickMode() != Click::off;
    for (auto& t : l.track)
        inBeats = inBeats || (t.length > 0 ? t.beats > 0 : t.isOpen() && t.whole);
    if (! inBeats || (! othersSound (channel) && ! beatIsFree()))
        return now + count;
    const auto since = wrap (now - barsBegin (channel), bar);
    return now - since + (since * 2 > beat ? bar : 0) + count;      // whole bars, from the next one on, or from one that has just begun
}

/** Where the bars begin that are heard while this channel is silent. */
int64 LooperProcessor::barsBegin (int channel) const
{
    const auto& l = *loops;
    if (unit() > 0 || clickMode() != Click::off)
        return l.origin;
    // Nothing keeps the channels together, so each may have been started at any time.
    const Track* heard = nullptr;
    for (auto& t : l.track)
        if (t.channel != channel && (t.length > 0 ? t.playing && t.beats > 0 : t.isOpen() && t.whole) && (heard == nullptr || t.order < heard->order))
            heard = &t;
    return heard == nullptr ? l.origin : heard->barsBegin();
}

/** Are bars being counted at this time? */
bool LooperProcessor::counts (int64 time) const
{
    for (auto& t : loops->track)
        if (waits (t, time))
            return true;
    return false;
}

/** Until its bars are counted. What was counted in before, and has begun, doesn't wait any more. */
bool LooperProcessor::waits (const Track& t, int64 time) const
{
    if (time >= countTo || ! t.isOpen())
        return false;
    const auto& s = t.sessions[(size_t) t.numSessions - 1];
    return s.counted && s.from + fade >= countTo;
}

int64 LooperProcessor::shortestLoop (int channel) const
{
    int64 shortest = 0;
    for (auto& t : loops->track)
        if (t.channel == channel && t.isLoop())
            shortest = shortest == 0 ? t.length : juce::jmin (shortest, t.length);
    return shortest;
}

void LooperProcessor::halt (int channel, int64 now)
{
    for (auto& t : loops->track)
        if (t.channel == channel)
        {
            finish (t, now);
            t.playing = false;
        }
}

/** From now on, or from a beat that is still to come. */
void LooperProcessor::pressPlay (int channel, int64 now, int64 from)
{
    auto& l = *loops;
    if (sounds (channel))
    {
        halt (channel, now);
        return;
    }
    if (lowest (channel) == nullptr)
        return;

    const auto shift = from - beginningOf (l, channel);
    if (! othersSound (channel) && ! beatIsFree())
    {
        // Everything is silent: begin with the beginning. The loops stay aligned to each other.
        for (auto& t : l.track)
            moveStart (t, shift, now);
        l.origin += shift;
    }
    else if (unit() == 0)
        for (auto& t : l.track)
            if (t.channel == channel)
                moveStart (t, shift, now);
    for (auto& t : l.track)
        if (t.channel == channel && t.isLoop())
        {
            t.playing = true;
            t.playFrom = from;
        }
}

/** From the beginning if the beat is not free, and as they were recorded together. */
void LooperProcessor::playAll (int64 now)
{
    auto& l = *loops;
    std::optional<int64> shift;
    if (beatIsFree())
        shift = 0;
    for (int i = 0; i < channels; ++i)
        if (lowest (i) != nullptr)
            shift = shift.value_or (now - beginningOf (l, i));
    for (auto& t : l.track)
    {
        moveStart (t, shift.value_or (0), now);
        if (t.isLoop())
        {
            t.playing = true;
            t.playFrom = now;
        }
    }
    l.origin += shift.value_or (0);
}

/** A track that has faded out in one channel goes on in another one, at the same time of the beat. */
void LooperProcessor::arrive (Track& t, int64 now)
{
    bool others = false, play = false, wait = false;
    for (auto& other : loops->track)
    {
        if (&other != &t && other.channel == t.moveTo && (other.isLoop() || other.isOpen()))
        {
            others = true;
            play = play || other.playing || other.isOpen();
            wait = wait || waits (other, now);
        }
        if (other.channel == t.channel && waits (other, now))
            t.playing = false;      // it was to start with that recording, and was not heard until now
    }
    t.channel = t.moveTo;
    t.moveTo = -1;
    t.order = ++loops->orders;
    if (others)
        t.playing = play;
    t.playFrom = wait ? countTo : now;
}

void LooperProcessor::perform (int action, int64 now)
{
    if (action == stopAll)
    {
        bool any = false;
        for (int i = 0; i < channels; ++i)
            any = any || sounds (i);
        if (! any)
            playAll (now);
        else
            for (int i = 0; i < channels; ++i)
                halt (i, now);
        return;
    }
    const auto select = [this] (int channel)
    {
        selected = channel;
        if (live->get() > 1.5f)
            live->value = (float) Live::selected;       // or the choice would change nothing
    };
    const auto clearTrack = [this] (Track& t)
    {
        if (! t.isUsed())
            return;
        if (t.length == 0)      // it can't be heard yet, so it doesn't have to fade out
        {
            t.reset();
            problem = Problem::none;
            return;
        }
        t.numSessions = 0;
        t.playing = false;
        t.moveTo = -1;
        t.clearing = true;      // when it has faded out
        problem = Problem::none;
    };
    if (action >= removeCommand)
    {
        if (const auto slot = action - removeCommand; slot < maxTracks)
        {
            auto& t = loops->track[(size_t) slot];
            if (waits (t, now))
                halt (t.channel, now);      // as if rec were pressed again
            clearTrack (t);
        }
        return;
    }
    if (action >= moveCommand)
    {
        const auto slot = (action - moveCommand) / maxChannels, to = (action - moveCommand) % maxChannels;
        if (slot >= maxTracks || to >= channels)
            return;
        auto& t = loops->track[(size_t) slot];
        const bool written = t.numSessions == 0 || (t.numSessions == 1 && t.isNew() && ! t.isOpen() && t.sessions[0].head >= t.sessions[0].to);
        if (! t.isLoop() || ! written)
            return;
        if (to == t.channel)
            t.order = ++loops->orders;
        else
            t.moveTo = to;
        return;
    }
    if (action == nextChannel)
    {
        select ((selected + 1) % channels);
        return;
    }
    if (action == toggleClick)
    {
        switchClick();
        return;
    }
    if (action >= selectedFirst)
        action = actionOf (selected, (Action) (action - selectedFirst));
    if (action >= selectFirst)
    {
        if (action - selectFirst < channels)
            select (action - selectFirst);
        return;
    }
    const auto channel = action / actionsPerChannel;
    if (! juce::isPositiveAndBelow (channel, channels))
        return;
    switch (action % actionsPerChannel)
    {
        case record: pressRecord (channel, now); break;
        case play:   pressPlay (channel, now, now); break;
        default:
            for (auto& t : loops->track)
                if (t.channel == channel)
                    clearTrack (t);
            break;
    }
}

/** Copies from the history of the input to the loop. It can be behind, and then hurries. */
void LooperProcessor::write (Track& t, int64 end, int budget)
{
    while (t.numSessions > 0 && budget > 0)
    {
        auto& s = t.sessions[0];
        auto until = end - s.latency;       // all that has come in
        if (! s.open)
            until = juce::jmin (until, s.to);
        else if (s.dubs)
            // Stay half a beat behind: nobody can hear it yet, and it can still be cut off.
            until -= juce::jlimit ((int64) 0, juce::jmax ((int64) 0, t.length - s.latency - fade * 2 - kMaxBlock * 2), juce::jmin (unit() / 2 + 1, ringSize / 2));
        const auto room = s.dubs ? std::numeric_limits<int64>::max()
                                 : juce::jmin (t.loop > 0 ? juce::jmax ((int64) 1, (int64) (rate * longest) / t.loop) * t.loop : (int64) (rate * longest), (int64) t.numChunks.load (std::memory_order_acquire) << Chunk::bits);

        if (! s.dubs && ! t.hasBefore && until > s.from)
        {
            for (int i = 0; i < fade; ++i)
                for (int side = 0; side < 2; ++side)
                    t.before[(size_t) side][(size_t) i] = history (t.channel, side, s.from + s.latency - fade + i);
            t.hasBefore = true;
        }

        for (; s.head < until && budget > 0; ++s.head, --budget)
        {
            auto at = s.head - s.base;
            if (! s.dubs)
            {
                at = s.head - s.from;
                if (at >= room)
                {
                    problem = Problem::tooLong;
                    finish (t, s.head + s.latency);
                    if (t.numSessions == 0)
                        return;
                    break;
                }
            }
            else
                at = wrap (at, t.length);

            auto g = 1.0f;
            if (s.fadeIn > 0 && s.head < s.from + s.fadeIn)
                g = (float) (s.head - s.from) / (float) s.fadeIn;
            if (s.fadeOut > 0 && ! s.open && s.head > s.to - s.fadeOut)
                g = juce::jmin (g, (float) (s.to - s.head) / (float) s.fadeOut);

            auto& c = t.chunk (at);
            const auto i = (int) (at & (Chunk::size - 1));
            auto& peak = c.peaks[(size_t) (i >> Chunk::peakBits)];
            auto loudest = (i & ((1 << Chunk::peakBits) - 1)) == 0 ? 0.0f : peak.load (std::memory_order_relaxed);
            for (int side = 0; side < 2; ++side)
            {
                const auto in = history (t.channel, side, s.head + s.latency) * g;
                auto& sample = c.samples[side][i];
                sample = ! s.dubs ? in : s.replaces ? sample * (1 - g) + in : sample + in;
                loudest = juce::jmax (loudest, std::abs (sample));
            }
            peak.store (loudest, std::memory_order_relaxed);
        }

        if (s.open || s.head < s.to)
            return;
        if (! s.dubs)
        {
            if (! t.silence ((int64) budget * 16))
                return;
            t.closeSeam (fade);
        }
        else
            ++t.version;
        t.dropSession();
    }
}

void LooperProcessor::render (juce::AudioBuffer<float>& b)
{
    auto& l = *loops;
    const auto n = b.getNumSamples();
    latency = juce::jlimit (0, (int) ringSize / 4, roundTrip.load (std::memory_order_relaxed));

    // The beat follows the tempo of the rig until there are loops, which can't.
    bool anything = false;
    for (auto& t : l.track)
        anything = anything || t.isUsed();
    if (! anything)
        if (const auto* head = getPlayHead())
            if (const auto position = head->getPosition())
            {
                const auto beat = (int64) std::llround (60.0 * rate / juce::jlimit (20.0, 400.0, position->getBpm().orFallback (120.0)));
                if (const auto old = l.beat.load (std::memory_order_relaxed); beat != old)
                {
                    const auto bar = wrap (l.time - l.origin, old * 4);     // stay at the same place in the bar
                    l.origin = l.time - (int64) std::llround ((double) bar * (double) beat / (double) old);
                    l.beat = beat;
                }
            }

    // An input without a cable listens to the one before it; the first ones to the one behind.
    const auto ins = connectedIns.load (std::memory_order_relaxed), outs = connectedOuts.load (std::memory_order_relaxed);
    const auto sourceOf = [this] (int mask, int i)
    {
        for (int k = i; k >= 0; --k)
            if ((mask >> k & 1) != 0)
                return k;
        for (int k = i + 1; k < channels; ++k)
            if ((mask >> k & 1) != 0)
                return k;
        return i;
    };
    for (int i = 0; i < channels; ++i)
        for (int side = 0; side < 2; ++side)
        {
            const auto* in = b.getReadPointer (sourceOf (ins, i) * 2 + side);
            auto* to = ring.data() + (i * 2 + side) * ringSize;
            for (int k = 0; k < n; ++k)
                to[(l.time + k) & (ringSize - 1)] = in[k];
        }
    known = juce::jmin (known + n, ringSize - kMaxBlock);

    presses.read (pressesRead, [&] (int action, juce::uint32) { perform (action, l.time); });
    midi.read (midiRead, [&] (int key, juce::uint32 index)
    {
        if (learning < 0 && (int) (index - learned) >= 0)
            for (int i = 0; i < numActions; ++i)
                if (keys[(size_t) i].load (std::memory_order_relaxed) == key)
                    perform (i, l.time);
    });
    for (auto& t : l.track)
        write (t, l.time + n, n * 8 + 64);

    // From here on, the buffer is the output.
    for (int c = 0; c < b.getNumChannels(); ++c)
        b.clear (c, 0, n);
    const auto step = 1.0f / (float) fade;
    const auto ownOuts = outs & ((1 << channels) - 1);
    for (int i = 0; i < channels; ++i)
    {
        const auto to = sourceOf (ownOuts, i);
        auto *left = b.getWritePointer (to * 2), *right = b.getWritePointer (to * 2 + 1);
        auto& through = liveGain[(size_t) i];
        if (const bool on = isLive (i, ins); on || through > 0)
            for (int k = 0; k < n; ++k)
            {
                through = on ? juce::jmin (1.0f, through + step) : juce::jmax (0.0f, through - step);
                left[k] += history (i, 0, l.time + k) * through;
                right[k] += history (i, 1, l.time + k) * through;
            }

        auto& level = levels[(size_t) i];
        level.update (*params[(size_t) i * 2]);
        for (int k = 0; k < n; ++k)
            gains[(size_t) k] = level.next();
        for (auto& t : l.track)
        {
            if (t.channel != i || ! t.isUsed())
                continue;
            if (t.length > 0 && (t.playing || t.gain > 0))
            {
                const auto known = t.isNew() ? t.recorded() : t.length;      // behind it, there is nothing yet
                for (int k = 0; k < n; ++k)
                {
                    const auto now = l.time + k;
                    const auto at = wrap (now - t.start, t.length);
                    t.gain = t.playing && t.moveTo < 0 && now >= t.playFrom && at < known ? juce::jmin (1.0f, t.gain + step) : juce::jmax (0.0f, t.gain - step);
                    if (at < known)
                    {
                        const auto g = t.gain * gains[(size_t) k];
                        left[k] += t.sample (0, at) * g;
                        right[k] += t.sample (1, at) * g;
                    }
                }
            }
            if (t.clearing && t.gain <= 0)
                t.reset();
        }
    }
    for (auto& t : l.track)     // only now, or it would be played twice
        if (t.moveTo >= 0 && t.gain <= 0)
            arrive (t, l.time + n);

    bool running = beatIsFree();
    for (auto& t : l.track)
        running = running || t.playing || t.isOpen();
    const bool counting = counts (l.time), audible = click->get() > click->min;
    const bool clicking = running && clickMode() != Click::off && audible;
    clickLevel.update (*click);
    if (clicking || (counting && audible) || clickGate > 0)
    {
        const auto to = (outs >> clickPort & 1) != 0 ? clickPort : sourceOf (ownOuts, 0);
        auto *left = b.getWritePointer (to * 2), *right = b.getWritePointer (to * 2 + 1);
        const auto beat = l.beat.load (std::memory_order_relaxed);
        const auto length = (int64) (rate * 0.04);
        for (int k = 0; k < n; ++k)
        {
            const bool inCount = counting && l.time + k < countTo;
            const bool on = clicking || (inCount && audible);
            auto since = wrap (l.time + k - (inCount ? countTo : l.origin), beat * 4);
            // The beat began when the player heard it, which was before the button got here: the first click is late.
            if (const auto first = l.time + k - clickStart; clickStart >= 0 && first >= 0 && first < length)
                since = first;
            const auto at = since % beat;
            clickGate = ! on ? juce::jmax (0.0f, clickGate - step) : at == 0 ? 1.0f : juce::jmin (1.0f, clickGate + step);
            const auto g = clickLevel.next() * clickGate;
            if (at < length)
            {
                const auto seconds = (float) at / (float) rate;
                const auto v = g * std::exp (-seconds * 120) * std::sin (juce::MathConstants<float>::twoPi * (since < beat ? 1760.0f : 1175.0f) * seconds);
                left[k] += v;
                right[k] += v;
            }
        }
    }
    else
        clickLevel.v.skip (n);      // ready for the next first click

    l.time += n;
    const auto left = counts (l.time) ? countTo - l.time : 0;
    shownCount = (int) ((left + l.beat - 1) / l.beat);
    shownBeat = ! running ? -1 : (int) (wrap (left > 0 ? -left : l.time - latency - l.origin, l.beat * 4) / l.beat);
    for (auto& t : l.track)
    {
        t.stop = stopOf (t, l.time - latency);
        t.shownCuts = t.stop >= 0 && t.stop < l.time - latency;
        t.shownWait = waits (t, l.time) ? left : 0;
    }
    publish (l);
}

/** What the display shows. */
void LooperProcessor::publish (Loops& l)
{
    const auto beat = l.beat.load (std::memory_order_relaxed);
    const auto grows = [&l] (const Track& t) { return t.isNew() && (t.length == 0 || (l.time < t.playFrom && t.sessions[0].head < t.sessions[0].last)); };
    struct Line { const Track* first = nullptr; int64 start = 0, length = 0; };
    std::array<int64, maxTracks> lengths {}, starts {};
    std::array<Line, maxChannels> lines;
    std::array<size_t, maxChannels> longestOf {};
    for (size_t i = 0; i < maxTracks; ++i)
    {
        auto& t = l.track[i];
        if (! t.isUsed())
            continue;
        starts[i] = t.start;
        lengths[i] = t.length;
        if (grows (t))              // by rounds of the loop, or from two bars to four, and so on
        {
            starts[i] = t.sessions[0].from;
            const auto done = juce::jmax (t.recorded(), t.length, t.stop - starts[i]);      // with room for the mark
            if (t.length > 0 && t.loop > 0)
                lengths[i] = t.length;
            else if (t.loop > 0)
                lengths[i] = juce::jmax ((int64) 1, (done + t.loop - 1) / t.loop) * t.loop;
            else
                for (lengths[i] = beat * 8; lengths[i] < done;)
                    lengths[i] *= 2;
        }
        auto& line = lines[(size_t) t.channel];
        if (line.first == nullptr || t.order < line.first->order)
            line.first = &t;
        if (lengths[i] > line.length || (lengths[i] == line.length && t.order < l.track[longestOf[(size_t) t.channel]].order))
        {
            line.length = lengths[i];
            longestOf[(size_t) t.channel] = i;
        }
    }
    for (auto& line : lines)
        if (line.first != nullptr)
        {
            const auto first = (size_t) (line.first - l.track.data());
            const auto start = starts[longestOf[(size_t) line.first->channel]];
            line.start = start - wrap (start - starts[first], lengths[first]);
        }

    // Stripes for comparing channels: bars, or quarters of the first loop if that doesn't consist of beats.
    const Line* reference = nullptr;
    int numLines = 0;
    for (auto& line : lines)
        if (line.first != nullptr)
        {
            ++numLines;
            if (reference == nullptr || (reference->first->length == 0 && line.first->length > 0))
                reference = &line;
        }
    const bool free = reference != nullptr && reference->first->length > 0 && reference->first->length % beat != 0;
    const auto stripe = numLines < 2 ? 0 : free ? juce::jmax ((int64) 1, reference->first->length / 4) : beat * 4;
    bool running = false;
    for (auto& t : l.track)
        running = running || t.playing || t.isOpen();

    for (size_t i = 0; i < maxTracks; ++i)
    {
        auto& t = l.track[i];
        auto state = State::empty;
        if (t.isUsed())
        {
            const auto& line = lines[(size_t) t.channel];
            const auto box = line.length % lengths[i] == 0 ? line.length : lengths[i];
            auto position = wrap (l.time - line.start, box);
            auto round = l.time - position;         // the one that is being played, or would be first
            if (! running && reference != nullptr)
                round = reference->start - wrap (reference->start - line.start, box);
            state = t.playing ? State::playing : State::stopped;
            if (t.isNew())
            {
                const auto& s = t.sessions[0];
                if (t.length == 0)
                {
                    state = s.head <= s.from ? State::waiting : State::recording;
                }
                else if (t.playing && l.time < t.playFrom && s.head < s.last)
                    state = State::closing;
                if (t.loop == 0 && grows (t))
                {
                    // On the time line of the channel, which is that of a longer track if one was moved here.
                    const auto at = s.from + t.recorded();
                    position = juce::isPositiveAndNotGreaterThan (at - line.start, box) ? at - line.start : wrap (at - line.start, box);
                    round = at - position;
                }
            }
            if (t.isOpen() && t.sessions[(size_t) t.numSessions - 1].dubs)
                state = State::dubbing;
            t.shownChannel = t.channel;
            t.shownOrder = t.order;
            t.shownLength = lengths[i];
            t.shownFilled = t.isNew() ? t.recorded() : t.length;
            t.shownBox = box;
            t.shownOffset = wrap (line.start - starts[i], lengths[i]);
            t.shownPosition = position;
            t.shownBar = wrap (line.start - l.origin, beat * 4);
            t.shownStop = t.stop < 0 ? -1 : wrap (t.stop - line.start - 1, box) + 1;
            t.shownStripe = stripe;
            t.shownPhase = stripe > 0 ? wrap (round - (free ? reference->start : l.origin), stripe * 4) : 0;
        }
        else
            t.shownFilled = 0;
        t.busy = t.numSessions > 0;
        t.state = state;
    }
}
