#pragma once

#include "Processors.h"

#include <bitset>

/** Everything that MIDI devices send, except system exclusive data: written by the threads of
    the devices, read by the audio thread. Each reader has a place of its own. */
class MidiStream
{
public:
    struct Event
    {
        double time;                // in milliseconds, see Time::getMillisecondCounterHiRes()
        int device;
        int size;                   // 0: the device is gone, and with it the hands on its keys
        juce::uint8 data[3];
    };

    /** The same name always has the same number. Not for the audio thread. */
    int numberOf (const juce::String& device);
    void add (int device, const juce::MidiMessage&);
    void lost (int device) { write (device, 0, nullptr, juce::Time::getMillisecondCounterHiRes()); }

    juce::uint32 position() const { return count.load (std::memory_order_acquire); }
    /** True if so much has come since then that some of it is gone. Then it goes on with what is left. */
    bool catchUp (juce::uint32& from) const
    {
        const auto end = position();
        if (end - from <= size / 2)
            return false;
        from = end - size / 2;
        return true;
    }
    /** Until `use` returns false: then that one is read again the next time. */
    template <typename F> void read (juce::uint32& from, F&& use) const
    {
        for (const auto end = position(); from != end; ++from)
        {
            const auto m = messages[from % size].load (std::memory_order_relaxed);
            if (! use (Event { times[from % size].load (std::memory_order_relaxed), (int) (m >> 32), (int) (m >> 24) & 3,
                               { (juce::uint8) m, (juce::uint8) (m >> 8), (juce::uint8) (m >> 16) } }))
                break;
        }
    }

private:
    void write (int device, int length, const juce::uint8* data, double time);

    static constexpr juce::uint32 size = 2048;
    std::array<std::atomic<juce::uint64>, size> messages {};
    std::array<std::atomic<double>, size> times {};
    std::atomic<juce::uint32> count { 0 };
    juce::CriticalSection writers;      // the audio thread only reads
    juce::StringArray names;
};

/** Tells blocks when the samples that they are asked for were played on the keys. */
struct RigPlayHead : juce::AudioPlayHead
{
    double began = 0;       // milliseconds
};

/** What is held down at the moment, so that nothing sounds forever when its end gets lost on the way:
    because a cable was pulled out, a device unplugged, or a switch turned off. */
class HeldMidi
{
public:
    enum Kind { notes, pedals, bend, modulation, touch, numKinds };
    void follow (const juce::uint8* data, int size) noexcept;
    void release (Kind, juce::MidiBuffer&, int at);
    void releaseAll (juce::MidiBuffer& b, int at)
    {
        for (int k = 0; k < numKinds; ++k)
            release ((Kind) k, b, at);
    }

private:
    static constexpr juce::uint8 pedalNumbers[] = { 64, 66, 67, 69 };
    std::array<std::bitset<128>, 16> keys, pressed;     // pressed: with a pressure of their own
    std::array<std::bitset<4>, 16> feet;
    std::bitset<16> bent, modulated, blown, touched;
};

//==============================================================================
/** Hands on what one MIDI device sends, or all of them. */
class MidiInputProcessor final : public RigProcessor
{
public:
    MidiInputProcessor();
    static inline MidiStream stream;

    juce::String getDevice() const { return device; }       // empty: all
    void setDevice (const juce::String&);
    void writeState (juce::ValueTree&, bool) override;
    void readState (const juce::ValueTree&) override;

private:
    void prepare (double, int) override;
    void handleMidi (juce::MidiBuffer&, int) override;
    void render (juce::AudioBuffer<float>&) override {}

    juce::String device;
    std::atomic<int> number { -1 };
    std::array<HeldMidi, 16> held;      // for each device: when one goes, the others stay
    juce::uint32 readTo;
    double rate = 48000;
    int heardNumber = -1, heardChannel = 0;
};

/** Lets through what is switched on. */
class MidiFilterProcessor final : public RigProcessor
{
public:
    MidiFilterProcessor();

    struct Group { const char *id, *name, *tip; };
    enum { notes, pedals, bend, modulation, touch, volume, sound, otherControls, program, transport, numGroups };
    static const std::array<Group, numGroups> groups;
    /** -1: always passes, such as "all notes off". */
    static int groupOf (const juce::uint8* data) noexcept;

private:
    void prepare (double, int) override { kept.ensureSize (4096); requestRelease(); }
    void handleMidi (juce::MidiBuffer&, int) override;
    void render (juce::AudioBuffer<float>&) override {}

    HeldMidi held;
    juce::MidiBuffer kept;
    std::array<bool, numGroups> passed {};
};
