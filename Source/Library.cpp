#include "Library.h"

#include <algorithm>

using juce::File;
using juce::String;

bool LibraryEntry::matches (const juce::StringArray& words) const
{
    const auto all = name + " " + folder + " " + gear + " " + tone + " " + type;
    for (auto& w : words)
        if (! all.containsIgnoreCase (w))
            return false;
    return true;
}

Library::Library() : Thread ("Library scan") {}
Library::~Library() { stopThread (10000); }

void Library::setFolders (const juce::StringArray& f)
{
    stopThread (10000);
    folders = f;
    rescan();
}

void Library::rescan()
{
    if (! isThreadRunning())
        startThread (Priority::background);
}

std::vector<LibraryEntry> Library::getEntries() const
{
    const std::lock_guard<std::mutex> lock (mutex);
    return entries;
}

std::vector<File> Library::siblingsOf (const File& file) const
{
    const std::lock_guard<std::mutex> lock (mutex);
    std::vector<File> result;
    for (auto& e : entries)
        if (e.file.getParentDirectory() == file.getParentDirectory() && e.isImpulse == ! file.hasFileExtension ("nam"))
            result.push_back (e.file);
    return result;
}

File Library::locate (const File& missing) const
{
    // Many packs contain a "Clean.nam": compare the parent folders too, and
    // rather find nothing than silently load a different amplifier.
    const auto score = [&missing] (File candidate)
    {
        int same = 0;
        auto wanted = missing.getParentDirectory();
        for (candidate = candidate.getParentDirectory(); same < 8 && candidate.getFileName() == wanted.getFileName()
                                                          && candidate.getFileName().isNotEmpty(); ++same)
        {
            candidate = candidate.getParentDirectory();
            wanted = wanted.getParentDirectory();
        }
        return same;
    };

    const std::lock_guard<std::mutex> lock (mutex);
    File best;
    int bestScore = -1, candidates = 0;
    bool tie = false;
    for (auto& e : entries)
    {
        if (e.file.getFileName() != missing.getFileName())
            continue;
        ++candidates;
        const auto s = score (e.file);
        if (s == bestScore)
            tie = true;
        else if (s > bestScore)
        {
            bestScore = s;
            best = e.file;
            tie = false;
        }
    }
    return candidates == 1 || (bestScore > 0 && ! tie) ? best : File();
}

/** Returns the text of the top-level "metadata" object without parsing the
    weights after it, which are nearly all of the file. */
static String metadataJson (const File& file)
{
    juce::FileInputStream in (file);
    if (! in.openedOk())
        return {};

    juce::MemoryBlock head;
    in.readIntoMemoryBlock (head, 65536);
    const auto* s = static_cast<const char*> (head.getData());
    const auto size = head.getSize();
    int depth = 0;
    bool inString = false, escaped = false, wanted = false;
    size_t stringStart = 0, objectStart = 0;

    for (size_t i = 0; i < size; ++i)
    {
        const auto c = s[i];

        if (inString)
        {
            if (escaped)            escaped = false;
            else if (c == '\\')     escaped = true;
            else if (c == '"')
            {
                inString = false;
                if (depth == 1)
                    wanted = std::string_view (s + stringStart, i - stringStart) == "metadata";
            }
        }
        else if (c == '"')
        {
            inString = true;
            stringStart = i + 1;
        }
        else if (c == '{' || c == '[')
        {
            if (++depth == 2 && wanted && c == '{')
                objectStart = i;
        }
        else if (c == '}' || c == ']')
        {
            if (--depth == 1 && objectStart > 0)
                return String::fromUTF8 (s + objectStart, (int) (i + 1 - objectStart));
        }
        else if (c == ',' && depth == 1)
        {
            wanted = false;
        }
    }

    return {};
}

LibraryEntry Library::readEntry (const File& file)
{
    LibraryEntry e;
    e.file = file;
    e.name = file.getFileNameWithoutExtension();
    e.isImpulse = ! file.hasFileExtension ("nam");

    if (e.isImpulse)
    {
        e.type = "ir";
        return e;
    }

    const auto json = juce::JSON::parse (metadataJson (file));
    const auto text = [&json] (const char* key)
    {
        const auto v = json.getProperty (key, {});
        return v.isString() ? v.toString().trim() : String();
    };

    const auto make = text ("gear_make"), model = text ("gear_model");
    e.gear = model.startsWithIgnoreCase (make) ? model : (make + " " + model).trim();
    e.tone = text ("tone_type").replace ("_", " ");
    e.type = text ("gear_type").replace ("_", "+");
    return e;
}

void Library::run()
{
    std::vector<LibraryEntry> found;
    decltype (cache) fresh;
    const auto roots = folders;

    for (auto& root : roots)
    {
        const File dir (root);
        if (! dir.isDirectory())
            continue;

        for (const auto& item : juce::RangedDirectoryIterator (dir, true, "*",
                                                              File::findFilesAndDirectories | File::ignoreHiddenFiles,
                                                              File::FollowSymlinks::noCycles))
        {
            if (threadShouldExit())
                return;

            // Everything is listed, so that a scan can be stopped quickly anywhere.
            const auto file = item.getFile();
            if (item.isDirectory() || ! file.hasFileExtension ("nam;wav;aif;aiff"))
                continue;
            const auto path = file.getFullPathName();
            if (fresh.count (path) > 0)
                continue;   // folders may overlap

            const auto modified = item.getModificationTime().toMilliseconds();
            const auto known = cache.find (path);
            auto entry = known != cache.end() && known->second.first == modified ? known->second.second
                                                                                 : readEntry (file);
            const auto below = file.getParentDirectory().getRelativePathFrom (dir);
            entry.folder = dir.getFileName() + (below == "." ? String() : "/" + below);
            fresh[path] = { modified, entry };
            found.push_back (std::move (entry));
        }
    }

    std::sort (found.begin(), found.end(), [] (const auto& a, const auto& b)
    {
        const auto c = a.folder.compareNatural (b.folder);
        return c != 0 ? c < 0 : a.name.compareNatural (b.name) < 0;
    });

    cache = std::move (fresh);
    {
        const std::lock_guard<std::mutex> lock (mutex);
        entries = std::move (found);
    }
    ++generation;
}
