#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

/** Audio devices that exist only in memory: for tests and for the pictures in the manual. */
class DemoAudio final : public juce::AudioIODeviceType
{
public:
    DemoAudio() : AudioIODeviceType ("Demo") {}

    juce::StringArray connected { "USB interface", "Headphones" };     // the first one is the default
    void changed() { callDeviceChangeListeners(); }
    /** What a real device does by itself: asks for the next sound. */
    static void run (juce::AudioIODevice& d, const float* const* in, int ins, float* const* out, int outs, int n)
    {
        if (auto* c = static_cast<Device&> (d).callback)
            c->audioDeviceIOCallbackWithContext (in, ins, out, outs, n, {});
    }

    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool) const override { return connected; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool) const override { return d != nullptr ? connected.indexOf (d->getName()) : -1; }

    juce::AudioIODevice* createDevice (const juce::String& out, const juce::String& in) override
    {
        const auto name = out.isNotEmpty() ? out : in;
        return connected.contains (name) ? new Device (name, in.isNotEmpty() ? 2 : 0, out.isEmpty() ? 0 : name == connected[0] ? 4 : 2) : nullptr;
    }

private:
    struct Device final : juce::AudioIODevice
    {
        Device (const juce::String& name, int numIn, int numOut) : AudioIODevice (name, "Demo"), ins (numIn), outs (numOut) {}

        static juce::StringArray names (const char* kind, int n)
        {
            juce::StringArray s;
            for (int i = 1; i <= n; ++i)
                s.add (kind + juce::String (i));
            return s;
        }
        juce::StringArray getOutputChannelNames() override { return names ("Output ", outs); }
        juce::StringArray getInputChannelNames() override { return names ("Input ", ins); }
        juce::Array<double> getAvailableSampleRates() override { return { 44100, 48000, 96000 }; }
        juce::Array<int> getAvailableBufferSizes() override { return { 32, 64, 128, 256, 512 }; }
        int getDefaultBufferSize() override { return 64; }

        juce::String open (const juce::BigInteger& in, const juce::BigInteger& out, double newRate, int newBlock) override
        {
            activeIn = in;
            activeOut = out;
            activeIn.setRange (ins, juce::jmax (0, in.getHighestBit() + 1 - ins), false);
            activeOut.setRange (outs, juce::jmax (0, out.getHighestBit() + 1 - outs), false);
            rate = newRate > 0 ? newRate : 48000;
            block = newBlock > 0 ? newBlock : 64;
            opened = true;
            return {};
        }
        void close() override { stop(); opened = false; }
        bool isOpen() override { return opened; }
        void start (juce::AudioIODeviceCallback* c) override
        {
            callback = c;
            if (callback != nullptr)
                callback->audioDeviceAboutToStart (this);
        }
        void stop() override
        {
            if (auto* c = std::exchange (callback, nullptr))
                c->audioDeviceStopped();
        }
        bool isPlaying() override { return callback != nullptr; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return block; }
        double getCurrentSampleRate() override { return rate; }
        int getCurrentBitDepth() override { return 24; }
        juce::BigInteger getActiveOutputChannels() const override { return activeOut; }
        juce::BigInteger getActiveInputChannels() const override { return activeIn; }
        int getOutputLatencyInSamples() override { return block + 48; }
        int getInputLatencyInSamples() override { return block + 48; }

        const int ins, outs;
        juce::BigInteger activeIn, activeOut;
        juce::AudioIODeviceCallback* callback = nullptr;
        double rate = 48000;
        int block = 64;
        bool opened = false;
    };
};
