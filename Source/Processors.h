#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <atomic>
#include <memory>
#include <vector>

/** The engine never hands a node more than this many samples at once. */
constexpr int kMaxBlock = 1024;

/** State keys shared by the engine, the processors and the UI. */
namespace ids
{
    inline const juce::Identifier rig { "RIG" }, node { "NODE" }, cable { "CABLE" };
    inline const juce::Identifier id { "id" }, kind { "kind" }, x { "x" }, y { "y" }, bypass { "bypass" };
    inline const juce::Identifier src { "src" }, srcPort { "srcPort" }, dst { "dst" }, dstPort { "dstPort" };
    inline const juce::Identifier file { "file" }, left { "left" }, right { "right" }, device { "device" };
    inline const juce::Identifier board { "board" }, slot { "slot" }, collapsed { "collapsed" }, vertical { "vertical" }, keys { "keys" };
    inline const juce::Identifier plugin { "plugin" }, state { "state" }, bpm { "bpm" }, version { "version" };
}

//==============================================================================
/** One automatable value: written by the UI, read by the audio thread. */
struct Param
{
    juce::String id, name, unit;
    float min = 0, max = 1, def = 0;
    float mid = 0;              // slider centre value; equal to min and max ends = linear
    bool skewed = false;
    juce::StringArray choices;  // non-empty: a menu, the value is the index
    bool toggle = false;
    std::atomic<float> value { 0 };

    float get() const noexcept { return value.load (std::memory_order_relaxed); }
    bool on() const noexcept   { return get() > 0.5f; }
    juce::String text() const;
};

//==============================================================================
/** Hands objects from the message thread to the audio thread without locks.
    Replaced objects travel back and are deleted on the message thread. */
template <typename T>
class Handoff
{
public:
    Handoff() = default;
    ~Handoff() { delete active; delete pending.load(); delete retired.load(); }

    void publish (std::unique_ptr<T> next)      // message thread
    {
        collect();
        delete pending.exchange (next.release());
    }

    void collect() { delete retired.exchange (nullptr); }   // message thread

    /** Audio thread. Returns true if a new object became current; the old one
        is left in `previous` and must be given back with retire(). */
    bool swap (T*& previous) noexcept
    {
        if (retired.load() != nullptr)
            return false;

        if (auto* next = pending.exchange (nullptr))
        {
            previous = active;
            active = next;
            return true;
        }

        return false;
    }

    void retire (T* old) noexcept { retired.store (old); }  // audio thread
    T* current() const noexcept   { return active; }        // audio thread

    /** Makes the newest object current. Only while the audio thread is not running this node. */
    T* settle()
    {
        collect();
        if (auto* next = pending.exchange (nullptr))
        {
            delete active;
            active = next;
        }
        return active;
    }

private:
    T* active = nullptr;
    std::atomic<T*> pending { nullptr }, retired { nullptr };
    JUCE_DECLARE_NON_COPYABLE (Handoff)
};

//==============================================================================
struct Biquad
{
    void lowpass  (double sampleRate, double hz, double q = 0.70710678);
    void highpass (double sampleRate, double hz, double q = 0.70710678);
    void reset() noexcept { z1 = z2 = 0; }

    float process (float in) noexcept
    {
        const double x = in, y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }

private:
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
};

//==============================================================================
/** The outline of a sound: its lowest and highest values, 192 times a second. The audio
    thread writes it, the user interface draws it. */
class Outline
{
public:
    static constexpr int rate = 192;

    void prepare (double sampleRate) { perPair = sampleRate / rate; left = perPair; low = high = 0; }
    void add (const float* l, const float* r, int n) noexcept;

    juce::uint32 position() const { return count.load (std::memory_order_acquire); }
    /** Calls use (low, high) for everything since `from`, or for what is still known of it. */
    template <typename F> void read (juce::uint32& from, F&& use) const
    {
        const auto end = position();
        if (end - from > size / 2)
            from = end - size / 2;
        for (; from != end; ++from)
            use (lows[from % size].load (std::memory_order_relaxed), highs[from % size].load (std::memory_order_relaxed));
    }

private:
    static constexpr juce::uint32 size = 1024;
    std::array<std::atomic<float>, size> lows {}, highs {};
    std::atomic<juce::uint32> count { 0 };
    double perPair = 250, left = 250;
    float low = 0, high = 0;
};

//==============================================================================
/** Base class of every block on the canvas.

    A port carries a stereo pair: port p is channels 2p and 2p+1. A block that receives or
    sends MIDI has one more port for it, the last one on that side. The base class
    does metering, click-free bypass (latency aligned) and state. */
class RigProcessor : public juce::AudioProcessor
{
public:
    enum class Bypass { none, dry, mute };

    /** The ports in these numbers are for sound. */
    RigProcessor (juce::String kindToUse, juce::String titleToUse, int inPorts, int outPorts, Bypass,
                  int hiddenIns = 0, int hiddenOuts = 0, bool receivesMidi = false, bool sendsMidi = false);

    const juce::String kind, title;
    const bool midiIn, midiOut;
    const int numInPorts, numOutPorts;          // all of them
    bool isMidi (bool input, int port) const { return input ? midiIn && port == numInPorts - 1 : midiOut && port == numOutPorts - 1; }
    const Bypass bypassMode;

    std::atomic<bool> bypassed { false };
    std::atomic<bool> groupBypassed { false };      // the pedalboard around this block is off
    bool isOff() const noexcept { return bypassed.load (std::memory_order_relaxed) || groupBypassed.load (std::memory_order_relaxed); }
    std::atomic<float> inPeak { 0 }, outPeak { 0 };
    std::atomic<bool> latencyChanged { false };
    std::vector<Outline> outlines;              // of what leaves each output port. MIDI has one, too: a pulse for each message
    std::atomic<juce::uint32> lastMidi { 0 };   // what was sent last: up to three bytes, the first one is the lowest
    /** Somebody who pressed keys is not connected any more: let go of them. */
    void requestRelease() { letGo = true; }

    std::vector<std::unique_ptr<Param>> params;
    Param* param (juce::StringRef id) const;

    /** Name to show in the header: the model, the plugin, or the title. */
    virtual juce::String displayName() const { return title; }
    virtual juce::String errorText() const   { return {}; }

    /** heavy: also store data that is slow to get (hosted plugin state). */
    virtual void writeState (juce::ValueTree&, bool heavy);
    virtual void readState (const juce::ValueTree&);

    /** Called regularly on the message thread. Returns true if the UI should refresh. */
    virtual bool tick() { return false; }

    //==========================================================================
    const juce::String getName() const override { return title; }
    void prepareToPlay (double, int) final;
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) final;
    using AudioProcessor::processBlock;
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override  { return midiIn; }
    bool producesMidi() const override { return midiOut; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override    { return false; }
    int getNumPrograms() override      { return 1; }
    int getCurrentProgram() override   { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

protected:
    Param& addParam (juce::String id, juce::String name, juce::String unit, float min, float max, float def);
    Param& addParam (juce::String id, juce::String name, juce::String unit, float min, float max, float def, float mid);
    Param& addToggle (juce::String id, juce::String name, bool def);
    Param& addChoice (juce::String id, juce::String name, juce::StringArray choices, int def);

    virtual void prepare (double sampleRate, int maxBlock) { juce::ignoreUnused (sampleRate, maxBlock); }
    virtual void render (juce::AudioBuffer<float>&) = 0;
    /** Before render(), for blocks that receive or send MIDI. What is in the buffer afterwards is sent. */
    virtual void handleMidi (juce::MidiBuffer&, int samples) { juce::ignoreUnused (samples); }
    bool takeRelease() noexcept { return letGo.exchange (false); }
    /** True for blocks with a tail: frozen while bypassed, they would replay old echoes later. */
    virtual bool runsWhileBypassed() const { return false; }

    void setLatency (int samples);

    /** A gain that follows a dB parameter without zipper noise. */
    struct SmoothGain
    {
        void prepare (double sampleRate, const Param& p) { v.reset (sampleRate, 0.02); v.setCurrentAndTargetValue (gainOf (p)); }
        void update (const Param& p) { v.setTargetValue (gainOf (p)); }
        float next() noexcept { return v.getNextValue(); }
        static float gainOf (const Param& p) { return juce::Decibels::decibelsToGain (p.get(), p.min); }
        juce::SmoothedValue<float> v;
    };

private:
    static BusesProperties busesFor (int ins, int outs);
    void showMidi (const juce::MidiBuffer&, int samples) noexcept;
    std::atomic<bool> letGo { false };
    float pulse = 0, pulseFade = 1;

    static constexpr int dryRingSize = 1 << 15;
    juce::AudioBuffer<float> dryRing, dry;
    int dryWrite = 0;
    std::atomic<int> dryDelay { 0 };
    juce::SmoothedValue<float> wet { 1.0f };
};

//==============================================================================
/** Reads two channels of the audio interface. Channel -1 means "none". */
class InputProcessor final : public RigProcessor
{
public:
    InputProcessor();
    void writeState (juce::ValueTree&, bool) override;
    void readState (const juce::ValueTree&) override;
    int left = 0, right = 0;        // message thread; routing is done by the engine

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    SmoothGain level;
};

/** Sends to any two channels of the main device or of another output device.
    Port 0 is stereo. Ports 1 and 2 go only to the left and only to the right channel;
    what arrives there is summed to mono. All three are added together. */
class OutputProcessor final : public RigProcessor
{
public:
    OutputProcessor();
    void writeState (juce::ValueTree&, bool) override;
    void readState (const juce::ValueTree&) override;
    int left = 0, right = 1;
    juce::String device;            // empty: the main output device
    std::atomic<bool> limiting { false };

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    SmoothGain level;
    float limiterGain = 1, limiterRelease = 0;
};

/** One input to two outputs: a copy, left/right, or a low/high crossover. */
class SplitProcessor final : public RigProcessor
{
public:
    SplitProcessor();

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    SmoothGain levelA, levelB;
    Biquad low[2][2], high[2][2];
    float lastFreq = 0;
};

/** Joins several stereo inputs, each with level, pan and polarity. */
class MixProcessor final : public RigProcessor
{
public:
    explicit MixProcessor (int inputs);

private:
    struct Strip { Param *level, *pan, *invert; juce::SmoothedValue<float> l, r; };
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    static void updateStrip (Strip&, bool jump);
    std::vector<Strip> strips;
    SmoothGain master;
    juce::AudioBuffer<float> sum;
};

/** Chooses one of several inputs, or sends to one of several outputs. */
class SwitchProcessor final : public RigProcessor
{
public:
    static constexpr int positions = 4;
    explicit SwitchProcessor (bool choosesInput);
    const bool choosesInput;
    int position() const { return juce::roundToInt (params[0]->get()); }

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    juce::SmoothedValue<float> gains[positions];    // a short crossfade instead of a click
};

/** The input of a pedalboard. The engine chains the pedals behind it; switching the board
    off bypasses all of them (see Engine::syncBoards). */
class BoardProcessor final : public RigProcessor
{
public:
    BoardProcessor() : RigProcessor ("board", "Pedalboard", 1, 1, Bypass::dry) {}

private:
    void render (juce::AudioBuffer<float>&) override {}
};

class GateProcessor final : public RigProcessor
{
public:
    GateProcessor();

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    float envelope = 0, gain = 0;
    int hold = 0;
    bool open = false;
};

/** A point where a cable divides: what comes in leaves through any number of cables. */
class NodeProcessor final : public RigProcessor
{
public:
    NodeProcessor() : RigProcessor ("node", "Node", 1, 1, Bypass::none) {}

private:
    void render (juce::AudioBuffer<float>&) override {}
};

/** Changes the level, or cuts the signal off. */
class VolumeProcessor final : public RigProcessor
{
public:
    VolumeProcessor();
    bool isMuted() const { return params[1]->on(); }

private:
    float target() const { return isMuted() ? 0.0f : SmoothGain::gainOf (*params[0]); }
    void prepare (double sampleRate, int) override { gain.reset (sampleRate, 0.02); gain.setCurrentAndTargetValue (target()); }
    void render (juce::AudioBuffer<float>&) override;
    juce::SmoothedValue<float> gain;
};

/** Cabinet impulse response from a .wav/.aif file. */
class CabProcessor final : public RigProcessor
{
public:
    CabProcessor();
    void load (const juce::File&);
    juce::File file;
    juce::String displayName() const override;
    juce::String errorText() const override { return error; }
    void writeState (juce::ValueTree&, bool) override;
    void readState (const juce::ValueTree&) override;

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    bool runsWhileBypassed() const override { return true; }
    juce::dsp::Convolution convolution;
    std::atomic<bool> loaded { false };
    std::atomic<float> makeUp { 1.0f };
    juce::String error;
    SmoothGain level;
    Biquad lowCut[2], highCut[2];
    float lastLow = 0, lastHigh = 0;
};
