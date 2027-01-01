#pragma once

#include "Processors.h"

#include <functional>
#include <thread>

class Engine;

/** What can be said about a recording. */
struct Mp3Info
{
    juce::String title, comment;
    juce::Time time;
};

/** Makes an MP3 of a WAV file in a thread of its own. */
struct Mp3Job
{
    enum After { keep, trash };      // what happens to the WAV when it has worked

    static std::unique_ptr<Mp3Job> start (const juce::File& from, bool trim, float threshold, const Mp3Info&, After);
    ~Mp3Job();

    juce::File from, to;
    std::atomic<float> progress { 0 };
    std::atomic<int> after { keep };
    std::atomic<bool> done { false };
    juce::String error, note, warning;      // valid once it is done

private:
    void leave (int attempts);
    std::atomic<bool> left { false };
    std::thread thread;
    friend class RecorderProcessor;
};

/** The recordings in the folder, for all recorders. Message thread only. */
namespace recordings
{
    struct Item
    {
        juce::File file;
        juce::String name;              // short: "01-01 18:30:05"
        double seconds = 0;
        bool isMp3 = false;
        juce::int64 size = 0;
        juce::Time changed;
    };
    constexpr int shown = 5;
    const std::vector<Item>& latest();  // the newest first, each only once: as MP3, if there is one
    /** Looks at the folder. Cheap if nothing has changed. */
    void refresh (bool now = false);
    int generation();                   // changes with the list

    /** Makes an MP3 in the background. Then the WAV goes to the trash. */
    void convert (const juce::File& wav, bool trim, float threshold);
    float progress (const juce::File&); // -1: this file is not being converted, by the list or by a recorder
    juce::String takeMessage();         // what the user should know, once

    /** A file that is being written is not in the list. */
    void setBusy (const juce::File&, bool);
}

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
    /** Tests replace it. Called by several threads. */
    static inline std::function<bool (const juce::File&)> toTrash = [] (const juce::File& f) { return f.moveToTrash(); };

    bool start (const juce::String& rig);       // the rig goes into the description of the MP3
    void stop (const juce::String& rig = {});   // mentioned too, if it has changed since
    bool isRecording() const { return threaded != nullptr; }

    bool hasTake() const { return ! isRecording() && take.existsAsFile(); }
    bool isSaved() const { return saved != juce::File() && saved.existsAsFile(); }
    bool isSaving() const { return job != nullptr || recordings::progress (take) >= 0; }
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

    std::unique_ptr<Mp3Job> job;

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
    int listSeen = 0;
};

/** Writes part of a recording as an MP3 with 256 kbit/s. Returns an error, or nothing.
    `progress` gets 0 to 1 and returns false to give up. */
juce::String writeMp3 (juce::AudioFormatReader&, juce::int64 start, juce::int64 end, const juce::File&, const Mp3Info&,
                       const std::function<bool (float)>& progress = {});

/** The part that is louder than this, with a little room around it; empty if nothing is. */
juce::Range<juce::int64> withoutSilence (juce::AudioFormatReader&, float threshold);

/** All blocks that the sound passes on its way to this one, in order, with their settings. */
juce::String describeRig (const Engine&, juce::AudioProcessorGraph::NodeID);
