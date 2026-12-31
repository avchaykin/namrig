#include "DeviceOut.h"

#include <cmath>

//==============================================================================
static double bessel0 (double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 30; ++k)
    {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

void DriftResampler::prepare (int channels, double source, double dest, int sourceBlock, int destBlock)
{
    sourceRate = source;
    destRate = dest;
    baseRatio = ratio = source / dest;

    // Enough for one late callback on either side, plus the filter and 4 ms of jitter.
    target = 1.5 * sourceBlock + 1.5 * destBlock * baseRatio + taps + 0.004 * source;
    target = juce::jmin (target, capacity * 0.4);
    smoothedFill = target;
    fraction = 0;
    primed = false;
    readIndex = 0;
    written = 0;
    consumed = 0;
    ring.setSize (juce::jmax (1, channels), capacity);
    ring.clear();

    // Kaiser-windowed sinc, one row per sub-sample phase. Cut off below the lower Nyquist.
    const auto cutoff = juce::jmin (1.0, dest / source) * 0.94;
    constexpr double beta = 8.0;
    kernel.resize ((size_t) (taps * (phases + 1)));

    for (int p = 0; p <= phases; ++p)
    {
        double sum = 0;
        auto* row = kernel.data() + p * taps;
        for (int t = 0; t < taps; ++t)
        {
            const auto d = t - (taps / 2 - 1) - (double) p / phases;
            const auto w = d / (taps / 2);
            const auto window = std::abs (w) >= 1 ? 0.0 : bessel0 (beta * std::sqrt (1 - w * w)) / bessel0 (beta);
            const auto a = juce::MathConstants<double>::pi * d * cutoff;
            const auto sinc = std::abs (a) < 1e-9 ? 1.0 : std::sin (a) / a;
            row[t] = (float) (sinc * window);
            sum += row[t];
        }
        for (int t = 0; t < taps; ++t)
            row[t] = (float) (row[t] / sum);
    }
}

void DriftResampler::push (const float* const* in, int numChannels, int n) noexcept
{
    const auto w = written.load (std::memory_order_relaxed);
    if (w - consumed.load (std::memory_order_acquire) + (juce::uint64) n > (juce::uint64) capacity)
        return;     // the other device has stalled

    const auto start = (int) (w & (capacity - 1));
    const auto first = juce::jmin (n, capacity - start);

    for (int c = 0; c < ring.getNumChannels(); ++c)
    {
        auto* d = ring.getWritePointer (c);
        if (c < numChannels)
        {
            juce::FloatVectorOperations::copy (d + start, in[c], first);
            juce::FloatVectorOperations::copy (d, in[c] + first, n - first);
        }
        else
        {
            juce::FloatVectorOperations::clear (d + start, first);
            juce::FloatVectorOperations::clear (d, n - first);
        }
    }

    written.store (w + (juce::uint64) n, std::memory_order_release);
}

void DriftResampler::pull (float* const* out, int numChannels, int n) noexcept
{
    const auto available = written.load (std::memory_order_acquire);
    auto fill = (double) (available - readIndex) - fraction;

    if (! primed && fill >= target)
    {
        primed = true;
        smoothedFill = target;
        readIndex = available - (juce::uint64) target;  // start with exactly the wanted latency
        fraction = 0;
        fill = target;
    }
    else if (primed && fill > target * 3 + 0.05 * sourceRate)
    {
        // This device stalled for a while: jump forward instead of staying late.
        readIndex = available - (juce::uint64) target;
        fraction = 0;
        fill = smoothedFill = target;
    }

    int done = 0;

    if (primed)
    {
        // The fill level is a sawtooth; its slow average shows the clock drift.
        const auto alpha = 1.0 - std::exp (-n / (1.0 * destRate));
        smoothedFill += alpha * (fill - smoothedFill);
        const auto error = (smoothedFill - target) / sourceRate;                // seconds
        ratio = baseRatio * (1.0 + juce::jlimit (-0.005, 0.005, error * 0.25));

        const auto channels = juce::jmin (numChannels, ring.getNumChannels());

        for (; done < n; ++done)
        {
            if (readIndex + (juce::uint64) taps > available)
            {
                primed = false;     // ran dry: play silence until the buffer is filled again
                ++underrunCount;
                break;
            }

            const auto position = fraction * phases;
            const auto phase = (int) position;
            const auto blend = (float) (position - phase);
            const auto *k0 = kernel.data() + phase * taps, *k1 = k0 + taps;

            float k[taps];
            for (int t = 0; t < taps; ++t)
                k[t] = k0[t] + blend * (k1[t] - k0[t]);

            for (int c = 0; c < channels; ++c)
            {
                const auto* d = ring.getReadPointer (c);
                float sum = 0;
                for (int t = 0; t < taps; ++t)
                    sum += k[t] * d[(readIndex + (juce::uint64) t) & (capacity - 1)];
                out[c][done] = sum;
            }

            fraction += ratio;
            const auto whole = (int) fraction;
            readIndex += (juce::uint64) whole;
            fraction -= whole;
        }

        for (int c = channels; c < numChannels; ++c)
            juce::FloatVectorOperations::clear (out[c], done);
    }

    for (int c = 0; c < numChannels; ++c)
        juce::FloatVectorOperations::clear (out[c] + done, n - done);

    consumed.store (readIndex, std::memory_order_release);
}

//==============================================================================
juce::String DeviceOut::open (juce::AudioIODeviceType& type, const juce::String& name, double rate, int block)
{
    close();
    sourceRate = rate;
    sourceBlock = block;
    failed = false;

    if (! type.getDeviceNames (false).contains (name))
        return "Not connected";

    device.reset (type.createDevice (name, {}));
    if (device == nullptr)
        return "Could not open " + name;

    numChannels = juce::jmin (32, device->getOutputChannelNames().size());
    juce::BigInteger outs;
    outs.setRange (0, numChannels, true);

    auto best = device->getAvailableSampleRates().contains (rate) ? rate : 0.0;
    if (best <= 0)
        for (auto r : device->getAvailableSampleRates())
            if (best <= 0 || std::abs (r - rate) < std::abs (best - rate))
                best = r;

    const auto error = device->open ({}, outs, best, device->getDefaultBufferSize());
    if (error.isNotEmpty())
    {
        device.reset();
        return error;
    }

    device->start (this);
    if (! device->isPlaying())
    {
        const auto reason = device->getLastError();
        close();
        return reason.isNotEmpty() ? reason : "Could not start " + name;
    }
    return {};
}

void DeviceOut::close()
{
    if (device != nullptr)
    {
        device->stop();
        device->close();
        device.reset();
    }
}

void DeviceOut::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    const juce::SpinLock::ScopedLockType sl (lock);
    resampler.prepare (numChannels, sourceRate, d->getCurrentSampleRate(), sourceBlock, d->getCurrentBufferSizeSamples());
}

void DeviceOut::push (const float* const* in, int channels, int n) noexcept
{
    const juce::SpinLock::ScopedTryLockType sl (lock);
    if (sl.isLocked())
        resampler.push (in, channels, n);
}

void DeviceOut::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                                  const juce::AudioIODeviceCallbackContext&)
{
    resampler.pull (out, numOut, n);
}
