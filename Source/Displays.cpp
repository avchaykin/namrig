#include "Displays.h"

using juce::Rectangle;
using juce::String;

static String noteOf (double hz)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const auto n = juce::roundToInt (69 + 12 * std::log2 (hz / 440));
    return n < 0 ? String() : names[n % 12] + String (n / 12 - 1);
}

void SpectrumDisplay::allocate()
{
    const auto w = juce::jmax (1, getWidth()), h = juce::jmax (1, getHeight());
    if (columns == w && numRows == h)
        return;
    columns = w;
    numRows = h;        // the spectrogram may have all of it
    now.assign ((size_t) w, -200.0f);
    shown = hold = now;
    rows.assign ((size_t) (w * h), 0);
    picture = juce::Image (juce::Image::RGB, w, h, false, juce::SoftwareImageType());
    newest = 0;
    drawnScheme = -1;
}

void SpectrumDisplay::analyse (const SpectrumProcessor& p)
{
    // The rest of the transform is silence. That puts more points on the same curve, so that
    // a tone between two of them doesn't look weaker than it is.
    static constexpr std::pair<int, int> orders[] = { { 11, 13 }, { 12, 13 }, { 14, 15 } };      // of the sound, of the transform
    const auto& [sound, wanted] = orders[juce::jlimit (0, 2, juce::roundToInt (p.param ("detail")->get()))];
    const auto size = 1 << wanted, heard = 1 << sound;
    if (order != wanted || (int) window.size() != heard)
    {
        order = wanted;
        fft = std::make_unique<juce::dsp::FFT> (order);
        window.resize ((size_t) heard);
        for (int i = 0; i < heard; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) heard);
        work.resize ((size_t) size * 2);
        power.resize ((size_t) size / 2 + 1);
    }

    // The two sides are added as power: what is out of phase doesn't disappear.
    std::fill (power.begin(), power.end(), 0.0f);
    for (int side = 0; side < 2; ++side)
    {
        std::fill (work.begin(), work.end(), 0.0f);
        p.read (side, work.data(), heard);
        juce::FloatVectorOperations::multiply (work.data(), window.data(), heard);
        fft->performFrequencyOnlyForwardTransform (work.data(), true);
        for (size_t i = 0; i < power.size(); ++i)
            power[i] += work[i] * work[i] * 0.5f;
    }

    // A full-scale sine is 0 dB.
    const auto scale = 16.0f / ((float) heard * (float) heard);
    const auto db = [scale] (float v) { return 10 * std::log10 (v * scale + 1.0e-20f); };
    const auto perBin = p.getRate() / size;
    const auto last = (int) power.size() - 1;
    for (int x = 0; x < columns; ++x)
    {
        const auto from = frequencyAt (x) / perBin, to = frequencyAt (x + 1) / perBin;
        auto& v = now[(size_t) x];
        if (from >= last)
            v = -200;
        else if (const auto first = (int) std::ceil (from); to - from >= 1 || first < to)
        {
            float most = 0;
            for (int i = first; i <= juce::jmin (last, juce::jmax (first, (int) std::ceil (to) - 1)); ++i)
                most = juce::jmax (most, power[(size_t) i]);
            v = db (most);
        }
        else
        {
            const auto i = (int) from;
            const auto a = db (power[(size_t) i]), b = db (power[(size_t) juce::jmin (last, i + 1)]);
            v = a + (b - a) * (float) (from - i);
        }
    }

    // The loudest partial, more exactly than one bin.
    int best = 1;
    for (int i = (int) std::ceil (lowest / perBin) + 1; i < last; ++i)
        if (power[(size_t) i] > power[(size_t) best])
            best = i;
    const auto a = db (power[(size_t) best - 1]), b = db (power[(size_t) best]), c = db (power[(size_t) best + 1]);
    const auto bend = a - 2 * b + c;
    loudest = ((float) best + (bend < 0 ? juce::jlimit (-0.5f, 0.5f, 0.5f * (a - c) / bend) : 0.0f)) * perBin;
    loudestLevel = b;
}

void SpectrumDisplay::update (SpectrumProcessor& p)
{
    allocate();
    view = juce::roundToInt (p.param ("view")->get());
    floor = p.param ("floor")->get();
    const auto position = p.position();
    if (! p.param ("freeze")->on() && position != seen)
    {
        seen = position;
        analyse (p);
        for (size_t x = 0; x < now.size(); ++x)
        {
            shown[x] = juce::jmax (now[x], shown[x] - 1.5f);
            hold[x] = juce::jmax (now[x], hold[x] - 0.25f);
        }
        addRow();
    }
    if (drawnScheme != theme::scheme)
        drawRows();
    repaint();
}

juce::Colour SpectrumDisplay::colourFor (float level) const
{
    return level < 0.6f ? theme::paper().interpolatedWith (theme::signal(), level / 0.6f)
                        : theme::signal().interpolatedWith (theme::scheme <= theme::blackOnWhite ? theme::signal() : theme::ink(), (level - 0.6f) / 0.4f);
}

void SpectrumDisplay::addRow()
{
    newest = (newest + numRows - 1) % numRows;
    auto* row = rows.data() + newest * columns;
    for (int x = 0; x < columns; ++x)
        row[x] = (juce::uint8) juce::roundToInt (255 * juce::jlimit (0.0f, 1.0f, 1 - now[(size_t) x] / floor));
    if (drawnScheme != theme::scheme)
        return;
    juce::Image::BitmapData pixels (picture, 0, newest, columns, 1, juce::Image::BitmapData::writeOnly);
    for (int x = 0; x < columns; ++x)
        pixels.setPixelColour (x, 0, colourFor ((float) row[x] / 255));
}

/** All of it again, in other colours. */
void SpectrumDisplay::drawRows()
{
    drawnScheme = theme::scheme;
    std::array<juce::Colour, 256> colours;
    for (size_t i = 0; i < colours.size(); ++i)
        colours[i] = colourFor ((float) i / 255);
    juce::Image::BitmapData pixels (picture, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < numRows; ++y)
        for (int x = 0; x < columns; ++x)
            pixels.setPixelColour (x, y, colours[rows[(size_t) (y * columns + x)]]);
}

float SpectrumDisplay::levelAt (double hz) const
{
    const auto x = (int) placeOf (hz);
    return juce::isPositiveAndBelow (x, (int) now.size()) ? now[(size_t) x] : -200.0f;
}

String SpectrumDisplay::caption() const
{
    const auto describe = [] (double hz, float level)
    {
        return (hz < 1000 ? String (hz, 1) : String (juce::roundToInt (hz))) + " Hz  " + noteOf (hz) + "  " + String (juce::roundToInt (level)) + " dB";
    };
    if (pointer >= 0 && pointer < (int) shown.size())
        return describe (frequencyAt (pointer + 0.5), juce::jmax (-120.0f, shown[(size_t) pointer]));
    return loudestLevel > floor ? "loudest: " + describe (loudest, loudestLevel) : "silence";
}

void SpectrumDisplay::paint (juce::Graphics& g)
{
    if (columns != getWidth() || numRows != getHeight())
        return;
    auto area = getLocalBounds();
    const auto axis = area.removeFromBottom (axisHeight);
    const auto top = view == SpectrumProcessor::spectrogram ? Rectangle<int>() : view == SpectrumProcessor::spectrum ? area : area.removeFromTop (area.getHeight() * 45 / 100);
    const auto below = view == SpectrumProcessor::spectrum ? Rectangle<int>() : area;

    g.setColour (theme::paper());
    g.fillRect (getLocalBounds());
    if (! below.isEmpty())
    {
        // From the newest row to the end of the picture, then from its beginning.
        g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);
        const auto first = juce::jmin (below.getHeight(), numRows - newest);
        g.setOpacity (1);
        g.drawImage (picture, below.getX(), below.getY(), columns, first, 0, newest, columns, first);
        if (const auto rest = below.getHeight() - first; rest > 0)
            g.drawImage (picture, below.getX(), below.getY() + first, columns, rest, 0, 0, columns, rest);
    }

    static constexpr std::pair<int, const char*> marks[] = { { 50, "50" }, { 100, "100" }, { 200, "200" }, { 500, "500" }, { 1000, "1k" }, { 2000, "2k" }, { 5000, "5k" }, { 10000, "10k" } };
    for (auto& [hz, name] : marks)
    {
        const auto x = (float) std::floor (placeOf (hz));
        g.setColour (theme::faint());
        theme::fill (g, x, (float) top.getY(), 1, (float) top.getHeight());
        theme::fill (g, x, (float) axis.getY(), 1, 3);
        g.setColour (theme::dim());
        theme::text (g, name, x - theme::cell (10) * (float) std::strlen (name) / 2, axis.withTrimmedTop (3), 10);
    }

    if (! top.isEmpty())
    {
        const auto y = [&] (float db) { return (float) top.getY() + (float) top.getHeight() * juce::jlimit (0.0f, 1.0f, db / floor); };
        for (float db = -20; db > floor + 5; db -= 20)
        {
            g.setColour (theme::faint());
            theme::fill (g, 0, std::floor (y (db)), (float) columns, 1);
            g.setColour (theme::dim());
            theme::text (g, String (juce::roundToInt (db)), 2, { 0, (int) y (db) + 1, 40, 12 }, 10);
        }
        const auto curve = [&] (const std::vector<float>& values)
        {
            juce::Path p;
            p.startNewSubPath (0, y (values[0]));
            for (int x = 1; x < columns; ++x)
                p.lineTo ((float) x, y (values[(size_t) x]));
            return p;
        };
        g.setColour (theme::dim());
        g.strokePath (curve (hold), juce::PathStrokeType (theme::cable() * 0.5f));
        auto line = curve (shown);
        g.setColour (theme::signal());
        g.strokePath (line, juce::PathStrokeType (theme::cable()));
        line.lineTo ((float) columns, (float) top.getBottom());
        line.lineTo (0, (float) top.getBottom());
        line.closeSubPath();
        g.setColour (theme::signal().withAlpha (0.25f));
        g.fillPath (line);
    }
    g.setColour (theme::line());
    theme::fill (g, 0, (float) axis.getY(), (float) columns, theme::rule());
    if (pointer >= 0)
    {
        g.setColour (theme::ink());
        theme::fill (g, (float) pointer, 0, 1, (float) axis.getY());
    }
}

//==============================================================================
static constexpr int barWidth = 3;

void LoopDisplay::update (const LooperProcessor& p)
{
    using State = LooperProcessor::State;
    const auto next = p.show (track);
    const auto count = juce::jmax (1, (getWidth() - 106) / barWidth);
    std::vector<float> heights ((size_t) count, 0.0f);
    if (next.seconds > 0)
        for (int i = 0; i < count; ++i)
            heights[(size_t) i] = p.peakBetween (track, (double) i / count, (double) (i + 1) / count);

    const auto length = next.beats > 0 && next.state != State::recording ? String (next.beats) + (next.beats == 1 ? " beat" : " beats") : String (next.seconds, 1) + " s";
    String text;
    switch (next.state)
    {
        case State::empty:      text = "empty"; break;
        case State::waiting:    text = "waits"; break;
        case State::recording:  text = "rec " + length; break;
        case State::closing:    text = "to the beat"; break;
        case State::dubbing:    text = p.param ("mode" + String (track + 1))->on() ? "overwrites" : "overdubs"; break;
        case State::playing:
        case State::stopped:    text = length; break;
    }
    const auto x = [&] (const LooperProcessor::Shown& s) { return (int) (s.position * count * barWidth); };
    if (next.state == shown.state && text == label && x (next) == x (shown) && heights == bars)
        return;
    shown = next;
    label = text;
    bars = std::move (heights);
    repaint();
}

void LoopDisplay::paint (juce::Graphics& g)
{
    using State = LooperProcessor::State;
    auto area = getLocalBounds();
    const auto right = area.removeFromRight (82);
    g.setColour (theme::ink());
    theme::text (g, String (track + 1), 0, area.removeFromLeft (18), theme::fontSize, true);
    const bool records = shown.state == State::recording || shown.state == State::waiting || shown.state == State::dubbing || shown.state == State::closing;
    g.setColour (records ? theme::alert() : shown.state == State::playing ? theme::ink() : theme::dim());
    theme::textRight (g, label, (float) right.getRight(), right);

    g.setColour (records ? theme::alert() : theme::faint());
    theme::frame (g, area.withWidth ((int) bars.size() * barWidth + 6));
    area = area.reduced (3, 3);
    const auto middle = (float) area.getCentreY(), reach = (float) area.getHeight() / 2;
    const auto played = (float) area.getX() + (float) shown.position * (float) bars.size() * barWidth;
    for (size_t i = 0; i < bars.size(); ++i)
    {
        const auto x = (float) area.getX() + (float) i * barWidth;
        const auto h = juce::jmax (0.5f, reach * std::sqrt (juce::jmin (1.0f, bars[i])));
        g.setColour (shown.state == State::stopped || x > played ? theme::idle() : theme::signal());
        if (shown.seconds > 0)
            theme::fill (g, x, middle - h, barWidth - 1, h * 2);
    }
    if (shown.state == State::playing || shown.state == State::dubbing)
    {
        g.setColour (theme::ink());
        theme::fill (g, played, (float) area.getY(), theme::rule(), (float) area.getHeight());
    }
}
