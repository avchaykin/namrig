#include "Sidebar.h"

using juce::String;
using theme::utf;

static constexpr int rowHeight = 20;

Sidebar::Sidebar (App& a) : app (a)
{
    const char* names[] = { "models", "plugins", "blocks" };
    for (int i = 0; i < 3; ++i)
    {
        tabs[i].setButtonText (names[i]);
        tabs[i].onClick = [this, i] { showTab (i); };
        addAndMakeVisible (tabs[i]);
    }

    search.setFont (theme::font());
    search.setTitle ("Search");
    search.setIndents (8, 5);
    search.onTextChange = [this] { rebuild(); };
    search.onEscapeKey = [this] { search.clear(); rebuild(); };
    addAndMakeVisible (search);

    list.setRowHeight (rowHeight);
    list.setTitle ("Library");
    addAndMakeVisible (list);

    primary.onClick = [this]
    {
        if (tab == models)
            addFolder();
        else if (app.catalog.isScanning())
            app.catalog.cancelScan();
        else
            app.catalog.startScan (false);
        poll();
    };
    secondary.onClick = [this]
    {
        if (tab == models)
            removeFolderMenu();
        else
            app.catalog.startScan (true);
        poll();
    };
    addAndMakeVisible (primary);
    addAndMakeVisible (secondary);
    showTab (models);
}

void Sidebar::showTab (int t)
{
    tab = (Tab) t;
    for (int i = 0; i < 3; ++i)
        tabs[i].setToggleState (i == t, juce::dontSendNotification);
    search.setTextToShowWhenEmpty (tab == blocks ? "" : "search", theme::dim());
    rebuild();
    resized();
}

void Sidebar::lookAndFeelChanged()
{
    // The editor keeps the colours that were current when its text was set.
    search.setTextToShowWhenEmpty (tab == blocks ? "" : "search", theme::dim());
    search.applyColourToAllText (theme::ink(), false);
    search.repaint();
}

void Sidebar::updateButtons()
{
    const bool scanning = app.catalog.isScanning();
    primary.setVisible (tab != blocks);
    secondary.setVisible (tab != blocks);
    search.setVisible (tab != blocks);

    if (tab == models)
    {
        primary.setButtonText ("+ add folder");
        secondary.setButtonText ("folders");
        secondary.setEnabled (! app.library.getFolders().isEmpty());
        status = app.library.isScanning() ? "reading folders..." : String();
    }
    else if (tab == plugins)
    {
        primary.setButtonText (scanning ? "stop" : "scan plugins");
        secondary.setButtonText ("rescan all");
        secondary.setEnabled (! scanning);
        const auto failed = app.catalog.getFailed().size();
        status = scanning ? app.catalog.scanStatus()
                          : app.catalog.mayLackInstruments() ? String ("scan again to find instruments")
                          : failed > 0 ? String (failed) + " could not be loaded" : String();
    }
    else
    {
        status.clear();
    }
}

void Sidebar::poll()
{
    const auto l = app.library.getGeneration(), p = app.catalog.getGeneration();
    if ((tab == models && l != libraryGeneration) || (tab == plugins && p != pluginGeneration))
        rebuild();

    const auto before = status;
    updateButtons();
    if (status != before)
        repaint();
}

void Sidebar::rebuild()
{
    libraryGeneration = app.library.getGeneration();
    pluginGeneration = app.catalog.getGeneration();
    const auto words = juce::StringArray::fromTokens (search.getText(), true);
    const auto keep = list.getSelectedRow();
    String section;
    rows.clear();

    const auto add = [&] (const String& group, Row row)
    {
        if (group != section || rows.empty())
        {
            if (! rows.empty())
                rows.back().last = true;
            Row header;
            header.text = section = group;
            header.header = true;
            rows.push_back (header);
        }
        rows.push_back (std::move (row));
    };

    if (tab == models)
    {
        for (auto& e : app.library.getEntries())
            if (e.matches (words))
            {
                juce::StringArray tip { e.name, e.gear, e.tone, e.file.getFullPathName() };
                tip.removeEmptyStrings();
                add (e.folder, { e.name, e.type, (e.isImpulse ? "ir:" : "nam:") + e.file.getFullPathName(), tip.joinIntoString ("\n") });
            }
    }
    else if (tab == plugins)
    {
        auto found = app.catalog.getEffects();
        for (auto& d : app.catalog.getInstruments())
            found.push_back (d);
        for (auto& d : found)
        {
            const auto group = (d.isInstrument ? "instruments: " : "") + d.manufacturerName;
            const auto all = d.name + " " + d.manufacturerName + " " + d.category + " " + d.pluginFormatName + (d.isInstrument ? " instrument synth" : "");
            bool match = true;
            for (auto& w : words)
                match = match && all.containsIgnoreCase (w);
            if (match)
                add (group, { d.name, d.pluginFormatName == "AudioUnit" ? "au" : d.pluginFormatName.toLowerCase(),
                                           "plugin:" + d.createIdentifierString(), d.name + "\n" + d.category + "\n" + d.version });
        }
    }
    else
    {
        const std::map<String, String> tags {
            { "input", "from interface" }, { "output", "to L / R / device" }, { "nam", "amp capture" }, { "cab", "impulse response" },
            { "volume", "level, mute" }, { "gate", "remove hum" }, { "node", "1 in, many out" }, { "split", "1 in, 2 out" }, { "mix2", "2 in, 1 out" }, { "mix4", "4 in, 1 out" },
            { "switchin", "1 of 4 in" }, { "switchout", "1 of 4 out" },
            { "board", "effects in a row" }, { "recorder", "saves mp3" },
            { "midiin", "keyboard, pads" }, { "midifilter", "notes, pedals, cc" },
            { "looper1", "1 loop channel" }, { "looper2", "2 loop channels" }, { "looper", "4 loop channels" }, { "spectrum", "shows pitch" } };
        for (auto& [kind, title] : Engine::builtInKinds())
            add ("building blocks", { title, tags.at (kind), "block:" + kind, {} });
    }

    if (! rows.empty())
        rows.back().last = true;
    list.updateContent();
    if (juce::isPositiveAndBelow (keep, (int) rows.size()))
        list.selectRow (keep, true);
    updateButtons();
    list.repaint();
    repaint();
}

void Sidebar::resized()
{
    auto area = getLocalBounds().reduced (12);
    auto row = area.removeFromTop (24);
    const auto w = (row.getWidth() - 12) / 3;
    for (auto& t : tabs)
    {
        t.setBounds (row.removeFromLeft (w));
        row.removeFromLeft (6);
    }
    area.removeFromTop (10);

    if (tab != blocks)
    {
        search.setBounds (area.removeFromTop (26));
        area.removeFromTop (8);
        auto buttons = area.removeFromBottom (24);
        primary.setBounds (buttons.removeFromLeft ((buttons.getWidth() - 6) * 3 / 5));
        buttons.removeFromLeft (6);
        secondary.setBounds (buttons);
        area.removeFromBottom (26);     // status line
    }
    list.setBounds (area);
}

void Sidebar::paint (juce::Graphics& g)
{
    g.fillAll (theme::paper());
    g.setColour (theme::line());
    theme::fill (g, (float) getWidth() - theme::rule(), 0, theme::rule(), (float) getHeight());

    if (tab != blocks)
    {
        const auto line = getLocalBounds().reduced (12).withTrimmedBottom (24).removeFromBottom (26);
        g.setColour (theme::dim());
        theme::text (g, theme::shorten (status, 34), 12, line);
    }

    if (rows.empty())
    {
        juce::StringArray lines;
        if (search.getText().isNotEmpty())
            lines = { "nothing matches" };
        else if (tab == models)
            lines = { "no captures yet", "", "Add the folders where you", "keep your .nam files.", "Subfolders are included.",
                      "", ".wav impulse responses are", "listed too." };
        else if (tab == plugins)
            lines = { "no plugins yet", "", "Press scan to find your VST3", "and AU effects and", "instruments." };

        auto row = list.getBounds().withHeight (17).translated (2, 6);
        for (int i = 0; i < lines.size(); ++i)
        {
            g.setColour (i == 0 ? theme::ink() : theme::dim());
            theme::text (g, lines[i], (float) row.getX(), row);
            row.translate (0, 17);
        }
    }
}

void Sidebar::paintListBoxItem (int index, juce::Graphics& g, int w, int h, bool isSelected)
{
    if (! juce::isPositiveAndBelow (index, (int) rows.size()))
        return;

    const auto& r = rows[(size_t) index];
    const juce::Rectangle<int> area (w, h);
    const auto cells = (int) ((float) w / theme::cell());

    if (r.header)
    {
        g.setColour (theme::title());
        const auto name = theme::shorten (r.text.isEmpty() ? String ("other") : r.text, cells - 6);
        theme::text (g, utf ("┌ ") + name, 0, area, theme::fontSize, true);
        g.setColour (theme::faint());
        theme::text (g, theme::repeat ("─", cells - name.length() - 5), theme::cell() * (float) (name.length() + 3), area, theme::fontSize, theme::bold());
        return;
    }

    if (isSelected)
    {
        g.setColour (theme::select());
        g.fillRoundedRectangle (area.toFloat().withTrimmedLeft (theme::cell() * 3 - 3).withTrimmedRight (4), 3);
    }

    g.setColour (theme::faint());
    theme::text (g, r.last ? utf ("└─") : utf ("├─"), 0, area, theme::fontSize, theme::bold());
    g.setColour (isSelected ? theme::paper().withAlpha (0.7f) : theme::dim());
    const auto tag = r.tag;
    theme::textRight (g, tag, (float) w - 10, area);
    g.setColour (isSelected ? theme::paper() : theme::ink());
    theme::text (g, theme::shorten (r.text, cells - 6 - tag.length()), theme::cell() * 3, area);
}

void Sidebar::listBoxItemDoubleClicked (int row, const juce::MouseEvent&) { returnKeyPressed (row); }

void Sidebar::returnKeyPressed (int row)
{
    if (juce::isPositiveAndBelow (row, (int) rows.size()) && rows[(size_t) row].item.isNotEmpty() && onActivate)
        onActivate (rows[(size_t) row].item);
}

juce::var Sidebar::getDragSourceDescription (const juce::SparseSet<int>& selection)
{
    const auto row = selection[0];
    if (juce::isPositiveAndBelow (row, (int) rows.size()) && rows[(size_t) row].item.isNotEmpty())
        return rows[(size_t) row].item;
    return {};
}

String Sidebar::getTooltipForRow (int row)
{
    return juce::isPositiveAndBelow (row, (int) rows.size()) ? rows[(size_t) row].tip : String();
}

//==============================================================================
void Sidebar::addFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose a folder with NAM captures");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe = SafePointer<Sidebar> (this)] (const juce::FileChooser& c)
    {
        if (safe == nullptr || c.getResults().isEmpty())
            return;
        auto folders = safe->app.library.getFolders();
        for (auto& f : c.getResults())
            folders.addIfNotAlreadyThere (f.getFullPathName());
        safe->onFoldersChanged (folders);
        safe->showTab (models);
    });
}

void Sidebar::removeFolderMenu()
{
    juce::PopupMenu m;
    const auto folders = app.library.getFolders();
    m.addItem (1000, "Read all folders again");
    m.addSeparator();
    m.addSectionHeader ("Remove from the library (files stay on disk):");
    for (int i = 0; i < folders.size(); ++i)
        m.addItem (i + 1, utf ("× ") + folders[i]);

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (secondary), [safe = SafePointer<Sidebar> (this), folders] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;
        if (chosen == 1000)
            safe->app.library.rescan();
        else
        {
            auto left = folders;
            left.remove (chosen - 1);
            safe->onFoldersChanged (left);
        }
    });
}
