#pragma once

#include "Looper.h"
#include "Midi.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <map>

/** Every connected MIDI device, while a block wants to hear them. */
class MidiInputs final
{
public:
    /** Call about once a second: devices come and go. True if there are other ones now. */
    bool sync (bool wanted)
    {
        const auto devices = wanted ? juce::MidiInput::getAvailableDevices() : juce::Array<juce::MidiDeviceInfo>();
        // One that was away for a moment is in the list again, but the old connection to it is dead.
        const bool lost = std::any_of (open.begin(), open.end(), [] (auto& p) { return p->gone.load(); });
        if (! lost && devices == known && (int) open.size() == devices.size())
            return false;
        const auto before = names();
        known = devices;        // those that didn't open are tried again: another program may have had them
        for (auto i = open.begin(); i != open.end();)
        {
            // Only the identifier counts: Windows gives the second of two equal names another one when the first goes.
            if (! (*i)->gone && std::any_of (devices.begin(), devices.end(), [&] (auto& d) { return d.identifier == (*i)->identifier; }))
            {
                ++i;
                continue;
            }
            const auto number = (*i)->number;
            i = open.erase (i);         // from now on, nothing more comes from it
            MidiInputProcessor::stream.lost (number);
        }
        for (auto& d : devices)
        {
            if (std::any_of (open.begin(), open.end(), [&d] (auto& p) { return p->identifier == d.identifier; }))
                continue;
            auto port = std::make_unique<Port>();
            port->identifier = d.identifier;
            port->label = labels.labelFor (d.name, d.identifier, names());
            port->number = MidiInputProcessor::stream.numberOf (port->label);
            port->input = juce::MidiInput::openDevice (d.identifier, port.get());
            if (port->input != nullptr)
            {
                port->input->addDisconnectionListener (*port);
                port->input->start();
                labels.remember (d.identifier, port->label);
                open.push_back (std::move (port));
            }
        }
        return names() != before;
    }

    juce::StringArray names() const
    {
        juce::StringArray result;
        for (auto& p : open)
            result.add (p->label);
        return result;
    }

    /** Two keyboards of the same model have the same name. Each keeps its label when it comes back. */
    class Labels
    {
    public:
        juce::String labelFor (const juce::String& name, const juce::String& identifier, const juce::StringArray& taken) const
        {
            if (const auto old = known.find (identifier); old != known.end() && ! taken.contains (old->second))
                return old->second;
            auto label = name;
            for (int i = 2; taken.contains (label); ++i)
                label = name + " (" + juce::String (i) + ")";
            return label;
        }
        void remember (const juce::String& identifier, const juce::String& label) { known[identifier] = label; }

    private:
        std::map<juce::String, juce::String> known;
    };

private:
    struct Port final : juce::MidiInputCallback, juce::ump::DisconnectionListener
    {
        void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m) override
        {
            LooperProcessor::midi.add (m);
            MidiInputProcessor::stream.add (number, m);
        }
        void disconnected() override { gone = true; }

        juce::String identifier, label;
        int number = 0;
        std::atomic<bool> gone { false };
        std::unique_ptr<juce::MidiInput> input;     // the last one here: it goes first, and calls no more
    };

    Labels labels;
    juce::Array<juce::MidiDeviceInfo> known;
    std::vector<std::unique_ptr<Port>> open;
};
