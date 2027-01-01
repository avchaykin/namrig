#pragma once

#include "Processors.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Black and white or a colour scheme, each dark and light, thin lines, Geist Mono, and controls drawn with text. */
namespace theme
{
    struct Scheme
    {
        const char* name;       // also in the settings file
        juce::uint32 paper, ink, line, select, title, signal, value, on, alert;
    };
    enum { whiteOnBlack, blackOnWhite };                        // the first two schemes
    /** Dark schemes have even numbers. The light version of each comes right after it. */
    inline bool isLight (int s) { return s % 2 == 1; }
    inline int otherVersion (int s) { return s ^ 1; }
    extern const std::vector<Scheme> schemes;
    extern int scheme;

    /** Of lines, in pixels. Icons and ports grow with it, and weak colours become stronger. */
    extern float width;
    constexpr float thinnest = 1, thickest = 4;
    void setWidth (float);
    bool setScale (double);     // of the display with the window; true if it is another one
    inline float extra() { return width - thinnest; }
    /** Part of the way to 2 pixels: what should not grow any further. */
    inline float firm() { return juce::jmin (1.0f, extra()); }
    inline bool bold() { return width > 1.6f; }                 // letters that serve as lines

    inline juce::Colour paper()  { return juce::Colour (schemes[(size_t) scheme].paper); }
    inline juce::Colour ink()    { return juce::Colour (schemes[(size_t) scheme].ink); }
    inline juce::Colour line()   { return juce::Colour (schemes[(size_t) scheme].line); }       // frames and rules
    inline juce::Colour select() { return juce::Colour (schemes[(size_t) scheme].select); }     // behind what is selected
    inline juce::Colour title()  { return juce::Colour (schemes[(size_t) scheme].title); }
    inline juce::Colour signal() { return juce::Colour (schemes[(size_t) scheme].signal); }     // cables, meters, sliders
    inline juce::Colour value()  { return juce::Colour (schemes[(size_t) scheme].value); }
    inline juce::Colour on()     { return juce::Colour (schemes[(size_t) scheme].on); }         // behind "ON"
    inline juce::Colour alert()  { return juce::Colour (schemes[(size_t) scheme].alert); }
    inline juce::Colour dim()   { return ink().withAlpha ((isLight (scheme) ? 0.74f : 0.62f) + (isLight (scheme) ? 0.08f : 0.16f) * firm()); }     // secondary text
    inline juce::Colour faint() { return ink().withAlpha (0.28f + 0.17f * firm()); }     // rules, grid, empty cells

    /** Cables without signal: never brighter than those with signal. */
    inline juce::Colour idle()   { return scheme <= blackOnWhite ? dim() : signal().withAlpha (0.5f + 0.1f * firm()); }

    constexpr float radius = 4.0f;
    constexpr float fontSize = 12.0f;
    float rule();                                               // thickness of frames: whole pixels of the display
    inline float iconSize() { return juce::jmin (21.0f, fontSize + 5 * extra()); }      // of arrows, crosses and dots
    inline float cable() { return 1.4f + 1.2f * extra(); }

    juce::Font font (float size = fontSize, bool bold = false);
    float cell (float size = fontSize);     // width of one character

    /** Text without ellipsis or kerning, so box characters join up. */
    void text (juce::Graphics&, const juce::String&, float x, juce::Rectangle<int> row, float size = fontSize, bool bold = false);
    void textRight (juce::Graphics&, const juce::String&, float right, juce::Rectangle<int> row, float size = fontSize);
    juce::String repeat (const char* glyph, int count);
    juce::String shorten (const juce::String&, int maxCharacters);
    void icon (juce::Graphics&, const juce::String&, juce::Rectangle<float>);       // one character, centred
    void frame (juce::Graphics&, juce::Rectangle<int>, bool strong = false);
    inline void fill (juce::Graphics& g, float x, float y, float w, float h) { g.fillRect (x, y, w, h); }

    juce::String utf (const char*);
}

class ThemeLook final : public juce::LookAndFeel_V4
{
public:
    ThemeLook() { refresh(); }
    void refresh();

    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;
    juce::Font getTextButtonFont (juce::TextButton&, int) override { return theme::font(); }
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool over, bool down) override;

    void drawComboBox (juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override { return theme::font(); }
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;

    void drawMenuBarBackground (juce::Graphics&, int, int, bool, juce::MenuBarComponent&) override;     // not on macOS
    void drawMenuBarItem (juce::Graphics&, int, int, int, const juce::String&, bool, bool, bool, juce::MenuBarComponent&) override;
    juce::Font getMenuBarFont (juce::MenuBarComponent&, int, const juce::String&) override { return theme::font(); }

    juce::Font getPopupMenuFont() override { return theme::font(); }
    void drawPopupMenuBackground (juce::Graphics&, int, int) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>&, bool separator, bool active, bool highlighted,
                            bool ticked, bool subMenu, const juce::String&, const juce::String& shortcut,
                            const juce::Drawable*, const juce::Colour*) override;
    void drawPopupMenuSectionHeader (juce::Graphics&, const juce::Rectangle<int>&, const juce::String&) override;
    void getIdealPopupMenuItemSize (const juce::String&, bool, int, int&, int&) override;

    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int, int, int, int, bool, int, int, bool, bool) override;
    int getDefaultScrollbarWidth() override { return 9; }
    void fillTextEditorBackground (juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawTooltip (juce::Graphics&, const juce::String&, int, int) override;
    juce::Rectangle<int> getTooltipBounds (const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;
    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
};

/** `Input     ━━━━━●───────   +3.0 dB` */
class ParamSlider final : public juce::Slider
{
public:
    /** Without a label, the track begins at the left. */
    explicit ParamSlider (Param&, bool withLabel = true);
    void paint (juce::Graphics&) override;
    void refresh();
    juce::Rectangle<int> track() const;

    std::function<void()> beforeEdit, afterEdit;    // around a drag or a series of key presses

private:
    void startedDragging() override { dragging = true; changed = false; }
    void stoppedDragging() override;

    bool dragging = false, changed = false;
    juce::uint32 lastKey = 0;
    const int labelCells;
    Param& param;
    static constexpr int valueCells = 9;
};

/** `out ████████████▌·········│···  -12` */
class LevelMeter final : public juce::Component
{
public:
    explicit LevelMeter (juce::String labelToUse) : label (std::move (labelToUse)) { setInterceptsMouseClicks (false, false); }
    void update (float peak);
    void setLabel (const juce::String&);
    void paint (juce::Graphics&) override;

private:
    juce::String label;
    float db = -100, hold = -100;
    int holdFrames = 0, shownEighths = -1, shownHold = -1, shownDb = -1000;
};
