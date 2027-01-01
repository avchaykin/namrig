#pragma once

#include "Processors.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Black and white, thin lines, Geist Mono, and controls drawn with text. */
namespace theme
{
    extern bool light;      // black on white instead of white on black

    extern bool bold;       // thicker lines and larger icons, for displays with large pixels

    inline juce::Colour paper() { return light ? juce::Colours::white : juce::Colours::black; }
    inline juce::Colour ink()   { return light ? juce::Colours::black : juce::Colours::white; }
    inline juce::Colour dim()   { return ink().withAlpha (bold ? 0.78f : 0.62f); }     // secondary text
    inline juce::Colour faint() { return ink().withAlpha (bold ? 0.45f : 0.28f); }     // rules, grid, empty cells

    constexpr float radius = 4.0f;
    constexpr float fontSize = 12.0f;
    inline int rule() { return bold ? 2 : 1; }                  // thickness of lines
    inline float iconSize() { return bold ? 17.0f : fontSize; } // of arrows, crosses and dots

    juce::Font font (float size = fontSize, bool bold = false);
    float cell (float size = fontSize);     // width of one character

    /** Text without ellipsis or kerning, so box characters join up. */
    void text (juce::Graphics&, const juce::String&, float x, juce::Rectangle<int> row, float size = fontSize, bool bold = false);
    void textRight (juce::Graphics&, const juce::String&, float right, juce::Rectangle<int> row, float size = fontSize);
    juce::String repeat (const char* glyph, int count);
    juce::String shorten (const juce::String&, int maxCharacters);
    void icon (juce::Graphics&, const juce::String&, juce::Rectangle<float>);       // one character, centred
    void frame (juce::Graphics&, juce::Rectangle<int>, bool strong = false);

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
    explicit ParamSlider (Param&);
    void paint (juce::Graphics&) override;
    void refresh();
    juce::Rectangle<int> track() const;

    std::function<void()> beforeEdit, afterEdit;    // around a drag or a series of key presses

private:
    void startedDragging() override { dragging = true; changed = false; }
    void stoppedDragging() override;

    Param& param;
    bool dragging = false, changed = false;
    juce::uint32 lastKey = 0;
    static constexpr int labelCells = 10, valueCells = 9;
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
