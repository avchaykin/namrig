#include "Theme.h"

#include <BinaryData.h>

using juce::Graphics;
using juce::Rectangle;
using juce::String;

namespace theme
{
    //                          paper       ink         line        select      title       signal      value       on          alert
    const std::vector<Scheme> schemes {
        { "white on black",  0xff000000, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff },
        { "black on white",  0xffffffff, 0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff000000 },
        { "monokai",         0xff272822, 0xfff8f8f2, 0xff8f8a75, 0xff66d9ef, 0xfff9447f, 0xffa6e22e, 0xffae81ff, 0xffa6e22e, 0xfffd971f },
        { "monokai light",   0xfffafaf5, 0xff272822, 0xff8a8570, 0xff19788c, 0xffc7124f, 0xff527300, 0xff7340c9, 0xff527300, 0xffb04f00 },
        { "twilight",        0xff141414, 0xfff7f7f7, 0xff6f6a70, 0xfff9ee98, 0xffcda869, 0xff8f9d6a, 0xff8b9dbd, 0xff8f9d6a, 0xffcf6a4c },
        { "twilight light",  0xfff7f5f0, 0xff1e1e1e, 0xff8a848b, 0xff7d6200, 0xff8a5a10, 0xff51662f, 0xff45608c, 0xff51662f, 0xffa8432a },
        { "dracula",         0xff282a36, 0xfff8f8f2, 0xff7385ba, 0xffbd93f9, 0xffff79c6, 0xff50fa7b, 0xff8be9fd, 0xff50fa7b, 0xffffb86c },
        { "dracula light",   0xfffffbeb, 0xff1f1f1f, 0xff857e60, 0xff644ac9, 0xffa3144d, 0xff14710a, 0xff036a96, 0xff14710a, 0xffa34d14 },
        { "nord",            0xff2e3440, 0xffeceff4, 0xff7b88a1, 0xff88c0d0, 0xff8fb0d2, 0xffa3be8c, 0xffebcb8b, 0xffa3be8c, 0xffe0977f },
        { "nord light",      0xffeceff4, 0xff2e3440, 0xff76839c, 0xff2f6690, 0xff46648f, 0xff44702e, 0xff855c00, 0xff44702e, 0xffac4a26 },
        { "gruvbox",         0xff282828, 0xffebdbb2, 0xff928374, 0xfffabd2f, 0xfffe8019, 0xffb8bb26, 0xff83a598, 0xffb8bb26, 0xffff6a55 },
        { "gruvbox light",   0xfffbf1c7, 0xff3c3836, 0xff8f8273, 0xff8a5300, 0xffaf3a03, 0xff6a6500, 0xff076678, 0xff6a6500, 0xff9d0006 },
        { "synthwave",         0xff241b3a, 0xfff9f2ff, 0xff8a6fd1, 0xffff4fd8, 0xffff7edb, 0xff36f9f6, 0xfffede5d, 0xffff4fd8, 0xffff8b39 },
        { "synthwave light",   0xfffdf2ff, 0xff2a1245, 0xffa06cc8, 0xffc2189b, 0xffb5179e, 0xff007a80, 0xff8a5a00, 0xffc2189b, 0xffc23b00 },
        { "cyberpunk",         0xff0b0c10, 0xfffcee0a, 0xff00a3b8, 0xffff2a6d, 0xfffcee0a, 0xff05d9e8, 0xffff7ac0, 0xfffcee0a, 0xffff4d5e },
        { "cyberpunk light",   0xfffff95c, 0xff120b1a, 0xff7a6a00, 0xffb3004f, 0xff8a0060, 0xff00566b, 0xff6a1fb5, 0xffb3004f, 0xffb30010 },
        { "neon",              0xff000000, 0xffffffff, 0xff7a4dff, 0xffff00e5, 0xff00ffd0, 0xff39ff14, 0xffffea00, 0xffff00e5, 0xffff5c33 },
        { "neon light",        0xffffffff, 0xff12002b, 0xff8a5cff, 0xffc400b0, 0xff6a00ff, 0xff007f2e, 0xffa35200, 0xffc400b0, 0xffd11a00 },
        { "tokyo night",       0xff1a1b2e, 0xffd5dcff, 0xff6b76b8, 0xff7aa2f7, 0xffbb9af7, 0xff7dcfff, 0xffff9e64, 0xff9ece6a, 0xfff7768e },
        { "tokyo night light", 0xffe9ebf7, 0xff2b3054, 0xff7480b8, 0xff2e5fd0, 0xff7a3fd1, 0xff00698f, 0xff9c4a00, 0xff3f6b16, 0xffb3204a },
        { "sunset",            0xff2b1030, 0xffffeedd, 0xffc0627a, 0xffffb13d, 0xffff6f61, 0xffffd166, 0xffff9ecf, 0xffff8a3d, 0xffff6b8b },
        { "sunset light",      0xfffff0e0, 0xff3d1230, 0xffc4705c, 0xffb0381f, 0xffc2185b, 0xffa34700, 0xff7b2d8b, 0xffb0381f, 0xffb00040 },
        { "jungle",            0xff06231a, 0xffeafff0, 0xff3f9a73, 0xffffd23f, 0xffff9f1c, 0xff5dfc8a, 0xff4de8d4, 0xffffd23f, 0xffff7f6b },
        { "jungle light",      0xffecffe9, 0xff06301f, 0xff4f9466, 0xff8a4b00, 0xffa63c00, 0xff087a35, 0xff00707a, 0xff8a4b00, 0xffb3261e },
    };
    int scheme = whiteOnBlack;
    float width = 1;
    static float pixel = 1;     // of the display

    void setWidth (float w)
    {
        width = juce::jlimit (thinnest, thickest, w);
    }

    bool setScale (double scale)
    {
        const auto next = (float) (1 / juce::jlimit (1.0, 4.0, scale));
        return std::abs (std::exchange (pixel, next) - next) > 0.01f;
    }

    float rule() { return juce::jmax (1.0f, std::round (width / pixel) * pixel); }

    static juce::Typeface::Ptr face (bool bold)
    {
        static const auto regular = juce::Typeface::createSystemTypefaceFor (BinaryData::GeistMonoRegular_ttf, BinaryData::GeistMonoRegular_ttfSize);
        static const auto strong  = juce::Typeface::createSystemTypefaceFor (BinaryData::GeistMonoBold_ttf, BinaryData::GeistMonoBold_ttfSize);
        return bold ? strong : regular;
    }

    juce::Font font (float size, bool bold)
    {
        return juce::Font (juce::FontOptions (face (bold)).withPointHeight (size));
    }

    float cell (float size)
    {
        static const auto unit = juce::GlyphArrangement::getStringWidth (font (100.0f), "0000000000") / 1000.0f;
        return unit * size;
    }

    String utf (const char* s) { return String::fromUTF8 (s); }

    void text (Graphics& g, const String& s, float x, Rectangle<int> row, float size, bool bold)
    {
        const auto f = font (size, bold);
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (f, s, x, (float) row.getCentreY() + size * 0.355f);
        glyphs.draw (g);
    }

    void textRight (Graphics& g, const String& s, float right, Rectangle<int> row, float size)
    {
        text (g, s, right - cell (size) * (float) s.length(), row, size);
    }

    String repeat (const char* glyph, int count) { return String::repeatedString (utf (glyph), juce::jmax (0, count)); }

    String shorten (const String& s, int max)
    {
        return s.length() <= max ? s : s.substring (0, juce::jmax (0, max - 1)) + utf ("…");
    }

    void frame (Graphics& g, Rectangle<int> r, bool strong)
    {
        const auto line = rule() + (strong ? 1.0f : 0.0f);
        g.drawRoundedRectangle (r.toFloat().reduced (line / 2), radius, line);
    }

    void icon (Graphics& g, const String& s, Rectangle<float> area)
    {
        const auto size = iconSize();
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (font (size, bold()), s, area.getCentreX() - cell (size) / 2, area.getCentreY() + size * 0.355f);
        glyphs.draw (g);
    }
}

using namespace theme;

//==============================================================================
void ThemeLook::refresh()
{
    const auto clear = juce::Colours::transparentBlack;
    setColourScheme ({ paper(), paper(), paper(), ink(), ink(), ink(), ink(), paper(), ink() });

    setColour (juce::ResizableWindow::backgroundColourId, paper());
    setColour (juce::ComboBox::textColourId, ink());
    setColour (juce::ComboBox::backgroundColourId, paper());
    setColour (juce::Label::textColourId, ink());
    setColour (juce::TextEditor::backgroundColourId, paper());
    setColour (juce::TextEditor::textColourId, ink());
    setColour (juce::TextEditor::highlightColourId, select());
    setColour (juce::TextEditor::highlightedTextColourId, paper());
    setColour (juce::CaretComponent::caretColourId, ink());
    setColour (juce::ListBox::backgroundColourId, clear);
    setColour (juce::ListBox::outlineColourId, clear);
    setColour (juce::PopupMenu::backgroundColourId, paper());
    setColour (juce::PopupMenu::textColourId, ink());
    setColour (juce::TooltipWindow::textColourId, ink());
    setColour (juce::TextButton::textColourOffId, ink());
    setColour (juce::TextButton::textColourOnId, paper());
}

juce::Typeface::Ptr ThemeLook::getTypefaceForFont (const juce::Font& f)
{
    if (f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        return font (12, f.isBold()).getTypefacePtr();
    return LookAndFeel_V4::getTypefaceForFont (f);
}

void ThemeLook::drawButtonBackground (Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    const auto r = b.getLocalBounds();
    const bool on = b.getToggleState() != down;
    const auto fill = b.getProperties()["big"] ? theme::on() : select();
    if (on)
    {
        g.setColour (fill);
        g.fillRoundedRectangle (r.toFloat().reduced (0.5f), radius);
    }
    if (b.getProperties()["plain"] && ! over && ! b.hasKeyboardFocus (false))
        return;
    if (b.getProperties()["inverted"])
        g.setColour (paper());
    else
        g.setColour (! b.isEnabled() ? faint() : on ? fill : over || b.hasKeyboardFocus (false) ? ink() : dim());
    frame (g, r);
}

void ThemeLook::drawButtonText (Graphics& g, juce::TextButton& b, bool, bool down)
{
    const bool on = (b.getToggleState() != down) != (bool) b.getProperties()["inverted"];
    g.setColour (! b.isEnabled() ? faint() : on ? paper() : ink());
    const auto s = b.getButtonText();
    if (b.getProperties()["big"])
    {
        constexpr float size = 16;
        text (g, s, ((float) b.getWidth() - cell (size) * (float) s.length()) / 2, b.getLocalBounds(), size, true);
        return;
    }
    if (s.length() == 1)
        return icon (g, s, b.getLocalBounds().toFloat());
    const auto x = b.getProperties()["left"] ? 0.0f : ((float) b.getWidth() - cell() * (float) s.length()) / 2;
    const bool menu = s.endsWith (utf (" ↓"));
    text (g, menu ? s.dropLastCharacters (1) : s, x, b.getLocalBounds());
    if (menu)
        icon (g, utf ("↓"), { x + cell() * (float) (s.length() - 1), 0, cell(), (float) b.getHeight() });
}

void ThemeLook::drawToggleButton (Graphics& g, juce::ToggleButton& b, bool over, bool)
{
    const auto colour = over || b.getToggleState() || b.hasKeyboardFocus (false) ? ink() : dim();
    g.setColour (b.getToggleState() ? theme::on() : colour);
    text (g, b.getToggleState() ? "[x]" : "[ ]", 0, b.getLocalBounds(), fontSize, bold());
    g.setColour (colour);
    text (g, b.getButtonText(), cell() * 4, b.getLocalBounds());
}

void ThemeLook::drawComboBox (Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    const Rectangle<int> r (w, h);
    g.setColour (box.isMouseOver (true) || box.hasKeyboardFocus (true) ? ink() : faint());
    frame (g, r);
    g.setColour (box.isEnabled() ? ink() : faint());
    icon (g, utf ("↓"), { (float) w - 6 - cell(), 0, cell(), (float) h });
}

void ThemeLook::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (1, 1, box.getWidth() - 18, box.getHeight() - 2);
    label.setFont (font());
    label.setMinimumHorizontalScale (1.0f);
    label.setBorderSize ({ 0, 6, 0, 0 });
}

void ThemeLook::drawMenuBarBackground (Graphics& g, int w, int h, bool, juce::MenuBarComponent&)
{
    g.fillAll (paper());
    g.setColour (faint());
    fill (g, 0, (float) h - rule(), (float) w, rule());
}

void ThemeLook::drawMenuBarItem (Graphics& g, int w, int h, int, const String& name, bool over, bool open, bool, juce::MenuBarComponent&)
{
    if (open || over)
        g.fillAll (select());
    g.setColour (open || over ? paper() : ink());
    text (g, name, ((float) w - cell() * (float) name.length()) / 2, { w, h });
}

void ThemeLook::drawPopupMenuBackground (Graphics& g, int w, int h)
{
    g.fillAll (paper());
    g.setColour (line());
    g.drawRect (0.0f, 0.0f, (float) w, (float) h, rule());
}

void ThemeLook::drawPopupMenuItem (Graphics& g, const Rectangle<int>& area, bool separator, bool active, bool highlighted,
                                   bool ticked, bool subMenu, const String& s, const String& shortcut,
                                   const juce::Drawable*, const juce::Colour*)
{
    if (separator)
    {
        g.setColour (faint());
        fill (g, (float) area.getX() + 6, (float) area.getCentreY(), (float) area.getWidth() - 12, rule());
        return;
    }

    const bool inverted = highlighted && active;
    if (inverted)
    {
        g.setColour (select());
        g.fillRect (area.reduced (1, 0));
    }

    g.setColour (inverted ? paper() : active ? ink() : faint());
    text (g, (ticked ? "* " : "  ") + s, (float) area.getX() + 6, area);
    if (subMenu)
        icon (g, utf ("→"), { (float) area.getRight() - 8 - cell(), (float) area.getY(), cell(), (float) area.getHeight() });
    else if (shortcut.isNotEmpty())
        textRight (g, shortcut, (float) area.getRight() - 8, area);
}

void ThemeLook::drawPopupMenuSectionHeader (Graphics& g, const Rectangle<int>& area, const String& s)
{
    g.setColour (dim());
    text (g, s, (float) area.getX() + 6, area);
}

void ThemeLook::getIdealPopupMenuItemSize (const String& s, bool separator, int, int& w, int& h)
{
    w = separator ? 40 : juce::roundToInt (cell() * (float) (s.length() + 5)) + 14;
    h = separator ? 9 : 22;
}

void ThemeLook::drawScrollbar (Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical,
                               int start, int size, bool over, bool down)
{
    g.setColour (over || down ? ink() : faint());
    if (vertical)
        g.fillRoundedRectangle ((float) x + 3, (float) (y + start), (float) w - 6, (float) size, 1.5f);
    else
        g.fillRoundedRectangle ((float) (x + start), (float) y + 3, (float) size, (float) h - 6, 1.5f);
}

void ThemeLook::fillTextEditorBackground (Graphics& g, int, int, juce::TextEditor&) { g.fillAll (paper()); }

void ThemeLook::drawTextEditorOutline (Graphics& g, int w, int h, juce::TextEditor& e)
{
    g.setColour (e.hasKeyboardFocus (true) ? ink() : faint());
    frame (g, { w, h });
}

void ThemeLook::drawTooltip (Graphics& g, const String& s, int w, int h)
{
    g.fillAll (paper());
    g.setColour (line());
    g.drawRect (0.0f, 0.0f, (float) w, (float) h, rule());
    g.setColour (ink());
    const auto lines = juce::StringArray::fromLines (s);
    for (int i = 0; i < lines.size(); ++i)
        text (g, lines[i], 8, { 0, 5 + i * 16, w, 16 });
}

Rectangle<int> ThemeLook::getTooltipBounds (const String& s, juce::Point<int> at, Rectangle<int> parent)
{
    const auto lines = juce::StringArray::fromLines (s);
    int longest = 0;
    for (auto& l : lines)
        longest = juce::jmax (longest, l.length());
    const auto w = juce::roundToInt (cell() * (float) longest) + 17, h = lines.size() * 16 + 10;
    return Rectangle<int> (at.x + 14, at.y + 16, w, h).constrainedWithin (parent);
}

juce::Slider::SliderLayout ThemeLook::getSliderLayout (juce::Slider& s)
{
    if (auto* p = dynamic_cast<ParamSlider*> (&s))
        return { p->track(), {} };
    return LookAndFeel_V4::getSliderLayout (s);
}

//==============================================================================
ParamSlider::ParamSlider (Param& p, bool withLabel) : Slider (LinearHorizontal, NoTextBox), labelCells (withLabel ? 10 : 0), param (p)
{
    setTitle (p.name);
    setRange (p.min, p.max);
    if (p.skewed)
        setSkewFactorFromMidPoint (p.mid);
    setDoubleClickReturnValue (true, p.def);
    setSliderSnapsToMousePosition (false);
    setScrollWheelEnabled (false);      // the wheel moves the canvas
    setWantsKeyboardFocus (true);
    setTooltip ("Drag to change, double-click to reset");
    refresh();
    onValueChange = [this]
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (dragging ? ! changed : now - lastKey > 1000)    // a held arrow key is one edit
            if (beforeEdit)
                beforeEdit();

        param.value = (float) getValue();
        repaint();
        changed = true;

        if (! dragging)
        {
            lastKey = now;
            if (afterEdit)
                afterEdit();
        }
    };
}

void ParamSlider::stoppedDragging()
{
    dragging = false;
    if (changed && afterEdit)
        afterEdit();
}

void ParamSlider::refresh()
{
    if (std::abs (getValue() - param.get()) > 1e-5)
    {
        setValue (param.get(), juce::dontSendNotification);
        repaint();
    }
}

Rectangle<int> ParamSlider::track() const
{
    return getLocalBounds().withTrimmedLeft (juce::roundToInt (cell() * (float) labelCells))
                           .withTrimmedRight (juce::roundToInt (cell() * valueCells));
}

void ParamSlider::paint (Graphics& g)
{
    const auto row = getLocalBounds();
    const auto t = track();
    const bool active = isMouseOverOrDragging() || hasKeyboardFocus (false);
    const auto cells = (int) ((float) t.getWidth() / cell());
    const auto at = juce::jlimit (0, cells - 1, juce::roundToInt (valueToProportionOfLength (getValue()) * (cells - 1)));

    g.setColour (active ? ink() : dim());
    if (labelCells > 0)
        text (g, param.name, 0, row);
    g.setColour (signal());
    text (g, repeat ("━", at), (float) t.getX(), row, fontSize, bold());
    const auto knob = (float) t.getX() + cell() * (float) at;
    icon (g, utf ("●"), { knob, (float) row.getY(), cell(), (float) row.getHeight() });
    g.setColour (active ? dim() : faint());
    text (g, repeat ("─", cells - at - 1), knob + cell(), row, fontSize, bold());
    g.setColour (value());
    textRight (g, param.text(), (float) getWidth(), row);
}

//==============================================================================
void LevelMeter::setLabel (const String& s)
{
    if (label != s)
    {
        label = s;
        repaint();
    }
}

void LevelMeter::update (float peak)
{
    const auto now = juce::Decibels::gainToDecibels (peak, -100.0f);
    db = juce::jmax (now, db - 1.6f);

    if (now >= hold)
    {
        hold = now;
        holdFrames = 45;
    }
    else if (--holdFrames < 0)
    {
        hold = juce::jmax (-100.0f, hold - 1.0f);
    }

    // Repaint only when the text would change.
    const auto cells = (int) (((float) getWidth()) / cell()) - 10;
    const auto toEighths = [cells] (float d) { return juce::roundToInt (juce::jlimit (0.0f, 1.0f, (d + 60) / 60) * (float) cells * 8); };
    const auto e = toEighths (db), h = toEighths (hold) / 8, d = juce::roundToInt (juce::jmax (-61.0f, hold));

    if (e != shownEighths || h != shownHold || d != shownDb)
    {
        shownEighths = e;
        shownHold = h;
        shownDb = d;
        repaint();
    }
}

void LevelMeter::paint (Graphics& g)
{
    static const char* parts[] = { "", "▏", "▎", "▍", "▌", "▋", "▊", "▉" };
    const auto row = getLocalBounds();
    const auto cells = (int) (((float) getWidth()) / cell()) - 10;
    const auto x = cell() * 5;
    const auto eighths = juce::jmax (0, shownEighths);
    const auto full = eighths / 8;

    g.setColour (label == "LIM" && scheme > blackOnWhite ? alert() : dim());
    text (g, label, 0, row);
    g.setColour (faint());
    text (g, repeat ("·", cells), x, row);
    g.setColour (signal());
    text (g, repeat ("█", full) + (full < cells ? utf (parts[eighths % 8]) : String()), x, row);
    if (shownHold > full && shownHold <= cells)
        text (g, utf ("│"), x + cell() * (float) juce::jmin (cells - 1, shownHold), row);
    g.setColour (value());
    textRight (g, shownDb < -60 ? String ("-inf") : String (shownDb), (float) getWidth(), row);
}
