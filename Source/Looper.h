#pragma once

#include "Processors.h"

/** What MIDI devices send: written by their threads, read by every looper at its own pace. */
class MidiFeed
{
public:
    /** Only what a pedal or a pad sends when it is pressed: a note, a controller from 64 up,
        or a program change. The key is the same each time, whatever the force. */
    static int keyOf (const juce::MidiMessage&);        // -1: none of these
    static juce::String nameOf (int key);               // "cc80", or "cc80/2" on channel 2

    void add (const juce::MidiMessage& m) { if (const auto key = keyOf (m); key >= 0) add (key); }
    void add (int key);
    juce::uint32 position() const { return count.load (std::memory_order_acquire); }
    template <typename F> void read (juce::uint32& from, F&& use) const
    {
        const auto end = position();
        if (end - from > size / 2)
            from = end - size / 2;
        for (; from != end; ++from)
            use (keys[from % size].load (std::memory_order_relaxed), from);
    }

private:
    static constexpr juce::uint32 size = 256;
    std::array<std::atomic<int>, size> keys {};
    std::atomic<juce::uint32> count { 0 };
    juce::CriticalSection writers;      // the audio thread only reads
};

/** One, two or four channels with loops, each with an input and an output of its own.

    A channel holds any number of tracks that play together: a recording adds to the lowest
    one, replaces it, or becomes a track of its own. That one is as long as the channel's
    loop, or a multiple of it, with silence where nothing was played.

    An input without a cable listens to the one before it, and an output without a cable
    plays through the one before it: one cable on each side is enough to use all channels.

    Everything that is played lags behind what is heard by the latency of the devices. So
    sound is stored where the player heard it: `heard` is the time of the loops at the ears.
    The writer takes it from a short history of the input, which also allows a recording to
    begin at a beat that has just passed. */
class LooperProcessor final : public RigProcessor
{
public:
    static constexpr int maxChannels = 4, maxTracks = 16;
    enum Action { record, play, clear, actionsPerChannel, stopAll = maxChannels * actionsPerChannel, selectFirst,
                  selectedFirst = selectFirst + maxChannels, nextChannel = selectedFirst + actionsPerChannel, toggleClick, numActions };
    enum class State { empty, waiting, recording, closing, playing, dubbing, stopped };
    enum class Mode { overdub, overwrite, overtrack };
    enum class Snap { off, beat, bar };
    enum class Live { off, selected, all };     // all: each input with a cable through its own channel
    enum class Click { off, fromRecording, always };

    explicit LooperProcessor (int numChannels = maxChannels);
    const int channels, clickPort;
    static bool isKind (const juce::String& k) { return k.startsWith ("looper"); }

    /** From the input to the output of the devices, in samples. */
    static inline std::atomic<int> roundTrip { 0 };
    static inline MidiFeed midi;

    static int selects (int channel) { return selectFirst + channel; }
    static int onSelected (Action a) { return selectedFirst + a; }      // for pedals: in the channel that is selected then
    static int actionOf (int channel, Action a) { return channel * actionsPerChannel + a; }
    void press (int action) { presses.add (action); }
    /** To the bottom of another channel, or of its own. Not while it is being recorded. */
    void moveTrack (int slot, int channel) { presses.add (moveCommand + slot * maxChannels + channel); }
    void removeTrack (int slot) { presses.add (removeCommand + slot); }

    /** The live input goes through the output of this channel. */
    int selectedChannel() const { return selected; }

    //=== MIDI =================================================================
    void learn (int action) { learning = action; learnFrom = midi.position(); }     // -1: stop
    int learns() const { return learning; }
    void setKey (int action, int key);
    int keyFor (int action) const { return keys[(size_t) action]; }

    //=== For the display ======================================================
    struct Shown { State state; double seconds, position; int beats; };
    Shown show (int channel) const;                     // the track that is being recorded, or the first one

    /** One track as it is drawn, in samples. All tracks of a channel share one time line, whose
        length is that of the longest: shorter ones are repeated. */
    struct Picture
    {
        int slot; State state;
        juce::int64 length, filled;                     // filled: what has been recorded of it
        juce::int64 box, offset;                        // the time line, and where in the track it begins
        juce::int64 position;                           // on the time line, now
        juce::int64 beat, bar;                          // a beat, and how far into a bar the time line begins
        juce::int64 stop;                               // where the recording will end, on the time line; -1: wherever it is ended
        bool cuts;                                      // what was played behind it will be cut off
        /** Channels are compared by stripes of four kinds, each as long as a bar: what has the same kind sounds
            at the same time. The time line begins `phase` into the first kind. 0: nothing to compare with. */
        juce::int64 stripe, phase;
        juce::int64 wait;                               // until the recording begins, while bars are counted; otherwise 0
        int beats, version;
    };
    std::vector<Picture> tracksOf (int channel) const;  // from top to bottom
    /** The loudest sample between two places of the time line; -1 if nothing was recorded there yet. */
    float peakOf (const Picture&, juce::int64 from, juce::int64 to) const;
    int beatNow() const { return shownBeat; }           // of the bar, 0 to 3; -1: it begins with the next recording
    int countsDown() const { return shownCount; }       // beats until the recording begins; 0: nothing is counted
    double tempo() const;                               // of the loops, which may not be that of the rig any more

    bool clicks() const { return clicking->on(); }
    void switchClick();

    /** The ports with cables, one bit each. */
    void setConnected (int inputs, int outputs);

    //=== Loops ================================================================
    struct Loops;
    /** The sound outlives the block: undo brings back both. */
    std::shared_ptr<Loops> getLoops() const { return loops; }
    void setLoops (std::shared_ptr<Loops>);             // only before it plays
    bool hasLoops() const;
    bool hasUnsavedLoops() const { return hasUnsaved (*loops); }
    /** Writes each track as a WAV file. Returns an error, or nothing. */
    juce::String saveLoops (const juce::File& folder, const juce::String& description, juce::Array<juce::File>& written) { return save (*loops, folder, description, written); }
    static bool hasUnsaved (const Loops&);              // also if something is being recorded now
    static juce::String save (Loops&, const juce::File& folder, const juce::String& description, juce::Array<juce::File>& written);
    /** Of a looper that doesn't play any more: what was being recorded can't be completed. */
    static void settle (Loops&);

    juce::String errorText() const override { return error; }
    void writeState (juce::ValueTree&, bool) override;
    void readState (const juce::ValueTree&) override;
    bool tick() override;

    static constexpr double longest = 300;              // seconds

private:
    static constexpr int moveCommand = 1000, removeCommand = 2000;
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;

    struct Track;
    void perform (int action, juce::int64 now);
    void pressRecord (int channel, juce::int64 now);
    void pressPlay (int channel, juce::int64 now, juce::int64 from);
    juce::int64 afterCount (int channel, juce::int64 now) const;
    bool counts (juce::int64 time) const;
    bool waits (const Track&, juce::int64 time) const;
    juce::int64 barsBegin (int channel) const;
    void playAll (juce::int64 now);
    void moveStart (Track&, juce::int64 shift, juce::int64 now);
    void halt (int channel, juce::int64 now);
    void finish (Track&, juce::int64 now);
    struct End { juce::int64 played, length; };
    End endOf (const Track&, juce::int64 heard) const;
    juce::int64 stopOf (const Track&, juce::int64 heard) const;
    juce::int64 unitOf (const Track&) const;
    void begin (Track&, int channel, juce::int64 from, bool counted = false);
    void dub (Track&, juce::int64 from, juce::int64 ramp, bool counted = false);
    void write (Track&, juce::int64 now, int budget);
    void arrive (Track&, juce::int64 now);
    Track* claim();
    Track* lowest (int channel) const;
    juce::int64 shortestLoop (int channel) const;
    bool sounds (int channel) const;
    bool othersSound (int channel) const;
    bool isLive (int channel, int inputs) const;
    bool gridIsFixed() const;
    static int fadeOf (double rate) { return juce::jlimit (16, 2000, (int) (rate * 0.005)); }
    static void interrupt (Loops&);
    static void publish (Loops&);
    static juce::int64 beginningOf (const Loops&, int channel);
    Mode modeOf (int channel) const { return (Mode) juce::roundToInt (modes[(size_t) channel]->get()); }
    Click clickMode() const { return ! clicking->on() ? Click::off : clickStarts->on() ? Click::always : Click::fromRecording; }
    /** The beat goes on by itself. Otherwise it begins with the first recording, and stops with the loops. */
    bool beatIsFree() const { return clickMode() == Click::always; }
    juce::int64 unit() const;
    juce::int64 nearest (juce::int64 time) const;
    juce::int64 recent (juce::int64 beat, juce::int64 now) const;
    float history (int channel, int side, juce::int64 time) const;

    std::shared_ptr<Loops> loops;
    MidiFeed presses;
    juce::uint32 pressesRead = 0, midiRead = 0;
    std::array<std::atomic<int>, numActions> keys;
    bool keysKnown = false;
    std::atomic<int> selected { 0 };    // like the pedals, this is not a step for undo
    std::array<float, maxChannels> liveGain {};
    std::atomic<int> learning { -1 };
    juce::uint32 learnFrom = 0;
    std::atomic<juce::uint32> learned { 0 };     // what came before this was for learning, not for playing

    double rate = 48000;
    int fade = 240;                     // samples of a crossfade
    int latency = 0;
    std::vector<float> ring;            // the last seconds of each input, in all channels
    juce::int64 ringSize = 0, known = 0;        // samples in the ring that are valid
    std::atomic<int> connectedIns { 1 }, connectedOuts { 1 };
    std::array<SmoothGain, maxChannels> levels;
    std::array<float, kMaxBlock> gains {};
    SmoothGain clickLevel;
    std::array<Param*, maxChannels> modes {};
    Param *snap = nullptr, *live = nullptr, *click = nullptr, *clicking = nullptr, *clickStarts = nullptr, *start = nullptr;
    juce::int64 clickStart = -1;        // of the first click, which can be a little late
    juce::int64 countTo = 0;            // when the recording begins that is, or was, counted in
    float clickGate = 0;
    std::atomic<int> shownBeat { 0 }, shownCount { 0 };
    enum class Problem { none, tooLong, tooMany, notReady };
    std::atomic<Problem> problem { Problem::none };
    juce::String error;
};
