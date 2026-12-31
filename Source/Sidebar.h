#pragma once

#include "App.h"

/** Lists the captures, plugins and building blocks that can be added. */
class Sidebar final : public juce::Component,
                      private juce::ListBoxModel
{
public:
    explicit Sidebar (App&);

    std::function<void (const juce::String&)> onActivate;   // see Canvas::addItem
    std::function<void (juce::StringArray)> onFoldersChanged;
    std::function<void()> onDelete;                         // delete key: concerns the canvas

    void poll();            // looks for changes in the library and the plugin list
    void showTab (int);
    void addFolder();

    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;

private:
    enum Tab { models, plugins, blocks };
    struct Row { juce::String text, tag, item, tip; bool header = false, last = false; };

    void rebuild();
    void updateButtons();
    void removeFolderMenu();

    int getNumRows() override { return (int) rows.size(); }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override;
    void returnKeyPressed (int) override;
    void deleteKeyPressed (int) override { if (onDelete) onDelete(); }
    juce::var getDragSourceDescription (const juce::SparseSet<int>&) override;
    juce::String getTooltipForRow (int) override;

    App& app;
    Tab tab = models;
    juce::TextButton tabs[3];
    juce::TextEditor search;
    juce::ListBox list { {}, this };
    juce::TextButton primary, secondary;
    std::vector<Row> rows;
    juce::String status;
    int libraryGeneration = -1, pluginGeneration = -1;
    std::unique_ptr<juce::FileChooser> chooser;
};
