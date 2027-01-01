#pragma once

#include "Processors.h"

#include <functional>
#include <thread>

class Engine;

/** The sound that enters is passed on unchanged and, between start() and stop(), written to
    a WAV file. That happens while it plays, so a crash doesn't lose what was recorded.
    save() turns the last take into an MP3.

    The WAV stays in the folder until the take is saved and no longer needed. */
class RecorderProcessor final : public RigProcessor
{
public:
    RecorderProcessor();
    ~RecorderProcessor() override;

    /** Where recordings go. The same for all recorders. */
    static inline juce::File folder;

    bool start (const juce::String& rig);       // the rig goes into the description of the MP3
    void stop (const juce::String& rig = {});   // mentioned too, if it has changed since
    bool isRecording() const { return threaded != nullptr; }

    bool hasTake() const { return ! isRecording() && take.existsAsFile(); }
    bool isSaved() const { return saved != juce::File(); }
    bool isSaving() const { return job != nullptr; }
    void save();
    void discard();                             // to the trash
    double seconds() const;                     // of the take, also while it grows
    juce::String status() const;
    juce::File lastFile() const { return isSaved() ? saved : take; }

    /** A take that was not saved outlives its block: undo brings back both. */
    struct Take
    {
        juce::File file;
        juce::Time started;
        juce::String description;
        juce::int64 length = 0;
        double rate = 48000;
    };
    Take unsavedTake() const;
    void setTake (const Take&);

    /** Saving goes on when its block is removed. Call this before the program ends. */
    static void finishSaving();

    juce::String errorText() const override { return error; }
    bool tick() override;

private:
    void prepare (double, int) override;
    void render (juce::AudioBuffer<float>&) override;

    struct Job
    {
        ~Job() { if (thread.joinable()) thread.join(); }
        juce::File from, to;
        std::atomic<float> progress { 0 };
        std::atomic<bool> done { false }, alone { false };      // alone: the block is gone
        juce::String error, note;               // valid once it is done
        std::thread thread;
    };
    static std::vector<std::unique_ptr<Job>>& jobsLeft();
    std::unique_ptr<Job> job;

    juce::TimeSliceThread disk { "Recorder" };
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> threaded;
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> active { nullptr };
    std::atomic<bool> writing { false }, lost { false }, rateChanged { false }, diskFailed { false };
    std::atomic<juce::int64> written { 0 };
    std::atomic<double> rate { 48000 };
    double takeRate = 48000;

    juce::File take, saved;
    juce::Time started;
    juce::String rigAtStart, description, error, note;
};

/** What can be said about a recording. */
struct Mp3Info
{
    juce::String title, comment;
    juce::Time time;
};

/** Writes part of a recording as an MP3 with 256 kbit/s. Returns an error, or nothing.
    `progress` gets 0 to 1 and returns false to give up. */
juce::String writeMp3 (juce::AudioFormatReader&, juce::int64 start, juce::int64 end, const juce::File&, const Mp3Info&,
                       const std::function<bool (float)>& progress = {});

/** The part that is louder than this, with a little room around it; empty if nothing is. */
juce::Range<juce::int64> withoutSilence (juce::AudioFormatReader&, float threshold);

/** All blocks that the sound passes on its way to this one, in order, with their settings. */
juce::String describeRig (const Engine&, juce::AudioProcessorGraph::NodeID);
