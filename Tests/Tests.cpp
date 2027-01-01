// Offline tests for everything below the user interface.
// Usage: NamRigTests <suite>...   (no argument: all suites)

#include "Engine.h"
#include "Library.h"
#include "Recorder.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdio>
#include <functional>
#include <random>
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
static void testRouting()
{
    PluginCatalog catalog;
    constexpr int n = 24000, from = 6000;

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
            juce::Thread::sleep (1);
        }
    });

    std::mt19937 random (42);
    const auto pick = [&] (int n) { return (int) (random() % (unsigned) juce::jmax (1, n)); };
    const auto kinds = Engine::builtInKinds();
    const char* models[] = { "A2.nam", "lstm.nam", "slimmable_container.nam", "wavenet.nam" };
    const auto until = juce::Time::getMillisecondCounter() + 12000;
    int edits = 0;

    while (juce::Time::getMillisecondCounter() < until)
    {
        const auto nodes = e.getNodes();
        const auto any = nodes.empty() ? NodeID() : nodes[(size_t) pick ((int) nodes.size())];
        const auto other = nodes.empty() ? NodeID() : nodes[(size_t) pick ((int) nodes.size())];

        if (pick (4) == 0)
        {
            const auto board = dynamic_cast<BoardProcessor*> (e.get (any)) != nullptr ? any : e.boardOf (other);
            const char* pedals[] = { "gate", "cab", "nam", "split" };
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
                if (nodes.size() < 14) { e.beginEdit(); e.addNam (model (models[pick (4)]), {}); }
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
    const std::vector<std::pair<String, std::function<void()>>> suites {
        { "nam", testNam }, { "routing", testRouting }, { "state", testState }, { "drift", testDrift },
        { "fuzz", testFuzz }, { "library", testLibrary }, { "recorder", testRecorder }, { "plugins", testPlugins },
        { "vst3", testVst3 } };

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
