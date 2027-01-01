#pragma once

#include "Engine.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <map>

/** Connects the engine with the audio hardware: one main device plus any other
    output devices that output blocks ask for. */
class AudioHost final : private juce::AudioIODeviceCallback,
                        private juce::ChangeListener
{
public:
    AudioHost (Engine&, juce::PropertiesFile&);
    ~AudioHost() override;

    /** Instead of the devices of this computer. Call before start(). */
    void useDevices (std::unique_ptr<juce::AudioIODeviceType> t) { manager.addAudioDeviceType (std::move (t)); }
    void start();
    void stop();
    /** For tests: handles a change of devices now instead of a moment later. */
    void handleChanges() { manager.dispatchPendingMessages(); }

    juce::StringArray inputDevices() const;
    juce::StringArray outputDevices() const;
    juce::StringArray inputChannels() const;                            // of the main device
    juce::StringArray outputChannels (const juce::String& device) const; // "" = main

    juce::AudioDeviceManager::AudioDeviceSetup getSetup() const { return manager.getAudioDeviceSetup(); }
    juce::String apply (const juce::AudioDeviceManager::AudioDeviceSetup&);
    juce::AudioIODevice* device() const { return manager.getCurrentAudioDevice(); }
    double cpuUsage() const             { return manager.getCpuUsage(); }
    double latencyMs() const;
    /** Kinds of drivers: only CoreAudio on macOS; ASIO, Windows Audio and so on on Windows. */
    juce::StringArray drivers() const;
    juce::String driver() const         { return manager.getCurrentAudioDeviceType(); }
    void setDriver (const juce::String&);
    /** With ASIO, one device is both input and output, and no second one can play. */
    bool usesOneDevice() const          { return type() != nullptr && ! type()->hasSeparateInputsAndOutputs(); }
    /** The chosen device is not connected; something else may be open instead. */
    bool isLost() const                 { return lost; }
    juce::AudioDeviceManager::AudioDeviceSetup getWanted() const { return wanted; }
    /** Forgets an error of an earlier attempt, if there is sound now. */
    void clearError()                   { if (! lost && device() != nullptr) lastError.clear(); }
    juce::String error() const          { return lastError; }
    juce::String outputError (const juce::String& device) const;

    /** Opens and closes additional devices to match the output blocks. */
    void syncOutputs();
    /** Call about once a second: reconnects devices that were unplugged. */
    void poll();

    //=== Recordings ===========================================================
    /** Plays it through the first output block that can be heard. Returns an error, or nothing. */
    juce::String play (const juce::File&);
    /** Call often: follows the output block. Playing ends with the sound, when the block is muted or
        removed, and when the recording is in no list any more, where it could be stopped. */
    void updatePlayer();

    std::function<void()> onChange;
    /** Something the user must know, such as an interface that was unplugged. */
    std::function<void (const juce::String&)> onMessage;

private:
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    juce::AudioIODeviceType* type() const { return manager.getCurrentDeviceTypeObject(); }

    struct Extra
    {
        std::shared_ptr<DeviceOut> out;
        juce::String error;
        juce::StringArray devices;      // what was connected when opening it failed
        double rate = 0;
        int block = 0;
    };

    Engine& engine;
    juce::PropertiesFile& settings;
    mutable juce::AudioDeviceManager manager;
    std::map<juce::String, Extra> extras;
    mutable std::map<juce::String, juce::StringArray> channelNames;
    juce::String lastError;

    void watchDevices();
    using Setup = juce::AudioDeviceManager::AudioDeviceSetup;
    Setup wanted;                       // what the user chose, even while it is unplugged
    bool lost = false;
    juce::StringArray devicesAtLastAttempt;
    std::atomic<bool> needsSync { false };
    juce::String playsOn;               // the device that was open when it began
    bool wasMuted = false;
};
