#pragma once

#include "Processors.h"

/** Lets the sound through and keeps the last of it for the display. */
class SpectrumProcessor final : public RigProcessor
{
public:
    enum View { both, spectrum, spectrogram };
    static constexpr int history = 1 << 16;

    SpectrumProcessor();
    /** The newest n samples of a side. */
    void read (int side, float* to, int n) const;
    juce::uint32 position() const { return count.load (std::memory_order_acquire); }
    double getRate() const { return rate; }

private:
    void prepare (double sampleRate, int) override { rate = sampleRate; }
    void render (juce::AudioBuffer<float>&) override;
    std::array<std::vector<std::atomic<float>>, 2> samples { std::vector<std::atomic<float>> (history), std::vector<std::atomic<float>> (history) };
    std::atomic<juce::uint32> count { 0 };
    std::atomic<double> rate { 48000 };
};
