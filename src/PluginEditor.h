#pragma once

#include "PluginProcessor.h"
#include "ui/BottomControlBar.h"
#include "ui/SourcesPanel.h"
#include "ui/StartScreenComponent.h"
#include "ui/Viewport3DComponent.h"

#include <nowave/scene/SceneFileLoader.h>

#include <juce_gui_basics/juce_gui_basics.h>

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
    nowave::SourcesPanel& getSourcesPanel() noexcept { return sourcesPanel; }
    /** The 3D view (camera, capture); for tests and the screenshot harness (phase 4). */
    nowave::Viewport3DComponent& getViewport3D() noexcept { return viewport3D; }

private:
    void loadRoomFromFile(const juce::File& file);
    void loadRoomPreset(nowave::RoomPresetId presetId);
    void showRoomView(std::shared_ptr<const nowave::RoomMesh> mesh);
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
    std::unique_ptr<juce::FileChooser> sceneChooser;
    juce::TooltipWindow tooltipWindow { this, 700 };

    bool isRoomLoaded { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoWaveAudioProcessorEditor)
};
