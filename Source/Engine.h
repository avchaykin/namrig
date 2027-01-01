#pragma once

#include "Player.h"
#include "DeviceOut.h"
#include "Looper.h"
#include "Midi.h"
#include "NamProcessor.h"
#include "PluginHost.h"
#include "Recorder.h"
#include "Spectrum.h"

#include <functional>
#include <map>
#include <set>

using NodeID = juce::AudioProcessorGraph::NodeID;

/** A connection on the canvas. It carries a stereo pair, or MIDI if it begins at such a port. */
struct Cable
{
    NodeID src;
    int srcPort = 0;
    NodeID dst;
    int dstPort = 0;

    bool operator== (const Cable& o) const
    {
        return src == o.src && srcPort == o.srcPort && dst == o.dst && dstPort == o.dstPort;
    }
};

/** An extra output device. Its channels follow those of the main device. */
struct ExternalBus
{
    juce::String device;
    int channels = 0;
    std::shared_ptr<AudioSink> sink;
    float limiterGain = 1;
};

/** The signal graph: blocks, cables, routing to device channels, undo and state.

    process() belongs to the audio thread; everything else to the message thread. */
class Engine
{
public:
    explicit Engine (PluginCatalog&);
    ~Engine();

    //=== Audio ================================================================
    void prepare (double sampleRate, int blockSize, int numInputs, int numOutputs);
    void release();
    void process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept;

    void setExternalBuses (std::vector<ExternalBus>);
    void setMainOutputName (const juce::String&);   // outputs naming this device use the main one

    /** Recordings are added behind the graph, so that no recorder hears them, and before the limiters. */
    Player player;
    NodeID playerOutput;            // plays through the channels of this output block
    /** Call when something about that block may have changed. False if it can't be heard. */
    bool routePlayer();

    std::atomic<bool> muted { false };
    std::atomic<double> bpm { 120.0 };
    double getSampleRate() const { return sampleRate; }
    int getLatencySamples() const { return graph.getLatencySamples(); }

    //=== Blocks ===============================================================
    static std::vector<std::pair<juce::String, juce::String>> builtInKinds();   // kind, title

    static std::unique_ptr<RigProcessor> createBuiltIn (const juce::String& kind);
    NodeID add (std::unique_ptr<RigProcessor> p, juce::Point<int> at) { return addProcessor (std::move (p), at); }
    NodeID add (const juce::String& kind, juce::Point<int>);
    NodeID addNam (const juce::File&, juce::Point<int>);
    NodeID addCab (const juce::File&, juce::Point<int>);
    NodeID addPlugin (const juce::PluginDescription&, juce::Point<int>);
    void remove (NodeID, bool joinNeighbours);
    bool reload (NodeID);       // tries again to create a plugin that failed to load

    std::vector<NodeID> getNodes() const;
    RigProcessor* get (NodeID) const;
    juce::Point<int> getPosition (NodeID) const;
    /** The canvas has no edge; this only keeps coordinates exact and damaged files harmless. */
    static constexpr int farthest = 1000000;
    void setPosition (NodeID, juce::Point<int>);
    /** Shown in its minimal form: only the name and the ports. */
    bool isCollapsed (NodeID) const;
    void setCollapsed (NodeID, bool);
    /** A pedalboard with its pedals in a column instead of a row. */
    bool isVertical (NodeID) const;
    void setVertical (NodeID, bool);
    /** The four keys of a switch, such as "5678". Every switch has its own and keeps them;
        empty if there are more switches than keys. */
    juce::String switchKeys (NodeID) const;

    //=== Pedalboards ==========================================================
    /** Pedals are ordinary blocks, except that they have no cables: the engine plays them
        one after the other, between the input and the output of their board. */
    static bool canBePedal (const RigProcessor&);
    NodeID addPedal (std::unique_ptr<RigProcessor>, NodeID board, int index);
    void movePedal (NodeID, int newIndex);
    std::vector<NodeID> getPedals (NodeID board) const;
    NodeID boardOf (NodeID) const;              // invalid: not on a board
    int pedalIndex (NodeID) const;
    void syncBoards();                          // after switching a board on or off

    //=== Cables ===============================================================
    const std::vector<Cable>& getCables() const { return cables; }
    bool canConnect (const Cable&) const;
    bool connect (const Cable&);
    void disconnect (const Cable&);
    /** Along the cables. */
    bool leadsTo (NodeID from, NodeID to) const;
    bool isMidi (const Cable&) const;
    bool canInsert (const Cable&, NodeID) const;    // it passes on what this cable carries
    void insertInto (const Cable&, NodeID);     // puts a block into an existing cable
    void routingChanged();                      // after changing the channels of an input or output

    //=== State ================================================================
    juce::ValueTree save();
    bool load (const juce::ValueTree&, bool withPlugins = true, const juce::String& newDocument = {});
    void clear();

    /** A block with its settings, and with its pedals if it is a board. Without cables and recordings. */
    juce::ValueTree copy (NodeID);
    /** Like the copied block, but without its pedals. Plugins may take a while to load. */
    std::unique_ptr<RigProcessor> createFrom (const juce::ValueTree& copied) { return create (copied.getChild (0), true); }
    NodeID paste (const juce::ValueTree& copied, juce::Point<int>);
    static bool isCollapsed (const juce::ValueTree& copied);

    /** Call before a change that the user can undo. */
    void beginEdit (NodeID aboutToBeRemoved = {});
    bool canUndo() const { return ! undoStack.empty(); }
    bool canRedo() const { return ! redoStack.empty(); }
    void undo();
    void redo();
    /** The file the current rig belongs to. Undoing "open rig" also restores this. */
    juce::String document;
    void forgetHistory() { undoStack.clear(); redoStack.clear(); }

    /** Several calls can be one edit: the audio fades out once and the graph is rebuilt once. */
    struct Batch
    {
        explicit Batch (Engine& e) : engine (e) { engine.enterBatch(); }
        ~Batch() { engine.leaveBatch(); }
        Engine& engine;
        JUCE_DECLARE_NON_COPYABLE (Batch)
    };

    /** Call regularly. Returns true if some block needs its display refreshed. */
    bool tick();

    /** A block is about to be deleted: close its windows, drop pointers to it. */
    std::function<void (NodeID)> onRemove;
    /** Blocks or cables were added or removed. */
    std::function<void()> onChange;
    /** Lets the application find files that were moved. */
    std::function<juce::File (const juce::File&)> locateFile;

private:
    friend struct Batch;
    using Graph = juce::AudioProcessorGraph;
    using UK = Graph::UpdateKind;

    struct PlayHead final : RigPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override { return info; }
        PositionInfo info;
        juce::int64 samples = 0;
        double quarters = 0;
    };

    void assignSwitchKeys();
    void freeMidiKeys (NodeID);
    NodeID addProcessor (std::unique_ptr<RigProcessor>, juce::Point<int>, NodeID = {});
    std::unique_ptr<RigProcessor> create (const juce::ValueTree&, bool withPlugins);
    juce::ValueTree snapshot (const std::function<bool (NodeID)>& heavy) const;
    void restore (juce::ValueTree, bool withPlugins);
    void updateRouting();
    /** Where the channels of its device are among all outputs: the first, and how many. */
    std::pair<int, int> channelsOf (const OutputProcessor&) const;
    void prepareGraph();
    void enterBatch();
    void leaveBatch();
    void fadeOut();
    void fadeIn (int quietSamples = 0);
    void step (std::vector<juce::ValueTree>& from, std::vector<juce::ValueTree>& to);

    /** Several output blocks can add up on one device, so each device needs its own ceiling. */
    struct Limiter
    {
        void process (float* const* channels, int numChannels, int n, float release) noexcept;
        float gain = 1;
    };
    Limiter mainLimiter;
    static Graph::Connection half (const Cable&, int side);
    std::vector<Graph::Connection> midiCables;      // as of the last updateRouting()
    std::set<juce::uint32> cutOff;                  // blocks that have lost one of these since

    PluginCatalog& catalog;
    Graph graph;
    NodeID deviceIn, deviceOut;
    juce::uint32 nextId = 100;
    std::vector<Cable> cables;
    std::map<juce::uint32, RecorderProcessor::Take> takes;  // of recorders that were removed
    std::map<juce::uint32, std::shared_ptr<LooperProcessor::Loops>> loops;     // of loopers that were removed
    std::set<juce::uint32> unsettled;       // of these, the last block may still be playing
    void settleLoops();
    void forgetLoops();
public:
    /** Loops that were not saved, of loopers that were removed or belong to another rig. */
    std::vector<std::shared_ptr<LooperProcessor::Loops>> unsavedLoops();
private:
    std::map<juce::uint32, std::vector<NodeID>> boards;     // the pedals of each board, in order
    std::vector<ExternalBus> buses;
    juce::String mainOutput;

    juce::CriticalSection processLock;      // audio thread only ever tries it
    bool prepared = false;
    double sampleRate = 48000;
    int blockSize = 512, mainIns = 2, mainOuts = 2;
    juce::AudioBuffer<float> buffer;
    juce::MidiBuffer midi;
    PlayHead playHead;

    int batchDepth = 0;
    std::atomic<bool> hold { false };       // an edit is in progress: stay faded out
    std::atomic<int> quiet { 0 };           // samples to stay silent after that
    std::atomic<float> fadeLevel { 0 };
    std::atomic<juce::uint32> callbacks { 0 };

    std::vector<juce::ValueTree> undoStack, redoStack;
    JUCE_DECLARE_NON_COPYABLE (Engine)
};
