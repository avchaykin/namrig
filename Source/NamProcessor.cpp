#include "NamProcessor.h"

#include <cmath>
#include <iostream>

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"
#include "NAM/slimmable.h"

// The resampler comes from an iPlug2 project and expects two of its constants.
#ifndef DEFAULT_BLOCK_SIZE
 #define DEFAULT_BLOCK_SIZE 1024
#endif
namespace iplug { static constexpr double PI = 3.1415926535897932384626433832795; }
#include "dsp/ResamplingContainer/ResamplingContainer.h"

using juce::String;

//==============================================================================
/** A loaded capture; `lanes` is 2 when left and right are processed separately. */
struct NamModel
{
    using Resampler = dsp::ResamplingContainer<float, 1, 12>;

    struct Lane
    {
        std::unique_ptr<nam::DSP> model;
        std::unique_ptr<Resampler> resampler;
        double dcIn = 0, dcOut = 0;
    };

    std::vector<Lane> lanes;
    double modelRate = 48000, rate = 0, dcCoefficient = 0;
    float normaliseGain = 1;
    bool passThrough = false, resizable = false;
    juce::SmoothedValue<float> gain { 1.0f };
    String info;

    static std::unique_ptr<NamModel> load (const juce::File& file, bool stereo, bool small, double sampleRate)
    {
        auto result = std::make_unique<NamModel>();
        const std::filesystem::path path (reinterpret_cast<const char8_t*> (file.getFullPathName().toRawUTF8()));    // any language, also on Windows
        nam::DspLoadOptions options;
        options.prewarm = false;    // configure() does it, with the right buffer size

        for (int i = 0; i < (stereo ? 2 : 1); ++i)
        {
            nam::dspData data;
            Lane lane;
            lane.model = nam::get_dsp (path, data, options);

            if (lane.model == nullptr)
                throw std::runtime_error ("Unsupported model");
            if (lane.model->NumInputChannels() != 1 || lane.model->NumOutputChannels() != 1)
                throw std::runtime_error ("Only mono captures are supported");

            if (auto* slim = dynamic_cast<nam::SlimmableModel*> (lane.model.get()))
            {
                result->resizable = ! slim->GetSlimmableSizeBreakpoints().empty();
                slim->SetSlimmableSize (small ? 0.0 : 1.0);
            }

            if (i == 0)
            {
                if (const auto r = lane.model->GetExpectedSampleRate(); r > 0)
                    result->modelRate = r;
                if (lane.model->HasLoudness())
                    result->normaliseGain = juce::Decibels::decibelsToGain (juce::jlimit (-40.0f, 40.0f,
                                                (float) (-18.0 - lane.model->GetLoudness())));
                result->info = describe (data);
            }

            result->lanes.push_back (std::move (lane));
        }

        result->configure (sampleRate);
        return result;
    }

    static String describe (const nam::dspData& data)
    {
        const auto text = [&] (const char* key) -> String
        {
            if (data.metadata.is_object())
                if (auto it = data.metadata.find (key); it != data.metadata.end() && it->is_string())
                    return String::fromUTF8 (it->get<std::string>().c_str()).trim();
            return {};
        };

        juce::StringArray parts { text ("gear_make"), text ("gear_model"), text ("tone_type") };
        if (parts[1].startsWithIgnoreCase (parts[0]))
            parts.remove (0);
        parts.removeEmptyStrings();
        return parts.isEmpty() ? String (data.architecture) : parts.joinIntoString (" / ");
    }

    /** Not real-time safe. */
    void configure (double sampleRate)
    {
        rate = sampleRate;
        dcCoefficient = std::exp (-juce::MathConstants<double>::twoPi * 5.0 / rate);
        const bool resample = std::abs (modelRate - rate) > 0.5;

        for (auto& lane : lanes)
        {
            const auto maxBlock = resample ? (int) std::ceil (kMaxBlock * modelRate / rate) + 32 : kMaxBlock;
            lane.model->ResetAndPrewarm (modelRate, maxBlock);

            // A capture with several sizes swaps to the chosen one in its first process()
            // call and frees the other. Do that here, not on the audio thread.
            float silence[16] {}, ignored[16] {};
            float *a = silence, *b = ignored;
            lane.model->process (&a, &b, 16);

            lane.resampler.reset();
            lane.dcIn = lane.dcOut = 0;

            if (resample)
            {
                lane.resampler = std::make_unique<Resampler> (modelRate);
                lane.resampler->Reset (rate, kMaxBlock);
            }
        }

        gain.reset (rate, 0.03);
    }

    int latency() const { return lanes[0].resampler != nullptr ? lanes[0].resampler->GetLatency() : 0; }

    void setNormalise (bool on, bool jump)
    {
        const auto g = on ? normaliseGain : 1.0f;
        if (jump)
            gain.setCurrentAndTargetValue (g);
        else
            gain.setTargetValue (g);
    }

    /** source and dest: two channels each; they must not overlap. */
    void process (const juce::AudioBuffer<float>& source, juce::AudioBuffer<float>& dest, int n)
    {
        for (size_t i = 0; i < lanes.size(); ++i)
        {
            auto& lane = lanes[i];
            // NAM takes a mutable pointer but does not write to its input.
            auto* in = const_cast<float*> (source.getReadPointer ((int) i));
            auto* out = dest.getWritePointer ((int) i);

            if (lane.resampler != nullptr)
            {
                auto* model = lane.model.get();     // one captured pointer: std::function won't allocate
                lane.resampler->ProcessBlock (&in, &out, n, [model] (float** a, float** b, int k) { model->process (a, b, k); });
            }
            else
            {
                lane.model->process (&in, &out, n);
            }

            for (int k = 0; k < n; ++k)
            {
                const double x = out[k];
                lane.dcOut = x - lane.dcIn + dcCoefficient * lane.dcOut;
                lane.dcIn = x;
                out[k] = (float) lane.dcOut;
            }
        }

        if (lanes.size() == 1)
            dest.copyFrom (1, 0, dest, 0, 0, n);

        for (int k = 0; k < n; ++k)
        {
            const auto g = gain.getNextValue();
            dest.getWritePointer (0)[k] *= g;
            dest.getWritePointer (1)[k] *= g;
        }
    }
};

//==============================================================================
/** Where a background load leaves its result. Outlives the processor if needed. */
struct NamProcessor::Slot
{
    std::mutex mutex;
    int wanted = 0;                     // only the newest request counts
    bool ready = false;
    std::unique_ptr<NamModel> model;
    String error;
};

struct LoaderPool
{
    juce::ThreadPool pool { juce::ThreadPoolOptions().withThreadName ("NAM loader").withNumberOfThreads (2) };
};

static LoaderPool& loaderPool()
{
    static juce::SharedResourcePointer<LoaderPool> shared;
    return *shared;
}

NamProcessor::NamProcessor()
    : RigProcessor ("nam", "NAM", 1, 1, Bypass::dry), slot (std::make_shared<Slot>())
{
    input     = &addParam ("input", "Input", "dB", -30, 30, 0);
    output    = &addParam ("output", "Output", "dB", -60, 24, 0, -6);
    normalise = &addToggle ("normalise", "Normalize", true);
    stereo    = &addToggle ("stereo", "Stereo", false);
    size      = &addChoice ("size", "Size", { "Full", "Lite" }, 0);
}

NamProcessor::~NamProcessor()
{
    const std::lock_guard<std::mutex> lock (slot->mutex);
    ++slot->wanted;     // a load still running becomes irrelevant
}

String NamProcessor::displayName() const
{
    return file == juce::File() ? title : file.getFileNameWithoutExtension();
}

void NamProcessor::load (const juce::File& f)
{
    file = f;
    startLoading();
}

void NamProcessor::startLoading()
{
    error.clear();
    loading = true;
    wantedStereo = stereo->on();
    wantedSmall = size->on();

    int request;
    {
        const std::lock_guard<std::mutex> lock (slot->mutex);
        request = ++slot->wanted;
        slot->ready = false;
        slot->model.reset();
    }

    loaderPool().pool.addJob ([s = slot, request, f = file, st = wantedStereo, sm = wantedSmall, sr = rate]
    {
        {
            const std::lock_guard<std::mutex> lock (s->mutex);
            if (request != s->wanted)
                return;
        }

        std::unique_ptr<NamModel> model;
        String problem;

        try
        {
            if (! f.existsAsFile())
                throw std::runtime_error ("File not found");
            model = NamModel::load (f, st, sm, sr);
        }
        catch (const std::exception& e) { problem = String::fromUTF8 (e.what()); }
        catch (...)                     { problem = "Could not load this model"; }

        const std::lock_guard<std::mutex> lock (s->mutex);
        if (request == s->wanted)
        {
            s->model = std::move (model);
            s->error = problem;
            s->ready = true;
        }
    });
}

void NamProcessor::clearModel()
{
    auto empty = std::make_unique<NamModel>();
    empty->passThrough = true;
    models.publish (std::move (empty));
    modelLoaded = resizable = false;
    info.clear();
    setLatency (0);
}

bool NamProcessor::tick()
{
    models.collect();

    if (file != juce::File() && (stereo->on() != wantedStereo || (resizable && size->on() != wantedSmall)))
        startLoading();

    std::unique_ptr<NamModel> model;
    {
        const std::lock_guard<std::mutex> lock (slot->mutex);
        if (! slot->ready)
            return false;
        slot->ready = false;
        model = std::move (slot->model);
        error = slot->error;
    }

    loading = false;

    if (model == nullptr)
    {
        clearModel();
        return true;
    }

    if (std::abs (model->rate - rate) > 0.5)    // the device changed while loading
        model->configure (rate);

    model->setNormalise (normalise->on(), true);
    info = model->info;
    resizable = model->resizable;
    modelLoaded = true;
    setLatency (model->latency());
    models.publish (std::move (model));
    return true;
}

void NamProcessor::writeState (juce::ValueTree& t, bool heavy)
{
    RigProcessor::writeState (t, heavy);
    t.setProperty (ids::file, file.getFullPathName(), nullptr);
}

void NamProcessor::readState (const juce::ValueTree& t)
{
    RigProcessor::readState (t);
    const auto path = t.getProperty (ids::file).toString();

    if (path == file.getFullPathName())
        return;

    if (juce::File::isAbsolutePath (path))
    {
        load (juce::File (path));
        return;
    }

    file = juce::File();
    error.clear();
    loading = false;
    {
        const std::lock_guard<std::mutex> lock (slot->mutex);
        ++slot->wanted;
        slot->ready = false;
        slot->model.reset();
    }
    clearModel();
}

void NamProcessor::prepare (double sampleRate, int maxBlock)
{
    rate = sampleRate;
    in.setSize (2, maxBlock);
    incoming.setSize (2, maxBlock);
    outgoing.setSize (2, maxBlock);
    previous.reset();
    fading = false;
    fadeLength = juce::jmax (1, (int) (sampleRate * 0.02));
    inGain.prepare (sampleRate, *input);
    outGain.prepare (sampleRate, *output);

    if (auto* model = models.settle(); model != nullptr && ! model->passThrough)
    {
        model->configure (sampleRate);
        model->setNormalise (normalise->on(), true);
        setLatency (model->latency());
    }
}

void NamProcessor::render (juce::AudioBuffer<float>& b)
{
    const auto n = b.getNumSamples();
    inGain.update (*input);
    outGain.update (*output);

    if (! fading)
    {
        NamModel* old = nullptr;
        if (models.swap (old))
        {
            previous.reset (old);
            fading = true;
            fadeAt = 0;
        }
    }

    auto* model = models.current();
    const bool twoLanes = model != nullptr && model->lanes.size() > 1;

    for (int i = 0; i < n; ++i)
    {
        const auto g = inGain.next();
        const auto l = b.getSample (0, i), r = b.getSample (1, i);
        in.setSample (0, i, g * (twoLanes ? l : 0.5f * (l + r)));
        in.setSample (1, i, g * r);
    }

    const auto run = [&] (NamModel* m, juce::AudioBuffer<float>& dest)
    {
        if (m == nullptr || m->passThrough)
        {
            for (int c = 0; c < 2; ++c)
                dest.copyFrom (c, 0, b, c, 0, n);
            return;
        }
        m->setNormalise (normalise->on(), false);
        m->process (in, dest, n);
    };

    run (model, incoming);

    if (fading)
    {
        run (previous.get(), outgoing);
        for (int i = 0; i < n; ++i)
        {
            const auto w = juce::jmin (1.0f, (float) (fadeAt + i) / (float) fadeLength);
            for (int c = 0; c < 2; ++c)
                b.setSample (c, i, w * incoming.getSample (c, i) + (1 - w) * outgoing.getSample (c, i));
        }
        fadeAt += n;
        if (fadeAt >= fadeLength)
        {
            models.retire (previous.release());     // deleted on the message thread
            fading = false;
        }
    }
    else
    {
        for (int c = 0; c < 2; ++c)
            b.copyFrom (c, 0, incoming, c, 0, n);
    }

    for (int i = 0; i < n; ++i)
    {
        const auto g = outGain.next();
        b.getWritePointer (0)[i] *= g;
        b.getWritePointer (1)[i] *= g;
    }
}
