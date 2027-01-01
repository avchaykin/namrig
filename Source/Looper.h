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

/** Four loops that play together, each with an input and an output of its own.

    An input without a cable listens to the one before it, and an output without a cable
    plays through the one before it: one cable on each side is enough to use all tracks.

    Everything that is played lags behind what is heard by the latency of the devices. So
    sound is stored where the player heard it: `heard` is the time of the loops at the ears.
    The writer takes it from a short history of the input, which also allows a recording to
    begin at a beat that has just passed. */
class LooperProcessor final : public RigProcessor
{
public:
    static constexpr int tracks = 4, clickPort = 4;
    enum Action { record, play, clear, actionsPerTrack, stopAll = tracks * actionsPerTrack, numActions };
    enum class State { empty, waiting, recording, closing, playing, dubbing, stopped };
    enum class Snap { off, beat, bar };
    enum class Click { off, fromRecording, always };

    LooperProcessor();

    /** From the input to the output of the devices, in samples. */
    static inline std::atomic<int> roundTrip { 0 };
    static inline MidiFeed midi;

    static int actionOf (int track, Action a) { return track * actionsPerTrack + a; }
    void press (int action) { presses.add (action); }

    //=== MIDI =================================================================
    void learn (int action) { learning = action; learnFrom = midi.position(); }     // -1: stop
    int learns() const { return learning; }
    void setKey (int action, int key);
    int keyFor (int action) const { return keys[(size_t) action]; }

    //=== For the display ======================================================
    struct Shown { State state; double seconds, position; int beats; };
    Shown show (int track) const;
    /** The loudest sample between two places of a loop, which are 0 to 1. */
    float peakBetween (int track, double from, double to) const;
    int beatNow() const { return shownBeat; }           // of the bar, 0 to 3; -1: it begins with the next recording
    double tempo() const;                               // of the loops, which may not be that of the rig any more

    /** The ports with cables, one bit each. */
    void setConnected (int inputs, int outputs);

    //=== Loops ================================================================
    struct Loops;
    /** The sound outlives the block: undo brings back both. */
    std::shared_ptr<Loops> getLoops() const { return loops; }
    void setLoops (std::shared_ptr<Loops>);             // only before it plays
    bool hasLoops() const;
    bool hasUnsavedLoops() const { return hasUnsaved (*loops); }
    /** Writes each loop as a WAV file. Returns an error, or nothing. */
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
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;

    struct Track;
    void perform (int action, juce::int64 now);
    void pressRecord (int track, juce::int64 now);
    void pressPlay (int track, juce::int64 now);
    void playAll (juce::int64 now);
    void halt (int track, juce::int64 now);
    void finish (int track, juce::int64 now);
    void dub (int track, juce::int64 from, juce::int64 ramp);
    void write (int track, juce::int64 now, int budget);
    bool othersSound (int track) const;
    bool gridIsFixed (int track) const;
    Click clickMode() const { return (Click) juce::roundToInt (clicks->get()); }
    /** The beat goes on by itself. Otherwise it begins with the first recording, and stops with the loops. */
    bool beatIsFree() const { return clickMode() == Click::always; }
    juce::int64 unit() const;
    juce::int64 nearest (juce::int64 time) const;
    juce::int64 recent (juce::int64 beat, juce::int64 now) const;
    float history (int track, int side, juce::int64 time) const;

    std::shared_ptr<Loops> loops;
    MidiFeed presses;
    juce::uint32 pressesRead = 0, midiRead = 0;
    std::array<std::atomic<int>, numActions> keys;
    bool keysKnown = false;
    std::atomic<int> learning { -1 };
    juce::uint32 learnFrom = 0;
    std::atomic<juce::uint32> learned { 0 };     // what came before this was for learning, not for playing

    double rate = 48000;
    int fade = 240;                     // samples of a crossfade
    int latency = 0;
    std::vector<float> ring;            // the last seconds of each input, in all channels
    juce::int64 ringSize = 0, known = 0;        // samples in the ring that are valid
    std::atomic<int> connectedIns { 1 }, connectedOuts { 1 };
    std::array<SmoothGain, tracks> levels;
    SmoothGain clickLevel;
    std::array<Param*, tracks> modes {};
    Param *snap = nullptr, *thru = nullptr, *click = nullptr, *clicks = nullptr;
    juce::int64 clickStart = -1;        // of the first click, which can be a little late
    float clickGate = 0;
    std::atomic<int> shownBeat { 0 };
    std::atomic<bool> full { false };
    juce::String error;
};
