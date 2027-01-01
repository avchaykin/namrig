#include "Canvas.h"

#include <set>

using juce::Point;
using juce::Rectangle;
using juce::String;

static constexpr float minZoom = 0.1f;

Canvas::Canvas (App& a) : app (a)
{
    setWantsKeyboardFocus (true);
    setView (offset, zoom);
}

Canvas::~Canvas() = default;

NodeView* Canvas::view (NodeID id) const
{
    const auto it = views.find (id.uid);
    return it != views.end() ? it->second.get() : nullptr;
}

NodeView* Canvas::viewAt (Point<int> p) const
{
    NodeView* found = nullptr;
    for (auto& [uid, v] : views)
        if (v->isVisible() && v->card().translated (v->positionOnCanvas().x, v->positionOnCanvas().y).expanded (v->isPedal() ? 0 : 4).contains (p))
            if (found == nullptr || v->isPedal())       // a pedal rather than the board below it
                found = v.get();
    return found;
}

//==============================================================================
void Canvas::nodeRemoved (NodeID id)
{
    flows.erase (id.uid);
    std::erase_if (waves, [id] (auto& w) { return w.first.first == id.uid; });
    const auto it = views.find (id.uid);
    if (it == views.end())
        return;

    // This may run inside one of the view's own callbacks: delete it later.
    auto old = std::shared_ptr<NodeView> (std::move (it->second));
    views.erase (it);
    if (auto* parent = old->getParentComponent())
    {
        if (auto* row = dynamic_cast<NodeView*> (parent))
            row->forgetPedal (old.get());
        parent->removeChildComponent (old.get());
    }
    juce::MessageManager::callAsync ([old] {});

    if (selectedNode == id)
        selectedNode = {};
    if (pending && pending->node == id)
        pending.reset();
}

/** The block itself, or the collapsed board that hides it. */
NodeID Canvas::visible (NodeID id) const
{
    const auto board = app.engine.boardOf (id);
    return board != NodeID() && app.engine.isCollapsed (board) ? board : id;
}

void Canvas::sync()
{
    selectedNode = visible (selectedNode);
    const auto nodes = app.engine.getNodes();
    for (const bool pedals : { false, true })       // boards must exist before their pedals
        for (auto id : nodes)
        {
            const auto board = app.engine.boardOf (id);
            if ((board != NodeID()) != pedals)
                continue;
            if (const auto* old = view (id); old != nullptr && old->board != board)
                nodeRemoved (id);

            auto& v = views[id.uid];
            if (v == nullptr)
            {
                v = std::make_unique<NodeView> (app, *this, id, board);
                if (! pedals)
                    v->setTransform (transform());
                (pedals ? static_cast<juce::Component*> (view (board)) : this)->addAndMakeVisible (*v);
            }
            if (! pedals)
                v->setTopLeftPosition (app.engine.getPosition (id) - Point<int> (NodeView::overhang, 0));
        }

    for (auto id : nodes)
    {
        view (id)->setCollapsed (app.engine.isCollapsed (id));
        view (id)->refresh();
    }

    for (auto id : nodes)
    {
        auto* v = view (id);
        if (dynamic_cast<BoardProcessor*> (app.engine.get (id)) != nullptr)
        {
            std::vector<NodeView*> row;
            for (auto pedal : app.engine.getPedals (id))
                row.push_back (view (pedal));
            v->layoutPedals (row);
        }
        v->refresh();
        v->repaint();
        v->setSelected (id == selectedNode);
    }

    const auto& cables = app.engine.getCables();
    const auto exists = [&cables] (const std::optional<Cable>& c) { return c && std::find (cables.begin(), cables.end(), *c) != cables.end(); };
    if (! exists (selected))
    {
        selected.reset();
        cableSelected = false;
    }
    if (! exists (hovered))
        hovered.reset();
    repaint();
}

void Canvas::refreshNodes()
{
    for (auto& [uid, v] : views)
        v->refresh();
}

void Canvas::themeChanged()
{
    for (auto& [uid, v] : views)
    {
        const bool was = v->id == selectedNode;
        v->setSelected (! was);     // forces the colours to be applied again
        v->setSelected (was);
    }
    repaint();
}

void Canvas::tick (double seconds)
{
    tickWaves (seconds);

    // Loudness is stored at a steady rate, however irregular the timer is.
    const auto due = (juce::int64) std::floor (seconds * flowRate);
    const auto samples = due - flowCount > 30 || due < flowCount ? 1 : (int) (due - flowCount);
    flowCount = due;

    const bool visible = isShowing();
    for (auto& [uid, v] : views)
    {
        v->updateMeters();
        const auto level = v->outLevel();
        auto& f = flows[uid];

        // Signal has to stay away for a second: weak signals would make a dashed line flicker.
        const bool before = f.signal;
        f.quiet = level > 0.0007f ? 0 : juce::jmin (f.quiet + 1, 1000);
        f.signal = level > 0.0015f || (f.signal && f.quiet < 30);

        for (int i = 0; i < samples; ++i)
            f.add (juce::jlimit (0.0f, 1.0f, (juce::Decibels::gainToDecibels (level, -100.0f) + 66.0f) / 60.0f));

        if (visible && style == Signal::dashes && f.signal != before)
            for (auto& c : app.engine.getCables())
                if (c.src.uid == uid && carriesSignal (c))
                    repaint (pathOf (c).getBounds().expanded (waveHeight + 2).transformedBy (transform()).getSmallestIntegerContainer().expanded (1));
    }

    if (! grown.empty())
    {
        for (auto uid : std::exchange (grown, {}))
            if (view (NodeID (uid)) != nullptr && app.engine.boardOf (NodeID (uid)) == NodeID())
                pushDown (NodeID (uid));
        sync();
    }
}

/** Rises and falls slowly enough for neighbouring circles to look alike. */
void Canvas::Flow::add (float target)
{
    follower += (target - follower) * (target > follower ? 0.3f : 0.06f);
    if (target <= 0 && follower < 0.004f)
        follower = 0;
    auto next = loudness[(size_t) newest];
    next += (follower - next) * 0.2f;
    if (follower <= 0 && next < 0.004f)
        next = 0;
    newest = (newest + 1) % length;
    loudness[(size_t) newest] = next;
    still = next > 0 ? 0 : juce::jmin (still + 1, length + 1);
}

void Canvas::frame (double seconds)
{
    // 60 pictures per second, or 30 if drawing them takes long.
    if (std::abs (seconds - waveTime) < (paintTime > 0.004 ? 0.031 : 0.0155))
        return;
    showAt (seconds);
    if (! isMoving() || ! isShowing())
        return;

    // One area, although blocks lie in it: macOS loses some of many small ones, and then a
    // cable consists of pieces from different moments.
    repaint (movingArea());
}

/** Around all cables on which something moves. */
Rectangle<int> Canvas::movingArea() const
{
    Rectangle<float> area;
    for (auto& c : app.engine.getCables())
    {
        const auto path = pathOf (c);
        if (carriesSignal (c) && moves (c, path.getLength()))
            area = area.getUnion (path.getBounds().expanded (waveHeight + 2));
    }
    return area.isEmpty() ? Rectangle<int>() : area.transformedBy (transform()).getSmallestIntegerContainer().expanded (1).getIntersection (getLocalBounds());
}

float Canvas::Flow::at (float samplesAgo) const
{
    const auto age = juce::jlimit (0.0f, (float) length - 1.001f, samplesAgo);
    const auto whole = (int) age;
    const auto value = [this] (int n) { return loudness[(size_t) ((newest - n + length) % length)]; };
    return value (whole) + (value (whole + 1) - value (whole)) * (age - (float) whole);
}

bool Canvas::hasSignal (NodeID source) const
{
    const auto it = flows.find (source.uid);
    return it != flows.end() && it->second.signal;
}

/** How loud the sound was that has come this far from the block. */
float Canvas::loudnessAt (NodeID source, float distance) const
{
    const auto it = flows.find (source.uid);
    if (it == flows.end())
        return 0;

    // Slightly late, so that the newest loudness is always known already.
    const auto sinceNewest = (float) (waveTime * flowRate - (double) flowCount) - 2.0f;
    return it->second.at (distance / waveSpeed * (float) flowRate - sinceNewest);
}

/** Takes over what the blocks have played since the last time. */
void Canvas::tickWaves (double seconds)
{
    const auto due = (juce::int64) std::floor (seconds * Outline::rate);
    if (due < waveCount || due - waveCount > Outline::rate * 5)     // the first time, or after a long sleep
    {
        waves.clear();
        waveCount = due;
    }
    for (auto& [uid, v] : views)
    {
        const auto* p = app.engine.get (NodeID (uid));
        for (int port = 0; p != nullptr && port < p->numOutPorts; ++port)
        {
            const auto& outline = p->outlines[(size_t) port];
            const auto [it, isNew] = waves.try_emplace ({ uid, port });
            auto& w = it->second;
            if (isNew)
                w.read = outline.position();
            outline.read (w.read, [&w] (float low, float high) { w.waiting.push_back ({ low, high }); });

            // The clocks of audio and screen differ a little, so there is a small reserve.
            if (const auto extra = (int) w.waiting.size() - (int) (due - waveCount) - Wave::reserve * 4; extra > 0)
                w.waiting.erase (w.waiting.begin(), w.waiting.begin() + extra + Wave::reserve * 2);
            w.running = w.running ? ! w.waiting.empty() : (int) w.waiting.size() >= Wave::reserve;

            size_t used = 0;
            for (auto n = waveCount + 1; n <= due; ++n)
            {
                const auto entry = w.running && used < w.waiting.size() ? w.waiting[used++] : Swing();
                w.ring[(size_t) (n % Wave::length)] = entry;
                w.still = juce::jmax (-entry.low, entry.high) > 0.0005f ? 0 : juce::jmin (w.still + 1, Wave::length);
            }
            w.waiting.erase (w.waiting.begin(), w.waiting.begin() + (std::ptrdiff_t) used);
        }
    }
    waveCount = due;
}

/** What leaves a board comes from its last pedal. */
const Canvas::Wave* Canvas::waveOf (NodeID source, int port) const
{
    if (const auto pedals = app.engine.getPedals (source); ! pedals.empty())
        source = pedals.back();
    const auto it = waves.find ({ source.uid, port });
    return it != waves.end() ? &it->second : nullptr;
}

/** The entry that is at the port now: slightly late, so that it is always known already. */
double Canvas::newestShown() const { return waveTime * Outline::rate - 2.0 * Outline::rate / flowRate; }

/** Is there sound on this cable that hasn't left it yet? */
bool Canvas::moves (const Cable& c, float length) const
{
    if (style == Signal::waves)
    {
        const auto* w = waveOf (c.src, c.srcPort);
        return w != nullptr && w->still < Wave::length && (float) (w->still - 30) * entryLength <= length;
    }
    const auto it = flows.find (c.src.uid);
    return it != flows.end() && it->second.still <= Flow::length && (float) (it->second.still - 5) * waveSpeed / (float) flowRate <= length;
}

/** Two entries are one pixel. They always stay together, so the shape doesn't flicker while it moves. */
Canvas::Swing Canvas::drawn (const Wave& w, juce::int64 pair) const
{
    Swing s;
    for (auto n = pair * 2; n < pair * 2 + 2; ++n)
        if (n > waveCount - Wave::length && n <= waveCount)
        {
            const auto& entry = w.ring[(size_t) (n % Wave::length)];
            s.low = juce::jmax (s.low, -entry.low);
            s.high = juce::jmax (s.high, entry.high);
        }
    const auto scale = (float) amplitude * waveHeight;
    // The highest part is squeezed, so that loud sound still has a shape.
    const auto fit = [] (float v)
    {
        constexpr float knee = waveHeight * 0.6f, rest = waveHeight - knee;
        return v <= knee ? v : knee + rest * std::tanh ((v - knee) / rest);
    };
    return { fit (s.low * scale), fit (s.high * scale) };
}

Canvas::Swing Canvas::waveAt (NodeID source, float distance, int port) const
{
    const auto* w = waveOf (source, port);
    return w != nullptr ? drawn (*w, (juce::int64) std::floor ((newestShown() - distance / entryLength) / 2)) : Swing();
}

std::vector<Canvas::Circle> Canvas::circlesAlong (NodeID source, float length, float before) const
{
    std::vector<Circle> circles;
    const auto first = (float) std::fmod (waveTime * waveSpeed - before, (double) circleGap);
    for (auto d = first < 0 ? first + circleGap : first; d <= length; d += circleGap)
        // Weak sound is visible, too. The largest circle still fits behind the port that it comes from.
        if (const auto loudness = loudnessAt (source, d); loudness > 0)
            circles.push_back ({ d, juce::jmin (loudness * 12, 1.6f + loudness * loudness * 3.2f) * juce::jmin (1.7f, 1 + 0.4f * theme::extra()) });
    return circles;
}

/** The way from the start of the chain to each block, so that circles go on behind it. */
std::map<juce::uint32, float> Canvas::waysBefore() const
{
    std::map<juce::uint32, float> ways;
    const auto& cables = app.engine.getCables();
    const std::function<float (NodeID)> way = [&] (NodeID id) -> float
    {
        if (const auto known = ways.find (id.uid); known != ways.end())
            return known->second;
        float length = 0;
        for (auto& c : cables)
            if (c.dst == id)
            {
                length = way (c.src) + pathOf (c).getLength() + (float) cardWidthOf (id);
                break;
            }
        return ways[id.uid] = std::fmod (length, circleGap);
    };
    for (auto& c : cables)
        way (c.src);
    return ways;
}

std::vector<Point<float>> Canvas::pointsAlong (const juce::Path& path, float step)
{
    std::vector<Point<float>> points;
    float next = 0, done = 0;
    Point<float> end;
    for (juce::PathFlatteningIterator i (path, {}, 0.2f); i.next();)
    {
        const Point<float> a (i.x1, i.y1);
        end = { i.x2, i.y2 };
        const auto length = a.getDistanceFrom (end);
        for (; next < done + length; next += step)
            points.push_back (a + (end - a) * ((next - done) / length));
        done += length;
    }
    if (done > 0)
        points.push_back (end);
    return points;
}

/** A cable with the outline of the sound around it, as in an audio editor. */
juce::Path Canvas::wavePath (const juce::Path& cable, const Wave& wave, float thickness) const
{
    const auto points = pointsAlong (cable, 1);
    juce::Path outline;
    if (points.size() < 2)
        return outline;
    const auto length = cable.getLength();
    const auto last = (int) points.size() - 1;
    const auto at = [&] (int i) { return points[(size_t) juce::jlimit (0, last, i)]; };

    // How much the cable has turned up to each point, in either direction.
    std::vector<float> turned (points.size(), 0.0f);
    for (int i = 1; i <= last; ++i)
    {
        const auto before = at (i) - at (i - 1), after = at (i + 1) - at (i);
        const auto cross = before.x * after.y - before.y * after.x;
        turned[(size_t) i] = turned[(size_t) i - 1] + (i == last || std::abs (cross) < 1.0e-4f ? 0.0f : std::abs (std::atan2 (cross, before.getDotProduct (after))));
    }

    std::vector<Point<float>> back;
    const auto add = [&] (float d, Swing s)
    {
        const auto i = juce::jmin ((int) d, last - 1);
        const auto middle = at (i) + (at (i + 1) - at (i)) * juce::jmin (1.0f, d - (float) i);
        const auto along = at (i + 2) - at (i - 1);
        const auto side = Point<float> (-along.y, along.x) / juce::jmax (0.001f, along.getDistanceFromOrigin());      // below, seen from left to right

        // In a tight bend, a tall wave would fold over itself.
        constexpr int around = 7;
        const auto turn = turned[(size_t) juce::jmin (last, i + around)] - turned[(size_t) juce::jmax (0, i - around)];
        const auto most = juce::jmax (thickness / 2, around * 1.8f / juce::jmax (0.05f, turn));
        const auto point = [&] (float reach) { return middle + side * juce::jmax (thickness / 2, juce::jmin (most, reach)); };
        const auto below = point (s.low), above = middle - side * juce::jmax (thickness / 2, juce::jmin (most, s.high));
        back.empty() ? outline.startNewSubPath (below) : outline.lineTo (below);      // isEmpty() is true until the first line
        back.push_back (above);
    };

    // The corners of the shape belong to the sound and move with it.
    const auto newest = newestShown();
    auto pair = (juce::int64) std::floor (newest / 2);
    add (0, drawn (wave, pair));
    for (;; --pair)
    {
        const auto d = (float) (newest - (double) (pair * 2 + 1)) * entryLength;
        if (d >= length)
            break;
        if (d > 0)
            add (d, drawn (wave, pair));
    }
    add (length, drawn (wave, pair));
    for (auto p = back.rbegin(); p != back.rend(); ++p)
        outline.lineTo (*p);
    outline.closeSubPath();
    return outline;
}

//==============================================================================
void Canvas::select (NodeID id)
{
    id = visible (id);
    selected.reset();
    cableSelected = false;
    selectedNode = id;
    for (auto& [uid, v] : views)
        v->setSelected (v->id == id);
    if (auto* v = view (id))
        (v->isPedal() ? v->getParentComponent() : v)->toFront (false);
    grabKeyboardFocus();
    repaint();
}

void Canvas::selectCable (std::optional<Cable> c)
{
    select ({});
    selected = c;
    cableSelected = c.has_value();
    repaint();
}

void Canvas::highlight (std::optional<Cable> c)
{
    if (hovered != c)
    {
        hovered = c;
        repaint();
    }
}

void Canvas::removeNode (NodeID id)
{
    app.engine.beginEdit (id);
    remove (id, true);
    edited();
}

void Canvas::remove (NodeID id, bool joinNeighbours)
{
    const Engine::Batch batch (app.engine);
    const auto board = app.engine.boardOf (id);
    const auto before = NodeView::cardWidthFor (app.engine, board);
    const auto height = board != NodeID() ? view (board)->getHeight() : 0;
    app.engine.remove (id, joinNeighbours);
    if (board != NodeID())
    {
        makeRoom (board, before, NodeView::cardWidthFor (app.engine, board));
        sync();
        keepMiddle (board, height);
    }
}

int Canvas::cardWidthOf (NodeID id) const
{
    const auto* v = view (id);
    return v != nullptr ? v->getWidth() - NodeView::overhang * 2 : NodeView::cardWidth;
}

/** A block grows and shrinks to the right: what follows it moves along, if it has to when
    growing, and if nothing is in the way when shrinking. */
void Canvas::makeRoom (NodeID block, int widthBefore, int widthAfter, int height)
{
    auto& engine = app.engine;
    const auto delta = widthAfter - widthBefore;
    if (delta == 0)
        return;

    std::set<juce::uint32> behind;
    const std::function<void (NodeID)> follow = [&] (NodeID n)
    {
        for (auto& c : engine.getCables())
            if (c.src == n && behind.insert (c.dst.uid).second)
                follow (c.dst);
    };
    follow (block);

    const auto at = engine.getPosition (block);
    // Shrinking pulls blocks closer exactly if growing again would push them away.
    const Rectangle<int> reach (at.x, at.y, widthBefore + std::abs (delta), juce::jmax (260, height, view (block) != nullptr ? view (block)->getHeight() : 0));
    std::vector<std::pair<NodeID, Rectangle<int>>> moving, staying;
    bool overlaps = false;
    for (auto id : engine.getNodes())
    {
        const auto* v = view (id);
        if (id == block || engine.boardOf (id) != NodeID() || v == nullptr)
            continue;
        const auto p = engine.getPosition (id);
        const Rectangle<int> area (p.x, p.y, cardWidthOf (id), v->getHeight());
        const bool toTheRight = p.x >= at.x + widthBefore;
        const bool connected = behind.count (id.uid) > 0;       // these also keep a distance
        const bool touched = toTheRight && (connected ? reach.withWidth (reach.getWidth() + 24) : reach).intersects (area);
        const bool moves = toTheRight && (connected || (delta > 0 && touched));
        overlaps = overlaps || (touched && moves);
        (moves ? moving : staying).push_back ({ id, area });
    }

    if (! overlaps)
        return;
    if (delta > 0)      // also take along what the moving blocks would cover
        for (size_t i = 0; i < moving.size(); ++i)
            for (size_t j = 0; j < staying.size();)
                if (moving[i].second.translated (delta, 0).intersects (staying[j].second) && staying[j].second.getX() >= at.x + widthBefore)
                {
                    moving.push_back (staying[j]);
                    staying.erase (staying.begin() + (std::ptrdiff_t) j);
                }
                else
                    ++j;
    if (delta < 0)
        for (auto& [id, area] : moving)
            for (auto& [other, there] : staying)
                if (area.translated (delta, 0).expanded (12).intersects (there))
                    return;
    for (auto& [id, area] : moving)
        engine.setPosition (id, area.getPosition() + Point<int> (delta, 0));
}

void Canvas::makeRoomForSwitches()
{
    sync();
    auto& engine = app.engine;
    for (auto id : engine.getNodes())
    {
        if (engine.getPedals (id).empty() || engine.isCollapsed (id))
            continue;
        if (engine.isVertical (id))
        {
            const auto width = NodeView::cardWidthFor (engine, id);
            makeRoom (id, width - NodeView::footGap - NodeView::footWidth, width);
            sync();
        }
        pushDown (id);
        sync();
    }
}

void Canvas::positionsRestored()
{
    sync();
    for (auto id : app.engine.getNodes())
        if (view (id)->hasGrown())
            hasGrown (id);
}

/** Moves blocks down that are covered by this one, and those covered by them. */
void Canvas::pushDown (NodeID block)
{
    auto& engine = app.engine;
    std::vector<NodeID> open { block };
    for (int steps = 0; ! open.empty() && steps < 1000; ++steps)
    {
        const auto id = open.back();
        open.pop_back();
        const auto area = [&] (NodeID n) { return Rectangle<int> (engine.getPosition (n).x, engine.getPosition (n).y, cardWidthOf (n), view (n)->getHeight()); };
        const auto above = area (id);
        for (auto other : engine.getNodes())
            if (other != id && other != block && engine.boardOf (other) == NodeID())
                if (const auto a = area (other); (id != block || a.getY() >= above.getY()) && a.intersects (above))
                {
                    engine.setPosition (other, snapped ({ a.getX(), above.getBottom() + 24 + grid / 2 }, a.getHeight()));
                    open.push_back (other);
                }
    }
}

/** Changes the size of a block and moves others out of its way. */
void Canvas::reshape (NodeID id, const std::function<void()>& change)
{
    const auto before = NodeView::cardWidthFor (app.engine, id);
    const auto height = view (id)->getHeight();
    change();
    sync();
    makeRoom (id, before, NodeView::cardWidthFor (app.engine, id), height);
    sync();
    keepMiddle (id, height);
    sync();
}

/** A block that changes its height does so around the middle, where its cables are, or around another part of it. */
void Canvas::keepMiddle (NodeID id, int heightBefore, double part)
{
    auto& engine = app.engine;
    auto at = engine.getPosition (id);
    const auto top = at.y;
    const auto height = view (id)->getHeight();
    at.y += juce::roundToInt ((heightBefore - height) * part);

    // Only what is below makes room.
    for (bool moved = true; moved;)
    {
        moved = false;
        for (auto other : engine.getNodes())
            if (other != id && engine.boardOf (other) == NodeID())
            {
                const auto p = engine.getPosition (other);
                const Rectangle<int> area (p.x, p.y, cardWidthOf (other), view (other)->getHeight());
                if (p.y < top && area.intersects (Rectangle<int> (at.x, at.y, cardWidthOf (id), height)))
                {
                    at = snapped ({ at.x, area.getBottom() + 24 + grid / 2 }, height);
                    moved = true;
                }
            }
    }
    engine.setPosition (id, at);
    sync();
    pushDown (id);
}

void Canvas::keepPortsInPlace()
{
    sync();
    auto& engine = app.engine;
    std::multimap<int, NodeID> fromTop;
    for (auto id : engine.getNodes())
        if (engine.boardOf (id) == NodeID())
        {
            const auto at = engine.getPosition (id) + Point<int> (0, 13 - view (id)->getHeight() / 2);
            engine.setPosition (id, at);
            fromTop.insert ({ at.y, id });
        }
    sync();
    for (auto& [y, id] : fromTop)
        pushDown (id);
    sync();
}

void Canvas::makeRoomForLists()
{
    sync();
    for (auto id : app.engine.getNodes())
        if (app.engine.get (id)->kind == "recorder" && ! app.engine.isCollapsed (id))
            keepMiddle (id, view (id)->getHeight() - NodeView::listHeight);
}

void Canvas::makeRoomForSquares()
{
    sync();
    constexpr auto more = (NodeView::squarePitch - NodeView::portPitch) * (SwitchProcessor::positions - 1);
    std::multimap<int, NodeID> fromTop;
    for (auto id : app.engine.getNodes())
        if (dynamic_cast<SwitchProcessor*> (app.engine.get (id)) != nullptr && app.engine.isCollapsed (id))
            if (const auto y = app.engine.getPosition (id).y; (y + view (id)->getHeight() / 2) % grid != 0)     // or it has its place already
                fromTop.insert ({ y, id });
    for (auto& [y, id] : fromTop)
        keepMiddle (id, view (id)->getHeight() - more);
}

void Canvas::makeRoomForStart()
{
    sync();
    std::multimap<int, NodeID> fromTop;
    for (auto id : app.engine.getNodes())
        if (LooperProcessor::isKind (app.engine.get (id)->kind) && ! app.engine.isCollapsed (id))
            fromTop.insert ({ app.engine.getPosition (id).y, id });
    for (auto& [y, id] : fromTop)
    {
        int port = app.engine.get (id)->numInPorts;
        for (auto& c : app.engine.getCables())
            if (c.dst == id)
                port = juce::jmin (port, c.dstPort);
        const auto count = app.engine.get (id)->numInPorts;
        keepMiddle (id, view (id)->getHeight() - NodeView::startHeight, port < count ? (2 * port + 1) / (2.0 * count) : 0.5);
    }
}

void Canvas::toggleVertical (NodeID board)
{
    auto& engine = app.engine;
    if (dynamic_cast<BoardProcessor*> (engine.get (board)) == nullptr)
        return;
    engine.beginEdit();
    reshape (board, [&] { engine.setVertical (board, ! engine.isVertical (board)); });
    select (board);
    edited();
}

void Canvas::toggleCollapsed (NodeID id)
{
    auto& engine = app.engine;
    if (engine.get (id) == nullptr || engine.get (id)->kind == "node")
        return;

    engine.beginEdit();
    const auto outer = engine.boardOf (id) != NodeID() ? engine.boardOf (id) : id;
    reshape (outer, [&] { engine.setCollapsed (id, ! engine.isCollapsed (id)); });
    select (id);
    edited();
}

//==============================================================================
bool Canvas::fitsBoard (const String& what) const
{
    if (what.startsWith ("plugin:"))
        if (const auto d = app.catalog.find (what.fromFirstOccurrenceOf (":", false, false)); d != nullptr && d->isInstrument)
            return false;
    return what.startsWith ("nam:") || what.startsWith ("ir:") || what.startsWith ("plugin:")
        || what == "block:nam" || what == "block:cab" || what == "block:gate" || what == "block:volume";
}

bool Canvas::addPedal (NodeID board, int slot, const String& what, NodeID replace)
{
    auto& engine = app.engine;
    if (! fitsBoard (what) || engine.get (board) == nullptr || (replace != NodeID() && engine.boardOf (replace) != board))
        return false;
    return addPedal (board, slot, make (what), replace);        // a plugin may take a while to load: keep playing until it's here
}

bool Canvas::addPedal (NodeID board, int slot, std::unique_ptr<RigProcessor> p, NodeID replace, bool collapsed)
{
    auto& engine = app.engine;
    if (p == nullptr)
        return false;

    engine.beginEdit (replace);
    NodeID id;
    int height = 0;
    {
        const Engine::Batch batch (engine);
        const auto before = NodeView::cardWidthFor (engine, board);
        height = view (board)->getHeight();
        if (replace != NodeID())
        {
            slot = engine.pedalIndex (replace);
            engine.remove (replace, false);
        }
        id = engine.addPedal (std::move (p), board, slot);
        engine.setCollapsed (id, collapsed);
        makeRoom (board, before, NodeView::cardWidthFor (engine, board));
    }
    sync();
    keepMiddle (board, height);     // it may have become higher
    sync();
    select (id);
    edited();
    return true;
}

void Canvas::movePedal (NodeID id, int direction)
{
    const auto to = app.engine.pedalIndex (id) + direction;
    if (! juce::isPositiveAndBelow (to, (int) app.engine.getPedals (app.engine.boardOf (id)).size()))
        return;
    app.engine.beginEdit();
    app.engine.movePedal (id, to);
    select (id);
    edited();
}

void Canvas::showPedalMenu (NodeID board, int slot, NodeID replace, juce::Component* target)
{
    std::vector<String> items;
    auto menu = effectMenu (items, Offer::forBoards);
    menu.showMenuAsync (target != nullptr ? juce::PopupMenu::Options().withTargetComponent (target) : juce::PopupMenu::Options(),
                        [safe = SafePointer<Canvas> (this), items, board, slot, replace] (int chosen)
    {
        if (safe != nullptr && chosen > 0)
            safe->addPedal (board, slot, items[(size_t) chosen - 1], replace);
    });
}

void Canvas::deleteSelection()
{
    if (selectedNode != NodeID())
    {
        removeNode (selectedNode);
    }
    else if (selected)
    {
        app.engine.beginEdit();
        app.engine.disconnect (*selected);
        edited();
    }
}

void Canvas::copySelection()
{
    if (selectedNode != NodeID())
        copied = app.engine.copy (selectedNode);
}

void Canvas::cutSelection()
{
    copySelection();
    if (selectedNode != NodeID())
        removeNode (selectedNode);
}

void Canvas::paste (std::optional<Point<int>> at)
{
    auto& engine = app.engine;
    if (! canPaste())
        return;

    // As in addItem: with a pedal selected, effects go behind it; with a board selected, to its end.
    const bool isBoard = dynamic_cast<BoardProcessor*> (engine.get (selectedNode)) != nullptr;
    if (const auto board = isBoard ? selectedNode : engine.boardOf (selectedNode); ! at && board != NodeID())
        if (const auto kind = copied.getChild (0)["kind"].toString(); kind == "plugin" || fitsBoard ("block:" + kind))
        {
            addPedal (board, isBoard ? (int) engine.getPedals (board).size() : engine.pedalIndex (selectedNode) + 1, engine.createFrom (copied), {}, Engine::isCollapsed (copied));
            return;
        }

    const auto corner = toSurface ({}), opposite = toSurface ({ getWidth(), getHeight() });
    const Point<int> original ((int) copied.getChild (0)["x"], (int) copied.getChild (0)["y"]);
    const bool nearOriginal = ! at && ! copied.getChild (0).hasProperty ("board") && Rectangle<int> (corner, opposite).contains (original);
    engine.beginEdit();
    const auto id = engine.paste (copied, original);
    if (id == NodeID())
        return;
    sync();
    const auto half = Point<int> (cardWidthOf (id), view (id)->getHeight()) / 2;
    const auto wanted = at ? *at - half : nearOriginal ? original + Point<int> (0, half.y * 2 + grid * 2) : toSurface (getLocalBounds().getCentre()) - half;
    engine.setPosition (id, freeSpot (snapped (wanted, half.y * 2), id));
    sync();
    select (id);
    edited();
}

Point<int> Canvas::snapped (Point<int> p) const
{
    const auto snap = [] (int v) { return juce::roundToInt ((double) v / grid) * grid; };
    return { snap (p.x), snap (p.y) };
}

Point<int> Canvas::snapped (Point<int> p, int height) const
{
    return snapped (p + Point<int> (0, height / 2)) - Point<int> (0, height / 2);
}

void Canvas::moveNode (NodeView& v, Point<int> topLeft)
{
    const auto p = snapped (topLeft + Point<int> (NodeView::overhang, 0), v.getHeight());
    app.engine.setPosition (v.id, p);
    v.setTopLeftPosition (p - Point<int> (NodeView::overhang, 0));
    repaint();
}

void Canvas::showNodeMenu (NodeID id)
{
    auto* p = app.engine.get (id);
    if (p == nullptr)
        return;

    juce::PopupMenu m;
    m.addItem (1, p->bypassMode == RigProcessor::Bypass::mute ? "Mute" : "Bypass", p->bypassMode != RigProcessor::Bypass::none, p->bypassed);

    m.addItem (11, "Cut");
    m.addItem (12, "Copy");
    m.addItem (13, "Paste", canPaste());
    m.addSeparator();

    const bool collapsed = app.engine.isCollapsed (id);
    m.addItem (7, collapsed ? "Expand" : "Collapse", p->kind != "node");
    if (p->kind == "board")
    {
        m.addItem (9, "In a row", true, ! app.engine.isVertical (id));
        m.addItem (10, "In a column", true, app.engine.isVertical (id));
    }
    if (auto* plugin = dynamic_cast<PluginProcessor*> (p))
        m.addItem (8, "Open editor", plugin->getInstance() != nullptr);

    // Effects for a board: directly in this menu, with the place in the row.
    struct Place { int slot; NodeID replace; };
    std::vector<String> items;
    std::vector<Place> places;
    const auto offer = [&] (const char* name, Place place)
    {
        std::vector<String> some;
        const auto first = (int) items.size();
        auto sub = effectMenu (some, Offer::forBoards);
        // Every submenu needs its own ids: 100, 101, ...
        const std::function<void (juce::PopupMenu&)> shift = [&] (juce::PopupMenu& menu)
        {
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
            {
                auto& item = it.getItem();
                if (item.subMenu != nullptr)
                    shift (*item.subMenu);
                else if (item.itemID > 0)
                    item.itemID += 99 + first;
            }
        };
        shift (sub);
        for (auto& i : some)
        {
            items.push_back (i);
            places.push_back (place);
        }
        m.addSubMenu (name, sub);
    };

    const auto board = p->kind == "board" ? id : app.engine.boardOf (id);
    if (app.engine.boardOf (id) != NodeID())
    {
        const auto index = app.engine.pedalIndex (id);
        m.addSeparator();
        offer ("Change to", { index, id });
        offer ("Add before", { index, {} });
        offer ("Add after", { index + 1, {} });
        m.addSeparator();
        const bool column = app.engine.isVertical (board);
        m.addItem (5, column ? "Move up" : "Move left", index > 0);
        m.addItem (6, column ? "Move down" : "Move right", index + 1 < (int) app.engine.getPedals (board).size());
        m.addSeparator();
        m.addItem (4, "Remove");
    }
    else
    {
        if (board == id)
            offer ("Add effect at the end", { (int) app.engine.getPedals (id).size(), {} });
        m.addItem (2, "Disconnect all cables");
        m.addSeparator();
        m.addItem (3, "Remove, keep the chain connected");
        m.addItem (4, "Remove with its cables");
    }

    m.showMenuAsync ({}, [safe = SafePointer<Canvas> (this), id, board, items, places] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;
        auto& engine = safe->app.engine;
        auto* q = engine.get (id);
        if (q == nullptr)
            return;

        if (chosen >= 100)
        {
            const auto n = (size_t) chosen - 100;
            safe->addPedal (board, places[n].slot, items[n], places[n].replace);
            return;
        }
        if (chosen >= 11 && chosen <= 13)
        {
            safe->select (id);
            chosen == 11 ? safe->cutSelection() : chosen == 12 ? safe->copySelection() : safe->paste();
            return;
        }
        if (chosen == 7)
        {
            safe->toggleCollapsed (id);
            return;
        }
        if (chosen == 9 || chosen == 10)
        {
            if (engine.isVertical (id) != (chosen == 10))
                safe->toggleVertical (id);
            return;
        }
        if (chosen == 8)
        {
            safe->app.openEditor (id);
            return;
        }
        if (chosen == 5 || chosen == 6)
        {
            safe->movePedal (id, chosen == 5 ? -1 : 1);
            return;
        }

        engine.beginEdit (chosen >= 3 ? id : NodeID());
        if (chosen == 1)
        {
            q->bypassed = ! q->bypassed;
            engine.syncBoards();
        }
        else if (chosen == 2)
        {
            const Engine::Batch batch (engine);
            for (auto& c : std::vector<Cable> (engine.getCables()))
                if (c.src == id || c.dst == id)
                    engine.disconnect (c);
        }
        else
            safe->remove (id, chosen == 3);
        safe->refreshNodes();
        safe->edited();
    });
}

//==============================================================================
/** ──╮
      ╰──  or a detour when the target lies to the left. */
juce::Path Canvas::cablePath (Point<int> from, Point<int> to) const
{
    const auto a = from.toFloat(), b = to.toFloat();

    if (bent)
    {
        // Like a real cable: it leaves and arrives horizontally. The further, the wider the bend.
        const auto distance = b.x - a.x;
        const auto reach = distance >= 0 ? juce::jlimit (30.0f, 260.0f, distance * 0.6f + std::abs (b.y - a.y) * 0.15f)
                                         : juce::jlimit (90.0f, 260.0f, 90.0f - distance * 0.4f);
        juce::Path p;
        p.startNewSubPath (a);
        if (distance < 0 && std::abs (b.y - a.y) < 80)      // over the blocks instead of behind them
        {
            const Point<float> top ((a.x + b.x) / 2, juce::jmin (a.y, b.y) - 60);
            p.cubicTo (a.x + 80, a.y, a.x + 80, top.y, top.x, top.y);
            p.cubicTo (b.x - 80, top.y, b.x - 80, b.y, b.x, b.y);
            return p;
        }
        p.cubicTo (a.x + reach, a.y, b.x - reach, b.y, b.x, b.y);
        return p;
    }

    if (b.x > a.x && std::abs (b.y - a.y) < 1)      // no corners, which would lie on top of each other
    {
        juce::Path p;
        p.startNewSubPath (a);
        p.lineTo (b);
        return p;
    }

    std::vector<Point<float>> points { a };
    constexpr float stub = 18;
    if (b.x >= a.x + stub * 2 && std::abs (b.y - a.y) < 21)     // too little for two round corners
    {
        const auto half = juce::jmin (20.0f, (b.x - a.x) / 2), middle = (a.x + b.x) / 2;
        juce::Path p;
        p.startNewSubPath (a);
        p.lineTo (middle - half, a.y);
        p.cubicTo (middle, a.y, middle, b.y, middle + half, b.y);
        p.lineTo (b);
        return p;
    }

    if (b.x >= a.x + stub * 2)
    {
        const auto middle = std::floor ((a.x + b.x) / 2) + 0.5f;
        points.push_back ({ middle, a.y });
        points.push_back ({ middle, b.y });
    }
    else
    {
        const auto between = std::abs (a.y - b.y) > 60 ? std::floor ((a.y + b.y) / 2) + 0.5f : juce::jmin (a.y, b.y) - 34;
        points.push_back ({ a.x + stub, a.y });
        points.push_back ({ a.x + stub, between });
        points.push_back ({ b.x - stub, between });
        points.push_back ({ b.x - stub, b.y });
    }
    points.push_back (b);

    juce::Path p;
    p.startNewSubPath (points.front());
    for (size_t i = 1; i < points.size(); ++i)
        p.lineTo (points[i]);
    return p.createPathWithRoundedCorners (10.0f);
}

juce::Path Canvas::pathOf (const Cable& c) const
{
    const auto *a = view (c.src), *b = view (c.dst);
    if (a == nullptr || b == nullptr)
        return {};
    return cablePath (a->portPosition (false, c.srcPort), b->portPosition (true, c.dstPort));
}

void Canvas::paintCables (juce::Graphics& g)
{
    const auto line = [&g] (const juce::Path& p, float thickness, bool dim = false)
    {
        g.setColour (dim ? theme::idle() : theme::signal());
        g.strokePath (p, juce::PathStrokeType (thickness));
    };
    const auto single = theme::cable(), singleThick = single + 1.6f + 0.3f * theme::extra();
    // MIDI runs along a double line: this is the space inside of it.
    const auto gap = juce::jmax (1.6f, single * 1.1f);
    const auto hollow = [&] (const juce::Path& p)
    {
        g.setColour (theme::paper());
        g.strokePath (p, juce::PathStrokeType (gap));
    };

    const auto ways = style == Signal::circles ? waysBefore() : std::map<juce::uint32, float>();
    for (auto& c : app.engine.getCables())
    {
        const auto p = pathOf (c);
        if (! g.clipRegionIntersects (p.getBounds().getSmallestIntegerContainer().expanded ((int) waveHeight + 2)))
            continue;

        const bool strong = (selected && *selected == c) || (hovered && *hovered == c);
        const bool open = carriesSignal (c), midi = app.engine.isMidi (c);
        const auto normal = midi ? single * 1.7f + gap : single, thick = midi ? singleThick * 1.7f + gap : singleThick;
        if (style == Signal::waves && open)
        {
            g.setColour (theme::signal());
            if (const auto* wave = waveOf (c.src, c.srcPort); wave != nullptr && moves (c, p.getLength()))
                g.fillPath (wavePath (p, *wave, strong ? thick : normal));
            else
                line (p, strong ? thick : normal);
            if (midi)
                hollow (p);
        }
        else if (style == Signal::circles && open)
        {
            line (p, strong ? thick : normal);
            if (midi)
                hollow (p);
            g.setColour (theme::signal());
            constexpr float step = 3;
            const auto points = pointsAlong (p, step);
            if (points.size() < 2)
                continue;
            for (auto& circle : circlesAlong (c.src, p.getLength(), ways.at (c.src.uid)))
            {
                const auto i = juce::jmin ((size_t) (circle.distance / step), points.size() - 2);
                const auto on = juce::jmin (1.0f, circle.distance / step - (float) i);
                g.fillEllipse (Rectangle<float> (circle.radius * 2, circle.radius * 2).withCentre (points[i] + (points[i + 1] - points[i]) * on));
            }
        }
        else if (strong || style != Signal::dashes || (open && hasSignal (c.src)))
        {
            line (p, strong ? thick : normal, ! open && ! strong);
            if (midi)
                hollow (p);
        }
        else    // silence, like "- - -"
        {
            juce::Path dashed;
            const float pattern[] = { 5.0f, 4.0f };
            juce::PathStrokeType (midi ? normal : single * 0.75f).createDashedStroke (dashed, p, pattern, 2);
            g.setColour (theme::idle());
            g.fillPath (dashed);
            if (midi)
                hollow (p);
        }
    }

    if (pending)
        if (const auto* v = view (pending->node))
        {
            const auto port = v->portPosition (pending->fromInput, pending->port);
            const auto p = pending->fromInput ? cablePath (pending->at, port) : cablePath (port, pending->at);
            const bool midi = app.engine.get (pending->node)->isMidi (pending->fromInput, pending->port);
            line (p, midi ? single * 1.7f + gap : single);
            if (midi)
                hollow (p);
        }
}

void Canvas::paint (juce::Graphics& g)
{
    paintStarted = now();
    g.fillAll (theme::paper());

    // A grid of dots, as wide as four snapping steps.
    auto step = (float) grid * 4 * zoom;
    while (step < 14)
        step *= 2;
    g.setColour (theme::faint());
    const auto clip = g.getClipBounds().toFloat();      // waves repaint often, so do no more than needed
    const auto first = [step] (float start, float from) { return start + std::floor ((from - start) / step) * step; };
    juce::RectangleList<float> dots;
    for (auto y = first (origin().y, clip.getY()); y < clip.getBottom(); y += step)
        for (auto x = first (origin().x, clip.getX()); x < clip.getRight(); x += step)
            dots.addWithoutMerging ({ x, y, juce::jmin (2.0f, theme::rule()), juce::jmin (2.0f, theme::rule()) });
    g.fillRectList (dots);

    {
        const juce::Graphics::ScopedSaveState saved (g);
        g.addTransform (transform());
        paintCables (g);
    }

    if (views.empty())
    {
        g.setColour (theme::dim());
        const char* lines[] = { "┌─────────┐    ┌─────────┐    ┌─────────┐",
                                "│  INPUT  ├────┤   NAM   ├────┤ OUTPUT  │",
                                "└─────────┘    └─────────┘    └─────────┘",
                                "",
                                "Right-click to add blocks, or choose File > New rig" };
        auto row = getLocalBounds().withSizeKeepingCentre (getWidth(), 80).withHeight (16);
        for (auto* l : lines)
        {
            const auto s = theme::utf (l);
            theme::text (g, s, ((float) getWidth() - theme::cell() * (float) s.length()) / 2, row);
            row.translate (0, 16);
        }
    }
}

bool Canvas::isPortUsed (NodeID id, bool input, int port) const
{
    for (auto& c : app.engine.getCables())
        if (input ? c.dst == id && c.dstPort == port : c.src == id && c.srcPort == port)
            return true;
    return false;
}

std::optional<Cable> Canvas::cableAt (Point<int> p) const
{
    for (auto& c : app.engine.getCables())
    {
        const auto path = pathOf (c);
        Point<float> nearest;
        path.getNearestPoint (p.toFloat(), nearest);
        if (nearest.getDistanceFrom (p.toFloat()) < 7.0f)
            return c;
    }
    return {};
}

//==============================================================================
void Canvas::startCable (NodeID id, bool fromInput, int port)
{
    const auto* v = view (id);
    if (v == nullptr)
        return;

    if (fromInput)      // grabbing a connected input picks up the end of its cable
        for (auto& c : app.engine.getCables())
            if (c.dst == id && c.dstPort == port)
            {
                const auto taken = c;
                app.engine.beginEdit();
                app.engine.disconnect (taken);
                pending = Pending { taken.src, false, taken.srcPort, v->portPosition (true, port), true };
                return;
            }

    pending = Pending { id, fromInput, port, v->portPosition (fromInput, port) };
}

void Canvas::moveCable (Point<int> at)
{
    if (pending)
    {
        pending->at = at;
        repaint();
    }
}

void Canvas::finishCable (Point<int> at)
{
    if (! pending)
        return;
    const auto p = *pending;
    pending.reset();
    repaint();

    for (auto& [uid, v] : views)
    {
        if (v->isPedal())
            continue;
        const auto local = at - v->getPosition();
        auto port = v->portAt (local, ! p.fromInput);
        const auto* q = app.engine.get (v->id);

        // Dropping anywhere on a block with a single matching port is good enough,
        // and on an output it means stereo.
        const bool midi = app.engine.get (p.node)->isMidi (p.fromInput, p.port);
        if (port < 0 && v->card().contains (local) && q != nullptr && v->id != p.node)
        {
            int matching = 0;
            for (int i = 0; i < (p.fromInput ? q->numOutPorts : q->numInPorts); ++i)
                if (q->isMidi (! p.fromInput, i) == midi && matching++ == 0)
                    port = i;
            if (matching > 1 && (p.fromInput || q->kind != "output"))
                port = -1;
            else if (matching == 0 && (p.fromInput ? q->numOutPorts : q->numInPorts) > 0)
                port = 0;       // says why not
        }
        if (port < 0)
            continue;

        const Cable c = p.fromInput ? Cable { v->id, port, p.node, p.port } : Cable { p.node, p.port, v->id, port };
        if (app.engine.canConnect (c))
        {
            if (! p.changed)
                app.engine.beginEdit();
            app.engine.connect (c);
            edited();
            return;
        }
        else if (v->id != p.node)
        {
            app.say (q->isMidi (! p.fromInput, port) != midi ? "Square ports are for MIDI, round ones for sound: these two don't fit together"
                                                             : "Can't connect these: it would create a loop, or they are connected already");
        }
        break;
    }
    if (p.changed)
        edited();
}

//==============================================================================
Point<int> Canvas::freeSpot (Point<int> wanted, NodeID ignore) const
{
    const auto* self = view (ignore);
    const auto size = self != nullptr ? self->getLocalBounds() : Rectangle<int> (NodeView::cardWidth, 180);

    for (int tries = 0; tries < 40; ++tries)
    {
        const auto area = size.withPosition (wanted - Point<int> (NodeView::overhang, 0)).expanded (8);
        const NodeView* blocker = nullptr;
        for (auto& [uid, v] : views)
            if (v->id != ignore && ! v->isPedal() && v->getBounds().intersects (area))
                blocker = v.get();
        if (blocker == nullptr)
            break;
        wanted.y = blocker->getBottom() + grid * 2;
    }
    return snapped (wanted, size.getHeight());
}

std::unique_ptr<RigProcessor> Canvas::make (const String& what)
{
    const auto kind = what.upToFirstOccurrenceOf (":", false, false);
    const auto value = what.fromFirstOccurrenceOf (":", false, false);

    if (kind == "block")
        return Engine::createBuiltIn (value);
    if (kind == "nam")
    {
        auto p = std::make_unique<NamProcessor>();
        p->load (juce::File (value));
        return p;
    }
    if (kind == "ir")
    {
        auto p = std::make_unique<CabProcessor>();
        p->load (juce::File (value));
        return p;
    }
    if (kind == "plugin")
        if (const auto d = app.catalog.find (value))
        {
            String error;
            auto instance = app.catalog.create (*d, app.engine.getSampleRate(), error);
            auto p = std::make_unique<PluginProcessor> (*d, std::move (instance), error);
            if (p->errorText().isNotEmpty())
                app.say (p->displayName() + ": " + p->errorText());
            return p;
        }
    return {};
}

void Canvas::moveBehind (const std::vector<Cable>& cables, int distance)
{
    auto& engine = app.engine;
    std::set<juce::uint32> behind;
    const std::function<void (NodeID)> follow = [&] (NodeID n)
    {
        if (behind.insert (n.uid).second)
            for (auto& c : engine.getCables())
                if (c.src == n)
                    follow (c.dst);
    };
    for (auto& c : cables)
        follow (c.dst);
    for (auto uid : behind)
        engine.setPosition (NodeID (uid), engine.getPosition (NodeID (uid)) + Point<int> ((distance + grid - 1) / grid * grid, 0));
}

void Canvas::addItem (const String& what, std::optional<Point<int>> at)
{
    auto& engine = app.engine;

    // With a pedal selected, effects go behind it; with a board selected, to its end.
    if (! at && fitsBoard (what))
    {
        if (const auto board = engine.boardOf (selectedNode); board != NodeID())
        {
            addPedal (board, engine.pedalIndex (selectedNode) + 1, what);
            return;
        }
        if (dynamic_cast<BoardProcessor*> (engine.get (selectedNode)) != nullptr)
        {
            addPedal (selectedNode, (int) engine.getPedals (selectedNode).size(), what);
            return;
        }
    }

    engine.beginEdit();

    if (at)
    {
        const auto cable = cableAt (*at);
        const auto id = create (what, *at);
        sync();
        if (const auto* v = view (id))      // centred where it was dropped
            engine.setPosition (id, snapped (*at - Point<int> (cardWidthOf (id) / 2, v->getHeight() / 2), v->getHeight()));
        if (cable)
        {
            const auto from = engine.getPosition (cable->src).x, to = engine.getPosition (cable->dst).x;
            const bool fits = engine.canInsert (*cable, id);
            engine.insertInto (*cable, id);
            if (fits && from < to)
            {
                auto spot = engine.getPosition (id);
                spot.x = juce::jmax (spot.x, from + cardWidthOf (cable->src) + 48);
                if (const auto shift = spot.x + cardWidthOf (id) + 48 - to; shift > 0)
                    moveBehind ({ { id, 0, cable->dst, cable->dstPort } }, shift);
                sync();
                engine.setPosition (id, freeSpot (spot, id));
                sync();
            }
        }
        select (id);
        edited();
        return;
    }

    const auto middle = toSurface (getLocalBounds().getCentre()) - Point<int> (NodeView::cardWidth / 2, 90);
    auto made = make (what);
    if (made == nullptr)
        return;
    if (made->midiIn || made->midiOut)
    {
        select (addMidiBlock (std::move (made), middle));
        edited();
        return;
    }

    // Find where the chain should continue.
    std::optional<Cable> into;
    NodeID after = engine.boardOf (selectedNode) != NodeID() ? engine.boardOf (selectedNode) : selectedNode;
    const auto* anchor = engine.get (after);
    if (anchor != nullptr && anchor->midiOut)       // there is no sound behind it
    {
        anchor = nullptr;
        after = NodeID();
    }

    if (selected && ! engine.isMidi (*selected))
    {
        into = selected;
        after = selected->src;
    }
    else if (anchor == nullptr || anchor->numOutPorts == 0)
    {
        // Nothing useful selected: use the cable that leads to the output, rather from the guitar than from an instrument.
        const auto nodes = engine.getNodes();
        const auto fromGuitar = [&] (const Cable& c)
        {
            return std::any_of (nodes.begin(), nodes.end(), [&] (auto n) { return engine.get (n)->kind == "input" && engine.leadsTo (n, c.src); });
        };
        bool found = false;
        for (auto& c : engine.getCables())
            if (const auto* d = engine.get (c.dst); ! found && d->kind == "output" && (anchor == nullptr || c.dst == after))
            {
                found = fromGuitar (c);
                if (found || ! into)
                    into = c;
            }
        after = into ? into->src : NodeID();
    }

    const auto id = engine.add (std::move (made), {});
    const auto* p = engine.get (id);
    if (p == nullptr)
        return;

    if (after == NodeID() || p->numInPorts == 0)
    {
        engine.setPosition (id, freeSpot (snapped (middle), id));
        sync();
        select (id);
        edited();
        return;
    }

    const Engine::Batch batch (engine);
    const auto start = engine.getPosition (after);
    sync();
    const auto level = (view (after)->getHeight() - view (id)->getHeight()) / 2;       // their ports
    const auto spot = start + Point<int> (cardWidthOf (after) + 48, level);
    std::vector<Cable> outgoing;
    if (into)
        outgoing.push_back (*into);
    else
        for (auto& c : engine.getCables())
            if (c.src == after && c.srcPort == 0)
                outgoing.push_back (c);

    if (p->numOutPorts > 0 && ! outgoing.empty())
    {
        // Splice in: move everything behind it to the right, if there is no room.
        int nearest = Engine::farthest;
        for (auto& c : outgoing)
            nearest = juce::jmin (nearest, engine.getPosition (c.dst).x);
        if (const auto shift = spot.x + cardWidthOf (id) + 48 - nearest; shift > 0)
            moveBehind (outgoing, shift);

        const auto port = outgoing.front().srcPort;
        for (auto& c : outgoing)
            engine.disconnect (c);
        engine.connect ({ after, port, id, 0 });
        for (auto& c : outgoing)
            engine.connect ({ id, 0, c.dst, c.dstPort });
        engine.setPosition (id, snapped (spot, view (id)->getHeight()));
    }
    else
    {
        engine.connect ({ after, 0, id, 0 });
        engine.setPosition (id, spot);
    }

    sync();
    engine.setPosition (id, freeSpot (engine.getPosition (id), id));
    sync();
    select (id);
    edited();
}

/** Connects it with what is selected, or else with what is there and waits for it: a MIDI input
    with an instrument, a filter between the two, and an instrument also with the output. */
NodeID Canvas::addMidiBlock (std::unique_ptr<RigProcessor> made, Point<int> middle)
{
    auto& engine = app.engine;
    const Engine::Batch batch (engine);

    const auto sends = [&] (NodeID n) { const auto* p = engine.get (n); return p != nullptr && p->midiOut; };
    const auto receives = [&] (NodeID n) { const auto* p = engine.get (n); return p != nullptr && p->midiIn; };
    const auto lastIn = [&] (NodeID n) { return engine.get (n)->numInPorts - 1; };
    const auto lastOut = [&] (NodeID n) { return engine.get (n)->numOutPorts - 1; };
    const auto feeding = [&] (NodeID n) -> std::optional<Cable>
    {
        for (auto& c : engine.getCables())
            if (c.dst == n && engine.isMidi (c))
                return c;
        return {};
    };
    const auto hasFollower = [&] (NodeID n)
    {
        return std::any_of (engine.getCables().begin(), engine.getCables().end(), [&] (auto& c) { return c.src == n; });
    };

    std::vector<Cable> split;           // the new block goes into these
    NodeID source, target;
    if (made->midiIn && made->midiOut)
    {
        if (selected && engine.isMidi (*selected))
            split = { *selected };
        else if (sends (selectedNode))
        {
            source = selectedNode;
            for (auto& c : engine.getCables())
                if (c.src == source)
                    split.push_back (c);
        }
        else if (receives (selectedNode))
        {
            if (const auto c = feeding (selectedNode))
                split = { *c };
            else
                target = selectedNode;
        }
        else
            for (auto& c : engine.getCables())
                if (split.empty() && engine.isMidi (c))
                    split = { c };
    }
    const auto nodes = engine.getNodes();
    if (made->midiIn && split.empty() && source == NodeID() && target == NodeID())
    {
        if (sends (selectedNode))
            source = selectedNode;
        for (auto& c : engine.getCables())              // a filter behind it may be waiting for just this
            if (source != NodeID() && c.src == source && sends (c.dst) && ! hasFollower (c.dst))
            {
                source = c.dst;
                break;
            }
        for (const bool used : { false, true })         // rather one that plays nothing yet
            for (auto n : nodes)
                if (source == NodeID() && sends (n) && hasFollower (n) == used)
                    source = n;
    }
    if (made->midiOut && split.empty() && source == NodeID() && target == NodeID())
    {
        if (receives (selectedNode))
        {
            // A filter before it may be waiting. If nothing is, a second keyboard plays the same instrument.
            auto first = selectedNode;
            for (auto c = feeding (first); c && receives (c->src); c = feeding (first))
                first = c->src;
            if (! feeding (first))
                target = first;
            else if (! made->midiIn)
                target = selectedNode;
        }
        for (auto n : nodes)
            if (target == NodeID() && receives (n) && ! feeding (n))
                target = n;
    }

    if (made->midiIn && made->midiOut && split.empty())      // a filter also goes between two that are not connected yet
        for (auto n : nodes)
        {
            if (source == NodeID() && target != NodeID() && sends (n) && ! receives (n) && ! hasFollower (n))
                source = n;
            else if (target == NodeID() && source != NodeID() && receives (n) && ! sends (n) && ! feeding (n))
                target = n;
        }

    const bool sounds = ! made->midiOut;
    const auto id = engine.add (std::move (made), {});
    sync();
    const auto height = [this] (NodeID n) { return view (n)->getHeight(); };
    const auto place = [&] (NodeID beside, bool behind)
    {
        const auto x = behind ? cardWidthOf (beside) + 48 : -cardWidthOf (id) - 48;
        return snapped (engine.getPosition (beside) + Point<int> (x, (height (beside) - height (id)) / 2), height (id));
    };
    auto spot = snapped (middle, height (id));
    if (! split.empty())
    {
        source = split.front().src;
        spot = place (source, true);
        int nearest = Engine::farthest;
        for (auto& c : split)
            nearest = juce::jmin (nearest, engine.getPosition (c.dst).x);
        if (const auto shift = spot.x + cardWidthOf (id) + 48 - nearest; shift > 0)
            moveBehind (split, shift);
        for (auto& c : split)
            engine.disconnect (c);
        engine.connect ({ source, lastOut (source), id, lastIn (id) });
        for (auto& c : split)
            engine.connect ({ id, lastOut (id), c.dst, c.dstPort });
    }
    else if (source != NodeID())
    {
        spot = place (source, true);
        engine.connect ({ source, lastOut (source), id, lastIn (id) });
        if (target != NodeID())
        {
            const Cable next { id, lastOut (id), target, lastIn (target) };
            const auto x = engine.getPosition (target).x;
            if (const auto shift = spot.x + cardWidthOf (id) + 48 - x; shift > 0 && x > engine.getPosition (source).x)
                moveBehind ({ next }, shift);
            engine.connect (next);
        }
    }
    else if (target != NodeID())
    {
        spot = place (target, false);
        engine.connect ({ id, lastOut (id), target, lastIn (target) });
    }

    if (sounds)         // together with what is played there already
        for (auto n : nodes)
            if (engine.get (n)->kind == "output")
            {
                engine.connect ({ id, 0, n, 0 });
                break;
            }
    engine.setPosition (id, spot);
    sync();
    engine.setPosition (id, freeSpot (spot, id));
    sync();
    return id;
}

/** The ids of the menu are positions in `items`, counted from 1. */
juce::PopupMenu Canvas::effectMenu (std::vector<String>& items, Offer offer) const
{
    juce::PopupMenu menu;
    const auto add = [&items] (juce::PopupMenu& m, const String& name, const String& what)
    {
        items.push_back (what);
        m.addItem ((int) items.size(), name);
    };

    for (auto& [kind, title] : Engine::builtInKinds())
    {
        const bool midi = kind == "midiin" || kind == "midifilter";
        if (offer == Offer::everything || (offer == Offer::forBoards && fitsBoard ("block:" + kind)) || (offer == Offer::forMidiCables && kind == "midifilter")
             || (offer == Offer::forCables && ! midi && kind != "input" && kind != "output"))
            add (menu, title, "block:" + kind);
    }
    if (offer == Offer::forMidiCables)
        return menu;

    const auto addPlugins = [&] (const char* name, const std::vector<juce::PluginDescription>& list)
    {
        juce::PopupMenu plugins, vendor;
        String maker;
        for (auto& d : list)
        {
            if (d.manufacturerName != maker && vendor.getNumItems() > 0)
            {
                plugins.addSubMenu (maker, vendor);
                vendor.clear();
            }
            maker = d.manufacturerName;
            add (vendor, d.name + (d.pluginFormatName == "AudioUnit" ? " (AU)" : " (" + d.pluginFormatName + ")"),
                 "plugin:" + d.createIdentifierString());
        }
        if (vendor.getNumItems() > 0)
            plugins.addSubMenu (maker, vendor);
        menu.addSubMenu (plugins.getNumItems() > 0 ? String (name) : name + String (" (scan them on the left first)"), plugins, plugins.getNumItems() > 0);
    };
    menu.addSeparator();
    addPlugins ("Plugins", app.catalog.getEffects());
    if (offer == Offer::everything)
        addPlugins ("Instruments", app.catalog.getInstruments());
    return menu;
}

void Canvas::showAddMenu (Point<int> at, std::optional<Cable> into)
{
    std::vector<String> items;
    auto menu = effectMenu (items, ! into ? Offer::everything : app.engine.isMidi (*into) ? Offer::forMidiCables : Offer::forCables);
    if (into)
    {
        menu.addSeparator();
        menu.addItem (-1, "Remove cable");
        menu.addItem (-2, "Bent cables", true, bent);
    }
    else if (canPaste())
    {
        menu.addSeparator();
        menu.addItem (-3, "Paste");
    }

    menu.showMenuAsync ({}, [safe = SafePointer<Canvas> (this), items, at, into] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;
        if (chosen == -2)
        {
            if (safe->onBendCables)
                safe->onBendCables (! safe->bent);
        }
        else if (chosen == -3)
            safe->paste (at);
        else if (chosen < 0)
        {
            safe->selectCable (into);
            safe->deleteSelection();
        }
        else if (into)
        {
            safe->selectCable (into);
            safe->addItem (items[(size_t) chosen - 1]);
        }
        else
        {
            safe->addItem (items[(size_t) chosen - 1], at);
        }
    });
}

//==============================================================================
/** Orders the blocks in columns, from the inputs to the outputs. */
void Canvas::arrange()
{
    auto& engine = app.engine;
    auto nodes = engine.getNodes();
    std::erase_if (nodes, [&] (NodeID id) { return engine.boardOf (id) != NodeID(); });
    const auto& cables = engine.getCables();
    if (nodes.empty())
        return;

    engine.beginEdit();
    std::map<juce::uint32, int> depth;
    for (size_t pass = 0; pass < nodes.size(); ++pass)      // longest path from an input
        for (auto& c : cables)
            depth[c.dst.uid] = juce::jmax (depth[c.dst.uid], depth[c.src.uid] + 1);

    std::map<int, std::vector<NodeID>> columns;
    for (auto id : nodes)
        columns[depth[id.uid]].push_back (id);

    sync();
    int x = 24;
    constexpr int gap = 28;
    std::map<juce::uint32, Point<int>> placed;
    for (auto& [column, list] : columns)
    {
        // Each block wants to sit level with the ports that feed it.
        struct Group { std::vector<std::pair<NodeID, float>> members; float top, height; };     // with what they wish for
        std::vector<std::pair<float, NodeID>> order;
        float below = 0;
        std::stable_sort (list.begin(), list.end(), [&] (NodeID a, NodeID b) { return engine.getPosition (a).y < engine.getPosition (b).y; });
        for (auto id : list)
        {
            float sum = 0;
            int count = 0;
            for (auto& c : cables)
                if (c.dst == id)
                    if (const auto source = placed.find (c.src.uid); source != placed.end())
                    {
                        sum += (float) (source->second.y + view (c.src)->portOffset (false, c.srcPort) - view (id)->portOffset (true, c.dstPort));
                        ++count;
                    }
            order.push_back ({ count > 0 ? sum / (float) count : below, id });
            below = order.back().first + (float) (view (id)->getHeight() + gap);
        }
        std::stable_sort (order.begin(), order.end(), [] (auto& a, auto& b) { return a.first < b.first; });

        // Blocks that would overlap share the space around where they want to be.
        std::vector<Group> groups;
        for (auto& [wish, id] : order)
        {
            groups.push_back ({ { { id, wish } }, wish, (float) view (id)->getHeight() });
            while (groups.size() > 1 && groups[groups.size() - 2].top + groups[groups.size() - 2].height + gap > groups.back().top)
            {
                auto upper = groups[groups.size() - 2];
                const auto lower = groups.back();
                groups.resize (groups.size() - 2);
                upper.members.insert (upper.members.end(), lower.members.begin(), lower.members.end());
                upper.height += gap + lower.height;
                float sum = 0, offset = 0;
                for (auto& [member, wanted] : upper.members)
                {
                    sum += wanted - offset;
                    offset += (float) (view (member)->getHeight() + gap);
                }
                upper.top = sum / (float) upper.members.size();
                groups.push_back (upper);
            }
        }
        int widest = 0;
        for (auto& group : groups)
        {
            auto y = group.top;
            for (auto& [id, wanted] : group.members)
            {
                placed[id.uid] = snapped ({ x, juce::roundToInt (y) }, view (id)->getHeight());
                y += (float) (view (id)->getHeight() + gap);
                widest = juce::jmax (widest, cardWidthOf (id));
            }
        }
        x += widest + 60;
    }

    int top = Engine::farthest;
    for (auto& [uid, at] : placed)
        top = juce::jmin (top, at.y);
    const auto shift = snapped (Point<int> (0, 24 - top));
    for (auto& [uid, at] : placed)
        engine.setPosition (NodeID (uid), at + shift);

    sync();
    showAll();
    edited();
}

void Canvas::showAll()
{
    Rectangle<int> all;
    for (auto& [uid, v] : views)
        if (! v->isPedal())
            all = all.isEmpty() ? v->getBounds() : all.getUnion (v->getBounds());
    if (all.isEmpty() || getWidth() < 50)
        return;

    all = all.expanded (30);
    const auto z = juce::jlimit (minZoom, 1.0f, juce::jmin ((float) getWidth() / (float) all.getWidth(),
                                                        (float) getHeight() / (float) all.getHeight()));
    setView (getLocalBounds().toFloat().getCentre() - all.toFloat().getCentre() * z, z);
}

void Canvas::setView (Point<float> newOffset, float newZoom)
{
    zoom = juce::jlimit (minZoom, 2.0f, newZoom);
    offset = newOffset;     // exact, or the errors of many small steps add up
    for (auto& [uid, v] : views)
        if (! v->isPedal())
            v->setTransform (transform());
    repaint();
}

Point<int> Canvas::toSurface (Point<int> p) const
{
    return ((p.toFloat() - origin()) / zoom).roundToInt();
}

void Canvas::resized() {}

void Canvas::follow (Point<int> pointer)
{
    const auto inside = getLocalBounds().reduced (6);
    if (inside.isEmpty() || inside.contains (pointer))
        return;
    const auto speed = [] (int beyond) { return (float) juce::jlimit (-24, 24, beyond / 3); };
    const auto away = pointer - inside.getConstrainedPoint (pointer);
    const auto step = [&] (int v) { return v == 0 ? 0.0f : speed (v + (v > 0 ? 12 : -12)); };
    setView (offset - Point<float> (step (away.x), step (away.y)), zoom);
}

//==============================================================================
void Canvas::edited()
{
    for (auto& [uid, v] : views)        // a switch names what is connected to it
        if (dynamic_cast<SwitchProcessor*> (app.engine.get (v->id)) != nullptr)
            v->refresh();
    if (onEdit)
        onEdit();
}

void Canvas::setSwitch (NodeID id, int position)
{
    auto* s = dynamic_cast<SwitchProcessor*> (app.engine.get (id));
    if (s == nullptr)
        return;
    if (s->position() != position)
    {
        app.engine.beginEdit();
        s->params[0]->value = (float) position;
        edited();
        repaint();
    }
    if (auto* v = view (id))
        v->refresh();
}

bool Canvas::pressSwitchKey (juce::juce_wchar key)
{
    if (key <= ' ')
        return false;
    for (auto id : app.engine.getNodes())
        if (const auto position = app.engine.switchKeys (id).indexOfChar (juce::CharacterFunctions::toUpperCase (key)); position >= 0)
        {
            setSwitch (id, position);
            return true;
        }
    return false;
}

bool Canvas::carriesSignal (const Cable& c) const
{
    auto* s = dynamic_cast<SwitchProcessor*> (app.engine.get (c.src));
    return s == nullptr || s->choosesInput || s->position() == c.srcPort;
}

//==============================================================================
void Canvas::mouseDown (const juce::MouseEvent& e)
{
    const auto at = toSurface (e.getPosition());
    const auto cable = cableAt (at);
    panStart = offset;

    selectCable (cable);
    if (e.mods.isPopupMenu())
        showAddMenu (at, cable);
}

void Canvas::mouseDrag (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu())
        setView (panStart + e.getOffsetFromDragStart().toFloat(), zoom);
}

void Canvas::mouseMove (const juce::MouseEvent& e) { highlight (cableAt (toSurface (e.getPosition()))); }

/** The wheel zooms towards the pointer; with shift or cmd it moves the canvas. */
void Canvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (e.mods.isAnyMouseButtonDown())      // a drag relies on the view it started with
        return;

    if (e.mods.isShiftDown() || e.mods.isCommandDown())
    {
        setView (offset + Point<float> (w.deltaX, w.deltaY) * 500.0f, zoom);
        return;
    }

    // Turning the wheel away zooms in, also when macOS is set to "natural" scrolling.
    const auto turn = juce::jlimit (-0.25f, 0.25f, w.isReversed ? -w.deltaY : w.deltaY);
    if (! juce::exactlyEqual (turn, 0.0f))
        mouseMagnify (e, std::exp (turn * 3.0f));
}

void Canvas::mouseMagnify (const juce::MouseEvent& e, float factor)
{
    const auto centre = e.getEventRelativeTo (this).position;
    const auto next = juce::jlimit (minZoom, 2.0f, zoom * factor);
    setView (centre - (centre - offset) * (next / zoom), next);
}

//==============================================================================
void Canvas::itemDragMove (const SourceDetails& d) { highlight (cableAt (toSurface (d.localPosition))); }
void Canvas::itemDragExit (const SourceDetails&)   { highlight ({}); }

void Canvas::itemDropped (const SourceDetails& d)
{
    highlight ({});
    const auto what = d.description.toString();
    const auto at = toSurface (d.localPosition);

    // Dropping a file on a block that can play it replaces the file.
    if (auto* v = viewAt (at))
    {
        const juce::File dropped (what.fromFirstOccurrenceOf (":", false, false));
        auto* p = app.engine.get (v->id);
        auto* nam = dynamic_cast<NamProcessor*> (p);
        auto* cab = dynamic_cast<CabProcessor*> (p);

        if ((nam != nullptr && what.startsWith ("nam:")) || (cab != nullptr && what.startsWith ("ir:")))
        {
            app.engine.beginEdit();
            if (nam != nullptr)
                nam->load (dropped);
            else
                cab->load (dropped);
            v->refresh();
            select (v->id);
            edited();
            return;
        }

        const auto board = v->isPedal() ? v->board : v->id;
        if (dynamic_cast<BoardProcessor*> (app.engine.get (board)) != nullptr && fitsBoard (what))
        {
            const auto* row = view (board);
            addPedal (board, row->slotAt (at - row->getPosition()), what);
            return;
        }
    }
    addItem (what, at);
}

static String itemFor (const juce::File& f)
{
    if (f.hasFileExtension ("nam"))           return "nam:" + f.getFullPathName();
    if (f.hasFileExtension ("wav;aif;aiff"))  return "ir:" + f.getFullPathName();
    return {};
}

bool Canvas::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("nam;wav;aif;aiff;namrig"))
            return true;
    return false;
}

void Canvas::filesDropped (const juce::StringArray& files, int x, int y)
{
    const Point<int> at (x, y);
    int count = 0;
    for (auto& path : files)
    {
        const juce::File f (path);
        if (f.hasFileExtension ("namrig"))
        {
            if (onOpenRig)
                onOpenRig (f);
            return;
        }
        if (const auto item = itemFor (f); item.isNotEmpty())
        {
            const bool whole = dynamic_cast<BoardProcessor*> (app.engine.get (selectedNode)) != nullptr;    // collapsed
            const auto board = whole ? selectedNode : app.engine.boardOf (selectedNode);
            if (count++ == 0)
            {
                itemDropped ({ item, nullptr, at });
                continue;
            }
            if (board != NodeID())      // the first one went to a pedalboard
            {
                addPedal (board, whole ? (int) app.engine.getPedals (board).size() : app.engine.pedalIndex (selectedNode) + 1, item);
                continue;
            }
            // Further files go below, each in a block of its own.
            app.engine.beginEdit();
            const auto id = create (item, {});
            app.engine.setPosition (id, snapped (toSurface (at) - Point<int> (NodeView::cardWidth / 2, 13)));
            sync();
            app.engine.setPosition (id, freeSpot (app.engine.getPosition (id), id));
            sync();
            edited();
        }
    }
}

void Canvas::browse (bool impulse, std::function<void (const juce::File&)> done)
{
    chooser = std::make_unique<juce::FileChooser> (impulse ? "Choose an impulse response" : "Choose a NAM capture",
                                                   juce::File(), impulse ? "*.wav;*.aif;*.aiff" : "*.nam");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [done = std::move (done)] (const juce::FileChooser& c)
    {
        if (c.getResult().existsAsFile())
            done (c.getResult());
    });
}
