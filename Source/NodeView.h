#pragma once

#include "App.h"
#include "Displays.h"

class Canvas;

/** One block on the canvas: a framed card with its controls and ports. */
class NodeView final : public juce::Component,
                       public juce::SettableTooltipClient
{
public:
    static constexpr int cardWidth = 276, portRadius = 5, margin = 10, rowHeight = 20;
    /** The component is wider than the card so that ports can stick out. */
    static constexpr int overhang = 16;

    /** With a board, this is a pedal: it sits inside of the board's view and has no ports. */
    NodeView (App&, Canvas&, NodeID, NodeID board = {});

    const NodeID id, board;
    bool isPedal() const { return board != NodeID(); }

    //=== Minimal form: only the name and the ports ============================
    static constexpr int nodeSize = 36;     // a circle
    bool isNode() const { return proc() != nullptr && proc()->kind == "node"; }
    static constexpr int collapsedWidth = 156, portPitch = 16, squarePitch = 22, square = 20, muteWidth = 50;
    void setCollapsed (bool);
    static int cardWidthFor (const Engine&, NodeID);
    static constexpr int startHeight = rowHeight + 4;       // of the choice how recordings start
    static constexpr int listHeight = recordings::shown * (rowHeight + 2) + 10;      // of the last recordings
    static int cardWidthOf (const juce::String& kind) { return LooperProcessor::isKind (kind) ? 324 : kind == "spectrum" ? 516 : kind == "node" ? nodeSize : cardWidth; }

    //=== For pedalboards ======================================================
    static constexpr int plusSize = 24, boardMargin = 6;     // the space for a "+" along the row
    static constexpr int footWidth = 64, footHeight = 36, footGap = 6;      // the large switch of each pedal
    void layoutPedals (const std::vector<NodeView*>&);
    /** From the top of the block to a port. Ports divide the side evenly; a single one is in the middle. */
    int portOffset (bool input, int port) const;
    void forgetPedal (NodeView* v) { std::erase (pedals, v); }      // it is about to be deleted
    /** Where something dropped here (relative to this view) goes in the row or column. */
    int slotAt (juce::Point<int>, NodeID except = {}) const;

    void setSelected (bool);
    void refresh();                 // names, channels, errors
    void updateMeters();
    float outLevel() const { return shownOut; }
    float lastPeak() const { return peak; }

    juce::Rectangle<int> card() const { return getLocalBounds().reduced (overhang, 0); }
    juce::Point<int> positionOnCanvas() const { return isPedal() ? getPosition() + getParentComponent()->getPosition() : getPosition(); }
    juce::Point<int> portPosition (bool input, int port) const;      // in canvas coordinates
    int portAt (juce::Point<int> local, bool input) const;           // -1: none

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;      // the ports
    void resized() override;
    /** The margins of a pedal lie over the plus buttons, and there are no ports in them. */
    bool hitTest (int x, int y) override { return ! isPedal() || card().contains (x, y); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    /** A looper that is higher because a channel has several tracks, or while pedals are assigned. */
    bool hasGrown() const;

private:
    struct Row
    {
        std::vector<std::pair<juce::Component*, int>> items;     // width; 0 = fill
        juce::String label;
        int gap = 0;
        int height = rowHeight;
        bool hidden = false;
    };

    RigProcessor* proc() const { return app.engine.get (id); }
    template <typename C, typename... Args> C& make (Args&&...);
    ParamSlider& slider (const char* param, bool withLabel = true);
    juce::ToggleButton& toggle (const char* param, const juce::String& text);
    juce::ComboBox& choice (const char* param);
    void build();
    void fillChannels (juce::ComboBox&, const juce::StringArray&, int current);
    void channelChosen (juce::ComboBox&, int& target);
    void showFileMenu (bool impulse);
    void step (int direction);
    void loadFile (const juce::File&);
    void paintCollapsed (juce::Graphics&);
    void togglePower();
    void refreshFeet();
    void refreshRecorder();
    void buildLooper();
    void refreshLooper();
    void fitHeight();
    /** The channel of the looper at this place, or -1. */
    int channelAt (juce::Point<int>) const;
    void dragTrack (int slot, LoopDisplay&, const juce::MouseEvent&, bool drop);
    void refreshSpectrum();
    void saveLoops();
    void convert (const juce::File&);
    void playOrStop (const juce::File&);
    void chooseRecordings();
    juce::String portLabel (bool input, int port) const;
    juce::String neighbourAt (bool input, int port) const;

    App& app;
    Canvas& canvas;
    juce::OwnedArray<juce::Component> owned;
    std::vector<Row> rows;
    std::vector<ParamSlider*> sliders;
    juce::Array<juce::ToggleButton*> toggles;
    juce::TextButton* mute = nullptr;
    void showControls();
    juce::Array<juce::TextButton*> positions;                    // of a switch

    juce::TextButton close, power, change, moveLeft, moveRight, direction;
    juce::OwnedArray<juce::TextButton> plus;                     // between the pedals of a board
    juce::OwnedArray<juce::TextButton> feet;                     // under the pedals, or to their right in a column
    std::vector<NodeView*> pedals;
    juce::TextButton *fileButton = nullptr, *openButton = nullptr;
    juce::TextButton *record = nullptr, *saveTake = nullptr, *discard = nullptr, *recordings = nullptr;
    struct Recording { juce::TextButton *name, *convert; juce::File file; };
    std::vector<Recording> list;                                 // the last recordings
    int listGeneration = -1, listPoll = 0;
    SpectrumDisplay* spectrum = nullptr;
    std::vector<LoopDisplay*> loops;                             // by channel
    std::vector<size_t> loopRows;                                // where these are in `rows`
    std::vector<juce::TextButton*> loopButtons;                  // by LooperProcessor::Action; some don't exist
    std::unique_ptr<juce::ImageComponent> draggedTrack;
    juce::TextButton* midiButton = nullptr;
    juce::String looperChoices;                                  // what pedals can change too
    size_t pedalRows = 0;                                        // where the rows for the selected channel begin; 0: none
    bool assigning = false;                                      // the buttons choose what a MIDI pedal does
    juce::String midiKeys;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ComboBox *device = nullptr, *left = nullptr, *right = nullptr, *size = nullptr;
    LevelMeter meter { "out" };
    std::unique_ptr<MidiMonitor> monitor;                        // instead of the meter, in blocks that send MIDI
    juce::ComboBox* midiChannel = nullptr;
    void refreshMidiInput (MidiInputProcessor&);
    juce::String info, error;
    bool collapsed = false;
    juce::Time lastPress, previousPress;                         // on this block, not on its controls
    int expandedHeight = 0;
    bool vertical = false;                                       // of the board, also in its pedals
    bool selected = false, dragging = false, draggingCable = false;
    int hoverPort = -1;
    bool hoverIsInput = false;
    float shownOut = 0, peak = 0;
    int limitFrames = 0;
    juce::Point<int> grabbedAt;
};
