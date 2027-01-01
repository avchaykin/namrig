#include "Midi.h"

using juce::MidiBuffer;
using juce::String;
using juce::uint8;
using juce::ValueTree;

//==============================================================================
int MidiStream::numberOf (const String& device)
{
    const juce::ScopedLock sl (writers);
    names.addIfNotAlreadyThere (device);
    return names.indexOf (device);
}

void MidiStream::add (int device, const juce::MidiMessage& m)
{
    const auto length = m.getRawDataSize();
    const auto* data = m.getRawData();
    // "Active sensing" comes several times a second, and a synthesizer that misses one falls silent.
    if (length < 1 || length > 3 || data[0] < 0x80 || data[0] == 0xf0 || data[0] == 0xfe)
        return;
    // Never in the future: everything else would have to wait for it. And not much in the past: JUCE's time
    // stamps start again from 0 after 50 days, and on Windows they are late by the time a device took to open.
    const auto now = juce::Time::getMillisecondCounterHiRes(), time = m.getTimeStamp() * 1000;
    write (device, length, data, time > now - 100 && time < now ? time : now);
}

void MidiStream::write (int device, int length, const uint8* data, double time)
{
    auto m = (juce::uint64) (juce::uint32) device << 32 | (juce::uint64) length << 24;
    for (int i = 0; i < length; ++i)
        m |= (juce::uint64) data[i] << (8 * i);

    const juce::ScopedLock sl (writers);
    const auto at = count.load (std::memory_order_relaxed);
    messages[at % size].store (m, std::memory_order_relaxed);
    times[at % size].store (time, std::memory_order_relaxed);
    count.store (at + 1, std::memory_order_release);
}

//==============================================================================
void HeldMidi::follow (const uint8* d, int size) noexcept
{
    if (size < 2 || d[0] < 0x80 || d[0] >= 0xf0)
        return;
    const auto channel = (size_t) (d[0] & 15);
    const auto first = d[1] & 127, second = size > 2 ? d[2] & 127 : 0;
    switch (d[0] & 0xf0)
    {
        case 0x80:
        case 0x90:
            keys[channel].set ((size_t) first, (d[0] & 0xf0) == 0x90 && second > 0);
            pressed[channel].reset ((size_t) first);
            break;
        case 0xa0:  pressed[channel].set ((size_t) first, second > 0); break;
        case 0xd0:  touched.set (channel, first > 0); break;
        case 0xe0:  bent.set (channel, first != 0 || second != 64); break;
        case 0xb0:
            if (first == 1)
                modulated.set (channel, second > 0);
            if (first == 2)
                blown.set (channel, second > 0);
            for (size_t i = 0; i < std::size (pedalNumbers); ++i)
                if (first == pedalNumbers[i])
                    feet[channel].set (i, second > 0);
            break;
        default: break;
    }
}

void HeldMidi::release (Kind kind, MidiBuffer& b, int at)
{
    const auto send = [&] (int status, size_t channel, int first, int second)
    {
        const uint8 data[] = { (uint8) (status | (int) channel), (uint8) first, (uint8) second };
        b.addEvent (data, status == 0xd0 ? 2 : 3, at);
    };
    const auto sendAll = [&] (std::array<std::bitset<128>, 16>& set, int status, size_t c, int value)
    {
        for (size_t k = 0; set[c].any() && k < 128; ++k)
            if (set[c][k])
                send (status, c, (int) k, value);
        set[c].reset();
    };
    const auto sendOne = [&] (std::bitset<16>& set, int status, size_t c, int first, int second)
    {
        if (set[c])
            send (status, c, first, second);
        set.reset (c);
    };
    for (size_t c = 0; c < 16; ++c)
        switch (kind)
        {
            case notes:
                sendAll (keys, 0x80, c, 64);
                break;
            case pedals:
                for (size_t i = 0; i < std::size (pedalNumbers); ++i)
                    if (feet[c][i])
                        send (0xb0, c, pedalNumbers[i], 0);
                feet[c].reset();
                break;
            case bend:
                sendOne (bent, 0xe0, c, 0, 64);
                break;
            case modulation:
                sendOne (modulated, 0xb0, c, 1, 0);
                sendOne (blown, 0xb0, c, 2, 0);
                break;
            case touch:
                sendOne (touched, 0xd0, c, 0, 0);
                sendAll (pressed, 0xa0, c, 0);
                break;
            case numKinds:
                break;
        }
}

//==============================================================================
MidiInputProcessor::MidiInputProcessor()
    : RigProcessor ("midiin", "MIDI input", 0, 0, Bypass::mute, 0, 0, false, true), readTo (stream.position())
{
    juce::StringArray channels { "all" };
    for (int i = 1; i <= 16; ++i)
        channels.add (String (i));
    addChoice ("channel", "Channel", channels, 0);
}

void MidiInputProcessor::setDevice (const String& name)
{
    device = name;
    number = name.isEmpty() ? -1 : stream.numberOf (name);
}

void MidiInputProcessor::writeState (ValueTree& t, bool heavy)
{
    RigProcessor::writeState (t, heavy);
    t.setProperty (ids::device, device, nullptr);
}

void MidiInputProcessor::readState (const ValueTree& t)
{
    RigProcessor::readState (t);
    setDevice (t[ids::device].toString());
}

void MidiInputProcessor::prepare (double sampleRate, int)
{
    rate = sampleRate;
    readTo = stream.position();     // what was played while there was no sound is over
    requestRelease();
}

void MidiInputProcessor::handleMidi (MidiBuffer& midi, int n)
{
    midi.clear();
    const auto wanted = number.load (std::memory_order_relaxed);
    const auto channel = juce::roundToInt (params[0]->get());       // 0: all
    const bool off = isOff();

    const bool missed = stream.catchUp (readTo);
    if (takeRelease() || missed || off || wanted != heardNumber || channel != heardChannel)
        for (auto& h : held)
            h.releaseAll (midi, 0);
    heardNumber = wanted;
    heardChannel = channel;

    const auto* head = dynamic_cast<const RigPlayHead*> (getPlayHead());
    const auto began = head != nullptr ? head->began : juce::Time::getMillisecondCounterHiRes() - n * 1000.0 / rate;
    int at = 0;         // never before the previous one: a note must not end before it begins
    stream.read (readTo, [&] (const MidiStream::Event& e)
    {
        const auto samples = (e.time - began) * rate / 1000;
        if (samples >= n)
            return false;       // it belongs to what is played next
        if (off || (wanted >= 0 && e.device != wanted))
            return true;
        auto& hands = held[(size_t) juce::jlimit (0, (int) held.size() - 1, e.device)];
        if (e.size == 0)
        {
            hands.releaseAll (midi, at);
            return true;
        }
        if (channel > 0 && e.data[0] < 0xf0 && (e.data[0] & 15) != channel - 1)
            return true;
        if (samples < -0.5 * rate && (e.data[0] & 0xf0) == 0x90 && e.data[2] > 0)
            return true;        // the sound was interrupted: nobody wants to hear these keys now
        at = juce::jmax (at, (int) samples);
        midi.addEvent (e.data, e.size, at);
        hands.follow (e.data, e.size);
        return true;
    });
}

//==============================================================================
const std::array<MidiFilterProcessor::Group, MidiFilterProcessor::numGroups> MidiFilterProcessor::groups {{
    { "notes",     "Notes",      "Keys and pads: note on and note off" },
    { "pedals",    "Pedals",     "Sustain (cc 64), sostenuto (66), soft (67) and hold 2 (69)" },
    { "bend",      "Pitch bend", "The pitch wheel" },
    { "mod",       "Mod wheel",  "Modulation (cc 1) and breath (2)" },
    { "touch",     "Aftertouch", "Pressure on keys that are held, for all of them or for each" },
    { "volume",    "Volume, pan", "Volume (cc 7), expression (11), foot controller (4), balance (8) and pan (10)" },
    { "sound",     "Sound",      "Filter, envelope, vibrato, portamento and effects (cc 5, 65, 68, 70-79, 84, 91-95)" },
    { "other",     "Other cc",   "All other controllers, such as free knobs and buttons" },
    { "program",   "Program",    "Program change and bank select (cc 0 and 32)" },
    { "transport", "Transport",  "Start, stop, continue, clock and song position" } }};

MidiFilterProcessor::MidiFilterProcessor()
    : RigProcessor ("midifilter", "MIDI filter", 0, 0, Bypass::dry, 0, 0, true, true)
{
    for (auto& g : groups)
        addToggle (g.id, g.name, true);
    passed.fill (true);
}

int MidiFilterProcessor::groupOf (const uint8* d) noexcept
{
    switch (d[0] & 0xf0)
    {
        case 0x80: case 0x90:  return notes;
        case 0xa0: case 0xd0:  return touch;
        case 0xc0:             return program;
        case 0xe0:             return bend;
        case 0xf0:             return d[0] == 0xf1 || d[0] == 0xf2 || d[0] == 0xf3 || (d[0] >= 0xf8 && d[0] <= 0xfc) ? transport : -1;
        default: break;
    }
    const auto cc = d[1] & 127;
    if (cc >= 120)
        return -1;              // all sound off, reset, all notes off
    if (cc == 64 || cc == 66 || cc == 67 || cc == 69)
        return pedals;
    if (cc == 5 || cc == 37 || cc == 65 || cc == 68 || (cc >= 70 && cc <= 79) || cc == 84 || (cc >= 91 && cc <= 95))
        return sound;
    switch (cc < 64 ? cc % 32 : cc)         // 32 to 63 are the fine parts of 0 to 31
    {
        case 0:                                         return program;
        case 1: case 2:                                 return modulation;
        case 4: case 7: case 8: case 10: case 11:       return volume;
        default:                                        return otherControls;
    }
}

void MidiFilterProcessor::handleMidi (MidiBuffer& midi, int)
{
    kept.clear();
    if (takeRelease())
        held.releaseAll (kept, 0);

    const bool off = isOff();
    for (size_t g = 0; g < (size_t) numGroups; ++g)
    {
        const bool passes = off || params[g]->on();
        if (passed[g] && ! passes && g <= touch)        // the first groups are those that can be held
            held.release ((HeldMidi::Kind) g, kept, 0);
        passed[g] = passes;
    }
    for (const auto m : midi)
        if (const auto g = groupOf (m.data); g < 0 || passed[(size_t) g])
        {
            kept.addEvent (m.data, m.numBytes, m.samplePosition);
            held.follow (m.data, m.numBytes);
        }
    midi.clear();
    midi.addEvents (kept, 0, -1, 0);
}
static_assert ((int) HeldMidi::notes == MidiFilterProcessor::notes && (int) HeldMidi::pedals == MidiFilterProcessor::pedals
                && (int) HeldMidi::bend == MidiFilterProcessor::bend && (int) HeldMidi::modulation == MidiFilterProcessor::modulation
                && (int) HeldMidi::touch == MidiFilterProcessor::touch);
