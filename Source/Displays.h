#pragma once

#include "Looper.h"
#include "Spectrum.h"
#include "Theme.h"

/** The sound by frequency: what is there now, and below it what was there in the last seconds. */
class SpectrumDisplay final : public juce::Component
{
public:
    SpectrumDisplay() { setRepaintsOnMouseActivity (true); }
    void update (SpectrumProcessor&);           // about 30 times a second
    /** The loudest frequency, or the one under the pointer, with the name of the note. */
    juce::String caption() const;
    float levelAt (double hz) const;            // dB, as drawn
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent& e) override { pointer = e.x; }
    void mouseExit (const juce::MouseEvent&) override   { pointer = -1; }

private:
    static constexpr double lowest = 20, highest = 20000;
    static constexpr int axisHeight = 16;
    double frequencyAt (double x) const { return lowest * std::pow (highest / lowest, x / juce::jmax (1, getWidth())); }
    double placeOf (double hz) const    { return std::log (hz / lowest) / std::log (highest / lowest) * getWidth(); }
    void allocate();
    void analyse (const SpectrumProcessor&);
    void addRow();
    void drawRows();
    void chooseColours();
    /** The spectrogram as mountains in the mist: a line for each third of a second. */
    void drawRidges (juce::Graphics&, juce::Rectangle<int>) const;
    static constexpr int ridgeGap = 9;          // rows, and pixels from one line to the next
    bool ridges = false;
    int rowInRidge = 0;                         // how many rows the newest line consists of, less one

    int view = 0, order = 0, pointer = -1;
    float floor = -90;
    juce::uint32 seen = 0;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window, work, power;
    std::vector<float> now, shown, hold;        // dB, one for each column
    double loudest = 0;
    float loudestLevel = -200;

    // The spectrogram is a ring of rows: the picture is never moved.
    juce::Image picture;
    std::vector<juce::uint8> rows;
    int columns = 0, numRows = 0, newest = 0;
    std::array<juce::Colour, 256> colours;      // of the spectrogram, from silence to the loudest
    int palette = 0, drawnPalette = -1, drawnScheme = -1;
};

/** The tracks of one channel of a looper, one below the other: their waveforms, what is playing
    now, and their lengths. While recording, bars and beats. Tracks can be dragged and removed. */
class LoopDisplay final : public juce::Component,
                          public juce::SettableTooltipClient
{
public:
    explicit LoopDisplay (int channelToShow) : channel (channelToShow) {}
    static constexpr int trackHeight = 28;
    const int channel;

    void update (const LooperProcessor&);
    int wantedHeight() const { return juce::jmax (1, (int) tracks.size()) * trackHeight; }
    juce::String text (int track = 0) const { return track < (int) tracks.size() ? tracks[(size_t) track].label : "empty"; }
    /** Bars are counted before the recording begins. */
    bool waits() const { return std::any_of (tracks.begin(), tracks.end(), [] (auto& t) { return t.now.wait > 0; }); }
    int slotAt (int y) const { return juce::isPositiveAndBelow (y / trackHeight, (int) tracks.size()) ? tracks[(size_t) (y / trackHeight)].now.slot : -1; }
    juce::Rectangle<int> boxOf (int track) const;
    juce::Rectangle<int> removeButton (int track) const { return boundsOf (track).removeFromRight (16); }
    /** A track would be dropped here. */
    void setTarget (bool shouldBe) { if (std::exchange (target, shouldBe) != shouldBe) repaint(); }

    std::function<void (int slot)> onRemove;
    std::function<void (int slot, const juce::MouseEvent&)> onDrag, onDrop;
    std::function<void (const juce::MouseEvent&)> onOther;          // not for a track

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover (-1); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool hitTest (int, int y) override { return slotAt (y) >= 0; }

private:
    static constexpr int barWidth = 3;
    struct Shape
    {
        LooperProcessor::Picture now {};
        std::vector<float> bars;            // -1: nothing there yet
        juce::String label;
        bool records() const;
    };
    juce::Rectangle<int> boundsOf (int track) const { return getLocalBounds().withHeight (trackHeight).translated (0, track * trackHeight).withTrimmedBottom (2); }
    int numBars() const { return juce::jmax (1, (getWidth() - 88) / barWidth); }
    void drawTrack (juce::Graphics&, int index) const;
    void hover (int slot);

    std::vector<Shape> tracks;
    int hovered = -1, pressed = -1;         // slots
    bool target = false, dragging = false, removing = false;
};

/** What a MIDI block sends: `out ■ note C#3  force 100        ch 1` */
class MidiMonitor final : public juce::Component
{
public:
    MidiMonitor() { setInterceptsMouseClicks (false, false); }
    /** The last message (see RigProcessor::lastMidi), and whether it has just been sent. */
    void update (juce::uint32 message, bool active);
    void paint (juce::Graphics&) override;
    static juce::String describe (juce::uint32 message);

private:
    juce::uint32 shown = 0;
    bool lit = false;
};
