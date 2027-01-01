#include "AudioHost.h"

#include <set>

using juce::String;
using juce::StringArray;

AudioHost::AudioHost (Engine& e, juce::PropertiesFile& s) : engine (e), settings (s) {}
AudioHost::~AudioHost() { stop(); }

void AudioHost::start()
{
    // All channels are opened; the input and output blocks choose among them.
    const auto xml = settings.getXmlValue ("audio");
    lastError = manager.initialise (64, 64, xml.get(), true);
    wanted = getSetup();
    if (xml != nullptr)
    {
        // JUCE falls back to other devices if the chosen ones are not connected.
        wanted.inputDeviceName  = xml->getStringAttribute ("audioInputDeviceName",  wanted.inputDeviceName);
        wanted.outputDeviceName = xml->getStringAttribute ("audioOutputDeviceName", wanted.outputDeviceName);
        wanted.sampleRate = xml->getDoubleAttribute ("audioDeviceRate", wanted.sampleRate);
        wanted.bufferSize = xml->getIntAttribute ("audioDeviceBufferSize", wanted.bufferSize);
    }
    manager.addChangeListener (this);
    manager.addAudioCallback (this);
    engine.setMainOutputName (getSetup().outputDeviceName);
    watchDevices();
    syncOutputs();
}

/** Without this, unplugging the interface would continue on the built-in microphone
    and speakers: with a high-gain amplifier in between, that is a howl. */
void AudioHost::watchDevices()
{
    const auto now = getSetup();
    const auto ins = inputDevices(), outs = outputDevices();
    const bool present = (wanted.inputDeviceName.isEmpty() || ins.contains (wanted.inputDeviceName))
                      && (wanted.outputDeviceName.isEmpty() || outs.contains (wanted.outputDeviceName));
    const bool inUse = now.inputDeviceName == wanted.inputDeviceName && now.outputDeviceName == wanted.outputDeviceName;

    if (! lost && ! (present && inUse))
    {
        lost = true;
        engine.muted = true;
        engine.player.stop();
        lastError = "Not connected: " + (ins.contains (wanted.inputDeviceName) || wanted.inputDeviceName.isEmpty()
                                             ? wanted.outputDeviceName : wanted.inputDeviceName);
        if (onMessage)
            onMessage (lastError + ". Output is muted. Plug it in again or choose another device.");
    }

    auto all = ins;
    all.addArray (outs);
    if (lost && present && all != devicesAtLastAttempt)     // one attempt for each change of devices
    {
        devicesAtLastAttempt = all;
        manager.closeAudioDevice();
        lastError = manager.setAudioDeviceSetup (wanted, true);
        if (lastError.isEmpty())
        {
            lost = false;
            if (onMessage)
                onMessage ("Audio device connected again. Press \"muted\" to continue playing.");
        }
    }
    if (! present)
        devicesAtLastAttempt.clear();
}

String AudioHost::play (const juce::File& file)
{
    if (device() == nullptr || lost)
        return "No audio device is connected";
    engine.player.stop();
    bool any = false, heard = false;
    for (auto id : engine.getNodes())
        if (dynamic_cast<OutputProcessor*> (engine.get (id)) != nullptr && ! heard)
        {
            any = true;
            engine.playerOutput = id;
            heard = engine.routePlayer();
        }
    if (! heard)
        return any ? "The Output block is muted or not connected" : "Recordings play through an Output block. Add one first";
    wasMuted = engine.muted;        // that silences the guitar, not this
    playsOn = device()->getName();
    return engine.player.play (file, engine.getSampleRate());
}

void AudioHost::updatePlayer()
{
    engine.player.tick();
    const bool muted = engine.muted, silenced = muted && ! wasMuted;
    wasMuted = muted;
    if (! engine.player.isPlaying())
        return;

    bool recorder = false, listed = false;
    for (auto id : engine.getNodes())
        recorder = recorder || engine.get (id)->kind == "recorder";
    for (auto& item : recordings::latest())
        listed = listed || item.file == engine.player.getFile();
    if (silenced || ! recorder || ! listed || lost || device() == nullptr || ! engine.routePlayer())
        engine.player.stop();
}

void AudioHost::stop()
{
    engine.player.stop();
    manager.removeChangeListener (this);
    manager.removeAudioCallback (this);
    manager.closeAudioDevice();
    engine.release();
    engine.setExternalBuses ({});
    extras.clear();
}

StringArray AudioHost::inputDevices() const  { return type() != nullptr ? type()->getDeviceNames (true)  : StringArray(); }
StringArray AudioHost::outputDevices() const { return type() != nullptr ? type()->getDeviceNames (false) : StringArray(); }

StringArray AudioHost::drivers() const
{
    StringArray names;
    for (auto* t : manager.getAvailableDeviceTypes())
        names.add (t->getTypeName());
    return names;
}

void AudioHost::setDriver (const String& name)
{
    if (name == driver() || ! drivers().contains (name))
        return;
    manager.setCurrentAudioDeviceType (name, true);
    lastError = device() == nullptr ? "No device could be opened with " + name : String();
    wanted = getSetup();
    lost = false;
    channelNames.clear();
    engine.setMainOutputName (wanted.outputDeviceName);
    syncOutputs();
    if (auto xml = manager.createStateXml())
        settings.setValue ("audio", xml.get());
    if (onChange)
        onChange();
}

StringArray AudioHost::inputChannels() const
{
    return device() != nullptr ? device()->getInputChannelNames() : StringArray();
}

StringArray AudioHost::outputChannels (const String& name) const
{
    if (name.isEmpty() || name == getSetup().outputDeviceName)
        return device() != nullptr ? device()->getOutputChannelNames() : StringArray();

    if (usesOneDevice())
        return {};
    auto& names = channelNames[name];
    if (names.isEmpty() && type() != nullptr && outputDevices().contains (name))
        if (const std::unique_ptr<juce::AudioIODevice> d { type()->createDevice (name, {}) })
            names = d->getOutputChannelNames();
    return names;
}

String AudioHost::apply (const juce::AudioDeviceManager::AudioDeviceSetup& requested)
{
    const auto previous = getSetup();
    auto setup = requested;
    setup.useDefaultInputChannels = setup.useDefaultOutputChannels = true;
    if (usesOneDevice())
    {
        const auto chosen = setup.inputDeviceName != previous.inputDeviceName ? setup.inputDeviceName : setup.outputDeviceName;
        setup.inputDeviceName = setup.outputDeviceName = chosen;
    }
    if (lost)       // otherwise choosing what is already open as a fallback would do nothing
        manager.closeAudioDevice();
    lastError = manager.setAudioDeviceSetup (setup, true);
    if (lastError.isEmpty())
        if (auto xml = manager.createStateXml())
            settings.setValue ("audio", xml.get());
    if (lastError.containsIgnoreCase ("matching sample rate"))
        lastError = "No common sample rate. Set the other device to none first.";

    if (lastError.isNotEmpty() && (previous.inputDeviceName + previous.outputDeviceName).isNotEmpty())
        manager.setAudioDeviceSetup (previous, true);   // go back to what worked, keep the message

    wanted = getSetup();
    lost = false;
    engine.setMainOutputName (wanted.outputDeviceName);
    syncOutputs();
    return lastError;
}

double AudioHost::latencyMs() const
{
    auto* d = device();
    if (d == nullptr || d->getCurrentSampleRate() <= 0)
        return 0;
    return 1000.0 * (d->getInputLatencyInSamples() + d->getOutputLatencyInSamples() + engine.getLatencySamples())
                  / d->getCurrentSampleRate();
}

String AudioHost::outputError (const String& name) const
{
    const auto it = extras.find (name);
    return it != extras.end() ? it->second.error : String();
}

void AudioHost::syncOutputs()
{
    needsSync = false;
    auto* main = device();
    if (main == nullptr || type() == nullptr)
        return;

    const auto mainName = getSetup().outputDeviceName;
    std::set<String> names;
    for (auto id : engine.getNodes())
        if (auto* out = dynamic_cast<OutputProcessor*> (engine.get (id)))
            if (out->device.isNotEmpty() && out->device != mainName)
                names.insert (out->device);

    const auto rate = main->getCurrentSampleRate();
    const auto block = main->getCurrentBufferSizeSamples();
    std::map<String, Extra> next;
    bool changed = false;

    const auto connected = outputDevices();
    for (auto& name : names)
    {
        const auto it = extras.find (name);
        if (it != extras.end() && it->second.out != nullptr && ! it->second.out->hasFailed()
             && juce::approximatelyEqual (it->second.rate, rate) && it->second.block == block
             && connected.contains (name))
        {
            next[name] = it->second;
            continue;
        }

        // Opening a device makes CoreAudio announce a change, which leads back here:
        // don't try again until something is different.
        if (it != extras.end() && it->second.out == nullptr && it->second.devices == connected
             && juce::approximatelyEqual (it->second.rate, rate) && it->second.block == block)
        {
            next[name] = it->second;
            continue;
        }

        Extra e;
        e.rate = rate;
        e.block = block;
        e.devices = connected;
        auto out = std::make_shared<DeviceOut>();
        e.error = usesOneDevice() ? driver() + " can't play on a second device" : out->open (*type(), name, rate, block);
        if (e.error.isEmpty())
            e.out = std::move (out);
        changed = changed || e.out != nullptr || it == extras.end() || it->second.out != nullptr;
        next[name] = std::move (e);
    }

    changed = changed || next.size() != extras.size();

    if (changed)
    {
        std::vector<ExternalBus> buses;
        for (auto& [name, e] : next)
            if (e.out != nullptr)
                buses.push_back ({ name, e.out->getNumChannels(), e.out });
        engine.setExternalBuses (std::move (buses));
    }

    extras.swap (next);     // devices no longer used close here, after the engine let go of them
}

void AudioHost::poll()
{
    bool retry = needsSync;
    const auto connected = outputDevices();
    for (auto& [name, e] : extras)
        retry = retry || (e.out == nullptr ? connected.contains (name) && e.devices != connected
                                           : e.out->hasFailed() || ! connected.contains (name));
    if (retry)
    {
        syncOutputs();
        if (onChange)
            onChange();
    }
}

void AudioHost::changeListenerCallback (juce::ChangeBroadcaster*)
{
    watchDevices();
    if (! lost)     // never remember a fallback as the user's choice
        if (auto xml = manager.createStateXml())
            settings.setValue ("audio", xml.get());

    const auto connected = outputDevices();
    std::erase_if (channelNames, [&] (auto& item) { return ! connected.contains (item.first); });
    engine.setMainOutputName (getSetup().outputDeviceName);
    syncOutputs();
    if (onChange)
        onChange();
}

void AudioHost::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    if (d->getName() != playsOn)        // such as the built-in speakers, after the interface was unplugged
        engine.player.end();
    engine.prepare (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples(),
                    d->getActiveInputChannels().countNumberOfSetBits(),
                    d->getActiveOutputChannels().countNumberOfSetBits());
    needsSync = true;
}

void AudioHost::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                                  const juce::AudioIODeviceCallbackContext&)
{
    engine.process (in, numIn, out, numOut, n);
}
