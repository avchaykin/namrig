#pragma once

#include "AudioHost.h"
#include "Library.h"
#include "Recorder.h"
#include "Theme.h"

/** What the parts of the user interface share. */
struct App
{
    PluginCatalog& catalog;
    Engine& engine;
    AudioHost& host;
    Library& library;

    std::function<void (NodeID)> openEditor;
    std::function<void (const juce::String&)> say;      // shows a message in the status line
    std::function<juce::StringArray()> midiDevices;     // the connected ones
    std::function<void (const juce::File&)> setRecordings;      // the folder for recordings
};
