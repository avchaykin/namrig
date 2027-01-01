#pragma once

#include "Canvas.h"
#include "MidiInputs.h"
#include "Sidebar.h"

/** How things look, as chosen by the user. */
struct ViewOptions
{
    int scheme = 0;             // of theme::schemes
    float width = 1;            // of lines
    bool bentCables = false;
    Canvas::Signal signal = Canvas::Signal::waves;
    int amplitude = 2;          // one of Canvas::amplitudes
};

/** All settings: audio input and output, and the view. Everything applies at once. */
class SettingsPanel final : public juce::Component
{
public:
    explicit SettingsPanel (AudioHost&);
    void refresh (const ViewOptions&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override { setVisible (false); }   // a click outside the box
    bool keyPressed (const juce::KeyPress&) override;

    std::function<void (const ViewOptions&)> onView;

private:
    struct Box final : juce::Component
    {
        void paint (juce::Graphics&) override;
        juce::String message;
        std::function<void (juce::Graphics&)> onPaint;
    };
    static constexpr int audioTop = 78;
    int rowHeight = 32;         // less in a small window
    int viewTop() const { return audioTop + rowHeight * audioRows().size() + 86; }
    juce::Array<juce::ComboBox*> audioRows() const;
    void refreshAudio();
    void paintBox (juce::Graphics&);
    void apply();

    AudioHost& host;
    Box box;
    mutable juce::ComboBox driver, input, output, rate, buffer, colours, cables, signal, amplitude;
    Param width;
    std::unique_ptr<ParamSlider> lines;
    juce::TextButton done { "done" }, controlPanel { "driver settings" };
};

/** The line at the bottom: what is under the mouse, or a message, or how to begin. Long texts need more
    rows, which lie over what is above for that time. */
class HelpLine final : public juce::Component
{
public:
    HelpLine() { setInterceptsMouseClicks (false, false); }
    static constexpr int height = 26, rowHeight = 16;
    /** At the bottom of this area. */
    void place (juce::Rectangle<int> window);
    void say (const juce::String&);
    void setCpu (const juce::String&);
    /** What the component tells about itself. The mouse stays visible, however long that is. */
    void point (juce::Component*, juce::Point<int> mouse);
    void tick();
    juce::String text() const { return rows.joinIntoString (" "); }
    void paint (juce::Graphics&) override;

private:
    void update();
    juce::Rectangle<int> window;
    juce::String message, tip, cpu;
    juce::StringArray rows;
    juce::Component::SafePointer<juce::Component> pointed, pointedBefore;      // now, and when the message came
    int messageTicks = 0, mouseY = 0;
    bool tells = false;             // a tip or a message
};

class MainComponent final : public juce::Component,
                            public juce::DragAndDropContainer,
                            public juce::MenuBarModel,
                            private juce::Timer
{
public:
    /** `dataFolder`: settings, plugin list and rigs. */
    explicit MainComponent (const juce::File& dataFolder);
    ~MainComponent() override;

    void startAudio();
    void openRig (const juce::File&);
    bool loadRig (const juce::XmlElement&, bool withPlugins, const juce::String& document);
    void newRig (int layout);       // 0 linear, 1 parallel, 2 left/right
    void saveSession();
    /** Asks first if there are loops that would be lost. */
    void whenLoopsAreSafe (std::function<void()>);
    void syncMidi();
    void matchDisplay();
    void setScheme (int);
    void setWidth (float);
    void setBentCables (bool);
    void setSignalStyle (Canvas::Signal);
    void setAmplitude (int);
    Engine& getEngine() { return engine; }
    AudioHost& getHost() { return host; }
    Library& getLibrary() { return library; }
    PluginCatalog& getCatalog() { return catalog; }
    Canvas& getCanvas() { return canvas; }
    Sidebar& getSidebar() { return sidebar; }
    HelpLine& getHelp() { return help; }
    void showSettings();
    void say (const juce::String& s) { help.say (s); }

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    juce::StringArray getMenuBarNames() override { return { "File", "Edit", "View" }; }
    juce::PopupMenu getMenuForIndex (int, const juce::String&) override;
    void menuItemSelected (int, int) override;

private:
    struct EditorWindow;
    enum Command { newLinear = 1, newParallel, newStereo, open, save, saveAs, undo, redo, cut, copy, paste, remove, arrange, showAll,
                   invert, straightCables, bentCables, waves, circles, dashes, plain, preferences, addFolder, firstWidth = 40, firstAmplitude = 50, firstScheme = 60, firstRecent = 100 };

    void timerCallback() override;
    void run (int command);
    void openEditor (NodeID);
    void saveRig (bool askForName, std::function<void()> then = {});
    void whenSaved (std::function<void()>);     // asks what to do with unsaved changes first
    void relinkMissing();
    juce::File rigFile() const;
    bool writeRig (const juce::File&);
    void edited();
    void updateBar();
    ViewOptions viewOptions() const { return { theme::scheme, theme::width, canvas.hasBentCables(), canvas.getSignalStyle(), canvas.getAmplitude() }; }
    void refreshPanel();
    void themeChanged();
    void activate (const juce::String& item);
    void showRigMenu();
    juce::Array<juce::File> rigFiles() const;

    juce::File folder;
    ThemeLook look;
    std::unique_ptr<juce::PropertiesFile> settings;
    PluginCatalog catalog;
    Engine engine { catalog };
    Library library;
    AudioHost host;
    MidiInputs midi;
    App app;

    Canvas canvas;
    Sidebar sidebar;
    SettingsPanel panel;
    HelpLine help;
    juce::TextButton rigButton, undoButton { "undo" }, redoButton { "redo" }, muteButton { "mute" }, audioButton, settingsButton { "settings" };
    juce::Label tempo;
    std::map<juce::uint32, std::unique_ptr<EditorWindow>> editors;
    std::unique_ptr<juce::FileChooser> chooser;

    bool dirty = false, live = false;
    int ticks = 0, saveIn = 0, safeIn = 0;
    int libraryGeneration = 0;
};
