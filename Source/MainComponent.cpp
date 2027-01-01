#include "MainComponent.h"

using juce::File;
using juce::KeyPress;
using juce::ModifierKeys;
using juce::String;
using theme::utf;

/** "cmd S" on a Mac, "ctrl S" elsewhere. */
static String shortcut (const String& mac)
{
   #if JUCE_MAC
    return mac;
   #else
    return mac.replace ("cmd", "ctrl");
   #endif
}

static constexpr float lineWidths[] = { 1, 1.5f, 2, 2.5f, 3, 4 };      // in the menu
static constexpr int barHeight = 44, sidebarWidth = 280;

//==============================================================================
/** The window of a hosted plugin. */
struct MainComponent::EditorWindow final : public juce::DocumentWindow
{
    EditorWindow (juce::AudioPluginInstance& p, std::function<void()> onCloseToUse)
        : DocumentWindow (p.getName(), theme::paper(), closeButton | minimiseButton), onClose (std::move (onCloseToUse))
    {
        setUsingNativeTitleBar (true);
        auto* editor = p.createEditorAndMakeActive();
        if (editor == nullptr)
            editor = new juce::GenericAudioProcessorEditor (p);
        const bool canResize = editor->isResizable();
        setContentOwned (editor, true);
        setResizable (canResize, false);
    }

    ~EditorWindow() override { clearContentComponent(); }
    void closeButtonPressed() override { juce::MessageManager::callAsync (onClose); }
    std::function<void()> onClose;
};

//==============================================================================
SettingsPanel::SettingsPanel (AudioHost& h) : host (h)
{
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);     // tab stays in here
    addAndMakeVisible (box);
    box.onPaint = [this] (juce::Graphics& g) { paintBox (g); };
    driver.setTitle ("Driver");
    driver.onChange = [this] { host.setDriver (driver.getText()); refreshAudio(); };
    box.addChildComponent (driver);
    controlPanel.onClick = [this]
    {
        if (auto* d = host.device(); d != nullptr && d->hasControlPanel() && d->showControlPanel())
            host.apply (host.getSetup());       // the buffer size may be different now
        refreshAudio();
    };
    box.addChildComponent (controlPanel);
    input.setTitle ("Input device");
    output.setTitle ("Output device");
    rate.setTitle ("Sample rate");
    buffer.setTitle ("Buffer size");
    for (auto* c : { &input, &output, &rate, &buffer })
    {
        c->onChange = [this] { apply(); };
        box.addAndMakeVisible (c);
    }

    colours.setTitle ("Colours");
    for (auto& s : theme::schemes)
        colours.addItem (s.name, colours.getNumItems() + 1);
    width.name = "Width of lines and icons";
    width.unit = "px";
    width.min = width.def = theme::thinnest;
    width.max = theme::thickest;
    width.value = theme::width;
    lines = std::make_unique<ParamSlider> (width, false);
    box.addAndMakeVisible (*lines);
    cables.setTitle ("Cable shape");
    cables.addItemList ({ "straight", "bent" }, 1);
    signal.setTitle ("Signal on cables");
    signal.addItemList ({ "travelling waves", "travelling circles", "solid, dashed when silent", "not shown" }, 1);
    amplitude.setTitle ("Wave amplitude");
    for (auto a : Canvas::amplitudes)
        amplitude.addItem ("x" + String (a) + (a == 1 ? ", for loud signals" : a == 16 ? ", for weak signals" : ""), a);
    const auto changed = [this]
    {
        if (onView)
            onView ({ colours.getSelectedItemIndex(), width.get(), cables.getSelectedItemIndex() == 1, (Canvas::Signal) signal.getSelectedItemIndex(), amplitude.getSelectedId() });
    };
    for (auto* c : { &colours, &cables, &signal, &amplitude })
    {
        c->onChange = changed;
        box.addAndMakeVisible (c);
    }
    lines->onValueChange = [changed, before = lines->onValueChange]     // at once, while dragging
    {
        before();
        changed();
    };
    done.onClick = [this] { setVisible (false); };
    box.addAndMakeVisible (done);
}

void SettingsPanel::refresh (const ViewOptions& view)
{
    colours.setSelectedItemIndex (view.scheme, juce::dontSendNotification);
    width.value = view.width;
    lines->refresh();
    cables.setSelectedItemIndex (view.bentCables ? 1 : 0, juce::dontSendNotification);
    signal.setSelectedItemIndex ((int) view.signal, juce::dontSendNotification);
    amplitude.setSelectedId (view.amplitude, juce::dontSendNotification);
    amplitude.setEnabled (view.signal == Canvas::Signal::waves);
    refreshAudio();
}

/** The driver can only be chosen where there are several. */
juce::Array<juce::ComboBox*> SettingsPanel::audioRows() const
{
    juce::Array<juce::ComboBox*> rows { &input, &output, &rate, &buffer };
    if (driver.getNumItems() > 1)
        rows.insert (0, &driver);
    return rows;
}

void SettingsPanel::refreshAudio()
{
    const auto drivers = host.drivers();
    driver.clear (juce::dontSendNotification);
    driver.addItemList (drivers, 1);
    driver.setSelectedId (drivers.indexOf (host.driver()) + 1, juce::dontSendNotification);
    driver.setVisible (drivers.size() > 1);
    controlPanel.setVisible (host.device() != nullptr && host.device()->hasControlPanel());
    resized();

    // Shows what was chosen, even if something else had to be opened instead.
    const auto setup = host.isLost() ? host.getWanted() : host.getSetup();
    const auto fill = [] (juce::ComboBox& c, juce::StringArray names, const String& current)
    {
        names.insert (0, "none");
        juce::StringArray old;
        for (int i = 0; i < c.getNumItems(); ++i)
            old.add (c.getItemText (i));
        if (names != old)
            c.hidePopup();      // an open list would choose by the old order
        c.clear (juce::dontSendNotification);
        c.addItemList (names, 1);
        c.setTextWhenNothingSelected (current + " (not connected)");
        c.setSelectedId (current.isEmpty() ? 1 : names.indexOf (current) + 1, juce::dontSendNotification);
    };
    fill (input, host.inputDevices(), setup.inputDeviceName);
    fill (output, host.outputDevices(), setup.outputDeviceName);

    rate.clear (juce::dontSendNotification);
    buffer.clear (juce::dontSendNotification);
    if (auto* d = host.device())
    {
        for (auto r : d->getAvailableSampleRates())
            rate.addItem (String (juce::roundToInt (r)) + " Hz", juce::roundToInt (r));
        for (auto b : d->getAvailableBufferSizes())
            buffer.addItem (String (b) + " samples / " + String (1000.0 * b / d->getCurrentSampleRate(), 1) + " ms", b);
        rate.setSelectedId (juce::roundToInt (d->getCurrentSampleRate()), juce::dontSendNotification);
        buffer.setSelectedId (d->getCurrentBufferSizeSamples(), juce::dontSendNotification);
    }

    auto& message = box.message;
    message = host.error();
    if (message.isEmpty() && setup.inputDeviceName.isNotEmpty() && setup.inputDeviceName != setup.outputDeviceName)
        message = "Tip: one device for both has the lowest latency.";
    if (message.isEmpty())
        message = host.device() == nullptr ? String ("No audio device is open.")
                                           : "Latency " + String (host.latencyMs(), 1) + " ms from input to output.";
    box.repaint();
}

void SettingsPanel::apply()
{
    auto setup = host.getSetup();
    const auto chosen = [] (const juce::ComboBox& c, const String& open)
    {
        return c.getSelectedId() == 0 ? open : c.getSelectedId() == 1 ? String() : c.getText();
    };
    const auto in = chosen (input, setup.inputDeviceName), out = chosen (output, setup.outputDeviceName);
    const bool newDevice = in != setup.inputDeviceName || out != setup.outputDeviceName;
    setup.inputDeviceName = in;
    setup.outputDeviceName = out;
    if (! newDevice)
    {
        setup.sampleRate = rate.getSelectedId();
        setup.bufferSize = buffer.getSelectedId();
    }
    host.apply (setup);
    refreshAudio();
}

bool SettingsPanel::keyPressed (const KeyPress& k)
{
    if (k.isKeyCode (KeyPress::tabKey) && hasKeyboardFocus (false))
    {
        if (k.getModifiers().isShiftDown())
            done.grabKeyboardFocus();
        else
            audioRows()[0]->grabKeyboardFocus();
        return true;
    }
    if (k == KeyPress::escapeKey || k == KeyPress::returnKey)
    {
        setVisible (false);
        return true;
    }
    // Plain keys must not reach the blocks behind the panel; tab moves between the controls.
    return ! k.getModifiers().isCommandDown() && ! k.isKeyCode (KeyPress::tabKey);
}

void SettingsPanel::Box::paint (juce::Graphics& g) { onPaint (g); }

void SettingsPanel::paintBox (juce::Graphics& g)
{
    const auto bounds = box.getLocalBounds();
    const auto width = bounds.getWidth();
    g.setColour (theme::paper());
    g.fillRoundedRectangle (bounds.toFloat(), theme::radius);
    g.setColour (theme::line());
    theme::frame (g, bounds);
    g.setColour (theme::title());
    theme::text (g, "SETTINGS", 20, { 0, 12, width, 24 }, theme::fontSize, true);

    const auto section = [&] (const String& title, int top, const juce::StringArray& labels)
    {
        g.setColour (theme::title());
        theme::text (g, title, 20, { 0, top - 30, width, 24 }, theme::fontSize, true);
        const auto x = 28 + juce::roundToInt (theme::cell() * (float) title.length());
        g.setColour (theme::faint());
        theme::fill (g, (float) x, (float) top - 18, (float) (width - 20 - x), theme::rule());
        g.setColour (theme::dim());
        for (auto& l : labels)
        {
            theme::text (g, l, 20, { 0, top, width, 24 });
            top += rowHeight;
        }
    };
    juce::StringArray labels { "input", "output", "rate", "buffer" };
    if (audioRows().contains (&driver))
        labels.insert (0, "driver");
    section ("audio", audioTop, labels);
    const auto below = audioTop + rowHeight * labels.size();
    theme::text (g, theme::shorten (box.message, 58), 20, { 0, below, width, 20 });
    theme::text (g, "Channels are chosen on the Input and Output blocks.", 20, { 0, below + 20, width, 20 });
    section ("view", viewTop(), { "colours", "lines", "cables", "signal", "amplitude" });
}

void SettingsPanel::paint (juce::Graphics& g) { g.fillAll (theme::paper().withAlpha (0.8f)); }

void SettingsPanel::resized()
{
    const auto area = getLocalBounds().withTrimmedBottom (HelpLine::height);        // which explains the controls
    const auto height = [this] { return viewTop() + rowHeight * 5 + 46; };
    for (rowHeight = 32; rowHeight > 26 && height() > area.getHeight() - 8;)
        --rowHeight;
    box.setBounds (area.withSizeKeepingCentre (460, height()));
    const auto place = [this] (int y, const juce::Array<juce::ComboBox*>& boxes)
    {
        for (auto* c : boxes)
        {
            c->setBounds (100, y, 340, 24);
            y += rowHeight;
        }
    };
    place (audioTop, audioRows());
    place (viewTop(), { &colours });
    lines->setBounds (104, viewTop() + rowHeight, 336, 24);
    place (viewTop() + rowHeight * 2, { &cables, &signal, &amplitude });
    controlPanel.setBounds (20, box.getHeight() - 40, 130, 24);
    done.setBounds (340, box.getHeight() - 40, 100, 24);
}

//==============================================================================
static juce::PropertiesFile::Options propertiesOptions()
{
    juce::PropertiesFile::Options o;
    o.applicationName = "NamRig";
    o.filenameSuffix = "settings";
    o.millisecondsBeforeSaving = 500;
    return o;
}

MainComponent::MainComponent (const File& dataFolder)
    : folder (dataFolder),
      settings (std::make_unique<juce::PropertiesFile> (dataFolder.getChildFile ("NamRig.settings"), propertiesOptions())),
      catalog (dataFolder.getChildFile ("plugins.xml")),
      host (engine, *settings),
      app { catalog, engine, host, library, [this] (NodeID id) { openEditor (id); }, [this] (const String& s) { say (s); },
            [this] { return midi.names(); },
            [this] (const File& f) { RecorderProcessor::folder = f; settings->setValue ("recordings", f.getFullPathName()); } },
      canvas (app), sidebar (app), panel (host)
{
    folder.getChildFile ("Rigs").createDirectory();
    theme::scheme = settings->getBoolValue ("light") ? theme::blackOnWhite : theme::whiteOnBlack;      // before there were schemes
    for (size_t i = 0; i < theme::schemes.size(); ++i)
        if (settings->getValue ("scheme") == theme::schemes[i].name)
            theme::scheme = (int) i;
    theme::setWidth ((float) settings->getDoubleValue ("lineWidth", settings->getBoolValue ("bold") ? 2 : 1));     // "bold": before there was a slider
    look.refresh();
    juce::LookAndFeel::setDefaultLookAndFeel (&look);

    engine.onRemove = [this] (NodeID id)
    {
        editors.erase (id.uid);     // an editor must go before its plugin
        if (const auto* r = dynamic_cast<RecorderProcessor*> (engine.get (id)))
            if (r->isRecording() || r->unsavedTake().file != File())
                say ("The recording was kept: " + r->lastFile().getFileName() + " in " + r->lastFile().getParentDirectory().getFileName());
        canvas.nodeRemoved (id);
    };
    engine.onChange = [this] { canvas.sync(); };
    engine.locateFile = [this] (const File& f) { return library.locate (f); };
    host.onChange = [this]
    {
        canvas.refreshNodes();
        refreshPanel();
        updateBar();
    };
    canvas.setBentCables (settings->getBoolValue ("bentCables"));
    const auto style = settings->getValue ("signal");
    for (int i = 0; i < juce::numElementsInArray (Canvas::signalNames); ++i)
        if (style == Canvas::signalNames[i])
            canvas.setSignalStyle ((Canvas::Signal) i);
    for (auto a : Canvas::amplitudes)
        if (settings->getIntValue ("amplitude") == a)
            canvas.setAmplitude (a);
    if (const auto f = settings->getValue ("recordings"); File::isAbsolutePath (f))
        RecorderProcessor::folder = File (f);
    else if (RecorderProcessor::folder == File())
        RecorderProcessor::folder = folder.getChildFile ("Recordings");
    panel.onView = [this] (const ViewOptions& v)
    {
        if (v.scheme != theme::scheme)                  setScheme (v.scheme);
        if (std::abs (v.width - theme::width) > 0.001f)     setWidth (v.width);
        if (v.bentCables != canvas.hasBentCables())     setBentCables (v.bentCables);
        if (v.signal != canvas.getSignalStyle())        setSignalStyle (v.signal);
        if (v.amplitude != canvas.getAmplitude())       setAmplitude (v.amplitude);
    };
    canvas.onBendCables = [this] (bool bent) { setBentCables (bent); };
    host.onMessage = [this] (const String& s) { say (s); };
    canvas.onEdit = [this] { edited(); };
    canvas.onOpenRig = [this] (const File& f) { whenSaved ([this, f] { openRig (f); }); };
    sidebar.onDelete = [this] { canvas.deleteSelection(); };
    sidebar.onActivate = [this] (const String& item) { activate (item); };
    sidebar.onFoldersChanged = [this] (juce::StringArray f)
    {
        settings->setValue ("folders", f.joinIntoString ("\n"));
        library.setFolders (f);
    };

    addAndMakeVisible (canvas);
    addAndMakeVisible (sidebar);
    rigButton.onClick = [this] { showRigMenu(); };
    undoButton.onClick = [this] { run (undo); };
    redoButton.onClick = [this] { run (redo); };
    muteButton.onClick = [this]
    {
        if (engine.muted && engine.player.isPlaying())
            return engine.player.stop();        // this was the only sound: don't open the guitar instead
        engine.muted = ! engine.muted;
        settings->setValue ("muted", engine.muted.load());
        updateBar();
    };
    muteButton.setTooltip ("Silence all outputs (M)");
    audioButton.onClick = [this] { showSettings(); };
    audioButton.setTooltip ("Audio input and output, sample rate and buffer size");
    settingsButton.onClick = [this] { showSettings(); };
    settingsButton.setTooltip (shortcut ("Audio input and output, colours and cables (cmd ,)"));
    for (auto* b : { &rigButton, &undoButton, &redoButton, &muteButton, &audioButton, &settingsButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }

    tempo.setEditable (true);
    tempo.setTitle ("Tempo");
    tempo.setTooltip ("Tempo for delays and other synced plugins. Click to edit");
    tempo.setJustificationType (juce::Justification::centredLeft);
    tempo.setFont (theme::font());
    tempo.onEditorShow = [this]
    {
        if (auto* e = tempo.getCurrentTextEditor())
        {
            e->setText (String (engine.bpm.load(), 1).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."), false);
            e->selectAll();
        }
    };
    tempo.onTextChange = [this]
    {
        if (const auto v = tempo.getText().getDoubleValue(); v >= 20 && v <= 400 && std::abs (v - engine.bpm) > 0.001)
        {
            engine.beginEdit();
            engine.bpm = v;
            edited();
        }
        updateBar();
    };
    addAndMakeVisible (tempo);
    addChildComponent (panel);
    addAndMakeVisible (help);
    help.setAlwaysOnTop (true);

    library.setFolders (juce::StringArray::fromLines (settings->getValue ("folders")));
    engine.muted = settings->getBoolValue ("muted", true);      // the first start is silent

    setWantsKeyboardFocus (true);
    setSize (1240, 780);
    updateBar();
    sendLookAndFeelChange();
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    host.onChange = nullptr;
    host.onMessage = nullptr;
    host.stop();
    editors.clear();
    if (live)
    {
        saveSession();
        folder.getChildFile ("starting").deleteFile();
    }
    engine.onRemove = nullptr;
    engine.onChange = nullptr;
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

void MainComponent::startAudio()
{
    live = true;
    host.start();

    // This marker is still there if a plugin crashed the last start.
    const auto marker = folder.getChildFile ("starting");
    const bool crashed = marker.existsAsFile();
    marker.create();
    safeIn = 30 * 8;

    const auto session = folder.getChildFile ("session.namrig");
    const auto xml = juce::parseXML (session);
    const auto rig = settings->getValue ("rig");
    const bool loaded = xml != nullptr && loadRig (*xml, ! crashed,
                                                  File::isAbsolutePath (rig) && File (rig).existsAsFile() ? rig : String());

    if (! loaded)
    {
        newRig (0);
        canvas.arrange();
    }
    engine.forgetHistory();
    host.syncOutputs();
    dirty = loaded && settings->getBoolValue ("dirty");
    canvas.showAll();
    updateBar();

    if (crashed && loaded)
        say ("The last start didn't finish, so plugins were left out. Press \"Load plugin\" on a block to try again.");
    else if (engine.muted)
        say (host.error().isNotEmpty() ? host.error() + ". Choose an audio device (top right)."
                                       : "Output is muted. Check the audio devices (top right), then press muted to play.");
}

//==============================================================================
void MainComponent::newRig (int layout)
{
    const Engine::Batch batch (engine);
    engine.clear();
    const auto in = engine.add ("input", { 24, 24 });

    if (layout == 0)
    {
        const auto amp = engine.add ("nam", { 360, 24 }), out = engine.add ("output", { 700, 24 });
        engine.connect ({ in, 0, amp, 0 });
        engine.connect ({ amp, 0, out, 0 });
    }
    else
    {
        const auto split = engine.add ("split", { 360, 24 });
        const auto a = engine.add ("nam", { 700, 24 }), b = engine.add ("nam", { 700, 240 });
        engine.connect ({ in, 0, split, 0 });
        engine.connect ({ split, 0, a, 0 });
        engine.connect ({ split, 1, b, 0 });

        if (layout == 1)
        {
            const auto mix = engine.add ("mix2", { 1040, 24 }), out = engine.add ("output", { 1380, 24 });
            engine.connect ({ a, 0, mix, 0 });
            engine.connect ({ b, 0, mix, 1 });
            engine.connect ({ mix, 0, out, 0 });
        }
        else
        {
            const auto out = engine.add ("output", { 1040, 24 });
            engine.connect ({ a, 0, out, 1 });      // left only
            engine.connect ({ b, 0, out, 2 });      // right only
        }
    }
}

File MainComponent::rigFile() const
{
    return File::isAbsolutePath (engine.document) ? File (engine.document) : File();
}

bool MainComponent::loadRig (const juce::XmlElement& xml, bool withPlugins, const String& document)
{
    const auto rig = juce::ValueTree::fromXml (xml);
    if (! engine.load (rig, withPlugins, document))
        return false;
    if ((int) rig["version"] < 2)
        canvas.makeRoomForSwitches();
    if ((int) rig["version"] < 3)
        canvas.keepPortsInPlace();
    else if ((int) rig["version"] < 4)
        canvas.makeRoomForLists();
    if (const int version = rig["version"]; version == 3 || version == 4)       // before, all sizes are corrected above
        canvas.makeRoomForSquares();
    if ((int) rig["version"] < 6)
        canvas.makeRoomForStart();
    canvas.sync();
    return true;
}

void MainComponent::openRig (const File& f)
{
    const auto xml = juce::parseXML (f);
    if (xml == nullptr || ! loadRig (*xml, true, f.getFullPathName()))
    {
        say ("Can't read " + f.getFileName() + ": not a NamRig file, or it is damaged");
        return;
    }

    host.syncOutputs();
    edited();
    dirty = false;
    canvas.showAll();
    updateBar();
}

bool MainComponent::writeRig (const File& f)
{
    const auto xml = engine.save().createXml();
    return xml != nullptr && xml->writeTo (f);      // writes to a temporary file first
}

void MainComponent::whenSaved (std::function<void()> next)
{
    if (! dirty)
    {
        next();
        return;
    }

    const auto name = rigFile() == File() ? String ("this rig") : rigFile().getFileNameWithoutExtension().quoted();
    juce::NativeMessageBox::showForOptionsAsync (
        juce::MessageBoxOptions().withTitle ("Save changes to " + name + "?")
                                 .withMessage ("Otherwise the changes are lost when you quit.")
                                 .withButton ("Save", 1).withButton ("Cancel", 0).withButton ("Don't save", 2)
                                 .withAssociatedComponent (this),
        [safe = SafePointer<MainComponent> (this), next = std::move (next)] (int answer)
        {
            if (safe == nullptr)
                return;
            if (answer == 1)
                safe->saveRig (false, next);
            else if (answer == 2)
                next();
        });
}

/** Captures that were moved are found again once the library has been read. */
void MainComponent::relinkMissing()
{
    juce::StringArray found;
    for (auto id : engine.getNodes())
    {
        auto* nam = dynamic_cast<NamProcessor*> (engine.get (id));
        auto* cab = dynamic_cast<CabProcessor*> (engine.get (id));
        const auto file = nam != nullptr ? nam->getFile() : cab != nullptr ? cab->file : File();
        if (file == File() || file.existsAsFile())
            continue;
        const auto now = library.locate (file);
        if (! now.existsAsFile())
            continue;
        if (nam != nullptr)
            nam->load (now);
        else
            cab->load (now);
        found.add (now.getFileName() + " in " + now.getParentDirectory().getFileName());
    }

    if (! found.isEmpty())
    {
        canvas.refreshNodes();
        edited();
        say ("Moved files found again: " + found.joinIntoString (", "));
    }
}

void MainComponent::saveRig (bool askForName, std::function<void()> then)
{
    if (const auto file = rigFile(); ! askForName && file != File())
    {
        dirty = ! writeRig (file);
        say (dirty ? "Could not write " + file.getFullPathName() : "Saved " + file.getFileName());
        updateBar();
        if (! dirty && then)
            then();
        return;
    }

    chooser = std::make_unique<juce::FileChooser> ("Save rig", rigFile() != File() ? rigFile() : folder.getChildFile ("Rigs/My rig.namrig"), "*.namrig");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, then = std::move (then)] (const juce::FileChooser& c)
    {
        if (c.getResult() == File())
            return;
        engine.document = c.getResult().withFileExtension ("namrig").getFullPathName();
        saveRig (false, then);
    });
}

/** Lines have whole pixels on the display where the window is now. */
void MainComponent::matchDisplay()
{
    if (getPeer() != nullptr)
        if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()))
            if (theme::setScale (display->scale))
                themeChanged();
}

void MainComponent::syncMidi()
{
    bool wanted = false;
    for (auto id : engine.getNodes())
        wanted = wanted || LooperProcessor::isKind (engine.get (id)->kind) || engine.get (id)->kind == "midiin";
    if (midi.sync (wanted))
        canvas.refreshNodes();      // they show the names
    LooperProcessor::roundTrip = juce::roundToInt (host.latencyMs() * engine.getSampleRate() / 1000);
}

void MainComponent::whenLoopsAreSafe (std::function<void()> next)
{
    std::vector<NodeID> unsaved;
    for (auto id : engine.getNodes())
        if (auto* looper = dynamic_cast<LooperProcessor*> (engine.get (id)); looper != nullptr && looper->hasUnsavedLoops())
            unsaved.push_back (id);
    const auto removed = engine.unsavedLoops();
    if (unsaved.empty() && removed.empty())
    {
        next();
        return;
    }
    juce::NativeMessageBox::showForOptionsAsync (
        juce::MessageBoxOptions().withTitle ("Save the loops?")
                                 .withMessage (String (unsaved.empty() ? "You removed a looper with loops that are not saved. " : "") + "Otherwise they are lost when NamRig is closed. They are saved as WAV files in \"" + RecorderProcessor::folder.getFileName() + "\".")
                                 .withButton ("Save", 1).withButton ("Cancel", 0).withButton ("Don't save", 2)
                                 .withAssociatedComponent (this),
        [safe = SafePointer<MainComponent> (this), next = std::move (next), unsaved, removed] (int answer)
        {
            if (safe == nullptr || (answer != 1 && answer != 2))
                return;
            if (answer == 1)
            {
                juce::Array<File> written;
                String problem;
                for (auto id : unsaved)
                    if (auto* looper = dynamic_cast<LooperProcessor*> (safe->engine.get (id)))
                        if (const auto p = looper->saveLoops (RecorderProcessor::folder, describeRig (safe->engine, id), written); p.isNotEmpty())
                            problem = p;
                for (auto& l : removed)
                    if (const auto p = LooperProcessor::save (*l, RecorderProcessor::folder, {}, written); p.isNotEmpty())
                        problem = p;
                if (problem.isNotEmpty())
                {
                    safe->say (problem);
                    return;
                }
            }
            next();
        });
}

void MainComponent::saveSession()
{
    writeRig (folder.getChildFile ("session.namrig"));
    settings->setValue ("rig", engine.document);
    settings->setValue ("dirty", dirty);
    settings->saveIfNeeded();
}

void MainComponent::edited()
{
    dirty = true;
    saveIn = 30 * 3;    // soon, but not during a series of edits
    host.syncOutputs();
    updateBar();
}

//==============================================================================
void MainComponent::activate (const String& item)
{
    const File file (item.fromFirstOccurrenceOf (":", false, false));
    auto* p = engine.get (canvas.getSelectedNode());
    auto* nam = dynamic_cast<NamProcessor*> (p);
    auto* cab = dynamic_cast<CabProcessor*> (p);

    if ((nam != nullptr && item.startsWith ("nam:")) || (cab != nullptr && item.startsWith ("ir:")))
    {
        engine.beginEdit();
        if (nam != nullptr)
            nam->load (file);
        else
            cab->load (file);
        canvas.refreshNodes();
        edited();
        return;
    }

    // An empty NAM block (as in a new rig) is filled before another one is added.
    const auto selected = canvas.getSelectedNode();
    const bool onBoard = engine.boardOf (selected) != NodeID() || dynamic_cast<BoardProcessor*> (engine.get (selected)) != nullptr;
    if (item.startsWith ("nam:") && ! onBoard)
        for (auto id : engine.getNodes())
            if (auto* empty = dynamic_cast<NamProcessor*> (engine.get (id)); empty != nullptr && empty->getFile() == File())
            {
                engine.beginEdit();
                empty->load (file);
                canvas.select (id);
                canvas.refreshNodes();
                edited();
                return;
            }

    canvas.addItem (item);
}

void MainComponent::openEditor (NodeID id)
{
    auto* p = dynamic_cast<PluginProcessor*> (engine.get (id));
    if (p == nullptr || p->getInstance() == nullptr)
        return;

    auto& window = editors[id.uid];
    if (window == nullptr)
    {
        window = std::make_unique<EditorWindow> (*p->getInstance(), [safe = SafePointer<MainComponent> (this), id]
        {
            if (safe != nullptr)
            {
                safe->editors.erase (id.uid);
                safe->edited();
            }
        });
        window->centreAroundComponent (this, window->getWidth(), window->getHeight());
    }
    window->setVisible (true);
    window->toFront (true);
}

void MainComponent::showSettings()
{
    if (! panel.isVisible())
        host.clearError();
    panel.setBounds (getLocalBounds());
    panel.refresh (viewOptions());
    panel.setVisible (true);
    panel.toFront (true);
    panel.grabKeyboardFocus();
}

void MainComponent::refreshPanel()
{
    if (panel.isVisible())
        panel.refresh (viewOptions());
}

//==============================================================================
static constexpr int messageTime = 30 * 12, messageAlone = 30 * 3;      // ticks

void HelpLine::place (juce::Rectangle<int> area)
{
    window = area;
    update();
}

void HelpLine::say (const String& s)
{
    message = s;
    messageTicks = messageTime;
    pointedBefore = pointed;
    update();
}

void HelpLine::setCpu (const String& s)
{
    if (std::exchange (cpu, s) != s)
    {
        update();
        repaint();
    }
}

void HelpLine::point (juce::Component* c, juce::Point<int> mouse)
{
    auto* client = c == nullptr || c->isCurrentlyBlockedByAnotherModalComponent() ? nullptr : dynamic_cast<juce::TooltipClient*> (c);
    const auto now = client != nullptr ? client->getTooltip().trim() : String();
    const bool same = now == tip && c == pointed.getComponent() && mouse.y == mouseY;
    pointed = c;
    tip = now;
    mouseY = mouse.y;
    if (! same)
        update();
}

void HelpLine::tick()
{
    if (messageTicks == 0)
        return;
    --messageTicks;
    // The mouse is usually still on the button that has led to the message.
    if (messageTicks == 0 || (messageTicks < messageTime - messageAlone && tip.isNotEmpty() && pointed != pointedBefore))
    {
        message.clear();
        messageTicks = 0;
        update();
    }
}

void HelpLine::update()
{
    const auto before = rows;
    const bool told = tells;
    tells = message.isNotEmpty() || tip.isNotEmpty();
    const auto room = juce::jmax (20, (int) ((float) (window.getWidth() - 40) / theme::cell()) - cpu.length());
    const auto words = juce::StringArray::fromTokens (message.isNotEmpty() ? message : tip.isNotEmpty() ? tip.replace ("\n", utf (" · "))
                                                          : utf ("drag ○ to connect · double-click a model to load it · right-click a cable to insert"), " ", {});
    rows.clearQuick();
    String row;
    for (auto& word : words)
        if (row.isNotEmpty() && row.length() + 1 + word.length() > room)
            rows.add (std::exchange (row, word));
        else
            row << (row.isEmpty() ? "" : " ") << word;
    rows.add (row);

    // A row less hides less: what the mouse points at must be seen.
    const auto most = ! tells ? 1 : message.isNotEmpty() ? 3 : juce::jlimit (1, 4, 1 + (window.getBottom() - height - mouseY - 8) / rowHeight);
    if (rows.size() > most)
    {
        rows.set (most - 1, theme::shorten (rows[most - 1] + " " + rows[most], room));
        rows.removeRange (most, rows.size());
    }
    for (auto& r : rows)
        r = theme::shorten (r, room);

    setBounds (window.withTop (window.getBottom() - height - (rows.size() - 1) * rowHeight));
    if (rows != before || tells != told)
        repaint();
}

void HelpLine::paint (juce::Graphics& g)
{
    g.fillAll (theme::paper());
    g.setColour (theme::line());
    theme::fill (g, 0, 0, (float) getWidth(), theme::rule());
    const auto last = getLocalBounds().removeFromBottom (height).withTrimmedTop (1);
    g.setColour (theme::ink());
    theme::textRight (g, cpu, (float) getWidth() - 14, last);
    g.setColour (tells ? theme::ink() : theme::dim());
    for (int i = 0; i < rows.size(); ++i)
        theme::text (g, rows[i], 14, last.translated (0, (i - rows.size() + 1) * rowHeight));
}

//==============================================================================

void MainComponent::setBentCables (bool bent)
{
    canvas.setBentCables (bent);
    settings->setValue ("bentCables", bent);
    refreshPanel();
}

void MainComponent::setSignalStyle (Canvas::Signal s)
{
    canvas.setSignalStyle (s);
    settings->setValue ("signal", Canvas::signalNames[(int) s]);
    refreshPanel();
}

void MainComponent::setAmplitude (int a)
{
    canvas.setAmplitude (a);
    settings->setValue ("amplitude", a);
    refreshPanel();
}

void MainComponent::setWidth (float w)
{
    theme::setWidth (w);
    settings->setValue ("lineWidth", theme::width);
    themeChanged();
}

void MainComponent::setScheme (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) theme::schemes.size()))
        return;
    theme::scheme = index;
    settings->setValue ("scheme", theme::schemes[(size_t) index].name);
    themeChanged();
}

void MainComponent::themeChanged()
{
    look.refresh();
    sendLookAndFeelChange();
    canvas.themeChanged();
    refreshPanel();
    repaint();
}

//==============================================================================
void MainComponent::timerCallback()
{
    host.updatePlayer();
    canvas.tick (Canvas::now());
    if (engine.tick())
        canvas.refreshNodes();

    ++ticks;
    if (ticks % 6 == 0)
    {
        sidebar.poll();
        if (live && libraryGeneration != library.getGeneration())
        {
            libraryGeneration = library.getGeneration();
            relinkMissing();
        }
    }

    if (ticks % 30 == 0 && live)
    {
        host.poll();
        syncMidi();
        matchDisplay();
        updateBar();
    }

    const auto mouse = juce::Desktop::getInstance().getMainMouseSource();
    auto* under = mouse.isTouch() || ! juce::Process::isForegroundProcess() ? nullptr : mouse.getComponentUnderMouse();
    help.point (isParentOf (under) ? under : nullptr, getLocalPoint (nullptr, mouse.getScreenPosition()).roundToInt());
    help.tick();
    if (live && saveIn > 0 && --saveIn == 0)
        saveSession();
    if (safeIn > 0 && --safeIn == 0)
        folder.getChildFile ("starting").deleteFile();
}

void MainComponent::updateBar()
{
    rigButton.setButtonText (theme::shorten ((rigFile() == File() ? String ("untitled") : rigFile().getFileNameWithoutExtension())
                                                 + (dirty ? " *" : ""), 24) + utf (" ↓"));
    undoButton.setEnabled (engine.canUndo());
    redoButton.setEnabled (engine.canRedo());
    muteButton.setToggleState (engine.muted, juce::dontSendNotification);
    muteButton.setButtonText (engine.muted ? "muted" : "mute");
    if (! tempo.isBeingEdited())    // setText would close the editor
        tempo.setText (String (engine.bpm.load(), 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " bpm", juce::dontSendNotification);

    const auto setup = host.getSetup();
    if (auto* d = host.device())
    {
        auto name = setup.inputDeviceName == setup.outputDeviceName || setup.inputDeviceName.isEmpty()
                        ? setup.outputDeviceName
                        : theme::shorten (setup.inputDeviceName, 14) + utf (" → ") + theme::shorten (setup.outputDeviceName, 14);
        // In a small window the latency stays, then the rate and buffer, then the name.
        const auto latency = String (host.latencyMs(), 1) + " ms";
        const auto details = String (d->getCurrentSampleRate() / 1000.0) + "k  " + String (d->getCurrentBufferSizeSamples()) + "  " + latency;
        const auto cells = (int) ((float) audioButton.getWidth() / theme::cell()) - 2;
        const auto room = juce::jmin (31, cells - 2 - details.length());
        audioButton.setButtonText (room >= 6 ? theme::shorten (name, room) + "  " + details : cells >= details.length() ? details : latency);
    }
    else
    {
        audioButton.setButtonText ("no audio device");
    }

    const auto load = juce::jlimit (0, 100, juce::roundToInt (host.cpuUsage() * 100));
    help.setCpu ("cpu " + theme::repeat ("█", (load + 5) / 10) + theme::repeat ("·", 10 - (load + 5) / 10) + String (load).paddedLeft (' ', 4) + "%");
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme::paper());
    g.setColour (theme::line());
    theme::fill (g, 0, (float) barHeight - theme::rule(), (float) getWidth(), theme::rule());
    g.setColour (theme::title());
    theme::text (g, "NAMRIG", 14, { 0, 0, 100, barHeight }, 14, true);
}

void MainComponent::resized()
{
    auto area = getLocalBounds();
    auto bar = area.removeFromTop (barHeight).reduced (0, 9).withTrimmedBottom (1);
    help.place (area);
    area.removeFromBottom (HelpLine::height);
    sidebar.setBounds (area.removeFromLeft (sidebarWidth));
    canvas.setBounds (area);

    bar.removeFromLeft (sidebarWidth);
    bar.removeFromLeft (12);
    bar.removeFromRight (12);
    rigButton.setBounds (bar.removeFromLeft (180));
    bar.removeFromLeft (12);
    undoButton.setBounds (bar.removeFromLeft (46));
    bar.removeFromLeft (6);
    redoButton.setBounds (bar.removeFromLeft (46));
    bar.removeFromLeft (12);
    tempo.setBounds (bar.removeFromLeft (86));
    muteButton.setBounds (bar.removeFromRight (60));
    bar.removeFromRight (6);
    settingsButton.setBounds (bar.removeFromRight (80));
    bar.removeFromRight (12);
    audioButton.setBounds (bar.removeFromRight (juce::jmin (430, bar.getWidth())));
    panel.setBounds (getLocalBounds());
    updateBar();
}

//==============================================================================
bool MainComponent::keyPressed (const KeyPress& k)
{
    const auto cmd = ModifierKeys::commandModifier, shift = ModifierKeys::shiftModifier;
    const std::pair<KeyPress, int> keys[] = {
        { { 'n', cmd, 0 }, newLinear }, { { 'o', cmd, 0 }, open }, { { 's', cmd, 0 }, save }, { { 's', cmd | shift, 0 }, saveAs },
        { { 'z', cmd, 0 }, undo }, { { 'z', cmd | shift, 0 }, redo }, { { 'x', cmd, 0 }, cut }, { { 'c', cmd, 0 }, copy }, { { 'v', cmd, 0 }, paste }, { KeyPress (KeyPress::deleteKey), remove }, { KeyPress (KeyPress::backspaceKey), remove },
        { { 'l', cmd, 0 }, arrange }, { { '0', cmd, 0 }, showAll }, { { 'i', cmd, 0 }, invert }, { { 'b', cmd, 0 }, canvas.hasBentCables() ? straightCables : bentCables }, { { ',', cmd, 0 }, preferences } };

    for (auto& [key, command] : keys)
        if (k == key)
        {
            run (command);
            return true;
        }

    if (k.getModifiers().isAnyModifierKeyDown())
        return false;

    // On a Cyrillic or Greek keyboard, for example, the key code still tells the Latin letter.
    auto c = k.getTextCharacter();
    if (c > 127 && k.getKeyCode() > ' ' && k.getKeyCode() < 127)
        c = (juce::juce_wchar) k.getKeyCode();
    c = juce::CharacterFunctions::toUpperCase (c);
    if (c == 'M')
    {
        muteButton.onClick();
        return true;
    }
    return canvas.pressSwitchKey (c);
}

juce::Array<File> MainComponent::rigFiles() const
{
    auto files = folder.getChildFile ("Rigs").findChildFiles (File::findFiles, false, "*.namrig");
    files.sort();
    return files;
}

juce::PopupMenu MainComponent::getMenuForIndex (int index, const String&)
{
    const auto item = [] (juce::PopupMenu& m, int id, const String& name, const String& keys = {}, bool enabled = true, bool ticked = false)
    {
        juce::PopupMenu::Item i (name);
        i.itemID = id;
        i.shortcutKeyDescription = shortcut (keys);
        i.isEnabled = enabled;
        i.isTicked = ticked;
        m.addItem (i);
    };

    juce::PopupMenu m;
    if (index == 0)
    {
        item (m, newLinear, "New rig: one amp", "cmd N");
        item (m, newParallel, "New rig: two amps mixed");
        item (m, newStereo, "New rig: two amps, left and right");
        m.addSeparator();
        item (m, open, "Open...", "cmd O");
        item (m, save, "Save", "cmd S");
        item (m, saveAs, "Save as...", "shift cmd S");
        const auto files = rigFiles();
        if (! files.isEmpty())
            m.addSeparator();
        for (int i = 0; i < files.size(); ++i)
            item (m, firstRecent + i, files[i].getFileNameWithoutExtension(), {}, true, files[i] == rigFile());
        m.addSeparator();
        item (m, addFolder, "Add model folder...");
        item (m, preferences, "Settings...", "cmd ,");
    }
    else if (index == 1)
    {
        item (m, undo, "Undo", "cmd Z", engine.canUndo());
        item (m, redo, "Redo", "shift cmd Z", engine.canRedo());
        m.addSeparator();
        const bool block = canvas.getSelectedNode() != NodeID();
        item (m, cut, "Cut", "cmd X", block);
        item (m, copy, "Copy", "cmd C", block);
        item (m, paste, "Paste", "cmd V", canvas.canPaste());
        item (m, remove, "Remove selection", "del", canvas.hasSelection());
    }
    else
    {
        item (m, arrange, "Arrange blocks", "cmd L");
        item (m, showAll, "Show everything", "cmd 0");
        juce::PopupMenu colours;
        for (int i = 0; i < (int) theme::schemes.size(); ++i)
        {
            const String name (theme::schemes[(size_t) i].name);
            item (colours, firstScheme + i, name.substring (0, 1).toUpperCase() + name.substring (1), {}, true, theme::scheme == i);
        }
        m.addSubMenu ("Colours", colours);
        item (m, invert, "Light version", "cmd I", true, theme::isLight (theme::scheme));
        juce::PopupMenu widths;
        for (int i = 0; i < juce::numElementsInArray (lineWidths); ++i)
            item (widths, firstWidth + i, String (lineWidths[i], 1) + " px", {}, true, std::abs (theme::width - lineWidths[i]) < 0.05f);
        m.addSubMenu ("Width of lines and icons", widths);
        m.addSeparator();
        item (m, straightCables, "Straight cables", canvas.hasBentCables() ? "cmd B" : "", true, ! canvas.hasBentCables());
        item (m, bentCables, "Bent cables", canvas.hasBentCables() ? "" : "cmd B", true, canvas.hasBentCables());
        m.addSeparator();
        const auto style = canvas.getSignalStyle();
        item (m, waves, "Signal as travelling waves", {}, true, style == Canvas::Signal::waves);
        juce::PopupMenu sizes;
        for (int i = 0; i < juce::numElementsInArray (Canvas::amplitudes); ++i)
            item (sizes, firstAmplitude + i, "x" + String (Canvas::amplitudes[i]), {}, true, canvas.getAmplitude() == Canvas::amplitudes[i]);
        m.addSubMenu ("Wave amplitude", sizes, style == Canvas::Signal::waves);
        item (m, circles, "Signal as travelling circles", {}, true, style == Canvas::Signal::circles);
        item (m, dashes, "Signal solid, silence dashed", {}, true, style == Canvas::Signal::dashes);
        item (m, plain, "Don't show signal on cables", {}, true, style == Canvas::Signal::plain);
    }
    return m;
}

void MainComponent::menuItemSelected (int id, int) { run (id); }

void MainComponent::showRigMenu()
{
    getMenuForIndex (0, {}).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (rigButton),
                                           [safe = SafePointer<MainComponent> (this)] (int id)
    {
        if (safe != nullptr && id != 0)
            safe->run (id);
    });
}

void MainComponent::run (int command)
{
    switch (command)
    {
        case newLinear: case newParallel: case newStereo:
            whenSaved ([this, command]
            {
                newRig (command - newLinear);
                canvas.arrange();
                host.syncOutputs();
                dirty = false;
                updateBar();
            });
            break;
        case open:
            whenSaved ([this]
            {
                chooser = std::make_unique<juce::FileChooser> ("Open rig", folder.getChildFile ("Rigs"), "*.namrig");
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                      [this] (const juce::FileChooser& c)
                {
                    if (c.getResult().existsAsFile())
                        openRig (c.getResult());
                });
            });
            break;
        case save:      saveRig (false); break;
        case saveAs:    saveRig (true); break;
        case undo:      engine.undo(); canvas.positionsRestored(); edited(); break;
        case redo:      engine.redo(); canvas.positionsRestored(); edited(); break;
        case cut:       canvas.cutSelection(); break;
        case copy:      canvas.copySelection(); break;
        case paste:     canvas.paste(); break;
        case remove:    canvas.deleteSelection(); break;
        case arrange:   canvas.arrange(); break;
        case showAll:   canvas.showAll(); break;
        case invert:    setScheme (theme::otherVersion (theme::scheme)); break;
        case straightCables: setBentCables (false); break;
        case bentCables:     setBentCables (true); break;
        case waves:  setSignalStyle (Canvas::Signal::waves); break;
        case circles: setSignalStyle (Canvas::Signal::circles); break;
        case dashes: setSignalStyle (Canvas::Signal::dashes); break;
        case plain:  setSignalStyle (Canvas::Signal::plain); break;
        case preferences: showSettings(); break;
        case addFolder: sidebar.addFolder(); break;
        default:
            if (command >= firstWidth && command < firstAmplitude)
                setWidth (lineWidths[command - firstWidth]);
            else if (command >= firstAmplitude && command < firstScheme)
                setAmplitude (Canvas::amplitudes[command - firstAmplitude]);
            else if (command >= firstScheme && command < firstRecent)
                setScheme (command - firstScheme);
            else if (const auto files = rigFiles(); juce::isPositiveAndBelow (command - firstRecent, files.size()))
                whenSaved ([this, f = files[command - firstRecent]] { openRig (f); });
            break;
    }
}
