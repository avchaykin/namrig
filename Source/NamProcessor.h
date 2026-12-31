#pragma once

#include "Processors.h"

struct NamModel;

/** Runs a Neural Amp Modeler capture. Loading happens on a background thread
    and the new model is crossfaded in, so captures can be auditioned live. */
class NamProcessor final : public RigProcessor
{
public:
    NamProcessor();
    ~NamProcessor() override;

    void load (const juce::File&);
    juce::File getFile() const { return file; }
    bool isLoading() const     { return loading; }
    bool hasModel() const      { return modelLoaded; }
    bool canChangeSize() const { return resizable; }
    juce::String infoText() const { return info; }

    juce::String displayName() const override;
    juce::String errorText() const override { return error; }
    void writeState (juce::ValueTree&, bool) override;
    void readState (const juce::ValueTree&) override;
    bool tick() override;

private:
    struct Slot;

    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;
    void startLoading();
    void clearModel();

    juce::File file;
    juce::String error, info;
    bool loading = false, modelLoaded = false, resizable = false;
    bool wantedStereo = false, wantedSmall = false;

    std::shared_ptr<Slot> slot;
    Handoff<NamModel> models;
    double rate = 48000;

    Param *input, *output, *normalise, *stereo, *size;
    SmoothGain inGain, outGain;
    juce::AudioBuffer<float> in, incoming, outgoing;

    // A change of capture is crossfaded over several blocks.
    std::unique_ptr<NamModel> previous;
    bool fading = false;
    int fadeAt = 0, fadeLength = 1;
};
