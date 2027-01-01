#pragma once

#include "Looper.h"

#include <juce_audio_devices/juce_audio_devices.h>

/** Every connected MIDI device, while a block wants to hear them. */
class MidiInputs final : private juce::MidiInputCallback
{
public:
    /** Call about once a second: devices come and go. */
    void sync (bool wanted)
    {
        const auto devices = wanted ? juce::MidiInput::getAvailableDevices() : juce::Array<juce::MidiDeviceInfo>();
        if (devices == known && (int) open.size() == devices.size())
            return;
        known = devices;        // those that didn't open are tried again: another program may have had them
        std::erase_if (open, [&] (auto& input) { return ! devices.contains (input->getDeviceInfo()); });
        for (auto& d : devices)
        {
            if (std::any_of (open.begin(), open.end(), [&d] (auto& input) { return input->getDeviceInfo() == d; }))
                continue;
            if (auto input = juce::MidiInput::openDevice (d.identifier, this))
            {
                input->start();
                open.push_back (std::move (input));
            }
        }
    }

    juce::StringArray names() const
    {
        juce::StringArray result;
        for (auto& input : open)
            result.add (input->getName());
        return result;
    }

private:
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m) override { LooperProcessor::midi.add (m); }

    juce::Array<juce::MidiDeviceInfo> known;
    std::vector<std::unique_ptr<juce::MidiInput>> open;
};
