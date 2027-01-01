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

    /** Of an empty track. The audio thread is at its beginning then, far from what goes. */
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
        int latency = 0;
        int fadeIn = 0, fadeOut = 0;
    };
    std::array<Session, 4> sessions;
    int numSessions = 0;
    void dropSession() { for (int i = 1; i < numSessions; ++i) sessions[(size_t) i - 1] = sessions[(size_t) i]; --numSessions; }

    int64 start = 0, length = 0, playFrom = 0;
    bool playing = false, clearing = false;
    float gain = 0;
    std::array<std::array<float, 2048>, 2> before {};       // the sound just before the loop, for its seam
    bool hasBefore = false;

    void reset()
    {
        numSessions = 0;
        length = 0;
        playing = clearing = false;
        gain = 0;
        beats = 0;
        ++version;
        savedVersion = version.load();      // nothing to lose
    }

    //=== For the display ======================================================
    std::atomic<State> state { State::empty };
    std::atomic<int64> shownLength { 0 }, shownPosition { 0 };
    std::atomic<int> beats { 0 }, version { 0 }, savedVersion { 0 };
    std::atomic<bool> busy { false };       // the writer is at work, maybe until the next beat
};

struct LooperProcessor::Loops
{
    std::array<Track, tracks> track;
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
LooperProcessor::LooperProcessor() : RigProcessor ("looper", "Looper", tracks, tracks + 1, Bypass::none), loops (std::make_shared<Loops>())
{
    for (auto& k : keys)
        k = -1;
    for (int i = 0; i < tracks; ++i)
    {
        const String n (i + 1);
        addParam ("level" + n, "Level " + n, "dB", -60, 12, 0, -6);
        modes[(size_t) i] = &addChoice ("mode" + n, "Loop " + n, { "overdub", "overwrite" }, 0);
    }
    snap = &addChoice ("snap", "Snap", { "off", "to beats", "to bars" }, 0);
    thru = &addToggle ("thru", "Hear input", true);
    click = &addParam ("click", "Click level", "dB", -60, 0, -12, -20);
    clicks = &addChoice ("clicks", "Click", { "off", "from first rec", "always" }, 0);
}

void LooperProcessor::setKey (int action, int key)
{
    keysKnown = true;
    for (auto& k : keys)        // one pedal does one thing
        if (key >= 0 && k == key)
            k = -1;
    keys[(size_t) action] = key;
}

void LooperProcessor::writeState (juce::ValueTree& t, bool heavy)
{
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
}

void LooperProcessor::readState (const juce::ValueTree& t)
{
    RigProcessor::readState (t);
    if (! t.hasProperty ("p_clicks"))       // before there was a choice, the level decided
    {
        clicks->value = (float) (click->get() > click->min ? Click::always : Click::off);
        if (click->get() <= click->min)
            click->value = click->def;
    }
    if (std::exchange (keysKnown, true))
        return;             // undo doesn't touch the pedals: choosing one is not a step of its own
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
    for (auto& t : loops->track)
    {
        const auto s = t.state.load();
        const bool grows = s == State::recording || s == State::closing;
        if (s == State::empty && t.numChunks > ahead + 1)
            t.shrink (ahead);
        t.grow ((grows ? (int) (t.shownLength >> Chunk::bits) : 0) + ahead);
    }

    const String now = full ? "The longest loop is 5 minutes" : "";
    changed = changed || now != error;
    error = now;
    return changed;
}

//==============================================================================
void LooperProcessor::setLoops (std::shared_ptr<Loops> l)
{
    loops = std::move (l);
    settle (*loops);
}

void LooperProcessor::settle (Loops& l)
{
    for (auto& t : l.track)
    {
        if (t.length == 0 || t.numSessions > 0)     // it was being recorded when its block went
        {
            bool complete = t.length > 0;
            for (int i = 0; i < t.numSessions; ++i)
                complete = complete && t.sessions[(size_t) i].dubs;
            if (! complete)
                t.reset();
        }
        t.numSessions = 0;
        t.playing = t.clearing = t.busy = false;
        t.gain = 0;
        t.shownLength = t.length;
        t.state = t.length > 0 ? State::stopped : State::empty;
    }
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

LooperProcessor::Shown LooperProcessor::show (int track) const
{
    auto& t = loops->track[(size_t) track];
    const auto length = (double) t.shownLength.load();
    return { t.state, length / rate, length > 0 ? juce::jlimit (0.0, 1.0, (double) t.shownPosition.load() / length) : 0.0, t.beats };
}

float LooperProcessor::peakBetween (int track, double from, double to) const
{
    auto& t = loops->track[(size_t) track];
    const auto length = (double) t.shownLength.load();
    float peak = 0;
    const auto last = (int64) (to * length) >> Chunk::peakBits;
    for (auto i = (int64) (from * length) >> Chunk::peakBits; i <= last; ++i)
        if (const auto at = i << Chunk::peakBits; at < (int64) length && (at >> Chunk::bits) < t.numChunks.load (std::memory_order_acquire))
            peak = juce::jmax (peak, t.chunk (at).peaks[(size_t) (i & ((Chunk::size >> Chunk::peakBits) - 1))].load (std::memory_order_relaxed));
    return peak;
}

double LooperProcessor::tempo() const { return 60.0 * rate / (double) loops->beat.load(); }

String LooperProcessor::save (Loops& l, const juce::File& folder, const String& description, juce::Array<juce::File>& written)
{
    const auto name = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S") + " loop ";
    String unfinished;
    for (int i = 0; i < tracks; ++i)
    {
        auto& t = l.track[(size_t) i];
        const auto state = t.state.load();
        if (state == State::empty || state == State::waiting)
            continue;
        if (t.busy || (state != State::playing && state != State::stopped))
        {
            unfinished = "Loop " + String (i + 1) + " is still being recorded";
            continue;
        }
        const int version = t.version;
        const auto length = t.shownLength.load();

        const auto file = folder.getChildFile (name + String (i + 1) + ".wav").getNonexistentSibling();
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
        for (int64 at = 0; ok && at < length; at += Chunk::size)
        {
            auto& c = t.chunk (at);
            const float* sides[] = { c.samples[0], c.samples[1] };
            ok = writer->writeFromFloatArrays (sides, 2, (int) juce::jmin ((int64) Chunk::size, length - at));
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
            unfinished = "Loop " + String (i + 1) + " is still being recorded";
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
    fade = juce::jlimit (16, 2000, (int) (sampleRate * 0.005));
    ringSize = juce::nextPowerOfTwo ((int) (sampleRate * 4));
    ring.assign ((size_t) ringSize * tracks * 2, 0.0f);
    known = 0;
    pressesRead = presses.position();       // what was pressed without audio is forgotten
    midiRead = midi.position();
    learned = midiRead;
    for (int i = 0; i < tracks; ++i)
        levels[(size_t) i].prepare (sampleRate, *params[(size_t) i * 2]);
    clickLevel.prepare (sampleRate, *click);
    clickStart = -1;
    clickGate = 0;

    // A recording that was interrupted can't go on: there is a hole in it.
    for (auto& t : l.track)
    {
        for (int i = 0; i < t.numSessions; ++i)
            if (! t.sessions[(size_t) i].dubs)
            {
                const auto& s = t.sessions[(size_t) i];
                if (t.length == 0 || s.head < s.to)
                    t.reset();
            }
        t.numSessions = 0;
        t.busy = false;
    }

    // Loops from another sample rate would play at the wrong pitch.
    if (other)
    {
        const auto ratio = sampleRate / l.rate;
        const auto oldBeat = l.beat.load();
        l.beat = juce::jmax ((int64) 1, (int64) std::llround ((double) oldBeat * ratio));
        const auto oldOrigin = l.origin;
        l.origin = (int64) std::llround ((double) l.origin * ratio);
        l.time = (int64) std::llround ((double) l.time * ratio);
        for (auto& t : l.track)
        {
            if (t.length == 0)
                continue;
            const auto whole = t.length % oldBeat == 0;
            const auto length = juce::jmax ((int64) 1, whole ? t.length / oldBeat * l.beat : (int64) std::llround ((double) t.length * ratio));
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
            t.length = available;
            t.playFrom = l.time;
        }
    }
    l.rate = sampleRate;
    for (auto& t : l.track)
    {
        t.shownLength = t.length;
        t.state = t.length == 0 ? State::empty : t.playing ? State::playing : State::stopped;
    }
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

bool LooperProcessor::othersSound (int track) const
{
    for (int i = 0; i < tracks; ++i)
        if (const auto& t = loops->track[(size_t) i]; i != track && (t.playing || (t.numSessions > 0 && t.sessions[0].open)))
            return true;
    return false;
}

/** The beat is given by the click or by another loop. Otherwise the first recording decides. */
bool LooperProcessor::gridIsFixed (int track) const
{
    if (beatIsFree())
        return true;
    for (int i = 0; i < tracks; ++i)
        if (const auto& t = loops->track[(size_t) i]; i != track && (t.length > 0 || t.numSessions > 0))
            return true;
    return false;
}

/** The beat after this one, if it's longer ago than the history of the input reaches. */
int64 LooperProcessor::recent (int64 beat, int64 now) const
{
    return unit() > 0 && beat + latency - fade < now - known + kMaxBlock ? beat + unit() : beat;
}

float LooperProcessor::history (int track, int side, int64 time) const
{
    return ring[(size_t) ((track * 2 + side) * ringSize + (time & (ringSize - 1)))];
}

void LooperProcessor::dub (int track, int64 from, int64 ramp)
{
    auto& t = loops->track[(size_t) track];
    if (t.numSessions >= (int) t.sessions.size())
        return;
    auto& s = t.sessions[(size_t) t.numSessions++];
    s = {};
    s.dubs = true;
    s.replaces = modes[(size_t) track]->get() > 0.5f;
    s.from = s.head = from - ramp;      // at full level when the beat comes
    s.fadeIn = s.fadeOut = fade;
    s.base = t.start;
    s.latency = latency;
}

/** Ends what the writer does, at the nearest beat: what was played after it is cut off, or
    the recording goes on until the beat comes. */
void LooperProcessor::finish (int track, int64 now)
{
    auto& t = loops->track[(size_t) track];
    if (t.numSessions == 0)
        return;
    auto& s = t.sessions[(size_t) t.numSessions - 1];
    if (! s.open)
        return;
    const auto heard = now - s.latency;

    if (s.dubs)
    {
        if (heard <= s.from)
        {
            --t.numSessions;
            return;
        }
        auto end = nearest (heard);
        if (const auto u = unit(); u > 0 && end <= s.from + s.fadeIn)
            end = nearest (s.from) + u;     // at least one beat, or nothing would be left
        s.to = juce::jmax (end, s.head, s.from + fade) + fade;
        s.open = false;
        return;
    }

    if (heard <= s.from)        // it hasn't begun yet
    {
        t.reset();
        return;
    }
    // With a click, whole beats even if nothing else snaps: the loop would drift away from it.
    const auto u = unit() == 0 && clickMode() != Click::off ? loops->beat.load (std::memory_order_relaxed) : unit();
    const auto shortest = juce::jmax ((int64) fade * 4, (int64) s.latency + fade * 2);
    const auto room = juce::jmin ((int64) (rate * longest), (int64) t.numChunks.load (std::memory_order_acquire) << Chunk::bits);
    auto length = heard - s.from;
    if (u > 0)
    {
        length = juce::jmax ((int64) 1, (length + u / 2) / u) * u;
        while (length < shortest)
            length += u;
        while (length > room && length > u)
            length -= u;
    }
    if (length < shortest || length > room)
    {
        t.reset();
        return;
    }
    s.to = s.from + length;
    s.open = false;
    t.start = s.from;
    t.length = length;
    t.playing = true;
    t.playFrom = juce::jmax (now, s.to);
    t.gain = 0;
    t.beats = u > 0 ? (int) (length / loops->beat.load()) : 0;
    ++t.version;
}

void LooperProcessor::pressRecord (int track, int64 now)
{
    auto& t = loops->track[(size_t) track];
    auto& l = *loops;
    if (t.clearing)
        t.reset();

    if (t.numSessions > 0 && t.sessions[(size_t) t.numSessions - 1].open)
    {
        finish (track, now);
        return;
    }
    const auto heard = now - latency;
    if (t.length > 0)
    {
        if (! t.playing)
            pressPlay (track, now);
        if (const auto& s = t.sessions[0]; t.numSessions > 0 && ! s.dubs && heard < s.to)
            dub (track, s.to, 0);           // right behind the first recording
        else
            dub (track, recent (nearest (heard), now), fade);
        return;
    }

    auto from = heard;
    if (gridIsFixed (track))
    {
        if ((unit() > 0 || clickMode() != Click::off) && ! othersSound (track) && ! beatIsFree())
        {
            // The beat can't be heard, so it begins now. The loops stay aligned to each other.
            for (auto& other : l.track)
                other.start += heard - l.origin;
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
    full = false;
    t.hasBefore = false;
    t.numSessions = 1;
    auto& s = t.sessions[0];
    s = {};
    s.from = s.head = from;
    s.latency = latency;
}

void LooperProcessor::halt (int track, int64 now)
{
    finish (track, now);
    loops->track[(size_t) track].playing = false;
}

void LooperProcessor::pressPlay (int track, int64 now)
{
    auto& t = loops->track[(size_t) track];
    auto& l = *loops;
    if (t.clearing)
        return;
    if (t.playing || (t.numSessions > 0 && t.sessions[(size_t) t.numSessions - 1].open))
    {
        halt (track, now);
        return;
    }
    if (t.length == 0)
        return;

    if (! othersSound (track) && ! beatIsFree())
    {
        // Everything is silent: begin with the beginning. The loops stay aligned to each other.
        const auto shift = now - t.start;
        for (auto& other : l.track)
            other.start += shift;
        l.origin += shift;
    }
    else if (unit() == 0)
        t.start = now;
    t.playing = true;
    t.playFrom = now;
}

/** From the beginning if the beat is not free, and as they were recorded together. */
void LooperProcessor::playAll (int64 now)
{
    auto& l = *loops;
    std::optional<int64> shift;
    if (beatIsFree())
        shift = 0;
    for (auto& t : l.track)
        if (t.length > 0 && ! t.clearing)
        {
            shift = shift.value_or (now - t.start);
            t.playing = true;
            t.playFrom = now;
        }
    for (auto& t : l.track)
        t.start += shift.value_or (0);
    l.origin += shift.value_or (0);
}

void LooperProcessor::perform (int action, int64 now)
{
    if (action == stopAll)
    {
        bool any = false;
        for (int i = 0; i < tracks; ++i)
            if (const auto& t = loops->track[(size_t) i]; t.playing || (t.numSessions > 0 && t.sessions[(size_t) t.numSessions - 1].open))
                any = true;
        if (! any)
            playAll (now);
        else
            for (int i = 0; i < tracks; ++i)
                halt (i, now);
        return;
    }
    const auto track = action / actionsPerTrack;
    if (! juce::isPositiveAndBelow (track, tracks))
        return;
    auto& t = loops->track[(size_t) track];
    switch (action % actionsPerTrack)
    {
        case record: pressRecord (track, now); break;
        case play:   pressPlay (track, now); break;
        default:
            t.numSessions = 0;
            t.playing = false;
            t.clearing = true;      // when it has faded out
            full = false;
            break;
    }
}

/** Copies from the history of the input to the loop. It can be behind, and then hurries. */
void LooperProcessor::write (int track, int64 end, int budget)
{
    auto& t = loops->track[(size_t) track];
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
                                 : juce::jmin ((int64) (rate * longest), (int64) t.numChunks.load (std::memory_order_acquire) << Chunk::bits);

        if (! s.dubs && ! t.hasBefore && until > s.from)
        {
            for (int i = 0; i < fade; ++i)
                for (int side = 0; side < 2; ++side)
                    t.before[(size_t) side][(size_t) i] = history (track, side, s.from + s.latency - fade + i);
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
                    full = true;
                    finish (track, s.head + s.latency);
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
                const auto in = history (track, side, s.head + s.latency) * g;
                auto& sample = c.samples[side][i];
                sample = ! s.dubs ? in : s.replaces ? sample * (1 - g) + in : sample + in;
                loudest = juce::jmax (loudest, std::abs (sample));
            }
            peak.store (loudest, std::memory_order_relaxed);
        }

        if (s.open || s.head < s.to)
            return;
        if (! s.dubs)
            for (int i = 0; i < fade; ++i)      // the end leads into what came before the start
                for (int side = 0; side < 2; ++side)
                {
                    const auto x = (float) i / (float) fade;
                    auto& sample = t.sample (side, t.length - fade + i);
                    sample += (t.before[(size_t) side][(size_t) i] - sample) * x;
                }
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
        anything = anything || t.length > 0 || t.numSessions > 0;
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
    const auto sourceOf = [] (int mask, int i)
    {
        for (int k = i; k >= 0; --k)
            if ((mask >> k & 1) != 0)
                return k;
        for (int k = i + 1; k < tracks; ++k)
            if ((mask >> k & 1) != 0)
                return k;
        return i;
    };
    for (int i = 0; i < tracks; ++i)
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
    for (int i = 0; i < tracks; ++i)
        write (i, l.time + n, n * 8 + 64);

    // From here on, the buffer is the output.
    for (int c = 0; c < b.getNumChannels(); ++c)
        b.clear (c, 0, n);
    const bool through = thru->on();
    const auto step = 1.0f / (float) fade;
    for (int i = 0; i < tracks; ++i)
    {
        auto& t = l.track[(size_t) i];
        const auto to = sourceOf (outs & 15, i);
        auto *left = b.getWritePointer (to * 2), *right = b.getWritePointer (to * 2 + 1);
        if (through && ((ins >> i & 1) != 0))
            for (int k = 0; k < n; ++k)
            {
                left[k] += history (i, 0, l.time + k);
                right[k] += history (i, 1, l.time + k);
            }

        auto& level = levels[(size_t) i];
        level.update (*params[(size_t) i * 2]);
        if (t.length > 0 && (t.playing || t.gain > 0))
            for (int k = 0; k < n; ++k)
            {
                const auto now = l.time + k;
                t.gain = t.playing && now >= t.playFrom ? juce::jmin (1.0f, t.gain + step) : juce::jmax (0.0f, t.gain - step);
                const auto g = t.gain * level.next();
                const auto at = wrap (now - t.start, t.length);
                left[k] += t.sample (0, at) * g;
                right[k] += t.sample (1, at) * g;
            }
        else
            for (int k = 0; k < n; ++k)
                level.next();
        if (t.clearing && t.gain <= 0)
            t.reset();
    }

    bool running = beatIsFree();
    for (auto& t : l.track)
        running = running || t.playing || (t.numSessions > 0 && t.sessions[(size_t) t.numSessions - 1].open);
    const bool clicking = running && clickMode() != Click::off && click->get() > click->min;
    clickLevel.update (*click);
    if (clicking || clickGate > 0)
    {
        const auto to = (outs >> clickPort & 1) != 0 ? clickPort : sourceOf (outs & 15, 0);
        auto *left = b.getWritePointer (to * 2), *right = b.getWritePointer (to * 2 + 1);
        const auto beat = l.beat.load (std::memory_order_relaxed);
        const auto length = (int64) (rate * 0.04);
        for (int k = 0; k < n; ++k)
        {
            auto since = wrap (l.time + k - l.origin, beat * 4);
            // The beat began when the player heard it, which was before the button got here: the first click is late.
            if (const auto first = l.time + k - clickStart; clickStart >= 0 && first >= 0 && first < length)
                since = first;
            const auto at = since % beat;
            clickGate = ! clicking ? juce::jmax (0.0f, clickGate - step) : at == 0 ? 1.0f : juce::jmin (1.0f, clickGate + step);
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
    shownBeat = ! running ? -1 : (int) (wrap (l.time - latency - l.origin, l.beat * 4) / l.beat);
    for (auto& t : l.track)
    {
        auto state = t.length == 0 ? State::empty : t.playing ? State::playing : State::stopped;
        auto length = t.length, position = t.length > 0 ? wrap (l.time - t.start, t.length) : 0;
        if (t.numSessions > 0)
        {
            const auto& s = t.sessions[(size_t) t.numSessions - 1];
            if (! t.sessions[0].dubs)
            {
                length = position = juce::jmax ((int64) 0, t.sessions[0].head - t.sessions[0].from);
                state = ! t.sessions[0].open ? State::closing : length == 0 ? State::waiting : State::recording;
                if (state == State::closing && (! t.playing || l.time >= t.playFrom))
                {
                    state = t.playing ? State::playing : State::stopped;        // only the last few milliseconds are still on their way
                    length = t.length;
                    position = wrap (l.time - t.start, t.length);
                }
            }
            if (s.dubs && s.open)
                state = State::dubbing;
        }
        t.busy = t.numSessions > 0;
        t.shownLength = length;
        t.shownPosition = position;
        t.state = state;
    }
}
