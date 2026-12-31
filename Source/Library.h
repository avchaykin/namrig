#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <map>
#include <vector>

struct LibraryEntry
{
    juce::File file;
    juce::String name, folder;      // folder: path shown as the section title
    juce::String gear, tone, type;  // from the capture's metadata
    bool isImpulse = false;

    bool matches (const juce::StringArray& words) const;
};

/** Finds captures (.nam) and impulse responses (.wav, .aif) in the user's folders. */
class Library final : private juce::Thread
{
public:
    Library();
    ~Library() override;

    void setFolders (const juce::StringArray&);     // starts a scan
    juce::StringArray getFolders() const { return folders; }
    void rescan();
    bool isScanning() const { return isThreadRunning(); }

    /** Changes whenever the entries have changed. */
    int getGeneration() const { return generation; }
    std::vector<LibraryEntry> getEntries() const;

    /** Entries in the same folder as `file`, for stepping through captures. */
    std::vector<juce::File> siblingsOf (const juce::File&) const;

    /** Finds a file that was moved, by its name. */
    juce::File locate (const juce::File& missing) const;

    static LibraryEntry readEntry (const juce::File&);

private:
    void run() override;

    juce::StringArray folders;
    mutable std::mutex mutex;
    std::vector<LibraryEntry> entries;
    std::map<juce::String, std::pair<juce::int64, LibraryEntry>> cache;    // scan thread only
    std::atomic<int> generation { 0 };
};
