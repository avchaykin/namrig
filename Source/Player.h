#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>

/** Plays one recording, a WAV or MP3 file, along with everything else. */
class Player
{
public:
    Player();
    ~Player();

    //=== Message thread =======================================================
    /** From the beginning, instead of what is playing now. Returns an error, or nothing. */
    juce::String play (const juce::File&, double deviceRate);
    /** Fades out and closes the file. */
    void stop();
    /** Only this recording, as WAV or MP3: before it is replaced, moved or deleted. */
    void stop (const juce::File& f) { if (isPlaying() && file.withFileExtension ({}) == f.withFileExtension ({})) stop(); }
    bool isPlaying() const { return session != nullptr; }
    juce::File getFile() const { return file; }
    double seconds() const;                     // since the beginning
    /** Call often: closes the file when it has ended. */
    void tick();

    /** Which channels of the device, and how loud. */
    void setOutput (int left, int right, float gain, bool mono = false);     // -1: none
    /** Silent from the next block on, from any thread. The next tick() closes the file. */
    void end() { ended = true; }

    //=== Audio thread =========================================================
    /** Adds the sound to these channels. */
    void add (float* const* out, int numOut, int n, double deviceRate) noexcept;

private:
    struct Session;
    std::unique_ptr<Session> session;
    std::atomic<Session*> active { nullptr };
    std::atomic<bool> ended { false };
    std::atomic<bool> busy { false };           // the audio thread is using `active`
    std::atomic<int> left { 0 }, right { 1 };
    std::atomic<float> gain { 1 };
    std::atomic<bool> mono { false };
    juce::File file;
};
