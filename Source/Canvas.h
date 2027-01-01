#pragma once

#include <set>

#include "NodeView.h"

#include <array>
#include <map>

/** The patch area: blocks, cables, panning and zooming. */
class Canvas final : public juce::Component,
                     public juce::DragAndDropTarget,
                     public juce::FileDragAndDropTarget
{
public:
    explicit Canvas (App&);
    ~Canvas() override;

    //=== Used by the main window ==============================================
    void sync();                                // after the engine changed
    void nodeRemoved (NodeID);                  // before it is deleted
    void tick (double seconds);                 // meters, about 30 times a second
    void frame (double seconds);                // moves the waves, as often as the screen is drawn
    /** What moves along the cables is where it is at this time, however often pictures are drawn. */
    void showAt (double seconds) { waveTime = seconds; }
    static double now() { return juce::Time::getMillisecondCounterHiRes() / 1000; }
    void refreshNodes();
    /** A block became taller by itself: what it covers now moves down at the next tick. */
    void hasGrown (NodeID id) { grown.insert (id.uid); }
    void positionsRestored();       // by undo, but loopers are still as high as their tracks
    void showAll();
    void arrange();
    void deleteSelection();
    void copySelection();
    void cutSelection();
    /** An effect goes onto the board that is selected. Other blocks appear below the one they were copied from, or here. */
    void paste (std::optional<juce::Point<int>> at = {});
    bool canPaste() const { return copied.getNumChildren() > 0; }
    bool pressSwitchKey (juce::juce_wchar);     // see Engine::switchKeys
    void themeChanged();
    bool hasSelection() const { return selectedNode != NodeID() || cableSelected; }
    NodeID getSelectedNode() const { return selectedNode; }

    /** Adds something described as "block:<kind>", "nam:<path>", "ir:<path>" or
        "plugin:<identifier>". Without a position it joins the chain after the selection. */
    void addItem (const juce::String& what, std::optional<juce::Point<int>> at = {});
    void showAddMenu (juce::Point<int> at, std::optional<Cable> into = {});

    std::function<void()> onEdit;               // something worth saving has changed
    std::function<void (const juce::File&)> onOpenRig;
    std::function<void (bool)> onBendCables;    // chosen in the menu of a cable

    void setBentCables (bool b) { bent = b; repaint(); }
    bool hasBentCables() const { return bent; }
    float getZoom() const { return zoom; }

    /** How cables show what they carry. */
    enum class Signal { waves, circles, dashes, plain };        // in the order of the settings
    static constexpr const char* signalNames[] = { "waves", "circles", "dashes", "plain" };     // in the settings file
    void setSignalStyle (Signal s) { style = s; repaint(); }
    Signal getSignalStyle() const { return style; }
    /** Waves are the real sound: how far it reaches to both sides of a cable, in pixels,
        this far from the block that it comes from. */
    struct Swing { float low = 0, high = 0; };
    Swing waveAt (NodeID source, float distance, int port = 0) const;
    /** How many times larger than life waves are drawn. */
    static constexpr int amplitudes[] = { 1, 2, 4, 8, 16 };
    void setAmplitude (int a) { amplitude = a; repaint(); }
    int getAmplitude() const { return amplitude; }
    /** The circles that are on a cable now. Each keeps the size of the sound it left with. */
    struct Circle { float distance, radius; };
    std::vector<Circle> circlesAlong (NodeID source, float length, float before = 0) const;
    bool hasSignal (NodeID source) const;
    juce::Rectangle<int> movingArea() const;    // in this component

    //=== Used by NodeView =====================================================
    void edited();
    void setSwitch (NodeID, int position);
    void follow (juce::Point<int> pointer);     // scrolls when a drag reaches the edge
    /** Converts from this component to the coordinates of the blocks. These have no
        limits: only the visible part of the plane is ever drawn. */
    juce::Point<int> toSurface (juce::Point<int>) const;
    void select (NodeID);
    void removeNode (NodeID);
    void moveNode (NodeView&, juce::Point<int>);
    void showNodeMenu (NodeID);
    void startCable (NodeID, bool fromInput, int port);
    void moveCable (juce::Point<int>);
    void finishCable (juce::Point<int>);
    bool isPortUsed (NodeID, bool input, int port) const;
    /** Offers effects for a place on a board, or instead of an existing pedal. */
    void showPedalMenu (NodeID board, int slot, NodeID replace, juce::Component* target);
    bool addPedal (NodeID board, int slot, const juce::String& what, NodeID replace = {});
    bool addPedal (NodeID board, int slot, std::unique_ptr<RigProcessor>, NodeID replace = {}, bool collapsed = false);
    void movePedal (NodeID, int direction);
    void toggleCollapsed (NodeID);
    void toggleVertical (NodeID board);
    void browse (bool impulse, std::function<void (const juce::File&)>);

    //==========================================================================
    void resized() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override { paintTime = now() - paintStarted; }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { highlight ({}); }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float) override;

    bool isInterestedInDragSource (const SourceDetails&) override { return true; }
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;

private:
    static constexpr int grid = 12;

    void paintCables (juce::Graphics&);
    juce::Path cablePath (juce::Point<int> from, juce::Point<int> to) const;
    juce::Path pathOf (const Cable&) const;
    std::optional<Cable> cableAt (juce::Point<int>) const;
    void selectCable (std::optional<Cable>);
    void highlight (std::optional<Cable>);
    void setView (juce::Point<float> newOffset, float newZoom);
    juce::AffineTransform transform() const { return juce::AffineTransform::scale (zoom).translated (origin()); }
    juce::Point<float> origin() const { return { std::round (offset.x), std::round (offset.y) }; }      // for sharp lines
    bool carriesSignal (const Cable&) const;
    juce::Point<int> snapped (juce::Point<int>) const;
    /** For blocks: the middle of the sides is on the grid, so that cables can be straight. */
    juce::Point<int> snapped (juce::Point<int> topLeft, int height) const;
    void keepMiddle (NodeID, int heightBefore, double part = 0.5);
    NodeView* view (NodeID) const;
    NodeView* viewAt (juce::Point<int>) const;
    std::unique_ptr<RigProcessor> make (const juce::String& what);
    NodeID create (const juce::String& what, juce::Point<int> at) { return app.engine.add (make (what), at); }
    bool fitsBoard (const juce::String& what) const;
    enum class Offer { everything, forBoards, forCables, forMidiCables };
    juce::PopupMenu effectMenu (std::vector<juce::String>& items, Offer) const;
    NodeID addMidiBlock (std::unique_ptr<RigProcessor>, juce::Point<int> middle);
    void makeRoom (NodeID, int widthBefore, int widthAfter, int height = 0);
    NodeID visible (NodeID) const;
    void pushDown (NodeID);
    std::set<juce::uint32> grown;
public:
    /** Boards in rigs from before version 2 were smaller. */
    void makeRoomForSwitches();
    /** Before version 3, cables met the blocks at their titles. Keeps straight cables straight. */
    void keepPortsInPlace();
    /** Moves what these cables lead to to the right, with all that follows. */
    void moveBehind (const std::vector<Cable>&, int distance);
    void makeRoomForLists();        // of the last recordings
    void makeRoomForSquares();      // of small switches
    void makeRoomForStart();        // of recordings, in loopers
private:
    void reshape (NodeID, const std::function<void()>& change);
    void remove (NodeID, bool joinNeighbours);
    int cardWidthOf (NodeID) const;
    juce::Point<int> freeSpot (juce::Point<int>, NodeID ignore) const;

    App& app;
    std::map<juce::uint32, std::unique_ptr<NodeView>> views;

    /** How loud a block was recently: this travels along its cables with the circles. */
    struct Flow
    {
        static constexpr int length = 4000;     // enough for a cable of 12000 pixels
        std::array<float, length> loudness {};  // 0 to 1, a ring
        int newest = 0, still = length + 1, quiet = 0;
        float follower = 0;
        bool signal = false;
        void add (float target);
        float at (float samplesAgo) const;
    };
    std::map<juce::uint32, Flow> flows;         // by source block
    Signal style = Signal::waves;

    /** The outline of what left a port recently. Entry n belongs to the time n / Outline::rate. */
    struct Wave
    {
        static constexpr int length = 24000;    // enough for a cable of 12000 pixels
        static constexpr int reserve = 20;      // audio arrives in lumps, and waves must not stop for them
        std::vector<Swing> ring { (size_t) length };
        std::vector<Swing> waiting;
        juce::uint32 read = 0;
        bool running = false;
        int still = length;                     // entries since there was something to see
    };
    std::map<std::pair<juce::uint32, int>, Wave> waves;     // by source block and port
    juce::int64 waveCount = 0;                  // the newest entry in all of them
    int amplitude = 2;
    void tickWaves (double seconds);
    const Wave* waveOf (NodeID source, int port) const;
    double newestShown() const;
    bool moves (const Cable&, float length) const;
    Swing drawn (const Wave&, juce::int64 pair) const;

    static constexpr float waveSpeed = 96, waveHeight = 10;     // pixels per second, pixels at most
    static constexpr float entryLength = waveSpeed / (float) Outline::rate;
    static constexpr double flowRate = 30;      // samples of loudness per second
    juce::int64 flowCount = 0;                  // the time of the newest one
    double waveTime = 0, paintStarted = 0, paintTime = 0;
    juce::VBlankAttachment screen { this, [this] { frame (now()); } };
    static constexpr float circleGap = 24;
    bool isMoving() const { return style == Signal::waves || style == Signal::circles; }
    float loudnessAt (NodeID source, float distance) const;
    std::map<juce::uint32, float> waysBefore() const;
    static std::vector<juce::Point<float>> pointsAlong (const juce::Path&, float step);
    juce::Path wavePath (const juce::Path&, const Wave&, float thickness) const;

    NodeID selectedNode;
    juce::ValueTree copied;                     // stays when another rig is opened
    std::optional<Cable> selected, hovered;
    bool cableSelected = false, bent = false;

    juce::Point<float> offset { 40, 40 }, panStart;
    float zoom = 1;

    struct Pending { NodeID node; bool fromInput; int port; juce::Point<int> at; bool changed = false; };
    std::optional<Pending> pending;
    std::unique_ptr<juce::FileChooser> chooser;
};
