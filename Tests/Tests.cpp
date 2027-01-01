// Offline tests for everything below the user interface.
// Usage: NamRigTests <suite>...   (no argument: all suites)

#include "MidiInputs.h"
#include "Engine.h"
#include "Library.h"
#include "Recorder.h"
#include "Player.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <thread>

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"

using juce::File;
using juce::String;

static int failures = 0;

static void check (bool ok, const String& what)
{
    std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    failures += ok ? 0 : 1;
}

static void near (double a, double b, double tolerance, const String& what)
{
    check (std::abs (a - b) <= tolerance, what + " (" + String (a, 6) + " vs " + String (b, 6) + ")");
}

static File model (const char* name) { return File (NAM_EXAMPLE_MODELS).getChildFile (name); }

using Audio = juce::AudioBuffer<float>;

static Audio sine (int channels, int n, double rate, double hz = 220, float gain = 0.2f)
{
    Audio b (channels, n);
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < n; ++i)
            b.setSample (c, i, gain * (float) std::sin (juce::MathConstants<double>::twoPi * hz * (c + 1) * i / rate));
    return b;
}

static Audio run (Engine& e, const Audio& in, int outs, int block)
{
    Audio out (outs, in.getNumSamples());
    out.clear();
    for (int at = 0; at < in.getNumSamples(); at += block)
    {
        const auto n = juce::jmin (block, in.getNumSamples() - at);
        std::vector<const float*> i;
        std::vector<float*> o;
        for (int c = 0; c < in.getNumChannels(); ++c)  i.push_back (in.getReadPointer (c, at));
        for (int c = 0; c < outs; ++c)                 o.push_back (out.getWritePointer (c, at));
        e.process (i.data(), in.getNumChannels(), o.data(), outs, n);
    }
    return out;
}

static bool settle (Engine& e)
{
    for (int i = 0; i < 1000; ++i)
    {
        e.tick();
        bool busy = false;
        for (auto id : e.getNodes())
            if (auto* p = dynamic_cast<NamProcessor*> (e.get (id)))
                busy = busy || p->isLoading();
        if (! busy)
            return true;
        juce::Thread::sleep (5);
    }
    return false;
}

static float level (const Audio& b, int channel, int from) { return b.getRMSLevel (channel, from, b.getNumSamples() - from); }

static double worst (const Audio& a, int ca, const Audio& b, int cb, int from, int shift = 0)
{
    double d = 0;
    for (int i = from; i < a.getNumSamples(); ++i)
        d = juce::jmax (d, (double) std::abs (a.getSample (ca, i) - b.getSample (cb, i - shift)));
    return d;
}

static void set (Engine& e, NodeID id, const char* name, float v) { e.get (id)->param (name)->value = v; }

//==============================================================================
static void testNam()
{
    PluginCatalog catalog;

    for (auto* name : { "wavenet_a1_standard.nam", "A2.nam", "slimmable_container.nam", "slimmable_wavenet.nam", "lstm.nam" })
    {
        Engine e (catalog);
        e.prepare (48000, 256, 2, 2);
        const auto in = e.add ("input", {}), amp = e.addNam (model (name), {}), out = e.add ("output", {});
        set (e, amp, "normalise", 0);
        set (e, amp, "output", -40);        // untrained examples can be loud: keep clear of the limiter
        e.connect ({ in, 0, amp, 0 });
        e.connect ({ amp, 0, out, 0 });
        settle (e);
        auto* p = dynamic_cast<NamProcessor*> (e.get (amp));
        check (p->hasModel(), String (name) + " loads " + p->errorText());

        run (e, Audio (sine (2, 24000, 48000, 220, 0.0f)), 2, 256);     // let the fade-in finish
        const auto source = sine (2, 24000, 48000, 220, 0.05f);
        const auto result = run (e, source, 2, 256);

        // The same model, run directly.
        auto dsp = nam::get_dsp (std::filesystem::path (model (name).getFullPathName().toStdString()));
        dsp->ResetAndPrewarm (48000, 256);
        Audio expected (1, 24000), silence (1, 24000);
        silence.clear();
        double x1 = 0, y1 = 0;
        const auto r = std::exp (-juce::MathConstants<double>::twoPi * 5.0 / 48000);
        for (int pass = 0; pass < 2; ++pass)
            for (int at = 0; at < 24000; at += 256)
            {
                auto* i = const_cast<float*> ((pass == 0 ? silence : source).getReadPointer (0, at));
                auto* o = expected.getWritePointer (0, at);
                const auto n = juce::jmin (256, 24000 - at);
                dsp->process (&i, &o, n);
                for (int k = 0; k < n; ++k)
                {
                    const double x = o[k];
                    y1 = x - x1 + r * y1;
                    x1 = x;
                    o[k] = 0.01f * (float) y1;
                }
            }

        check (level (result, 0, 4000) > 1e-8f, String (name) + " makes sound, peak " + String (result.getMagnitude (0, 4000, 20000), 8));
        near (worst (result, 0, expected, 0, 4000) / juce::jmax (1e-9f, expected.getMagnitude (0, 4000, 20000)), 0, 0.01,
              String (name) + " equals the reference");
        near (worst (result, 1, result, 0, 0), 0, 1e-6, "mono capture feeds both sides");
    }

    // Running at other device rates and odd block sizes.
    for (auto [rate, block] : { std::pair { 44100.0, 128 }, std::pair { 96000.0, 333 }, std::pair { 48000.0, 3000 }, std::pair { 192000.0, 64 } })
    {
        Engine e (catalog);
        e.prepare (rate, block, 2, 2);
        const auto in = e.add ("input", {}), amp = e.addNam (model ("wavenet_a1_standard.nam"), {}), out = e.add ("output", {});
        e.connect ({ in, 0, amp, 0 });
        e.connect ({ amp, 0, out, 0 });
        settle (e);
        const auto n = (int) rate / 2;
        const auto result = run (e, sine (2, n, rate, 220, 0.05f), 2, block);
        check (level (result, 0, n / 2) > 1e-4f, "runs at " + String (rate) + " Hz, block " + String (block));
        check ((e.getLatencySamples() > 0) == (rate != 48000.0), "reports latency " + String (e.getLatencySamples()));
    }

    // Bad files must be reported, not crash.
    {
        Engine e (catalog);
        e.prepare (48000, 128, 1, 2);
        const juce::TemporaryFile bad (".nam");
        for (auto* text : { "", "not json", "{}", "{\"version\":\"0.5.4\",\"architecture\":\"WaveNet\",\"config\":{},\"weights\":[1,2]}",
                            "{\"version\":\"9.0.0\",\"architecture\":\"Nope\",\"config\":{},\"weights\":[]}" })
        {
            bad.getFile().replaceWithText (text);
            const auto id = e.addNam (bad.getFile(), {});
            settle (e);
            check (e.get (id)->errorText().isNotEmpty(), "rejects bad file: " + e.get (id)->errorText().substring (0, 60));
        }
        const auto id = e.addNam (File ("/nowhere/x.nam"), {});
        settle (e);
        check (e.get (id)->errorText() == "File not found", "reports a missing file");
    }

    // Switching captures while playing must not produce a jump.
    {
        Engine e (catalog);
        e.prepare (48000, 128, 1, 2);
        const auto in = e.add ("input", {}), amp = e.addNam (model ("wavenet_a1_standard.nam"), {}), out = e.add ("output", {});
        e.connect ({ in, 0, amp, 0 });
        e.connect ({ amp, 0, out, 0 });
        settle (e);
        run (e, sine (1, 9600, 48000, 110, 0.05f), 2, 128);
        dynamic_cast<NamProcessor*> (e.get (amp))->load (model ("A2.nam"));
        settle (e);
        set (e, amp, "stereo", 1);
        run (e, sine (1, 9600, 48000, 110, 0.05f), 2, 128);
        settle (e);
        const auto after = run (e, sine (1, 9600, 48000, 110, 0.05f), 2, 128);
        check (level (after, 1, 4800) > 1e-5f, "stereo mode plays on both sides");
    }
}

//==============================================================================
/** Remembers what it was prepared for. */
struct Probe final : RigProcessor
{
    explicit Probe (bool& g) : RigProcessor ("probe", "Probe", 1, 1, Bypass::none), gone (g) {}
    ~Probe() override { gone = true; }
    void prepare (double, int) override {}
    void render (Audio&) override {}
    bool& gone;
};

static void testRouting()
{
    PluginCatalog catalog;
    constexpr int n = 24000, from = 6000;

    {
        // What the audio thread played last may contain blocks that are gone by now. They are not prepared any more
        // when the block size changes, so none of it may be played after that, whenever the next callback comes.
        bool gone = false;
        Engine e (catalog);
        e.prepare (48000, 128, 2, 2);
        const auto pedal = e.addPedal (std::make_unique<Probe> (gone), e.add ("board", {}), -1);
        Audio a (2, 128), b (2, 128);
        a.clear();
        e.process (a.getArrayOfReadPointers(), 2, b.getArrayOfWritePointers(), 2, 128);
        e.remove (pedal, false);
        check (! gone, "the audio thread may still play a block that was removed");
        e.prepare (48000, 64, 2, 2);
        e.prepare (48000, 128, 2, 2);
        check (gone, "but not after the block size has changed");
    }

    {
        Engine e (catalog);
        e.prepare (48000, 128, 4, 6);
        const auto in = e.add ("input", {}), out = e.add ("output", {}), out2 = e.add ("output", {});
        auto* i = dynamic_cast<InputProcessor*> (e.get (in));
        auto* o = dynamic_cast<OutputProcessor*> (e.get (out));
        auto* o2 = dynamic_cast<OutputProcessor*> (e.get (out2));
        i->left = 1;  i->right = 2;
        o->left = 3;  o->right = 5;
        o2->left = 0; o2->right = -1;       // only the left channel
        e.routingChanged();
        check (e.connect ({ in, 0, out, 0 }), "connects");
        check (e.connect ({ in, 0, out2, 0 }), "one output can feed several blocks");
        check (! e.connect ({ in, 0, out, 0 }), "refuses a duplicate cable");

        const auto s = sine (4, n, 48000);
        const auto r = run (e, s, 6, 128);
        near (worst (r, 3, s, 1, from), 0, 1e-5, "input 2 -> output 4");
        near (worst (r, 5, s, 2, from), 0, 1e-5, "input 3 -> output 6");
        near (worst (r, 0, s, 1, from), 0, 1e-5, "left channel only");
        check (r.getMagnitude (1, 0, n) + r.getMagnitude (2, 0, n) + r.getMagnitude (4, 0, n) <= 0, "other channels are silent");

        o->left = 40; o->right = 0;
        i->left = i->right = 9;
        e.routingChanged();
        check (run (e, s, 6, 128).getMagnitude (0, from, n - from) <= 0, "channels that don't exist are ignored");
    }
    {
        Engine e (catalog);
        e.prepare (48000, 256, 2, 2);
        const auto in = e.add ("input", {}), split = e.add ("split", {}), mix = e.add ("mix2", {}), out = e.add ("output", {});
        dynamic_cast<InputProcessor*> (e.get (in))->right = 1;
        e.routingChanged();
        e.connect ({ in, 0, split, 0 });
        e.connect ({ split, 0, mix, 0 });
        e.connect ({ split, 1, mix, 1 });
        e.connect ({ mix, 0, out, 0 });
        check (! e.connect ({ mix, 0, split, 0 }), "refuses a feedback loop");

        const auto s = sine (2, n, 48000);
        auto r = run (e, s, 2, 256);
        Audio twice (s);
        twice.applyGain (2);
        near (worst (r, 0, twice, 0, from), 0, 1e-4, "split and mix: the sum of two copies");

        set (e, mix, "invert2", 1);
        run (e, s, 2, 256);
        near (level (run (e, s, 2, 256), 0, 0), 0, 1e-5, "an inverted copy cancels");

        set (e, mix, "invert2", 0);
        set (e, split, "mode", 1);
        set (e, mix, "pan1", -1);
        set (e, mix, "pan2", 1);
        run (e, s, 2, 256);
        r = run (e, s, 2, 256);
        near (worst (r, 0, s, 0, from), 0, 1e-4, "left/right split: left");
        near (worst (r, 1, s, 1, from), 0, 1e-4, "left/right split: right");

        set (e, split, "mode", 2);
        set (e, mix, "pan1", 0);
        set (e, mix, "pan2", 0);
        run (e, s, 2, 256);
        near (level (run (e, s, 2, 256), 0, from) / level (s, 0, from), 1, 0.02, "the crossover sums flat");
    }
    {   // The separate left and right inputs of an output.
        Engine e (catalog);
        e.prepare (48000, 128, 3, 2);
        const auto a = e.add ("input", {}), b = e.add ("input", {}), both = e.add ("input", {}), out = e.add ("output", {});
        const auto channel = [&] (NodeID id, int l, int r)
        {
            dynamic_cast<InputProcessor*> (e.get (id))->left = l;
            dynamic_cast<InputProcessor*> (e.get (id))->right = r;
        };
        channel (a, 0, 0);
        channel (b, 1, 1);
        channel (both, 2, 2);
        e.routingChanged();
        check (e.connect ({ a, 0, out, 1 }) && e.connect ({ b, 0, out, 2 }) && ! e.connect ({ a, 0, out, 3 }), "output has L and R ports");
        const auto s = sine (3, n, 48000, 220, 0.1f);
        run (e, s, 2, 128);
        auto r = run (e, s, 2, 128);
        near (worst (r, 0, s, 0, from), 0, 1e-5, "the L port goes only to the left");
        near (worst (r, 1, s, 1, from), 0, 1e-5, "the R port goes only to the right");

        e.disconnect ({ b, 0, out, 2 });
        run (e, s, 2, 128);
        check (run (e, s, 2, 128).getMagnitude (1, from, n - from) <= 0, "without R the right side is silent");

        e.connect ({ both, 0, out, 0 });
        Audio sum (s);
        sum.addFrom (0, 0, s, 2, 0, n);
        run (e, s, 2, 128);
        r = run (e, s, 2, 128);
        near (worst (r, 0, sum, 0, from), 0, 1e-5, "stereo and L are added");
        near (worst (r, 1, s, 2, from), 0, 1e-5, "stereo alone on the right");

        Engine copy (catalog);
        copy.prepare (48000, 128, 3, 2);
        copy.load (e.save());
        run (copy, s, 2, 128);
        near (worst (run (copy, s, 2, 128), 0, sum, 0, from), 0, 1e-5, "saved and loaded");
    }
    {   // Pedalboards.
        Engine e (catalog);
        e.prepare (48000, 128, 1, 2);
        const auto in = e.add ("input", {}), board = e.add ("board", {}), out = e.add ("output", {});
        e.connect ({ in, 0, board, 0 });
        e.connect ({ board, 0, out, 0 });
        const auto s = sine (1, n, 48000, 220, 0.5f);
        run (e, s, 2, 128);
        near (level (run (e, s, 2, 128), 0, from), 0.5 / std::sqrt (2.0), 1e-4, "an empty pedalboard passes the signal");

        // Two amplifiers in a row: the order changes the sound.
        const auto pedal = [&] (const char* file, int index)
        {
            auto p = std::make_unique<NamProcessor>();
            p->load (model (file));
            p->param ("input")->value = 24;     // far from linear, so that the order matters
            p->param ("output")->value = -10;
            return e.addPedal (std::move (p), board, index);
        };
        const auto b = pedal ("lstm.nam", 0), a = pedal ("wavenet.nam", 0);
        settle (e);
        check (e.getPedals (board) == std::vector<NodeID> { a, b } && e.pedalIndex (b) == 1 && e.boardOf (a) == board, "adds pedals before and after");
        run (e, s, 2, 128);
        const auto onBoard = run (e, s, 2, 128);

        check (level (onBoard, 0, from) > 0.01f, "the pedals are loud enough to compare: " + String (level (onBoard, 0, from), 4));

        Engine plain (catalog);     // the same blocks with cables
        plain.prepare (48000, 128, 1, 2);
        const auto i2 = plain.add ("input", {}), a2 = plain.addNam (model ("wavenet.nam"), {}), b2 = plain.addNam (model ("lstm.nam"), {}), o2 = plain.add ("output", {});
        plain.connect ({ i2, 0, a2, 0 });
        plain.connect ({ a2, 0, b2, 0 });
        plain.connect ({ b2, 0, o2, 0 });
        for (auto id : { a2, b2 })
        {
            set (plain, id, "input", 24);
            set (plain, id, "output", -10);
        }
        settle (plain);
        run (plain, s, 2, 128);
        near (worst (onBoard, 0, run (plain, s, 2, 128), 0, from), 0, 1e-4, "sounds like the same blocks with cables");

        check (! e.canConnect ({ in, 0, a, 0 }) && ! e.canConnect ({ a, 0, out, 0 }) && ! e.connect ({ out, 0, board, 0 }), "pedals have no cables");
        check (e.addPedal (Engine::createBuiltIn ("board"), board, 0) == NodeID() && e.addPedal (Engine::createBuiltIn ("split"), board, 0) == NodeID(),
               "only simple effects fit");

        e.beginEdit();
        e.movePedal (a, 1);
        check (e.getPedals (board) == std::vector<NodeID> { b, a }, "moves a pedal");
        run (e, s, 2, 128);
        {
            const auto swapped = run (e, s, 2, 128);
            check (worst (onBoard, 0, swapped, 0, from) > 0.02 * level (onBoard, 0, from), "the order is audible: " + String (worst (onBoard, 0, swapped, 0, from), 6)
                    + ", levels " + String (level (onBoard, 0, from), 6) + " " + String (level (swapped, 0, from), 6));
        }
        e.undo();
        check (e.getPedals (board) == std::vector<NodeID> { a, b }, "undo restores the order");

        e.get (board)->bypassed = true;
        e.syncBoards();
        run (e, s, 2, 128);
        near (worst (run (e, s, 2, 128), 0, s, 0, from, e.getLatencySamples()), 0, 2e-3 /* the limiter may still be releasing */, "switching the board off bypasses all pedals, latency " + String (e.getLatencySamples()));
        e.get (board)->bypassed = false;
        e.syncBoards();

        Engine copy (catalog);
        copy.prepare (48000, 128, 1, 2);
        copy.load (e.save());
        settle (copy);
        run (copy, s, 2, 128);
        near (worst (onBoard, 0, run (copy, s, 2, 128), 0, from), 0, 1e-4, "saved and loaded with its pedals");

        e.beginEdit (a);
        e.remove (a, true);
        check (e.getPedals (board) == std::vector<NodeID> { b } && e.getCables().size() == 2, "removes a pedal");
        e.beginEdit (board);
        e.remove (board, true);
        check (e.getNodes().size() == 2 && e.getCables().size() == 1, "removing the board removes its pedals and joins the cables");
        e.undo();
        e.undo();
        settle (e);
        check (e.getPedals (board) == std::vector<NodeID> { a, b } && e.getCables().size() == 2, "undo brings everything back");
        run (e, s, 2, 128);
        near (worst (onBoard, 0, run (e, s, 2, 128), 0, from), 0, 1e-4, "and it sounds the same");
    }
    {   // Switches: one path at a time, without clicks.
        Engine e (catalog);
        e.prepare (48000, 128, 4, 4);
        const auto a = e.add ("input", {}), b = e.add ("input", {}), si = e.add ("switchin", {}), so = e.add ("switchout", {}),
                   x = e.add ("output", {}), y = e.add ("output", {});
        const auto in = [&] (NodeID id) { return dynamic_cast<InputProcessor*> (e.get (id)); };
        in (a)->right = 1;
        in (b)->left = 2;
        in (b)->right = 3;
        dynamic_cast<OutputProcessor*> (e.get (y))->left = 2;
        dynamic_cast<OutputProcessor*> (e.get (y))->right = 3;
        e.routingChanged();
        for (auto& c : { Cable { a, 0, si, 0 }, Cable { b, 0, si, 3 }, Cable { si, 0, so, 0 }, Cable { so, 0, x, 0 }, Cable { so, 3, y, 0 } })
            check (e.connect (c), "switch cable");

        const auto s = sine (4, n, 48000);
        const auto steepest = [] (const Audio& r)
        {
            float d = 0;
            for (int c = 0; c < r.getNumChannels(); ++c)
                for (int i = 1; i < r.getNumSamples(); ++i)
                    d = juce::jmax (d, std::abs (r.getSample (c, i) - r.getSample (c, i - 1)));
            return d;
        };
        run (e, s, 4, 128);
        for (const auto& [i, o] : { std::pair (0, 0), std::pair (3, 0), std::pair (3, 3), std::pair (0, 3), std::pair (1, 3) })
        {
            set (e, si, "position", (float) i);
            set (e, so, "position", (float) o);
            const auto change = run (e, s, 4, 128), r = run (e, s, 4, 128);
            const int from4 = i == 0 ? 0 : 2, to = o == 0 ? 0 : 2;
            const auto name = "switch " + String (i + 1) + " to " + String (o + 1);
            if (i == 1)
                check (r.getMagnitude (0, n) <= 0, name + ": an unconnected position is silent");
            else
                check (worst (r, to, s, from4, from) < 1e-5 && worst (r, to + 1, s, from4 + 1, from) < 1e-5
                        && r.getMagnitude (2 - to, 0, n) <= 0 && r.getMagnitude (3 - to, 0, n) <= 0, name + ": only that path, unchanged");
            check (steepest (change) < steepest (s) * 1.5f, name + ": no click");
        }

        set (e, si, "position", 3);
        Engine copy (catalog);
        copy.prepare (48000, 128, 4, 4);
        copy.load (e.save());
        int found = 0;
        for (auto id : copy.getNodes())
            if (auto* p = dynamic_cast<SwitchProcessor*> (copy.get (id)); p != nullptr && p->position() == 3)
                ++found;
        check (found == 2, "switch positions are saved");

        e.setPosition (a, { -5000, -70000 });
        check (e.getPosition (a) == juce::Point<int> (-5000, -70000), "blocks can be anywhere");
        e.remove (so, true);
        check (e.getCables().size() == 3 && ! e.canConnect ({ si, 0, y, 0 }) && e.canConnect ({ si, 0, x, 0 }), "removing a switch keeps the chosen path");
    }
    {   // A path with latency next to one without it must stay aligned.
        Engine e (catalog);
        e.prepare (44100, 128, 1, 2);
        const auto in = e.add ("input", {}), amp = e.addNam (model ("wavenet_a1_standard.nam"), {}),
                   mix = e.add ("mix2", {}), out = e.add ("output", {});
        e.connect ({ in, 0, amp, 0 });
        e.connect ({ amp, 0, mix, 0 });
        e.connect ({ in, 0, mix, 1 });
        e.connect ({ mix, 0, out, 0 });
        settle (e);
        e.get (amp)->bypassed = true;
        set (e, mix, "invert2", 1);
        const auto s = sine (1, n, 44100);
        run (e, s, 2, 128);
        check (e.getLatencySamples() > 0, "the resampled model has latency");
        near (level (run (e, s, 2, 128), 0, 0), 0, 1e-5, "parallel paths are aligned");
    }
    {
        Engine e (catalog);
        e.prepare (48000, 128, 1, 2);
        const auto in = e.add ("input", {}), gate = e.add ("gate", {}), cab = e.add ("cab", {}), out = e.add ("output", {});
        e.connect ({ in, 0, gate, 0 });
        e.connect ({ gate, 0, out, 0 });
        e.insertInto ({ gate, 0, out, 0 }, cab);
        check (e.getCables().size() == 3 && ! e.canConnect ({ out, 0, in, 0 }), "a block goes into a cable");
        near (level (run (e, sine (1, n, 48000), 2, 128), 0, from), 0.2 / std::sqrt (2.0), 0.002, "gate open: signal passes");
        near (level (run (e, sine (1, n, 48000, 220, 0.0002f), 2, 128), 0, n - 2000), 0, 1e-6, "gate closed: silence");
        set (e, gate, "threshold", -90);
        set (e, out, "level", 12);
        check (run (e, sine (1, n, 48000, 220, 3.0f), 2, 128).getMagnitude (0, 0, n) <= 0.9801f, "the output never clips");
        e.muted = true;
        run (e, sine (1, n, 48000), 2, 128);
        check (run (e, sine (1, n, 48000), 2, 128).getMagnitude (0, 0, n) <= 0, "mute is silent");

        const juce::TemporaryFile ir (".wav");
        {
            Audio impulse (1, 4000);
            impulse.clear();
            impulse.setSample (0, 0, 1);
            impulse.setSample (0, 100, 0.5f);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream = ir.getFile().createOutputStream();
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (24));
            writer->writeFromAudioSampleBuffer (impulse, 0, 4000);
        }
        e.muted = false;
        set (e, out, "level", 0);
        dynamic_cast<CabProcessor*> (e.get (cab))->load (ir.getFile());
        for (int i = 0; i < 20; ++i)
        {
            run (e, sine (1, 2400, 48000), 2, 128);
            juce::Thread::sleep (10);
        }
        Audio click (1, 4800);
        click.clear();
        run (e, click, 2, 128);     // let the previous signal ring out
        run (e, click, 2, 128);
        click.setSample (0, 0, 0.9f);
        const auto r = run (e, click, 2, 128);
        near (r.getSample (0, 100) / r.getSample (0, 0), 0.5, 0.01, "the impulse response is applied");
        const auto loud = run (e, sine (1, n, 48000, 480), 2, 128);     // both spikes in phase here
        const auto withIr = juce::Decibels::gainToDecibels (level (loud, 0, from) * std::sqrt (2.0f) / 0.2f);
        near (withIr, 20 * std::log10 (1.5 / std::sqrt (1.25)), 0.3, "a cabinet keeps the average level, dB");

        {   // Two outputs on the same channels must not add up to more than full scale.
            const auto second = e.add ("output", {});
            e.connect ({ in, 0, second, 0 });
            set (e, second, "level", 12);
            set (e, out, "level", 12);
            check (run (e, sine (1, n, 48000, 220, 0.9f), 2, 128).getMagnitude (0, 0, n) <= 0.9801f, "the sum of two outputs doesn't clip");
        }
        dynamic_cast<CabProcessor*> (e.get (cab))->load (model ("A2.nam"));
        check (e.get (cab)->errorText().isNotEmpty(), "an unreadable impulse response is reported");
    }
    {   // Outputs on other devices.
        struct Recorder : AudioSink
        {
            float peak[2] {};
            void push (const float* const* d, int channels, int k) noexcept override
            {
                for (int c = 0; c < juce::jmin (2, channels); ++c)
                    for (int i = 0; i < k; ++i)
                        peak[c] = juce::jmax (peak[c], std::abs (d[c][i]));
            }
        };
        Engine e (catalog);
        e.prepare (48000, 128, 1, 2);
        e.setMainOutputName ("Main");
        const auto in = e.add ("input", {}), a = e.add ("output", {}), b = e.add ("output", {});
        auto* o = dynamic_cast<OutputProcessor*> (e.get (b));
        o->device = "Other";
        o->left = -1;
        o->right = 1;
        e.connect ({ in, 0, a, 0 });
        e.connect ({ in, 0, b, 0 });
        auto sink = std::make_shared<Recorder>();
        e.setExternalBuses ({ { "Other", 2, sink } });
        const auto r = run (e, sine (1, n, 48000), 2, 128);
        check (sink->peak[1] > 0.19f && sink->peak[0] <= 0, "second device receives its own channel");
        check (r.getMagnitude (0, from, n - from) > 0.19f, "the main device keeps playing");
        e.setExternalBuses ({});
        check (run (e, sine (1, n, 48000), 2, 128).getMagnitude (0, from, n - from) > 0.19f, "removing the device is safe");
        dynamic_cast<OutputProcessor*> (e.get (a))->device = "Main";
        e.routingChanged();
        check (run (e, sine (1, n, 48000), 2, 128).getMagnitude (0, from, n - from) > 0.19f, "naming the main device works too");
    }
}

//==============================================================================
static void testState()
{
    PluginCatalog catalog;
    Engine e (catalog);
    e.prepare (48000, 128, 2, 2);
    const auto in = e.add ("input", { 10, 20 }), amp = e.addNam (model ("A2.nam"), { 300, 20 }), out = e.add ("output", { 600, 20 });
    e.connect ({ in, 0, amp, 0 });
    e.connect ({ amp, 0, out, 0 });
    settle (e);
    set (e, amp, "input", 7.5f);
    dynamic_cast<OutputProcessor*> (e.get (out))->left = -1;
    e.get (amp)->bypassed = true;
    e.bpm = 93;

    const auto xml = e.save().toXmlString();
    Engine f (catalog);
    f.prepare (48000, 128, 2, 2);
    check (f.load (juce::ValueTree::fromXml (xml)), "loads its own file");
    settle (f);
    check (f.getNodes().size() == 3 && f.getCables().size() == 2, "all blocks and cables are back");
    near (f.bpm, 93, 0, "tempo");
    for (auto id : f.getNodes())
    {
        if (auto* p = dynamic_cast<NamProcessor*> (f.get (id)))
        {
            check (p->hasModel() && p->getFile() == model ("A2.nam") && p->bypassed, "capture and bypass");
            near (p->param ("input")->get(), 7.5, 0, "knob value");
            check (f.getPosition (id) == juce::Point<int> (300, 20), "position");
        }
        if (auto* p = dynamic_cast<OutputProcessor*> (f.get (id)))
            check (p->left == -1 && p->right == 1, "channel selection");
    }

    e.beginEdit (amp);
    e.remove (amp, true);
    check (e.getNodes().size() == 2 && e.getCables().size() == 1, "removing a block closes the gap");
    e.undo();
    settle (e);
    check (e.getNodes().size() == 3 && e.getCables().size() == 2 && dynamic_cast<NamProcessor*> (e.get (amp))->hasModel(), "undo brings it back");
    near (e.get (amp)->param ("input")->get(), 7.5, 0, "with its settings");
    e.redo();
    check (e.getNodes().size() == 2 && e.getCables().size() == 1 && ! e.canRedo() && e.canUndo(), "redo");

    {   // Opening another rig and undoing it.
        Engine g (catalog);
        g.prepare (48000, 128, 2, 2);
        g.document = "/a.namrig";
        g.bpm = 90;
        g.add ("gate", {});
        auto other = juce::ValueTree::fromXml (xml);
        g.load (other, true, "/b.namrig");
        check (g.document == "/b.namrig" && std::abs (g.bpm - 93) < 0.01 && g.getNodes().size() == 3, "opens another rig");
        g.beginEdit();
        g.add ("gate", {});
        g.undo();
        check (g.document == "/b.namrig", "an ordinary undo keeps the file name");
        g.undo();
        check (g.document == "/a.namrig" && std::abs (g.bpm - 90) < 0.01 && g.getNodes().size() == 1, "undo returns to the first rig, its file and tempo");
        g.redo();
        check (g.document == "/b.namrig" && g.getNodes().size() == 3, "redo");
    }

    check (! e.load (juce::ValueTree ("OTHER")), "refuses a foreign file");
    juce::ValueTree broken (ids::rig);
    broken.addChild ({ ids::node, { { ids::id, 5 }, { ids::kind, "unknown" } } }, -1, nullptr);
    broken.addChild ({ ids::cable, { { ids::src, 5 }, { ids::dst, 77 } } }, -1, nullptr);
    check (e.load (broken) && e.getNodes().empty() && e.getCables().empty(), "survives a damaged file");

    juce::ValueTree moved (ids::rig);
    moved.addChild ({ ids::node, { { ids::id, 5 }, { ids::kind, "nam" }, { ids::file, "/old/place/A2.nam" } } }, -1, nullptr);
    e.locateFile = [] (const File& missing) { return model (missing.getFileName().toRawUTF8()); };
    e.load (moved);
    settle (e);
    check (dynamic_cast<NamProcessor*> (e.get (e.getNodes()[0]))->hasModel(), "finds a capture that was moved");
}

//==============================================================================
static void testDrift()
{
    // Simulates two devices whose clocks differ, for five minutes of audio.
    struct Case { double source, dest, ppm; int sourceBlock, destBlock; };
    for (auto c : { Case { 48000, 48000, 0, 128, 512 }, Case { 48000, 48000, 150, 128, 512 }, Case { 48000, 44100, -150, 64, 512 },
                    Case { 96000, 48000, 80, 256, 480 }, Case { 44100, 48000, 200, 1024, 256 } })
    {
        DriftResampler r;
        r.prepare (1, c.source, c.dest, c.sourceBlock, c.destBlock);
        const auto trueSource = c.source * (1 + c.ppm * 1e-6);
        std::mt19937 random (1);
        std::uniform_real_distribution<double> jitter (0, 0.0015);
        double pushAt = 0, pullAt = 0.0003, phase = 0;
        const auto step = juce::MathConstants<double>::twoPi * 1000 / c.source;
        std::vector<float> a ((size_t) c.sourceBlock), b ((size_t) c.destBlock);
        juce::int64 pushed = 0, pulled = 0;
        double sumSquares = 0, sumError = 0;
        float y1 = 0, y2 = 0;
        const auto k = 2 * std::cos (juce::MathConstants<double>::twoPi * 1000 / c.dest);

        while (pullAt < 300)
        {
            if (pushAt <= pullAt)
            {
                for (auto& s : a)
                {
                    s = (float) std::sin (phase);
                    phase = std::fmod (phase + step, juce::MathConstants<double>::twoPi);
                }
                const float* p = a.data();
                r.push (&p, 1, c.sourceBlock);
                pushed += c.sourceBlock;
                pushAt = (double) pushed / trueSource + jitter (random);
            }
            else
            {
                float* p = b.data();
                r.pull (&p, 1, c.destBlock);
                pulled += c.destBlock;
                for (auto s : b)
                {
                    if (pullAt > 60)
                    {
                        // A pure sine obeys y0 = k*y1 - y2; clicks and distortion do not.
                        sumError += juce::square ((double) s - (k * y1 - y2));
                        sumSquares += juce::square ((double) s);
                    }
                    y2 = y1;
                    y1 = s;
                }
                pullAt = 0.0003 + (double) pulled / c.dest + jitter (random);
            }
        }

        const auto name = String (c.source) + " -> " + String (c.dest) + ", " + String (c.ppm) + " ppm";
        check (r.underruns() == 0, name + ": no dropouts (" + String (r.underruns()) + "), latency " + String (r.latencySeconds() * 1000, 1) + " ms");
        const auto db = 10 * std::log10 (sumError / sumSquares);
        check (sumSquares > 0 && db < -70, name + ": clean, residue " + String (db, 1) + " dB");
    }
}

//==============================================================================
static void testFuzz()
{
    // Edits the graph at random while another thread plays it.
    PluginCatalog catalog;
    Engine e (catalog);
    e.prepare (48000, 128, 2, 4);

    // For looking longer: other edits, and an audio thread that is late.
    const auto setting = [] (const char* name, int normal) { return juce::SystemStats::getEnvironmentVariable (name, String (normal)).getIntValue(); };
    const int seconds = setting ("NAMRIG_FUZZ_SECONDS", 12), seed = setting ("NAMRIG_FUZZ_SEED", 42), pacing = setting ("NAMRIG_FUZZ_PACING", 0);

    std::atomic<bool> stop { false };
    std::atomic<int> blocks { 0 }, bad { 0 };
    std::thread audio ([&]
    {
        Audio in = sine (2, 480, 48000), out (4, 480);
        while (! stop)
        {
            const auto n = 32 + (blocks % 8) * 56;
            e.process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 4, n);
            for (int c = 0; c < 4; ++c)
                for (int i = 0; i < n; ++i)
                    if (! (std::abs (out.getSample (c, i)) <= 1.0f))
                        ++bad;
            ++blocks;
            if (const auto pause = (blocks * 7) % 5; pacing == 0 || pause > 1)
                juce::Thread::sleep (pacing == 0 ? 1 : pause * pacing);
        }
    });

    std::thread keyboard ([&]
    {
        std::mt19937 any ((unsigned) seed + 1);
        for (auto& stream = MidiInputProcessor::stream; ! stop; juce::Thread::sleep (1))
            for (int i = 0; i < 4; ++i)
            {
                const juce::uint8 data[] = { (juce::uint8) (0x80 + any() % 0x80), (juce::uint8) (any() % 128), (juce::uint8) (any() % 128) };
                if (data[0] != 0xf0 && data[0] != 0xf7)
                    stream.add (stream.numberOf ("Fuzz"), juce::MidiMessage (data, juce::MidiMessage::getMessageLengthFromFirstByte (data[0])));
            }
    });
    juce::OwnedArray<juce::PluginDescription> synth;
   #if JUCE_MAC
    PluginCatalog::scanHere ("AudioUnit", "AudioUnit:Synths/aumu,dls ,appl", synth);
   #endif

    std::mt19937 random ((unsigned) seed);
    const auto pick = [&] (int n) { return (int) (random() % (unsigned) juce::jmax (1, n)); };
    const auto kinds = Engine::builtInKinds();
    const char* models[] = { "A2.nam", "lstm.nam", "slimmable_container.nam", "wavenet.nam" };
    const auto until = juce::Time::getMillisecondCounter() + (juce::uint32) seconds * 1000;
    int edits = 0;

    while (juce::Time::getMillisecondCounter() < until)
    {
        const auto nodes = e.getNodes();
        const auto any = nodes.empty() ? NodeID() : nodes[(size_t) pick ((int) nodes.size())];
        const auto other = nodes.empty() ? NodeID() : nodes[(size_t) pick ((int) nodes.size())];

        if (pick (4) == 0)
        {
            const auto board = dynamic_cast<BoardProcessor*> (e.get (any)) != nullptr ? any : e.boardOf (other);
            const char* pedals[] = { "gate", "cab", "nam", "volume", "split" };
            if (nodes.size() < 20)          { e.beginEdit(); e.addPedal (Engine::createBuiltIn (pedals[pick (4)]), board, pick (5) - 1); }
            if (board != NodeID())          { e.beginEdit(); e.movePedal (other, pick (5) - 1); }
            for (auto id : e.getPedals (board))
                if (e.boardOf (id) != board || e.get (id) == nullptr)
                    ++bad;
        }

        switch (pick (12))
        {
            case 0: case 1:
                if (nodes.size() < 14) { e.beginEdit(); e.add (kinds[(size_t) pick ((int) kinds.size())].first, { pick (900), pick (600) }); }
                break;
            case 2:
                if (nodes.size() < 14 && ! synth.isEmpty() && pick (3) == 0) { e.beginEdit(); e.addPlugin (*synth[0], {}); }
                else if (nodes.size() < 14) { e.beginEdit(); e.addNam (model (models[pick (4)]), {}); }
                break;
            case 3: case 4: case 5: case 6:
                if (e.get (any) != nullptr && e.get (other) != nullptr)
                {
                    e.beginEdit();
                    e.connect ({ any, pick (e.get (any)->numOutPorts), other, pick (e.get (other)->numInPorts) });
                }
                break;
            case 7:
                if (! e.getCables().empty()) { e.beginEdit(); e.disconnect (e.getCables()[(size_t) pick ((int) e.getCables().size())]); }
                break;
            case 8:   e.beginEdit (any); e.remove (any, pick (2) == 0); break;
            case 9:   if (pick (2) == 0) e.undo(); else e.redo(); break;
            case 10:
                if (auto* p = e.get (any))
                {
                    for (auto& q : p->params)
                        q->value = q->min + (q->max - q->min) * (float) pick (100) / 99.0f;
                    p->bypassed = pick (2) == 0;
                }
                break;
            default:
                if (pick (6) == 0)
                    e.prepare (pick (2) == 0 ? 44100 : 48000, 64 << pick (3), 2, 4);
                break;
        }
        e.tick();
        ++edits;
    }

    stop = true;
    audio.join();
    keyboard.join();
    check (blocks > 500, String (blocks.load()) + " blocks played during " + String (edits) + " edits");
    check (bad == 0, "no invalid or clipped samples");
    e.clear();
    check (e.getNodes().empty(), "clears");
}

//==============================================================================
static void testLibrary()
{
    const auto dir = File::createTempFile ("library");
    const auto sub = dir.getChildFile ("High gain");
    sub.createDirectory();
    dir.getChildFile ("Clean 10.nam").replaceWithText (R"({"version":"0.5.4","metadata":{"name":"x","gear_make":"Fender","gear_model":"Twin {\"65\"}","gear_type":"amp_cab","tone_type":"clean"},"architecture":"WaveNet","weights":[1]})");
    dir.getChildFile ("Clean 2.nam").replaceWithText (R"({"version":"0.5.4","config":{"metadata":{"gear_make":"wrong"}},"weights":[1]})");
    sub.getChildFile ("Lead.NAM").replaceWithText ("broken");
    sub.getChildFile ("412.wav").replaceWithText ("x");
    sub.getChildFile ("notes.txt").replaceWithText ("x");

    Library lib;
    const auto wait = [&]
    {
        while (lib.isScanning())
            juce::Thread::sleep (5);
    };
    lib.setFolders ({ dir.getFullPathName(), sub.getFullPathName(), "/nowhere" });
    wait();
    const auto entries = lib.getEntries();
    check (entries.size() == 4, "finds captures and impulse responses, once each: " + String (entries.size()));

    for (auto& e : entries)
    {
        if (e.name == "Clean 10")
        {
            check (e.gear == "Fender Twin {\"65\"}" && e.tone == "clean" && e.type == "amp+cab", "reads metadata: " + e.gear);
            check (e.matches ({ "twin", "CLEAN" }) && ! e.matches ({ "twin", "lead" }), "searches all words");
        }
        if (e.name == "Clean 2")
            check (e.gear.isEmpty(), "ignores metadata that isn't top level");
    }
    const auto siblings = lib.siblingsOf (dir.getChildFile ("Clean 2.nam"));
    check (siblings.size() == 2 && siblings[0].getFileName() == "Clean 2.nam", "natural order within the folder");
    check (lib.locate (File ("/gone/Clean 10.nam")).existsAsFile(), "locates a file by name");
    const auto packs = dir.getChildFile ("packs");
    for (auto* pack : { "A", "B" })
    {
        packs.getChildFile (pack).createDirectory();
        packs.getChildFile (pack).getChildFile ("Clean.nam").replaceWithText ("{}");
    }
    lib.rescan();
    wait();
    check (lib.locate (File ("/gone/B/Clean.nam")).getParentDirectory().getFileName() == "B", "prefers the same pack");
    check (lib.locate (File ("/gone/C/Clean.nam")) == File(), "doesn't guess between packs");
    packs.deleteRecursively();

    sub.getChildFile ("New.nam").replaceWithText ("{}");
    lib.rescan();
    wait();
    check (lib.getEntries().size() == 5, "a rescan finds new files");
    dir.deleteRecursively();    // created above by this test

    // Folders and files may be named in any language.
    const auto folder = File::createTempFile ({}).getSiblingFile (String::fromUTF8 ("NamRig \xd0\x93\xd0\xb8\xd1\x82\xd0\xb0\xd1\x80\xd0\xb0 \xc3\xa9"));
    folder.createDirectory();
    const auto named = folder.getChildFile (String::fromUTF8 ("\xd1\x82\xd0\xb5\xd1\x81\xd1\x82.nam"));
    check (model ("wavenet.nam").copyFileTo (named), "copies a capture to a folder with a Russian name");
    NamProcessor nam;
    nam.load (named);
    for (int i = 0; i < 500 && ! nam.hasModel(); ++i)
    {
        juce::Thread::sleep (10);
        nam.tick();
    }
    check (nam.hasModel(), "and loads it " + nam.errorText());
    folder.deleteRecursively();     // created above by this test

    const auto real = Library::readEntry (model ("A2.nam"));
    check (! real.isImpulse && real.name == "A2", "reads a real capture");
}

//==============================================================================
static void testPlugins()
{
   #if ! JUCE_MAC
    std::printf ("  skipped: needs Apple's Audio Units\n");
    return;
   #endif
    // Uses Apple's own Audio Units, which every Mac has.
    PluginCatalog catalog;
    juce::OwnedArray<juce::PluginDescription> found;
    PluginCatalog::scanHere ("AudioUnit", "AudioUnit:Effects/aufx,dely,appl", found);
    check (found.size() == 1, "finds AUDelay");
    if (found.isEmpty())
        return;

    Engine e (catalog);
    e.prepare (48000, 128, 2, 2);
    const auto in = e.add ("input", {}), fx = e.addPlugin (*found[0], {}), out = e.add ("output", {});
    auto* p = dynamic_cast<PluginProcessor*> (e.get (fx));
    check (p->getInstance() != nullptr, "loads it " + p->errorText());
    if (p->getInstance() == nullptr)
        return;
    e.connect ({ in, 0, fx, 0 });
    e.connect ({ fx, 0, out, 0 });

    Audio click (2, 72000);
    click.clear();
    for (int i = 4800; i < 4900; ++i)
        click.setSample (0, i, 0.5f);
    const auto r = run (e, click, 2, 128);
    check (r.getMagnitude (0, 30000, 40000) > 0.01f, "the echo is audible");

    // Echoes must not be frozen by a bypass and come back later.
    run (e, click, 2, 128);
    e.get (fx)->bypassed = true;
    Audio nothing (2, 48000 * 20);
    nothing.clear();
    run (e, nothing, 2, 512);
    e.get (fx)->bypassed = false;
    check (run (e, nothing, 2, 512).getMagnitude (0, 0, 48000) < 0.001f, "no old echoes after a bypass");

    auto* parameter = p->getInstance()->getParameters()[0];
    parameter->setValueNotifyingHost (0.25f);
    juce::Thread::sleep (50);
    const auto tree = juce::ValueTree::fromXml (e.save().toXmlString());

    e.beginEdit (fx);
    e.remove (fx, true);
    e.undo();
    p = dynamic_cast<PluginProcessor*> (e.get (fx));
    check (p != nullptr && p->getInstance() != nullptr, "undo reloads the plugin");
    near (p->getInstance()->getParameters()[0]->getValue(), 0.25, 0.02, "with its settings");

    Engine safe (catalog);
    safe.prepare (48000, 128, 2, 2);
    safe.load (tree, false);
    for (auto id : safe.getNodes())
        if (auto* q = dynamic_cast<PluginProcessor*> (safe.get (id)))
        {
            check (q->getInstance() == nullptr && q->errorText().isNotEmpty(), "safe mode leaves plugins out");
            check (level (run (safe, sine (2, 24000, 48000), 2, 128), 0, 6000) > 0.1f, "and passes the signal through");
            check (safe.reload (id), "it can be loaded later");
            {
                Audio click (2, 72000);
                click.clear();
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 100; ++i)
                        click.setSample (c, 4800 + i, 0.5f);
                check (run (safe, click, 2, 128).getMagnitude (0, 30000, 40000) > 0.01f, "and is heard at once");
            }
            q = dynamic_cast<PluginProcessor*> (safe.get (id));
            near (q->getInstance()->getParameters()[0]->getValue(), 0.25, 0.02, "without losing its settings");
            check (safe.getCables().size() == 2, "or its cables");
        }
}

static void testRecorder()
{
    const auto folder = File::createTempFile ("recordings");
    RecorderProcessor::folder = folder;
    PluginCatalog catalog;
    Engine e (catalog);
    e.prepare (48000, 256, 2, 2);
    const auto in = e.add ("input", {}), split = e.add ("split", {}), a = e.add ("gate", {}), b = e.addNam (model ("wavenet.nam"), {}),
               mix = e.add ("mix2", {}), rec = e.add ("recorder", {}), out = e.add ("output", {});
    for (auto& c : { Cable { in, 0, split, 0 }, Cable { split, 0, a, 0 }, Cable { split, 1, b, 0 }, Cable { a, 0, mix, 0 },
                     Cable { b, 0, mix, 1 }, Cable { mix, 0, rec, 0 } })
        e.connect (c);
    settle (e);
    e.get (b)->bypassed = true;
    auto& r = *dynamic_cast<RecorderProcessor*> (e.get (rec));

    // The outline is the real shape: 192 pairs a second of what left the block.
    {
        juce::uint32 from = e.get (in)->outlines[0].position();
        Audio lopsided (2, 48000);
        for (int i = 0; i < 48000; ++i)
            for (int c = 0; c < 2; ++c)
                lopsided.setSample (c, i, i % 200 < 20 ? 0.5f : -0.1f);
        run (e, lopsided, 2, 256);
        int pairs = 0, right = 0;
        e.get (in)->outlines[0].read (from, [&] (float low, float high) { ++pairs; right += std::abs (low + 0.1f) < 0.01f && std::abs (high - 0.5f) < 0.01f ? 1 : 0; });
        check (pairs >= 191 && pairs <= 193 && right >= pairs - 2, "the outline has the shape of the sound: " + String (right) + " of " + String (pairs));
    }

    const auto text = describeRig (e, rec);
    std::printf ("%s\n", text.toRawUTF8());
    check (text.contains ("1. Input: channel 1") && text.contains ("NAM \"wavenet\" (off)") && text.contains ("[from 2 B]") && text.contains ("Threshold -60")
             && text.contains ("Mix") && text.contains ("[from 3 and 4]") && ! text.contains ("Output:"), "describes the blocks before it, with settings");

    Audio sound (2, 48000 * 4);         // two seconds of a tone, one of silence before and after
    sound.clear();
    const auto tone = sine (2, 96000, 48000, 440, 0.4f);
    for (int c = 0; c < 2; ++c)
        sound.copyFrom (c, 48000, tone, c, 0, 96000);

    check (! r.hasTake() && r.status() == "ready", "starts empty");
    check (r.start (text) && r.isRecording(), "records");
    run (e, sound, 2, 256);             // nothing is connected behind it
    e.bpm = 90;
    r.stop (describeRig (e, rec));
    near (r.seconds(), 4, 0.001, "everything is recorded, also at the end of a chain");
    const auto wav = r.lastFile();
    check (wav.hasFileExtension ("wav") && wav.getParentDirectory() == folder && r.status() == "take of 00:04, not saved as mp3", r.status());

    const auto finish = [&] { r.save(); for (int i = 0; i < 1000 && r.isSaving(); ++i) { juce::Thread::sleep (5); r.tick(); } };
    const auto lengthOf = [] (const File& f)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (juce::MP3AudioFormat().createReaderFor (new juce::FileInputStream (f), true));
        return reader != nullptr ? (double) reader->lengthInSamples / reader->sampleRate : 0.0;
    };
    finish();
    const auto mp3 = r.lastFile();
    check (r.isSaved() && mp3 == wav.withFileExtension ("mp3") && mp3.existsAsFile(), r.status() + " " + r.errorText());
    near (lengthOf (mp3), 2.35, 0.06, "without the silence");
    {
        juce::MemoryBlock data;
        mp3.loadFileAsData (data);
        const auto find = [&] (const String& s)
        {
            std::string bytes, all ((const char*) data.getData(), data.getSize());
            for (auto c : s.toStdString()) { bytes += c; bytes += '\0'; }
            return all.find (bytes) != std::string::npos;
        };
        check (find ("NAM \"wavenet\" (off)") && find (mp3.getFileNameWithoutExtension()) && find ("Changed while recording") && find ("90 bpm"), "the description tells the rig, also what changed");
        juce::MemoryInputStream stream (data, false);
        std::unique_ptr<juce::AudioFormatReader> reader (juce::MP3AudioFormat().createReaderFor (new juce::MemoryInputStream (data, false), true));
        Audio decoded (2, 24000);
        reader->read (&decoded, 0, 24000, 48000, true, true);
        Audio original (2, 24000);
        near (decoded.getMagnitude (0, 24000), 0.8, 0.08, "and it is as loud as both paths together");
    }
    r.param ("trim")->value = 0.0f;
    finish();
    near (lengthOf (mp3), 4, 0.08, "saved again with the silence");
    check (wav.existsAsFile(), "the original stays while it may be needed");

    r.param ("trim")->value = 1.0f;
    r.start (text);
    check (! wav.existsAsFile() && r.lastFile() != wav, "and goes with the next take");
    Audio silence (2, 24000);
    silence.clear();
    run (e, silence, 2, 256);
    r.stop();
    finish();
    near (lengthOf (r.lastFile()), 0.5, 0.08, "only silence: " + r.status());

    // Louder than full scale, and another sample rate.
    e.prepare (96000, 256, 2, 2);
    r.start (text);
    run (e, sine (2, 96000, 96000, 440, 1.9f), 2, 256);
    e.prepare (44100, 256, 2, 2);
    e.tick();
    check (! r.isRecording() && r.hasTake(), r.status());
    finish();
    near (lengthOf (r.lastFile()), 1, 0.08, "96 kHz, clipped by nobody");
    {
        std::unique_ptr<juce::AudioFormatReader> reader (juce::MP3AudioFormat().createReaderFor (new juce::FileInputStream (r.lastFile()), true));
        check (reader->sampleRate == 48000, "becomes " + String (reader->sampleRate) + " Hz");
    }

    // Removing the block must not lose what was not saved.
    r.start (text);
    run (e, tone, 2, 256);
    const auto kept = r.lastFile();
    e.remove (rec, false);
    std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (kept), true));
    check (reader != nullptr && reader->lengthInSamples == 96000, "an unsaved take stays when the block is removed");
    check (reader != nullptr && reader->metadataValues[juce::WavAudioFormat::riffInfoComment].contains ("wavenet"), "with its description");
    reader.reset();

    // A second save that doesn't finish before the block goes: nothing may be lost.
    {
        const auto id = e.add ("recorder", {});
        e.connect ({ mix, 0, id, 0 });
        auto& s = *dynamic_cast<RecorderProcessor*> (e.get (id));
        s.start (text);
        run (e, sound, 2, 256);
        s.stop();
        const auto original = s.lastFile();
        const auto copy = folder.getChildFile ("copy.wav");
        original.copyFileTo (copy);
        s.save();
        while (s.isSaving()) { juce::Thread::sleep (5); s.tick(); }
        const auto trimmed = lengthOf (s.lastFile()), whole = s.seconds();
        check (std::abs (trimmed - whole) > 0.5, "the first save is trimmed");
        e.remove (id, false);

        // The graph lets go of blocks later, so this one is not in it.
        const auto again = folder.getChildFile ("again.wav");
        copy.copyFileTo (again);
        auto alone = std::make_unique<RecorderProcessor>();
        alone->setTake ({ again, juce::Time::getCurrentTime(), text, (juce::int64) (whole * 48000), 48000 });
        alone->save();
        while (alone->isSaving()) { juce::Thread::sleep (5); alone->tick(); }
        alone->param ("trim")->value = 0.0f;
        alone->save();
        check (! alone->isSaved() && again.existsAsFile(), "saving again needs the original");
        alone.reset();
        RecorderProcessor::finishSaving();
        near (lengthOf (again.withFileExtension ("mp3")), whole, 0.1, "a save goes on after its block is gone");
        check (! again.existsAsFile(), "and then the original goes");

        // And one that fails.
        const auto other = e.add ("recorder", {});
        auto& f = *dynamic_cast<RecorderProcessor*> (e.get (other));
        f.setTake ({ copy, juce::Time::getCurrentTime(), text, 48000, 48000 });
        f.save();
        while (f.isSaving()) { juce::Thread::sleep (5); f.tick(); }
        copy.withFileExtension ("mp3").deleteFile();
        copy.withFileExtension ("mp3").getChildFile ("in the way").create();
        f.save();
        while (f.isSaving()) { juce::Thread::sleep (5); f.tick(); }
        check (! f.isSaved() && f.errorText().isNotEmpty(), "a failed save says so: " + f.errorText());
        f.start (text);
        check (copy.existsAsFile(), "and keeps the original when recording again");
        f.stop();
        e.remove (other, false);
    }
    {
        // 8 kHz, as old headsets have.
        const auto low = folder.getChildFile ("low.wav");
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (low);
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (8000).withNumChannels (2).withBitsPerSample (16));
        writer->writeFromAudioSampleBuffer (sine (2, 80000, 8000), 0, 80000);
        writer.reset();
        std::unique_ptr<juce::AudioFormatReader> from (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (low), true));
        const auto problem = writeMp3 (*from, 0, 80000, low.withFileExtension ("mp3"), {});
        near (lengthOf (low.withFileExtension ("mp3")), 10, 0.1, "8 kHz " + problem);
    }

    // The list of the last recordings.
    {
        const auto before = RecorderProcessor::folder;
        RecorderProcessor::folder = folder.getChildFile ("list");
        recordings::refresh();
        check (recordings::latest().empty(), "no recordings yet");
        const auto id = e.add ("recorder", {});
        e.connect ({ mix, 0, id, 0 });
        auto& l = *dynamic_cast<RecorderProcessor*> (e.get (id));
        l.start ("the rig at the start, with \u00fcml\u00e4uts");
        run (e, tone, 2, 256);
        recordings::refresh (true);
        check (recordings::latest().empty(), "not while it is being written");
        l.stop ("another rig");
        const auto first = l.lastFile();
        check (recordings::latest().size() == 1 && ! recordings::latest()[0].isMp3 && recordings::latest()[0].file == first && recordings::latest()[0].seconds > 1, "then it is there: " + recordings::latest()[0].name);
        for (int i = 10; i < 17; ++i)
            first.copyFileTo (first.getSiblingFile ("2026-05-" + String (i) + " 10-20-30.wav"));
        first.copyFileTo (first.getSiblingFile ("something else.wav"));
        recordings::refresh (true);
        const auto& items = recordings::latest();
        check ((int) items.size() == recordings::shown && items[0].file == first && items[1].name == "05-16 10:20:30" && items[4].name == "05-13 10:20:30", "the five newest, only of NamRig");

        const auto old = items[2].file;
        recordings::convert (old, false, 0.01f);
        recordings::convert (old, false, 0.01f);        // pressed twice
        check (recordings::progress (old) >= 0 && recordings::progress (first) < 0, "is being converted");
        for (int i = 0; i < 1000 && recordings::progress (old) >= 0; ++i)
            juce::Thread::sleep (5);
        recordings::refresh (true);
        const auto mp3 = old.withFileExtension ("mp3");
        check (items[2].file == mp3 && items[2].isMp3 && ! old.existsAsFile() && std::abs (items[2].seconds - items[1].seconds) < 0.2, "an MP3 takes the place of the WAV: " + String (items[2].seconds, 2) + " s");
        juce::MemoryBlock data;
        mp3.loadFileAsData (data);
        const auto has = [&data] (const String& s)
        {
            const auto utf16 = s.toUTF16();
            const auto* bytes = reinterpret_cast<const char*> (utf16.getAddress());
            return std::search (data.begin(), data.end(), bytes, bytes + s.length() * 2) != data.end();
        };
        check (has ("the rig at the start, with \u00fcml\u00e4uts") && has ("Changed while recording") && has ("another rig"), "with the description of the rig, also later");
        check (folder.getChildFile ("list").findChildFiles (File::findFiles, false, "*.part*").isEmpty(), "no temporary file is left");

        // Two recorders, and files that are deleted elsewhere.
        const auto other = e.add ("recorder", {});
        auto& o = *dynamic_cast<RecorderProcessor*> (e.get (other));
        l.save();
        check (recordings::progress (first) >= 0 && o.lastFile() == File(), "the list knows what a recorder saves");
        recordings::convert (first, false, 0.01f);
        while (l.isSaving()) { juce::Thread::sleep (5); l.tick(); }
        const auto firstMp3 = first.withFileExtension ("mp3");
        check (l.isSaved() && first.existsAsFile() && items[0].file == firstMp3, "so it is converted only once");
        firstMp3.deleteFile();
        l.start ("");
        run (e, tone, 2, 256);
        l.stop();
        check (first.existsAsFile(), "without its MP3, the original stays");
        const auto taken = l.lastFile();
        recordings::convert (taken, false, 0.01f);
        check (l.isSaving(), "the recorder knows that the list converts its take");
        for (int i = 0; i < 1000 && recordings::progress (taken) >= 0; ++i)
            juce::Thread::sleep (5);
        recordings::refresh (true);
        l.tick();
        check (! l.hasTake() && ! l.isSaving() && taken.withFileExtension ("mp3").existsAsFile(), "and that it has gone");
        const auto longer = items[0].seconds;
        taken.withFileExtension ("mp3").appendData (data.getData(), data.getSize());
        recordings::refresh (true);
        check (items[0].seconds > longer, "a changed file has a new length");
        RecorderProcessor::toTrash = [] (const File&) { return false; };
        const auto stuck = items[4].file;
        recordings::convert (stuck, false, 0.01f);
        for (int i = 0; i < 1000 && recordings::progress (stuck) >= 0; ++i)
            juce::Thread::sleep (5);
        recordings::refresh (true);
        check (stuck.existsAsFile() && recordings::takeMessage().contains ("trash"), "says so if a file can't be moved to the trash");
        RecorderProcessor::toTrash = [] (const File& f) { return f.deleteFile(); };
        e.remove (other, false);

        first.replaceWithText ("damaged");
        recordings::convert (first, false, 0.01f);
        for (int i = 0; i < 1000 && recordings::progress (first) >= 0; ++i)
            juce::Thread::sleep (5);
        recordings::refresh (true);
        check (first.existsAsFile() && recordings::takeMessage().startsWith ("Can't read") && recordings::takeMessage().isEmpty(), "a damaged file stays, and there is a message once");
        e.remove (id, false);
        RecorderProcessor::folder = before;
    }

    // While the sound runs in another thread.
    const auto again = e.add ("recorder", {});
    e.connect ({ mix, 0, again, 0 });
    e.connect ({ again, 0, out, 0 });
    auto& q = *dynamic_cast<RecorderProcessor*> (e.get (again));
    std::atomic<bool> playing { true };
    std::thread audio ([&] { while (playing) { run (e, silence, 2, 256); juce::Thread::sleep (1); } });
    bool fine = true;
    for (int i = 0; i < 20; ++i)
    {
        fine = q.start (text) && fine;
        juce::Thread::sleep (15);
        q.stop();
        fine = fine && q.hasTake() && q.seconds() > 0;
    }
    playing = false;
    audio.join();
    check (fine, "starts and stops while playing " + q.errorText());

    // On a disk that gets full. The folder is a small one that the caller provides.
    if (const auto small = juce::SystemStats::getEnvironmentVariable ("NAMRIG_SMALL_DISK", {}); small.isNotEmpty())
    {
        RecorderProcessor::folder = File (small);
        q.start (text);
        const auto second = sine (2, 44100, 44100);
        int seconds = 0;
        for (; seconds < 120 && q.isRecording(); ++seconds)
        {
            run (e, second, 2, 256);
            juce::Thread::sleep (20);
            e.tick();
        }
        check (! q.isRecording() && q.errorText().contains ("full") && q.seconds() > 1 && q.seconds() < seconds, "a full disk stops it: " + q.status() + ", " + q.errorText() + ", after " + String (seconds));
    }

    RecorderProcessor::folder = folder.getChildFile ("2027.txt");
    RecorderProcessor::folder.create();
    check (! q.start (text) && q.errorText().startsWith ("Can't write"), q.errorText());
    if (juce::SystemStats::getEnvironmentVariable ("NAMRIG_KEEP", {}).isEmpty())
        folder.deleteRecursively();
    else
        std::printf ("%s\n", folder.getFullPathName().toRawUTF8());
}

/** Recordings that are played again. */
static void testPlayer()
{
    const auto folder = File::createTempFile (".player");
    folder.createDirectory();
    const auto write = [&] (const String& name, double rate, int channels, double seconds)
    {
        const auto file = folder.getChildFile (name);
        Audio tone (channels, (int) (rate * seconds));
        for (int i = 0; i < tone.getNumSamples(); ++i)
            for (int c = 0; c < channels; ++c)
                tone.setSample (c, i, (float) (0.5 * std::sin (i * juce::MathConstants<double>::twoPi * 440 / rate)));
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (channels).withBitsPerSample (24))->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
        return file;
    };
    Player p;
    std::vector<float> heard;
    const auto run = [&] (double rate, double seconds, int outs = 2)
    {
        Audio b (outs, 128);
        for (int n = (int) (rate * seconds); n > 0; n -= 128)
        {
            b.clear();
            p.add (b.getArrayOfWritePointers(), outs, 128, rate);
            for (int i = 0; i < 128; ++i)
                heard.push_back (b.getSample (0, i));
            if (n % 1280 < 128)
                juce::Thread::sleep (1);
        }
    };
    const auto crossings = [&heard]
    {
        int n = 0;
        for (size_t i = 1; i < heard.size(); ++i)
            n += heard[i - 1] < 0 && heard[i] >= 0 ? 1 : 0;
        return n;
    };

    for (const auto& [name, rate, channels] : { std::tuple { "a.wav", 44100.0, 2 }, { "b.wav", 96000.0, 1 }, { "c.wav", 48000.0, 2 } })
    {
        const auto file = write (name, rate, channels, 2);
        heard.clear();
        check (p.play (file, 48000).isEmpty() && p.isPlaying() && p.getFile() == file, String (name) + " plays");
        juce::Thread::sleep (50);
        run (48000, 1);
        near (p.seconds(), 1, 0.02, "position");
        run (48000, 1.5);
        check (p.isPlaying(), "the file is closed by the message thread");
        p.tick();
        const auto peak = *std::max_element (heard.begin(), heard.end());
        check (! p.isPlaying() && std::abs (crossings() - 880) <= 2 && std::abs (peak - 0.5f) < 0.01f, String (rate) + " Hz: all of it, with the right pitch: " + String (crossings()) + " waves, peak " + String (peak, 3));
    }

    const auto file = write ("long.wav", 48000, 2, 20);
    p.play (file, 48000);
    juce::Thread::sleep (50);
    run (48000, 0.5);
    std::atomic<bool> ends { false };
    std::thread audio ([&]
    {
        heard.clear();
        while (! ends)
        {
            run (48000, 0.01);
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    });
    juce::Thread::sleep (30);
    p.stop();
    for (int i = 0; i < 40; ++i)
    {
        p.play (file, 48000);
        juce::Thread::sleep (i % 7);
        p.setOutput (i % 4 - 1, i % 3, 1);
        p.tick();
    }
    p.stop (folder.getChildFile ("other.wav"));
    check (p.isPlaying(), "another file goes on");
    p.stop (file.withFileExtension ("mp3"));
    check (! p.isPlaying() && p.getFile() == File(), "stopped for a file of the same name");
    juce::Thread::sleep (20);
    ends = true;
    audio.join();
    float step = 0;
    for (size_t i = 1; i < heard.size(); ++i)
        step = juce::jmax (step, std::abs (heard[i] - heard[i - 1]));
    check (std::abs (heard.back()) < 1.0e-6f, "silent afterwards");
    check (file.deleteFile(), "and the file can be deleted");

    const auto again = write ("again.wav", 48000, 2, 5);
    p.play (again, 48000);
    juce::Thread::sleep (30);
    heard.clear();
    run (44100, 0.1);
    p.tick();
    check (! p.isPlaying(), "ends when the sample rate changes");
    p.setOutput (0, 1, 1);
    p.play (again, 48000);
    juce::Thread::sleep (50);
    heard.clear();
    run (48000, 0.3, 1);
    check (std::abs (*std::max_element (heard.begin(), heard.end()) - 0.5f) < 0.01f, "a device with one channel");
    const auto before = juce::Time::getMillisecondCounter();
    p.stop();
    check (juce::Time::getMillisecondCounter() - before < 500, "stops without a running device");
    again.replaceWithText ("damaged");
    check (p.play (again, 48000).contains ("again.wav") && ! p.isPlaying(), "a damaged file");
    check (p.play (folder.getChildFile ("none.mp3"), 48000).isNotEmpty() && p.play (again, 0).isNotEmpty(), "no file, no device");

    {
        // Through the channels of an output block, along with a loud guitar.
        struct Sink : AudioSink
        {
            void push (const float* const* x, int channels, int n) noexcept override
            {
                for (int i = 0; i < n && channels > 0; ++i)
                    got.push_back (x[0][i]);
            }
            std::vector<float> got;
        };
        const auto sink = std::make_shared<Sink>();
        const auto loud = folder.getChildFile ("loud.wav");
        {
            Audio tone (2, 48000 * 5);
            tone.clear();
            juce::FloatVectorOperations::fill (tone.getWritePointer (0), 0.9f, tone.getNumSamples());
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (loud);
            juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (2).withBitsPerSample (24))->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
        }
        PluginCatalog none { File() };
        Engine e (none);
        e.prepare (48000, 128, 2, 2);
        e.setExternalBuses ({ { "Headphones", 2, sink } });
        const auto in = e.add ("input", {}), out = e.add ("output", {});
        e.connect ({ in, 0, out, 0 });
        std::vector<float> main;
        const auto play = [&] (double seconds, float guitar)
        {
            for (int n = (int) (seconds * 48000); n > 0; n -= 128)
            {
                Audio a (2, 128), b (2, 128);
                for (int c = 0; c < 2; ++c)
                    juce::FloatVectorOperations::fill (a.getWritePointer (c), guitar, 128);
                e.process (a.getArrayOfReadPointers(), 2, b.getArrayOfWritePointers(), 2, 128);
                for (int i = 0; i < 128; ++i)
                    main.push_back (b.getSample (0, i));
                if (n % 1280 < 128)
                    juce::Thread::sleep (1);
            }
        };
        const auto largestStep = [&main]
        {
            float d = 0;
            for (size_t i = 1; i < main.size(); ++i)
                d = juce::jmax (d, std::abs (main[i] - main[i - 1]));
            return d;
        };
        e.playerOutput = out;
        check (e.routePlayer(), "an output block for recordings");
        play (0.5, 0.9f);
        main.clear();
        e.player.play (loud, 48000);
        juce::Thread::sleep (50);
        play (0.5, 0.9f);
        check (main.back() < 0.99f, "both together are not too loud: " + String (main.back(), 3));
        std::atomic<bool> stopped { false };
        std::thread sound ([&] { while (! stopped) play (0.005, 0.9f); });
        e.player.stop();
        stopped = true;
        sound.join();
        play (1, 0.9f);
        check (largestStep() < 0.05f && std::abs (main.back() - 0.9f) < 0.01f, "the guitar comes back smoothly: largest step " + String (largestStep(), 3));

        auto* o = dynamic_cast<OutputProcessor*> (e.get (out));
        o->device = "Headphones";
        o->param ("level")->value = -20.0f;
        e.routingChanged();
        check (e.routePlayer(), "an output block on a second device");
        play (0.5, 0);
        main.clear();
        sink->got.clear();
        e.player.play (loud, 48000);
        juce::Thread::sleep (50);
        play (0.3, 0);
        check (std::abs (sink->got.back() - 0.09f) < 0.001f && std::abs (main.back()) < 1e-6f, "plays there, with its level: " + String (sink->got.back(), 3) + ", main " + String (main.back(), 3));
        o->param ("level")->value = 0.0f;
        o->param ("mono")->value = 1.0f;
        e.routePlayer();
        play (0.1, 0);
        check (std::abs (sink->got.back() - 0.45f) < 0.01f, "with its mono sum: " + String (sink->got.back(), 3));
        o->param ("mono")->value = 0.0f;
        const auto second = std::make_shared<Sink>();
        o->device = "Gone";
        e.setExternalBuses ({ { "Other", 2, second } });
        play (0.1, 0);
        check (! second->got.empty() && *std::max_element (second->got.begin(), second->got.end()) < 1e-6f, "never on a device that took over its channels");
        o->device = "Headphones";
        e.setExternalBuses ({ { "Headphones", 2, sink } });
        play (0.1, 0);
        check (sink->got.back() > 0.5f, "goes on when its device is back: " + String (sink->got.back(), 3));
        e.player.end();
        play (0.01, 0);
        check (std::abs (sink->got.back()) < 1e-6f, "ends at once");
        e.player.tick();
        check (! e.player.isPlaying(), "and is closed");
        e.setExternalBuses ({});
        check (! e.routePlayer(), "the second device is gone");
    }
    folder.deleteRecursively();
}

/** An engine with a looper, and an input whose value tells when it was played. */
struct LoopRig
{
    explicit LoopRig (double sampleRate = 48000, const char* kind = "looper") : rate (sampleRate)
    {
        e.prepare (rate, block, 2, 2);
        in = e.add ("input", {});
        loop = e.add (kind, {});
        out = e.add ("output", {});
        e.connect ({ in, 0, loop, 0 });
        e.connect ({ loop, 0, out, 0 });
        l().param ("live")->value = 0.0f;
        play (rate * 0.25);         // the fade after an edit, and a little history
    }
    LooperProcessor& l() { return *dynamic_cast<LooperProcessor*> (e.get (loop)); }
    /** Small, and without a repetition: noise that depends only on the time. */
    static float at (juce::int64 t)
    {
        auto x = (juce::uint32) t * 2654435761u;
        x ^= x >> 15;
        x *= 2246822519u;
        x ^= x >> 13;
        return ((float) (x & 0xffff) / 65536.0f - 0.5f) * 0.2f;
    }
    void play (double samples) { playTo (time + (juce::int64) std::llround (samples)); }
    void playTo (juce::int64 end)
    {
        while (time < end)
        {
            const auto n = (int) juce::jmin ((juce::int64) block, end - time);
            Audio a (2, n), b (2, n);
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < 2; ++c)
                    a.setSample (c, i, player ? player (time + i) : at (time + i));
            b.clear();
            e.process (a.getArrayOfReadPointers(), 2, b.getArrayOfWritePointers(), 2, n);
            for (int i = 0; i < n; ++i)
                heard.push_back (b.getSample (0, i));
            time += n;
            if (ticks)
                e.tick();
        }
    }
    void press (int track, LooperProcessor::Action a) { l().press (LooperProcessor::actionOf (track, a)); }
    /** The largest difference from what should be heard. Short fades are allowed for. */
    template <typename F> double wrong (juce::int64 from, juce::int64 to, F&& expected) const
    {
        double d = 0;
        int bad = 0;
        for (auto t = from; t < to; ++t)
            if (const auto x = std::abs ((double) heard[(size_t) t] - (double) expected (t)); x > 1.0e-4)
            {
                ++bad;
                d = juce::jmax (d, x);
            }
        return bad;
    }

    PluginCatalog catalog;
    Engine e { catalog };
    double rate;
    static constexpr int block = 480;
    NodeID in, loop, out;
    juce::int64 time = 0;
    std::vector<float> heard;
    std::function<float (juce::int64)> player;
    bool ticks = true;
};

/** Channels with several tracks. */
static void testVolumeAndCopies()
{
    PluginCatalog catalog;
    Engine e (catalog);
    e.prepare (48000, 480, 2, 2);
    const auto in = e.add ("input", {}), volume = e.add ("volume", {}), out = e.add ("output", {});
    e.connect ({ in, 0, volume, 0 });
    e.connect ({ volume, 0, out, 0 });
    std::vector<float> heard;
    const auto play = [&] (int blocks)
    {
        for (int k = 0; k < blocks; ++k)
        {
            Audio a (2, 480), b (2, 480);
            for (int c = 0; c < 2; ++c)
                juce::FloatVectorOperations::fill (a.getWritePointer (c), 0.1f, 480);
            b.clear();
            e.process (a.getArrayOfReadPointers(), 2, b.getArrayOfWritePointers(), 2, 480);
            heard.insert (heard.end(), b.getReadPointer (0), b.getReadPointer (0) + 480);
        }
        return heard.back();
    };
    auto& v = *e.get (volume);
    const auto whole = play (50);
    near (whole, 0.1, 0.001, "volume: unchanged at 0 dB");
    const auto set = [&] (const char* name, float to, double expected, const String& what)
    {
        const auto from = heard.size();
        v.param (name)->value = to;
        near (play (10), expected, 0.0005, "volume: " + what);
        float jump = 0;
        for (auto i = from; i < heard.size(); ++i)
            jump = juce::jmax (jump, std::abs (heard[i] - heard[i - 1]));
        check (jump < 0.001f, "without a click");
    };
    set ("level", -6, whole * 0.5012, "-6 dB");
    set ("level", 6, whole * 1.9953, "+6 dB");
    set ("mute", 1, 0, "muted");
    set ("level", 0, 0, "the level doesn't matter then");
    set ("mute", 0, whole, "heard again");
    set ("level", -60, 0, "silent at the lowest level");
    set ("level", -12, whole * 0.2512, "-12 dB");

    {
        // A node copies its input to any number of cables.
        const auto node = e.add ("node", {});
        check (! Engine::canBePedal (*e.get (node)), "a node is not a pedal");
        e.disconnect ({ volume, 0, out, 0 });
        v.param ("level")->value = 0.0f;
        near (play (50), 0, 1e-6, "nothing is connected");
        e.connect ({ volume, 0, node, 0 });
        play (50);
        std::vector<NodeID> ends;
        for (int i = 1; i <= 6; ++i)
        {
            const auto end = e.add ("volume", {});
            check (e.connect ({ node, 0, end, 0 }) && e.connect ({ end, 0, out, 0 }), "cable " + String (i) + " from the node");
            ends.push_back (end);
        }
        for (auto end : ends)
            e.get (end)->param ("level")->value = -20.0f;
        near (play (50), whole * 0.6, 0.001, "all six carry the whole signal");
        for (auto end : ends)
            e.remove (end, false);
        e.remove (node, true);
        e.connect ({ volume, 0, out, 0 });
        play (50);
    }

    // Every kind of block can be copied, with its settings.
    for (auto& [kind, title] : Engine::builtInKinds())
    {
        const auto id = e.add (kind, { 120, 240 });
        auto* p = e.get (id);
        for (auto& q : p->params)
            q->value = q->choices.isEmpty() ? q->min + (q->max - q->min) * (q->toggle ? 1.0f : 0.25f) : (float) (q->choices.size() - 1);
        p->bypassed = p->bypassMode != RigProcessor::Bypass::none;
        e.setCollapsed (id, true);
        const auto cables = e.getCables().size();
        const auto copy = e.paste (e.copy (id), { 500, 600 });
        auto* q = e.get (copy);
        bool same = q != nullptr && copy != id && q->kind == kind && q->bypassed == p->bypassed && q->params.size() == p->params.size() && e.isCollapsed (copy) == e.isCollapsed (id) && e.isCollapsed (id) == (kind != "node") && e.getPosition (copy) == juce::Point<int> (500, 600);
        for (size_t i = 0; same && i < p->params.size(); ++i)
            same = std::abs (p->params[i]->get() - q->params[i]->get()) < 1e-4f;
        check (same && e.getCables().size() == cables, title + ": copied with its settings");
        if (auto* s = dynamic_cast<SwitchProcessor*> (q))
            check (s != nullptr && e.switchKeys (copy) != e.switchKeys (id), "a copied switch has keys of its own");
    }

    // A board with its pedals, a capture, and the pedals of a looper.
    const auto board = e.add ("board", {});
    for (const char* kind : { "gate", "volume", "cab" })
        e.addPedal (Engine::createBuiltIn (kind), board, 9);
    e.get (e.getPedals (board)[1])->param ("level")->value = -9.0f;
    e.setCollapsed (e.getPedals (board)[2], true);
    e.setVertical (board, true);
    const auto tree = e.copy (board);
    e.remove (board, false);
    const auto second = e.paste (tree, {});
    const auto pedals = e.getPedals (second);
    check (pedals.size() == 3 && e.get (pedals[0])->kind == "gate" && e.get (pedals[2])->kind == "cab" && e.isVertical (second) && e.isCollapsed (pedals[2]) && ! e.isCollapsed (pedals[1])
             && std::abs (e.get (pedals[1])->param ("level")->get() + 9) < 0.01f, "a board comes with its pedals, also if it is gone");
    const auto nam = e.addNam (model ("wavenet.nam"), {});
    const auto namCopy = e.paste (e.copy (nam), {});
    check (dynamic_cast<NamProcessor*> (e.get (namCopy)) != nullptr && dynamic_cast<NamProcessor*> (e.get (namCopy))->getFile() == model ("wavenet.nam"), "a capture with its file");
    const auto looper = e.add ("looper2", {});
    using L = LooperProcessor;
    dynamic_cast<L*> (e.get (looper))->setKey (L::record, 4711);
    const auto looperTree = e.copy (looper);
    check (dynamic_cast<L*> (e.get (e.paste (looperTree, {})))->keyFor (L::record) == -1, "a MIDI pedal goes on controlling one looper only");
    for (auto id : e.getNodes())
        if (dynamic_cast<L*> (e.get (id)) != nullptr)
            e.remove (id, false);
    check (dynamic_cast<L*> (e.get (e.paste (looperTree, {})))->keyFor (L::record) == 4711, "a looper that was cut keeps it");
    check (e.paste (e.copy (NodeID (999999)), {}) == NodeID(), "nothing to copy");
    play (50);
    check (std::isfinite (heard.back()), "and all of it runs");
}

/** 0: off, 1: from the first recording, 2: always. */
static void setClick (LooperProcessor& l, int when)
{
    l.param ("clicking")->value = when > 0 ? 1.0f : 0.0f;
    l.param ("clicks")->value = when > 1 ? 1.0f : 0.0f;
}

/** Where recordings will end, how channels are compared, and what a review found. */
static void testLoopMarks()
{
    using L = LooperProcessor;
    using State = L::State;
    const auto picture = [] (LoopRig& r, int channel, int track = 0) { const auto all = r.l().tracksOf (channel); return track < (int) all.size() ? all[(size_t) track] : L::Picture {}; };
    const auto set = [] (LoopRig& r, const char* name, int v) { r.l().param (name)->value = (float) v; };
    const auto tap = [] (LoopRig& r, int channel, L::Action a, double samples) { r.press (channel, a); r.play (samples); };
    constexpr int beat = 24000, bar = beat * 4;

    for (const int latency : { 0, 900 })
        for (const int snap : { 1, 2 })
            for (const double bars : { 0.2, 0.9, 1.2, 1.45, 1.55, 2.3, 2.8 })
            {
                // The mark shows where the recording would end, and then where it does.
                L::roundTrip = latency;
                LoopRig r;
                set (r, "snap", snap);
                tap (r, 0, L::record, bars * bar);
                const auto before = picture (r, 0);
                const auto heard = (juce::int64) std::llround (bars * bar) - latency;
                tap (r, 0, L::record, LoopRig::block);
                const auto during = picture (r, 0);
                const bool ahead = before.stop > heard + LoopRig::block;
                r.play (bar * 1.2);
                const auto after = picture (r, 0);
                const auto what = String (bars) + " bars, snap " + String (snap) + ", latency " + String (latency) + ": ";
                check (before.stop == after.length && before.cuts == (before.stop < heard), what + "ends after " + String (before.stop / (double) beat) + " beats");
                check (! ahead || (during.stop == after.length && ! during.cuts && during.state == State::closing && during.box == before.box), what + "the mark stays while it goes on");
                check (after.stop < 0 && after.state == State::playing, what + "and then it goes");
            }
    {
        L::roundTrip = 0;
        LoopRig r;
        tap (r, 0, L::record, bar);
        check (picture (r, 0).stop < 0, "without snap there is no mark");
        tap (r, 0, L::record, beat);
        set (r, "snap", 2);
        set (r, "mode1", 2);
        tap (r, 0, L::record, bar * 0.7);       // from the next bar on
        const auto p = picture (r, 0, 1);
        check (p.state == State::recording && p.stop > 0 && p.stop <= p.box, "another track has one");
        set (r, "mode1", 0);
        tap (r, 0, L::record, 10);
        r.play (bar * 2.2);
        tap (r, 0, L::record, bar * 0.8);
        check (picture (r, 0, 1).state == State::dubbing && picture (r, 0, 1).stop > 0, "and a layer");
    }

    // The same stripe is below the position in all channels, whatever their lengths are.
    for (const int snap : { 0, 2 })
    {
        LoopRig r;
        set (r, "snap", snap);
        tap (r, 0, L::record, bar * 4 + (snap == 0 ? 7000 : 0));
        tap (r, 0, L::record, bar * 2);
        check (picture (r, 0).stripe == 0, "one channel has no stripes");
        tap (r, 1, L::record, bar * 2 + (snap == 0 ? 3000 : 0));
        tap (r, 1, L::record, bar * 1.5);
        tap (r, 2, L::record, bar * 3 + (snap == 0 ? 11000 : 0));
        tap (r, 2, L::record, bar * 1.5);
        int same = 0, all = 0;
        for (int i = 0; i < 200; ++i)
        {
            r.play (9973);
            std::set<juce::int64> kinds;
            for (int c = 0; c < 3; ++c)
                kinds.insert ((picture (r, c).phase + picture (r, c).position) / picture (r, c).stripe % 4);
            same += kinds.size() == 1 ? 1 : 0;
            ++all;
        }
        check (same == all, "snap " + String (snap) + ": the same stripe sounds in all channels: " + String (same) + " of " + String (all));
        check (snap == 0 || picture (r, 0).stripe == bar, "a stripe is a bar");
        r.l().press (L::stopAll);
        r.play (bar);
        const auto still = picture (r, 1).phase;
        r.play (bar * 2);
        check (picture (r, 1).phase == still, "when all is silent, they stay");
        r.l().press (L::stopAll);
        r.play (480);
        check (picture (r, 1).phase == still, "and are right when it starts again");
    }

    {
        // The click is switched with its button or a pedal.
        LoopRig r;
        r.player = [] (juce::int64) { return 0.0f; };
        set (r, "click", 0);
        r.l().param ("clicks")->value = 1.0f;
        const auto loud = [&] { const auto from = r.heard.size(); r.play (beat * 2); return *std::max_element (r.heard.begin() + (long) from, r.heard.end()) > 0.1f; };
        check (! loud(), "the click is off");
        r.l().setKey (L::toggleClick, 2 << 16 | 1 << 8 | 75);
        L::midi.add (juce::MidiMessage::controllerEvent (1, 75, 127));
        check (loud() && r.l().clicks(), "a pedal turns it on");
        L::midi.add (juce::MidiMessage::controllerEvent (1, 75, 127));
        r.play (beat);
        check (! loud() && ! r.l().clicks(), "and off");
        set (r, "click", -60);
        r.l().switchClick();
        check (loud(), "on, it can be heard");
        r.l().press (L::clear);
        r.l().param ("clicks")->value = 0.0f;
        tap (r, 0, L::record, beat * 4 + 3000);
        r.l().switchClick();
        tap (r, 0, L::record, beat);
        check (picture (r, 0).length == beat * 4, "turned off during a recording, the loop is still whole beats long");
    }

    // Longer than five minutes in whole rounds: says so, and keeps what fits.
    {
        LoopRig r (8000);
        r.player = [] (juce::int64) { return 0.1f; };
        set (r, "mode1", 2);
        tap (r, 0, L::record, 8000 * 110);
        tap (r, 0, L::record, 8000);
        tap (r, 0, L::record, 8000 * 225);
        check (picture (r, 0, 1).length == picture (r, 0).length * 2 && r.l().errorText().isNotEmpty(), "a track that gets too long ends with its round: " + r.l().errorText());
    }

    // Moved to a channel that is being recorded.
    {
        LoopRig r (48000, "looper2");
        r.player = [] (juce::int64) { return 0.1f; };
        tap (r, 0, L::record, bar);
        tap (r, 0, L::record, beat);
        tap (r, 0, L::play, beat);
        tap (r, 1, L::record, beat);
        r.l().moveTrack (picture (r, 0).slot, 1);
        r.play (beat);
        tap (r, 1, L::record, beat * 2);
        check (r.l().tracksOf (1).size() == 2 && picture (r, 1, 0).state == State::playing && picture (r, 1, 1).state == State::playing, "a track that comes to a recording plays with it");
        near (r.heard.back(), 0.2, 0.01, "both are heard");
    }

    // One round of a loop that is not whole beats long stays one.
    for (const int snap : { 1, 2 })
    {
        LoopRig r;
        set (r, "mode1", 2);
        const auto start = r.time;
        r.press (0, L::record);
        r.playTo (start + 187200);
        r.press (0, L::record);
        r.playTo (start + 187200 * 2);
        set (r, "snap", snap);
        r.press (0, L::record);
        r.playTo (start + 187200 * 3);
        r.press (0, L::record);
        r.play (bar * 2);
        check (r.l().tracksOf (0).size() == 2 && picture (r, 0, 1).length == picture (r, 0).length, "snap " + String (snap) + ": one round is one round");
    }

    // A layer that is ended and begun again before the bar is over is there only once.
    for (const int latency : { 0, 500 })
    {
        L::roundTrip = latency;
        LoopRig r;
        r.player = [] (juce::int64) { return 0.1f; };
        set (r, "snap", 2);
        tap (r, 0, L::record, bar * 4);
        tap (r, 0, L::record, bar * 1.1);
        for (int i = 0; i < 3; ++i)
            tap (r, 0, L::record, bar * 0.1);
        tap (r, 0, L::record, bar * 5);
        float most = 0;
        for (auto t = r.heard.size() - bar * 4; t < r.heard.size(); ++t)
            most = juce::jmax (most, r.heard[t]);
        near (most, 0.2, 0.011, "latency " + String (latency) + ": one layer, not two");
    }

    // Stopped and started before a recording is complete: no click at the bar.
    {
        L::roundTrip = 500;
        LoopRig r;
        r.player = [] (juce::int64) { return 0.2f; };
        set (r, "snap", 2);
        set (r, "level1", -60);
        tap (r, 0, L::record, bar * 2);
        tap (r, 0, L::record, bar * 2);
        tap (r, 1, L::record, bar * 1.6);
        tap (r, 1, L::play, bar * 0.15);
        const auto from = r.heard.size();
        tap (r, 1, L::play, bar * 1.5);
        float jump = 0;
        for (auto t = from; t < r.heard.size(); ++t)
            jump = juce::jmax (jump, std::abs (r.heard[t] - r.heard[t - 1]));
        check (jump < 0.01f && r.heard.back() > 0.15f, "no click when it starts: " + String (jump, 4));
        L::roundTrip = 0;
    }

    // Selected with a pedal while each input has its own channel; and undo leaves the choice alone.
    {
        LoopRig r;
        set (r, "live", 2);
        r.l().press (L::selects (1));
        r.play (480);
        check (r.l().selectedChannel() == 1 && r.l().param ("live")->get() == 1.0f, "selecting a channel has an effect");
        r.e.beginEdit();
        set (r, "snap", 1);
        r.l().press (L::selects (2));
        r.play (480);
        r.e.undo();
        check (r.l().selectedChannel() == 2 && r.l().param ("snap")->get() == 0, "undo doesn't select another channel");
    }

    // A layer that is interrupted is still worth asking about.
    {
        LoopRig r;
        tap (r, 0, L::record, bar);
        tap (r, 0, L::record, beat);
        const auto folder = juce::File::createTempFile (".marks");
        juce::Array<juce::File> written;
        check (r.l().saveLoops (folder, {}, written).isEmpty() && ! r.l().hasUnsavedLoops(), "saved");
        folder.deleteRecursively();
        tap (r, 0, L::record, bar);
        r.e.prepare (48000, LoopRig::block, 2, 2);
        check (r.l().hasUnsavedLoops(), "not with the layer");
    }

    // Stopped before the bar is over, and begun again at once: everything starts from the beginning,
    // and what was still being recorded before doesn't get anything of it.
    for (const int latency : { 0, 900 })
        for (const int mode : { 0, 1, 2 })
            for (const bool first : { false, true })            // the first recording is stopped, or a second one
                for (const int way : { 0, 1, 2 })               // started by rec itself, with play, or with "play all"
                {
                    L::roundTrip = latency;
                    LoopRig r;
                    juce::int64 pulse = -1;
                    r.player = [&pulse, latency] (juce::int64 t) { return t == pulse + latency ? 0.5f : 0.0f; };       // played in time with what is heard
                    set (r, "snap", 2);
                    int length = 12;
                    if (! first)
                    {
                        tap (r, 0, L::record, bar * 4);
                        tap (r, 0, L::record, bar * 4);
                        length = 16;
                    }
                    set (r, "mode1", mode);
                    tap (r, 0, L::record, beat * 10.5);
                    tap (r, 0, L::play, beat * 0.3);
                    auto start = r.time;
                    if (way == 1)
                        tap (r, 0, L::play, beat * 0.3);
                    else if (way == 2)
                    {
                        r.l().press (L::stopAll);
                        r.play (beat * 0.3);
                    }
                    pulse = start + beat;
                    tap (r, 0, L::record, beat * 3.5);
                    tap (r, 0, L::record, beat * length * 2 + bar);
                    juce::StringArray found;
                    for (auto t = start + beat * length; t < start + beat * length * 2; ++t)
                        if (std::abs (r.heard[(size_t) t]) > 0.2f)
                            found.add (String ((double) (t - start - beat * length) / beat, 3));
                    check (found.joinIntoString (" ") == "1.000", "latency " + String (latency) + ", mode " + String (mode) + ", first " + String ((int) first) + ", way " + String (way)
                                                                     + ": begun again, a note is there once, on its beat: " + found.joinIntoString (" "));
                }
    L::roundTrip = 0;

    // A longer track comes to a first recording: one time line for both.
    {
        LoopRig r;
        set (r, "snap", 2);
        tap (r, 0, L::record, bar * 4);
        tap (r, 0, L::record, bar * 1.5);
        tap (r, 1, L::record, bar * 0.9);
        r.l().moveTrack (picture (r, 0).slot, 1);
        r.play (beat);
        const auto a = picture (r, 1, 0), b = picture (r, 1, 1);
        check (r.l().tracksOf (1).size() == 2 && a.box == b.box && std::abs (a.position - b.position) < 1000, "the recording and the track that was moved to it have the same position");
        const auto& recording = a.state == State::recording ? a : b;
        check (recording.stop > recording.position - beat * 2 && recording.stop < recording.position + beat * 2, "and the mark is near it");
    }

    // Loops that are shorter than what recordings snap to.
    for (const int beats : { 1, 2, 3 })
    {
        LoopRig r;
        set (r, "snap", 1);
        tap (r, 0, L::record, beat * beats);
        tap (r, 0, L::record, beat * (8 - beats));      // until a bar begins
        set (r, "snap", 2);
        set (r, "mode1", 2);
        tap (r, 0, L::record, beat * 1.4);
        const auto p = picture (r, 0, 1);
        const auto ahead = p.stop - p.position;
        tap (r, 0, L::record, 480);
        const auto q = picture (r, 0, 1);
        check (p.box >= beat * 4 && ahead > beat && q.stop - q.position > 0 && std::abs (q.stop - q.position - ahead + 480) < 1000, String (beats) + " beats: the mark has room and stays");
        r.play (bar * 2);
        r.l().press (L::clear);
        r.play (4800);
        // A layer on it ends where the mark says.
        set (r, "snap", 1);
        tap (r, 0, L::record, beat * beats);
        tap (r, 0, L::record, beat * (8 - beats));      // until a bar begins
        set (r, "snap", 2);
        set (r, "mode1", 0);
        tap (r, 0, L::record, beat * 5.7);
        const auto layer = picture (r, 0);
        tap (r, 0, L::record, 480);
        const auto closing = picture (r, 0);
        check (closing.stop < 0 ? layer.cuts : closing.stop == layer.stop, String (beats) + " beats: a layer, too");
    }

    // A recording that is removed makes room for another one.
    {
        LoopRig r;
        set (r, "mode1", 2);
        for (int i = 0; i < L::maxTracks - 1; ++i)
        {
            tap (r, 0, L::record, 9600);
            tap (r, 0, L::record, 4800);
        }
        tap (r, 0, L::record, 9600);
        const auto all = r.l().tracksOf (0);
        check (all.size() == (size_t) L::maxTracks, "sixteen tracks");
        r.l().removeTrack (all.back().slot);
        r.play (4800);
        tap (r, 1, L::record, 9600);
        check (r.l().tracksOf (1).size() == 1 && r.l().errorText().isEmpty(), "one is removed while it is recorded, and there is room again");
    }

    // The click was one choice for a while.
    for (const int old : { 0, 1, 2 })
    {
        LooperProcessor a, b;
        juce::ValueTree t ("block");
        a.writeState (t, false);
        t.removeProperty ("p_clicking", nullptr);
        t.setProperty ("p_clicks", old, nullptr);
        b.readState (t);
        check (b.clicks() == (old > 0) && b.param ("clicks")->on() == (old == 2), "click " + String (old) + " of an older rig");
    }

    // Bars that are counted before the recording. Whoever plays in time with the clicks is in time with the loop.
    const auto clicksIn = [] (const LoopRig& r, juce::int64 from, juce::int64 to)
    {
        std::vector<juce::int64> found;
        for (auto t = from; t < to; ++t)
            if (std::abs (r.heard[(size_t) t]) > 0.004f && (found.empty() || t - found.back() > 4800))
                found.push_back (t);
        return found;
    };
    for (const int latency : { 0, 900 })
        for (const int choice : { 1, 2, 3 })
            for (const int click : { 0, 1, 2 })
                for (const int snap : { 0, 2 })
                {
                    L::roundTrip = latency;
                    LoopRig r;
                    juce::int64 first = std::numeric_limits<juce::int64>::max();
                    r.player = [&first, latency] (juce::int64 t) { return t == first + latency || t == first + latency + 24000 * 3 ? 0.5f : 0.0f; };
                    set (r, "start", (float) choice);
                    set (r, "snap", (float) snap);
                    set (r, "click", -30);
                    setClick (r.l(), click);
                    r.play (beat * 1.37);
                    const auto pressed = r.time;
                    const auto count = bar << (choice - 1);
                    const auto origin = click == 2 ? [&] { const auto all = clicksIn (r, pressed - beat, pressed); return all.empty() ? pressed : all.front(); }() : pressed;
                    r.press (0, L::record);
                    r.play (480);
                    const auto left = r.l().countsDown();
                    const auto wait = picture (r, 0).wait;
                    first = r.time + wait;
                    const auto what = "latency " + String (latency) + ", choice " + String (choice) + ", click " + String (click) + ", snap " + String (snap) + ": ";
                    check (click == 2 ? first - pressed - count >= -beat / 2 && first - pressed - count <= bar && (first - origin + 40) % beat < 80 : first == pressed + count, what + "begins after the bars: " + String ((double) (first - pressed) / beat, 3));
                    check (left == (int) ((wait + beat - 1) / beat), what + String (left) + " beats left");
                    r.playTo (first);
                    const auto all = clicksIn (r, pressed + (click == 2 ? beat : 0), first);
                    bool even = (juce::int64) all.size() >= (first - pressed) / beat - 1;
                    for (auto t : all)
                        even = even && (first - t) % beat >= 0 && std::min ((first - t) % beat, beat - (first - t) % beat) < 40;
                    check (even, what + "a click on each beat: " + String ((int) all.size()));
                    r.playTo (first + latency + bar * 2 + (juce::int64) (beat * 0.2));
                    check (click > 0 || clicksIn (r, first + 480, r.time).empty(), what + "no clicks any more if they are off");
                    r.press (0, L::record);
                    r.play (bar * 7);
                    juce::StringArray found;
                    for (auto t = first + bar * 4; t < first + bar * 6; ++t)
                        if (std::abs (r.heard[(size_t) t]) > 0.3f)
                            found.add (String ((double) (t - first - bar * 4) / beat, 4));
                    check (found.joinIntoString (" ") == "0.0000 3.0000" && picture (r, 0).length == bar * 2, what + "what was played with beat 1 is at the beginning: " + found.joinIntoString (" "));
                }
    L::roundTrip = 0;

    // It can be cancelled while it counts.
    for (const int action : { L::actionOf (0, L::record), L::actionOf (0, L::play), L::actionOf (0, L::clear), (int) L::stopAll })
        for (const bool loops : { false, true })
        {
            LoopRig r;
            if (loops)
            {
                tap (r, 0, L::record, bar);
                tap (r, 0, L::record, beat);
                tap (r, 0, L::play, beat);
            }
            set (r, "start", 2);
            set (r, "mode1", action % 2 == 0 ? 2.0f : 0.0f);
            tap (r, 0, L::record, beat * 2.5);
            const bool counted = r.l().countsDown() == 6;
            r.l().press (action);
            r.play (4800);
            const auto from = r.time;
            r.play (bar * 3);
            double loudest = 0;
            for (auto t = from; t < r.time; ++t)
                loudest = juce::jmax (loudest, (double) std::abs (r.heard[(size_t) t]));
            check (counted && r.l().countsDown() == 0 && loudest < 1.0e-6 && (int) r.l().tracksOf (0).size() == (loops && action != L::actionOf (0, L::clear) ? 1 : 0),
                   String (action) + (loops ? " with a loop" : "") + ": cancelled, and nothing plays: " + String (loudest, 5));
        }

    // Loops that were stopped begin with the recording, and the layer is in time with them.
    for (const int mode : { 0, 1, 2 })
        for (const int snap : { 0, 2 })
        {
            L::roundTrip = 700;
            LoopRig r;
            juce::int64 zero = r.time, pulse = -1;
            r.player = [&zero, &pulse] (juce::int64 t) { return t == zero + 700 + 24000 || t == pulse + 700 ? 0.5f : 0.0f; };
            set (r, "start", 1);
            set (r, "snap", (float) snap);
            tap (r, 0, L::record, bar * 3 + 700);
            zero += bar;
            tap (r, 0, L::clear, 4800);
            zero = r.time + bar;
            tap (r, 0, L::record, bar * 3 + 700);
            tap (r, 0, L::record, bar);
            tap (r, 0, L::play, beat * 1.3);
            set (r, "mode1", (float) mode);
            const auto pressed = r.time;
            pulse = pressed + bar + beat * 2;
            tap (r, 0, L::record, 480);
            check (r.l().hasUnsavedLoops() && r.l().countsDown() == 4, "mode " + String (mode) + ": counts, and the loop isn't forgotten");
            r.playTo (pressed + bar * 3 + 700);
            tap (r, 0, L::record, bar * 5);
            juce::StringArray found;
            for (auto t = pressed + 4800; t < pressed + bar * 7; ++t)
                if (std::abs (r.heard[(size_t) t]) > 0.3f)
                    found.add (String ((double) (t - pressed - bar) / beat, 3));
            const auto expected = mode == 1 ? "1.000 10.000 18.000" : "1.000 9.000 10.000 17.000 18.000";
            check (found.joinIntoString (" ") == expected, "mode " + String (mode) + ", snap " + String (snap) + ": the loop and the layer: " + found.joinIntoString (" "));
            L::roundTrip = 0;
        }

    // With another channel: together if it is counted, too, and on a bar if it plays.
    {
        LoopRig r;
        set (r, "start", 2);
        set (r, "snap", 2);
        tap (r, 0, L::record, bar * 0.7);
        tap (r, 1, L::record, 480);
        check (picture (r, 0).wait == picture (r, 1).wait && picture (r, 0).wait > 0, "two channels begin together");
        r.play (bar * 4);
        check (picture (r, 0).filled == picture (r, 1).filled && picture (r, 0).filled > bar, "and record together");
        tap (r, 0, L::record, 480);
        tap (r, 1, L::record, bar * 2.3);
        tap (r, 2, L::record, 480);
        const auto wait = picture (r, 2).wait;
        check (wait > bar * 2 - beat / 2 - 480 && wait <= bar * 3, "the third one waits for its bars: " + String ((double) wait / beat, 2));
        r.play (bar * 3.5);
        check (picture (r, 2).bar == 0, "and begins with a bar");
        // In a channel that plays, there is nothing to wait for.
        tap (r, 0, L::record, bar);
        check (picture (r, 0).wait == 0 && r.l().countsDown() == 0 && r.l().show (0).state == State::dubbing, "a layer on a loop that plays begins at once");
    }

    // Recordings that begin while the user interface is busy.
    {
        LoopRig r (48000, "looper1");
        set (r, "mode1", 2);
        r.ticks = false;
        for (int i = 0; i < 3; ++i)
        {
            tap (r, 0, L::record, beat);
            tap (r, 0, L::record, beat);
        }
        check (r.l().tracksOf (0).size() == 3, "three tracks without a tick");
    }
}

/** Bars are counted in one channel while something else happens to it or to another one. */
static void testCounting()
{
    using L = LooperProcessor;
    using State = L::State;
    L::roundTrip = 0;
    constexpr int beat = 24000, bar = beat * 4;
    const auto picture = [] (LoopRig& r, int channel, int track = 0) { const auto all = r.l().tracksOf (channel); return track < (int) all.size() ? all[(size_t) track] : L::Picture {}; };
    const auto set = [] (LoopRig& r, const char* name, int v) { r.l().param (name)->value = (float) v; };
    const auto tap = [] (LoopRig& r, int channel, L::Action a, double samples) { r.press (channel, a); r.play (samples); };
    const auto loudest = [] (const LoopRig& r, juce::int64 from, juce::int64 to) { float v = 0; for (auto t = from; t < to; ++t) v = juce::jmax (v, std::abs (r.heard[(size_t) t])); return v; };
    const auto steady = [&] (LoopRig& r) { r.player = [] (juce::int64) { return 0.1f; }; set (r, "click", -60); };     // a loop is then heard as 0.1
    /** Channel 1 with a loop that is stopped. */
    const auto stopped = [&] (LoopRig& r, int mode, int start)
    {
        steady (r);
        tap (r, 0, L::record, bar);
        tap (r, 0, L::record, beat);
        tap (r, 0, L::play, beat * 1.3);
        set (r, "mode1", mode);
        set (r, "start", start);
    };

    // The next channel counts while one is being recorded: that one goes on as usual.
    for (const bool layer : { false, true })
    {
        LoopRig r;
        if (layer)
            stopped (r, 0, 1);
        else
            steady (r);
        set (r, "start", 1);
        tap (r, 0, L::record, bar + beat * 5.9);
        set (r, "start", 3);
        tap (r, 1, L::record, beat * 2);
        check (r.l().countsDown() > 0 && picture (r, 0).wait == 0 && picture (r, 1).wait > 0, String (layer ? "a layer" : "a loop") + ": only the other channel waits");
        tap (r, 0, L::record, beat * 3);
        check (picture (r, 0).state == State::playing, "and when the recording ends, it plays");
        check (loudest (r, r.time - beat, r.time) > 0.09f, "and is heard");
        check (r.l().countsDown() > 0, "the other one still counts");
    }

    // On a bar of what is still being recorded, although nothing snaps.
    for (const double into : { 0.3, 2.3, 5.7 })
    {
        LoopRig r;
        steady (r);
        set (r, "start", 1);
        const auto first = r.time + bar;
        tap (r, 0, L::record, bar + beat * into);
        r.press (1, L::record);
        r.play (LoopRig::block);
        const auto begins = r.time + picture (r, 1).wait - first;
        check (picture (r, 1).wait > 0 && begins % bar == 0, "pressed " + String (into) + " beats into a recording: begins " + String ((double) begins / beat, 3) + " beats after it");
    }

    // On a bar of what is playing, although it was started by hand at another time than the loop before it.
    {
        LoopRig r;
        steady (r);
        set (r, "start", 1);
        for (int c = 0; c < 2; ++c)
        {
            tap (r, c, L::record, bar + beat * (4 + c));
            r.play (bar * 2);
            tap (r, c, L::record, beat);
        }
        r.l().press (L::stopAll);
        r.play (beat * 1.1);
        tap (r, 0, L::play, beat * 2.4);
        const auto second = r.time;
        tap (r, 1, L::play, beat);
        tap (r, 0, L::play, beat * 1.2);
        r.press (0, L::record);
        r.play (LoopRig::block);
        const auto begins = r.time + picture (r, 0, 0).wait - second;
        check (picture (r, 0, 0).wait > 0 && begins % bar == 0, "begins " + String ((double) begins / beat, 3) + " beats after the loop that is heard");
    }

    // A track that was added by hand between the beats doesn't say where the bars begin.
    for (const int way : { 0, 1, 2, 3, 4 })
    {
        LoopRig r;
        steady (r);
        set (r, "start", 1);
        const auto first = r.time + bar;
        tap (r, 0, L::record, bar * 3);
        tap (r, 0, L::record, bar + beat * 1.3);
        const auto slot = picture (r, 0).slot;
        set (r, "mode1", 2);
        tap (r, 0, L::record, bar);
        tap (r, 0, L::record, bar * 3);
        check (r.l().tracksOf (0).size() == 2, "two tracks");
        if (way == 1 || way == 4)
            r.l().removeTrack (slot);
        if (way == 2 || way == 3)
            r.l().moveTrack (slot, way == 2 ? 0 : 2);
        r.play (beat * 1.1);
        const auto changed = r.time;
        const auto ratio = way == 4 ? 44100 / 48000.0 : 1.0;
        if (way == 4)
            r.e.prepare (44100, LoopRig::block, 2, 2);
        r.press (1, L::record);
        r.play (LoopRig::block);
        const auto begins = (double) (changed - first) * ratio + (double) (r.time - changed + picture (r, 1).wait);
        const auto off = std::remainder (begins, bar * ratio);
        const char* ways[] = { "nothing else", "the first one removed", "moved to the bottom", "moved to another channel", "removed, and another sample rate" };
        check (picture (r, 1).wait > 0 && std::abs (off) < (way == 4 ? 4 : 0.5), String (ways[way]) + ": begins " + String (off / beat, 3) + " beats after a bar");
    }

    // The audio is restarted when the counted recording has just begun: what plays goes on.
    for (const int snap : { 0, 1, 2 })
        for (const int mode : { 0, 1, 2 })
        {
            LoopRig r;
            stopped (r, mode, 1);
            set (r, "snap", snap);
            tap (r, 0, L::record, LoopRig::block);
            check (r.l().countsDown() > 0, "counts");
            for (int i = 0; i < 1000 && r.l().countsDown() > 0; ++i)
                r.play (LoopRig::block);
            r.play (beat * 0.2);
            r.e.prepare (48000, LoopRig::block, 2, 2);
            r.play (beat);
            check (loudest (r, r.time - beat / 2, r.time) > 0.09f, "snap " + String (snap) + ", mode " + String (mode) + ": the loop plays on after a restart");
        }

    // A loop that is moved while bars are counted doesn't play into them.
    {
        LoopRig r;
        stopped (r, 2, 2);
        const auto slot = picture (r, 0).slot;
        tap (r, 0, L::record, beat * 2.5);
        r.l().moveTrack (slot, 1);
        auto from = r.time;
        r.play (beat * 5);
        check (r.l().tracksOf (1).size() == 1 && loudest (r, from, r.time) < 0.02f && r.l().countsDown() > 0, "moved away from a channel that counts, a loop stays silent");
    }
    {
        LoopRig r;
        stopped (r, 2, 2);
        tap (r, 1, L::record, beat * 2.5);
        r.l().moveTrack (picture (r, 0).slot, 1);
        const auto from = r.time;
        r.play (beat * 5);
        check (r.l().tracksOf (1).size() == 2 && loudest (r, from, r.time) < 0.02f && r.l().countsDown() > 0, "moved to a channel that counts, it waits");
        r.play (beat * 2);
        check (loudest (r, r.time - beat, r.time) > 0.09f, "and starts with the recording");
    }

    // Whatever ends the count also ends what was waiting for it.
    for (const int way : { 0, 1, 2, 3 })
    {
        LoopRig r;
        stopped (r, way == 3 ? 0 : 2, 2);
        tap (r, 0, L::record, beat * 2.5);
        const auto from = r.time;
        if (way == 0)
        {
            int removed = 0;
            for (auto& p : r.l().tracksOf (0))
                if (p.wait > 0 && (p.state == State::waiting || p.state == State::recording))
                {
                    r.l().removeTrack (p.slot);
                    ++removed;
                }
            check (removed == 1, "one track waits");
        }
        if (way == 1)
            r.e.prepare (48000, LoopRig::block, 2, 2);
        if (way == 2)
            r.e.prepare (44100, LoopRig::block, 2, 2);
        if (way == 3)
            r.e.prepare (48000, 64, 2, 2);
        r.play (bar * 3);
        const char* ways[] = { "the waiting track is removed", "the audio is restarted", "at another rate", "with a layer waiting" };
        check (loudest (r, from, r.time) < 0.02f && r.l().countsDown() == 0 && picture (r, 0).state == State::stopped, String (ways[way]) + ": nothing starts later: " + String (loudest (r, from, r.time)));
    }

    // No track is left: nothing starts either.
    {
        LoopRig r;
        steady (r);
        set (r, "mode1", 2);
        for (int i = 0; i < L::maxTracks; ++i)
        {
            tap (r, 0, L::record, 9600);
            tap (r, 0, L::record, 9600);
        }
        tap (r, 0, L::play, beat);
        set (r, "start", 1);
        const auto from = r.time;
        tap (r, 0, L::record, bar * 2);
        check (r.l().tracksOf (0).size() == (size_t) L::maxTracks && r.l().errorText().isNotEmpty() && loudest (r, from, r.time) < 0.02f, "all tracks are in use: says so and stays silent");
    }
}

static void testTracks()
{
    testLoopMarks();
    testCounting();
    testVolumeAndCopies();
    using L = LooperProcessor;
    using State = L::State;
    L::roundTrip = 0;
    constexpr int seam = 240;
    const auto stateOf = [] (LoopRig& r, int channel) { return r.l().show (channel).state; };
    const auto setMode = [] (LoopRig& r, int channel, L::Mode m) { r.l().param ("mode" + String (channel + 1))->value = (float) m; };
    const auto record = [] (LoopRig& r, int channel, double samples)
    {
        r.press (channel, L::record);
        r.play (samples);
        r.press (channel, L::record);
    };

    for (const auto& [kind, n] : { std::pair { "looper1", 1 }, { "looper2", 2 }, { "looper", 4 } })
    {
        LoopRig r (48000, kind);
        auto& l = r.l();
        check (l.channels == n && l.numInPorts == n && l.numOutPorts == n + 1 && l.param ("level" + String (n)) != nullptr && l.param ("level" + String (n + 1)) == nullptr, l.title + ": ports and controls");
        for (int i = 0; i < 4; ++i)
            r.press (i, L::record);
        r.play (24000);
        int sounding = 0;
        for (int i = 0; i < 4; ++i)
            sounding += stateOf (r, i) == State::recording ? 1 : 0;
        check (sounding == n, "records in " + String (sounding) + " channels");
        r.l().press (L::stopAll);
        r.play (4800);
        setClick (r.l(), 2);
        r.l().param ("click")->value = 0.0f;
        r.play (48000);
        check (*std::max_element (r.heard.end() - 24000, r.heard.end()) > 0.5f, "the click is heard without a cable at C");
        const auto rig = r.e.save();
        r.e.load (rig);
        check (dynamic_cast<L*> (r.e.get (r.e.getNodes()[1])) != nullptr && dynamic_cast<L*> (r.e.get (r.e.getNodes()[1]))->channels == n, "is the same after loading");
    }

    for (const int latency : { 0, 900 })
    {
        // A short part, a part across the end of the loop, and one that is longer than it.
        L::roundTrip = latency;
        const String name = " (latency " + String (latency) + ")";
        LoopRig r;
        setMode (r, 0, L::Mode::overtrack);
        const auto start = r.time;
        record (r, 0, 96000);
        struct Part { juce::int64 from, length, rounds; };
        std::vector<Part> parts { { start, 96000, 1 } };
        const auto expected = [&] (juce::int64 t)
        {
            float sum = 0;
            for (auto& p : parts)
                if (const auto at = (t + latency - p.from) % (p.rounds * 96000); at < p.length)
                    sum += LoopRig::at (p.from + at);
            return sum;
        };
        const auto add = [&] (juce::int64 from, juce::int64 length, juce::int64 rounds, const String& what)
        {
            r.playTo (from);
            r.press (0, L::record);
            r.play (480);
            check (stateOf (r, 0) == State::recording && r.l().tracksOf (0).size() == parts.size() + 1, what + name);
            r.playTo (from + length);
            r.press (0, L::record);
            parts.push_back ({ from, juce::jmin (length, rounds * 96000), rounds });
            r.play (4800 + latency);
            const auto since = r.time;
            r.play (96000 * 4);
            const auto bad = r.wrong (since, r.time, expected);
            check (stateOf (r, 0) == State::playing && bad <= seam * 2 * 4 * (double) parts.size(), "all tracks play together: " + String (bad) + " other samples");
        };
        add (start + 96000 * 2 + 24000, 24000, 1, "a second track");
        add (start + 96000 * 8 + 72000, 48000, 1, "across the end of the loop");
        add (start + 96000 * 14, 150000, 2, "longer than the loop");
        add (start + 96000 * 21, 96000 + 9600, 1, "ended a fifth of a second late");
        const auto all = r.l().tracksOf (0);
        check (all.size() == 5 && all[0].length == 96000 && all[3].length == 192000 && all[4].length == 96000, "five tracks, one of them twice as long");

        // Drawn on one time line.
        bool same = true;
        for (auto& p : all)
            same = same && p.box == 192000 && std::abs (p.position - all[0].position) <= 1;
        check (same, "on one time line");
        const auto& part = all[1];
        check (r.l().peakOf (part, 26000, 46000) > 0.05f && r.l().peakOf (part, 50000, 94000) == 0 && r.l().peakOf (part, 2000, 22000) == 0 && r.l().peakOf (part, 96000 + 26000, 96000 + 46000) > 0.05f,
               "the second one is at its beat, in both rounds");
        check (r.l().peakOf (all[3], 2000, 148000) > 0.05f && r.l().peakOf (all[3], 153000, 190000) == 0, "the long one begins at the beginning");

        // As files, they begin together.
        const auto folder = File::createTempFile (".tracks");
        juce::Array<File> written;
        check (r.l().saveLoops (folder, {}, written).isEmpty() && written.size() == 5 && written[1].getFileName().endsWith ("loop 1-2.wav"), "each track is a file: " + (written.size() > 1 ? written[1].getFileName() : String()));
        if (written.size() == 5)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (written[1]), true));
            Audio file (2, 96000);
            check (reader != nullptr && reader->lengthInSamples == 96000, "as long as the loop");
            reader->read (&file, 0, 96000, 0, true, true);
            check (file.getMagnitude (0, 24000 - seam) == 0 && std::abs (file.getSample (0, 30000) - LoopRig::at (parts[1].from + 6000)) < 1e-6f, "with silence before the part");
        }
        folder.deleteRecursively();

        // Silence, and from the beginning again.
        r.l().press (L::stopAll);
        r.play (30000);
        r.l().press (L::stopAll);
        const auto again = r.time;
        r.play (96000 * 2);
        parts[1].from = start + 24000;
        const auto bad = r.wrong (again + seam, r.time, [&] (juce::int64 t)
        {
            const auto p = t - again;
            float sum = 0;
            for (auto& q : { Part { start, 96000, 1 }, Part { start + 96000 * 2 + 24000, 24000, 1 }, Part { start + 96000 * 8 + 72000, 48000, 1 }, Part { start + 96000 * 14, 150000, 2 }, Part { start + 96000 * 21, 96000, 1 } })
                if (const auto at = (p - (q.from - start) % 96000 + q.rounds * 96000) % (q.rounds * 96000); at < q.length)
                    sum += LoopRig::at (q.from + at);
            return sum;
        });
        check (bad <= seam * 20, "stopped and started, still in place: " + String (bad) + " other samples");
        check (r.l().tracksOf (0)[0].position == (r.time - again) % 192000, "from the beginning of the time line");
        L::roundTrip = 0;
    }

    {
        // On the beat: early and late presses.
        LoopRig r;
        setMode (r, 0, L::Mode::overtrack);
        r.l().param ("snap")->value = 1.0f;
        const auto start = r.time;
        record (r, 0, 96000);
        r.playTo (start + 96000 * 2 + 24000 + 3000);        // late: from beat 2
        record (r, 0, 24000 + 2000);                        // late: until beat 3
        r.play (480);
        r.playTo (start + 96000 * 4 - 4800);
        const auto bad = r.wrong (start + 96000 * 3 + seam, r.time, [&] (juce::int64 t)
        {
            const auto p = (t - start) % 96000;
            return LoopRig::at (start + p) + (p >= 24000 && p < 48000 ? LoopRig::at (start + 96000 * 2 + p) : 0.0f);
        });
        check (bad <= seam * 4, "a track of one beat: " + String (bad) + " other samples");
        check (r.l().tracksOf (0)[1].beats == 4, "in a loop of four");
        r.playTo (start + 96000 * 4 - 3000);                // early: waits
        r.press (0, L::record);
        r.play (480);
        check (stateOf (r, 0) == State::waiting, "waits for the beat");
        r.playTo (start + 96000 * 4 + 24000 * 5 - 2000);    // five beats
        const auto now = r.l().tracksOf (0)[2];
        check (now.state == State::recording && now.box == 192000 && now.length == 192000 && (now.bar + now.position) / now.beat == 4, "recording in its second bar");
        r.press (0, L::record);
        r.play (480);
        check (stateOf (r, 0) == State::closing, "goes on until the beat");
        r.play (9600);
        check (stateOf (r, 0) == State::playing && r.l().tracksOf (0)[2].beats == 8, "two bars");
    }

    {
        // Bars and beats of a first recording.
        LoopRig r (48000, "looper1");
        r.press (0, L::record);
        r.play (30000);
        auto p = r.l().tracksOf (0)[0];
        check (p.box == 24000 * 8 && p.bar == 0 && p.position == 30000 && p.filled == 30000, "a box with two bars");
        check (r.l().peakOf (p, 0, 29000) > 0.05f && r.l().peakOf (p, 31000, 100000) < 0, "filled as far as it was played");
        r.play (24000 * 7);
        p = r.l().tracksOf (0)[0];
        check (p.box == 24000 * 16 && p.position / p.beat == 8, "then with four");
    }

    {
        // Between channels.
        LoopRig r (48000, "looper2");
        const auto out2 = r.e.add ("output", {});
        dynamic_cast<OutputProcessor*> (r.e.get (out2))->left = 1;
        dynamic_cast<OutputProcessor*> (r.e.get (out2))->right = -1;
        dynamic_cast<OutputProcessor*> (r.e.get (r.out))->right = -1;
        r.e.connect ({ r.loop, 1, out2, 0 });
        r.play (24000);
        std::vector<float> other;
        const auto play = [&] (int samples)
        {
            other.clear();
            r.heard.clear();
            for (int done = 0; done < samples; done += 480)
            {
                Audio a (2, 480), b (2, 480);
                for (int i = 0; i < 480; ++i)
                    for (int c = 0; c < 2; ++c)
                        a.setSample (c, i, LoopRig::at (r.time + i));
                b.clear();
                r.e.process (a.getArrayOfReadPointers(), 2, b.getArrayOfWritePointers(), 2, 480);
                for (int i = 0; i < 480; ++i)
                {
                    r.heard.push_back (b.getSample (0, i));
                    other.push_back (b.getSample (1, i));
                }
                r.time += 480;
                r.e.tick();
            }
        };
        const auto loudest = [] (const std::vector<float>& v) { float m = 0; for (auto i = v.size() / 2; i < v.size(); ++i) m = juce::jmax (m, std::abs (v[i])); return m; };
        setMode (r, 0, L::Mode::overtrack);
        const auto start = r.time;
        r.press (0, L::record);
        play (48000);
        r.press (0, L::record);
        play (48000);
        r.press (0, L::record);
        play (48000);
        r.press (0, L::record);
        play (9600);
        check (loudest (r.heard) > 0.05f && loudest (other) < 1e-6f, "two tracks in channel 1");
        auto tracks = r.l().tracksOf (0);
        r.l().moveTrack (tracks[1].slot, 1);
        play (9600);
        check (r.l().tracksOf (0).size() == 1 && r.l().tracksOf (1).size() == 1 && stateOf (r, 1) == State::playing, "one moved to channel 2");
        const auto from = r.time;
        play (96000);
        int bad = 0;
        for (size_t i = 0; i < other.size(); ++i)
            bad += std::abs (r.heard[i] - LoopRig::at (start + (from + (juce::int64) i - start) % 48000)) > 1e-4f || std::abs (other[i] - LoopRig::at (start + 96000 + (from + (juce::int64) i - start) % 48000)) > 1e-4f ? 1 : 0;
        check (bad <= seam * 8, "each through its output, and in time: " + String (bad) + " other samples");
        r.l().param ("level2")->value = -60.0f;
        play (9600);
        check (loudest (other) < 1e-6f && loudest (r.heard) > 0.05f, "with the level of that channel");
        r.l().param ("level2")->value = 0.0f;
        r.press (1, L::play);
        play (4800);
        check (stateOf (r, 1) == State::stopped && stateOf (r, 0) == State::playing, "channels stop on their own");
        r.l().moveTrack (r.l().tracksOf (0)[0].slot, 1);
        play (4800);
        check (r.l().tracksOf (0).empty() && r.l().tracksOf (1).size() == 2 && loudest (r.heard) < 1e-6f && loudest (other) < 1e-6f, "moved to a channel that is stopped, it stops, too");
        r.press (1, L::play);
        play (9600);
        check (loudest (other) > 0.05f, "and plays with it");

        tracks = r.l().tracksOf (1);
        r.l().moveTrack (tracks[0].slot, 1);
        play (480);
        check (r.l().tracksOf (1)[1].slot == tracks[0].slot, "to the bottom of its own channel");
        const auto versions = r.l().tracksOf (1);
        r.press (1, L::record);         // overdub
        play (9600);
        r.press (1, L::record);
        play (9600);
        const auto after = r.l().tracksOf (1);
        check (after.size() == 2 && after[0].version == versions[0].version && after[1].version != versions[1].version, "which is the one that is dubbed");

        setMode (r, 1, L::Mode::overtrack);
        r.press (1, L::record);
        play (4800);
        r.l().moveTrack (r.l().tracksOf (1)[2].slot, 0);
        play (4800);
        check (r.l().tracksOf (1).size() == 3 && r.l().tracksOf (0).empty(), "what is being recorded stays");
        r.l().removeTrack (r.l().tracksOf (1)[2].slot);
        play (4800);
        check (r.l().tracksOf (1).size() == 2 && stateOf (r, 1) == State::playing, "but can be removed");
        r.l().removeTrack (r.l().tracksOf (1)[0].slot);
        r.l().removeTrack (r.l().tracksOf (1)[1].slot);
        play (4800);
        check (! r.l().hasLoops() && loudest (other) < 1e-6f, "all removed");
    }

    {
        // The live input.
        LoopRig r (48000, "looper2");
        const auto out2 = r.e.add ("output", {});
        dynamic_cast<OutputProcessor*> (r.e.get (out2))->left = 1;
        dynamic_cast<OutputProcessor*> (r.e.get (out2))->right = -1;
        dynamic_cast<OutputProcessor*> (r.e.get (r.out))->right = -1;
        r.e.connect ({ r.loop, 1, out2, 0 });
        r.l().param ("live")->value = 1.0f;
        float steepest = 0, last[2] {};
        juce::int64 t = 0;
        const auto peaks = [&] (int samples)
        {
            std::array<float, 2> p {};
            for (int done = 0; done < samples; done += 480)
            {
                Audio a (2, 480), b (2, 480);
                for (int i = 0; i < 480; ++i)
                    for (int c = 0; c < 2; ++c)
                        a.setSample (c, i, 0.5f * (float) std::sin ((double) (t + i) * 0.02));
                b.clear();
                r.e.process (a.getArrayOfReadPointers(), 2, b.getArrayOfWritePointers(), 2, 480);
                t += 480;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 480; ++i)
                    {
                        steepest = juce::jmax (steepest, std::abs (b.getSample (c, i) - last[c]));
                        last[c] = b.getSample (c, i);
                        p[(size_t) c] = done >= samples / 2 ? juce::jmax (p[(size_t) c], std::abs (last[c])) : 0;
                    }
            }
            return p;
        };
        peaks (48000);
        steepest = 0;
        auto p = peaks (4800);
        check (r.l().selectedChannel() == 0 && std::abs (p[0] - 0.5f) < 0.01f && p[1] < 1e-6f, "live through channel 1");
        r.l().press (L::selects (1));
        p = peaks (4800);
        check (r.l().selectedChannel() == 1 && p[0] < 1e-6f && std::abs (p[1] - 0.5f) < 0.01f, "then through channel 2, from the same input");
        r.l().press (L::selects (3));
        peaks (480);
        check (r.l().selectedChannel() == 1, "there is no channel 4");
        r.l().setKey (L::selects (0), 2 << 16 | 1 << 8 | 70);
        L::midi.add (juce::MidiMessage::controllerEvent (1, 70, 127));
        p = peaks (4800);
        check (r.l().selectedChannel() == 0 && std::abs (p[0] - 0.5f) < 0.01f && p[1] < 1e-6f, "a pedal selects");
        check (steepest < 0.02f, "without a click: largest step " + String (steepest, 4));

        // Pedals for whatever channel is selected.
        const auto pedal = [] (int number) { L::midi.add (juce::MidiMessage::controllerEvent (1, number, 127)); };
        const auto state = [&] (int channel) { return r.l().show (channel).state; };
        for (const auto& [action, number] : { std::pair { L::onSelected (L::record), 71 }, { L::onSelected (L::play), 72 }, { L::onSelected (L::clear), 73 }, { (int) L::nextChannel, 74 } })
            r.l().setKey (action, 2 << 16 | 1 << 8 | number);
        pedal (71);
        peaks (9600);
        pedal (71);
        peaks (4800);
        check (state (0) == State::playing && state (1) == State::empty, "one pedal records in channel 1");
        pedal (74);
        pedal (71);
        peaks (9600);
        check (r.l().selectedChannel() == 1 && state (0) == State::playing && state (1) == State::recording, "and after \"next channel\" in channel 2");
        pedal (71);
        peaks (4800);
        pedal (72);
        peaks (4800);
        check (state (0) == State::playing && state (1) == State::stopped, "another one stops it");
        pedal (73);
        peaks (4800);
        check (state (0) == State::playing && state (1) == State::empty, "or clears it");
        pedal (74);
        peaks (480);
        check (r.l().selectedChannel() == 0, "after the last channel comes the first");
        {
            L copy (2);
            juce::ValueTree v ("block");
            r.l().writeState (v, false);
            copy.readState (v);
            check (MidiFeed::nameOf (copy.keyFor (L::nextChannel)) == "cc74" && MidiFeed::nameOf (copy.keyFor (L::onSelected (L::record))) == "cc71", "the rig remembers these pedals");
        }
        pedal (73);
        peaks (4800);

        r.l().press (L::selects (1));
        peaks (480);
        const auto rig = r.e.save();
        r.l().press (L::selects (0));
        peaks (480);
        r.e.beginEdit();
        r.l().param ("snap")->value = 1.0f;
        r.e.undo();
        check (r.l().selectedChannel() == 0, "undo leaves the selection alone");
        r.e.load (rig);
        check (dynamic_cast<L*> (r.e.get (r.e.getNodes()[1]))->selectedChannel() == 1, "a rig remembers it");

        L old (4), fresh (4);
        juce::ValueTree v ("block");
        old.writeState (v, false);
        v.removeProperty ("p_live", nullptr);
        v.setProperty ("p_thru", 1.0f, nullptr);
        fresh.readState (v);
        check (fresh.param ("live")->get() > 1.5f, "in an older rig, each input keeps its channel");
        L silent (4);
        v.setProperty ("p_thru", 0.0f, nullptr);
        silent.readState (v);
        check (silent.param ("live")->get() < 0.5f, "or stays silent");
    }

    {
        // All tracks are used, then freed.
        LoopRig r (48000, "looper1");
        setMode (r, 0, L::Mode::overtrack);
        for (int i = 0; i < L::maxTracks; ++i)
        {
            record (r, 0, 4800);
            r.play (480);
        }
        check ((int) r.l().tracksOf (0).size() == L::maxTracks && r.l().errorText().isEmpty(), "sixteen tracks");
        r.press (0, L::record);
        r.play (960);
        check ((int) r.l().tracksOf (0).size() == L::maxTracks && r.l().errorText().contains ("16") && stateOf (r, 0) == State::playing, "no more: " + r.l().errorText());
        const auto before = juce::Time::getMillisecondCounterHiRes();
        r.play (48000 * 10);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - before;
        check (ms < 2000, "ten seconds of them take " + String (ms, 0) + " ms");
        r.press (0, L::clear);
        r.play (4800);
        record (r, 0, 24000);
        r.play (4800);
        check (r.l().tracksOf (0).size() == 1 && r.l().errorText().isEmpty() && stateOf (r, 0) == State::playing, "cleared, there is room again");
    }

    {
        // A few notes over a long loop: most of the track is silence, which needs memory first.
        LoopRig r (48000, "looper1");
        setMode (r, 0, L::Mode::overtrack);
        const auto start = r.time;
        constexpr juce::int64 length = 48000 * 50;
        record (r, 0, (double) length);
        r.playTo (start + length + 96000);
        record (r, 0, 24000);
        r.play (480);
        r.press (0, L::play);           // stopped and started while the silence is written
        r.play (4800);
        r.press (0, L::play);
        const auto again = r.time;
        r.play ((double) length);
        const auto bad = r.wrong (again + seam, r.time, [&] (juce::int64 t)
        {
            const auto p = (t - again) % length;
            return LoopRig::at (start + p) + (p >= 96000 && p < 120000 ? LoopRig::at (start + length + p) : 0.0f);
        });
        check (bad <= seam * 4, "silence where nothing was played: " + String (bad) + " other samples");
        juce::Array<File> written;
        const auto folder = File::createTempFile (".tracks");
        check (r.l().saveLoops (folder, {}, written).isEmpty() && written.size() == 2, "both can be saved");
        folder.deleteRecursively();
    }

    for (const int snap : { 0, 1 })
    {
        // Another sample rate, and undo.
        LoopRig r (48000, "looper2");
        setMode (r, 0, L::Mode::overtrack);
        r.l().param ("snap")->value = (float) snap;
        r.player = [] (juce::int64 t) { return t % 1000 == 0 ? 0.2f : 0.0f; };
        record (r, 0, snap != 0 ? 48000 : 47111);
        r.play (30000);
        record (r, 0, 60000);
        r.play (30000);
        record (r, 1, 48000);
        r.play (9600);
        auto all = r.l().tracksOf (0);
        check (all.size() == 2 && all[1].length == all[0].length * 2 && r.l().tracksOf (1).size() == 1, "two tracks and one");
        for (const double rate : { 44100.0, 96000.0, 48000.0 })
        {
            const auto place = (double) all[1].offset / (double) all[1].length;
            r.e.prepare (rate, 480, 2, 2);
            r.play (480);
            all = r.l().tracksOf (0);
            check (all.size() == 2 && all[1].length == all[0].length * 2 && all[0].box == all[1].length, String (rate) + " Hz: still exactly twice as long");
            near ((double) all[1].offset / (double) all[1].length, place, 0.0001, "at the same place");
        }
        r.e.beginEdit (r.loop);
        r.e.remove (r.loop, true);
        r.play (4800);
        r.e.undo();
        r.play (4800);
        check (r.l().tracksOf (0).size() == 2 && r.l().tracksOf (1).size() == 1 && stateOf (r, 0) == State::stopped, "undo brings back all tracks, each in its channel");

        // The sound stops right after a recording: the silence behind it is still missing.
        r.press (0, L::play);
        r.play (4800);
        record (r, 0, 24000);
        r.play (480);
        r.play (480);
        r.e.prepare (48000, 480, 2, 2);
        r.play (4800);
        check (r.l().tracksOf (0).size() == 3, "a track that was recorded completely is kept");
        record (r, 0, 24000);
        r.play (30000);
        r.press (0, L::record);
        r.play (4800);
        r.e.prepare (48000, 480, 2, 2);
        r.play (480);
        check (r.l().tracksOf (0).size() == 4, "one that was interrupted is not");
    }
}

static void testLooper()
{
    using L = LooperProcessor;
    using State = L::State;
    L::roundTrip = 0;
    const auto stateOf = [] (LoopRig& r, int track) { return r.l().show (track).state; };
    constexpr int seam = 240;       // 5 ms

    {
        LoopRig r;
        const auto start = r.time;
        r.press (0, L::record);
        r.play (30000);
        check (stateOf (r, 0) == State::recording, "records");
        r.press (0, L::record);
        const auto end = r.time;
        r.play (100000);
        check (stateOf (r, 0) == State::playing && std::abs (r.l().show (0).seconds - 0.625) < 1e-6, "the loop is as long as what was played: " + String (r.l().show (0).seconds, 4) + " s");
        const auto expected = [&] (juce::int64 t) { return LoopRig::at (start + (t - start) % 30000); };
        const auto bad = r.wrong (end + seam, r.time, expected);
        check (bad <= seam * 3 && bad > 0, "and plays exactly that, with a crossfade at the seam: " + String (bad) + " other samples");

        // No click at the seam: the end leads into what came before the start.
        r.press (0, L::play);
        r.play (4800);
        check (stateOf (r, 0) == State::stopped && std::abs (r.heard.back()) < 1e-6, "stops");
        const auto again = r.time;
        r.press (0, L::play);
        r.play (20000);
        check (r.wrong (again + seam, r.time, [&] (juce::int64 t) { return LoopRig::at (start + (t - again)); }) == 0, "begins with the beginning again");
        r.press (0, L::clear);
        r.play (4800);
        check (stateOf (r, 0) == State::empty && ! r.l().hasLoops() && std::abs (r.heard.back()) < 1e-6, "is cleared");
    }

    {
        // A steady tone with a whole number of waves must go on without a click.
        LoopRig r;
        r.player = [] (juce::int64 t) { return 0.3f * (float) std::sin (juce::MathConstants<double>::twoPi * (double) t / 96); };
        r.play (4800);
        r.press (0, L::record);
        r.play (9600 + 31);
        r.press (0, L::record);
        r.play (40000);
        double jump = 0;
        for (auto t = r.time - 30000; t < r.time; ++t)
            jump = juce::jmax (jump, (double) std::abs (r.heard[(size_t) t] - r.heard[(size_t) t - 1]));
        check (jump < 0.03, "no click at the seam: largest step " + String (jump, 4) + ", of the tone alone " + String (0.3 * 6.283 / 96, 4));
    }

    for (const int latency : { 0, 1000 })
        for (const int late : { 2000, -3000 })
        {
            // Two beats of 120 bpm, ended too late or too early.
            L::roundTrip = latency;
            LoopRig r;
            r.l().param ("snap")->value = 1.0f;
            const auto start = r.time;
            r.press (0, L::record);
            r.play (48000 + late);
            r.press (0, L::record);
            r.play (480);
            check (stateOf (r, 0) == (late > 0 ? State::playing : State::closing), late > 0 ? "a late end is cut off" : "an early end waits for the beat");
            r.play (200000);
            const String name = " (latency " + String (latency) + ", " + String (late) + ")";
            check (r.l().show (0).beats == 2 && std::abs (r.l().show (0).seconds - 1) < 1e-9, "two beats exactly" + name);
            // What was played at `start` was heard `latency` earlier, so the loop is ahead by that.
            const auto expected = [&] (juce::int64 t) { return LoopRig::at (start + (t - start + latency) % 48000); };
            const auto from = start + 48000 + juce::jmax (0, late) + seam;
            const auto bad = r.wrong (from, r.time, expected);
            check (bad <= seam * 5, "the right sound at the right time" + name + ": " + String (bad) + " other samples");

            // Another track, started shortly after or before a beat: both begin exactly there.
            for (const int off : { 1500, -1500 })
            {
                const int track = off > 0 ? 1 : 2;
                const auto beat = start + ((r.time - start) / 24000 + 3) * 24000;      // the player hears it then
                r.playTo (beat + off);
                r.press (track, L::record);
                r.play (480);
                check (stateOf (r, track) == (off > 0 ? State::recording : State::waiting), off > 0 ? "begins at the beat that has just passed" : "waits for the next beat");
                r.playTo (beat + 24000 + off);
                r.press (track, L::record);
                r.play (30000);
                r.press (0, L::play);
                if (track == 2)
                    r.press (1, L::play);
                const auto alone = r.time + seam;
                r.play (60000);
                const auto other = r.wrong (alone, r.time, [&] (juce::int64 t) { return LoopRig::at (beat + (t - beat + latency) % 24000); });
                check (r.l().show (track).beats == 1 && other <= seam * 4, "one beat on track " + String (track + 1) + ", in time" + name + ": " + String (other) + " other samples");
                r.press (0, L::play);
                r.play (4800);
            }
        }

    {
        // A player who follows the loop hits exactly the same place, whatever the latency.
        constexpr int latency = 777;
        L::roundTrip = latency;
        LoopRig r;
        r.l().param ("snap")->value = 1.0f;
        r.player = [] (juce::int64) { return 0.0f; };
        r.play (4800);
        const auto first = r.time;
        r.player = [&] (juce::int64 t) { return t == first + 5000 ? 0.5f : 0.0f; };
        r.press (0, L::record);
        r.play (24000);
        r.press (0, L::record);
        r.play (24000);
        r.player = [&] (juce::int64 t) { return t >= latency && (size_t) (t - latency) < r.heard.size() && r.heard[(size_t) (t - latency)] > 0.4f ? 0.25f : 0.0f; };
        r.play (1000);
        r.press (1, L::record);
        r.play (24000 * 2);
        r.press (1, L::record);
        r.play (24000 * 2);
        r.player = [] (juce::int64) { return 0.0f; };
        r.play (24000);
        const auto from = r.heard.size();
        r.play (24000);
        int hits = 0, wrongs = 0;
        for (auto t = from; t < r.heard.size(); ++t)
        {
            hits += std::abs (r.heard[t] - 0.75f) < 0.01f ? 1 : 0;
            wrongs += std::abs (r.heard[t]) > 0.01f && std::abs (r.heard[t] - 0.75f) > 0.01f ? 1 : 0;
        }
        check (hits == 1 && wrongs == 0, "played along with a loop, it lies exactly on it: " + String (hits) + " together, " + String (wrongs) + " apart");
        L::roundTrip = 0;
    }

    for (const bool replaces : { false, true })
    {
        LoopRig r;
        r.l().param ("snap")->value = 1.0f;
        r.l().param ("mode1")->value = replaces ? 1.0f : 0.0f;
        const auto start = r.time;
        r.press (0, L::record);
        r.play (96000);
        r.press (0, L::record);
        r.playTo (start + 96000 + 24000 + 1000);        // beat 2, a little late
        r.press (0, L::record);
        r.play (480);
        check (stateOf (r, 0) == State::dubbing, "records over the loop");
        r.playTo (start + 96000 + 48000 + 2000);        // beat 3, too late: cut off
        r.press (0, L::record);
        r.play (100000);
        check (stateOf (r, 0) == State::playing, "and goes on playing");
        const auto expected = [&] (juce::int64 t)
        {
            const auto p = (t - start) % 96000;
            const auto old = LoopRig::at (start + p), added = LoopRig::at (start + 96000 + p);
            return p < 24000 || p >= 48000 ? old : replaces ? added : old + added;
        };
        const auto bad = r.wrong (start + 96000 * 2, r.time, expected);
        check (bad <= seam * 4, String (replaces ? "overwrite: only this beat is new: " : "overdub: added to this beat only: ") + String (bad) + " other samples");
    }

    {
        // One cable on each side is enough; with more, each track has its own.
        LoopRig r;
        r.l().param ("live")->value = 1.0f;
        const auto start = r.time;
        r.play (4800);
        check (r.wrong (start + seam, r.time, [] (juce::int64 t) { return LoopRig::at (t); }) == 0, "the input is heard once");
        r.l().param ("live")->value = 0.0f;
        r.press (3, L::record);
        r.play (20000);
        r.press (3, L::record);
        r.play (1000);
        check (std::abs (r.heard.back()) > 0 && r.l().show (3).state == State::playing, "track 4 uses the cables of track 1");
        const auto out2 = r.e.add ("output", {});
        dynamic_cast<OutputProcessor*> (r.e.get (out2))->left = 1;
        r.e.connect ({ r.loop, 3, out2, 0 });
        r.play (24000);
        float left = 0;
        for (auto t = r.heard.size() - 2000; t < r.heard.size(); ++t)
            left = juce::jmax (left, std::abs (r.heard[t]));
        check (left < 1e-5f, "with a cable of its own, it plays only there");
        r.press (3, L::clear);
        r.l().param ("click")->value = -6.0f;
        r.play (48000);
        check (std::abs (r.heard.back()) < 1e-6f, "no click unless it is chosen");
        setClick (r.l(), 2);
        r.play (48000);
        int clicks = 0;
        for (auto t = r.heard.size() - 48000, last = t - 10000; t < r.heard.size(); ++t)
            if (std::abs (r.heard[t]) > 0.1f)
            {
                clicks += t - last > 4800 ? 1 : 0;
                last = t;
            }
        check (clicks == 2, "two clicks in a second at 120 bpm: " + String (clicks));
        r.e.connect ({ r.loop, r.l().clickPort, out2, 0 });
        r.play (48000);
        left = 0;
        for (auto t = r.heard.size() - 24000; t < r.heard.size(); ++t)
            left = juce::jmax (left, std::abs (r.heard[t]));
        check (left < 1e-5f, "and elsewhere with a cable at C");
    }

    {
        LoopRig r;
        const auto cc = [] (int number, int value) { L::midi.add (juce::MidiMessage::controllerEvent (1, number, value)); };
        const auto rec = L::actionOf (0, L::record), stop = (int) L::stopAll;
        r.l().learn (rec);
        cc (80, 0);
        r.e.tick();
        check (r.l().learns() == rec, "letting go of a pedal is not learned");
        cc (80, 127);
        r.e.tick();
        check (r.l().learns() == -1 && MidiFeed::nameOf (r.l().keyFor (rec)) == "cc80", "learns " + MidiFeed::nameOf (r.l().keyFor (rec)));
        r.play (480);
        check (stateOf (r, 0) == State::empty, "learning doesn't press the button");
        r.l().learn (stop);
        L::midi.add (juce::MidiMessage::noteOn (2, 60, (juce::uint8) 100));
        r.e.tick();
        cc (80, 127);
        cc (80, 0);
        r.play (4800);
        check (stateOf (r, 0) == State::recording, "the pedal records");
        cc (81, 127);
        cc (80, 90);
        r.play (4800);
        check (stateOf (r, 0) == State::playing, "the pedal ends it");
        L::midi.add (juce::MidiMessage::noteOn (2, 60, (juce::uint8) 1));
        r.play (4800);
        check (stateOf (r, 0) == State::stopped, MidiFeed::nameOf (r.l().keyFor (stop)) + " stops all");
        L::midi.add (juce::MidiMessage::noteOn (2, 60, (juce::uint8) 1));
        r.play (4800);
        check (stateOf (r, 0) == State::playing, "and plays all");

        // Removed and brought back, with the loop and the pedals.
        r.e.beginEdit (r.loop);
        r.e.remove (r.loop, true);
        r.play (4800);
        r.e.undo();
        r.play (4800);
        check (stateOf (r, 0) == State::stopped && std::abs (r.l().show (0).seconds - 0.1) < 1e-6 && MidiFeed::nameOf (r.l().keyFor (rec)) == "cc80", "undo brings back the loop and its pedals");
        r.press (0, L::play);
        r.play (4800);
        check (std::abs (r.heard.back()) > 0, "and it plays");
        r.l().setKey (L::actionOf (1, L::record), r.l().keyFor (rec));
        check (r.l().keyFor (rec) == -1, "a pedal does one thing");

        // As files.
        const auto folder = File::createTempFile (".loops");
        juce::Array<File> written;
        check (r.l().hasUnsavedLoops() && r.l().saveLoops (folder, "a rig", written).isEmpty() && written.size() == 1 && ! r.l().hasUnsavedLoops(), "saved: " + (written.isEmpty() ? String() : written[0].getFileName()));
        {
            std::unique_ptr<juce::AudioFormatReader> reader (juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (written[0]), true));
            check (reader != nullptr && reader->lengthInSamples == 4800 && reader->metadataValues[juce::WavAudioFormat::riffInfoComment] == "a rig", "with its length and description");
        }
        folder.deleteRecursively();
        r.press (0, L::record);
        r.play (4800);
        written.clear();
        check (r.l().saveLoops (folder, "", written).contains ("still"), "not while it is being recorded");
        r.press (0, L::record);
        r.play (9600);
        check (r.l().hasUnsavedLoops(), "another layer is new again");
    }

    {
        LoopRig r;
        r.l().param ("snap")->value = 1.0f;
        r.e.bpm = 97.3;
        r.play (480);
        r.press (0, L::record);
        r.play (48000 * 60 / 97.3 * 4);
        r.press (0, L::record);
        r.play (4800);
        r.press (1, L::record);
        r.play (48000 * 60 / 97.3 * 3);
        r.press (1, L::record);
        r.play (40000);
        r.e.bpm = 140;
        r.play (480);
        near (r.l().tempo(), 97.3, 0.01, "loops keep their tempo");
        for (const double rate : { 44100.0, 96000.0, 48000.0 })
        {
            r.e.prepare (rate, 480, 2, 2);
            const auto a = r.l().show (0), b = r.l().show (1);
            check (a.beats == 4 && b.beats == 3 && std::abs (a.seconds - 4 * 60 / 97.3) < 0.001 && std::abs (a.seconds * 3 - b.seconds * 4) < 1e-9 && std::abs (r.l().tempo() - 97.3) < 0.02,
                   String (rate) + " Hz: " + String (a.seconds, 4) + " and " + String (b.seconds, 4) + " s");
        }
        r.play (48000);
        check (std::abs (r.heard.back()) > 0, "still plays");
    }

    {
        // Nobody adds memory: the recording ends where there is no more.
        LoopRig r;
        r.ticks = false;
        r.press (0, L::record);
        r.play (48000 * 20);
        const auto s = r.l().show (0);
        check (s.state == State::playing && s.seconds > 9 && s.seconds < 20, "without memory it ends after " + String (s.seconds, 1) + " s");
        r.e.tick();
        check (r.l().errorText().isNotEmpty(), r.l().errorText());
        r.ticks = true;
        r.press (1, L::record);
        r.play (48000 * 25);
        check (r.l().show (1).state == State::recording && r.l().show (1).seconds > 24.9, "otherwise it goes on");
        r.press (1, L::record);
        r.play (48000);
        for (int i : { 2, 3 })
        {
            r.press (i, L::record);
            r.play (48000);
            r.press (i, L::record);
        }
        r.play (4800);
        const auto before = juce::Time::getMillisecondCounterHiRes();
        r.ticks = false;
        r.play (48000 * 20);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - before;
        check (ms < 1000, "four loops for 20 s take " + String (ms, 0) + " ms");
    }

    for (const int clicks : { 0, 1, 2 })
    {
        // Free loops keep their places when all of them stop and play again.
        LoopRig r;
        r.player = [&r] (juce::int64 t) { return t % 48000 == 1000 ? 0.4f : 0.0f; };
        r.playTo (48000);
        r.press (0, L::record);
        r.play (96000);
        r.press (0, L::record);
        r.playTo (48000 * 3 + 24000);
        r.player = [] (juce::int64 t) { return t == 48000 * 3 + 30000 ? 0.2f : 0.0f; };
        r.press (1, L::record);
        r.play (96000);
        r.press (1, L::record);
        r.play (4800);
        r.l().param ("click")->value = -59.0f;
        setClick (r.l(), clicks);
        const auto distance = [&r]
        {
            r.play (4800);
            const auto from = r.heard.size();
            r.play (96000);
            size_t large = 0, small = 0;
            for (auto t = from; t < r.heard.size(); ++t)
            {
                large = std::abs (r.heard[t] - 0.4f) < 0.01f ? t : large;
                small = std::abs (r.heard[t] - 0.2f) < 0.01f ? t : small;
            }
            return ((int) small - (int) large + 96000 * 2) % 48000;
        };
        const auto before = distance();
        r.l().press (L::stopAll);
        r.play (7000);
        r.l().press (L::stopAll);
        const auto after = distance();
        check (before == after && before == 29000, "stop all, play all: still " + String (after) + " samples apart");
    }

    {
        LoopRig r;
        r.l().param ("snap")->value = 2.0f;         // bars of two seconds
        const auto start = r.time;
        r.press (0, L::record);
        r.play (96000);
        r.press (0, L::record);
        r.playTo (start + 96000 * 2);
        r.press (0, L::record);
        r.play (40000);                             // less than half a bar
        r.press (0, L::record);
        r.play (960);
        juce::Array<File> written;
        const auto folder = File::createTempFile (".loops");
        check (r.l().hasUnsavedLoops() && r.l().saveLoops (folder, {}, written).contains ("still") && written.isEmpty(), "a layer that waits for its end can't be saved yet");
        r.playTo (start + 96000 * 3 + 4800);
        const auto from = r.time;
        r.play (90000);
        const auto bad = r.wrong (from, r.time, [&] (juce::int64 t) { return LoopRig::at (start + (t - start) % 96000) + LoopRig::at (start + 96000 * 2 + (t - start) % 96000); });
        check (bad <= seam * 2, "a short layer becomes a whole bar: " + String (bad) + " other samples");
        check (r.l().saveLoops (folder, {}, written).isEmpty() && written.size() == 1 && ! r.l().hasUnsavedLoops(), "then it can");
        folder.deleteRecursively();

        // While everything is silent, the beat begins with the next recording.
        r.l().press (L::stopAll);
        r.playTo (start + 96000 * 5 + 31000);
        const auto second = r.time;
        r.press (1, L::record);
        r.play (480);
        check (stateOf (r, 1) == State::recording, "nothing to wait for in silence");
        r.playTo (second + 96000);
        r.press (1, L::record);
        r.play (100000);
        check (r.wrong (r.time - 50000, r.time, [&] (juce::int64 t) { return LoopRig::at (second + (t - second) % 96000); }) <= seam * 2, "the first note is there");
        r.press (0, L::play);
        r.play (96000 * 2);
        check (r.wrong (r.time - 96000, r.time, [&] (juce::int64 t) { return LoopRig::at (second + (t - second) % 96000) + LoopRig::at (start + (t - second) % 96000) + LoopRig::at (start + 96000 * 2 + (t - second) % 96000); }) <= seam * 4, "and the first loop joins at the same beat");

        // Stopped while it waits for the end of the bar.
        r.press (2, L::record);
        r.play (96000 + 60000);
        r.l().press (L::stopAll);
        r.play (480);
        check (stateOf (r, 2) == State::stopped && stateOf (r, 0) == State::stopped, "stops before the bar is over");
        r.l().press (L::stopAll);
        r.play (4800);
        check (stateOf (r, 2) == State::playing && stateOf (r, 0) == State::playing, "and plays again at once");
    }

    {
        LoopRig r;
        r.press (0, L::record);
        r.play (48000);
        check (r.l().hasUnsavedLoops(), "what is being recorded is not saved");
        r.press (1, L::record);
        r.e.prepare (48000, LoopRig::block, 2, 2);          // the same device again
        r.play (4800);
        check (stateOf (r, 0) == State::empty && stateOf (r, 1) == State::empty, "an interruption of the sound ends recordings and forgets presses");
        r.press (0, L::record);
        r.play (48000 * 30);
        r.press (0, L::record);
        r.play (480);
        r.press (0, L::clear);
        r.play (48000);
        check (stateOf (r, 0) == State::empty, "a long loop is cleared");       // and its memory freed
        r.press (0, L::record);
        r.play (48000 * 15);
        r.press (0, L::record);
        r.play (480);
        check (std::abs (r.l().show (0).seconds - 15) < 1e-6, "and there is memory for another one");
    }

    for (const int latency : { 0, 1000 })
        for (const int snap : { 0, 1 })
        {
            // The click begins with the first recording.
            L::roundTrip = latency;
            LoopRig r;
            r.player = [] (juce::int64) { return 0.0f; };
            r.l().param ("click")->value = 0.0f;
            setClick (r.l(), 1);
            r.l().param ("snap")->value = (float) snap;
            r.play (48000 + 7777);
            const auto loud = [&r] (size_t from)        // where clicks begin
            {
                std::vector<juce::int64> result;
                for (auto t = from; t < r.heard.size(); ++t)
                    if (std::abs (r.heard[t]) > 1.0e-3f && (result.empty() || (juce::int64) t - result.back() > 3000))
                        result.push_back ((juce::int64) t);
                return result;
            };
            const auto isAt = [] (juce::int64 t, juce::int64 wanted) { return std::abs (t - wanted) <= 3; };
            const String name = " (latency " + String (latency) + (snap != 0 ? ", snap)" : ")");
            const auto quiet = (size_t) r.time - 48000;
            check (loud (quiet).empty() && r.l().beatNow() == -1, "no click before the first recording" + name);
            const auto start = r.time;
            r.press (0, L::record);
            r.play (480);
            check (r.l().beatNow() == 0 && stateOf (r, 0) == State::recording, "beat 1 is the press");
            r.playTo (start + 96000);
            r.press (0, L::record);
            r.playTo (start + 96000 * 2 + 24000 * 2 + 5000);
            auto at = loud ((size_t) start);
            bool right = at.size() == 11 && isAt (at[0], start);
            for (size_t i = 1; i < at.size(); ++i)
                right = right && isAt (at[i], start - latency + (juce::int64) i * 24000);
            check (right, "the first click comes with the press, the others on the beat: " + String ((int) at.size()) + name);
            r.l().press (L::stopAll);
            const auto stopped = r.time;
            r.play (100000);
            check (loud ((size_t) stopped + 480).empty() && r.l().beatNow() == -1, "stops with the loops");
            r.l().press (L::stopAll);
            const auto again = r.time;
            r.play (50000);
            at = loud ((size_t) again);
            check (at.size() == 3 && isAt (at[0], again) && isAt (at[1], again + 24000), "and begins with them: " + String ((int) at.size()));
            r.press (0, L::clear);
            r.play (40000);
            check (r.l().beatNow() == -1, "cleared: waits again");
            r.play (5000);
            const auto next = r.time;
            r.press (2, L::record);
            r.play (30000);
            at = loud ((size_t) next);
            check (at.size() == 2 && isAt (at[0], next) && isAt (at[1], next + 24000 - latency), "the next first recording is beat 1 again");
            L::roundTrip = 0;
        }

    {
        // The first click is as loud as the others, whatever happened to the slider before.
        LoopRig r;
        r.player = [] (juce::int64) { return 0.0f; };
        setClick (r.l(), 1);
        for (const float level : { -40.0f, 0.0f, -30.0f })
        {
            r.l().param ("click")->value = level;
            r.play (9600);
            const auto start = (size_t) r.time;
            r.press (0, L::record);
            r.play (48000);
            const auto peak = [&] (size_t from)
            {
                float p = 0;
                for (auto i = from; i < from + 4800; ++i)
                    p = juce::jmax (p, std::abs (r.heard[i]));
                return p;
            };
            check (std::abs (peak (start) / peak (start + 24000) - 1) < 0.05f, String (level) + " dB: the first click is as loud as the second: " + String (peak (start), 4) + ", " + String (peak (start + 24000), 4));
            r.press (0, L::clear);
            r.play (9600);
        }
    }

    for (const int clicks : { 0, 1, 2 })
    {
        // A loop that began between two beats stays there when the sample rate changes.
        LoopRig r;
        setClick (r.l(), clicks);
        r.press (0, L::record);
        r.play (96000);
        r.press (0, L::record);
        r.play (10800);             // 0.45 beats into the next round
        r.press (1, L::record);
        r.play (48000);
        r.press (1, L::record);
        r.play (4800);
        const auto apart = [&r] (double rate)
        {
            const auto d = (r.l().show (0).position * r.l().show (0).seconds - r.l().show (1).position * r.l().show (1).seconds) * rate;
            return std::fmod (d + rate * 10, rate) / rate * 2;      // in beats, within the shorter loop
        };
        const auto before = apart (48000);
        for (const double rate : { 44100.0, 96000.0, 48000.0 })
        {
            r.e.prepare (rate, 480, 2, 2);
            r.play (480);
            near (apart (rate), before, 0.001, "clicks " + String (clicks) + ", " + String (rate) + " Hz: still off the beat");
        }
        check (std::abs (before - 0.45) < 0.01, "it was: " + String (before, 3));
    }

    for (const int off : { -2400, 2400 })
    {
        // Without snap, a loop that was played to the click still stays with it.
        LoopRig r;
        setClick (r.l(), 1);
        const auto start = r.time;
        r.press (0, L::record);
        r.playTo (start + 96000 * 2 + off);
        r.press (0, L::record);
        r.play (9600);
        near (r.l().show (0).seconds, 4, 1.0e-6, "the loop is whole beats long");
        check (r.l().show (0).beats == 8 && stateOf (r, 0) == State::playing, "eight of them");
    }

    {
        // Rigs from before the click had a choice.
        LooperProcessor a, b2;
        juce::ValueTree t ("block");
        a.writeState (t, false);
        t.removeProperty ("p_clicks", nullptr);
        t.setProperty ("p_click", -60.0f, nullptr);
        b2.readState (t);
        check (! b2.clicks() && b2.param ("click")->get() > -20, "an older rig without a click");
        t.setProperty ("p_click", -20.0f, nullptr);
        b2.readState (t);
        check (b2.clicks() && b2.param ("clicks")->on() && std::abs (b2.param ("click")->get() + 20) < 0.01f, "and one with it");
    }

    {
        // While the sound runs in another thread.
        LoopRig r;
        std::atomic<bool> ends { false };
        std::thread audio ([&]
        {
            Audio in (2, 256), out (2, 256);
            for (int i = 0; i < 256; ++i)
                for (int c = 0; c < 2; ++c)
                    in.setSample (c, i, LoopRig::at (i));
            while (! ends)
            {
                out.clear();
                r.e.process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 256);
                std::this_thread::sleep_for (std::chrono::microseconds (100));
            }
        });
        std::mt19937 random (3);
        const auto folder = File::createTempFile (".loops");
        float peak = 0;
        int saved = 0;
        for (int i = 0; i < 1500; ++i)
        {
            auto& l = r.l();
            l.press ((int) (random() % L::numActions));
            l.param ("snap")->value = (float) (random() % 3);
            L::midi.add (juce::MidiMessage::controllerEvent (1, 20 + (int) (random() % 8), 127));
            if (i % 50 == 0)
                l.learn ((int) (random() % L::numActions));
            for (int t = 0; t < l.channels; ++t)
                for (auto& p : l.tracksOf (t))
                    for (int k = 0; k < 20; ++k)
                        peak = juce::jmax (peak, l.peakOf (p, p.box * k / 20, p.box * (k + 1) / 20));
            l.param ("mode" + String (random() % 4 + 1))->value = (float) (random() % 3);
            if (i % 3 == 0)
                l.moveTrack ((int) (random() % L::maxTracks), (int) (random() % 4));
            if (i % 9 == 0)
                l.removeTrack ((int) (random() % L::maxTracks));
            if (i % 100 == 99)
            {
                juce::Array<File> written;
                l.saveLoops (folder, "x", written);
                saved += written.size();
            }
            if (i % 200 == 150)
            {
                r.e.beginEdit();
                r.e.remove (r.loop, false);
                juce::ignoreUnused (r.e.unsavedLoops());
                r.e.undo();
            }
            r.e.tick();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        ends = true;
        audio.join();
        folder.deleteRecursively();
        check (peak > 0 && peak < 100 && saved > 0, "with the sound in another thread: " + String (saved) + " loops saved meanwhile");
    }

    {
        // Whatever is pressed, whenever.
        std::mt19937 random (7);
        LoopRig r;
        bool fine = true;
        for (int i = 0; i < 4000; ++i)
        {
            const auto dice = random() % 100;
            if (dice < 70)          r.l().press ((int) (random() % L::numActions));
            else if (dice < 80)     r.l().param ("snap")->value = (float) (random() % 3);
            else if (dice < 85)     r.l().param ("mode" + String (random() % 4 + 1))->value = (float) (random() % 2);
            else if (dice < 88)     { r.l().param ("click")->value = (float) (random() % 3); setClick (r.l(), (int) (random() % 3)); }
            else if (dice < 91)     r.e.bpm = 40 + (int) (random() % 200);
            else if (dice < 93)     L::roundTrip = (int) (random() % 4000);
            else if (dice < 94)     r.e.prepare (random() % 2 == 0 ? 48000 : 44100, 480, 2, 2);
            else if (dice < 95)
            {
                r.e.beginEdit (r.loop);
                r.e.remove (r.loop, false);
                r.e.undo();
            }
            r.play (1 + random() % (random() % 5 == 0 ? 30000 : 600));
            r.heard.back() = std::isfinite (r.heard.back()) ? r.heard.back() : 1000;
            fine = fine && std::abs (r.heard.back()) < 100;
            if (r.heard.size() > 4000000)
            {
                fine = fine && *std::max_element (r.heard.begin(), r.heard.end()) <= 1.0f;     // the limiter
                r.heard.clear();
            }
        }
        check (fine, "survives 4000 random presses");
        L::roundTrip = 0;
    }
}

//==============================================================================
/** Takes the place of an instrument: remembers what it is told and sounds while a key is down. */
class MidiProbe final : public RigProcessor
{
public:
    MidiProbe() : RigProcessor ("probe", "Probe", 0, 1, Bypass::none, 0, 0, true) {}
    struct Heard { juce::int64 at; int a, b, c; };
    std::vector<Heard> heard;
    std::set<std::pair<int, int>> down;
    std::map<int, int> controls;
    juce::int64 time = 0;
    bool silent() const { return down.empty(); }
    int count (int status) const { return (int) std::count_if (heard.begin(), heard.end(), [=] (auto& h) { return h.a == status; }); }

private:
    void handleMidi (juce::MidiBuffer& midi, int) override
    {
        for (const auto m : midi)
        {
            const int a = m.data[0], b = m.numBytes > 1 ? m.data[1] : 0, c = m.numBytes > 2 ? m.data[2] : 0;
            heard.push_back ({ time + m.samplePosition, a, b, c });
            if ((a & 0xf0) == 0x90 && c > 0)
                down.insert ({ a & 15, b });
            else if ((a & 0xf0) == 0x90 || (a & 0xf0) == 0x80)
                down.erase ({ a & 15, b });
            else if ((a & 0xf0) == 0xb0)
                controls[b] = c;
        }
    }
    void render (Audio& b) override
    {
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill (b.getWritePointer (c), silent() ? 0.0f : 0.25f, b.getNumSamples());
        time += b.getNumSamples();
    }
};

/** Hands on everything, but takes its time. */
struct SlowMidi final : RigProcessor
{
    SlowMidi() : RigProcessor ("slow", "Slow", 0, 0, Bypass::none, 0, 0, true, true) {}
    void handleMidi (juce::MidiBuffer&, int) override { juce::Thread::sleep (4); }
    void render (Audio&) override {}
};

static void testMidiCut()
{
    // A cable is pulled out while the buffer that is being played brings another key through it.
    using Message = juce::MidiMessage;
    auto& stream = MidiInputProcessor::stream;
    const auto keyboard = stream.numberOf ("Keyboard");
    PluginCatalog catalog;
    Engine e (catalog);
    e.prepare (48000, 256, 2, 2);
    auto made = std::make_unique<MidiProbe>();
    auto* probe = made.get();
    const auto in = e.add ("midiin", {}), slow = e.add (std::make_unique<SlowMidi>(), {}), filter = e.add ("midifilter", {}), end = e.add (std::move (made), {}), out = e.add ("output", {});
    const Cable cut { slow, 0, filter, 0 };
    check (e.connect ({ in, 0, slow, 0 }) && e.connect (cut) && e.connect ({ filter, 0, end, 0 }) && e.connect ({ end, 0, out, 0 }), "a slow block between the keys and the filter");
    Audio silence (2, 256);
    silence.clear();
    std::atomic<bool> playing { true };
    std::atomic<int> played { 0 };
    std::thread audio ([&]
    {
        for (int i = 0; playing; ++i)
        {
            stream.add (keyboard, Message::noteOn (1, 30 + i % 60, (juce::uint8) 100));
            run (e, silence, 2, 256);
            ++played;
        }
    });
    const auto wait = [&] (int n) { const auto until = played + n; while (played < until) juce::Thread::sleep (1); };
    int hanging = 0, heard = 0;
    for (int i = 0; i < 25; ++i)
    {
        wait (3);
        heard += probe->down.empty() ? 0 : 1;
        e.disconnect (cut);
        wait (3);
        hanging += probe->down.empty() ? 0 : 1;
        e.connect (cut);
    }
    playing = false;
    audio.join();
    check (heard > 20 && hanging == 0, "pulled out 25 times while playing: " + String (heard) + " times keys were heard, " + String (hanging) + " times some went on");
}

static void testMidi()
{
    testMidiCut();
    using Message = juce::MidiMessage;
    auto& stream = MidiInputProcessor::stream;
    const auto keyboard = stream.numberOf ("Keyboard"), pads = stream.numberOf ("Pads");
    check (keyboard != pads && stream.numberOf ("Keyboard") == keyboard, "each device has a number");
    {
        MidiInputs::Labels labels;
        check (labels.labelFor ("Keys", "a", {}) == "Keys" && labels.labelFor ("Keys", "b", { "Keys" }) == "Keys (2)" && labels.labelFor ("Keys", "c", { "Keys", "Keys (2)" }) == "Keys (3)",
               "two of the same model have different names");
        labels.remember ("a", "Keys");
        labels.remember ("b", "Keys (2)");
        check (labels.labelFor ("Keys", "b", {}) == "Keys (2)" && labels.labelFor ("Keys", "a", { "Keys (2)" }) == "Keys", "and keep them, whichever comes back first");
        labels.remember ("d", "Keys-2");
        check (labels.labelFor ("Keys", "d", {}) == "Keys-2", "also when the system changes the name");
        check (labels.labelFor ("Keys", "moved", {}) == "Keys" && labels.labelFor ("Keys", "b", { "Keys (2)" }) == "Keys", "a name that is in use is not given again");
    }
    const auto now = [] { return juce::Time::getMillisecondCounterHiRes(); };
    const auto send = [&] (int device, Message m, double ago = 0) { m.setTimeStamp ((now() - ago) / 1000); stream.add (device, m); };
    const auto on = [] (int note, int channel = 1) { return Message::noteOn (channel, note, (juce::uint8) 100); };
    const auto off = [] (int note, int channel = 1) { return Message::noteOff (channel, note, (juce::uint8) 0); };

    PluginCatalog catalog;
    {
        // The groups of the filter.
        using F = MidiFilterProcessor;
        const auto group = [] (const Message& m) { return F::groupOf (m.getRawData()); };
        check (group (on (60)) == F::notes && group (off (60)) == F::notes && group (Message::pitchWheel (1, 9000)) == F::bend
                 && group (Message::channelPressureChange (1, 5)) == F::touch && group (Message::aftertouchChange (1, 60, 5)) == F::touch
                 && group (Message::programChange (1, 5)) == F::program, "filter: notes, bend, touch, program");
        std::map<int, int> wanted;
        for (int cc : { 64, 66, 67, 69 })                       wanted[cc] = F::pedals;
        for (int cc : { 1, 2, 33, 34 })                         wanted[cc] = F::modulation;
        for (int cc : { 4, 7, 8, 10, 11, 36, 39, 40, 42, 43 })  wanted[cc] = F::volume;
        for (int cc : { 0, 32 })                                wanted[cc] = F::program;
        for (int cc : { 5, 37, 65, 68, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 84, 91, 92, 93, 94, 95 })   wanted[cc] = F::sound;
        for (int cc = 120; cc < 128; ++cc)                      wanted[cc] = -1;
        int wrong = 0;
        for (int cc = 0; cc < 128; ++cc)
            wrong += group (Message::controllerEvent (3, cc, 64)) != (wanted.count (cc) > 0 ? wanted[cc] : (int) F::otherControls) ? 1 : 0;
        check (wrong == 0, "filter: every controller is in its group");
        check (group (Message::midiStart()) == F::transport && group (Message::midiStop()) == F::transport && group (Message::midiContinue()) == F::transport
                 && group (Message::midiClock()) == F::transport && group (Message::songPositionPointer (4)) == F::transport, "filter: transport");
    }

    Engine e (catalog);
    e.prepare (48000, 1024, 2, 2);
    Audio silence (2, 1024);
    silence.clear();
    const auto play = [&] (int blocks = 1) { Audio out; for (int i = 0; i < blocks; ++i) out = run (e, silence, 2, 1024); return out; };
    const auto add = [&]
    {
        auto p = std::make_unique<MidiProbe>();
        auto* raw = p.get();
        return std::pair { e.add (std::move (p), {}), raw };
    };

    const auto in = e.add ("midiin", {}), filter = e.add ("midifilter", {}), out = e.add ("output", {}), gate = e.add ("gate", {}), input = e.add ("input", {});
    auto [probeId, probePointer] = add();
    auto* probe = probePointer;
    auto* source = dynamic_cast<MidiInputProcessor*> (e.get (in));

    // Sound and MIDI don't mix.
    check (e.get (in)->numInPorts == 0 && e.get (in)->numOutPorts == 1 && e.get (filter)->numInPorts == 1 && e.get (filter)->numOutPorts == 1, "ports");
    check (! e.canConnect ({ in, 0, gate, 0 }) && ! e.canConnect ({ in, 0, out, 0 }) && ! e.canConnect ({ input, 0, filter, 0 }) && ! e.canConnect ({ input, 0, probeId, 0 })
             && ! e.canConnect ({ probeId, 0, filter, 0 }) && ! e.canConnect ({ filter, 0, gate, 0 }), "MIDI ports connect only with each other");
    check (e.connect ({ in, 0, filter, 0 }) && e.connect ({ filter, 0, probeId, 0 }) && e.connect ({ probeId, 0, out, 0 }) && e.connect ({ input, 0, gate, 0 }) && e.connect ({ gate, 0, out, 0 }),
           "a keyboard, a filter and an instrument, beside a guitar");
    check (! e.canConnect ({ filter, 0, filter, 0 }), "no loops");
    check (! Engine::canBePedal (*e.get (in)) && ! Engine::canBePedal (*e.get (filter)) && ! Engine::canBePedal (*probe), "these are no pedals");
    {
        const Cable sound { gate, 0, out, 0 }, midi { in, 0, filter, 0 };
        const auto cables = e.getCables();
        check (! e.canInsert (sound, e.add ("midifilter", {})) && ! e.canInsert (midi, e.add ("gate", {})), "a block doesn't fit into a cable of the other kind");
        e.insertInto (sound, e.getNodes().back());
        e.insertInto (midi, e.getNodes().back());
        const auto last = e.getNodes();
        e.insertInto (sound, last[last.size() - 2]);
        check (e.getCables().size() >= cables.size(), "and nothing is torn apart when one tries");
        for (auto id : std::vector<NodeID> (last.end() - 2, last.end()))
            e.remove (id, true);
        check (e.getCables().size() == cables.size() && e.isMidi (midi) && ! e.isMidi (sound), "then all is as before");
    }

    // Time.
    play (8);
    probe->heard.clear();
    send (keyboard, on (60), 15);
    send (keyboard, off (60), 12);
    send (keyboard, on (64), 5);
    play();
    check (probe->heard.size() == 3, "three messages arrive");
    if (probe->heard.size() == 3)
    {
        near ((double) (probe->heard[1].at - probe->heard[0].at), 144, 1.1, "what is 3 ms apart stays 3 ms apart");
        near ((double) (probe->heard[2].at - probe->heard[1].at), 336, 1.1, "and 7 ms");
    }
    check (probe->down.size() == 1, "the second key is down");
    check (play().getMagnitude (0, 0, 1024) > 0.2f, "and heard");
    send (keyboard, off (64));
    play();
    check (probe->silent() && play (2).getMagnitude (0, 512, 512) < 1e-6f, "and released");
    {
        // A buffer of the device that is larger than ours is played in pieces.
        probe->heard.clear();
        const auto start = probe->time;
        send (keyboard, on (60), 70);
        send (keyboard, off (60), 20);
        Audio big (2, 4096), result (2, 4096);
        big.clear();
        const float* const ins[] = { big.getReadPointer (0), big.getReadPointer (1) };
        float* const outs[] = { result.getWritePointer (0), result.getWritePointer (1) };
        e.process (ins, 2, outs, 2, 4096);
        check (probe->heard.size() == 2, "both arrive in a large buffer");
        if (probe->heard.size() == 2)
        {
            near ((double) (probe->heard[1].at - probe->heard[0].at), 2400, 1.1, "50 ms apart in a large buffer");
            check (probe->heard[0].at - start < 1300 && probe->heard[0].at - start > 300, "at the right place in it: " + String (probe->heard[0].at - start));
        }
    }
    probe->heard.clear();
    send (keyboard, on (60));
    send (keyboard, off (60));
    send (keyboard, Message::controllerEvent (1, 7, 90));
    juce::Thread::sleep (700);      // the sound is interrupted
    play();
    check (probe->count (0x90) == 0 && probe->controls[7] == 90, "keys from long ago are not played, but knobs count");

    // No key may go on for ever.
    const auto hold = [&]
    {
        send (keyboard, on (60));
        send (keyboard, on (67, 3));
        send (keyboard, Message::controllerEvent (1, 64, 127));
        send (keyboard, Message::pitchWheel (1, 12000));
        play();
        const bool held = probe->down.size() == 2 && probe->controls[64] == 127;
        probe->heard.clear();
        return held;
    };
    const auto freed = [&] { play(); return probe->silent() && probe->controls[64] == 0 && std::any_of (probe->heard.begin(), probe->heard.end(), [] (auto& h) { return h.a == 0xe0 && h.b == 0 && h.c == 64; }); };
    check (hold(), "two keys, a pedal and the wheel");
    play (4);
    check (probe->down.size() == 2 && probe->heard.empty(), "stay down");
    stream.lost (pads);
    source->setDevice ("Keyboard");
    play();
    check (probe->silent(), "another choice of device lets go");
    hold();
    stream.lost (pads);
    play();
    check (probe->down.size() == 2, "another device may go");
    source->setDevice ({});
    play();
    hold();
    send (pads, on (40));
    play();
    check (probe->down.size() == 3, "two devices play together");
    stream.lost (pads);
    play();
    check (probe->down.size() == 2 && probe->down.count ({ 9, 40 }) == 0 && probe->down.count ({ 0, 40 }) == 0 && probe->controls[64] == 127, "one of them goes: the other keeps its keys and its pedal");
    {
        // What the computer's clock says after 50 days doesn't matter.
        send (keyboard, on (72), 4294967296.0);
        play();
        check (probe->down.count ({ 0, 72 }) == 1, "a key with an impossible time is played now");
        send (keyboard, off (72), 4294967296.0);
        play();
        check (probe->down.count ({ 0, 72 }) == 0, "and released");
        send (keyboard, on (72), 2000);
        play();
        check (probe->down.count ({ 0, 72 }) == 1, "also when a driver is two seconds late");
        send (keyboard, off (72), 2000);
        play();
    }
    source->setDevice ("Keyboard");
    play();
    hold();
    stream.lost (keyboard);
    check (freed(), "the device is unplugged");
    send (pads, on (40));
    play();
    check (probe->silent(), "only the chosen device is heard");
    source->setDevice ({});
    play();
    send (pads, on (40));
    play();
    check (probe->down.size() == 1, "or all of them");
    send (pads, off (40));
    hold();
    set (e, in, "channel", 3);
    check (freed(), "another channel is chosen");
    send (keyboard, on (60, 1));
    send (keyboard, on (62, 3));
    send (keyboard, Message::midiStart());
    play();
    check (probe->down == std::set<std::pair<int, int>> { { 2, 62 } } && probe->count (0xfa) == 1, "only that channel is heard, and transport");
    set (e, in, "channel", 0);
    play();
    hold();
    e.get (in)->bypassed = true;
    check (freed(), "the input is muted");
    send (keyboard, on (50));
    play();
    e.get (in)->bypassed = false;
    play (2);
    check (probe->silent(), "what was played meanwhile is not heard later");
    {
        // Breath, and pressure on single keys.
        const auto last = [&] (int status, int first) { int v = -1; for (auto& h : probe->heard) if (h.a == status && h.b == first) v = h.c; return v; };
        probe->heard.clear();
        send (keyboard, on (60));
        send (keyboard, Message::aftertouchChange (1, 60, 90));
        send (keyboard, Message::controllerEvent (1, 2, 100));
        send (keyboard, Message::controllerEvent (1, 1, 50));
        play();
        check (last (0xa0, 60) == 90 && last (0xb0, 2) == 100 && last (0xb0, 1) == 50, "pressure on one key, breath and the wheel");
        set (e, filter, "touch", 0);
        play();
        check (last (0xa0, 60) == 0 && last (0xb0, 2) == 100 && probe->down.size() == 1, "aftertouch is switched off: the key has no pressure any more");
        set (e, filter, "mod", 0);
        play();
        check (last (0xb0, 2) == 0 && last (0xb0, 1) == 0, "the same with breath and the wheel");
        set (e, filter, "touch", 1);
        set (e, filter, "mod", 1);
        send (keyboard, off (60));
        play();
        check (probe->silent(), "the key is released");
    }
    hold();
    set (e, filter, "notes", 0);
    play();
    check (probe->silent() && probe->controls[64] == 127, "notes are switched off: the pedal stays");
    send (keyboard, on (50));
    send (keyboard, off (60));
    play();
    check (probe->silent() && probe->count (0x90) == 0, "no more notes");
    set (e, filter, "pedals", 0);
    set (e, filter, "bend", 0);
    play();
    check (probe->controls[64] == 0, "pedals are switched off: no endless sustain");
    probe->heard.clear();
    send (keyboard, Message::controllerEvent (1, 64, 127));
    send (keyboard, Message::controllerEvent (1, 20, 5));
    send (keyboard, Message::allNotesOff (1));
    play();
    check (probe->heard.size() == 2 && probe->controls[64] == 0 && probe->controls[20] == 5, "only what is switched on passes, and \"all notes off\"");
    e.get (filter)->bypassed = true;
    send (keyboard, on (50));
    play();
    check (probe->down.size() == 1, "a filter that is off lets everything through");
    e.get (filter)->bypassed = false;
    play();
    check (probe->silent(), "and lets go when it is on again");
    for (auto* n : { "notes", "pedals", "bend" })
        set (e, filter, n, 1);
    play();

    // Only what was switched off is stopped, each group by itself.
    {
        const std::pair<const char*, Message> samples[] = { { "notes", on (60) }, { "pedals", Message::controllerEvent (1, 67, 1) }, { "bend", Message::pitchWheel (1, 1) },
            { "mod", Message::controllerEvent (1, 1, 1) }, { "touch", Message::channelPressureChange (1, 1) }, { "volume", Message::controllerEvent (1, 11, 1) },
            { "sound", Message::controllerEvent (1, 74, 1) }, { "other", Message::controllerEvent (1, 80, 1) }, { "program", Message::programChange (1, 1) }, { "transport", Message::midiStop() } };
        bool right = true;
        for (auto& [name, own] : samples)
        {
            set (e, filter, name, 0);
            play();
            probe->heard.clear();
            for (auto& [other, m] : samples)
                send (keyboard, m);
            play();
            right = right && probe->heard.size() == std::size (samples) - 1
                 && std::none_of (probe->heard.begin(), probe->heard.end(), [&, &mine = own] (auto& h) { return h.a == mine.getRawData()[0] && h.b == (mine.getRawDataSize() > 1 ? mine.getRawData()[1] : 0); });
            set (e, filter, name, 1);
            send (keyboard, off (60));
            play();
        }
        check (right, "each switch stops its own group and nothing else");
    }

    hold();
    e.disconnect ({ in, 0, filter, 0 });
    check (freed(), "the cable before the filter is pulled out");
    e.connect ({ in, 0, filter, 0 });
    hold();
    e.disconnect ({ filter, 0, probeId, 0 });
    play (2);
    check (probe->down.size() == 2, "this probe does nothing by itself");      // a plugin is told by its block, see below
    e.connect ({ filter, 0, probeId, 0 });
    send (keyboard, off (60));
    send (keyboard, off (67, 3));
    play();
    check (probe->silent(), "connected again");
    hold();
    e.beginEdit (filter);
    e.remove (in, true);
    check (freed(), "the input is removed");
    e.undo();
    play();
    check (e.get (in) != nullptr && e.getCables().size() == 5, "and comes back");
    hold();
    e.prepare (48000, 512, 2, 2);
    e.prepare (48000, 1024, 2, 2);
    check (freed(), "the audio device has changed");
    hold();
    for (int i = 0; i < 5000; ++i)
        send (keyboard, Message::controllerEvent (1, 20, i & 127));
    check (freed(), "too much at once");
    {
        // A filter that is removed from the chain.
        hold();
        e.beginEdit (filter);
        e.remove (filter, true);
        check (e.canConnect ({ in, 0, filter, 0 }) == false && e.getCables().size() == 4, "without the filter, the input plays the instrument");
        probe->down.clear();
        send (keyboard, on (72));
        play();
        check (probe->down.size() == 1, "and is heard");
        send (keyboard, off (72));
        play();
        e.undo();
        play();
    }

    // Several keyboards for one instrument, and one for several.
    {
        auto [second, other] = add();
        const auto in2 = e.add ("midiin", {});
        dynamic_cast<MidiInputProcessor*> (e.get (in2))->setDevice ("Pads");
        source = dynamic_cast<MidiInputProcessor*> (e.get (in));
        source->setDevice ("Keyboard");
        e.connect ({ in2, 0, probeId, 0 });
        e.connect ({ in, 0, second, 0 });
        play();
        probe->down.clear();
        send (keyboard, on (60));
        send (pads, on (36));
        play();
        check (probe->down.size() == 2 && other->down.size() == 1, "two inputs for one instrument, one input for two");
        send (keyboard, off (60));
        send (pads, off (36));
        play();
        check (probe->silent() && other->silent(), "and released");
        e.remove (second, false);
        e.remove (in2, false);
    }

    // State.
    {
        set (e, filter, "transport", 0);
        set (e, in, "channel", 5);
        const auto tree = e.save();
        Engine copy (catalog);
        check (copy.load (tree), "loads");
        int cables = 0;
        for (auto id : copy.getNodes())
        {
            if (auto* i = dynamic_cast<MidiInputProcessor*> (copy.get (id)))
                check (i->getDevice() == "Keyboard" && i->param ("channel")->get() == 5.0f, "the device and the channel are stored");
            if (copy.get (id)->kind == "midifilter")
                check (! copy.get (id)->param ("transport")->on() && copy.get (id)->param ("notes")->on(), "the switches are stored");
        }
        for (auto& c : copy.getCables())
            cables += copy.isMidi (c) ? 1 : 0;
        check (cables == 1, "and the cables between blocks that exist here");
        const auto pasted = copy.paste (e.copy (in), {});
        check (dynamic_cast<MidiInputProcessor*> (copy.get (pasted))->getDevice() == "Keyboard", "copied with its device");
    }

    // A cable shows what runs through it.
    {
        set (e, in, "channel", 0);
        play (8);
        e.get (in)->outPeak = 0;
        auto& outline = e.get (in)->outlines[0];
        auto from = outline.position();
        play (10);
        float high = 0;
        outline.read (from, [&] (float, float h) { high = juce::jmax (high, h); });
        check (high == 0 && e.get (in)->outPeak == 0.0f, "nothing moves without MIDI");
        send (keyboard, on (60));
        play (2);
        outline.read (from, [&] (float low, float h) { high = juce::jmax (high, h, -low); });
        check (high > 0.4f && e.get (in)->outPeak > 0.4f && e.get (in)->lastMidi == 0x643c90u, "a key makes a pulse");
        send (keyboard, off (60));
        for (int i = 0; i < 50; ++i)
            send (keyboard, Message::midiClock());
        play (20);
        e.get (in)->outPeak = 0;
        play();
        check (e.get (in)->outPeak == 0.0f && e.get (in)->lastMidi == 0x003c80u, "the clock doesn't");
        for (int cc : { 0xfe, 0xf0 })
            stream.add (keyboard, cc == 0xfe ? Message (cc) : Message::createSysExMessage ("abc", 3));
        probe->heard.clear();
        play();
        check (probe->heard.empty(), "active sensing and system exclusive stay out");
    }

    {
        // Programs from before instruments were listed know only effects.
        const auto file = File::createTempFile (".xml");
        file.replaceWithText ("<PLUGINS><KNOWNPLUGINS><PLUGIN name=\"Old\" format=\"VST3\" category=\"Fx\" manufacturer=\"A\" file=\"/gone.vst3\" uniqueId=\"1\" isInstrument=\"0\" numInputs=\"2\" numOutputs=\"2\"/>"
                              "<PLUGIN name=\"Synth\" format=\"VST3\" category=\"Instrument\" manufacturer=\"A\" file=\"/gone2.vst3\" uniqueId=\"2\" isInstrument=\"1\" numInputs=\"0\" numOutputs=\"2\"/></KNOWNPLUGINS></PLUGINS>");
        const PluginCatalog old (file);
        check (old.mayLackInstruments() && old.getEffects().size() == 1 && old.getInstruments().size() == 1 && old.getInstruments()[0].name == "Synth", "effects and instruments are told apart, and an old list asks for a scan");
        file.replaceWithText (file.loadFileAsString().replace ("<PLUGINS>", "<PLUGINS instruments=\"1\">"));
        check (! PluginCatalog (file).mayLackInstruments() && ! catalog.mayLackInstruments(), "a new one doesn't");
        file.deleteFile();
    }

   #if JUCE_MAC
    // The synthesizer that every Mac has.
    juce::OwnedArray<juce::PluginDescription> found;
    PluginCatalog::scanHere ("AudioUnit", "AudioUnit:Synths/aumu,dls ,appl", found);
    check (found.size() == 1 && found[0]->isInstrument, "finds Apple's synthesizer");
    if (found.isEmpty())
        return;
    Engine s (catalog);
    s.prepare (48000, 512, 2, 2);
    const auto keys = s.add ("midiin", {}), synth = s.addPlugin (*found[0], {}), to = s.add ("output", {});
    auto* block = dynamic_cast<PluginProcessor*> (s.get (synth));
    check (block->getInstance() != nullptr && block->kind == "instrument" && block->numInPorts == 1 && block->isMidi (true, 0) && ! block->isMidi (false, 0), "loads it " + block->errorText());
    if (block->getInstance() == nullptr)
        return;
    check (s.connect ({ keys, 0, synth, 0 }) && s.connect ({ synth, 0, to, 0 }), "connects it");
    Audio nothing (2, 24000);
    nothing.clear();
    const auto sound = [&] { const auto r = run (s, nothing, 2, 512); return r.getMagnitude (0, 12000, 12000); };
    const auto organ = [&] { send (keyboard, Message::programChange (1, 19)); send (keyboard, on (60)); return sound(); };      // it sounds as long as the key is down
    check (sound() < 1e-5f, "silent at first");
    check (organ() > 0.005f && sound() > 0.005f && sound() > 0.005f, "a key plays it");
    const auto stops = [&] { for (int i = 0; i < 7; ++i) sound(); return sound() < 2e-4f; };      // it has a reverb
    check (! stops(), "for as long as it is held");
    send (keyboard, off (60));
    check (stops(), "until it is released");
    check (organ() > 0.005f, "again");
    s.disconnect ({ keys, 0, synth, 0 });
    check (stops(), "pulling out the cable stops it");
    s.connect ({ keys, 0, synth, 0 });
    check (organ() > 0.005f, "again");
    s.beginEdit (keys);
    s.remove (keys, true);
    check (stops(), "so does removing the input");
    s.undo();
    check (organ() > 0.005f, "again");
    block->getInstance()->suspendProcessing (true);
    send (keyboard, off (60));
    run (s, nothing, 2, 512);
    block->getInstance()->suspendProcessing (false);
    check (stops(), "a release that the plugin couldn't hear is made up for");
    check (organ() > 0.005f, "again");
    block->bypassed = true;
    check (sound() < 1e-6f, "muted");
    send (keyboard, off (60));
    sound();
    block->bypassed = false;
    check (stops(), "a key that was released meanwhile stays silent");

    const auto text = describeRig (s, to);
    check (text.contains ("1. MIDI input: all devices, Channel all") && text.contains ("2. " + found[0]->name), "recordings name the keyboard and the instrument: " + text.replace ("\n", " | "));

    Engine t (catalog);
    check (t.load (s.save()) && t.getNodes().size() == 3 && t.getCables().size() == 2, "saved and loaded");
    t.load (s.save(), false);
    t.prepare (48000, 512, 2, 2);
    for (auto id : t.getNodes())
        if (auto* p = dynamic_cast<PluginProcessor*> (t.get (id)))
        {
            check (p->getInstance() == nullptr && p->kind == "instrument", "without plugins, its place is kept");
            send (keyboard, on (60));
            check (run (t, sine (2, 24000, 48000), 2, 512).getMagnitude (0, 0, 24000) == 0.0f, "and is silent");
            check (t.reload (id) && t.getCables().size() == 2, "and it can be loaded later");
            send (keyboard, Message::programChange (1, 19));
            send (keyboard, on (62));
            check (run (t, nothing, 2, 512).getMagnitude (0, 12000, 12000) > 0.005f, "and played");
            break;
        }
   #endif
}

/** Plays the VST3 files named in NAMRIG_TEST_VST3 (separated by ':'), if any. */
static void testVst3()
{
    PluginCatalog catalog;
    for (auto& path : juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("NAMRIG_TEST_VST3", {}), ":", {}))
    {
        juce::OwnedArray<juce::PluginDescription> found;
        PluginCatalog::scanHere ("VST3", path, found);
        check (! found.isEmpty(), "scans " + path);
        if (found.isEmpty())
            continue;

        Engine e (catalog);
        e.prepare (48000, 128, 2, 2);
        const auto in = e.add ("input", {}), fx = e.addPlugin (*found[0], {}), out = e.add ("output", {});
        e.connect ({ in, 0, fx, 0 });
        e.connect ({ fx, 0, out, 0 });
        auto* p = dynamic_cast<PluginProcessor*> (e.get (fx));
        check (p->getInstance() != nullptr, "loads " + p->displayName() + " " + p->errorText());
        const auto r = run (e, sine (2, 48000, 48000), 2, 128);
        check (r.getMagnitude (0, 24000, 24000) > 1e-4f, "plays, level " + String (level (r, 0, 24000)) + ", latency " + String (e.getLatencySamples()));
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const auto tree = e.save();
        e.load (tree);
        check (e.getNodes().size() == 3, "saves and reloads in " + String (juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - start)) + " ms");
    }
}

//==============================================================================
int main (int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI gui;
    RecorderProcessor::toTrash = [] (const File& f) { return f.deleteFile(); };      // nothing of ours goes to the real one
    const std::vector<std::pair<String, std::function<void()>>> suites {
        { "nam", testNam }, { "routing", testRouting }, { "state", testState }, { "drift", testDrift },
        { "fuzz", testFuzz }, { "library", testLibrary }, { "recorder", testRecorder }, { "looper", testLooper }, { "tracks", testTracks }, { "player", testPlayer }, { "plugins", testPlugins },
        { "midi", testMidi }, { "vst3", testVst3 } };

    for (auto& [name, test] : suites)
    {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; ++i)
            wanted = wanted || name == argv[i];
        if (wanted)
        {
            std::printf ("%s\n", name.toRawUTF8());
            test();
        }
    }

    std::printf ("%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
