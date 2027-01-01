#include "Processors.h"

#include <complex>

using juce::AudioBuffer;
using juce::String;
using juce::ValueTree;

//==============================================================================
String Param::text() const
{
    const auto v = get();

    if (! choices.isEmpty())
        return choices[juce::roundToInt (v)];
    if (toggle)
        return on() ? "on" : "off";
    if (unit == "dB")
        return v <= min ? String ("-inf dB") : (v > 0.04f ? "+" : "") + String (v, 1) + " dB";
    if (unit == "px")
        return String (v, 1) + " px";
    if (unit == "Hz")
        return v >= 1000 ? String (v / 1000, 1) + " kHz" : String (juce::roundToInt (v)) + " Hz";
    if (unit == "pan")
        return std::abs (v) < 0.01f ? String ("C") : (v < 0 ? "L" : "R") + String (juce::roundToInt (std::abs (v) * 100));

    return String (juce::roundToInt (v)) + (unit.isEmpty() ? String() : " " + unit);
}

void Biquad::lowpass (double sampleRate, double hz, double q)
{
    const auto w = juce::MathConstants<double>::twoPi * juce::jmin (hz, sampleRate * 0.49) / sampleRate;
    const auto c = std::cos (w), alpha = std::sin (w) / (2 * q), a0 = 1 + alpha;
    b0 = (1 - c) / 2 / a0;  b1 = (1 - c) / a0;  b2 = b0;
    a1 = -2 * c / a0;       a2 = (1 - alpha) / a0;
}

void Biquad::highpass (double sampleRate, double hz, double q)
{
    const auto w = juce::MathConstants<double>::twoPi * juce::jmin (hz, sampleRate * 0.49) / sampleRate;
    const auto c = std::cos (w), alpha = std::sin (w) / (2 * q), a0 = 1 + alpha;
    b0 = (1 + c) / 2 / a0;  b1 = -(1 + c) / a0;  b2 = b0;
    a1 = -2 * c / a0;       a2 = (1 - alpha) / a0;
}

//==============================================================================
juce::AudioProcessor::BusesProperties RigProcessor::busesFor (int ins, int outs)
{
    BusesProperties b;
    if (ins > 0)   b = b.withInput  ("In",  juce::AudioChannelSet::discreteChannels (ins));
    if (outs > 0)  b = b.withOutput ("Out", juce::AudioChannelSet::discreteChannels (outs));
    return b;
}

RigProcessor::RigProcessor (String kindToUse, String titleToUse, int inPorts, int outPorts, Bypass mode,
                            int hiddenIns, int hiddenOuts, bool receivesMidi, bool sendsMidi)
    : AudioProcessor (busesFor (inPorts * 2 + hiddenIns, outPorts * 2 + hiddenOuts)),
      kind (std::move (kindToUse)), title (std::move (titleToUse)),
      midiIn (receivesMidi), midiOut (sendsMidi), numInPorts (inPorts + (receivesMidi ? 1 : 0)), numOutPorts (outPorts + (sendsMidi ? 1 : 0)),
      bypassMode (mode), outlines ((size_t) numOutPorts)
{
}

Param* RigProcessor::param (juce::StringRef id) const
{
    for (auto& p : params)
        if (p->id == id)
            return p.get();
    return nullptr;
}

Param& RigProcessor::addParam (String id, String name, String unit, float min, float max, float def)
{
    auto p = std::make_unique<Param>();
    p->id = std::move (id);  p->name = std::move (name);  p->unit = std::move (unit);
    p->min = min;  p->max = max;  p->def = def;  p->value = def;
    params.push_back (std::move (p));
    return *params.back();
}

Param& RigProcessor::addParam (String id, String name, String unit, float min, float max, float def, float mid)
{
    auto& p = addParam (std::move (id), std::move (name), std::move (unit), min, max, def);
    p.mid = mid;
    p.skewed = true;
    return p;
}

Param& RigProcessor::addToggle (String id, String name, bool def)
{
    auto& p = addParam (std::move (id), std::move (name), {}, 0, 1, def ? 1.0f : 0.0f);
    p.toggle = true;
    return p;
}

Param& RigProcessor::addChoice (String id, String name, juce::StringArray choices, int def)
{
    auto& p = addParam (std::move (id), std::move (name), {}, 0, (float) choices.size() - 1, (float) def);
    p.choices = std::move (choices);
    return p;
}

void RigProcessor::writeState (ValueTree& t, bool)
{
    t.setProperty (ids::kind, kind, nullptr);
    t.setProperty (ids::bypass, bypassed.load(), nullptr);
    for (auto& p : params)
        t.setProperty (juce::Identifier ("p_" + p->id), p->get(), nullptr);
}

void RigProcessor::readState (const ValueTree& t)
{
    bypassed = bypassMode != Bypass::none && (bool) t.getProperty (ids::bypass, false);

    for (auto& p : params)
    {
        const auto v = (float) t.getProperty (juce::Identifier ("p_" + p->id), p->def);
        p->value = std::isfinite (v) ? juce::jlimit (p->min, p->max, v) : p->def;
    }
}

void RigProcessor::setLatency (int samples)
{
    samples = juce::jmax (0, samples);
    dryDelay = juce::jmin (samples, dryRingSize - kMaxBlock - 1);

    if (samples != getLatencySamples())
    {
        setLatencySamples (samples);
        latencyChanged = true;
    }
}

static constexpr int pulseStep = 32;

void RigProcessor::prepareToPlay (double sampleRate, int maxBlock)
{
    pulse = 0;
    pulseFade = (float) std::exp (-pulseStep / (0.02 * sampleRate));
    if (bypassMode == Bypass::dry && getTotalNumOutputChannels() > 1)
    {
        dryRing.setSize (2, dryRingSize);
        dry.setSize (2, maxBlock);
        dryRing.clear();
    }

    for (auto& o : outlines)
        o.prepare (sampleRate);
    dryWrite = 0;
    wet.reset (sampleRate, 0.015);
    wet.setCurrentAndTargetValue (bypassMode != Bypass::none && isOff() ? 0.0f : 1.0f);
    prepare (sampleRate, maxBlock);
}

void Outline::add (const float* l, const float* r, int n) noexcept
{
    for (int done = 0; done < n;)
    {
        const auto some = juce::jlimit (1, n - done, (int) std::ceil (left));
        for (auto* channel : { l, r })
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax (channel + done, some);
            low = juce::jmin (low, range.getStart());
            high = juce::jmax (high, range.getEnd());
        }
        done += some;
        left -= some;
        if (left <= 0)
        {
            const auto at = count.load (std::memory_order_relaxed);
            lows[at % size].store (low, std::memory_order_relaxed);
            highs[at % size].store (high, std::memory_order_relaxed);
            count.store (at + 1, std::memory_order_release);
            left += perPair;
            low = high = 0;
        }
    }
}

static float peakOf (const AudioBuffer<float>& b, int channels)
{
    float peak = 0;
    for (int c = 0; c < juce::jmin (channels, b.getNumChannels()); ++c)
        peak = juce::jmax (peak, b.getMagnitude (c, 0, b.getNumSamples()));
    return peak;
}

static void raisePeak (std::atomic<float>& meter, float peak)
{
    if (peak > meter.load (std::memory_order_relaxed))
        meter.store (peak, std::memory_order_relaxed);
}

/** What travels along a MIDI cable, as if it were sound: a short pulse for each message. */
void RigProcessor::showMidi (const juce::MidiBuffer& midi, int n) noexcept
{
    auto next = midi.begin();
    float highest = 0;
    for (int done = 0; done < n; done += pulseStep)
    {
        for (; next != midi.end() && (*next).samplePosition < done + pulseStep; ++next)
        {
            const auto m = *next;
            if (m.data[0] == 0xf8)
                continue;           // the clock ticks all the time
            juce::uint32 packed = 0;
            for (int i = 0; i < juce::jmin (3, m.numBytes); ++i)
                packed |= (juce::uint32) m.data[i] << (8 * i);
            lastMidi.store (packed, std::memory_order_relaxed);
            const auto status = m.data[0] & 0xf0;
            const bool pressed = status == 0x90 && m.numBytes > 2 && m.data[2] > 0;
            if (pressed || (status != 0x80 && status != 0x90))
                pulse = juce::jmax (pulse, pressed ? 0.2f + 0.6f * (float) m.data[2] / 127.0f : 0.2f);
        }
        highest = juce::jmax (highest, pulse);
        float up[pulseStep], down[pulseStep];
        const auto some = juce::jmin (pulseStep, n - done);
        juce::FloatVectorOperations::fill (up, pulse, some);
        juce::FloatVectorOperations::fill (down, -pulse, some);
        outlines.back().add (up, down, some);
        pulse = pulse < 0.005f ? 0.0f : pulse * pulseFade;
    }
    raisePeak (outPeak, highest);
}

void RigProcessor::processBlock (AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const auto n = buffer.getNumSamples();
    if (n == 0)
        return;

    if (midiIn || midiOut)
        handleMidi (midi, n);
    if (midiOut)                    // these blocks have no sound
    {
        showMidi (midi, n);
        return;
    }

    raisePeak (inPeak, peakOf (buffer, getTotalNumInputChannels()));

    if (bypassMode == Bypass::dry)
    {
        const auto delay = dryDelay.load (std::memory_order_relaxed);
        for (int c = 0; c < 2; ++c)
        {
            const auto* in = buffer.getReadPointer (c);
            auto* ring = dryRing.getWritePointer (c);
            auto* out = dry.getWritePointer (c);

            for (int i = 0; i < n; ++i)
            {
                ring[(dryWrite + i) & (dryRingSize - 1)] = in[i];
                out[i] = ring[(dryWrite + i - delay) & (dryRingSize - 1)];
            }
        }
        dryWrite = (dryWrite + n) & (dryRingSize - 1);
    }

    wet.setTargetValue (bypassMode != Bypass::none && isOff() ? 0.0f : 1.0f);

    const bool audible = wet.isSmoothing() || wet.getTargetValue() > 0;
    if (audible || runsWhileBypassed())
        render (buffer);

    if (! audible || wet.isSmoothing())
    {
        for (int i = 0; i < n; ++i)
        {
            const auto w = wet.getNextValue();
            for (int c = 0; c < juce::jmin (2, buffer.getNumChannels()); ++c)
            {
                auto& s = buffer.getWritePointer (c)[i];
                const auto d = bypassMode == Bypass::dry ? dry.getReadPointer (c)[i] : 0.0f;
                s = audible ? d + w * (s - d) : d;
            }
        }
    }

    // One misbehaving plugin must not poison everything after it with NaNs.
    const auto outs = juce::jmin (getTotalNumOutputChannels(), buffer.getNumChannels());
    for (int c = 0; c < outs; ++c)
    {
        auto* d = buffer.getWritePointer (c);
        bool finite = true;
        for (int i = 0; i < n; ++i)
            finite = finite && std::abs (d[i]) < 1.0e6f;    // false for NaN too
        if (! finite)
            juce::FloatVectorOperations::clear (d, n);
    }

    raisePeak (outPeak, peakOf (buffer, outs));
    for (size_t port = 0; port < outlines.size(); ++port)
        if (const auto c = (int) port * 2; c + 1 < buffer.getNumChannels())
            outlines[port].add (buffer.getReadPointer (c), buffer.getReadPointer (c + 1), n);
}

//==============================================================================
InputProcessor::InputProcessor() : RigProcessor ("input", "Input", 0, 1, Bypass::mute, 2, 0)
{
    addParam ("level", "Level", "dB", -60, 24, 0, -6);
}

void InputProcessor::writeState (ValueTree& t, bool heavy)
{
    RigProcessor::writeState (t, heavy);
    t.setProperty (ids::left, left, nullptr);
    t.setProperty (ids::right, right, nullptr);
}

void InputProcessor::readState (const ValueTree& t)
{
    RigProcessor::readState (t);
    left  = juce::jmax (-1, (int) t.getProperty (ids::left, 0));
    right = juce::jmax (-1, (int) t.getProperty (ids::right, 0));
}

void InputProcessor::prepare (double sampleRate, int) { level.prepare (sampleRate, *params[0]); }

void InputProcessor::render (AudioBuffer<float>& b)
{
    level.update (*params[0]);
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const auto g = level.next();
        b.getWritePointer (0)[i] *= g;
        b.getWritePointer (1)[i] *= g;
    }
}

//==============================================================================
OutputProcessor::OutputProcessor() : RigProcessor ("output", "Output", 3, 0, Bypass::mute, 0, 2)
{
    addParam ("level", "Level", "dB", -60, 12, 0, -10);
    addToggle ("mono", "Mono sum", false);
}

void OutputProcessor::writeState (ValueTree& t, bool heavy)
{
    RigProcessor::writeState (t, heavy);
    t.setProperty (ids::left, left, nullptr);
    t.setProperty (ids::right, right, nullptr);
    t.setProperty (ids::device, device, nullptr);
}

void OutputProcessor::readState (const ValueTree& t)
{
    RigProcessor::readState (t);
    left   = juce::jmax (-1, (int) t.getProperty (ids::left, 0));
    right  = juce::jmax (-1, (int) t.getProperty (ids::right, 1));
    device = t.getProperty (ids::device).toString();
}

void OutputProcessor::prepare (double sampleRate, int)
{
    level.prepare (sampleRate, *params[0]);
    limiterGain = 1;
    limiterRelease = (float) std::exp (-1.0 / (0.12 * sampleRate));
}

void OutputProcessor::render (AudioBuffer<float>& b)
{
    constexpr float ceiling = 0.98f;
    level.update (*params[0]);
    const bool mono = params[1]->on();
    auto *l = b.getWritePointer (0), *r = b.getWritePointer (1);
    const auto *onlyL = b.getReadPointer (2), *onlyR = b.getReadPointer (4);
    const auto *onlyL2 = b.getReadPointer (3), *onlyR2 = b.getReadPointer (5);
    bool limited = false;

    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const auto g = level.next();
        auto a = (l[i] + 0.5f * (onlyL[i] + onlyL2[i])) * g;
        auto c = (r[i] + 0.5f * (onlyR[i] + onlyR2[i])) * g;
        if (mono)
            a = c = 0.5f * (a + c);

        // Protects ears and speakers: instant attack, slow release.
        limiterGain = 1.0f - (1.0f - limiterGain) * limiterRelease;
        const auto peak = juce::jmax (std::abs (a), std::abs (c));
        if (peak * limiterGain > ceiling)
        {
            limiterGain = ceiling / peak;
            limited = true;
        }

        l[i] = a * limiterGain;
        r[i] = c * limiterGain;
    }

    // A NaN from upstream would otherwise stay in the gain forever.
    if (! std::isfinite (limiterGain))
        limiterGain = 1;
    if (limited)
        limiting = true;
}

//==============================================================================
SplitProcessor::SplitProcessor() : RigProcessor ("split", "Split", 1, 2, Bypass::none)
{
    addChoice ("mode", "Mode", { "Copy to A + B", "Left A / Right B", "Lows A / Highs B" }, 0);
    addParam ("a", "A", "dB", -60, 12, 0, -10);
    addParam ("b", "B", "dB", -60, 12, 0, -10);
    addParam ("freq", "X-over", "Hz", 60, 6000, 500, 500);
}

void SplitProcessor::prepare (double sampleRate, int)
{
    levelA.prepare (sampleRate, *params[1]);
    levelB.prepare (sampleRate, *params[2]);
    lastFreq = 0;
    for (int c = 0; c < 2; ++c)
        for (int s = 0; s < 2; ++s)
        {
            low[c][s].reset();
            high[c][s].reset();
        }
}

void SplitProcessor::render (AudioBuffer<float>& b)
{
    const auto mode = juce::roundToInt (params[0]->get());
    levelA.update (*params[1]);
    levelB.update (*params[2]);

    if (const auto f = params[3]->get(); ! juce::exactlyEqual (f, lastFreq))
    {
        lastFreq = f;
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 2; ++s)     // two Butterworth stages = Linkwitz-Riley 24 dB/oct
            {
                low[c][s].lowpass (getSampleRate(), f);
                high[c][s].highpass (getSampleRate(), f);
            }
    }

    auto *a0 = b.getWritePointer (0), *a1 = b.getWritePointer (1);
    auto *b0 = b.getWritePointer (2), *b1 = b.getWritePointer (3);

    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const auto ga = levelA.next(), gb = levelB.next();
        const auto l = a0[i], r = a1[i];
        float x[4] = { l, r, l, r };

        if (mode == 1)
        {
            x[1] = l;
            x[2] = r;
        }
        else if (mode == 2)
        {
            x[0] = low[0][1].process (low[0][0].process (l));
            x[1] = low[1][1].process (low[1][0].process (r));
            x[2] = high[0][1].process (high[0][0].process (l));
            x[3] = high[1][1].process (high[1][0].process (r));
        }

        a0[i] = x[0] * ga;  a1[i] = x[1] * ga;
        b0[i] = x[2] * gb;  b1[i] = x[3] * gb;
    }
}

//==============================================================================
MixProcessor::MixProcessor (int inputs)
    : RigProcessor ("mix" + String (inputs), "Mix", inputs, 1, Bypass::none)
{
    for (int i = 1; i <= inputs; ++i)
    {
        const String n (i);
        Strip s;
        s.level  = &addParam ("level" + n, "Level " + n, "dB", -60, 12, 0, -10);
        s.pan    = &addParam ("pan" + n, "Pan " + n, "pan", -1, 1, 0);
        s.invert = &addToggle ("invert" + n, "Invert " + n, false);
        strips.push_back (s);
    }
    addParam ("master", "Out", "dB", -60, 12, 0, -10);
}

void MixProcessor::updateStrip (Strip& s, bool jump)
{
    const auto g = SmoothGain::gainOf (*s.level) * (s.invert->on() ? -1.0f : 1.0f);
    const auto pan = s.pan->get();
    const auto l = g * juce::jmin (1.0f, 1.0f - pan), r = g * juce::jmin (1.0f, 1.0f + pan);

    if (jump)
    {
        s.l.setCurrentAndTargetValue (l);
        s.r.setCurrentAndTargetValue (r);
    }
    else
    {
        s.l.setTargetValue (l);
        s.r.setTargetValue (r);
    }
}

void MixProcessor::prepare (double sampleRate, int maxBlock)
{
    sum.setSize (2, maxBlock);
    master.prepare (sampleRate, *params.back());
    for (auto& s : strips)
    {
        s.l.reset (sampleRate, 0.02);
        s.r.reset (sampleRate, 0.02);
        updateStrip (s, true);
    }
}

void MixProcessor::render (AudioBuffer<float>& b)
{
    const auto n = b.getNumSamples();
    sum.clear();
    auto *l = sum.getWritePointer (0), *r = sum.getWritePointer (1);

    for (size_t k = 0; k < strips.size(); ++k)
    {
        auto& s = strips[k];
        updateStrip (s, false);
        const auto *inL = b.getReadPointer ((int) k * 2), *inR = b.getReadPointer ((int) k * 2 + 1);
        for (int i = 0; i < n; ++i)
        {
            l[i] += inL[i] * s.l.getNextValue();
            r[i] += inR[i] * s.r.getNextValue();
        }
    }

    master.update (*params.back());
    auto *outL = b.getWritePointer (0), *outR = b.getWritePointer (1);
    for (int i = 0; i < n; ++i)
    {
        const auto g = master.next();
        outL[i] = l[i] * g;
        outR[i] = r[i] * g;
    }
}

//==============================================================================
SwitchProcessor::SwitchProcessor (bool in)
    : RigProcessor (in ? "switchin" : "switchout", in ? "Input switch" : "Output switch",
                    in ? positions : 1, in ? 1 : positions, Bypass::none),
      choosesInput (in)
{
    addChoice ("position", "Position", { "1", "2", "3", "4" }, 0);
}

void SwitchProcessor::prepare (double sampleRate, int)
{
    for (int k = 0; k < positions; ++k)
    {
        gains[k].reset (sampleRate, 0.01);
        gains[k].setCurrentAndTargetValue (k == position() ? 1.0f : 0.0f);
    }
}

void SwitchProcessor::render (AudioBuffer<float>& b)
{
    const auto chosen = position();
    for (int k = 0; k < positions; ++k)
        gains[k].setTargetValue (k == chosen ? 1.0f : 0.0f);

    float* d[positions * 2];
    for (int c = 0; c < positions * 2; ++c)
        d[c] = b.getWritePointer (c);

    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        float l = 0, r = 0;
        if (choosesInput)
        {
            for (int k = 0; k < positions; ++k)
            {
                const auto g = gains[k].getNextValue();
                l += g * d[k * 2][i];
                r += g * d[k * 2 + 1][i];
            }
            d[0][i] = l;
            d[1][i] = r;
        }
        else
        {
            l = d[0][i];
            r = d[1][i];
            for (int k = 0; k < positions; ++k)
            {
                const auto g = gains[k].getNextValue();
                d[k * 2][i] = g * l;
                d[k * 2 + 1][i] = g * r;
            }
        }
    }
}

//==============================================================================
VolumeProcessor::VolumeProcessor() : RigProcessor ("volume", "Volume", 1, 1, Bypass::dry)
{
    addParam ("level", "Level", "dB", -60, 24, 0, -6);
    addToggle ("mute", "Mute", false);
}

void VolumeProcessor::render (AudioBuffer<float>& b)
{
    gain.setTargetValue (target());
    gain.applyGain (b, b.getNumSamples());
}

//==============================================================================
GateProcessor::GateProcessor() : RigProcessor ("gate", "Noise gate", 1, 1, Bypass::dry)
{
    addParam ("threshold", "Threshold", "dB", -90, -10, -60);
    addParam ("release", "Release", "ms", 10, 800, 120, 120);
}

void GateProcessor::prepare (double, int)
{
    envelope = gain = 0;
    hold = 0;
    open = false;
}

void GateProcessor::render (AudioBuffer<float>& b)
{
    const auto sr = (float) getSampleRate();
    const auto openAt = juce::Decibels::decibelsToGain (params[0]->get(), -120.0f);
    const auto closeAt = openAt * 0.5f;     // 6 dB of hysteresis stops chattering
    const auto decay = std::exp (-1.0f / (0.012f * sr));
    const auto attack = 1.0f - std::exp (-1.0f / (0.0008f * sr));
    const auto release = 1.0f - std::exp (-1.0f / (params[1]->get() * 0.00035f * sr));
    const auto holdSamples = (int) (0.04f * sr);
    auto *l = b.getWritePointer (0), *r = b.getWritePointer (1);

    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        envelope = juce::jmax (std::abs (l[i]), std::abs (r[i]), envelope * decay);

        if (envelope >= openAt)
        {
            open = true;
            hold = holdSamples;
        }
        else if (envelope < closeAt)
        {
            if (hold > 0)
                --hold;
            else
                open = false;
        }

        gain += ((open ? 1.0f : 0.0f) - gain) * (open ? attack : release);
        l[i] *= gain;
        r[i] *= gain;
    }
}

//==============================================================================
CabProcessor::CabProcessor() : RigProcessor ("cab", "Cab IR", 1, 1, Bypass::dry)
{
    addParam ("low", "Low cut", "Hz", 20, 500, 20, 100);
    addParam ("high", "High cut", "Hz", 2000, 20000, 20000, 8000);
    addParam ("level", "Level", "dB", -60, 24, 0, -6);
}

String CabProcessor::displayName() const
{
    return file == juce::File() ? title : file.getFileNameWithoutExtension();
}

/** JUCE scales an impulse response to a fixed energy over all frequencies, far below
    unity. This returns the gain that makes the guitar range (80 Hz - 5 kHz) as loud
    with the cabinet as without it. */
static float makeUpGain (const AudioBuffer<float>& ir, double sampleRate)
{
    double loudest = 0, inBand = 0;

    for (int c = 0; c < ir.getNumChannels(); ++c)
    {
        const auto* d = ir.getReadPointer (c);
        double energy = 0;
        for (int i = 0; i < ir.getNumSamples(); ++i)
            energy += (double) d[i] * d[i];
        if (energy <= loudest)
            continue;
        loudest = energy;
        inBand = 0;

        constexpr int bands = 40;
        for (int k = 0; k < bands; ++k)
        {
            const auto hz = 80.0 * std::pow (5000.0 / 80.0, (k + 0.5) / bands);
            const auto turn = std::polar (1.0, -juce::MathConstants<double>::twoPi * hz / sampleRate);
            std::complex<double> phase { 1, 0 }, sum;
            for (int i = 0; i < ir.getNumSamples(); ++i)
            {
                sum += (double) d[i] * phase;
                phase *= turn;
            }
            inBand += std::norm (sum) / bands;
        }
    }

    // Only the part of the spectrum below 24 kHz survives in a normal device.
    const auto white = loudest * juce::jmax (1.0, sampleRate / 48000.0);
    return inBand > 0 ? (float) juce::jlimit (0.5, 32.0, 8.0 * std::sqrt (white / inBand)) : 8.0f;
}

void CabProcessor::load (const juce::File& f)
{
    file = f;
    error.clear();

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));

    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        error = f.existsAsFile() ? "Not a readable audio file" : "File not found";
        loaded = false;
        return;
    }

    // Longer files are reverbs or mistakes; 2 s keeps the CPU load bounded.
    const auto length = (int) juce::jmin ((juce::int64) (reader->sampleRate * 2.0), reader->lengthInSamples);
    AudioBuffer<float> ir ((int) juce::jmin (2u, reader->numChannels), length);
    reader->read (&ir, 0, length, 0, true, true);

    if (ir.getMagnitude (0, length) <= 0)
    {
        error = "This file is silent";
        loaded = false;
        return;
    }

    makeUp = makeUpGain (ir, reader->sampleRate);
    const bool stereo = ir.getNumChannels() > 1;
    convolution.loadImpulseResponse (std::move (ir), reader->sampleRate,
                                     stereo ? juce::dsp::Convolution::Stereo::yes : juce::dsp::Convolution::Stereo::no,
                                     juce::dsp::Convolution::Trim::yes, juce::dsp::Convolution::Normalise::yes);
    loaded = true;
}

void CabProcessor::writeState (ValueTree& t, bool heavy)
{
    RigProcessor::writeState (t, heavy);
    t.setProperty (ids::file, file.getFullPathName(), nullptr);
}

void CabProcessor::readState (const ValueTree& t)
{
    RigProcessor::readState (t);
    const auto path = t.getProperty (ids::file).toString();

    if (path.isEmpty())
    {
        file = juce::File();
        error.clear();
        loaded = false;
    }
    else if (path != file.getFullPathName() && juce::File::isAbsolutePath (path))
    {
        load (juce::File (path));
    }
}

void CabProcessor::prepare (double sampleRate, int maxBlock)
{
    convolution.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    level.prepare (sampleRate, *params[2]);
    lastLow = lastHigh = 0;
    for (int c = 0; c < 2; ++c)
    {
        lowCut[c].reset();
        highCut[c].reset();
    }
}

void CabProcessor::render (AudioBuffer<float>& b)
{
    if (loaded)
    {
        auto block = juce::dsp::AudioBlock<float> (b).getSubsetChannelBlock (0, 2);
        convolution.process (juce::dsp::ProcessContextReplacing<float> (block));
        block.multiplyBy (makeUp.load (std::memory_order_relaxed));
    }

    const auto low = params[0]->get(), high = params[1]->get();
    if (! juce::exactlyEqual (low, lastLow) || ! juce::exactlyEqual (high, lastHigh))
    {
        for (int c = 0; c < 2; ++c)
        {
            lowCut[c].highpass (getSampleRate(), low);
            highCut[c].lowpass (getSampleRate(), high);
        }
        lastLow = low;
        lastHigh = high;
    }

    level.update (*params[2]);
    const bool useLow = low > params[0]->min + 0.5f, useHigh = high < params[1]->max - 5.0f;

    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const auto g = level.next();
        for (int c = 0; c < 2; ++c)
        {
            auto& s = b.getWritePointer (c)[i];
            if (useLow)   s = lowCut[c].process (s);
            if (useHigh)  s = highCut[c].process (s);
            s *= g;
        }
    }
}
