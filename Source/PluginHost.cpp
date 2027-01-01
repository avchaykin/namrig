#include "PluginHost.h"

#include <csignal>
#if JUCE_WINDOWS
 #define WIN32_LEAN_AND_MEAN 1
 #include <windows.h>
#else
 #include <unistd.h>
#endif

using juce::File;
using juce::PluginDescription;
using juce::String;

//==============================================================================
PluginCatalog::PluginCatalog (File f)
    : store (std::move (f)),
      pool (juce::ThreadPoolOptions().withThreadName ("Plugin scan").withNumberOfThreads (3))
{
    juce::addDefaultFormatsToManager (formats);

    if (auto xml = juce::parseXML (store))
    {
        if (auto* list = xml->getChildByName ("KNOWNPLUGINS"))
            known.recreateFromXml (*list);
        instrumentsScanned = xml->getBoolAttribute ("instruments");
        for (auto* e : xml->getChildWithTagNameIterator ("FAILED"))
            failed.add (e->getStringAttribute ("id"));
    }
}

PluginCatalog::~PluginCatalog() { cancelScan(); }

void PluginCatalog::save()
{
    if (store == File())
        return;

    juce::XmlElement xml ("PLUGINS");
    xml.setAttribute ("instruments", instrumentsScanned.load());
    if (auto list = known.createXml())
        xml.addChildElement (list.release());
    for (auto& id : getFailed())
        xml.createNewChildElement ("FAILED")->setAttribute ("id", id);

    store.getParentDirectory().createDirectory();
    xml.writeTo (store);
}

std::vector<PluginDescription> PluginCatalog::getEffects() const
{
    // Some plugins describe themselves without loading and report 0/0 channels.
    return sorted ([] (auto& d) { return ! d.isInstrument && (d.numInputChannels > 0 || d.numOutputChannels == 0); });
}

std::vector<PluginDescription> PluginCatalog::getInstruments() const
{
    return sorted ([] (auto& d) { return d.isInstrument; });
}

std::vector<PluginDescription> PluginCatalog::sorted (const std::function<bool (const PluginDescription&)>& wanted) const
{
    std::vector<PluginDescription> result;
    for (auto& d : known.getTypes())
        if (wanted (d))
            result.push_back (d);

    std::sort (result.begin(), result.end(), [] (auto& a, auto& b)
    {
        if (const auto c = a.manufacturerName.compareIgnoreCase (b.manufacturerName); c != 0)
            return c < 0;
        if (const auto c = a.name.compareNatural (b.name); c != 0)
            return c < 0;
        return a.pluginFormatName > b.pluginFormatName;     // VST3 before AudioUnit
    });
    return result;
}

std::unique_ptr<PluginDescription> PluginCatalog::find (const String& identifier) const
{
    return known.getTypeForIdentifierString (identifier);
}

juce::StringArray PluginCatalog::getFailed() const
{
    const juce::ScopedLock sl (lock);
    return failed;
}

String PluginCatalog::scanStatus() const
{
    const juce::ScopedLock sl (lock);
    const auto done = total - remaining;
    return String (done) + "/" + String (total.load()) + " " + current;
}

void PluginCatalog::startScan (bool everything)
{
    if (isScanning())
        return;

    cancelled = false;
    if (everything)
    {
        const juce::ScopedLock sl (lock);
        failed.clear();
    }
    for (auto& d : known.getTypes())
        if (! formats.doesPluginStillExist (d))
            known.removeType (d);

    std::vector<std::pair<String, String>> jobs;
    const auto skip = getFailed();

    for (auto* format : formats.getFormats())
    {
        for (auto& id : format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, false))
        {
            if (id.startsWith ("AudioUnit:MidiEffects/"))      // they have no sound
                continue;
            if (skip.contains (id) || (! everything && known.isListingUpToDate (id, *format)))
                continue;
            jobs.emplace_back (format->getName(), id);
        }
    }

    total = (int) jobs.size();
    remaining = (int) jobs.size();
    ++generation;
    if (jobs.empty() && ! instrumentsScanned.exchange (true))
        save();

    for (auto& [format, id] : jobs)
        pool.addJob ([this, f = format, i = id]
        {
            if (! cancelled)
                scanOne (f, i);
            if (--remaining == 0)
            {
                if (! cancelled)
                    instrumentsScanned = true;
                save();
            }
            ++generation;
        });
}

void PluginCatalog::cancelScan()
{
    const bool unfinished = isScanning();
    cancelled = true;
    pool.removeAllJobs (true, 60000);
    remaining = 0;
    if (unfinished)
        save();     // keep what was found so far
}

void PluginCatalog::scanOne (const String& format, const String& identifier)
{
    {
        const juce::ScopedLock sl (lock);
        current = File::isAbsolutePath (identifier) ? File (identifier).getFileNameWithoutExtension()
                                                    : identifier.fromLastOccurrenceOf ("/", false, false);
    }

    const juce::TemporaryFile temp (".xml");
    const auto result = temp.getFile();
    juce::ChildProcess child;
    bool ok = child.start (juce::StringArray { File::getSpecialLocation (File::currentExecutableFile).getFullPathName(),
                                               scanSwitch, format, identifier, result.getFullPathName() }, 0);

    if (ok)
    {
        const auto deadline = juce::Time::getMillisecondCounter() + 60000;
        while (child.isRunning() && ! cancelled && juce::Time::getMillisecondCounter() < deadline)
            juce::Thread::sleep (20);
        if (child.isRunning())
            child.kill();
    }

    if (cancelled)
        return;

    auto xml = juce::parseXML (result);
    if (xml == nullptr)
    {
        const juce::ScopedLock sl (lock);
        failed.addIfNotAlreadyThere (identifier);
        return;
    }

    for (auto& old : known.getTypes())
        if (old.fileOrIdentifier == identifier)
            known.removeType (old);

    for (auto* e : xml->getChildIterator())
    {
        PluginDescription d;
        if (d.loadFromXml (*e))
            known.addType (d);
    }
}

void PluginCatalog::scanHere (const String& format, const String& identifier,
                              juce::OwnedArray<PluginDescription>& results)
{
    juce::AudioPluginFormatManager manager;
    juce::addDefaultFormatsToManager (manager);
    for (auto* f : manager.getFormats())
        if (f->getName() == format)
            f->findAllTypesForFile (results, identifier);
}

/** Ends this process at once, without the plugin's own shutdown code. */
[[noreturn]] static void leave (int code)
{
   #if JUCE_WINDOWS
    ::TerminateProcess (::GetCurrentProcess(), (UINT) code);
    std::abort();       // not reached
   #else
    ::_exit (code);
   #endif
}

void PluginCatalog::runScanChild (const juce::StringArray& args)
{
    // A crash is an expected outcome here: leave quietly instead of alarming the user.
   #if JUCE_WINDOWS
    ::SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    ::SetUnhandledExceptionFilter ([] (EXCEPTION_POINTERS*) -> LONG { leave (3); });
    std::signal (SIGABRT, [] (int) { leave (3); });
   #else
    for (auto s : { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP })
        std::signal (s, [] (int) { leave (3); });
   #endif

    const auto at = args.indexOf (scanSwitch);
    if (at < 0 || args.size() < at + 4)
        leave (2);

    juce::OwnedArray<PluginDescription> found;
    scanHere (args[at + 1], args[at + 2], found);

    juce::XmlElement xml ("FOUND");
    for (auto* d : found)
        xml.addChildElement (d->createXml().release());
    const bool written = xml.writeTo (File (args[at + 3]));
    leave (written ? 0 : 4);
}

std::unique_ptr<juce::AudioPluginInstance> PluginCatalog::create (const PluginDescription& d, double sampleRate, String& error)
{
    auto instance = formats.createPluginInstance (d, sampleRate, kMaxBlock, error);
    if (instance == nullptr && error.isEmpty())
        error = "Could not load this plugin";
    return instance;
}

//==============================================================================
PluginProcessor::PluginProcessor (const PluginDescription& d, std::unique_ptr<juce::AudioPluginInstance> instance, String e)
    : RigProcessor (d.isInstrument ? "instrument" : "plugin", d.name, d.isInstrument ? 0 : 1, 1,
                    d.isInstrument ? Bypass::mute : Bypass::dry, 0, 0, d.isInstrument),
      description (d), plugin (std::move (instance)), error (std::move (e))
{
    if (plugin != nullptr)
    {
        chooseLayout();
        plugin->addListener (this);
    }
}

PluginProcessor::~PluginProcessor()
{
    if (plugin != nullptr)
    {
        plugin->removeListener (this);
        if (prepared)
            plugin->releaseResources();
    }
}

void PluginProcessor::chooseLayout()
{
    using Set = juce::AudioChannelSet;

    const auto attempt = [this] (const Set& in, const Set& out)
    {
        auto layout = plugin->getBusesLayout();
        if ((layout.inputBuses.isEmpty() && ! midiIn) || layout.outputBuses.isEmpty())
            return false;
        for (int i = 0; i < layout.inputBuses.size(); ++i)
            layout.inputBuses.getReference (i) = i == 0 ? in : Set::disabled();     // no side chains
        for (int i = 0; i < layout.outputBuses.size(); ++i)
            layout.outputBuses.getReference (i) = i == 0 ? out : Set::disabled();
        return plugin->setBusesLayout (layout);
    };

    if (midiIn)
    {
        // Many have inputs for side chains and outputs for single drums. The first output has to be enough.
        if (! (attempt (Set::disabled(), Set::stereo()) || attempt (Set::stereo(), Set::stereo()) || attempt (Set::disabled(), Set::mono())))
            if (auto* bus = plugin->getBus (false, 0))
                bus->setCurrentLayout (Set::stereo());
    }
    else if (! (attempt (Set::stereo(), Set::stereo()) || attempt (Set::mono(), Set::stereo()) || attempt (Set::mono(), Set::mono())))
    {
        // Some plugins refuse to switch side chains off; keep those but ask for a stereo main bus.
        if (auto* bus = plugin->getBus (true, 0))   bus->setCurrentLayout (Set::stereo());
        if (auto* bus = plugin->getBus (false, 0))  bus->setCurrentLayout (Set::stereo());
    }

    mainIns = midiIn ? 0 : plugin->getMainBusNumInputChannels();
    mainOuts = plugin->getMainBusNumOutputChannels();
}

void PluginProcessor::prepare (double sampleRate, int maxBlock)
{
    if (plugin == nullptr)
        return;

    if (prepared)
        plugin->releaseResources();

    plugin->setRateAndBufferSizeDetails (sampleRate, maxBlock);
    plugin->prepareToPlay (sampleRate, maxBlock);
    prepared = true;

    work.setSize (juce::jmax (1, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), maxBlock);
    midi.ensureSize (4096);
    requestRelease();
    setLatency (plugin->getLatencySamples());
}

void PluginProcessor::releaseResources()
{
    if (plugin != nullptr && prepared)
    {
        plugin->releaseResources();
        prepared = false;
    }
}

/** Takes the messages over for render(). What is left in the buffer would go to nobody. */
void PluginProcessor::handleMidi (juce::MidiBuffer& incoming, int)
{
    midi.clear();
    heldBefore = held;
    if (takeRelease())
        held.releaseAll (midi, 0);
    midi.addEvents (incoming, 0, -1, 0);
    for (const auto m : incoming)
        held.follow (m.data, m.numBytes);
}

void PluginProcessor::render (juce::AudioBuffer<float>& b)
{
    if (plugin == nullptr || ! prepared)
    {
        if (midiIn)
            b.clear();      // nothing has come in that could pass
        return;
    }

    const auto n = b.getNumSamples();
    juce::AudioBuffer<float> view (work.getArrayOfWritePointers(), work.getNumChannels(), n);
    view.clear();

    if (mainIns == 1)
    {
        view.addFrom (0, 0, b, 0, 0, n, 0.5f);
        view.addFrom (0, 0, b, 1, 0, n, 0.5f);
    }
    else
    {
        for (int c = 0; c < juce::jmin (2, mainIns); ++c)
            view.copyFrom (c, 0, b, c, 0, n);
    }

    if (! midiIn)
        midi.clear();
    {
        const juce::ScopedTryLock sl (plugin->getCallbackLock());
        if (! sl.isLocked() || plugin->isSuspended())
        {
            view.clear();
            if (midiIn && ! midi.isEmpty())
            {
                held = heldBefore;      // it didn't hear this, and there may have been the end of a note in it
                requestRelease();
            }
        }
        else
        {
            plugin->setPlayHead (getPlayHead());
            plugin->processBlock (view, midi);
        }
    }

    if (mainOuts == 0 && midiIn)
        b.clear();
    if (mainOuts > 0)
        for (int c = 0; c < 2; ++c)
            b.copyFrom (c, 0, view, juce::jmin (c, mainOuts - 1), 0, n);
}

void PluginProcessor::audioProcessorChanged (AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails& details)
{
    if (details.latencyChanged)     // may arrive on any thread
        checkLatency = true;
}

bool PluginProcessor::tick()
{
    if (checkLatency.exchange (false) && plugin != nullptr)
        setLatency (plugin->getLatencySamples());
    return false;
}

void PluginProcessor::writeState (juce::ValueTree& t, bool heavy)
{
    RigProcessor::writeState (t, heavy);

    if (t.getChildWithName ("PLUGIN").isValid())
        t.removeChild (t.getChildWithName ("PLUGIN"), nullptr);
    if (auto xml = description.createXml())
        t.addChild (juce::ValueTree::fromXml (*xml), -1, nullptr);

    if (! heavy)
        return;

    if (plugin != nullptr)
    {
        juce::MemoryBlock data;
        plugin->getStateInformation (data);
        savedState = data.toBase64Encoding();
    }
    t.setProperty (ids::state, savedState, nullptr);
}

void PluginProcessor::readState (const juce::ValueTree& t)
{
    RigProcessor::readState (t);

    if (! t.hasProperty (ids::state))
        return;     // an undo step: the plugin keeps its current settings

    savedState = t[ids::state].toString();
    juce::MemoryBlock data;
    if (plugin != nullptr && data.fromBase64Encoding (savedState) && data.getSize() > 0)
        plugin->setStateInformation (data.getData(), (int) data.getSize());
}
