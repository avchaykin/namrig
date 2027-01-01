#include "Player.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <thread>

using juce::String;

/** A thread reads and converts the file. The audio thread only takes what is ready. */
struct Player::Session
{
    Session (std::unique_ptr<juce::AudioFormatReader> r, double deviceRate)
        : rate (deviceRate),
          total ((juce::int64) std::ceil ((double) r->lengthInSamples * deviceRate / r->sampleRate)),
          ratio (r->sampleRate / deviceRate),
          fifo ((int) deviceRate + 1),          // a second
          ready (2, (int) deviceRate + 1),
          source (r.release(), true),
          resampler (&source, false, 2),
          step (1.0f / (float) (deviceRate * 0.005))
    {
        reader = std::thread ([this] { read(); });
    }

    ~Session()
    {
        quit = true;
        wake.signal();
        reader.join();
    }

    void read()
    {
        constexpr int block = 1024;
        juce::AudioBuffer<float> sound (2, block);
        resampler.setResamplingRatio (ratio);
        resampler.prepareToPlay (block, rate);
        for (juce::int64 done = 0; done < total && ! quit;)
        {
            const auto n = (int) juce::jmin ((juce::int64) block, total - done);
            if (fifo.getFreeSpace() < n)
            {
                wake.wait (20);
                continue;
            }
            resampler.getNextAudioBlock (juce::AudioSourceChannelInfo (&sound, 0, n));
            int start1, size1, start2, size2;
            fifo.prepareToWrite (n, start1, size1, start2, size2);
            for (int c = 0; c < 2; ++c)
            {
                ready.copyFrom (c, start1, sound, c, 0, size1);
                if (size2 > 0)
                    ready.copyFrom (c, start2, sound, c, size1, size2);
            }
            fifo.finishedWrite (size1 + size2);
            done += n;
        }
        resampler.releaseResources();
        complete = true;
    }

    void add (float* l, float* r, int n, float wanted, bool sum) noexcept
    {
        const bool last = complete;             // read before the fifo
        const auto count = juce::jmin (n, fifo.getNumReady());
        int start1, size1, start2, size2;
        fifo.prepareToRead (count, start1, size1, start2, size2);
        for (int i = 0; i < count; ++i)
        {
            const auto target = stopping ? 0.0f : wanted;
            level = target > level ? juce::jmin (target, level + step * juce::jmax (1.0f, wanted)) : juce::jmax (target, level - step * juce::jmax (1.0f, level));
            const auto at = i < size1 ? start1 + i : start2 + i - size1;
            const auto a = ready.getSample (0, at) * level, b = ready.getSample (1, at) * level;
            if (l == nullptr)
                continue;
            if (r != nullptr)
            {
                l[i] += sum ? (a + b) * 0.5f : a;
                r[i] += sum ? (a + b) * 0.5f : b;
            }
            else
                l[i] += (a + b) * 0.5f;
        }
        fifo.finishedRead (size1 + size2);
        played += count;
        ++blocks;
        if (stopping && level <= 0)
            silent = true;
        if (last && fifo.getNumReady() == 0)
            finished = true;
    }

    const double rate;
    const juce::int64 total;
    const double ratio;
    std::atomic<juce::int64> played { 0 };
    std::atomic<int> blocks { 0 };
    std::atomic<bool> stopping { false }, silent { false }, finished { false }, complete { false }, quit { false };

private:
    juce::AbstractFifo fifo;
    juce::AudioBuffer<float> ready;
    juce::AudioFormatReaderSource source;
    juce::ResamplingAudioSource resampler;
    const float step;
    float level = 0;
    juce::WaitableEvent wake;
    std::thread reader;
};

Player::Player() = default;
Player::~Player() { stop(); }

String Player::play (const juce::File& f, double deviceRate)
{
    stop();
    if (deviceRate <= 0)
        return "No audio device is running";
    auto stream = std::make_unique<juce::FileInputStream> (f);
    std::unique_ptr<juce::AudioFormatReader> reader;
    if (stream->openedOk())
    {
        if (f.hasFileExtension ("mp3"))
            reader.reset (juce::MP3AudioFormat().createReaderFor (stream.release(), true));
        else
            reader.reset (juce::WavAudioFormat().createReaderFor (stream.release(), true));
    }
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0)
        return "Can't play " + f.getFileName();

    ended = false;
    file = f;
    session = std::make_unique<Session> (std::move (reader), deviceRate);
    active = session.get();
    return {};
}

void Player::stop()
{
    if (session == nullptr)
        return;
    // Wait for the fade, but not if no audio device is running.
    session->stopping = true;
    const int first = session->blocks;
    for (int waited = 0; waited < 150 && ! session->silent && ! session->finished; ++waited)
    {
        if (waited > 45 && session->blocks == first)
            break;
        juce::Thread::sleep (1);
    }
    active = nullptr;
    while (busy)
        juce::Thread::yield();
    session.reset();
    file = juce::File();
}

double Player::seconds() const { return session != nullptr ? (double) session->played.load() / session->rate : 0; }

void Player::tick()
{
    if (session != nullptr && session->finished)
        stop();
}

void Player::setOutput (int l, int r, float g, bool m)
{
    mono = m;
    left = l;
    right = r;
    gain = g;
}

void Player::add (float* const* out, int numOut, int n, double deviceRate) noexcept
{
    busy = true;                // stop() waits for this before it deletes the session
    if (auto* s = active.load())
    {
        if (ended || std::abs (s->rate - deviceRate) > 0.5)
            s->finished = true;         // it would have the wrong pitch
        else if (! s->finished)
        {
            const int l = left, r = right;
            const bool hasLeft = juce::isPositiveAndBelow (l, numOut), hasRight = juce::isPositiveAndBelow (r, numOut);
            auto* first = hasLeft ? out[l] : hasRight ? out[r] : nullptr;
            s->add (first, hasLeft && hasRight && l != r ? out[r] : nullptr, n, gain, mono);
        }
    }
    busy = false;
}
