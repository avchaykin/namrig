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
    juce::Colour colourFor (float level) const;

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
    int columns = 0, numRows = 0, newest = 0, drawnScheme = -1;
};

/** One loop: its waveform, what is playing now, and its length. */
class LoopDisplay final : public juce::Component
{
public:
    explicit LoopDisplay (int trackToShow) : track (trackToShow) { setInterceptsMouseClicks (false, false); }
    void update (const LooperProcessor&);
    void paint (juce::Graphics&) override;
    juce::String text() const { return label; }

private:
    const int track;
    std::vector<float> bars;
    LooperProcessor::Shown shown { LooperProcessor::State::empty, 0, 0, 0 };
    juce::String label;
};
