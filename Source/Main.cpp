#include "DemoAudio.h"
#include "MainComponent.h"

class NamRigApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }

    static void hideDockIcon()
    {
       #if JUCE_MAC
        juce::Process::setDockIconVisible (false);
       #endif
    }

    /** The plugin scanner starts this program again, so several copies may run. */
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        const auto args = getCommandLineParameterArray();

        if (args.contains (PluginCatalog::scanSwitch))
        {
            hideDockIcon();
            PluginCatalog::runScanChild (args);
        }

        const auto valueOf = [&args] (const char* name) -> juce::String
        {
            const auto i = args.indexOf (name);
            return i >= 0 ? args[i + 1] : juce::String();
        };

        auto data = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                        #if JUCE_MAC
                         .getChildFile ("Application Support")
                        #endif
                         .getChildFile ("NamRig");
        if (const auto other = valueOf ("--data"); juce::File::isAbsolutePath (other))
        {
            data = juce::File (other);
            RecorderProcessor::toTrash = [] (const juce::File& f) { return f.deleteFile(); };     // tests and pictures
        }
        else
            RecorderProcessor::folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("NamRig");
        data.createDirectory();

        // For development: draws the window to an image, without using audio devices.
        if (const auto image = valueOf ("--snapshot"); juce::File::isAbsolutePath (image))
        {
            snapshot (data, juce::File (image), args);
            return;
        }

        // For development: a real window that plays by itself, to photograph what reaches the screen.
        if (args.contains ("--live"))
        {
            live (data, args);
            return;
        }

        // For development: the cables at successive moments, below each other.
        if (const auto image = valueOf ("--film"); juce::File::isAbsolutePath (image))
        {
            film (data, juce::File (image), args);
            return;
        }

        if (args.contains ("--drag-test"))
        {
            dragTest (data);
            return;
        }

        window = std::make_unique<MainWindow> (getApplicationName(), data);
        window->main().startAudio();
    }

    void shutdown() override
    {
        window.reset();
        offscreen.reset();
        RecorderProcessor::finishSaving();      // after the window is gone
    }

    void systemRequestedQuit() override
    {
        if (window != nullptr)
            window->main().whenLoopsAreSafe ([] { quit(); });
        else
            quit();
    }

    void anotherInstanceStarted (const juce::String&) override {}

private:
    class MainWindow final : public juce::DocumentWindow
    {
    public:
        MainWindow (const juce::String& name, const juce::File& data)
            : DocumentWindow (name, juce::Colours::black, allButtons)
        {
            auto* content = new MainComponent (data);
            setUsingNativeTitleBar (true);
            setContentOwned (content, true);
            setResizable (true, false);
            setResizeLimits (980, 560, 10000, 10000);
            centreWithSize (getWidth(), getHeight());
           #if JUCE_MAC
            juce::MenuBarModel::setMacMainMenu (content);
           #else
            setMenuBar (content, 26);
           #endif
            setVisible (true);
        }

        ~MainWindow() override
        {
           #if JUCE_MAC
            juce::MenuBarModel::setMacMainMenu (nullptr);
           #else
            setMenuBar (nullptr);
           #endif
        }
        MainComponent& main() { return *static_cast<MainComponent*> (getContentComponent()); }
        /** Until something is clicked, the window has the focus and not its content. */
        bool keyPressed (const juce::KeyPress& k) override { return main().keyPressed (k) || DocumentWindow::keyPressed (k); }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    static void setWidth (MainComponent& m, const juce::StringArray& args)
    {
        if (args.contains ("--bold"))
            m.setWidth (2);
        if (args.contains ("--width"))
            m.setWidth (args[args.indexOf ("--width") + 1].getFloatValue());
    }

    static void chooseScheme (MainComponent& m, const juce::StringArray& args)
    {
        for (size_t i = 0; i < theme::schemes.size(); ++i)
            if (args.contains ("--scheme") && args[args.indexOf ("--scheme") + 1] == theme::schemes[i].name)
                m.setScheme ((int) i);
    }

    /** Input > board (gate, NAM, cab) > output */
    static NodeID boardRig (MainComponent& m)
    {
        auto& e = m.getEngine();
        const auto in = e.getNodes()[0], nam = e.getNodes()[1], out = e.getNodes()[2];
        const auto board = e.add ("board", { 360, 24 });
        e.remove (nam, false);
        e.connect ({ in, 0, board, 0 });
        e.connect ({ board, 0, out, 0 });
        m.getCanvas().select (board);
        for (auto* kind : { "block:gate", "block:nam", "block:cab" })
            m.getCanvas().addItem (kind);
        return board;
    }

    static void switchRig (Engine& e)
    {
        const auto nam = e.getNodes()[1], in = e.getNodes()[0], out = e.getNodes()[2];
        const auto a = e.add ("switchin", {}), b = e.add ("switchout", {}), in2 = e.add ("input", {}), out2 = e.add ("output", {});
        dynamic_cast<InputProcessor*> (e.get (in2))->left = dynamic_cast<InputProcessor*> (e.get (in2))->right = 1;
        dynamic_cast<OutputProcessor*> (e.get (out2))->left = 2;
        dynamic_cast<OutputProcessor*> (e.get (out2))->right = 3;
        e.disconnect ({ in, 0, nam, 0 });
        e.disconnect ({ nam, 0, out, 0 });
        for (auto& c : { Cable { in, 0, a, 0 }, Cable { in2, 0, a, 1 }, Cable { a, 0, nam, 0 },
                         Cable { nam, 0, b, 0 }, Cable { b, 0, out, 0 }, Cable { b, 1, out2, 0 } })
            e.connect (c);
    }

    /** A keyboard plays a synthesizer, beside the guitar. */
    static void midiRig (MainComponent& m)
    {
        juce::OwnedArray<juce::PluginDescription> found;
        PluginCatalog::scanHere ("AudioUnit", "AudioUnit:Synths/aumu,dls ,appl", found);
        auto& canvas = m.getCanvas();
        canvas.select ({});
        canvas.addItem ("block:midiin");
        canvas.addItem ("block:midifilter");
        const auto filter = m.getEngine().get (canvas.getSelectedNode());
        filter->param ("other")->value = filter->param ("program")->value = filter->param ("transport")->value = 0.0f;
        if (! found.isEmpty())
        {
            m.getCatalog().add (*found[0]);
            canvas.addItem ("plugin:" + found[0]->createIdentifierString());
        }
        canvas.arrange();
        canvas.select ({});
        canvas.showAll();
    }

    void snapshot (const juce::File& data, const juce::File& image, const juce::StringArray& args)
    {
        hideDockIcon();
        offscreen = std::make_unique<MainComponent> (data);
        auto& m = *offscreen;
        const auto size = juce::StringArray::fromTokens (args.contains ("--size") ? args[args.indexOf ("--size") + 1] : "1440x860", "x", {});
        m.setSize (size[0].getIntValue(), size[1].getIntValue());
        m.getHost().useDevices (std::make_unique<DemoAudio>());
        m.getHost().start();
        m.newRig (args.contains ("--parallel") ? 1 : args.contains ("--stereo") ? 2 : 0);
        if (args.contains ("--switch"))
            switchRig (m.getEngine());
        if (args.contains ("--board"))
            boardRig (m);
        for (const juce::String kind : { "recorder", "looper", "spectrum" })
            if (args.contains ("--" + kind))
            {
                const auto nodes = m.getEngine().getNodes();
                m.getCanvas().select (nodes[1]);
                m.getCanvas().addItem ("block:" + kind);
            }
        if (args.contains ("--midi"))
            midiRig (m);
        if (args.contains ("--volume"))
        {
            m.getCanvas().addItem ("block:volume");
            m.getCanvas().toggleCollapsed (m.getCanvas().getSelectedNode());
        }
        if (args.contains ("--column"))
            for (auto id : m.getEngine().getNodes())
                if (m.getEngine().get (id)->kind == "board")
                    m.getCanvas().toggleVertical (id);
        if (args.contains ("--small"))      // every second block
        {
            bool isSmall = false;
            for (auto id : m.getEngine().getNodes())
                m.getEngine().setCollapsed (id, isSmall = ! isSmall);
            m.getCanvas().sync();
        }
        if (const auto folder = RecorderProcessor::folder; args.contains ("--recorder") && folder.isAChildOf (data))
        {
            folder.createDirectory();       // names and lengths are all that can be seen
            for (auto& [name, seconds] : { std::pair { "2027-01-01 18-30-05", 134 }, { "2027-01-01 18-21-47", 58 }, { "2026-12-30 21-04-12", 201 }, { "2026-12-30 20-47-33", 96 }, { "2026-12-28 19-15-20", 312 } })
                folder.getChildFile (name + juce::String (".mp3")).replaceWithData (juce::MemoryBlock ((size_t) seconds * 32000, true).getData(), (size_t) seconds * 32000);
            for (auto* name : { "2027-01-01 18-30-05", "2027-01-01 18-21-47" })
            {
                const auto mp3 = folder.getChildFile (name + juce::String (".mp3"));
                juce::AudioBuffer<float> silence (1, (int) (mp3.getSize() / 4));
                silence.clear();
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (mp3.withFileExtension ("wav"));
                juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (8000).withNumChannels (1).withBitsPerSample (16))->writeFromAudioSampleBuffer (silence, 0, silence.getNumSamples());
                mp3.deleteFile();
            }
            recordings::refresh (true);
        }
        setWidth (m, args);
        if (args.contains ("--dashes"))
            m.setSignalStyle (Canvas::Signal::dashes);
        if (args.contains ("--circles"))
            m.setSignalStyle (Canvas::Signal::circles);
        if (args.contains ("--bent"))
            m.setBentCables (true);
        if (args.contains ("--light"))
            m.setScheme (theme::blackOnWhite);
        chooseScheme (m, args);

        juce::Timer::callAfterDelay (700, [&m, image, args]
        {
            for (auto& e : m.getLibrary().getEntries())     // fill the amps with whatever is there
                if (! e.isImpulse)
                    for (auto id : m.getEngine().getNodes())
                        if (auto* p = dynamic_cast<NamProcessor*> (m.getEngine().get (id)); p != nullptr && p->getFile() == juce::File())
                        {
                            p->load (e.file);
                            break;
                        }
            for (auto& e : m.getLibrary().getEntries())
                if (e.isImpulse)
                    for (auto id : m.getEngine().getNodes())
                        if (auto* p = dynamic_cast<CabProcessor*> (m.getEngine().get (id)))
                            p->load (e.file);
            m.getCanvas().arrange();
            if (args.contains ("--switch"))
            {
                for (auto id : m.getEngine().getNodes())    // everything left of and above zero
                    m.getEngine().setPosition (id, m.getEngine().getPosition (id) - juce::Point<int> (3000, 3000));
                m.getCanvas().sync();
                m.getCanvas().showAll();
                m.keyPressed (juce::KeyPress ('2', juce::ModifierKeys(), '2'));
            }
            for (auto id : m.getEngine().getNodes())
                if (m.getEngine().get (id)->kind == "nam")
                    m.getCanvas().select (id);
            if (args.contains ("--plugins"))   m.getSidebar().showTab (1);
            if (args.contains ("--blocks"))    m.getSidebar().showTab (2);
            if (args.contains ("--settings"))  m.showSettings();

            // Play a tone through the rig, so that meters and cables are alive.
            auto& e = m.getEngine();
            e.muted = false;
            e.prepare (48000, 512, 2, 2);
            m.resized();        // shows that it isn't muted
            juce::Timer::callAfterDelay (900, [&m, image, args]
            {
                LooperProcessor* looper = nullptr;
                for (auto id : m.getEngine().getNodes())
                    if (auto* l = dynamic_cast<LooperProcessor*> (m.getEngine().get (id)))
                        looper = l;
                if (looper != nullptr)
                {
                    looper->param ("snap")->value = 1.0f;
                    looper->param ("mode1")->value = 2.0f;
                    looper->param ("clicking")->value = 1.0f;
                    looper->param ("click")->value = -40.0f;
                    looper->press (LooperProcessor::selects (1));
                }
                if (args.contains ("--node"))
                {
                    // One amplifier, heard through two outputs, with different levels.
                    auto& e = m.getEngine();
                    const auto amp = e.getNodes()[1], out = e.getNodes()[2];
                    m.getCanvas().select (amp);
                    m.getCanvas().addItem ("block:node");
                    const auto node = m.getCanvas().getSelectedNode();
                    m.getCanvas().addItem ("block:volume");
                    const auto volume = m.getCanvas().getSelectedNode();
                    e.get (volume)->param ("level")->value = -8.0f;
                    const auto second = e.add ("output", e.getPosition (out) + juce::Point<int> (0, 240)), muted = e.add ("volume", e.getPosition (volume) + juce::Point<int> (0, 240));
                    e.get (muted)->param ("mute")->value = 1.0f;
                    e.connect ({ node, 0, muted, 0 });
                    e.connect ({ muted, 0, second, 0 });
                    m.getCanvas().sync();
                    m.getCanvas().arrange();
                    m.getCanvas().showAll();
                }
                for (auto id : m.getEngine().getNodes())
                    if (auto* p = m.getEngine().get (id); p->kind == "spectrum")
                    {
                        if (args.contains ("--colours"))
                            p->param ("colours")->value = args[args.indexOf ("--colours") + 1].getFloatValue();
                        if (args.contains ("--ridges"))
                        {
                            p->param ("ridges")->value = 1.0f;
                            p->param ("view")->value = 2.0f;
                        }
                    }
                // A channel with three tracks, two with one, and one that is being recorded.
                static constexpr std::pair<int, int> presses[] = { { 40, 0 }, { 228, 0 }, { 275, 0 }, { 369, 0 }, { 463, 0 }, { 557, 0 }, { 227, 1 }, { 603, 1 }, { 604, 2 }, { 698, 2 }, { 603, 3 } };
                const bool melody = looper != nullptr || args.contains ("--spectrum");
                const int numBlocks = melody ? 800 : 240;
                juce::AudioBuffer<float> in (2, 512), out (2, 512);
                constexpr double blocks = 48000 / 512.0;     // per second
                const auto start = Canvas::now() - numBlocks / blocks;
                for (int block = 0; block < numBlocks; ++block)
                {
                    for (auto& [when, track] : presses)
                        if (looper != nullptr && when == block)
                            looper->press (LooperProcessor::actionOf (track, LooperProcessor::record));
                    if (block % 3 == 0)
                    {
                        m.getCanvas().tick (start + block / blocks);
                        m.getCanvas().frame (start + block / blocks);
                        m.getEngine().tick();
                    }
                    for (int i = 0; i < 512; ++i)
                        for (int c = 0; c < 2; ++c)
                            in.setSample (c, i, 0.3f * std::exp (-(float) ((block * 512 + i) % 13000) / 3500.0f)
                                                    * (float) (std::sin ((block * 512 + i) * 0.0151) + 0.4 * std::sin ((block * 512 + i) * 0.0288)));
                    if (melody)         // plucked strings, one after another
                        for (int i = 0; i < 512; ++i)
                        {
                            static constexpr double notes[] = { 82.4, 123.5, 164.8, 207.7, 247, 329.6, 247, 207.7 };
                            const auto sample = block * 512 + i, t = sample % 13000;
                            const auto hz = notes[sample / 13000 % 8];
                            double v = 0;
                            for (int k = 1; k < 24; ++k)
                                v += std::sin (k * 0.9) / k * std::exp (-t * k / 26000.0) * std::sin (juce::MathConstants<double>::twoPi * hz * k * t / 48000);
                            for (int c = 0; c < 2; ++c)
                                in.setSample (c, i, (float) (0.25 * v * std::exp (-t / 7000.0)));
                        }
                    if (args.contains ("--midi") && block % 12 == 0)
                    {
                        static constexpr int keys[] = { 48, 60, 64, 67, 72, 67, 64, 60 };
                        auto& stream = MidiInputProcessor::stream;
                        const auto key = [&] (int n) { return keys[n / 12 % 8]; };
                        stream.add (stream.numberOf ("Keyboard"), juce::MidiMessage::noteOff (1, key (block + 84)));
                        stream.add (stream.numberOf ("Keyboard"), juce::MidiMessage::noteOn (1, key (block), (juce::uint8) (60 + block % 7 * 10)));
                    }
                    m.getEngine().process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 512);
                }
                juce::Timer::callAfterDelay (120, [&m, image, args]
                {
                    m.getCanvas().refreshNodes();
                    image.deleteFile();
                    juce::FileOutputStream stream (image);
                    if (args.contains ("--point"))
                        for (auto id : m.getEngine().getNodes())
                            for (auto* c : findView (m, id)->getChildren())
                                if (c->getTitle() == args[args.indexOf ("--point") + 1])
                                    m.getHelp().point (c, { 400, 100 });
                    juce::PNGImageFormat().writeImageToStream (m.createComponentSnapshot (m.getLocalBounds(), true, 2.0f), stream);
                    quit();
                });
            });
        });
    }

    struct LiveWindow final : juce::DocumentWindow, juce::Timer
    {
        LiveWindow (MainComponent& c, int number) : DocumentWindow ("NamRig live " + juce::String (number), juce::Colours::black, allButtons), m (c)
        {
            setUsingNativeTitleBar (true);
            setContentNonOwned (&m, true);
            setTopLeftPosition (60, 60);
            setVisible (true);
            startTimerHz (60);
        }
        void timerCallback() override
        {
            const auto now = Canvas::now();
            juce::AudioBuffer<float> in (2, 800), out (2, 800);
            for (int i = 0; i < 800; ++i, ++sample)
            {
                const auto t = (sample % 26000) / 48000.0;
                const auto v = (float) (0.3 * std::exp (-t * 6) * std::sin (sample * 0.0144));
                in.setSample (0, i, v);
                in.setSample (1, i, v);
            }
            m.getEngine().process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 800);
            if (now - last > 1 / 31.0)
            {
                last = now;
                m.getCanvas().tick (now);
            }
        }
        MainComponent& m;
        double last = 0;
        int sample = 0;
    };
    std::unique_ptr<LiveWindow> liveWindow;

    void live (const juce::File& data, const juce::StringArray& args)
    {
        offscreen = std::make_unique<MainComponent> (data);
        auto& m = *offscreen;
        m.setSize (1300, 760);
        m.newRig (args.contains ("--parallel") ? 1 : 0);
        if (args.contains ("--board"))
            boardRig (m);
        if (args.contains ("--many"))
            for (int i = 0; i < 24; ++i)
            {
                const auto next = m.getEngine().add ("gate", {});
                m.getEngine().connect ({ m.getEngine().getNodes()[(size_t) (i == 0 ? 0 : m.getEngine().getNodes().size() - 2)], 0, next, 0 });
            }
        m.setBentCables (args.contains ("--bent"));
        m.setSignalStyle (args.contains ("--circles") ? Canvas::Signal::circles : Canvas::Signal::waves);
        m.getEngine().prepare (48000, 800, 2, 2);
        m.getEngine().muted = false;
        m.getCanvas().arrange();
        m.getCanvas().showAll();
        setWidth (m, args);
        chooseScheme (m, args);
        liveWindow = std::make_unique<LiveWindow> (m, 1);
        juce::Timer::callAfterDelay (7500, [this] { liveWindow.reset(); quit(); });
    }

    void film (const juce::File& data, const juce::File& image, const juce::StringArray& args)
    {
        offscreen = std::make_unique<MainComponent> (data);
        auto& m = *offscreen;
        m.setSize (1440, 860);
        m.newRig (0);
        m.setBentCables (args.contains ("--bent"));
        if (args.contains ("--circles"))
            m.setSignalStyle (Canvas::Signal::circles);
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        const auto nodes = e.getNodes();
        e.setPosition (nodes[1], { 720, 24 });      // a long cable and one with corners
        e.setPosition (nodes[2], { 330, 230 });
        canvas.sync();
        e.prepare (48000, 512, 2, 2);

        constexpr int frames = 12, height = 110;
        juce::Image strip (juce::Image::RGB, 1500, frames * height, true);
        juce::Graphics g (strip);
        juce::AudioBuffer<float> in (2, 1600), out (2, 1600);
        juce::Random random (1);
        for (int tick = 0, sample = 0; tick < 150 + frames * 2; ++tick)
        {
            // Plucked about twice a second, with the unevenness of a real string.
            for (int i = 0; i < 1600; ++i, ++sample)
            {
                const auto t = (sample % 26000) / 48000.0;
                const auto v = (float) (0.3 * std::exp (-t * 6) * (1 + 0.5 * std::sin (t * 70)) * std::sin (sample * 0.0144) + 0.002 * (random.nextDouble() - 0.5));
                in.setSample (0, i, v);
                in.setSample (1, i, v);
            }
            e.process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 1600);
            canvas.tick (tick / 30.0);
            canvas.frame (tick / 30.0);
            if (tick >= 150 && tick % 2 == 0)
            {
                const auto y = (tick - 150) / 2 * height;
                g.drawImageAt (canvas.createComponentSnapshot ({ 300, 112, 750, height / 2 - 1 }, true, 2.0f), 0, y);
            }
        }
        image.deleteFile();
        juce::FileOutputStream stream (image);
        juce::PNGImageFormat().writeImageToStream (strip, stream);
        quit();
    }

    static NodeView* findView (juce::Component& parent, juce::AudioProcessorGraph::NodeID id)
    {
        for (auto* c : parent.getChildren())
        {
            if (auto* v = dynamic_cast<NodeView*> (c); v != nullptr && v->id == id)
                return v;
            if (auto* v = findView (*c, id))
                return v;
        }
        return nullptr;
    }

    /** Unplugs an audio interface and plugs it in again. */
    static int deviceTest (const juce::File& data)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "device: " << what << std::endl;
        };
        data.getChildFile ("NamRig.settings").deleteFile();     // of the last test
        data.createDirectory();

        const auto open = [&] (juce::StringArray connected, const std::function<void (MainComponent&, DemoAudio&)>& use)
        {
            MainComponent m (data);
            auto type = std::make_unique<DemoAudio>();
            auto& devices = *type;
            devices.connected = connected;
            m.getHost().useDevices (std::move (type));
            m.newRig (0);
            m.getHost().start();
            m.getEngine().muted = false;
            use (m, devices);
        };
        const auto box = [] (juce::Component& m, const juce::String& title)
        {
            const std::function<juce::ComboBox* (juce::Component&)> find = [&] (juce::Component& parent) -> juce::ComboBox*
            {
                for (auto* c : parent.getChildren())
                {
                    if (auto* b = dynamic_cast<juce::ComboBox*> (c); b != nullptr && b->getTitle() == title)
                        return b;
                    if (auto* b = find (*c))
                        return b;
                }
                return nullptr;
            };
            return find (m);
        };

        open ({ "USB interface", "Built-in" }, [&] (MainComponent& m, DemoAudio& devices)
        {
            auto& host = m.getHost();
            check (host.getSetup().outputDeviceName == "USB interface" && ! host.isLost(), "opens " + host.getSetup().outputDeviceName);
            m.showSettings();
            auto *in = box (m, "Input device"), *out = box (*in->getParentComponent(), "Output device");      // blocks have one, too
            check (in->getText() == "USB interface" && box (m, "Buffer size")->getText().startsWith ("64 samples"), "settings show it: " + box (m, "Buffer size")->getText());

            devices.connected = { "Built-in" };
            devices.changed();
            host.handleChanges();
            check (host.isLost() && m.getEngine().muted, "unplugging mutes instead of using the built-in microphone");
            check (out->getSelectedId() == 0 && out->getTextWhenNothingSelected() == "USB interface (not connected)", "settings say so: " + out->getTextWhenNothingSelected());

            devices.connected = { "USB interface", "Built-in" };
            devices.changed();
            host.handleChanges();
            check (! host.isLost() && host.getSetup().outputDeviceName == "USB interface" && out->getText() == "USB interface", "plugging it in again reconnects");

            devices.connected = { "Built-in" };
            devices.changed();
            host.handleChanges();
            in->setSelectedId (in->getItemId (in->getNumItems() - 1), juce::sendNotificationSync);
            check (! host.isLost() && host.error().isEmpty() && host.getSetup().outputDeviceName == "Built-in", "the built-in device can be chosen instead");
        });
        open ({ "USB interface" }, [&] (MainComponent& m, DemoAudio& devices)
        {
            // Recordings play here, and nowhere else.
            auto& host = m.getHost();
            auto& e = m.getEngine();
            auto& canvas = m.getCanvas();
            devices.connected = { "USB interface" };
            auto setup = host.getSetup();
            setup.inputDeviceName = setup.outputDeviceName = "USB interface";
            host.apply (setup);
            e.muted = true;                 // the guitar is silent, this is not
            canvas.select (e.getNodes()[1]);
            canvas.addItem ("block:recorder");
            const auto id = canvas.getSelectedNode();
            auto* output = dynamic_cast<OutputProcessor*> (e.get (e.getNodes()[2]));
            output->left = 2;
            output->right = 3;
            output->param ("level")->value = -6.0206f;
            e.routingChanged();

            const auto folder = RecorderProcessor::folder;
            folder.createDirectory();
            const auto file = folder.getChildFile ("2026-02-03 04-05-06.wav");
            {
                juce::AudioBuffer<float> tone (2, 44100 * 3);
                for (int i = 0; i < tone.getNumSamples(); ++i)
                {
                    tone.setSample (0, i, 0.5f * (float) std::sin (i * 2 * 3.14159265 * 441 / 44100));
                    tone.setSample (1, i, 0.25f);
                }
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
                juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100).withNumChannels (2).withBitsPerSample (24))->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
            }
            recordings::refresh (true);
            canvas.refreshNodes();
            auto& view = *findView (m, id);
            auto* name = buttonOf (view, "Play recording");
            check (name != nullptr && name->getButtonText() == "02-03 04:05:06 0:03", "a recording in the list");

            float peaks[4] {};
            const auto run = [&] (double seconds)
            {
                std::fill (std::begin (peaks), std::end (peaks), 0.0f);
                juce::AudioBuffer<float> in (2, 64), out (4, 64);
                in.clear();
                for (int n = (int) (seconds * 48000); n > 0; n -= 64)
                {
                    for (int c = 0; c < 4; ++c)
                        for (int i = 0; i < 64; ++i)
                            out.setSample (c, i, 9);
                    if (host.device() != nullptr)
                        DemoAudio::run (*host.device(), in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 4, 64);
                    for (int c = 0; c < 4; ++c)
                        peaks[c] = juce::jmax (peaks[c], out.getMagnitude (c, 0, 64));
                    if (n % 640 < 64)
                        juce::Thread::sleep (1);        // the file is read by a thread
                }
                host.updatePlayer();
                canvas.refreshNodes();
            };
            const auto silent = [&] { return *std::max_element (std::begin (peaks), std::end (peaks)) < 1.0e-6f; };
            const auto start = [&]
            {
                name->onClick();
                juce::Thread::sleep (60);
                run (0.5);
                return e.player.isPlaying() && peaks[2] > 0.2f;
            };
            host.updatePlayer();
            check (start() && std::abs (peaks[2] - 0.25f) < 0.01f && std::abs (peaks[3] - 0.125f) < 0.01f && peaks[0] < 1.0e-6f && peaks[1] < 1.0e-6f,
                   "plays through the channels and with the level of the output block: " + juce::String (peaks[2], 3) + ", " + juce::String (peaks[3], 3));
            check (name->getToggleState() && name->getTooltip().startsWith ("Stop"), "the list shows it");
            run (1);
            check (name->getButtonText().endsWith (" 0:01") || name->getButtonText().endsWith (" 0:02"), "and where it is: " + name->getButtonText());
            name->onClick();
            run (0.1);
            check (! e.player.isPlaying() && silent() && ! name->getToggleState(), "a second click stops it");
            check (start(), "plays again");
            run (4);
            check (! e.player.isPlaying() && name->getButtonText().endsWith (" 0:03"), "ends at the end");
            e.muted = false;
            host.updatePlayer();
            check (start(), "and once more");
            e.muted = true;
            host.updatePlayer();
            run (0.1);
            check (! e.player.isPlaying() && silent(), "mute stops it");
            check (start(), "and again");
            buttonOf (view, "Convert to MP3")->onClick();
            check (! e.player.isPlaying() && ! name->isEnabled(), "converting closes the file");
            for (int i = 0; i < 1000 && recordings::progress (file) >= 0; ++i)
                juce::Thread::sleep (5);
            recordings::refresh (true);
            canvas.refreshNodes();
            check (start() && e.player.getFile().hasFileExtension ("mp3") && std::abs (peaks[2] - 0.25f) < 0.03f, "plays the MP3: " + juce::String (peaks[2], 3));
            e.beginEdit();
            e.remove (id, true);
            host.updatePlayer();
            run (0.1);
            check (! e.player.isPlaying() && silent(), "removing the recorder stops it");
            e.undo();
            host.updatePlayer();
            canvas.refreshNodes();
            name = buttonOf (*findView (m, id), "Play recording");
            check (start(), "undo brings back the list");
            run (0.01);

            const auto outId = e.getNodes()[2];
            const auto other = e.add ("output", {});      // on channels 1 and 2
            canvas.sync();
            const auto muteBlock = [&] (bool on) { e.get (outId)->bypassed = on; host.updatePlayer(); };
            muteBlock (true);
            run (0.1);
            check (! e.player.isPlaying() && silent(), "muting its output block stops it, and no other block takes over");
            e.remove (other, false);
            name->onClick();
            run (0.1);
            check (! e.player.isPlaying() && silent(), "nothing plays through a muted block");
            muteBlock (false);
            check (start(), "unmuted, it plays");
            e.beginEdit();
            e.remove (outId, false);
            run (0.1);
            host.updatePlayer();
            run (0.1);
            check (! e.player.isPlaying() && silent(), "without an output block, it stops");
            name->onClick();
            check (! e.player.isPlaying(), "and can't play");
            e.undo();
            canvas.refreshNodes();
            name = buttonOf (*findView (m, id), "Play recording");
            e.muted = true;
            check (start(), "plays while the guitar is muted");
            m.keyPressed (juce::KeyPress ('m', {}, 'm'));
            check (! e.player.isPlaying() && e.muted, "M stops it and the guitar stays muted");
            m.keyPressed (juce::KeyPress ('m', {}, 'm'));
            check (! e.muted, "M again opens the guitar");
            m.keyPressed (juce::KeyPress ('m', {}, 'm'));

            check (start(), "plays before newer recordings come");
            juce::Array<juce::File> newer;
            for (int i = 0; i < 5; ++i)
            {
                newer.add (folder.getChildFile ("2026-02-04 04-05-0" + juce::String (i) + ".mp3"));
                e.player.getFile().copyFileTo (newer.getLast());
            }
            recordings::refresh (true);
            host.updatePlayer();
            check (! e.player.isPlaying(), "stops when it leaves the list");
            for (auto& f : newer)
                f.deleteFile();
            recordings::refresh (true);
            canvas.refreshNodes();

            devices.connected = { "USB interface", "Built-in" };
            devices.changed();
            host.handleChanges();
            check (start(), "plays before the interface is unplugged");
            devices.connected = { "Built-in" };
            devices.changed();
            run (0.1);
            check (silent(), "unplugged: not a sound from the built-in speakers");
            host.handleChanges();
            check (! e.player.isPlaying() && host.isLost(), "and it has stopped");
            devices.connected = { "USB interface" };
            devices.changed();
            host.handleChanges();
            check (! host.isLost() && start(), "connected again, it plays");
            const auto before = juce::Time::getMillisecondCounter();
            host.stop();
            check (! e.player.isPlaying() && juce::Time::getMillisecondCounter() - before < 1000, "closing stops it, at once");
            name->onClick();
            check (! e.player.isPlaying(), "without a device, nothing plays");
            host.start();
            setup = host.getSetup();
            setup.inputDeviceName = setup.outputDeviceName = "Built-in";      // as it was for the next test
            devices.connected = { "USB interface", "Built-in" };
            host.apply (setup);
            folder.deleteRecursively();
        });
        open ({ "USB interface", "Built-in" }, [&] (MainComponent& m, DemoAudio&)
        {
            check (m.getHost().getSetup().outputDeviceName == "Built-in" && ! m.getHost().isLost(), "and is remembered: " + m.getHost().getSetup().outputDeviceName);
        });
        return failures;
    }

    /** What cables show, and the settings. */
    static int signalTest (MainComponent& m, const juce::File& data)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "signal: " << what << std::endl;
        };
        m.newRig (0);
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        const auto in = e.getNodes()[0];
        e.prepare (48000, 512, 2, 2);

        juce::AudioBuffer<float> audio (2, 1600), out (2, 1600);
        int sample = 0;
        bool lopsided = false;
        double time = Canvas::now() + 100;
        const auto play = [&] (float level)     // one tick
        {
            for (int i = 0; i < 1600; ++i, ++sample)
                for (int c = 0; c < 2; ++c)
                    audio.setSample (c, i, lopsided ? (sample % 200 < 20 ? level : level * -0.25f) : level * (float) std::sin (sample * 0.0288));
            e.process (audio.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 1600);
            time += 1 / 30.0;
            canvas.tick (time);
            canvas.frame (time);
        };

        for (int i = 0; i < 60; ++i)
            play (0);
        check (! canvas.hasSignal (in) && canvas.waveAt (in, 0).high <= 0, "silence");

        // Weak and uneven, as when a note fades or an interface hums.
        int changes = 0;
        bool was = false;
        for (int i = 0; i < 300; ++i)
        {
            play (i % 20 < 5 ? 0.002f : 0.0002f);
            changes += canvas.hasSignal (in) != was ? 1 : 0;
            was = canvas.hasSignal (in);
        }
        check (was && changes == 1, "a weak signal doesn't blink: " + juce::String (changes) + " change");
        play (0.01f);
        int left = 0;
        while (canvas.hasSignal (in) && left < 1000)
        {
            play (0);
            ++left;
        }
        check (left > 25 && left < 90, "silence shows after " + juce::String (left) + " ticks");

        for (int i = 0; i < 400; ++i)
            play (0);
        play (0.5f);
        const auto front = [&]
        {
            float d = -1;
            for (float x = 0; x < 1000; x += 1)
                if (canvas.waveAt (in, x).high > 0.1f)
                    d = x;
            return d;
        };
        check (front() < 10, "a note starts at the block");
        for (int i = 0; i < 20; ++i)
            play (0.5f);
        const auto a = front();
        for (int i = 0; i < 48; ++i)
            play (0.5f);
        const auto b = front();
        check (std::abs (b - a - 48 * 96 / 30.0f) < 3, "and travels: " + juce::String (a) + " to " + juce::String (b));

        // The real shape of the sound, at the chosen size.
        juce::StringArray sizes;
        bool right = true;
        for (auto amplitude : Canvas::amplitudes)
        {
            m.setAmplitude (amplitude);
            for (int i = 0; i < 20; ++i)
                play (0.1f);
            const auto swing = canvas.waveAt (in, 10);
            const auto expected = amplitude <= 6 ? (float) amplitude : 6 + 4 * std::tanh ((amplitude - 6) / 4.0f);      // squeezed near the top
            right = right && std::abs (swing.high - expected) < 0.05f && std::abs (swing.low - swing.high) < 0.05f;
            sizes.add (juce::String (swing.high, 2));
        }
        check (right, "a tone at -20 dB with x1, x2, x4, x8, x16, in pixels: " + sizes.joinIntoString (", "));
        m.setAmplitude (4);
        lopsided = true;
        for (int i = 0; i < 20; ++i)
            play (0.1f);
        lopsided = false;
        const auto uneven2 = canvas.waveAt (in, 10);
        check (std::abs (uneven2.high - 4) < 0.1f && std::abs (uneven2.low - 1) < 0.1f, "up and down are drawn as they are: " + juce::String (uneven2.high) + " and " + juce::String (uneven2.low));

        // It moves on as a whole, without gaps.
        juce::Random random (1);
        int changed = 0, looked = 0;
        float thinnest = 99;
        for (int i = 0; i < 300; ++i)
        {
            play (0.05f + 0.15f * random.nextFloat());
            if (i < 200)
                continue;
            std::vector<float> shape;
            for (float x = 0.3f; x < 300; x += 1)
            {
                shape.push_back (canvas.waveAt (in, x).high);
                thinnest = juce::jmin (thinnest, shape.back());
            }
            canvas.showAt (time + 1 / 60.0);        // half a tick later: 1.6 pixels further
            for (size_t k = 0; k < shape.size(); ++k, ++looked)
                changed += std::abs (canvas.waveAt (in, 1.9f + (float) k).high - shape[k]) > 0.001f ? 1 : 0;
            canvas.showAt (time);
        }
        check (thinnest > 1.9f, "no gaps: at least " + juce::String (thinnest) + " pixels");
        check (changed < looked / 100, "it keeps its shape while it moves: " + juce::String (changed) + " of " + juce::String (looked) + " places differ");

        // Circles: evenly spaced, and each one moves on without changing its size.
        float uneven = 0, resized = 0, largest = 0, smallest = 9;
        int lost = 0;
        for (int i = 0; i < 240; ++i)
        {
            play ((i % 80 < 20 ? 0.5f : 0.01f) * (0.5f + 0.5f * random.nextFloat()));
            const auto now = canvas.circlesAlong (in, 300);
            for (size_t k = 1; k < now.size(); ++k)
                uneven = juce::jmax (uneven, std::abs (now[k].distance - now[k - 1].distance - 24));
            canvas.showAt (time + 1 / 60.0);
            const auto later = canvas.circlesAlong (in, 310);
            for (auto& one : now)
            {
                const auto same = std::find_if (later.begin(), later.end(), [&] (auto& l) { return std::abs (l.distance - one.distance - 1.6f) < 0.05f; });
                lost += same == later.end() ? 1 : 0;
                if (same != later.end())
                    resized = juce::jmax (resized, std::abs (same->radius - one.radius));
                largest = juce::jmax (largest, one.radius);
                smallest = juce::jmin (smallest, one.radius);
            }
            canvas.showAt (time);
        }
        check (uneven < 0.05f && lost == 0 && canvas.circlesAlong (in, 300).size() >= 12, "circles are evenly spaced and none gets lost: " + juce::String (uneven, 4) + ", " + juce::String (lost));
        check (resized < 0.02f && largest <= 5 && largest > smallest * 1.4f, "they keep their size, louder is larger: " + juce::String (resized, 4) + ", " + juce::String (smallest) + " to " + juce::String (largest));
        for (int i = 0; i < 400; ++i)
            play (0);
        check (canvas.circlesAlong (in, 600).empty(), "silence has no circles");
        for (int i = 0; i < 400; ++i)
            play (0);
        const bool still = canvas.movingArea().isEmpty();
        for (int i = 0; i < 30; ++i)
            play (0.5f);
        bool whole = true;
        for (auto id : e.getNodes())
            for (const bool input : { true, false })
                if (input ? id != in : id != e.getNodes()[2])
                {
                    auto* v = findView (m, id);
                    whole = whole && canvas.movingArea().contains (canvas.getLocalPoint (v, v->portPosition (input, 0) - v->getPosition()));
                }
        check (still && whole, "one area with all moving cables is drawn, and none in silence: " + canvas.movingArea().toString());

        // And it is drawn like that: each column of pixels over the cable is as high as the sound was.
        {
            canvas.arrange();
            for (int i = 0; i < 60; ++i)
                play (i < 52 ? 0.2f : 0.05f);
            const auto zoom = canvas.getZoom();
            auto *from = findView (m, in), *to = findView (m, e.getNodes()[1]);
            const auto a2 = canvas.getLocalPoint (from, (from->portPosition (false, 0) - from->getPosition()).toFloat());
            const auto b2 = canvas.getLocalPoint (to, (to->portPosition (true, 0) - to->getPosition()).toFloat());
            const auto picture = canvas.createComponentSnapshot (canvas.getLocalBounds(), true, 1.0f);
            int columns = 0, wrong = 0;
            for (auto x = (int) a2.x + 12; x < (int) b2.x - 12; ++x, ++columns)
            {
                float height = 0;
                for (int y = (int) a2.y - 25; y < (int) a2.y + 25; ++y)
                    height += picture.getPixelAt (x, y).getBrightness();
                float least = 99, most = 0;         // of what this column may show
                for (float d = -2; d <= 2; d += 0.5f)
                {
                    const auto swing = canvas.waveAt (in, ((float) x + 0.5f - a2.x) / zoom + d);
                    least = juce::jmin (least, (swing.low + swing.high) * zoom);
                    most = juce::jmax (most, (swing.low + swing.high) * zoom);
                }
                wrong += height < least - 1 || height > most + 1 ? 1 : 0;
            }
            check (std::abs (a2.y - b2.y) < 1 && columns > 20 && wrong == 0, "drawn as high as the sound was: " + juce::String (columns - wrong) + " of " + juce::String (columns) + " columns");
        }

        // Painting many moving cables must stay cheap.
        for (int i = 0; i < 100; ++i)
            play (0.5f);
        double times[4] {};
        for (int s = 0; s < 4; ++s)
        {
            m.setSignalStyle ((Canvas::Signal) s);
            canvas.createComponentSnapshot (canvas.getLocalBounds(), true, 2.0f);
            const auto start = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < 10; ++i)
                canvas.createComponentSnapshot (canvas.getLocalBounds(), true, 2.0f);
            times[s] = (juce::Time::getMillisecondCounterHiRes() - start) / 10;
        }
        check (juce::jmax (times[0], times[1]) < times[3] + 15, "ms per full picture with waves, circles, dashes, plain: " + juce::String (times[0], 1) + ", " + juce::String (times[1], 1)
                                                                 + ", " + juce::String (times[2], 1) + ", " + juce::String (times[3], 1));

        m.newRig (0);
        auto last = e.getNodes()[0];
        for (int i = 0; i < 24; ++i)
        {
            const auto next = e.add ("gate", { 0, 0 });
            e.connect ({ last, 0, next, 0 });
            last = next;
        }
        canvas.arrange();
        canvas.showAll();
        for (int i = 0; i < 30; ++i)
            play (0.01f);
        for (int s : { 0, 1, 3 })
        {
            m.setSignalStyle ((Canvas::Signal) s);
            const auto start = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < 10; ++i)
                canvas.createComponentSnapshot (canvas.getLocalBounds(), true, 2.0f);
            times[s] = (juce::Time::getMillisecondCounterHiRes() - start) / 10;
        }
        check (juce::jmax (times[0], times[1]) < times[3] * 1.5 + 5, "ms with 27 blocks, with waves, circles and plain: " + juce::String (times[0], 1) + ", " + juce::String (times[1], 1) + ", " + juce::String (times[3], 1));

        const std::function<juce::Slider* (juce::Component&)> findSlider = [&] (juce::Component& parent) -> juce::Slider*
        {
            for (auto* c : parent.getChildren())
            {
                if (auto* s = dynamic_cast<juce::Slider*> (c); s != nullptr && s->getTitle() == "Width of lines and icons")
                    return s;
                if (auto* s = findSlider (*c))
                    return s;
            }
            return nullptr;
        };
        auto* lines = findSlider (m);

        // The panel shows and changes the same settings as the menu.
        m.showSettings();
        const std::function<juce::ComboBox* (juce::Component&, const juce::String&)> find = [&] (juce::Component& parent, const juce::String& title) -> juce::ComboBox*
        {
            for (auto* c : parent.getChildren())
            {
                if (auto* box = dynamic_cast<juce::ComboBox*> (c); box != nullptr && box->getTitle() == title)
                    return box;
                if (auto* box = find (*c, title))
                    return box;
            }
            return nullptr;
        };
        auto *signal = find (m, "Signal on cables"), *shape = find (m, "Cable shape"), *colours = find (m, "Colours"), *size = find (m, "Wave amplitude");
        const bool complete = signal != nullptr && shape != nullptr && colours != nullptr && lines != nullptr && size != nullptr && find (m, "Input device") != nullptr && find (m, "Output device") != nullptr;
        check (complete, "the panel has input, output and view");
        if (complete)
        {
            check (signal->getSelectedItemIndex() == 3, "it shows the current state");
            for (int i = signal->getNumItems(); --i >= 0;)      // ends with the first one, waves
            {
                signal->setSelectedItemIndex (i, juce::sendNotificationSync);
                m.saveSession();
                MainComponent next (data);
                check ((int) canvas.getSignalStyle() == i && next.getCanvas().getSignalStyle() == canvas.getSignalStyle(), "chosen and remembered: " + signal->getText());
            }
            for (int i : { 4, 0, 2 })
            {
                size->setSelectedItemIndex (i, juce::sendNotificationSync);
                m.saveSession();
                MainComponent next (data);
                check (canvas.getAmplitude() == Canvas::amplitudes[i] && next.getCanvas().getAmplitude() == Canvas::amplitudes[i], "amplitude remembered: " + size->getText());
            }
            shape->setSelectedItemIndex (1, juce::sendNotificationSync);
            colours->setSelectedItemIndex (1, juce::sendNotificationSync);
            check (canvas.getSignalStyle() == Canvas::Signal::waves && canvas.hasBentCables() && theme::scheme == theme::blackOnWhite, "choices apply at once");
            m.keyPressed (juce::KeyPress ('b', juce::ModifierKeys::commandModifier, 0));
            check (shape->getSelectedItemIndex() == 0, "shortcuts update the panel");
            // Every scheme: remembered, and readable everywhere.
            const auto contrast = [] (juce::Colour a, juce::Colour b)
            {
                const auto brightness = [] (juce::Colour c)
                {
                    const auto linear = [] (float v) { return v <= 0.04045f ? v / 12.92f : std::pow ((v + 0.055f) / 1.055f, 2.4f); };
                    return 0.2126f * linear (c.getFloatRed()) + 0.7152f * linear (c.getFloatGreen()) + 0.0722f * linear (c.getFloatBlue());
                };
                const auto x = brightness (a), y = brightness (b);
                return (juce::jmax (x, y) + 0.05f) / (juce::jmin (x, y) + 0.05f);
            };
            const auto invert = [&] { m.keyPressed (juce::KeyPress ('i', juce::ModifierKeys::commandModifier, 0)); };
            for (int i = colours->getNumItems(); --i >= 0;)     // ends with white on black
            {
                colours->setSelectedItemIndex (i, juce::sendNotificationSync);
                const bool applied = theme::scheme == i;
                m.saveSession();
                {
                    MainComponent next (data);
                    check (applied && theme::scheme == i, "colours remembered: " + colours->getText());
                }
                float text = 99;
                for (auto c : { theme::ink(), theme::title(), theme::signal(), theme::value(), theme::alert(), theme::select(), theme::on(), theme::paper().overlaidWith (theme::dim()) })
                    text = juce::jmin (text, contrast (c, theme::paper()));
                const auto lines = contrast (theme::line(), theme::paper());
                check (text >= 4.0f && lines >= 3.0f, "and readable: text " + juce::String (text, 1) + ", lines " + juce::String (lines, 1));
                invert();
                const juce::String other (theme::schemes[(size_t) theme::scheme].name), name (theme::schemes[(size_t) i].name);
                const bool pair = i < 2 || (theme::isLight (i) ? name == other + " light" : other == name + " light");
                check (pair && theme::isLight (i) == (theme::paper().getBrightness() < 0.5f), "cmd I: from " + name + " to " + other);
                invert();
                check (theme::scheme == i, "and back");
            }
            for (const float width : { 2.3f, 4.0f, 1.0f })
            {
                lines->setValue (width, juce::sendNotificationSync);
                const bool applied = std::abs (theme::width - width) < 0.01f;
                const auto icon = theme::iconSize();
                m.saveSession();
                MainComponent next (data);
                check (applied && std::abs (theme::width - width) < 0.01f && (width > 1) == (icon > theme::fontSize), "lines of " + juce::String (width, 1) + " px, icons of " + juce::String (icon, 1) + ", remembered");
            }
            {
                // From before there was a slider.
                const auto old = data.getSiblingFile ("old-settings");
                old.createDirectory();
                old.getChildFile ("NamRig.settings").replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<PROPERTIES><VALUE name=\"bold\" val=\"1\"/></PROPERTIES>\n");
                {
                    MainComponent next (old);
                    check (std::abs (theme::width - 2) < 0.01f, "the former bold lines are 2 px");
                }
                old.deleteRecursively();
                m.setWidth (1);
            }
            auto* panel = signal->getParentComponent()->getParentComponent();
            check (panel->isKeyboardFocusContainer(), "tab stays in the panel");
            for (auto* c : signal->getParentComponent()->getChildren())
                if (! signal->getParentComponent()->getLocalBounds().contains (c->getBounds()))
                    check (false, "a control is outside of the panel");
        }
        return failures;
    }

    /** Ports sit in the middle of the sides, or divide them evenly. */
    static int portTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "ports: " << what << std::endl;
        };
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        const auto crooked = [&]        // cables between single ports that are not straight
        {
            int n = 0;
            for (auto& c : e.getCables())
                if (e.get (c.src)->numOutPorts == 1 && (e.get (c.dst)->numInPorts == 1 || (e.get (c.dst)->kind == "output" && c.dstPort == 0)))
                    n += findView (m, c.src)->portPosition (false, c.srcPort).y != findView (m, c.dst)->portPosition (true, c.dstPort).y ? 1 : 0;
            return n;
        };
        const auto even = [&]
        {
            for (auto id : e.getNodes())
                for (const bool input : { true, false })
                {
                    if (e.boardOf (id) != NodeID())
                        continue;
                    auto* v = findView (m, id);
                    std::vector<int> at;
                    for (int i = 0; i < (input ? e.get (id)->numInPorts : e.get (id)->numOutPorts); ++i)
                        at.push_back (v->portOffset (input, i));
                    std::sort (at.begin(), at.end());
                    const auto h = (float) v->getHeight(), n = (float) at.size();
                    for (size_t i = 0; i < at.size(); ++i)
                        if (std::abs ((float) at[i] - h * ((float) i + 0.5f) / n) > 1)
                            return false;
                }
            return true;
        };
        for (int rig = 0; rig < 5; ++rig)
        {
            m.newRig (rig < 3 ? rig : 0);
            if (rig == 3)
                boardRig (m);
            if (rig == 4)
                switchRig (e);
            canvas.arrange();
            const juce::String name = juce::StringArray { "one amp", "two amps", "left and right", "board", "switches" }[rig];
            check (even() && (rig == 4 || crooked() == 0), name + ": evenly placed, straight cables where possible");
            if (rig == 3)
            {
                canvas.toggleVertical (e.getNodes()[2]);
                check (even() && crooked() == 0, "also in a column");
            }
            for (auto id : e.getNodes())
                if (e.boardOf (id) == NodeID())
                    canvas.toggleCollapsed (id);
            check (even() && (rig == 4 || crooked() == 0), name + ", collapsed: still straight");
        }

        // In older rigs, cables met the blocks at their titles.
        m.newRig (0);
        const auto nodes = e.getNodes();
        for (size_t i = 0; i < nodes.size(); ++i)
            e.setPosition (nodes[i], { 24 + (int) i * 340, 24 });
        auto rig = e.save();
        rig.setProperty ("version", 2, nullptr);
        check (m.loadRig (*rig.createXml(), true, {}) && crooked() == 0, "an older rig keeps its straight cables");
        rig = e.save();
        const auto before = e.getPosition (e.getNodes()[1]);
        check (m.loadRig (*rig.createXml(), true, {}) && e.getPosition (e.getNodes()[1]) == before, "a new one stays as it is");

        // Recorders are taller than they were.
        m.newRig (0);
        canvas.arrange();
        canvas.select (e.getNodes()[1]);
        canvas.addItem ("block:recorder");
        canvas.arrange();
        const auto recorder = canvas.getSelectedNode(), below = e.add ("gate", {});
        canvas.sync();
        const auto old = e.getPosition (recorder) + juce::Point<int> (0, NodeView::listHeight / 2);
        e.setPosition (recorder, old);
        e.setPosition (below, old + juce::Point<int> (0, findView (m, recorder)->getHeight() - NodeView::listHeight + 30));
        rig = e.save();
        rig.setProperty ("version", 3, nullptr);
        check (m.loadRig (*rig.createXml(), true, {}) && crooked() == 0, "a recorder of an older rig keeps its straight cables");
        const auto last = e.getNodes()[e.getNodes().size() - 1], list = e.getNodes()[e.getNodes().size() - 2];
        check (e.get (last)->kind == "gate" && e.get (list)->kind == "recorder" && e.getPosition (last).y > e.getPosition (list).y + findView (m, list)->getHeight(), "and what was below it makes room");

        // Small switches are taller than they were.
        m.newRig (0);
        canvas.select (e.getNodes()[1]);
        canvas.addItem ("block:switchout");
        canvas.arrange();
        const auto small = canvas.getSelectedNode();
        canvas.toggleCollapsed (small);
        canvas.arrange();
        constexpr int more = (NodeView::squarePitch - NodeView::portPitch) * 3;
        const auto was = e.getPosition (small);
        e.setPosition (small, was + juce::Point<int> (0, more / 2));
        const auto under = e.add ("gate", was + juce::Point<int> (0, more / 2 + findView (m, small)->getHeight() - more + 12));
        juce::ignoreUnused (under);
        rig = e.save();
        rig.setProperty ("version", 4, nullptr);
        bool covered = false;
        const bool loads = m.loadRig (*rig.createXml(), true, {});
        for (auto id : e.getNodes())
            if (e.get (id)->kind == "switchout")
            {
                check (loads && e.getPosition (id) == was, "a small switch of an older rig stays in line");
                for (auto other : e.getNodes())
                    covered = covered || (other != id && findView (m, other)->getBounds().intersects (findView (m, id)->getBounds().reduced (NodeView::overhang, 0)));
            }
        check (! covered, "and what was below it makes room");
        rig = e.save();
        rig.setProperty ("version", 4, nullptr);        // from a build in which they were tall already
        const auto place = [&] { for (auto id : e.getNodes()) if (e.get (id)->kind == "switchout") return e.getPosition (id); return juce::Point<int>(); };
        const auto tall = place();
        check (m.loadRig (*rig.createXml(), true, {}) && place() == tall, "one that has its place already stays there");

        // Loopers have a row more than they had.
        for (const char* kind : { "looper1", "looper2", "looper" })
        {
            m.newRig (0);
            canvas.select (e.getNodes()[1]);
            canvas.addItem ("block:" + juce::String (kind));
            canvas.arrange();
            const auto looper = canvas.getSelectedNode();
            const auto at = e.getPosition (looper);
            const auto before = at + juce::Point<int> (0, NodeView::startHeight / 2 / e.get (looper)->numInPorts);
            e.setPosition (looper, before);
            e.add ("gate", before + juce::Point<int> (0, findView (m, looper)->getHeight() - NodeView::startHeight + 12));
            rig = e.save();
            rig.setProperty ("version", 5, nullptr);
            const bool ok = m.loadRig (*rig.createXml(), true, {});
            bool overlap = false;
            for (auto id : e.getNodes())
                if (LooperProcessor::isKind (e.get (id)->kind))
                {
                    check (ok && e.getPosition (id) == at, juce::String (kind) + " of an older rig: the cable to its first input stays straight");
                    for (auto other : e.getNodes())
                        overlap = overlap || (other != id && findView (m, other)->getBounds().intersects (findView (m, id)->getBounds().reduced (NodeView::overhang, 0)));
                }
            check (! overlap, "and what was below it makes room");
        }
        return failures;
    }

    /** Records with the buttons of the block. */
    static int recorderTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "recorder: " << what << std::endl;
        };
        m.newRig (0);
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        canvas.arrange();
        canvas.select (e.getNodes()[1]);
        canvas.addItem ("block:recorder");
        const auto id = canvas.getSelectedNode();
        auto* r = dynamic_cast<RecorderProcessor*> (e.get (id));
        check (r != nullptr && e.getCables().size() == 3, "joins the chain");
        if (r == nullptr)
            return failures;
        const auto button = [&] (const juce::String& title) -> juce::Button&
        {
            for (auto* c : findView (m, id)->getChildren())
                if (c->getTitle() == title)
                    return *dynamic_cast<juce::Button*> (c);
            jassertfalse;
            return *dynamic_cast<juce::Button*> (findView (m, id)->getChildComponent (0));
        };
        auto &record = button ("Record"), &save = button ("Save as MP3"), &remove = button ("Delete take");
        check (record.getButtonText() == "REC" && ! save.isEnabled() && ! remove.isEnabled(), "ready");
        e.prepare (48000, 512, 2, 2);
        const auto play = [&]
        {
            juce::AudioBuffer<float> in (2, 48000), out (2, 48000);
            for (int i = 0; i < 48000; ++i)
                for (int c = 0; c < 2; ++c)
                    in.setSample (c, i, i < 12000 ? 0.0f : 0.3f * (float) std::sin (i * 0.0288));
            e.process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 48000);
        };
        record.onClick();
        check (r->isRecording() && record.getButtonText() == "STOP" && record.getToggleState() && ! save.isEnabled(), "REC starts");
        play();
        e.beginEdit();
        e.undo();
        check (r->isRecording(), "undo doesn't interrupt it");
        record.onClick();
        check (r->hasTake() && save.isEnabled() && remove.isEnabled() && record.getButtonText() == "REC", "STOP: " + r->status());
        save.onClick();
        check (! record.isEnabled() && ! save.isEnabled(), "busy while saving");
        for (int i = 0; i < 1000 && r->isSaving(); ++i)
        {
            juce::Thread::sleep (5);
            e.tick();
        }
        canvas.refreshNodes();
        check (r->isSaved() && r->lastFile().existsAsFile() && record.isEnabled(), r->status() + " in " + r->lastFile().getParentDirectory().getFileName());
        const auto mp3 = r->lastFile();
        remove.onClick();
        check (! r->hasTake() && mp3.existsAsFile() && mp3.getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.wav").isEmpty(), "deleting the take keeps the mp3");
        canvas.toggleCollapsed (id);
        canvas.refreshNodes();
        check (! record.isVisible(), "collapsed");

        // Removing the block while it records, and undoing that.
        r->start (describeRig (e, id));
        play();
        canvas.removeNode (id);
        e.undo();
        auto* again = dynamic_cast<RecorderProcessor*> (e.get (id));
        check (again != nullptr && again->hasTake() && std::abs (again->seconds() - 1) < 0.01, "undo brings back the block with its take: " + (again != nullptr ? again->status() : juce::String()));
        if (again != nullptr)
            again->lastFile().deleteFile();
        mp3.deleteFile();
        return failures;
    }

    static juce::Button* buttonOf (NodeView& v, const juce::String& title, int which = 0)
    {
        for (auto* c : v.getChildren())
            if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getTitle() == title && which-- == 0)
                return b;
        return nullptr;
    }

    static juce::Button* buttonWith (NodeView& v, const juce::String& text)
    {
        for (auto* c : v.getChildren())
            if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == text)
                return b;
        return nullptr;
    }

    static juce::ComboBox* boxIn (NodeView& v, const juce::String& title)
    {
        for (auto* c : v.getChildren())
            if (auto* b = dynamic_cast<juce::ComboBox*> (c); b != nullptr && b->getTitle() == title)
                return b;
        return nullptr;
    }

    /** The line at the bottom. */
    static int helpTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "help: " << what << std::endl;
        };
        auto& help = m.getHelp();
        const auto size = m.getBounds();
        m.newRig (0);
        m.getCanvas().addItem ("block:looper");
        auto& looper = *findView (m, m.getCanvas().getSelectedNode());
        for (int i = 0; i < 400; ++i)
            help.tick();
        help.point (nullptr, {});
        const auto keys = help.text();
        check (keys.startsWith ("drag ") && help.getHeight() == HelpLine::height && help.getBottom() == m.getHeight(), "how to begin: " + keys);
        bool hits = false;
        help.getInterceptsMouseClicks (hits, hits);
        check (! hits, "clicks go through it");

        auto& all = *buttonOf (looper, "Stop or play all loops");
        help.point (&all, { 600, 300 });
        check (help.text() == all.getTooltip() && help.getHeight() == HelpLine::height, "a button: " + help.text());
        help.point (&m.getCanvas(), { 600, 300 });
        check (help.text() == keys, "nothing under the mouse: how to begin");

        // Every control of every block and of the window, in the smallest window: all of the text can be read.
        for (const auto width : { 980, 1440 })
        {
            m.setSize (width, 560);
            int looked = 0, longest = 0;
            juce::StringArray cut;
            const std::function<void (juce::Component&)> look = [&] (juce::Component& c)
            {
                if (auto* client = dynamic_cast<juce::TooltipClient*> (&c); client != nullptr && client->getTooltip().isNotEmpty())
                {
                    help.point (&c, { 600, 200 });
                    ++looked;
                    longest = juce::jmax (longest, help.getHeight());
                    if (help.text() != client->getTooltip().replace ("\n", theme::utf (" · ")))
                        cut.add (client->getTooltip());
                }
                for (auto* child : c.getChildren())
                    look (*child);
            };
            for (auto& [kind, title] : Engine::builtInKinds())
                m.getEngine().add (kind, { 50, 50 });
            m.getCanvas().sync();
            m.getCanvas().refreshNodes();
            look (m);
            check (looked > 100 && cut.isEmpty() && longest <= HelpLine::height + HelpLine::rowHeight * 3, juce::String (width) + " wide: " + juce::String (looked) + " texts, up to " + juce::String (longest) + " high. " + cut.joinIntoString (" | "));
        }

        // A long one never hides what it is about.
        m.setSize (980, 560);
        auto& mode = *boxIn (*findView (m, looper.id), "Mode 1");
        for (const int y : { 200, 490, 515, 530, 550 })
        {
            help.point (&mode, { 600, y });
            check (help.getY() > y || help.getHeight() == HelpLine::height, "mouse at " + juce::String (y) + ": the line begins at " + juce::String (help.getY()));
        }

        // The settings are above it.
        m.setSize (980, 534);
        m.showSettings();
        help.point (nullptr, {});
        juce::Button* done = nullptr;
        const std::function<void (juce::Component&)> find = [&] (juce::Component& c)
        {
            if (auto* b = dynamic_cast<juce::Button*> (&c); b != nullptr && b->getButtonText() == "done" && b->isShowing() == m.isShowing())
                done = b;
            for (auto* child : c.getChildren())
                find (*child);
        };
        find (m);
        if (done != nullptr)
            check (m.getLocalArea (done->getParentComponent(), done->getParentComponent()->getLocalBounds()).getBottom() <= help.getY(), "the settings end above it in the smallest window");
        else
            check (false, "the settings are open");
        if (done != nullptr)
            done->onClick();
        m.setSize (980, 560);

        // Messages come first, until the mouse goes somewhere else.
        help.point (&all, { 600, 300 });
        m.say ("Saved");
        for (int i = 0; i < 200; ++i)
            help.tick();
        check (help.text() == "Saved", "a message stays while the mouse does");
        help.point (&mode, { 600, 300 });
        help.tick();
        check (help.text().startsWith ("Recording again"), "and makes room when it moves on");
        m.say ("Saved");
        help.point (&all, { 600, 300 });
        for (int i = 0; i < 60; ++i)
            help.tick();
        check (help.text() == "Saved", "but not at once");
        help.point (nullptr, {});
        for (int i = 0; i < 360; ++i)
            help.tick();
        check (help.text() == keys, "after a while, it goes");
        {
            auto gone = std::make_unique<juce::TextButton>();
            gone->setTooltip ("gone");
            help.point (gone.get(), {});
            gone.reset();
            m.say ("x");
            help.point (nullptr, {});
            for (int i = 0; i < 400; ++i)
                help.tick();
            check (help.text() == keys, "the component may go");
        }
        m.setBounds (size);
        m.newRig (0);
        return failures;
    }

    /** The looper, the spectrum and the list of recordings, with their controls. */
    /** Blocks for MIDI, and instruments. */
    static int midiTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "midi: " << what << std::endl;
        };
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();

        juce::PluginDescription d;      // not installed, but it has its place
        d.name = "Test Synth";
        d.manufacturerName = "Tests";
        d.pluginFormatName = "VST3";
        d.fileOrIdentifier = "/nowhere/Test Synth.vst3";
        d.isInstrument = true;
        d.numOutputChannels = 2;
        m.getCatalog().add (d);
        const auto synth = "plugin:" + d.createIdentifierString();
        const auto kindOf = [&] (NodeID id) { return e.get (id) != nullptr ? e.get (id)->kind : juce::String ("none"); };
        const auto wired = [&]          // every cable, as "midiin>instrument"
        {
            juce::StringArray all;
            for (auto& c : e.getCables())
                all.add (kindOf (c.src) + ">" + kindOf (c.dst));
            all.sort (false);
            return all.joinIntoString (" ");
        };
        const auto apart = [&]
        {
            const auto nodes = e.getNodes();
            for (auto a : nodes)
                for (auto b : nodes)
                    if (a != b && findView (m, a)->getBounds().reduced (NodeView::overhang, 0).intersects (findView (m, b)->getBounds().reduced (NodeView::overhang, 0)))
                        return false;
            return true;
        };
        const auto fresh = [&] { m.newRig (0); canvas.arrange(); canvas.select ({}); };

        // Whatever comes first, they find each other, and the guitar stays as it is.
        const juce::String input = "block:midiin", filter = "block:midifilter";
        for (auto& order : { std::vector { input, filter, synth }, { synth, input, filter }, { input, synth, filter }, { filter, synth, input }, { synth, filter, input }, { filter, input, synth } })
            for (const bool selected : { true, false })
            {
                fresh();
                for (auto& what : order)
                {
                    if (! selected)
                        canvas.select ({});
                    canvas.addItem (what);
                }
                juce::String names;
                for (auto& what : order)
                    names << what.fromFirstOccurrenceOf (":", false, false).substring (0, 8) << " ";
                check (wired() == "input>nam instrument>output midifilter>instrument midiin>midifilter nam>output" && apart(), names + (selected ? "one after another: " : "unselected: ") + wired());
            }

        fresh();
        canvas.addItem (input);
        const auto keys = canvas.getSelectedNode();
        canvas.addItem ("block:gate");
        check (wired() == "gate>output input>nam nam>gate", "an effect doesn't follow a MIDI input: " + wired());
        canvas.select (keys);
        canvas.addItem (synth);
        const auto instrument = canvas.getSelectedNode();
        canvas.addItem ("block:volume");
        check (wired() == "gate>output input>nam instrument>volume midiin>instrument nam>gate volume>output", "but an instrument: " + wired());
        canvas.select (instrument);
        canvas.addItem (synth);
        check (wired().contains ("midiin>instrument midiin>instrument"), "one input plays two instruments");

        // With an instrument beside it, effects still go to the guitar.
        fresh();
        canvas.addItem (synth);
        const auto first = canvas.getSelectedNode();
        for (const char* effect : { "block:gate", "block:volume" })
        {
            canvas.select ({});
            canvas.addItem (effect);
        }
        check (wired() == "gate>volume input>nam instrument>output nam>gate volume>output", "effects go to the guitar, not to the instrument: " + wired());
        // A second keyboard for the same instrument.
        canvas.select (first);
        canvas.addItem (input);
        canvas.select (first);
        canvas.addItem (input);
        check (wired().contains ("midiin>instrument midiin>instrument"), "two keyboards play one instrument: " + wired());
        // Dropped somewhere, they are not connected. A filter connects them.
        for (const int which : { 0, 1, 2 })
        {
            fresh();
            canvas.addItem (input, juce::Point<int> (100, 700));
            const auto loose = canvas.getSelectedNode();
            canvas.addItem (synth, juce::Point<int> (500, 700));
            check (wired() == "input>nam nam>output", "dropped: not connected");
            canvas.select (which == 0 ? loose : which == 1 ? canvas.getSelectedNode() : NodeID());
            canvas.addItem (filter);
            check (wired() == "input>nam midifilter>instrument midiin>midifilter nam>output" && apart(), "a filter goes between them: " + wired());
        }

        // On a board, there is only sound.
        fresh();
        canvas.addItem ("block:board");
        const auto board = canvas.getSelectedNode();
        for (auto& what : { input, filter, synth })
        {
            canvas.select (board);
            canvas.addItem (what);
            check (e.getPedals (board).empty() && ! canvas.addPedal (board, 0, what), "not on a pedalboard: " + what.substring (0, 16));
        }
        canvas.copySelection();
        canvas.select (board);
        canvas.paste();
        check (e.getPedals (board).empty() && kindOf (canvas.getSelectedNode()) == "instrument", "nor when it is pasted");

        // Cables by hand. Dropped anywhere on a block, they find the port that fits.
        fresh();
        const auto in = e.add ("midiin", { 0, 600 }), pass = e.add ("midifilter", { 400, 600 }), gate = e.add ("gate", { 800, 600 });
        canvas.sync();
        const auto drag = [&] (NodeID from, bool isInput, NodeID to)
        {
            canvas.startCable (from, isInput, 0);
            const auto at = findView (m, to)->getBounds().getCentre();
            canvas.moveCable (at);
            m.createComponentSnapshot (m.getLocalBounds());
            canvas.finishCable (at);
        };
        const auto before = e.getCables().size();
        drag (in, false, gate);
        check (e.getCables().size() == before && m.getHelp().text().contains ("Square ports"), "MIDI doesn't go into an effect: " + m.getHelp().text());
        drag (gate, false, pass);
        check (e.getCables().size() == before, "nor sound into a filter");
        drag (pass, true, in);
        check (e.getCables().size() == before + 1 && e.isMidi (e.getCables().back()), "backwards from the filter to the input");
        canvas.sync();

        // Dropped on a cable: only what fits goes into it.
        const auto middleOf = [&] (const Cable& c)
        {
            return (findView (m, c.src)->portPosition (false, c.srcPort) + findView (m, c.dst)->portPosition (true, c.dstPort)) / 2;
        };
        const auto midi = e.getCables().back();
        canvas.addItem ("block:gate", middleOf (midi));
        check (std::find (e.getCables().begin(), e.getCables().end(), midi) != e.getCables().end(), "a gate leaves the MIDI cable alone");
        e.undo();
        canvas.sync();
        canvas.addItem (filter, middleOf (midi));
        check (e.getCables().size() == before + 2 && wired().contains ("midifilter>midifilter midiin>midifilter"), "a filter goes into it: " + wired());

        // The blocks themselves.
        fresh();
        canvas.addItem (input);
        canvas.addItem (filter);
        canvas.addItem (synth);
        canvas.refreshNodes();
        NodeID ids[3];
        for (auto id : e.getNodes())
            for (int i = 0; i < 3; ++i)
                if (kindOf (id) == (i == 0 ? "midiin" : i == 1 ? "midifilter" : "instrument"))
                    ids[i] = id;
        auto& stream = MidiInputProcessor::stream;
        auto* source = dynamic_cast<MidiInputProcessor*> (e.get (ids[0]));
        auto* devices = boxIn (*findView (m, ids[0]), "MIDI device");
        check (devices != nullptr && devices->getText() == "all devices", "the input hears all devices");
        source->setDevice ("Gone keyboard");
        canvas.refreshNodes();
        check (devices->getText() == "Gone keyboard", "a device that isn't connected stays chosen");
        source->setDevice ("Other keyboard");
        canvas.refreshNodes();
        check (devices->getNumItems() == 2 && devices->getText() == "Other keyboard", "the list follows");
        source->setDevice ("Gone keyboard");
        canvas.refreshNodes();
        devices->setSelectedId (1, juce::sendNotificationSync);
        check (source->getDevice().isEmpty() && e.canUndo(), "choosing another one");
        e.undo();
        canvas.refreshNodes();
        check (source->getDevice() == "Gone keyboard" && devices->getText() == "Gone keyboard", "and undoing it");
        auto* channel = boxIn (*findView (m, ids[0]), "Channel");
        channel->setSelectedItemIndex (10, juce::sendNotificationSync);
        check (source->param ("channel")->get() == 10.0f && channel->getText() == "10", "the channel");
        for (auto& group : MidiFilterProcessor::groups)
        {
            bool found = false;
            for (auto* c : findView (m, ids[1])->getChildren())
                if (auto* b = dynamic_cast<juce::ToggleButton*> (c); b != nullptr && b->getButtonText() == group.name)
                {
                    found = b->getToggleState() && b->getTooltip().isNotEmpty() && b->getWidth() > (int) (theme::cell() * (float) (b->getButtonText().length() + 4));
                    b->setToggleState (false, juce::sendNotificationSync);
                }
            check (found && ! e.get (ids[1])->param (group.id)->on(), juce::String ("the switch ") + group.name);
        }
        for (const bool small : { false, true })
            for (auto id : ids)
            {
                if (e.isCollapsed (id) != small)
                    canvas.toggleCollapsed (id);
                auto& v = *findView (m, id);
                bool inside = true;
                for (auto* c : v.getChildren())
                    inside = inside && (! c->isVisible() || c->getBounds().isEmpty() || v.card().contains (c->getBounds()));
                check (inside, kindOf (id) + (small ? " small: " : ": ") + "everything is inside, " + v.getLocalBounds().toString());
            }
        check (findView (m, ids[2])->getTooltip().isNotEmpty() && buttonOf (*findView (m, ids[2]), "") != nullptr, "an instrument that can't be loaded says so: " + findView (m, ids[2])->getTooltip());

        // Messages travel along the cable, however it is drawn.
        source->setDevice ({});
        source->param ("channel")->value = 0.0f;
        e.prepare (48000, 480, 2, 2);
        juce::AudioBuffer<float> silence (2, 480), out (2, 480);
        silence.clear();
        int ticks = 3000;
        const auto play = [&] (int n)
        {
            for (int i = 0; i < n; ++i)
            {
                e.process (silence.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 480);
                if (i % 3 == 0)
                    canvas.tick (++ticks / 30.0);
            }
            canvas.showAt (ticks / 30.0);
        };
        const auto tallest = [&]
        {
            float most = 0;
            for (int x = 0; x < 200; ++x)
                most = juce::jmax (most, canvas.waveAt (ids[0], (float) x).high);
            return most;
        };
        play (300);
        check (tallest() == 0 && ! canvas.hasSignal (ids[0]), "nothing moves while nothing is played");
        stream.add (stream.numberOf ("Keyboard"), juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110));
        play (90);
        check (tallest() > 3, "a key travels along the cable: " + juce::String (tallest(), 1));
        for (const auto style : { Canvas::Signal::waves, Canvas::Signal::circles, Canvas::Signal::dashes, Canvas::Signal::plain })
        {
            canvas.setSignalStyle (style);
            m.createComponentSnapshot (m.getLocalBounds(), true, 2.0f);
        }
        canvas.setSignalStyle (Canvas::Signal::waves);

        check (MidiMonitor::describe (0x643c90) == "note C4  force 100" && MidiMonitor::describe (0x003c80) == "note C4 off" && MidiMonitor::describe (0x7f40b0) == "cc 64  127"
                 && MidiMonitor::describe (0x4000e0) == "bend 0" && MidiMonitor::describe (0xfa) == "start" && MidiMonitor::describe (0).isEmpty(), "messages in words");
        return failures;
    }

    static int blocksTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "blocks: " << what << std::endl;
        };
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        int sample = 0;
        const auto play = [&] (int n, double hz)
        {
            juce::AudioBuffer<float> in (2, 480), out (2, 480);
            for (; n > 0; n -= 480)
            {
                for (int i = 0; i < 480; ++i, ++sample)
                    for (int c = 0; c < 2; ++c)
                        in.setSample (c, i, (c == 0 ? 0.5f : -0.5f) * (float) std::sin (juce::MathConstants<double>::twoPi * hz * sample / 48000));
                e.process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 480);
                if (sample % 1440 == 0)
                {
                    canvas.tick (sample / 48000.0);
                    if (e.tick())
                        canvas.refreshNodes();
                }
            }
        };
        const auto inside = [] (NodeView& v)
        {
            for (auto* c : v.getChildren())
                if (c->isVisible() && ! c->getBounds().isEmpty() && ! v.card().contains (c->getBounds()))
                    return false;
            return true;
        };
        const auto add = [&] (const char* kind)
        {
            m.newRig (0);
            canvas.arrange();
            canvas.select (e.getNodes()[0]);
            canvas.addItem ("block:" + juce::String (kind));
            e.prepare (48000, 480, 2, 2);
            dynamic_cast<InputProcessor*> (e.get (e.getNodes()[0]))->right = 1;     // the sides are opposite
            e.routingChanged();
            const auto id = canvas.getSelectedNode();
            bool overlap = false;
            for (auto a : e.getNodes())
                for (auto b : e.getNodes())
                    overlap = overlap || (a != b && findView (m, a)->card().translated (findView (m, a)->getX(), findView (m, a)->getY())
                                                      .intersects (findView (m, b)->card().translated (findView (m, b)->getX(), findView (m, b)->getY())));
            check (e.get (id)->kind == kind && e.getCables().size() == 3 && ! overlap && inside (*findView (m, id)), juce::String (kind) + " joins the chain and has enough room");
            return id;
        };

        {
            const auto id = add ("spectrum");
            auto& v = *findView (m, id);
            SpectrumDisplay* display = nullptr;
            for (auto* c : v.getChildren())
                if (auto* d = dynamic_cast<SpectrumDisplay*> (c))
                    display = d;
            for (const int detail : { 0, 1, 2 })
                for (const double hz : { 110.0, 1000.0, 7000.0 })
                {
                    e.get (id)->param ("detail")->value = (float) detail;
                    play (48000, hz);
                    const auto at = display->levelAt (hz);
                    const auto caption = display->caption();
                    const auto shown = caption.fromFirstOccurrenceOf (": ", false, false).getDoubleValue();
                    check (std::abs (at + 6) < 1.6f && display->levelAt (hz * 2) < -50 && std::abs (shown - hz) < (detail == 0 ? 2.5 : 1.0), juce::String (hz) + " Hz: " + juce::String (at, 1) + " dB, " + caption);
                }
            check (display->caption().contains ("A8") && std::abs (e.get (e.getNodes()[1])->outPeak) < 10, "names the note");
            e.get (id)->param ("freeze")->value = 1.0f;
            play (4800, 7000);
            play (48000, 200);
            check (display->levelAt (200) < -50, "frozen");
            e.get (id)->param ("freeze")->value = 0.0f;
            const auto picture = [&] { return display->createComponentSnapshot (display->getLocalBounds(), true, 1.0f); };
            for (const int view : { 0, 1, 2 })
            {
                e.get (id)->param ("view")->value = (float) view;
                play (288000, 200);     // until the last row
                const auto image = picture();
                // 200 Hz: a third of the way from 20 Hz to 20 kHz. In the spectrogram it's a bright column.
                const auto x = image.getWidth() / 3;
                int bright = 0;
                for (int y = 130; y < 160; ++y)
                    bright += image.getPixelAt (x, y).getBrightness() > 0.6f && image.getPixelAt (x + 60, y).getBrightness() < 0.3f ? 1 : 0;
                check (view == 1 ? bright < 10 : bright == 30, "view " + juce::String (view) + ": " + juce::String (bright) + " of 30 rows show the tone");
            }
            e.get (id)->param ("freeze")->value = 1.0f;
            std::set<juce::uint32> different;
            const auto normal = picture();
            for (int colours = 1; colours <= 6; ++colours)
            {
                e.get (id)->param ("colours")->value = (float) colours;
                play (1440, 200);
                const auto image = picture();
                const auto x = image.getWidth() / 3;
                const auto tone = image.getPixelAt (x, 140), quiet = image.getPixelAt (x + 60, 140);
                different.insert (tone.getARGB());
                check (tone != quiet && std::abs (tone.getPerceivedBrightness() - quiet.getPerceivedBrightness()) > 0.2f && image.getPixelAt (x, 250) == tone,
                       e.get (id)->param ("colours")->choices[colours] + ": the tone is " + tone.toDisplayString (false) + ", the rest " + quiet.toDisplayString (false));
            }
            check (different.size() == 6, "six different colours, also of what is frozen");
            e.get (id)->param ("colours")->value = 0.0f;
            play (1440, 200);
            check (picture().getPixelAt (picture().getWidth() / 3, 140) == normal.getPixelAt (normal.getWidth() / 3, 140), "and back");
            e.get (id)->param ("freeze")->value = 0.0f;
            m.setScheme (theme::blackOnWhite);
            play (1440, 200);
            check (picture().getPixelAt (picture().getWidth() / 3, 140).getBrightness() < 0.4f, "changes its colours");
            m.setScheme (theme::whiteOnBlack);
            e.get (id)->param ("view")->value = 2.0f;
            {
                // Lines one behind the other: each has a summit at the tone and is flat elsewhere.
                auto& hills = *dynamic_cast<juce::ToggleButton*> (buttonWith (v, "Ridges"));
                hills.setToggleState (true, juce::sendNotificationSync);
                check (e.get (id)->param ("ridges")->on(), "ridges are switched on");
                play (288000, 200);
                const auto lines = [&] (const juce::Image& image, int x)
                {
                    std::vector<int> at;
                    for (int y = 1; y < display->getHeight() - 20; ++y)
                        if (image.getPixelAt (x, y).getBrightness() > 0.35f && image.getPixelAt (x, y).getBrightness() >= image.getPixelAt (x, y - 1).getBrightness()
                             && image.getPixelAt (x, y).getBrightness() > image.getPixelAt (x, y + 1).getBrightness())
                            at.push_back (y);
                    return at;
                };
                const auto image = picture();
                const auto flat = lines (image, image.getWidth() * 2 / 3), summit = lines (image, image.getWidth() / 3);
                int even = 0;
                for (size_t i = 1; i < flat.size(); ++i)
                    even += std::abs (flat[i] - flat[i - 1] - 9) <= 1 ? 1 : 0;
                check (flat.size() > 18 && even >= (int) flat.size() - 2, "ridges: " + juce::String ((int) flat.size()) + " lines at equal distances");
                check (! summit.empty() && ! flat.empty() && flat.front() - summit.front() > 25, "ridges: a tone is a mountain, " + juce::String (flat.empty() || summit.empty() ? 0 : flat.front() - summit.front()) + " high");
                play (1440 * 3, 200);
                const auto later = lines (picture(), image.getWidth() * 2 / 3);
                check (later.size() > 2 && flat.size() > 2 && (later[2] - flat[2] + 9) % 9 == 3, "ridges: they move one pixel for each picture");
                for (int colours = 1; colours <= 6; ++colours)
                {
                    e.get (id)->param ("colours")->value = (float) colours;
                    play (1440, 200);
                    const auto drawn = picture();
                    const auto brightest = [&] (int x, int from, int to)
                    {
                        float most = 0;
                        for (int y = from; y < to; ++y)
                            most = juce::jmax (most, drawn.getPixelAt (x, y).getPerceivedBrightness());
                        return most;
                    };
                    const auto x = image.getWidth() / 3, top = summit.empty() ? 1 : summit.front();
                    const auto peak = juce::jmax (brightest (x - 1, 1, top + 14), brightest (x, 1, top + 14), brightest (x + 1, 1, top + 14));
                    const auto flats = lines (drawn, image.getWidth() * 2 / 3);
                    float line = 1;
                    for (auto y : flats)
                        line = juce::jmin (line, drawn.getPixelAt (image.getWidth() * 2 / 3, y).getBrightness());
                    check (flats.size() > 18 && line > 0.5f && peak > 0.6f,
                           "ridges in " + e.get (id)->param ("colours")->choices[colours] + ": " + juce::String ((int) flats.size()) + " lines, brightness " + juce::String (line, 2) + ", of a peak " + juce::String (peak, 2));
                }
                e.get (id)->param ("colours")->value = 0.0f;
            }
            e.get (id)->param ("view")->value = 0.0f;
            double analysing = 0, drawing = 0;
            for (const float drawn : { 2.0f, 0.0f })        // as ridges, then as colours
            {
                e.get (id)->param ("view")->value = drawn;
                e.get (id)->param ("ridges")->value = drawn > 0 ? 1.0f : 0.0f;
                const auto start = juce::Time::getMillisecondCounterHiRes();
                for (int i = 0; i < 30; ++i)
                    play (1440, 200);
                const auto analysed = juce::Time::getMillisecondCounterHiRes();
                for (int i = 0; i < 10; ++i)
                    display->createComponentSnapshot (display->getLocalBounds(), true, 2.0f);
                analysing = juce::jmax (analysing, (analysed - start) / 30);
                drawing = juce::jmax (drawing, (juce::Time::getMillisecondCounterHiRes() - analysed) / 10);
                check (true, juce::String (drawn > 0 ? "ridges" : "colours") + " take " + juce::String ((juce::Time::getMillisecondCounterHiRes() - analysed) / 10, 2) + " ms to draw");
            }
            const auto before = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < 10; ++i)
                m.createComponentSnapshot (m.getLocalBounds(), true, 2.0f);
            const auto window = (juce::Time::getMillisecondCounterHiRes() - before) / 10;      // some machines are slow
            check (analysing < window * 2 + 5 && drawing < window * 2 + 5, "ms to analyse and to draw: " + juce::String (analysing, 2) + ", " + juce::String (drawing, 2));
            canvas.toggleCollapsed (id);
            check (findView (m, id)->card().getWidth() == NodeView::collapsedWidth && ! display->isVisible(), "collapsed");
            canvas.toggleCollapsed (id);
            check (findView (m, id)->card().getWidth() == NodeView::cardWidthOf ("spectrum") && display->isVisible(), "and back");
        }
        {
            // A node is a circle: its sides are for cables, its middle moves it.
            const auto id = add ("node");
            auto& v = *findView (m, id);
            bool empty = true;
            for (auto* c : v.getChildren())
                empty = empty && ! c->isVisible();
            check (empty && v.card().getWidth() == NodeView::nodeSize && v.getHeight() == NodeView::nodeSize, "node: a circle without controls");
            const auto c = v.card();
            check (v.portAt ({ c.getX() + 3, c.getCentreY() }, true) == 0 && v.portAt ({ c.getRight() - 3, c.getCentreY() }, false) == 0
                     && v.portAt (c.getCentre(), true) < 0 && v.portAt (c.getCentre(), false) < 0, "node: an input, an output, and a place to move it");
            const auto cables = e.getCables().size();
            const auto other = e.add ("output", e.getPosition (id) + juce::Point<int> (200, 300));
            canvas.sync();
            canvas.startCable (id, false, 0);
            canvas.moveCable (findView (m, other)->portPosition (true, 0));
            canvas.finishCable (findView (m, other)->portPosition (true, 0));
            check (e.getCables().size() == cables + 1, "node: a second cable from the same circle");
            canvas.toggleCollapsed (id);
            check (! e.isCollapsed (id) && v.getHeight() == NodeView::nodeSize, "node: stays as it is");
        }
        {
            const auto id = add ("volume");
            auto& v = *findView (m, id);
            auto& mute = *buttonOf (v, "Mute");
            e.get (id)->param ("level")->value = -6.0f;
            mute.onClick();
            check (e.get (id)->param ("mute")->on() && mute.getToggleState() && mute.getButtonText() == "muted" && e.canUndo(), "volume: muted");
            e.undo();
            canvas.sync();
            check (! e.get (id)->param ("mute")->on() && ! mute.getToggleState() && mute.getButtonText() == "mute", "volume: undo lets it through again");
            mute.onClick();
            buttonOf (v, "Bypass")->onClick();
            check (! mute.getToggleState() && ! mute.isEnabled(), "volume: switched off, it isn't shown as muted");
            buttonOf (v, "Bypass")->onClick();
            check (mute.getToggleState() && mute.isEnabled(), "volume: and on again, it is");
            mute.onClick();
            canvas.toggleCollapsed (id);
            canvas.refreshNodes();
            juce::Component* slider = nullptr;
            for (auto* c : v.getChildren())
                if (dynamic_cast<ParamSlider*> (c) != nullptr)
                    slider = c;
            auto& level = *slider;
            check (mute.isVisible() && ! level.isVisible() && v.getHeight() < 40 && v.getLocalBounds().contains (mute.getBounds()), "volume: small, it still has its button");
            for (const bool muted : { true, false })
            {
                mute.onClick();
                check (e.get (id)->param ("mute")->on() == muted && mute.getButtonText() == (muted ? "muted" : "mute") && mute.isVisible(), muted ? "volume: and can be muted" : "volume: and heard again");
                for (const bool chosen : { true, false })
                {
                    canvas.select (chosen ? id : NodeID());
                    const auto image = v.createComponentSnapshot (mute.getBounds().expanded (3, 0), true, 1.0f);
                    float least = 1, most = 0;
                    for (int x = 0; x < image.getWidth(); ++x)
                    {
                        least = juce::jmin (least, image.getPixelAt (x, image.getHeight() / 2).getBrightness());
                        most = juce::jmax (most, image.getPixelAt (x, image.getHeight() / 2).getBrightness());
                    }
                    check (most - least > 0.4f, "volume: the small button can be seen");
                }
            }
            canvas.toggleCollapsed (id);
            check (mute.isVisible() && level.isVisible(), "volume: and large again");

            // Copied with the keyboard.
            const auto key = [&] (char c) { return m.keyPressed (juce::KeyPress (c, juce::ModifierKeys::commandModifier, 0)); };
            const auto count = [&] { return e.getNodes().size(); };
            const auto before = count();
            canvas.select (id);
            key ('c');
            key ('v');
            const auto copy = canvas.getSelectedNode();
            check (count() == before + 1 && copy != id && e.get (copy)->kind == "volume" && std::abs (e.get (copy)->param ("level")->get() + 6) < 0.01f
                     && ! findView (m, copy)->getBounds().intersects (v.getBounds()) && e.getPosition (copy).x == e.getPosition (id).x, "a copy below the original");
            key ('v');
            check (count() == before + 2 && ! findView (m, canvas.getSelectedNode())->getBounds().intersects (findView (m, copy)->getBounds()), "and another one");
            key ('z');
            check (count() == before + 1, "undone");
            canvas.select (copy);
            key ('x');
            check (count() == before && e.get (copy) == nullptr, "cut");
            const auto board = e.add ("board", { 0, 900 });
            canvas.sync();
            canvas.select (board);
            key ('v');
            key ('v');
            check (e.getPedals (board).size() == 2 && e.get (e.getPedals (board)[1])->kind == "volume", "onto the board that is selected");
            canvas.select (board);
            key ('c');
            key ('v');
            check (canvas.getSelectedNode() != board && e.getPedals (canvas.getSelectedNode()).size() == 2, "a board with its pedals");
            canvas.select (e.getPedals (board)[0]);
            key ('c');
            m.newRig (0);
            key ('v');
            check (e.getNodes().size() == 4 && e.get (canvas.getSelectedNode())->kind == "volume", "into another rig");
        }
        for (const char* kind : { "spectrum", "looper", "gate" })
        {
            // Dropped on a cable.
            m.newRig (0);
            canvas.arrange();
            const auto nodes = e.getNodes();
            const auto a = findView (m, nodes[1]), b = findView (m, nodes[2]);
            const auto middle = (a->getPosition() + juce::Point<int> (a->getWidth(), a->getHeight() / 2) + b->getPosition() + juce::Point<int> (0, b->getHeight() / 2)) / 2;
            canvas.addItem ("block:" + juce::String (kind), middle);
            const auto id = canvas.getSelectedNode();
            bool overlap = false;
            for (auto x : e.getNodes())
                for (auto y : e.getNodes())
                    overlap = overlap || (x != y && findView (m, x)->getBounds().reduced (NodeView::overhang, 0).intersects (findView (m, y)->getBounds().reduced (NodeView::overhang, 0)));
            check (e.getCables().size() == 3 && e.get (id)->kind == kind && ! overlap && std::abs (findView (m, id)->getBounds().getCentreY() - middle.y) <= 12, juce::String (kind) + " dropped on a cable has enough room, in line with the others");
        }
        {
            const auto id = add ("looper");
            auto& v = *findView (m, id);
            auto& l = *dynamic_cast<LooperProcessor*> (e.get (id));
            LooperProcessor::roundTrip = 0;
            const auto state = [&] (int track) { return l.show (track).state; };
            using State = LooperProcessor::State;
            auto &rec = *buttonOf (v, "Record loop"), &stop = *buttonOf (v, "Play loop"), &clear = *buttonOf (v, "Clear loop");
            auto& mode = *boxIn (v, "Mode 1");
            auto& all = *buttonOf (v, "Stop or play all loops");
            play (4800, 110);
            check (rec.getButtonText() == "rec" && ! stop.isEnabled() && ! clear.isEnabled() && ! all.isEnabled(), "an empty looper");
            rec.onClick();
            play (24000, 110);
            check (state (0) == State::recording && rec.getButtonText() == "end" && rec.getToggleState(), "records");
            rec.onClick();
            play (4800, 110);
            check (state (0) == State::playing && rec.getButtonText() == "dub" && stop.getButtonText() == "stop" && all.getButtonText() == "stop all" && m.getEngine().getNodes().size() == 4, "plays");
            mode.setSelectedItemIndex (1, juce::sendNotificationSync);
            play (1440, 110);
            check (rec.getButtonText() == "over" && e.canUndo(), "overwrites from now on");
            e.undo();
            play (1440, 110);
            check (rec.getButtonText() == "dub" && state (0) == State::playing, "undo changes the option, not the loop");
            l.setKey (LooperProcessor::stopAll, 2 << 16 | 1 << 8 | 90);
            play (14400, 110);
            check (all.getTooltip() == "Stops all loops (MIDI cc90)", "tooltip: " + all.getTooltip());
            mode.setSelectedItemIndex (2, juce::sendNotificationSync);
            e.undo();
            check (MidiFeed::nameOf (l.keyFor (LooperProcessor::stopAll)) == "cc90", "undo leaves the pedals alone");
            l.setKey (LooperProcessor::stopAll, -1);
            auto& second = *buttonOf (v, "Record loop", 1);
            second.onClick();
            play (9600, 110);
            check (state (1) == State::recording && state (0) == State::playing, "a second one while the first plays");
            all.onClick();
            play (4800, 110);
            check (state (0) == State::stopped && state (1) == State::stopped && all.getButtonText() == "play all", "stops all");

            auto& midi = *buttonOf (v, "MIDI control");
            midi.onClick();
            check (rec.getButtonText() == "-" && ! rec.getToggleState(), "the buttons show their pedals");
            rec.onClick();
            check (rec.getButtonText() == "?" && state (0) == State::stopped, "waits for a pedal");
            LooperProcessor::midi.add (juce::MidiMessage::controllerEvent (1, 64, 127));
            play (4800, 110);
            check (rec.getButtonText() == "cc64" && state (0) == State::stopped, "is assigned, without recording");
            rec.onClick();
            rec.onClick();
            check (rec.getButtonText() == "-", "clicked twice: no pedal");
            rec.onClick();
            LooperProcessor::midi.add (juce::MidiMessage::controllerEvent (1, 64, 127));
            play (4800, 110);
            midi.onClick();
            LooperProcessor::midi.add (juce::MidiMessage::controllerEvent (1, 64, 127));
            play (4800, 110);
            check (state (0) == State::dubbing && rec.getButtonText() == "end", "the pedal presses the button");
            const auto rig = e.save();
            e.load (rig);
            auto* loaded = dynamic_cast<LooperProcessor*> (e.get (e.getNodes()[3]));
            check (loaded != nullptr && MidiFeed::nameOf (loaded->keyFor (0)) == "cc64" && ! loaded->hasLoops(), "the rig remembers its pedals");
            e.undo();
            auto* back = dynamic_cast<LooperProcessor*> (e.get (id));
            check (back != nullptr && back->hasLoops() && back->hasUnsavedLoops(), "undo brings back the rig with its loops");
            bool asked = true;
            m.newRig (0);
            const auto left = e.unsavedLoops();
            check (left.size() == 1, "loops of the former rig are not forgotten");
            for (int i = 0; i < 150; ++i)       // more than undo remembers
                e.beginEdit();
            check (e.unsavedLoops().size() == 1, "even if undo can't bring them back");
            {
                const auto folder = juce::File::createTempFile (".loops");
                juce::Array<juce::File> written;
                check (LooperProcessor::save (*left[0], folder, {}, written).isEmpty() && written.size() == 2, "and can be saved: " + juce::String (written.size()));
                folder.deleteRecursively();
            }
            m.whenLoopsAreSafe ([&] { asked = false; });
            check (! asked, "without loops, nothing is asked when closing");
            LooperProcessor::roundTrip = 0;
        }
        {
            // Channels with several tracks.
            m.newRig (0);
            const auto id = add ("looper2");
            auto& v = *findView (m, id);
            auto& l = *dynamic_cast<LooperProcessor*> (e.get (id));
            using L = LooperProcessor;
            LooperProcessor::roundTrip = 0;
            const auto run = [&] (int samples) { play (samples, 110); canvas.tick (Canvas::now()); e.tick(); };
            std::vector<LoopDisplay*> displays;
            for (auto* c : v.getChildren())
                if (auto* d = dynamic_cast<LoopDisplay*> (c))
                    displays.push_back (d);
            check (displays.size() == 2 && buttonOf (v, "Record loop", 2) == nullptr && v.getWidth() == NodeView::cardWidthOf ("looper") + NodeView::overhang * 2, "a looper with two channels");

            // Something below it, which must make room.
            const auto below = e.add ("gate", e.getPosition (id) + juce::Point<int> (0, v.getHeight() + 12));
            canvas.sync();
            const auto height = v.getHeight();
            const auto place = e.getPosition (below).y;
            auto* rec = buttonOf (v, "Record loop");
            const auto recAt = rec->getBounds();
            boxIn (v, "Mode 1")->setSelectedItemIndex (2, juce::sendNotificationSync);
            rec->onClick();
            run (24000);
            check (displays[0]->text() == "bar 1.2" || displays[0]->text() == "bar 1.1", "shows bar and beat: " + displays[0]->text());
            run (24000 * 4);
            check (displays[0]->text().startsWith ("bar 2."), "and the next bar: " + displays[0]->text());
            rec->onClick();
            run (4800);
            check (rec->getButtonText() == "rec" && rec->getTooltip() == "Records another track", "overtrack");
            rec->onClick();
            run (24000);
            rec->onClick();
            run (9600);
            check (l.tracksOf (0).size() == 2 && displays[0]->getHeight() == LoopDisplay::trackHeight * 2 && v.getHeight() == height + LoopDisplay::trackHeight, "one waveform for each track");
            check (rec->getBounds() == recAt, "the buttons of the channel stay where they are");
            check (e.getPosition (below).y > place && ! findView (m, below)->getBounds().intersects (v.getBounds()), "what is below makes room");

            // Dragged like a user would.
            const auto mouse = [] (juce::Component& c, juce::Point<int> p, juce::Point<int> from)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, from.toFloat(), now, 1, p != from);
            };
            const auto drag = [&] (LoopDisplay& from, int track, juce::Point<int> to)
            {
                const auto at = from.boxOf (track).getCentre();
                from.mouseDown (mouse (from, at, at));
                from.mouseDrag (mouse (from, to, at));
                const bool shown = v.getNumChildComponents() > 0 && dynamic_cast<juce::ImageComponent*> (v.getChildComponent (v.getNumChildComponents() - 1)) != nullptr;
                from.mouseUp (mouse (from, to, at));
                run (4800);
                return shown;
            };
            const auto slot = l.tracksOf (0)[1].slot;
            check (drag (*displays[0], 1, displays[0]->getLocalPoint (displays[1], displays[1]->getLocalBounds().getCentre())), "the track follows the pointer");
            check (l.tracksOf (0).size() == 1 && l.tracksOf (1).size() == 1 && l.tracksOf (1)[0].slot == slot && v.getHeight() == height, "dragged to channel 2");
            drag (*displays[1], 0, { 2000, 20 });
            check (l.tracksOf (1).size() == 1, "dropped elsewhere, it stays");
            drag (*displays[1], 0, displays[1]->getLocalPoint (rec, juce::Point<int> (5, 5)));
            check (l.tracksOf (0).size() == 2 && l.tracksOf (1).empty(), "dropped on the buttons of channel 1");
            drag (*displays[0], 0, displays[0]->boxOf (1).getCentre());
            check (l.tracksOf (0)[1].slot != slot, "to the bottom");
            const auto cross = displays[0]->removeButton (0).getCentre();
            displays[0]->mouseDown (mouse (*displays[0], cross, cross));
            displays[0]->mouseUp (mouse (*displays[0], cross, cross));
            run (4800);
            check (l.tracksOf (0).size() == 1 && l.tracksOf (0)[0].slot != slot, "removed with its button");

            // From a channel with two tracks to one with one: the block keeps its height, but not its rows.
            for (const int channel : { 0, 1 })
            {
                auto& b = *buttonOf (v, "Record loop", channel);
                b.onClick();
                run (24000);
                b.onClick();
                run (9600);
            }
            const auto sameHeight = v.getHeight();
            check (displays[0]->getHeight() == LoopDisplay::trackHeight * 2 && displays[1]->getHeight() == LoopDisplay::trackHeight, "two tracks and one");
            {
                // Two pixels on a small canvas are not a drag, and neither is a drop on the same track.
                const auto order = l.tracksOf (0)[0].slot;
                const auto at = displays[0]->boxOf (0).getCentre();
                drag (*displays[0], 0, at + juce::Point<int> (20, 5));
                check (l.tracksOf (0)[0].slot == order, "dropped where it was, it stays");
            }
            drag (*displays[0], 0, displays[0]->getLocalPoint (displays[1], displays[1]->getLocalBounds().getCentre()));
            check (v.getHeight() == sameHeight && displays[0]->getHeight() == LoopDisplay::trackHeight && displays[1]->getHeight() == LoopDisplay::trackHeight * 2, "one and two, and both are shown");
            {
                // Undo restores places, but the looper is still high.
                e.beginEdit();
                e.setPosition (below, { e.getPosition (below).x, v.getY() + height - 20 });
                e.beginEdit();
                l.param ("snap")->value = 1.0f;
                e.undo();
                canvas.positionsRestored();
                run (480);
                check (! findView (m, below)->getBounds().intersects (v.getBounds()), "after undo, nothing is covered");
                l.param ("snap")->value = 0.0f;
            }
            const auto last = l.tracksOf (1)[1].slot;
            l.removeTrack (last);
            run (4800);

            {
                // Bars that are counted before the recording.
                l.press (L::stopAll);
                run (4800);
                auto& starts = *boxIn (v, "Recording starts");
                starts.setSelectedItemIndex (1, juce::sendNotificationSync);
                auto& other = *buttonOf (v, "Record loop", 1);
                l.press (L::actionOf (1, L::clear));
                run (4800);
                other.onClick();
                run (480);
                check (displays[1]->text() == "in 4" && l.countsDown() == 4 && other.getTooltip().startsWith ("Cancels"), "counts: " + displays[1]->text());
                run (48000);
                check (displays[1]->text() == "in 2", "and goes on: " + displays[1]->text());
                run (48000);
                check (displays[1]->text() == "bar 1.1" && l.countsDown() == 0 && other.getTooltip().startsWith ("Ends"), "then it records: " + displays[1]->text());
                l.press (L::actionOf (1, L::clear));
                run (4800);
                starts.setSelectedItemIndex (0, juce::sendNotificationSync);
                l.press (L::stopAll);
                run (4800);
            }

            auto& clicking = *buttonOf (v, "Click on or off");
            check (clicking.getButtonText() == "click off" && ! clicking.getToggleState(), "the click is off");
            clicking.onClick();
            run (480);
            check (clicking.getButtonText() == "click on" && clicking.getToggleState() && l.clicks(), "the click is on");
            e.undo();
            run (480);
            check (! l.clicks() && clicking.getButtonText() == "click off", "undo turns it off");

            auto *one = buttonOf (v, "Select channel"), *two = buttonOf (v, "Select channel", 1);
            check (one->getToggleState() && ! two->getToggleState(), "channel 1 is live");
            two->onClick();
            run (4800);
            check (! one->getToggleState() && two->getToggleState() && l.selectedChannel() == 1, "channel 2 is live");
            boxIn (v, "Live input")->setSelectedItemIndex (2, juce::sendNotificationSync);
            one->onClick();
            run (4800);
            check (l.selectedChannel() == 0 && l.param ("live")->get() < 1.5f, "selecting a channel ends \"each through its channel\"");

            auto& midi = *buttonOf (v, "MIDI control");
            auto& selectedRec = *buttonOf (v, "Record in the selected channel");
            const auto closed = v.getHeight();
            const auto midiAt = midi.getBounds();
            check (! selectedRec.isVisible(), "pedals for the selected channel are hidden");
            midi.onClick();
            run (480);
            {
                e.beginEdit();
                const auto at = e.getPosition (below);
                e.setPosition (below, { at.x, v.getY() + v.getHeight() - 30 });
                e.beginEdit();
                e.undo();
                canvas.positionsRestored();
                run (480);
                check (! findView (m, below)->getBounds().intersects (v.getBounds()), "nothing is covered while pedals are assigned");
            }
            check (selectedRec.isVisible() && v.getHeight() > closed && midi.getBounds() == midiAt && v.getLocalBounds().contains (selectedRec.getBounds()) && selectedRec.getButtonText() == "selected rec: -", "until pedals are assigned");
            selectedRec.onClick();
            LooperProcessor::midi.add (juce::MidiMessage::controllerEvent (1, 64, 127));
            run (480);
            run (480);
            check (selectedRec.getButtonText() == "selected rec: cc64" && selectedRec.getTooltip() == "Record in the selected channel (MIDI cc64)", "assigned: " + selectedRec.getButtonText());
            midi.onClick();
            run (480);
            check (! selectedRec.isVisible() && v.getHeight() == closed, "hidden again");
            l.setKey (L::onSelected (L::record), -1);

            canvas.toggleCollapsed (id);
            rec->onClick();
            run (4800);
            rec->onClick();
            run (4800);
            check (! selectedRec.isVisible() && findView (m, id)->getHeight() < 100, "small, it stays small");
            canvas.toggleCollapsed (id);
            run (480);
            check (v.getHeight() == height + LoopDisplay::trackHeight && displays[0]->getHeight() == LoopDisplay::trackHeight * 2, "and has room for the new track when it opens");
            check (add ("looper1").uid != 0 && buttonOf (*findView (m, canvas.getSelectedNode()), "Select channel") == nullptr, "one channel needs no selection");
        }
        {
            const auto was = RecorderProcessor::folder;
            RecorderProcessor::folder = was.getChildFile ("list");
            RecorderProcessor::folder.deleteRecursively();
            recordings::refresh (true);
            const auto id = add ("recorder");
            auto& v = *findView (m, id);
            auto& r = *dynamic_cast<RecorderProcessor*> (e.get (id));
            const auto convert = [&] (const char* title, int n) { return buttonOf (v, title, n); };
            canvas.refreshNodes();
            r.start ("one");
            play (48000, 110);
            r.stop();
            const auto first = r.lastFile();
            const auto older = first.getSiblingFile ("2026-01-02 03-04-05.wav");
            first.copyFileTo (older);
            recordings::refresh (true);
            canvas.refreshNodes();
            check (convert ("Convert to MP3", 0) != nullptr && convert ("Convert to MP3", 1) != nullptr && convert ("Convert to MP3", 0)->getButtonText() == "to mp3", "the list shows both recordings");
            convert ("Convert to MP3", 1)->onClick();
            convert ("Convert to MP3", 0)->onClick();
            for (int i = 0; i < 600 && (r.isSaving() || recordings::progress (older) >= 0); ++i)
            {
                juce::Thread::sleep (5);
                e.tick();
            }
            recordings::refresh (true);
            canvas.refreshNodes();
            check (r.isSaved() && first.withFileExtension ("mp3").existsAsFile() && older.withFileExtension ("mp3").existsAsFile() && first.existsAsFile() && ! older.existsAsFile()
                     && convert ("Show file", 1) != nullptr && convert ("Show file", 1)->getButtonText() == "show", "both become MP3s");
            RecorderProcessor::folder.deleteRecursively();
            RecorderProcessor::folder = was;
        }
        return failures;
    }

    /** Several switches, each with its own keys. */
    static int switchTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "switch: " << what << std::endl;
        };
        m.newRig (0);
        auto& e = m.getEngine();
        std::vector<NodeID> ids;
        for (int i = 0; i < 9; ++i)
            ids.push_back (e.add (i % 2 == 0 ? "switchin" : "switchout", { 0, 1000 + i * 300 }));
        m.getCanvas().sync();
        juce::StringArray all;
        for (auto id : ids)
            all.add (e.switchKeys (id));
        check (all.joinIntoString (" ") == "1234 5678 ABCD EFGH IJKL NOPQ RSTU VWXY ", "keys: " + all.joinIntoString (" "));

        const auto press = [&] (char c) { return m.keyPressed (juce::KeyPress (c, juce::ModifierKeys(), (juce::juce_wchar) c)); };
        const auto positions = [&]
        {
            juce::String s;
            for (auto id : ids)
                if (auto* sw = dynamic_cast<SwitchProcessor*> (e.get (id)))
                    s << sw->position();
            return s;
        };
        {
            // Small, it has square buttons beside its ports.
            for (const int which : { 0, 1 })
            {
                auto& v = *findView (m, ids[(size_t) which]);
                m.getCanvas().toggleCollapsed (ids[(size_t) which]);
                const auto* sw = dynamic_cast<SwitchProcessor*> (e.get (ids[(size_t) which]));
                bool fine = v.card().getWidth() == NodeView::collapsedWidth;
                juce::String texts;
                int last = -100;
                for (int i = 0; i < 4; ++i)
                {
                    auto* b = buttonOf (v, ("Position " + juce::String (i + 1)).toRawUTF8());
                    fine = fine && b != nullptr && b->isVisible() && b->getWidth() == b->getHeight() && v.card().contains (b->getBounds()) && b->getY() >= last
                             && (b->getBounds().getCentreX() < v.getWidth() / 2) == sw->choosesInput && v.getComponentAt (b->getBounds().getCentre()) == b;
                    last = b->getBottom();
                    texts << b->getButtonText();
                }
                check (fine && texts == e.switchKeys (ids[(size_t) which]), "small, it shows square buttons: " + texts);
                {
                    // Also while it is selected: the frame of each button differs from what is around it.
                    m.getCanvas().select (ids[(size_t) which]);
                    const auto image = v.createComponentSnapshot (v.getLocalBounds(), true, 1.0f);
                    int seen = 0;
                    for (int i = 0; i < 4; ++i)
                    {
                        const auto b = buttonOf (v, ("Position " + juce::String (i + 1)).toRawUTF8())->getBounds();
                        float least = 1, most = 0;
                        for (int x = b.getX() - 2; x < b.getRight() + 2; ++x)
                        {
                            const auto bright = image.getPixelAt (x, b.getCentreY()).getBrightness();
                            least = juce::jmin (least, bright);
                            most = juce::jmax (most, bright);
                        }
                        seen += most - least > 0.4f ? 1 : 0;
                    }
                    check (seen == 4, "all of them can be seen while it is selected: " + juce::String (seen));
                }
                buttonOf (v, "Position 3")->onClick();
                check (sw->position() == 2 && buttonOf (v, "Position 3")->getToggleState() && ! buttonOf (v, "Position 1")->getToggleState(), "which work");
                e.undo();
                m.getCanvas().sync();
                check (sw->position() == 0 && buttonOf (v, "Position 1")->getToggleState() && buttonOf (v, "Position 4")->isVisible(), "and follow undo");
                m.getCanvas().toggleCollapsed (ids[(size_t) which]);
                check (buttonOf (v, "Position 1")->getWidth() > 200 && buttonOf (v, "Position 1")->getButtonText().length() > 1, "large again");
            }
        }
        press ('2'); press ('7'); press ('d'); press ('F');
        check (positions() == "123100000", "each key works on its own switch: " + positions());
        m.getCanvas().select (ids[2]);
        press ('4');
        check (positions() == "323100000", "whichever is selected: " + positions());
        m.keyPressed (juce::KeyPress ('A', juce::ModifierKeys(), (juce::juce_wchar) 0x444));     // on a Russian keyboard
        check (positions() == "320100000", "letters on a Cyrillic keyboard: " + positions());
        press ('D');
        check (! press ('9') && ! press ('z') && positions() == "323100000", "other keys do nothing");

        e.remove (ids[0], false);
        m.getCanvas().sync();
        check (e.switchKeys (ids[1]) == "5678" && e.switchKeys (ids[2]) == "ABCD", "keys stay when another switch is removed");
        check (e.switchKeys (ids[8]) == "1234", "the ninth switch gets the free keys");
        e.remove (ids[3], false);
        check (e.switchKeys (e.add ("switchin", { 0, 0 })) == "EFGH", "and so does a new one");
        const auto keysOf = [&]
        {
            juce::StringArray k;
            for (auto id : e.getNodes())
                if (dynamic_cast<SwitchProcessor*> (e.get (id)) != nullptr)
                    k.add (e.switchKeys (id));
            return k.joinIntoString (" ");
        };
        const auto before = keysOf();
        auto saved = e.save();
        e.load (saved);
        check (keysOf() == before, "keys are saved: " + keysOf());
        for (auto t : saved)
            t.removeProperty ("keys", nullptr);
        e.load (saved);
        check (keysOf().startsWith ("1234 5678 ABCD"), "rigs from before get keys too");
        return failures;
    }

    /** Double-clicks titles, like a user would. */
    static int collapseTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "collapse: " << what << std::endl;
        };
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        const auto doubleClick = [&] (NodeID id, int presses = 2)
        {
            auto* v = findView (m, id);
            const auto now = juce::Time::getCurrentTime();
            const juce::Point<float> p (60, 13);
            const juce::MouseEvent click (juce::Desktop::getInstance().getMainMouseSource(), p, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, v, v, now, p, now, 2, false);
            for (int i = 0; i < presses; ++i)
            {
                v->mouseDown (click);
                v->mouseUp (click);
                if (i > 0 || presses == 1)
                    v->mouseDoubleClick (click);
            }
        };
        const auto shown = [&] (NodeID id)
        {
            int n = 0;
            for (auto* c : findView (m, id)->getChildren())
                n += c->isVisible() ? 1 : 0;
            return n;
        };
        const auto overlap = [&]
        {
            for (auto a : e.getNodes())
                for (auto b : e.getNodes())
                    if (a != b && e.boardOf (a) == NodeID() && e.boardOf (b) == NodeID()
                         && findView (m, a)->card().withPosition (e.getPosition (a)).intersects (findView (m, b)->card().withPosition (e.getPosition (b))))
                        return true;
            return false;
        };

        for (int rig = 0; rig < 3; ++rig)
        {
            m.newRig (rig);
            canvas.arrange();
            const auto original = e.save().toXmlString();
            for (auto id : e.getNodes())
            {
                const auto kind = e.get (id)->kind;
                const auto controls = shown (id);
                const auto size = findView (m, id)->getLocalBounds();
                doubleClick (id);
                auto* v = findView (m, id);
                canvas.refreshNodes();
                bool ports = shown (id) == 0 && v->card().getWidth() == NodeView::collapsedWidth && v->getHeight() < (e.get (id)->kind.startsWith ("switch") ? 96 : 80);
                for (const bool input : { true, false })
                    for (int i = 0; i < (input ? e.get (id)->numInPorts : e.get (id)->numOutPorts); ++i)
                        ports = ports && v->portAt (v->portPosition (input, i) - v->getPosition(), input) == i
                                      && v->getLocalBounds().contains (v->portPosition (input, i) - v->getPosition());
                check (ports && ! overlap(), kind + ": only the name and all ports, " + v->getLocalBounds().toString());
                doubleClick (id);
                check (shown (id) == controls && findView (m, id)->getLocalBounds() == size && ! overlap(), kind + ": expands again");
            }
            check (e.save().toXmlString() == original, "everything is back in its place");

            for (auto id : e.getNodes())
                doubleClick (id);
            canvas.arrange();
            check (! overlap(), "small blocks are arranged");
            const auto saved = e.save();
            for (auto id : e.getNodes())
            {
                doubleClick (id);
                if (overlap())
                    check (false, "expanding " + e.get (id)->kind + " makes room");
            }
            e.load (saved);
            bool all = true;
            for (auto id : e.getNodes())
                all = all && e.isCollapsed (id) && shown (id) == 0;
            check (all, "saved and loaded");
        }

        m.newRig (0);
        const auto board = boardRig (m);
        const auto pedal = e.getPedals (board)[1];
        const auto wide = findView (m, board)->getWidth();
        doubleClick (pedal);
        check (shown (pedal) == 0 && findView (m, board)->getWidth() == wide - (NodeView::cardWidth - NodeView::collapsedWidth) && ! overlap(), "a pedal, and the board shrinks");
        doubleClick (board);
        check (shown (board) == 0 && canvas.getSelectedNode() == board, "a whole board");
        canvas.addItem ("block:gate");
        check (e.getPedals (board).size() == 4 && shown (board) == 0 && canvas.getSelectedNode() == board, "adding to a collapsed board keeps it small");
        e.undo();
        doubleClick (board);
        check (findView (m, e.getPedals (board)[0])->isVisible() && shown (pedal) == 0 && ! overlap(), "expanding the board shows the pedals as they were");
        e.undo();
        check (shown (board) == 0, "undo");

        // Undo can hide the selected pedal.
        doubleClick (board);
        canvas.select (e.getPedals (board)[0]);
        e.undo();
        check (canvas.getSelectedNode() == board, "a hidden pedal is never selected");
        canvas.select (e.getPedals (board)[0]);
        check (canvas.getSelectedNode() == board, "nor can it be");
        check (findView (m, board)->slotAt ({ 5, 5 }) == (int) e.getPedals (board).size(), "dropping on a collapsed board appends");

        m.newRig (0);
        canvas.arrange();
        const auto in = e.getNodes()[0], amp = e.getNodes()[1], last = e.getNodes()[2];
        doubleClick (in, 3);
        check (e.isCollapsed (in), "a triple click counts once");
        doubleClick (in, 4);
        check (e.isCollapsed (in), "four clicks count twice");
        doubleClick (in);
        juce::Thread::sleep (juce::MouseEvent::getDoubleClickTimeout() + 50);
        doubleClick (in, 1);
        check (! e.isCollapsed (in), "a click that began elsewhere doesn't count");

        // A block far away stays where it is.
        const auto x = e.getPosition (in).x;
        e.setPosition (amp, { x + 1000, e.getPosition (in).y });
        e.setPosition (last, { x + 1400, e.getPosition (in).y });
        canvas.sync();
        for (int i = 0; i < 6; ++i)
            canvas.toggleCollapsed (in);
        check (e.getPosition (amp).x == x + 1000 && e.getPosition (last).x == x + 1400, "distant blocks don't drift");

        // Nor with a stranger close by, which itself stays too.
        const auto close = e.add ("gate", { x + NodeView::cardWidth + 12, e.getPosition (in).y });
        canvas.sync();
        for (int i = 0; i < 6; ++i)
            canvas.toggleCollapsed (in);
        check (e.getPosition (amp).x == x + 1000 && e.getPosition (close).x == x + NodeView::cardWidth + 12, "nor with another block in between");
        e.remove (close, false);
        canvas.sync();

        // What is pushed must not cover a stranger.
        canvas.toggleCollapsed (in);
        e.setPosition (amp, { x + 180, e.getPosition (in).y });
        const auto stranger = e.add ("gate", { x + 180 + NodeView::cardWidth + 24, e.getPosition (in).y });
        e.setPosition (last, { x + 2000, e.getPosition (in).y });
        canvas.sync();
        canvas.toggleCollapsed (in);
        check (! overlap() && e.getPosition (stranger).x > x + 480, "expanding takes unconnected blocks along");

        // A block pushed down lands on one that starts higher but beside the board.
        m.newRig (0);
        const auto tall = boardRig (m);
        const auto at = e.getPosition (tall);
        const auto under = e.add ("nam", at + juce::Point<int> (108, findView (m, tall)->getHeight() + 24));
        e.add ("nam", at + juce::Point<int> (300, 0));
        const auto beside = e.getNodes().back();
        canvas.sync();
        canvas.toggleVertical (tall);
        const auto pushed = e.getPosition (under);
        e.undo();
        e.setPosition (beside, { at.x + 300, pushed.y - 96 });
        canvas.sync();
        canvas.toggleVertical (tall);
        check (! overlap(), "pushed blocks push others");
        check (findView (m, tall)->getTooltip() == juce::String ((int) e.getPedals (tall).size()) + " effects", "the board tells the number of effects");
        return failures;
    }

    /** The wheel and the shape of the cables. */
    static int viewTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "view: " << what << std::endl;
        };
        m.newRig (0);
        auto& canvas = m.getCanvas();
        canvas.arrange();
        auto* block = findView (m, m.getEngine().getNodes()[1]);
        const juce::Point<int> at = canvas.getLocalPoint (block, juce::Point<int> (150, 90));
        const auto wheel = [&] (juce::Component& target, float delta, bool natural, juce::ModifierKeys mods = {})
        {
            const auto now = juce::Time::getCurrentTime();
            const auto p = target.getLocalPoint (&canvas, at.toFloat());
            const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), p, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                      &target, &target, now, p, now, 1, false);
            target.mouseWheelMove (e, { 0.0f, delta, natural, false, false });
        };
        const auto scale = [&] { return canvas.getLocalArea (block, juce::Rectangle<float> (100, 1)).getWidth() / 100; };

        const auto before = scale();
        const auto under = canvas.toSurface (at);
        wheel (canvas, 0.1f, false);
        check (scale() > before * 1.2f, "wheel away zooms in: " + juce::String (before) + " to " + juce::String (scale()));
        check (canvas.toSurface (at).getDistanceFrom (under) <= 1, "what is under the pointer stays there");
        wheel (canvas, 0.1f, true);
        check (std::abs (scale() - before) < 0.01f, "natural scrolling is taken into account");

        int controls = 0;
        const auto state = m.getEngine().save().toXmlString();
        for (auto* c : block->getChildren())
        {
            const auto s = scale();
            wheel (*c, -0.05f, false);
            controls += scale() < s ? 1 : 0;
            wheel (*c, 0.05f, false);
        }
        check (controls == block->getNumChildComponents() && m.getEngine().save().toXmlString() == state,
               "also over the controls of a block, without changing them");

        const auto s = scale();
        const auto p = canvas.toSurface (at);
        wheel (canvas, 0.1f, false, juce::ModifierKeys::shiftModifier);
        check (std::abs (scale() - s) < 0.001f && canvas.toSurface (at) != p, "shift moves");
        for (int i = 0; i < 100; ++i)
            wheel (canvas, 0.2f, false);
        const auto largest = scale();
        for (int i = 0; i < 100; ++i)
            wheel (canvas, -0.2f, false);
        check (largest <= 2.001f && scale() >= 0.099f, "zoom has limits");

        m.keyPressed (juce::KeyPress ('b', juce::ModifierKeys::commandModifier, 0));
        check (canvas.hasBentCables(), "cmd B bends the cables");
        m.keyPressed (juce::KeyPress ('b', juce::ModifierKeys::commandModifier, 0));
        check (! canvas.hasBentCables(), "and straightens them");
        return failures;
    }

    /** Works on a pedalboard like a user would. */
    static int boardTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "board: " << what << std::endl;
        };
        m.newRig (0);
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        const auto out = e.getNodes()[2];
        const auto outBefore = e.getPosition (out).x;
        const auto board = boardRig (m);
        const auto kinds = [&]
        {
            juce::String s;
            for (auto id : e.getPedals (board))
                s << e.get (id)->kind << ' ';
            return s.trim();
        };
        check (kinds() == "gate nam cab", "effects are added in a row: " + kinds());
        check (canvas.getSelectedNode() == e.getPedals (board)[2], "the new effect is selected");
        const auto width = findView (m, board)->card().getWidth();
        check (e.getPosition (out).x - outBefore == width - NodeView::cardWidth && width == NodeView::cardWidthFor (e, board), "the output makes room");

        for (auto id : e.getPedals (board))
        {
            auto* v = findView (m, id);
            check (v != nullptr && v->getParentComponent() == findView (m, board) && v->getParentComponent()->getLocalBounds().contains (v->getBounds()), "a pedal is inside of the board");
        }

        canvas.movePedal (e.getPedals (board)[2], -1);
        check (kinds() == "gate cab nam", "move left: " + kinds());
        canvas.movePedal (e.getPedals (board)[0], -1);
        check (kinds() == "gate cab nam", "the first can't go further left");
        canvas.addPedal (board, 0, "block:nam");
        check (kinds() == "nam gate cab nam", "add before: " + kinds());
        canvas.addPedal (board, 0, "block:cab", e.getPedals (board)[0]);
        check (kinds() == "cab gate cab nam", "change effect: " + kinds());
        canvas.addPedal (board, 2, "block:split");
        check (kinds() == "cab gate cab nam", "a split doesn't fit");
        e.undo();
        check (kinds() == "nam gate cab nam", "undo: " + kinds());

        const auto plusWorks = [&]
        {
            auto* row = findView (m, board);
            int found = 0;
            for (auto* c : row->getChildren())
                if (c->getTitle() == "Add effect" && c->isVisible())
                {
                    ++found;
                    for (int x = 0; x < c->getWidth(); ++x)
                        if (row->getComponentAt (c->getX() + x, c->getBounds().getCentreY()) != c)
                            return 0;
                }
            return found;
        };
        check (plusWorks() == 5, "every + can be clicked over its whole width");
        const auto tight = [&]     // nothing but the title, the pedals and an even margin
        {
            const auto* row = findView (m, board);
            juce::Rectangle<int> inside;
            for (auto* c : row->getChildren())
                if (c->isVisible() && c->getY() > 26)
                {
                    const auto* pedal = dynamic_cast<const NodeView*> (c);
                    const auto area = pedal != nullptr ? pedal->card() + pedal->getPosition() : c->getBounds();
                    inside = inside.isEmpty() ? area : inside.getUnion (area);
                }
            const auto card = row->card();
            const auto below = card.getBottom() - inside.getBottom(), side = inside.getX() - card.getX();
            return below >= 6 && below <= 9 && side >= 6 && side <= 8 && card.getRight() - inside.getRight() <= 8;
        };
        check (tight(), "the board fits its effects");

        // The large switch of each pedal: below it in a row, to its right in a column.
        const auto feet = [&]
        {
            std::vector<juce::TextButton*> found;
            for (auto* c : findView (m, board)->getChildren())
                if (c->getTitle() == "Pedal on or off" && c->isVisible())
                    found.push_back (dynamic_cast<juce::TextButton*> (c));
            return found;
        };
        for (const bool column : { false, true })
        {
            if (column)
                canvas.toggleVertical (board);
            const auto list = e.getPedals (board);
            bool placed = feet().size() == list.size();
            for (size_t i = 0; placed && i < list.size(); ++i)
            {
                const auto pedal = findView (m, list[i])->card() + findView (m, list[i])->getPosition();
                const auto foot = feet()[i]->getBounds();
                placed = (column ? foot.getX() == pedal.getRight() + 6 && foot.getY() == pedal.getY() && foot.getHeight() == pedal.getHeight()
                                 : foot.getY() >= pedal.getBottom() + 6 && foot.getY() == feet()[0]->getY() && foot.getX() == pedal.getX() && foot.getWidth() == pedal.getWidth())
                      && findView (m, board)->getComponentAt (foot.getCentre()) == feet()[i];
            }
            check (placed, column ? "a switch to the right of each pedal" : "a switch below each pedal");
            feet()[1]->onClick();
            check (e.get (list[1])->bypassed && ! e.get (list[0])->bypassed && feet()[1]->getButtonText() == "OFF" && ! feet()[1]->getToggleState() && feet()[0]->getButtonText() == "ON", "it switches its pedal off");
            canvas.movePedal (list[1], -1);
            check (feet()[0]->getButtonText() == "OFF" && feet()[1]->getButtonText() == "ON", "and moves along with it");
            e.undo();
            feet()[1]->onClick();
            check (! e.get (list[1])->bypassed && feet()[1]->getToggleState(), "and on again");
            e.undo();
            check (e.get (list[1])->bypassed && ! feet()[1]->getToggleState(), "undo");
            e.undo();
            check (! e.get (list[1])->bypassed && feet()[1]->getToggleState(), "twice");
        }
        e.undo();

        canvas.toggleVertical (board);
        {
            const auto list = e.getPedals (board);
            bool column = tight() && plusWorks() == 5 && findView (m, board)->card().getWidth() == NodeView::cardWidth + 12 + 70;
            for (size_t i = 1; i < list.size(); ++i)
                column = column && findView (m, list[i])->getY() >= findView (m, list[i - 1])->getBottom();
            check (column, "in a column: " + findView (m, board)->getLocalBounds().toString());

            canvas.showAll();
            auto* v = findView (m, list[0]);
            const auto from = canvas.getLocalPoint (v, juce::Point<float> (40, 13));
            const auto to = canvas.getLocalPoint (findView (m, list[2]), juce::Point<float> (40, 150));
            const auto send = [&] (juce::Point<float> at, int action)
            {
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), v->getLocalPoint (&canvas, at),
                                              juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, v, v, now,
                                              v->getLocalPoint (&canvas, from), now, 1, action != 0);
                action == 0 ? v->mouseDown (event) : action == 1 ? v->mouseDrag (event) : v->mouseUp (event);
            };
            send (from, 0);
            for (int i = 1; i <= 20; ++i)
                send (from + (to - from) * ((float) i / 20.0f), 1);
            send (to, 2);
            check (e.pedalIndex (list[0]) == 2, "drag down in a column");
            e.undo();

            const auto saved = e.save();
            e.load (saved);
            int vertical = 0;
            for (auto id : e.getNodes())
                vertical += e.isVertical (id) ? 1 : 0;
            e.undo();
            check (vertical == 1, "the direction is saved");

            for (auto id : list)
                canvas.toggleCollapsed (id);
            check (tight() && findView (m, board)->getHeight() == 26 + 6 + 24 + (int) list.size() * (26 + 24) + 6 && findView (m, board)->card().getWidth() == NodeView::collapsedWidth + 12 + 70,
                   "small effects make a small board: " + findView (m, board)->getLocalBounds().toString());
            for (size_t i = 0; i < list.size(); ++i)
                e.undo();

            // What is below must not be covered.
            const auto below = e.add ("gate", e.getPosition (board) + juce::Point<int> (0, findView (m, board)->getHeight() + 24));
            canvas.addPedal (board, 0, "block:nam");
            check (! findView (m, board)->getBounds().intersects (findView (m, below)->getBounds()), "a growing column pushes down what is below");
            e.undo();
            e.remove (below, false);
        }
        e.undo();
        check (! e.isVertical (board) && tight(), "undo returns to a row");

        // Drag the first pedal to the end.
        canvas.showAll();
        const auto id = e.getPedals (board)[0];
        auto* v = findView (m, id);
        const auto grab = canvas.getLocalPoint (v, juce::Point<float> (40, 13));
        const auto end = canvas.getLocalPoint (findView (m, e.getPedals (board)[3]), juce::Point<float> (200, 13));
        const auto mouse = [&] (juce::Point<float> at, int action)
        {
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), v->getLocalPoint (&canvas, at),
                                          juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, v, v, now,
                                          v->getLocalPoint (&canvas, grab), now, 1, action != 0);
            action == 0 ? v->mouseDown (event) : action == 1 ? v->mouseDrag (event) : v->mouseUp (event);
        };
        mouse (grab, 0);
        for (int i = 1; i <= 20; ++i)
            mouse (grab + (end - grab) * ((float) i / 20.0f), 1);
        mouse (end, 2);
        check (e.pedalIndex (id) == 3, "drag to the end: position " + juce::String (e.pedalIndex (id)));
        e.undo();
        check (e.pedalIndex (id) == 0, "one undo for the whole drag");

        const auto outAt = e.getPosition (out).x;
        canvas.select (id);
        canvas.deleteSelection();
        check (kinds() == "gate cab nam" && e.getPosition (out).x < outAt, "delete: " + kinds());
        canvas.arrange();
        check (e.getPosition (out).x >= e.getPosition (board).x + NodeView::cardWidthFor (e, board), "arrange respects the width of the board");
        for (int i = 0; i < 3; ++i)
            canvas.removeNode (e.getPedals (board)[0]);
        check (kinds().isEmpty() && plusWorks() == 1 && tight() && findView (m, board)->getHeight() < 70, "an empty board is small");
        for (int i = 0; i < 3; ++i)
            e.undo();
        check (kinds() == "gate cab nam" && plusWorks() == 4, "and can be restored");
        // A rig from before the large switches: its boards were smaller.
        for (const bool column : { false, true })
        {
            m.newRig (0);
            const auto b = boardRig (m);
            if (column)
                canvas.toggleVertical (b);
            const auto below = e.add ("gate", {});
            auto* v = findView (m, b);
            const auto at = e.getPosition (b);
            e.setPosition (below, at + juce::Point<int> (0, v->getHeight() - (column ? 0 : 42) + 24));
            e.setPosition (e.getNodes()[1], at + juce::Point<int> (v->card().getWidth() - (column ? 70 : 0) + 60, 0));
            const auto boxes = [&]
            {
                std::vector<juce::Rectangle<int>> all;
                for (auto id : e.getNodes())
                    if (e.boardOf (id) == NodeID())
                        all.push_back (findView (m, id)->card().withPosition (e.getPosition (id)));
                int overlaps = 0;
                for (size_t i = 0; i < all.size(); ++i)
                    for (size_t j = 0; j < i; ++j)
                        overlaps += all[i].intersects (all[j]) ? 1 : 0;
                return overlaps;
            };
            auto rig = e.save();
            const auto now = m.loadRig (*rig.createXml(), true, {}) ? boxes() : -1;
            rig.setProperty ("version", 1, nullptr);
            const auto old = m.loadRig (*rig.createXml(), true, {}) ? boxes() : -1;
            check (now == 1 && old == 0, juce::String (column ? "column" : "row") + " in an old rig gets room, a new rig stays as it is: " + juce::String (now) + ", " + juce::String (old));
            for (int i = 0; i < 2; ++i)
                e.undo();
        }
        return failures + boardRemovalTest (m);
    }

    static int boardRemovalTest (MainComponent& m)
    {
        int failures = 0;
        const auto check = [&] (bool ok, const juce::String& what)
        {
            failures += ok ? 0 : 1;
            std::cout << (ok ? "  ok   " : "  FAIL ") << "board: " << what << std::endl;
        };
        m.newRig (0);
        auto& e = m.getEngine();
        auto& canvas = m.getCanvas();
        const auto board = boardRig (m);
        const auto kinds = [&]
        {
            juce::String s;
            for (auto id : e.getPedals (board))
                s << e.get (id)->kind << ' ';
            return s.trim();
        };
        canvas.removeNode (board);
        check (e.getNodes().size() == 2 && e.getCables().size() == 1, "removing the board joins the cable");
        e.undo();
        check (kinds() == "gate nam cab" && findView (m, e.getPedals (board)[1]) != nullptr, "undo brings the board back");
        return failures;
    }

    /** For development: drags every block with mouse events and checks that it stays under
        the pointer. No window is needed. */
    void dragTest (const juce::File& data)
    {
        hideDockIcon();
        offscreen = std::make_unique<MainComponent> (data);
        auto& m = *offscreen;
        m.setSize (1440, 860);
        int failures = 0;

        for (int rig = 0; rig < 3; ++rig)       // these are shown at different zoom levels
        {
            m.newRig (rig);
            m.getCanvas().arrange();

            for (auto id : m.getEngine().getNodes())
            {
                auto* view = findView (m, id);
                const auto zoom = m.getLocalArea (view, view->getLocalBounds().toFloat()).getWidth() / (float) view->getWidth();
                const auto start = m.getEngine().getPosition (id);
                const auto grab = m.getLocalPoint (view, juce::Point<float> (60.0f, 13.0f));
                enum Action { press, drag, release };
                const auto mouse = [&] (juce::Point<float> offset, Action action)
                {
                    // Like Component::internalMouseDrag: both points are relative to where the block is now.
                    const auto now = juce::Time::getCurrentTime();
                    const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(),
                                              view->getLocalPoint (&m, grab + offset), juce::ModifierKeys::leftButtonModifier,
                                              0.0f, 0.0f, 0.0f, 0.0f, 0.0f, view, view, now,
                                              view->getLocalPoint (&m, grab), now, 1, action != press);
                    if (action == press)      view->mouseDown (e);
                    else if (action == drag)  view->mouseDrag (e);
                    else                      view->mouseUp (e);
                };
                const auto check = [&] (juce::Point<float> offset, const char* what)
                {
                    const auto moved = (m.getEngine().getPosition (id) - start).toFloat();
                    const auto expected = offset / zoom;
                    const bool ok = std::abs (moved.x - expected.x) <= 13 && std::abs (moved.y - expected.y) <= 13;
                    failures += ok ? 0 : 1;
                    std::cout << (ok ? "  ok   " : "  FAIL ") << m.getEngine().get (id)->kind << " zoom " << zoom << ' ' << what
                              << ": moved " << moved.toString() << ", pointer " << expected.toString() << std::endl;
                };

                mouse ({}, press);
                for (int i = 1; i <= 40; ++i)
                    mouse ({ (float) i * 2, (float) i }, drag);
                check ({ 80, 40 }, "slow drag");
                mouse ({ 120, 120 }, drag);
                check ({ 120, 120 }, "quick drag");
                for (int i = 0; i < 10; ++i)
                    mouse ({ 120, 120 }, drag);
                check ({ 120, 120 }, "holding still");
                mouse ({}, drag);
                check ({}, "back to the start");

                // The canvas has no edge: hold the block outside of the window for a while.
                const auto& canvas = m.getCanvas();
                const auto corner = canvas.getPosition().toFloat() - juce::Point<float> (30, 30);
                for (int i = 0; i < 200; ++i)
                    mouse (corner - grab, drag);
                const auto far = m.getEngine().getPosition (id);
                const auto now = m.getLocalPoint (view, juce::Point<float> (60.0f, 13.0f));
                const bool ok = far.x < -500 && far.y < -500 && now.getDistanceFrom (corner) < 40;
                failures += ok ? 0 : 1;
                std::cout << (ok ? "  ok   " : "  FAIL ") << "beyond the edge: at " << far.toString() << ", "
                          << now.getDistanceFrom (corner) << " px from the pointer" << std::endl;
                mouse (corner - grab, release);
                m.getEngine().undo();
                m.getCanvas().showAll();
            }
        }
        failures += helpTest (m);
        failures += boardTest (m) + viewTest (m) + collapseTest (m) + switchTest (m) + portTest (m) + recorderTest (m) + blocksTest (m) + midiTest (m) + signalTest (m, data) + deviceTest (data.getChildFile ("devices"));
        std::cout << failures << " failed" << std::endl;
        setApplicationReturnValue (failures > 0 ? 1 : 0);
        quit();
    }

    std::unique_ptr<MainWindow> window;
    std::unique_ptr<MainComponent> offscreen;
};

START_JUCE_APPLICATION (NamRigApplication)
