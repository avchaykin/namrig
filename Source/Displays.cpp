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
    palette = juce::roundToInt (p.param ("colours")->get());
    ridges = p.param ("ridges")->on();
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
    if (drawnScheme != theme::scheme || drawnPalette != palette)
        drawRows();
    repaint();
}

void SpectrumDisplay::chooseColours()
{
    static const std::vector<juce::uint32> palettes[] = {
        {},
        { 0x000004, 0x1c1044, 0x4f127b, 0x812581, 0xb5367a, 0xe55064, 0xfb8761, 0xfec287, 0xfcfdbf },       // magma
        { 0x000004, 0x1f0c48, 0x550f6d, 0x88226a, 0xba3655, 0xe35933, 0xf98c0a, 0xf9c932, 0xfcffa4 },       // fire
        { 0x440154, 0x482878, 0x3e4989, 0x31688e, 0x26828e, 0x1f9e89, 0x35b779, 0x6ece58, 0xb5de2b, 0xfde725 },     // viridis
        { 0x000000, 0x04122e, 0x0a3161, 0x1c6ca8, 0x4db4d7, 0xa8e6ef, 0xffffff },       // ice
        { 0x30123b, 0x4669e0, 0x1bcfd4, 0x61fc6c, 0xd2e935, 0xfe9b2d, 0xda3907, 0x7a0403 },     // rainbow
        { 0x000000, 0xffffff } };       // grey
    std::vector<juce::Colour> stops;
    for (auto c : palettes[(size_t) juce::jlimit (0, (int) std::size (palettes) - 1, palette)])
        stops.push_back (juce::Colour (0xff000000 | c));
    for (size_t i = 0; i < colours.size(); ++i)
    {
        const auto level = (float) i / 255;
        if (! stops.empty())
        {
            const auto at = level * (float) (stops.size() - 1);
            const auto n = juce::jmin ((size_t) at, stops.size() - 2);
            colours[i] = stops[n].interpolatedWith (stops[n + 1], at - (float) n);
        }
        else
            colours[i] = level < 0.6f ? theme::paper().interpolatedWith (theme::signal(), level / 0.6f)
                                      : theme::signal().interpolatedWith (theme::scheme <= theme::blackOnWhite ? theme::signal() : theme::ink(), (level - 0.6f) / 0.4f);
    }
}

void SpectrumDisplay::addRow()
{
    newest = (newest + numRows - 1) % numRows;
    rowInRidge = (rowInRidge + 1) % ridgeGap;
    auto* row = rows.data() + newest * columns;
    for (int x = 0; x < columns; ++x)
        row[x] = (juce::uint8) juce::roundToInt (255 * juce::jlimit (0.0f, 1.0f, 1 - now[(size_t) x] / floor));
    if (drawnScheme != theme::scheme || drawnPalette != palette)
        return;
    juce::Image::BitmapData pixels (picture, 0, newest, columns, 1, juce::Image::BitmapData::writeOnly);
    for (int x = 0; x < columns; ++x)
        pixels.setPixelColour (x, 0, colours[row[x]]);
}

/** All of it again, in other colours. */
void SpectrumDisplay::drawRows()
{
    drawnScheme = theme::scheme;
    drawnPalette = palette;
    chooseColours();
    juce::Image::BitmapData pixels (picture, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < numRows; ++y)
        for (int x = 0; x < columns; ++x)
            pixels.setPixelColour (x, y, colours[rows[(size_t) (y * columns + x)]]);
}

void SpectrumDisplay::drawRidges (juce::Graphics& g, Rectangle<int> area) const
{
    const juce::Graphics::ScopedSaveState saved (g);
    g.reduceClipRegion (area);
    const auto back = palette > 0 ? colours[0] : theme::paper();
    const bool rainbow = palette == 5;      // it is brightest in the middle
    const auto peak = colours[rainbow ? 146 : 255], foot = colours[rainbow ? 80 : 165];
    g.setColour (back);
    g.fillRect (area);

    constexpr int step = 2;
    const auto points = (size_t) (columns / step) + 1;
    const auto summit = (float) juce::jmin (60, area.getHeight() * 3 / 10);
    std::vector<float> level (points), smooth (points);

    // From the back to the front. Each line hides what lies behind it. The newest one still grows while it moves.
    for (int from = 0, to = rowInRidge + 1;; from = to, to += ridgeGap)
    {
        const auto base = std::floor ((float) area.getY() + summit) + (float) to + 0.5f;     // in the middle of a pixel: a sharp line
        if (to > numRows || base - summit > (float) area.getBottom())
            break;
        std::fill (level.begin(), level.end(), 0.0f);
        for (int age = from; age < to; ++age)
        {
            const auto* row = rows.data() + (newest + age) % numRows * columns;
            for (int x = 0; x < columns; ++x)
                level[(size_t) (x / step)] = juce::jmax (level[(size_t) (x / step)], (float) row[x] / 255);
        }
        level.back() = level[points - 2];
        for (size_t i = 0; i < points; ++i)
        {
            const auto at = [&] (int n) { return level[(size_t) juce::jlimit (0, (int) points - 1, (int) i + n)]; };
            const auto v = (at (-1) + 2 * at (0) + at (1)) / 4;
            smooth[i] = v * std::sqrt (v);      // what is loud stands out
        }

        juce::Path line;
        line.startNewSubPath (0, base - summit * smooth[0]);
        for (size_t i = 1; i < points; ++i)
            line.lineTo ((float) ((int) i * step), base - summit * smooth[i]);
        auto hill = line;
        hill.lineTo ((float) ((int) points * step), base);
        hill.lineTo (0, base);
        hill.closeSubPath();
        g.setColour (back);
        g.fillPath (hill);
        if (palette > 0)
            g.setGradientFill ({ peak, 0, base - summit * 0.8f, foot, 0, base, false });
        else
            g.setColour (theme::signal());
        g.strokePath (line, juce::PathStrokeType (theme::cable() * 0.8f));
    }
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
    if (! below.isEmpty() && ridges)
        drawRidges (g, below);
    else if (! below.isEmpty())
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
        if (palette > 0 && ! below.isEmpty())       // these are dark, also in light colours
        {
            g.setColour (juce::Colours::white);
            theme::fill (g, (float) pointer, (float) below.getY(), 1, (float) below.getHeight());
        }
    }
}

//==============================================================================
bool LoopDisplay::Shape::records() const
{
    using State = LooperProcessor::State;
    return now.state == State::recording || now.state == State::waiting || now.state == State::dubbing || now.state == State::closing || now.stop >= 0;
}

juce::Rectangle<int> LoopDisplay::boxOf (int track) const
{
    return boundsOf (track).withWidth (numBars() * barWidth + 6);
}

void LoopDisplay::update (const LooperProcessor& p)
{
    using State = LooperProcessor::State;
    const auto next = p.tracksOf (channel);
    const auto count = numBars();
    bool changed = next.size() != tracks.size();
    tracks.resize (next.size());
    for (size_t i = 0; i < next.size(); ++i)
    {
        auto& t = tracks[i];
        const auto& n = next[i];
        const auto seconds = (double) (n.state == State::recording ? n.filled : n.length) / (p.tempo() * (double) n.beat / 60.0);
        const auto place = (n.bar + n.position) / n.beat;
        String text;
        switch (n.state)
        {
            case State::empty:      break;
            case State::waiting:    text = "waits"; break;
            case State::recording:  text = "bar " + String (place / 4 + 1) + "." + String (place % 4 + 1); break;
            case State::closing:    break;
            case State::dubbing:    text = p.param ("mode" + String (channel + 1))->get() > 0.5f ? "over" : "dub"; break;
            case State::playing:
            case State::stopped:    text = n.beats > 0 ? String (n.beats) + (n.beats == 1 ? " beat" : " beats") : String (seconds, 1) + " s"; break;
        }
        if (n.stop >= 0 && n.state != State::recording && n.state != State::dubbing)        // it goes on until then
        {
            const auto end = (n.bar + n.stop + n.beat / 2) / n.beat;
            text = "end " + String (end / 4 + 1) + "." + String (end % 4 + 1);
        }
        if (n.wait > 0)
            text = "in " + String ((n.wait + n.beat - 1) / n.beat);
        const auto& old = t.now;
        const bool same = old.slot == n.slot && old.version == n.version && old.length == n.length && old.box == n.box && old.offset == n.offset
                           && old.filled == n.filled && (int) t.bars.size() == count;
        if (! same || n.state == State::dubbing || old.state == State::dubbing)
        {
            t.bars.resize ((size_t) count);
            for (int k = 0; k < count; ++k)
                t.bars[(size_t) k] = p.peakOf (n, n.box * k / count, n.box * (k + 1) / count);
            changed = true;
        }
        const auto x = [&] (const LooperProcessor::Picture& q) { return q.box > 0 ? q.position * count * barWidth / q.box : 0; };
        changed = changed || x (old) != x (n) || old.state != n.state || text != t.label || old.bar != n.bar
                    || old.stop != n.stop || old.cuts != n.cuts || old.stripe != n.stripe || old.phase != n.phase;
        t.now = n;
        t.label = text;
    }
    if (changed)
        repaint();
}

void LoopDisplay::drawTrack (juce::Graphics& g, int index) const
{
    using State = LooperProcessor::State;
    const auto& t = tracks[(size_t) index];
    const bool records = t.records();
    const auto whole = boundsOf (index);
    auto right = whole.withTrimmedLeft (boxOf (index).getWidth());
    const auto cross = right.removeFromRight (16);
    g.setColour (records ? theme::alert() : t.now.state == State::playing ? theme::ink() : theme::dim());
    theme::textRight (g, t.label, (float) right.getRight(), right);
    g.setColour (hovered == t.now.slot ? theme::ink() : theme::faint());
    theme::textRight (g, theme::utf ("×"), (float) cross.getRight() - 1, cross);

    g.setColour (records ? theme::alert() : hovered == t.now.slot ? theme::ink() : theme::faint());
    theme::frame (g, boxOf (index));
    const auto area = boxOf (index).reduced (3, 3).toFloat();
    const auto box = (double) t.now.box;
    const auto place = [&] (juce::int64 samples) { return area.getX() + (float) ((double) samples / box * area.getWidth()); };
    const auto line = [&] (float x, float y, float height) { theme::fill (g, std::floor (x), y, theme::rule(), height); };

    if (const auto stripe = t.now.stripe; stripe > 0 && (double) stripe / box * area.getWidth() >= 3)
    {
        // The same colour sounds at the same time in all channels.
        static constexpr juce::uint32 colours[] = { 0xff3b8eea, 0xfff2a71b, 0xff2fb37c, 0xffd65db1 };
        for (auto k = t.now.phase / stripe; k * stripe - t.now.phase < t.now.box; ++k)
        {
            const auto from = place (juce::jmax ((juce::int64) 0, k * stripe - t.now.phase)), to = place (juce::jmin (t.now.box, (k + 1) * stripe - t.now.phase));
            const juce::Colour colour (colours[k % 4]);
            g.setColour (colour.withAlpha (0.32f));
            theme::fill (g, from, area.getY(), to - from, area.getHeight());
            g.setColour (colour);
            theme::fill (g, from, area.getBottom() - 2, to - from, 2);
        }
    }

    if (! records && t.now.length < t.now.box)      // where a shorter loop begins again
    {
        g.setColour (theme::faint());
        for (auto at = t.now.length - t.now.offset; at < t.now.box; at += t.now.length)
            if (at > 0)
                line (place (at), area.getY() - 2, area.getHeight() + 4);
    }

    const auto played = place (t.now.position), middle = area.getCentreY(), reach = area.getHeight() / 2;
    for (size_t i = 0; i < t.bars.size(); ++i)
        if (const auto peak = t.bars[i]; peak >= 0)
        {
            const auto x = area.getX() + (float) i * barWidth;
            const auto h = juce::jmax (0.5f, reach * std::sqrt (juce::jmin (1.0f, peak)));
            g.setColour (t.now.state == State::stopped || x > played ? theme::idle() : theme::signal());
            theme::fill (g, x, middle - h, barWidth - 1, h * 2);
        }
    if (records)
    {
        // Over the waveform, like a staff: a line for each bar, and ticks for the beats in between.
        const auto wide = (double) area.getWidth() / box * (double) t.now.beat;
        const auto step = wide >= 5 ? 1 : wide * 4 >= 5 ? 4 : 16;
        for (auto beat = (t.now.bar + t.now.beat - 1) / t.now.beat; ; ++beat)
        {
            const auto at = beat * t.now.beat - t.now.bar;
            if (at >= t.now.box)
                break;
            if (beat % step != 0 || at <= 0)
                continue;
            const bool bar = beat % 4 == 0;
            if (bar)
            {
                g.setColour (theme::paper());
                theme::fill (g, std::floor (place (at)) - 1, area.getY(), theme::rule() + 2, area.getHeight());
            }
            g.setColour (bar ? theme::line() : theme::dim());
            if (bar)
                line (place (at), area.getY() - 2, area.getHeight() + 4);
            else
            {
                line (place (at), area.getY() - 2, 6);
                line (place (at), area.getBottom() - 4, 6);
            }
        }
    }
    if (t.now.stop >= 0)
    {
        // What is between here and the end: still to come, or cut off.
        const auto stop = place (t.now.stop);
        const auto from = t.now.cuts ? stop : played, to = t.now.cuts ? played : stop;
        g.setColour (t.now.cuts ? theme::paper().withAlpha (0.65f) : theme::alert().withAlpha (0.25f));
        if (from <= to)
            theme::fill (g, from, area.getY(), to - from, area.getHeight());
        else
        {
            theme::fill (g, from, area.getY(), area.getRight() - from, area.getHeight());
            theme::fill (g, area.getX(), area.getY(), to - area.getX(), area.getHeight());
        }
        const auto x = juce::jlimit (area.getX() + 1, area.getRight() - 2, std::floor (stop));
        g.setColour (theme::paper());
        theme::fill (g, x - 2, area.getY(), theme::rule() + 4, area.getHeight());
        g.setColour (theme::alert());
        line (x, area.getY(), area.getHeight());
        juce::Path flags;
        const auto middleOfLine = x + theme::rule() / 2;
        flags.addTriangle (middleOfLine - 5, area.getY() - 2, middleOfLine + 5, area.getY() - 2, middleOfLine, area.getY() + 5);
        flags.addTriangle (middleOfLine - 5, area.getBottom() + 2, middleOfLine + 5, area.getBottom() + 2, middleOfLine, area.getBottom() - 5);
        g.fillPath (flags);
    }
    if (t.now.state != State::stopped && t.now.state != State::waiting)
    {
        g.setColour (records ? theme::alert() : theme::ink());
        line (juce::jmin (played, area.getRight() - 1), area.getY(), area.getHeight());
    }
}

void LoopDisplay::paint (juce::Graphics& g)
{
    if (tracks.empty())
    {
        g.setColour (theme::faint());
        theme::frame (g, boxOf (0));
        g.setColour (theme::dim());
        theme::textRight (g, "empty", (float) getWidth(), boundsOf (0));
    }
    for (int i = 0; i < (int) tracks.size(); ++i)
        drawTrack (g, i);
    if (target)
    {
        g.setColour (theme::select());
        theme::frame (g, getLocalBounds().withTrimmedBottom (2), true);
    }
}

void LoopDisplay::hover (int slot)
{
    if (std::exchange (hovered, slot) != slot)
        repaint();
}

void LoopDisplay::mouseMove (const juce::MouseEvent& e)
{
    const auto slot = slotAt (e.y);
    const bool cross = slot >= 0 && removeButton (e.y / trackHeight).contains (e.getPosition());
    setMouseCursor (slot < 0 ? juce::MouseCursor::NormalCursor : cross ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::DraggingHandCursor);
    setTooltip (slot < 0 ? String() : cross ? "Remove this track" : "Drag it to another channel, or to the bottom of this one");
    hover (slot);
}

void LoopDisplay::mouseDown (const juce::MouseEvent& e)
{
    dragging = removing = false;
    pressed = e.mods.isPopupMenu() ? -1 : slotAt (e.y);
    if (pressed < 0)
    {
        if (onOther)
            onOther (e);
        return;
    }
    removing = removeButton (e.y / trackHeight).contains (e.getPosition());
}

void LoopDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (pressed < 0 || removing || (! dragging && (float) e.getDistanceFromDragStart() * getApproximateScaleFactorForComponent (this) < 4))
        return;
    dragging = true;
    if (onDrag)
        onDrag (pressed, e);
}

void LoopDisplay::mouseUp (const juce::MouseEvent& e)
{
    const auto slot = std::exchange (pressed, -1);
    if (slot < 0)
        return;
    if (std::exchange (dragging, false))
    {
        if (onDrop)
            onDrop (slot, e);
    }
    else if (removing && slotAt (e.y) == slot && removeButton (e.y / trackHeight).contains (e.getPosition()) && onRemove)
        onRemove (slot);
}

//==============================================================================
String MidiMonitor::describe (juce::uint32 m)
{
    const int status = (int) m & 0xf0, first = (int) (m >> 8) & 127, second = (int) (m >> 16) & 127;
    const auto note = juce::MidiMessage::getMidiNoteName (first, true, true, 4);
    switch (status)
    {
        case 0x80: return "note " + note + " off";
        case 0x90: return "note " + note + (second > 0 ? "  force " + String (second) : String (" off"));
        case 0xa0: return "press " + note + "  " + String (second);
        case 0xb0: return "cc " + String (first) + "  " + String (second);
        case 0xc0: return "program " + String (first + 1);
        case 0xd0: return "press " + String (first);
        case 0xe0: return "bend " + String (second * 128 + first - 8192);
        default: break;
    }
    switch (m & 0xff)
    {
        case 0xf1: return "time code";
        case 0xf2: return "song position";
        case 0xf3: return "song " + String (first + 1);
        case 0xfa: return "start";
        case 0xfb: return "continue";
        case 0xfc: return "stop";
        default:   return m == 0 ? String() : "system";
    }
}

void MidiMonitor::update (juce::uint32 message, bool active)
{
    if (message != shown || active != lit)
    {
        shown = message;
        lit = active;
        repaint();
    }
}

void MidiMonitor::paint (juce::Graphics& g)
{
    const auto row = getLocalBounds();
    g.setColour (theme::dim());
    theme::text (g, "out", 0, row);
    const auto x = theme::cell() * 5;
    g.setColour (lit ? theme::signal() : theme::faint());
    const auto square = Rectangle<float> (7, 7).withCentre ({ x + 4, (float) row.getCentreY() });
    lit ? g.fillRect (square) : g.drawRect (square, theme::rule());
    g.setColour (shown == 0 ? theme::dim() : theme::value());
    theme::text (g, shown == 0 ? String ("nothing yet") : describe (shown), x + theme::cell() * 2, row);
    if (const auto status = shown & 0xff; status >= 0x80 && status < 0xf0)
    {
        g.setColour (theme::dim());
        theme::textRight (g, "ch " + String ((shown & 15) + 1), (float) getWidth(), row);
    }
}
