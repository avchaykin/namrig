#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <vector>

/** Receives finished audio from the engine (audio thread). */
struct AudioSink
{
    virtual ~AudioSink() = default;
    virtual void push (const float* const* channels, int numChannels, int numSamples) noexcept = 0;
};

/** Moves audio between two devices whose clocks are not synchronised.

    One thread pushes, another pulls. A windowed-sinc resampler converts the rate
    and is steered gently so that the buffer neither runs dry nor grows. */
class DriftResampler
{
public:
    /** Not real-time safe. sourceBlock/destBlock: largest usual callback sizes. */
    void prepare (int channels, double sourceRate, double destRate, int sourceBlock, int destBlock);

    void push (const float* const* in, int numChannels, int numSamples) noexcept;
    void pull (float* const* out, int numChannels, int numSamples) noexcept;

    int underruns() const noexcept      { return underrunCount.load(); }
    double latencySeconds() const       { return target / sourceRate; }
    double currentRatio() const noexcept { return ratio; }

private:
    static constexpr int taps = 32, phases = 512, capacity = 1 << 16;

    juce::AudioBuffer<float> ring;
    std::vector<float> kernel;
    double sourceRate = 48000, baseRatio = 1, ratio = 1, target = 0, smoothedFill = 0, fraction = 0;
    double destRate = 48000;
    bool primed = false;
    juce::uint64 readIndex = 0;
    std::atomic<juce::uint64> written { 0 }, consumed { 0 };
    std::atomic<int> underrunCount { 0 };
};

/** An additional output device that plays next to the main one. */
class DeviceOut final : public AudioSink,
                        private juce::AudioIODeviceCallback
{
public:
    DeviceOut() = default;
    ~DeviceOut() override { close(); }

    /** Returns an error message, or an empty string. */
    juce::String open (juce::AudioIODeviceType&, const juce::String& name, double sourceRate, int sourceBlock);
    void close();
    bool hasFailed() const { return failed; }
    int getNumChannels() const { return numChannels; }

    void push (const float* const*, int, int) noexcept override;

private:
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String&) override { failed = true; }

    std::unique_ptr<juce::AudioIODevice> device;
    juce::SpinLock lock;                // held only while the resampler is re-prepared
    DriftResampler resampler;
    std::atomic<bool> failed { false };
    double sourceRate = 48000;
    int sourceBlock = 512, numChannels = 0;
};
