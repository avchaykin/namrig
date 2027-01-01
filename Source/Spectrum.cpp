#include "Spectrum.h"

SpectrumProcessor::SpectrumProcessor() : RigProcessor ("spectrum", "Spectrum", 1, 1, Bypass::none)
{
    addChoice ("view", "View", { "both", "spectrum", "spectrogram" }, both);
    addChoice ("detail", "Detail", { "fast", "balanced", "fine pitch" }, 1);
    addParam ("floor", "Floor", "dB", -120, -40, -90);
    addToggle ("freeze", "Freeze", false);
    addChoice ("colours", "Colours", { "like the app", "magma", "fire", "viridis", "ice", "rainbow", "grey" }, 0);     // of the spectrogram
    addToggle ("ridges", "Ridges", false);
}

void SpectrumProcessor::render (juce::AudioBuffer<float>& b)
{
    const auto at = count.load (std::memory_order_relaxed);
    const auto n = b.getNumSamples();
    for (int side = 0; side < 2; ++side)
    {
        const auto* in = b.getReadPointer (side);
        for (int i = 0; i < n; ++i)
            samples[(size_t) side][(at + (juce::uint32) i) % history].store (in[i], std::memory_order_relaxed);
    }
    count.store (at + (juce::uint32) n, std::memory_order_release);
}

void SpectrumProcessor::read (int side, float* to, int n) const
{
    const auto from = position() - (juce::uint32) n;
    for (int i = 0; i < n; ++i)
        to[i] = samples[(size_t) side][(from + (juce::uint32) i) % history].load (std::memory_order_relaxed);
}
