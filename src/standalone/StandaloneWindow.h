// StandaloneWindow: the standalone's main window (phase-3 plan P3-13 step 4, phase-5 P5-13): the plugin
// editor with the "Audio input is muted." banner above it (InputMutedBanner) and a menu bar with
//   File:  Render File..., Batch Render..., Save State..., Load State..., Reset to Default State
//   Audio: Audio Settings... (AudioDeviceSelectorComponent), Mute Audio Input, Routing and Meters
// Routing and the meters are a panel of the editor's dock (RoutingPanel, registered through
// addExternalPanel); "Routing and Meters" opens it. Audio settings, render and batch open in windows of
// their own beside the editor; renders run in the background (RenderRunner) with progress and cancel.
//
// Size: the window is as large as the editor (880 x 560 to 3840 x 2160, the editor's own limits plus the
// menu bar, the banner and the frame), made smaller at the start if the main display is not big enough.
// The editor has no resize corner of its own here: the window frame resizes it, and the size goes into
// the plugin state through the editor as in the plugin. While the banner is shown or hidden the window
// grows or shrinks by its height; the editor keeps its size.
//
// Message thread only.

#pragma once

#include "ui/NoCheatsLookAndFeel.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>

namespace nowave::standalone
{
class StandaloneHost;

/**
 * The look of the whole standalone: the NoCheatsLookAndFeel plus the menu bar of the window, which the
 * base look would draw in the button colour. The app sets it as the default look; the window sets it on
 * itself as well, so the menu bar and the banner match with or without that default.
 */
class StandaloneLookAndFeel final : public nowave::NoCheatsLookAndFeel
{
public:
    void drawMenuBarBackground(juce::Graphics&, int width, int height, bool isMouseOverBar, juce::MenuBarComponent&) override;
    void drawMenuBarItem(juce::Graphics&, int width, int height, int itemIndex, const juce::String& itemText,
                         bool isMouseOverItem, bool isMenuOpen, bool isMouseOverBar, juce::MenuBarComponent&) override;
    juce::Font getMenuBarFont(juce::MenuBarComponent&, int itemIndex, const juce::String& itemText) override;
};

class InputMutedBanner;
class RoutingPanel;
class WindowContent;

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
        routing
    };

    /**
     * `settings` may be nullptr (--smoke): then nothing is stored. The window does not show itself
     * (setVisible); the app does.
     */
    StandaloneWindow(StandaloneHost& host, juce::PropertiesFile* settings);
    ~StandaloneWindow() override;

    /** The plugin editor in the window (nullptr if the processor has none). */
    juce::AudioProcessorEditor* editor() const noexcept { return pluginEditor.get(); }

    /** The banner above the editor (nullptr if the processor has no editor). */
    InputMutedBanner* banner() const noexcept;
    /** The routing panel in the editor's dock (nullptr if the processor has no editor). */
    RoutingPanel* routingPanel() const noexcept;

    /**
     * Does what the menu item does (shows a tool window, opens a file chooser, toggles the input mute,
     * opens the routing panel).
     */
    void perform(MenuItem item);
    /**
     * The tool window of audioSettings, renderFile or renderBatch, created on first use and not shown;
     * nullptr for other items (routing is a panel, see routingPanel()). perform() shows it.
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
    void updateSizeLimits();
    void chooseStateFile(bool save);
    void showMessage(const juce::String& title, const juce::String& message);

    // Held first: it outlives the menu bar, the banner and the editor (members go in reverse order).
    juce::SharedResourcePointer<StandaloneLookAndFeel> lookAndFeel;
    StandaloneHost& host;
    juce::PropertiesFile* settings;
    std::unique_ptr<juce::AudioProcessorEditor> pluginEditor;
    std::unique_ptr<WindowContent> content;       // banner and editor (after the editor: destroyed first)
    std::unique_ptr<juce::Component> placeholder; // shown if the processor has no editor
    std::map<int, std::unique_ptr<juce::DocumentWindow>> tools;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastStateFile;
};
} // namespace nowave::standalone
