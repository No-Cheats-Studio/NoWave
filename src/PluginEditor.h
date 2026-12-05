#pragma once

#include "PluginProcessor.h"
#include "ui/BottomControlBar.h"
#include "ui/SourcesPanel.h"
#include "ui/StartScreenComponent.h"
#include "ui/Viewport3DComponent.h"

#include <nowave/scene/SceneFileLoader.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

class NoWaveAudioProcessorEditor final : public juce::AudioProcessorEditor
{
public:
    explicit NoWaveAudioProcessorEditor(NoWaveAudioProcessor& processor);
    ~NoWaveAudioProcessorEditor() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;

    /**
     * Message thread. Reads a scene JSON (at most 4 MiB), parses it and makes it the room of the
     * processor (setRoomScene). The error text is short and names no path.
     */
    static juce::Result loadSceneFile(NoWaveAudioProcessor& processor, const juce::File& file);
    /** Loads an OBJ/FBX room through the UTF-16 path of the file (umlauts in folder names work). */
    static nowave::SceneLoadResult loadRoomFile(const juce::File& file);
    /** loadSceneFile() plus the editor: shows the room, or the error in the status line. */
    void openSceneFile(const juce::File& file);
    /** Text of the scene status line (empty if none); for tests. */
    juce::String getSceneStatus() const { return sceneStatusLabel.getText(); }
    /**
     * The hint line (F13a, P4-07): the first hint of the room (RoomView::hints) and the number of
     * further ones; the tooltip lists all of them, one per line. Shown under the toolbar while a room
     * is shown and has hints; the label shortens a long text with an ellipsis. For tests.
     */
    juce::String getRoomHint() const { return roomHintLabel.getText(); }
    juce::String getRoomHintTooltip() { return roomHintLabel.getTooltip(); }
    bool isRoomHintVisible() const { return roomHintLabel.isVisible(); }
    nowave::SourcesPanel& getSourcesPanel() noexcept { return sourcesPanel; }
    /** The 3D view (camera, capture); for tests and the screenshot harness (phase 4). */
    nowave::Viewport3DComponent& getViewport3D() noexcept { return viewport3D; }

private:
    void loadRoomFromFile(const juce::File& file);
    void loadRoomPreset(nowave::RoomPresetId presetId);
    /** Shows the 3D view instead of the start screen (the viewport takes the room from the processor). */
    void showRoomView();
    /** The viewport took over a room of another generation: hint line, start screen -> 3D view. */
    void roomViewChanged(const nowave::RoomView& view);
    void showRoomHints(const std::vector<juce::String>& hints);
    /** Furniture edits of the viewport: the processor applies them; a failure goes to the status line. */
    juce::Result applyRoomEdit(const nowave::RoomEdit& edit);
    void showStartScreen();
    void chooseSceneFile();
    void setSceneStatus(const juce::String& message, bool isError);

    NoWaveAudioProcessor& audioProcessor;

    nowave::StartScreenComponent startScreen;
    nowave::Viewport3DComponent viewport3D;
    nowave::BottomControlBar bottomControlBar;
    nowave::SourcesPanel sourcesPanel;
    juce::TextButton openSceneButton { "Open Scene..." };
    juce::Label sceneStatusLabel;
    juce::Label roomHintLabel;
    std::unique_ptr<juce::FileChooser> sceneChooser;
    juce::TooltipWindow tooltipWindow { this, 700 };

    bool isRoomLoaded { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoWaveAudioProcessorEditor)
};
