// StandaloneWindow: the standalone's main window (phase-3 plan P3-13 step 4): the plugin editor
// plus a menu bar with
//   File:  Render File..., Batch Render..., Save State..., Load State..., Reset to Default State
//   Audio: Audio Settings... (AudioDeviceSelectorComponent), Mute Audio Input, Routing..., Meters...
// The tools open in windows of their own beside the editor. Renders run in the background
// (RenderRunner) with progress and cancel. Functional, not designed (phase 5 designs it).
//
// Message thread only.

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>

namespace nowave::standalone
{
class StandaloneHost;

class StandaloneWindow final : public juce::DocumentWindow, public juce::MenuBarModel, private juce::ChangeListener
{
public:
    enum MenuItem
    {
        renderFile = 1,
        renderBatch,
        saveState,
        loadState,
        resetState,
        audioSettings,
        muteInput,
        routing,
        meters
    };

    /**
     * `settings` may be nullptr (--smoke): then nothing is stored. The window does not show itself
     * (setVisible); the app does.
     */
    StandaloneWindow(StandaloneHost& host, juce::PropertiesFile* settings);
    ~StandaloneWindow() override;

    /** The plugin editor in the window (nullptr if the processor has none). */
    juce::AudioProcessorEditor* editor() const noexcept { return pluginEditor.get(); }

    /** Does what the menu item does (shows a tool window, opens a file chooser, toggles). */
    void perform(MenuItem item);
    /**
     * The tool window of audioSettings, routing, meters, renderFile or renderBatch, created on first
     * use and not shown; nullptr for other items. perform() shows it.
     */
    juce::DocumentWindow* tool(MenuItem item);

    void closeButtonPressed() override;

    // juce::MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
    void menuItemSelected(int menuItemID, int topLevelMenuIndex) override;

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void storeSettings();
    void chooseStateFile(bool save);
    void showMessage(const juce::String& title, const juce::String& message);

    StandaloneHost& host;
    juce::PropertiesFile* settings;
    std::unique_ptr<juce::AudioProcessorEditor> pluginEditor;
    std::unique_ptr<juce::Component> placeholder; // shown if the processor has no editor
    std::map<int, std::unique_ptr<juce::DocumentWindow>> tools;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastStateFile;
};
} // namespace nowave::standalone
