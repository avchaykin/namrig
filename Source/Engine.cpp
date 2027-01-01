#include "Engine.h"

#include <algorithm>
#include <map>

using juce::Point;
using juce::String;
using juce::ValueTree;

namespace
{
    constexpr size_t maxUndo = 100;
    const juce::Identifier documentTag { "document" };     // only on undo steps that replace the rig
    const juce::Identifier posX { "x" }, posY { "y" };
}

Engine::Engine (PluginCatalog& c) : catalog (c)
{
    using IO = Graph::AudioGraphIOProcessor;
    graph.setPlayConfigDetails (mainIns, mainOuts, sampleRate, blockSize);
    deviceIn  = graph.addNode (std::make_unique<IO> (IO::audioInputNode),  NodeID (1))->nodeID;
    deviceOut = graph.addNode (std::make_unique<IO> (IO::audioOutputNode), NodeID (2))->nodeID;
    graph.setPlayHead (&playHead);
}

Engine::~Engine() { release(); }

//==============================================================================
void Engine::prepare (double newRate, int newBlock, int ins, int outs)
{
    const juce::ScopedLock sl (processLock);    // recursive; process() reads all of these
    sampleRate = newRate;
    blockSize = juce::jlimit (1, kMaxBlock, newBlock);
    mainIns = ins;
    mainOuts = outs;
    graph.releaseResources();       // otherwise, blocks don't notice that the sound was interrupted
    {
        // The audio thread may still hold the old order of blocks, with some that were removed since. They are not
        // prepared any more, so it must not play them if the block size happens to be the same again: take it away now.
        juce::AudioBuffer<float> nothing (1, 1);
        juce::MidiBuffer none;
        graph.processBlock (nothing, none);
    }
    prepareGraph();
}

void Engine::prepareGraph()
{
    const juce::ScopedLock sl (processLock);

    auto outs = mainOuts;
    for (auto& b : buses)
        outs += b.channels;

    graph.setPlayConfigDetails (mainIns, outs, sampleRate, blockSize);
    for (auto id : { deviceIn, deviceOut })     // they take their channel count from the graph
        static_cast<Graph::AudioGraphIOProcessor*> (graph.getNodeForId (id)->getProcessor())->setParentGraph (&graph);

    updateRouting();
    if (! routePlayer())
        player.setOutput (-1, -1, 0);       // its channels may belong to another device now
    buffer.setSize (juce::jmax (1, mainIns, outs), blockSize);
    midi.ensureSize (256);
    graph.prepareToPlay (sampleRate, blockSize);
    fadeLevel = 0;
    mainLimiter.gain = 1;
    for (auto& b : buses)
        b.limiterGain = 1;
    prepared = true;
}

void Engine::release()
{
    const juce::ScopedLock sl (processLock);
    prepared = false;
    graph.releaseResources();
}

void Engine::setExternalBuses (std::vector<ExternalBus> b)
{
    fadeOut();
    {
        // One lock for both steps: the audio thread must not see new buses with the old buffer.
        const juce::ScopedLock sl (processLock);
        buses.swap (b);
        if (prepared)
            prepareGraph();
        else
            updateRouting();
    }
    fadeIn();
}

void Engine::setMainOutputName (const String& name)
{
    if (mainOutput == name)
        return;
    mainOutput = name;
    routingChanged();
}

void Engine::Limiter::process (float* const* channels, int numChannels, int n, float release) noexcept
{
    constexpr float ceiling = 0.98f;
    for (int i = 0; i < n; ++i)
    {
        float peak = 0;
        for (int c = 0; c < numChannels; ++c)
            peak = juce::jmax (peak, std::abs (channels[c][i]));

        gain = 1.0f - (1.0f - gain) * release;
        if (peak * gain > ceiling)
            gain = ceiling / peak;
        if (gain < 0.9999f)
            for (int c = 0; c < numChannels; ++c)
                channels[c][i] *= gain;
    }
    if (! std::isfinite (gain))
        gain = 1;
}

void Engine::process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
{
    const juce::ScopedNoDenormals noDenormals;
    for (int c = 0; c < numOut; ++c)
        juce::FloatVectorOperations::clear (out[c], numSamples);

    const juce::ScopedTryLock sl (processLock);
    if (! sl.isLocked() || ! prepared)
        return;

    const auto step = (float) (1.0 / (0.008 * sampleRate));     // 8 ms from silence to full level
    const auto limiterRelease = (float) std::exp (-1.0 / (0.12 * sampleRate));
    auto level = fadeLevel.load (std::memory_order_relaxed);
    const auto tempo = juce::jlimit (20.0, 400.0, bpm.load (std::memory_order_relaxed));

    // What was played during the last buffer sounds in this one: a little later, but evenly.
    const auto now = juce::Time::getMillisecondCounterHiRes();

    for (int done = 0; done < numSamples;)
    {
        const auto n = juce::jmin (blockSize, numSamples - done);
        playHead.began = now - (numSamples - done) * 1000.0 / sampleRate;
        juce::AudioBuffer<float> block (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), n);

        for (int c = 0; c < block.getNumChannels(); ++c)
        {
            if (c < numIn && c < mainIns)
                block.copyFrom (c, 0, in[c] + done, n);
            else
                block.clear (c, 0, n);
        }

        auto& info = playHead.info;
        info.setBpm (tempo);
        info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
        info.setTimeInSamples (playHead.samples);
        info.setTimeInSeconds ((double) playHead.samples / sampleRate);
        info.setPpqPosition (playHead.quarters);
        info.setPpqPositionOfLastBarStart (std::floor (playHead.quarters / 4) * 4);
        info.setIsPlaying (true);
        playHead.samples += n;
        playHead.quarters += n / sampleRate * tempo / 60.0;

        midi.clear();
        graph.processBlock (block, midi);

        const auto wait = quiet.load (std::memory_order_relaxed);
        if (wait > 0 && ! hold)
            quiet.store (juce::jmax (0, wait - n), std::memory_order_relaxed);
        const auto target = hold || muted || wait > 0 ? 0.0f : 1.0f;
        auto end = level;
        for (int c = 0; c < block.getNumChannels(); ++c)
        {
            auto g = level;
            auto* d = block.getWritePointer (c);
            for (int i = 0; i < n; ++i)
            {
                g = target > g ? juce::jmin (target, g + step) : juce::jmax (target, g - step);
                d[i] *= g;
            }
            end = g;
        }
        level = end;
        player.add (block.getArrayOfWritePointers(), block.getNumChannels(), n, sampleRate);

        mainLimiter.process (block.getArrayOfWritePointers(), mainOuts, n, limiterRelease);
        for (int c = 0; c < juce::jmin (numOut, mainOuts); ++c)
            juce::FloatVectorOperations::copy (out[c] + done, block.getReadPointer (c), n);

        auto first = mainOuts;
        for (auto& b : buses)
        {
            Limiter limiter { b.limiterGain };
            limiter.process (block.getArrayOfWritePointers() + first, b.channels, n, limiterRelease);
            b.limiterGain = limiter.gain;
            if (b.sink != nullptr)
                b.sink->push (block.getArrayOfReadPointers() + first, b.channels, n);
            first += b.channels;
        }

        done += n;
    }

    fadeLevel.store (level, std::memory_order_release);
    ++callbacks;
}

//==============================================================================
void Engine::fadeOut()
{
    hold = true;
    if (! prepared)
        return;

    // Wait for the fade, but not if no audio device is running.
    const auto start = juce::Time::getMillisecondCounter();
    const auto first = callbacks.load();
    for (;;)
    {
        const auto waited = juce::Time::getMillisecondCounter() - start;
        if (fadeLevel.load (std::memory_order_acquire) <= 0 || waited > 150 || (waited > 45 && callbacks == first))
            break;
        juce::Thread::sleep (1);
    }
}

void Engine::fadeIn (int quietSamples)
{
    quiet = quietSamples;
    if (batchDepth == 0)
        hold = false;
}

void Engine::enterBatch()
{
    if (batchDepth++ == 0)
        fadeOut();
}

void Engine::leaveBatch()
{
    if (--batchDepth > 0)
        return;

    updateRouting();
    graph.rebuild();
    if (! cutOff.empty())
    {
        // The buffer that is being played may still bring a key through the old cables. After it, nothing does.
        const juce::ScopedLock sl (processLock);
        for (auto uid : std::exchange (cutOff, {}))
            if (auto* p = get (NodeID (uid)))
                p->requestRelease();
    }
    fadeIn();
    if (onChange)
        onChange();
}

//==============================================================================
std::vector<std::pair<String, String>> Engine::builtInKinds()
{
    return { { "input", "Input" }, { "output", "Output" }, { "nam", "NAM" }, { "cab", "Cab IR" },
             { "volume", "Volume" }, { "gate", "Noise gate" }, { "node", "Node" }, { "split", "Split" }, { "mix2", "Mix 2" }, { "mix4", "Mix 4" },
             { "switchin", "Input switch" }, { "switchout", "Output switch" },
             { "board", "Pedalboard" }, { "looper1", "Looper 1ch" }, { "looper2", "Looper 2ch" }, { "looper", "Looper 4ch" }, { "recorder", "Recorder" }, { "spectrum", "Spectrum" },
             { "midiin", "MIDI input" }, { "midifilter", "MIDI filter" } };
}

std::unique_ptr<RigProcessor> Engine::createBuiltIn (const String& kind)
{
    if (kind == "input")   return std::make_unique<InputProcessor>();
    if (kind == "output")  return std::make_unique<OutputProcessor>();
    if (kind == "nam")     return std::make_unique<NamProcessor>();
    if (kind == "cab")     return std::make_unique<CabProcessor>();
    if (kind == "volume")  return std::make_unique<VolumeProcessor>();
    if (kind == "gate")    return std::make_unique<GateProcessor>();
    if (kind == "node")    return std::make_unique<NodeProcessor>();
    if (kind == "split")   return std::make_unique<SplitProcessor>();
    if (kind == "mix2")    return std::make_unique<MixProcessor> (2);
    if (kind == "mix4")    return std::make_unique<MixProcessor> (4);
    if (kind == "board")   return std::make_unique<BoardProcessor>();
    if (kind == "looper1") return std::make_unique<LooperProcessor> (1);
    if (kind == "looper2") return std::make_unique<LooperProcessor> (2);
    if (kind == "looper")  return std::make_unique<LooperProcessor> (4);
    if (kind == "spectrum") return std::make_unique<SpectrumProcessor>();
    if (kind == "recorder") return std::make_unique<RecorderProcessor>();
    if (kind == "midiin")   return std::make_unique<MidiInputProcessor>();
    if (kind == "midifilter") return std::make_unique<MidiFilterProcessor>();
    if (kind == "switchin" || kind == "switchout")
        return std::make_unique<SwitchProcessor> (kind == "switchin");
    return nullptr;
}

NodeID Engine::addProcessor (std::unique_ptr<RigProcessor> p, Point<int> position, NodeID wanted)
{
    if (p == nullptr)
        return {};

    const auto id = wanted == NodeID() ? NodeID (nextId++) : wanted;
    nextId = juce::jmax (nextId, id.uid + 1);

    const Batch batch (*this);
    if (auto node = graph.addNode (std::move (p), id, UK::none))
    {
        setPosition (id, position);
        if (wanted == NodeID())     // otherwise restore() does it
            assignSwitchKeys();
        return id;
    }
    return {};
}

NodeID Engine::add (const String& kind, Point<int> position)
{
    return addProcessor (createBuiltIn (kind), position);
}

NodeID Engine::addNam (const juce::File& file, Point<int> position)
{
    auto p = std::make_unique<NamProcessor>();
    p->load (file);
    return addProcessor (std::move (p), position);
}

NodeID Engine::addCab (const juce::File& file, Point<int> position)
{
    auto p = std::make_unique<CabProcessor>();
    p->load (file);
    return addProcessor (std::move (p), position);
}

NodeID Engine::addPlugin (const juce::PluginDescription& d, Point<int> position)
{
    String error;
    auto instance = catalog.create (d, sampleRate, error);
    return addProcessor (std::make_unique<PluginProcessor> (d, std::move (instance), error), position);
}

void Engine::remove (NodeID id, bool joinNeighbours)
{
    if (get (id) == nullptr)
        return;

    const Batch batch (*this);
    for (auto pedal : getPedals (id))
        remove (pedal, false);
    if (onRemove)
        onRemove (id);
    if (auto* recorder = dynamic_cast<RecorderProcessor*> (get (id)))
    {
        recorder->stop();       // the graph may keep the block for a while
        takes.erase (id.uid);
        if (const auto take = recorder->unsavedTake(); take.file != juce::File())
            takes[id.uid] = take;
    }
    if (auto* looper = dynamic_cast<LooperProcessor*> (get (id)); looper != nullptr && looper->hasLoops())
    {
        loops[id.uid] = looper->getLoops();
        unsettled.insert (id.uid);
    }
    boards.erase (id.uid);
    for (auto& [uid, pedals] : boards)
        std::erase (pedals, id);

    std::vector<Cable> into, outOf;
    for (auto& c : cables)
    {
        if (c.dst == id)  into.push_back (c);
        if (c.src == id)  outOf.push_back (c);
    }

    // Without the switch, only the path that was chosen should go on playing.
    if (auto* s = dynamic_cast<SwitchProcessor*> (get (id)))
        std::erase_if (s->choosesInput ? into : outOf, [s] (auto& c)
                       { return (s->choosesInput ? c.dstPort : c.srcPort) != s->position(); });

    std::erase_if (cables, [id] (auto& c) { return c.src == id || c.dst == id; });
    graph.removeNode (id, UK::none);

    if (joinNeighbours)
        for (auto& a : into)
            for (auto& b : outOf)
                connect ({ a.src, a.srcPort, b.dst, b.dstPort });
    assignSwitchKeys();     // another switch may have been waiting for these keys
}

bool Engine::reload (NodeID id)
{
    auto* p = dynamic_cast<PluginProcessor*> (get (id));
    if (p == nullptr || p->getInstance() != nullptr)
        return false;

    ValueTree state (ids::node);
    p->writeState (state, true);

    String error;
    auto instance = catalog.create (p->description, sampleRate, error);
    const bool ok = instance != nullptr;
    auto next = std::make_unique<PluginProcessor> (p->description, std::move (instance), error);
    next->readState (state);

    const Batch batch (*this);
    const auto position = getPosition (id);
    const auto collapsed = isCollapsed (id);
    const auto kept = cables;
    const auto keptBoards = boards;
    remove (id, false);
    graph.rebuild();        // it doesn't look at the blocks themselves, and would go on playing the old one under the same number
    addProcessor (std::move (next), position, id);
    setCollapsed (id, collapsed);
    boards = keptBoards;
    syncBoards();
    for (auto& c : kept)
        connect (c);
    return ok;
}

std::vector<NodeID> Engine::getNodes() const
{
    std::vector<NodeID> result;
    for (auto* n : graph.getNodes())
        if (n->nodeID != deviceIn && n->nodeID != deviceOut)
            result.push_back (n->nodeID);
    return result;
}

RigProcessor* Engine::get (NodeID id) const
{
    auto* node = graph.getNodeForId (id);
    return node != nullptr ? dynamic_cast<RigProcessor*> (node->getProcessor()) : nullptr;
}

Point<int> Engine::getPosition (NodeID id) const
{
    if (auto* n = graph.getNodeForId (id))
        return { (int) n->properties[posX], (int) n->properties[posY] };
    return {};
}

bool Engine::isCollapsed (NodeID id) const
{
    const auto* n = graph.getNodeForId (id);
    return n != nullptr && (bool) n->properties[ids::collapsed];
}

void Engine::setCollapsed (NodeID id, bool shouldBe)
{
    if (auto* n = graph.getNodeForId (id))
        n->properties.set (ids::collapsed, shouldBe && get (id)->kind != "node");      // that one can't be smaller
}

// Without M, which mutes.
static const juce::StringArray keyGroups { "1234", "5678", "ABCD", "EFGH", "IJKL", "NOPQ", "RSTU", "VWXY" };

String Engine::switchKeys (NodeID id) const
{
    const auto* n = graph.getNodeForId (id);
    return n != nullptr ? keyGroups[(int) n->properties[ids::keys] - 1] : String();
}

/** Gives the first free keys to switches without any (or with those of another switch). */
void Engine::assignSwitchKeys()
{
    std::set<int> used;
    std::vector<juce::AudioProcessorGraph::Node*> without;
    for (auto* n : graph.getNodes())
        if (dynamic_cast<SwitchProcessor*> (n->getProcessor()) != nullptr)
            if (const int group = n->properties[ids::keys]; group < 1 || group > keyGroups.size() || ! used.insert (group).second)
                without.push_back (n);

    for (auto* n : without)
    {
        int group = 1;
        while (used.count (group) > 0)
            ++group;
        used.insert (group);
        n->properties.set (ids::keys, group <= keyGroups.size() ? group : 0);
    }
}

bool Engine::isVertical (NodeID id) const
{
    const auto* n = graph.getNodeForId (id);
    return n != nullptr && (bool) n->properties[ids::vertical];
}

void Engine::setVertical (NodeID id, bool shouldBe)
{
    if (auto* n = graph.getNodeForId (id))
        n->properties.set (ids::vertical, shouldBe);
}

void Engine::setPosition (NodeID id, Point<int> p)
{
    if (auto* n = graph.getNodeForId (id))
    {
        n->properties.set (posX, juce::jlimit (-farthest, farthest, p.x));
        n->properties.set (posY, juce::jlimit (-farthest, farthest, p.y));
    }
}

//==============================================================================
Engine::Graph::Connection Engine::half (const Cable& c, int side)
{
    return { { c.src, c.srcPort * 2 + side }, { c.dst, c.dstPort * 2 + side } };
}

bool Engine::canConnect (const Cable& c) const
{
    const auto *a = get (c.src), *b = get (c.dst);
    return a != nullptr && b != nullptr && a != b
        && juce::isPositiveAndBelow (c.srcPort, a->numOutPorts)
        && juce::isPositiveAndBelow (c.dstPort, b->numInPorts)
        && a->isMidi (false, c.srcPort) == b->isMidi (true, c.dstPort)
        && boardOf (c.src) == NodeID() && boardOf (c.dst) == NodeID()
        && std::find (cables.begin(), cables.end(), c) == cables.end()
        && ! leadsTo (c.dst, c.src);                // no feedback loops
}

bool Engine::leadsTo (NodeID from, NodeID to) const
{
    std::vector<NodeID> open { from }, seen;
    while (! open.empty())
    {
        const auto id = open.back();
        open.pop_back();
        if (id == to)
            return true;
        if (std::find (seen.begin(), seen.end(), id) != seen.end())
            continue;
        seen.push_back (id);
        for (auto& c : cables)
            if (c.src == id)
                open.push_back (c.dst);
    }
    return false;
}

//==============================================================================
bool Engine::canBePedal (const RigProcessor& p)
{
    return p.numInPorts == 1 && p.numOutPorts == 1 && ! p.midiIn && ! p.midiOut && p.kind != "board" && p.kind != "recorder" && p.kind != "spectrum" && p.kind != "node";
}

std::vector<NodeID> Engine::getPedals (NodeID board) const
{
    const auto it = boards.find (board.uid);
    return it != boards.end() ? it->second : std::vector<NodeID>();
}

NodeID Engine::boardOf (NodeID id) const
{
    for (auto& [uid, pedals] : boards)
        if (std::find (pedals.begin(), pedals.end(), id) != pedals.end())
            return NodeID (uid);
    return {};
}

int Engine::pedalIndex (NodeID id) const
{
    const auto pedals = getPedals (boardOf (id));
    return (int) (std::find (pedals.begin(), pedals.end(), id) - pedals.begin());
}

NodeID Engine::addPedal (std::unique_ptr<RigProcessor> p, NodeID board, int index)
{
    if (p == nullptr || ! canBePedal (*p) || dynamic_cast<BoardProcessor*> (get (board)) == nullptr)
        return {};

    const Batch batch (*this);
    const auto id = addProcessor (std::move (p), {});
    if (id != NodeID())
    {
        auto& pedals = boards[board.uid];
        pedals.insert (pedals.begin() + juce::jlimit (0, (int) pedals.size(), index), id);
        syncBoards();
    }
    return id;
}

void Engine::movePedal (NodeID id, int newIndex)
{
    const auto board = boardOf (id);
    if (board == NodeID())
        return;

    const auto old = pedalIndex (id);
    auto& pedals = boards[board.uid];
    newIndex = juce::jlimit (0, (int) pedals.size() - 1, newIndex);
    if (newIndex == old)
        return;

    const Batch batch (*this);
    pedals.erase (pedals.begin() + old);
    pedals.insert (pedals.begin() + newIndex, id);
}

void Engine::syncBoards()
{
    for (auto id : getNodes())
    {
        const auto* board = get (boardOf (id));
        get (id)->groupBypassed = board != nullptr && board->bypassed;
    }
}

bool Engine::connect (const Cable& c)
{
    if (! canConnect (c))
        return false;

    const Batch batch (*this);      // makes the connection at its end, in updateRouting()
    cables.push_back (c);
    return true;
}

void Engine::disconnect (const Cable& c)
{
    const auto it = std::find (cables.begin(), cables.end(), c);
    if (it == cables.end())
        return;

    const Batch batch (*this);
    cables.erase (it);
}

bool Engine::isMidi (const Cable& c) const
{
    const auto* p = get (c.src);
    return p != nullptr && p->isMidi (false, c.srcPort);
}

bool Engine::canInsert (const Cable& c, NodeID id) const
{
    const auto* p = get (id);
    return p != nullptr && p->numInPorts > 0 && p->numOutPorts > 0 && p->isMidi (true, 0) == isMidi (c) && p->isMidi (false, 0) == isMidi (c);
}

void Engine::insertInto (const Cable& cable, NodeID id)
{
    const auto c = cable;
    if (! canInsert (c, id))
        return;

    const Batch batch (*this);
    disconnect (c);
    const bool in = connect ({ c.src, c.srcPort, id, 0 });
    const bool out = connect ({ id, 0, c.dst, c.dstPort });
    if (! (in && out))
        connect (c);
}

void Engine::routingChanged()
{
    const Batch batch (*this);
}

/** Makes the connections of the graph: cables, the insides of pedalboards, and the
    channels of the audio devices. */
void Engine::updateRouting()
{
    std::vector<Graph::Connection> wanted, midiWanted;
    const auto join = [&] (const Cable& c)
    {
        if (isMidi (c))
        {
            midiWanted.push_back ({ { c.src, Graph::midiChannelIndex }, { c.dst, Graph::midiChannelIndex } });
            wanted.push_back (midiWanted.back());
            return;
        }
        for (int side = 0; side < 2; ++side)
            wanted.push_back (half (c, side));
    };

    for (auto& [uid, pedals] : boards)
    {
        auto previous = NodeID (uid);
        for (auto id : pedals)
        {
            join ({ previous, 0, id, 0 });
            previous = id;
        }
    }
    for (auto c : cables)
    {
        if (const auto pedals = getPedals (c.src); ! pedals.empty())
            c.src = pedals.back();      // what leaves a board comes from its last pedal
        join (c);
    }

    for (auto id : getNodes())
    {
        auto* p = get (id);

        if (auto* in = dynamic_cast<InputProcessor*> (p))
        {
            if (juce::isPositiveAndBelow (in->left, mainIns))   wanted.push_back ({ { deviceIn, in->left },  { id, 0 } });
            if (juce::isPositiveAndBelow (in->right, mainIns))  wanted.push_back ({ { deviceIn, in->right }, { id, 1 } });
        }
        else if (auto* out = dynamic_cast<OutputProcessor*> (p))
        {
            const auto [first, count] = channelsOf (*out);
            if (juce::isPositiveAndBelow (out->left, count))    wanted.push_back ({ { id, 0 }, { deviceOut, first + out->left } });
            if (juce::isPositiveAndBelow (out->right, count))   wanted.push_back ({ { id, 1 }, { deviceOut, first + out->right } });
        }
    }

    for (auto& c : std::exchange (midiCables, midiWanted))
        if (std::find (midiWanted.begin(), midiWanted.end(), c) == midiWanted.end())
            cutOff.insert (c.destination.nodeID.uid);

    for (auto id : getNodes())
        if (auto* looper = dynamic_cast<LooperProcessor*> (get (id)))
        {
            int ins = 0, outs = 0;
            for (auto& c : cables)
            {
                ins |= c.dst == id ? 1 << c.dstPort : 0;
                outs |= c.src == id ? 1 << c.srcPort : 0;
            }
            looper->setConnected (ins, outs);
        }

    for (auto& c : graph.getConnections())
        if (std::find (wanted.begin(), wanted.end(), c) == wanted.end())
            graph.removeConnection (c, UK::none);

    for (auto& c : wanted)
        graph.addConnection (c, UK::none);      // does nothing if it exists already
    routePlayer();
}

std::pair<int, int> Engine::channelsOf (const OutputProcessor& out) const
{
    if (out.device.isEmpty() || out.device == mainOutput)
        return { 0, mainOuts };
    auto first = mainOuts;
    for (auto& b : buses)
    {
        if (b.device == out.device)
            return { first, b.channels };
        first += b.channels;
    }
    return { 0, 0 };
}

bool Engine::routePlayer()
{
    const auto* out = dynamic_cast<const OutputProcessor*> (get (playerOutput));
    if (out == nullptr || out->bypassed)
        return false;
    const auto [first, count] = channelsOf (*out);
    const auto left = juce::isPositiveAndBelow (out->left, count) ? first + out->left : -1;
    const auto right = juce::isPositiveAndBelow (out->right, count) ? first + out->right : -1;
    player.setOutput (left, right, juce::Decibels::decibelsToGain (out->param ("level")->get(), out->param ("level")->min),
                      out->param ("mono")->on());
    return left >= 0 || right >= 0;
}

//==============================================================================
ValueTree Engine::snapshot (const std::function<bool (NodeID)>& heavy) const
{
    ValueTree rig (ids::rig);
    rig.setProperty (ids::version, 6, nullptr);      // 2: boards have a large switch for each pedal; 3: ports are in the middle; 4: recorders have a list; 5: small switches have buttons; 6: loopers can count bars before they record
    rig.setProperty (ids::bpm, bpm.load(), nullptr);

    for (auto id : getNodes())
    {
        ValueTree t (ids::node);
        const auto p = getPosition (id);
        t.setProperty (ids::id, (int) id.uid, nullptr);
        t.setProperty (ids::x, p.x, nullptr);
        t.setProperty (ids::y, p.y, nullptr);
        if (isCollapsed (id))
            t.setProperty (ids::collapsed, true, nullptr);
        if (isVertical (id))
            t.setProperty (ids::vertical, true, nullptr);
        if (const int group = graph.getNodeForId (id)->properties[ids::keys]; group > 0)
            t.setProperty (ids::keys, group, nullptr);
        if (const auto board = boardOf (id); board != NodeID())
        {
            t.setProperty (ids::board, (int) board.uid, nullptr);
            t.setProperty (ids::slot, pedalIndex (id), nullptr);
        }
        get (id)->writeState (t, heavy (id));
        rig.addChild (t, -1, nullptr);
    }

    for (auto& c : cables)
        rig.addChild ({ ids::cable, { { ids::src, (int) c.src.uid }, { ids::srcPort, c.srcPort },
                                      { ids::dst, (int) c.dst.uid }, { ids::dstPort, c.dstPort } } }, -1, nullptr);
    return rig;
}

std::unique_ptr<RigProcessor> Engine::create (const ValueTree& t, bool withPlugins)
{
    const auto kind = t[ids::kind].toString();
    std::unique_ptr<RigProcessor> p;

    if (kind == "plugin" || kind == "instrument")
    {
        juce::PluginDescription d;
        if (auto xml = t.getChildWithName ("PLUGIN").createXml())
            d.loadFromXml (*xml);
        String error = "Not loaded";
        auto instance = withPlugins ? catalog.create (d, sampleRate, error) : nullptr;
        p = std::make_unique<PluginProcessor> (d, std::move (instance), error);
    }
    else
    {
        p = createBuiltIn (kind);
    }

    if (p != nullptr)
        p->readState (t);
    return p;
}

ValueTree Engine::copy (NodeID id)
{
    ValueTree result (ids::rig);
    const auto all = snapshot ([=, this] (NodeID n) { return n == id || boardOf (n) == id; });
    const auto add = [&] (NodeID n) { result.addChild (all.getChildWithProperty (ids::id, (int) n.uid).createCopy(), -1, nullptr); };
    if (get (id) != nullptr)
    {
        add (id);
        for (auto pedal : getPedals (id))
            add (pedal);
    }
    return result;
}

bool Engine::isCollapsed (const ValueTree& copied) { return copied.getChild (0)[ids::collapsed]; }

NodeID Engine::paste (const ValueTree& copied, Point<int> at)
{
    std::vector<std::unique_ptr<RigProcessor>> blocks;      // plugins may take a while to load: keep playing until they are here
    for (const auto& t : copied)
        blocks.push_back (create (t, true));
    if (blocks.empty() || blocks[0] == nullptr)
        return {};

    const Batch batch (*this);
    const auto id = addProcessor (std::move (blocks[0]), at);
    setCollapsed (id, copied.getChild (0)[ids::collapsed]);
    setVertical (id, copied.getChild (0)[ids::vertical]);
    for (size_t i = 1; i < blocks.size(); ++i)
        if (const auto pedal = addPedal (std::move (blocks[i]), id, (int) i - 1); pedal != NodeID())
            setCollapsed (pedal, copied.getChild ((int) i)[ids::collapsed]);
    syncBoards();
    freeMidiKeys (id);
    return id;
}

/** A pedal that already controls another looper keeps doing only that. */
void Engine::freeMidiKeys (NodeID id)
{
    auto* looper = dynamic_cast<LooperProcessor*> (get (id));
    if (looper == nullptr)
        return;
    std::set<int> used;
    for (auto other : getNodes())
        if (auto* l = dynamic_cast<LooperProcessor*> (get (other)); l != nullptr && l != looper)
            for (int i = 0; i < LooperProcessor::numActions; ++i)
                used.insert (l->keyFor (i));
    for (int i = 0; i < LooperProcessor::numActions; ++i)
        if (used.count (looper->keyFor (i)) > 0)
            looper->setKey (i, -1);
}

/** Makes the graph equal to the tree. Blocks with a known id are kept and only
    updated, so undoing one change doesn't reload every plugin. */
void Engine::restore (ValueTree rig, bool withPlugins)
{
    const Batch batch (*this);
    if (rig.hasProperty (ids::bpm))
        bpm = juce::jlimit (20.0, 400.0, (double) rig[ids::bpm]);

    std::map<juce::uint32, ValueTree> wanted;
    for (const auto& t : rig)
        if (t.hasType (ids::node))
            wanted[(juce::uint32) (int) t[ids::id]] = t;

    for (auto id : getNodes())
        if (wanted.count (id.uid) == 0)
            remove (id, false);

    for (auto& [uid, t] : wanted)
    {
        const NodeID id (uid);
        const Point<int> position ((int) t[ids::x], (int) t[ids::y]);

        if (auto* existing = get (id))
        {
            existing->readState (t);
            setPosition (id, position);
        }
        else
        {
            addProcessor (create (t, withPlugins), position, id);
            if (const auto take = takes.find (uid); take != takes.end())
                if (auto* recorder = dynamic_cast<RecorderProcessor*> (get (id)))
                    recorder->setTake (take->second);
            if (const auto kept = loops.find (uid); kept != loops.end())
            {
                settleLoops();
                if (auto* looper = dynamic_cast<LooperProcessor*> (get (id)))
                    looper->setLoops (kept->second);
                loops.erase (kept);
            }
        }
        setCollapsed (id, t[ids::collapsed]);
        setVertical (id, t[ids::vertical]);
        if (auto* n = graph.getNodeForId (id))
            n->properties.set (ids::keys, (int) t[ids::keys]);
    }
    assignSwitchKeys();

    // Put the pedals on their boards, in order.
    std::map<juce::uint32, std::multimap<int, NodeID>> order;
    for (auto& [uid, t] : wanted)
        if (t.hasProperty (ids::board))
        {
            const NodeID board ((juce::uint32) (int) t[ids::board]);
            if (auto* p = get (NodeID (uid)); p != nullptr && canBePedal (*p) && dynamic_cast<BoardProcessor*> (get (board)) != nullptr)
                order[board.uid].insert ({ (int) t[ids::slot], NodeID (uid) });
        }
    boards.clear();
    for (auto& [uid, pedals] : order)
        for (auto& [slot, id] : pedals)
            boards[uid].push_back (id);
    syncBoards();

    std::vector<Cable> wantedCables;
    for (const auto& t : rig)
        if (t.hasType (ids::cable))
            wantedCables.push_back ({ NodeID ((juce::uint32) (int) t[ids::src]), t[ids::srcPort],
                                      NodeID ((juce::uint32) (int) t[ids::dst]), t[ids::dstPort] });

    for (auto& c : std::vector<Cable> (cables))
        if (std::find (wantedCables.begin(), wantedCables.end(), c) == wantedCables.end())
            disconnect (c);
    for (auto& c : wantedCables)
        connect (c);
}

ValueTree Engine::save()
{
    return snapshot ([] (NodeID) { return true; });
}

bool Engine::load (const ValueTree& source, bool withPlugins, const String& newDocument)
{
    if (! source.hasType (ids::rig))
        return false;

    // New ids, so that nothing is mistaken for a block of the current rig.
    auto rig = source.createCopy();
    std::map<int, int> renumbered;

    for (auto t : rig)
    {
        if (! t.hasType (ids::node))
            continue;

        const auto id = (int) nextId++;
        renumbered[(int) t[ids::id]] = id;
        t.setProperty (ids::id, id, nullptr);

        if (const auto path = t[ids::file].toString(); locateFile && juce::File::isAbsolutePath (path))
            if (const juce::File f (path); ! f.existsAsFile())
                if (const auto found = locateFile (f); found.existsAsFile())
                    t.setProperty (ids::file, found.getFullPathName(), nullptr);
    }

    for (auto t : rig)
        if (t.hasProperty (ids::board))
        {
            const auto it = renumbered.find ((int) t[ids::board]);
            t.setProperty (ids::board, it != renumbered.end() ? it->second : 0, nullptr);
        }

    for (auto t : rig)
        if (t.hasType (ids::cable))
            for (auto& end : { ids::src, ids::dst })
            {
                const auto it = renumbered.find ((int) t[end]);
                t.setProperty (end, it != renumbered.end() ? it->second : 0, nullptr);
            }

    // Replacing the rig can be undone, so remember everything about the old one.
    auto before = snapshot ([] (NodeID) { return true; });
    before.setProperty (documentTag, document, nullptr);
    undoStack.push_back (before);
    redoStack.clear();
    document = newDocument;
    restore (rig, withPlugins);
    return true;
}

void Engine::clear()
{
    load (ValueTree (ids::rig));
}

//==============================================================================
void Engine::beginEdit (NodeID aboutToBeRemoved)
{
    undoStack.push_back (snapshot ([=, this] (NodeID id)
    {
        return aboutToBeRemoved != NodeID() && (id == aboutToBeRemoved || boardOf (id) == aboutToBeRemoved);
    }));
    if (undoStack.size() > maxUndo)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
    forgetLoops();
}

/** Loops of removed blocks, once the audio thread has nothing to do with them any more. */
void Engine::settleLoops()
{
    if (unsettled.empty())
        return;
    // Inside a batch the graph still has them, so the audio thread has to wait: it is silent then anyway.
    const juce::ScopedLock sl (processLock);
    for (auto uid : unsettled)
        if (const auto l = loops.find (uid); l != loops.end())
            LooperProcessor::settle (*l->second);
    unsettled.clear();
}

/** Loops take much memory: those that no undo can bring back must go. */
void Engine::forgetLoops()
{
    settleLoops();
    std::erase_if (loops, [this] (auto& item)
    {
        if (LooperProcessor::hasUnsaved (*item.second))
            return false;           // asked about when the program ends
        for (auto* stack : { &undoStack, &redoStack })
            for (auto& rig : *stack)
                if (rig.getChildWithProperty (ids::id, (int) item.first).isValid())
                    return false;
        return true;
    });
}

std::vector<std::shared_ptr<LooperProcessor::Loops>> Engine::unsavedLoops()
{
    std::vector<std::shared_ptr<LooperProcessor::Loops>> result;
    settleLoops();
    for (auto& [id, l] : loops)
        if (LooperProcessor::hasUnsaved (*l))
            result.push_back (l);
    return result;
}

static bool containsNode (const ValueTree& rig, NodeID id)
{
    return rig.getChildWithProperty (ids::id, (int) id.uid).isValid();
}

void Engine::step (std::vector<ValueTree>& from, std::vector<ValueTree>& to)
{
    if (from.empty())
        return;

    const auto target = from.back();
    from.pop_back();
    auto current = snapshot ([&] (NodeID id) { return ! containsNode (target, id); });

    if (target.hasProperty (documentTag))
    {
        current.setProperty (documentTag, document, nullptr);
        document = target[documentTag].toString();
    }

    to.push_back (current);
    restore (target, true);
}

void Engine::undo() { step (undoStack, redoStack); }
void Engine::redo() { step (redoStack, undoStack); }

bool Engine::tick()
{
    bool refresh = false, latency = false;
    syncBoards();
    for (auto id : getNodes())
    {
        auto* p = get (id);
        refresh = p->tick() || refresh;
        latency = p->latencyChanged.exchange (false) || latency;
    }

    if (latency)
    {
        // Realigning parallel paths empties their delay lines: stay silent until they are
        // full again. In a simple chain there are none, and the change is inaudible.
        bool parallel = false;
        for (auto& a : cables)
            for (auto& b : cables)
                parallel = parallel || (a.dst == b.dst && ! (a == b));

        if (parallel)
            fadeOut();
        graph.rebuild();
        if (parallel)
            fadeIn (juce::jmin (graph.getLatencySamples(), (int) sampleRate / 2));
    }
    return refresh;
}
