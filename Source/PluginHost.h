#pragma once

#include "Midi.h"

/** The known VST3/AU plugins, and the means to scan for and create them.

    Every plugin is scanned in its own short-lived process, so one that crashes
    or hangs can't take the application with it. */
class PluginCatalog
{
public:
    /** `store`: file for the scan results. May be File() for none. */
    explicit PluginCatalog (juce::File store = {});
    ~PluginCatalog();

    std::vector<juce::PluginDescription> getEffects() const;
    std::vector<juce::PluginDescription> getInstruments() const;
    /** Plugins were found by a version that left some instruments out: a new scan would find more. */
    bool mayLackInstruments() const { return ! instrumentsScanned && known.getNumTypes() > 0; }
    std::unique_ptr<juce::PluginDescription> find (const juce::String& identifier) const;

    void add (const juce::PluginDescription& d) { known.addType (d); ++generation; }        // without a scan
    void startScan (bool everything);
    void cancelScan();
    bool isScanning() const         { return remaining > 0; }
    juce::String scanStatus() const;
    int getGeneration() const       { return generation; }
    juce::StringArray getFailed() const;

    std::unique_ptr<juce::AudioPluginInstance> create (const juce::PluginDescription&, double sampleRate,
                                                       juce::String& error);

    /** Runs in the child process: `--scan-plugin <format> <identifier> <result file>`. */
    static constexpr const char* scanSwitch = "--scan-plugin";
    [[noreturn]] static void runScanChild (const juce::StringArray& args);

    /** Scans in this process. Used by the child process and by the tests. */
    static void scanHere (const juce::String& format, const juce::String& identifier,
                          juce::OwnedArray<juce::PluginDescription>& results);
    juce::AudioPluginFormatManager& getFormats() { return formats; }

private:
    void scanOne (const juce::String& format, const juce::String& identifier);
    void save();
    std::vector<juce::PluginDescription> sorted (const std::function<bool (const juce::PluginDescription&)>&) const;
    std::atomic<bool> instrumentsScanned { false };

    juce::File store;
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;
    juce::ThreadPool pool;
    std::atomic<int> remaining { 0 }, total { 0 }, generation { 0 };
    std::atomic<bool> cancelled { false };
    mutable juce::CriticalSection lock;
    juce::StringArray failed;
    juce::String current;
};

//==============================================================================
/** Wraps a hosted plugin as a stereo block, whatever its own channel layout is.
    Without an instance it passes audio through and keeps the saved state.
    An instrument (kind "instrument" instead of "plugin") has a MIDI port instead of the input. */
class PluginProcessor final : public RigProcessor,
                              private juce::AudioProcessorListener
{
public:
    PluginProcessor (const juce::PluginDescription&, std::unique_ptr<juce::AudioPluginInstance>, juce::String error);
    ~PluginProcessor() override;

    juce::AudioPluginInstance* getInstance() const { return plugin.get(); }
    const juce::PluginDescription description;

    juce::String displayName() const override { return description.name; }
    juce::String errorText() const override   { return error; }
    void writeState (juce::ValueTree&, bool heavy) override;
    void readState (const juce::ValueTree&) override;
    bool tick() override;
    void releaseResources() override;

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    void handleMidi (juce::MidiBuffer&, int) override;
    bool runsWhileBypassed() const override { return true; }
    void chooseLayout();
    void audioProcessorParameterChanged (AudioProcessor*, int, float) override {}
    void audioProcessorChanged (AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails&) override;

    std::unique_ptr<juce::AudioPluginInstance> plugin;
    juce::String error, savedState;
    std::atomic<bool> checkLatency { false };
    bool prepared = false;
    int mainIns = 0, mainOuts = 0;
    juce::AudioBuffer<float> work;
    juce::MidiBuffer midi;
    HeldMidi held, heldBefore;      // by the plugin: after and before the messages in `midi`
};
