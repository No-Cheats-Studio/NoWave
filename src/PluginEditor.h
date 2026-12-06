#pragma once

#include "PluginProcessor.h"
#include "ui/BottomControlBar.h"
#include "ui/EditorLayout.h"
#include "ui/IconButton.h"
#include "ui/MaterialCatalog.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/SidePanelHost.h"
#include "ui/SourcesPanel.h"
#include "ui/StartScreenComponent.h"
#include "ui/TextLine.h"
#include "ui/Viewport3DComponent.h"

#include <nowave/scene/SceneFileLoader.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

/**
 * The plugin editor (phase-5 plan 3.3, P5-08a). From top to bottom: the top bar (brand, scene
 * status, "Open..."), then the dock rail with the side panels on the left (Generator, Materials;
 * the standalone adds Routing through addExternalPanel), the hint line, the 3D view with the
 * sources panel on the right, and the bottom control bar. The rectangles come from
 * nowave::computeEditorLayout (ui/EditorLayout.h); this class only places the children.
 *
 * Size: 880 x 560 to 3840 x 2160 (corner resizer, no zoom; HiDPI is JUCE's and the host's job), the
 * size comes from the processor's state (getEditorSize), else 1280 x 800, and every change is
 * written back (setEditorSize). The NoCheatsLookAndFeel is set on the editor once all children
 * exist, so every child uses it. Nothing overlays the 3D view (its OpenGL window would cover it):
 * a side panel pushes the view aside, and a narrow editor folds the sources panel into an icon column.
 *
 * Files: "Open..." (a menu: room preset, room file, scene), the start screen's Browse and a drop
 * anywhere on the editor take .obj, .fbx and .json; a .json is a scene (loadSceneFile, at most 4 MiB).
 * A file of another kind, or one that cannot be loaded, shows a short message without a path.
 *
 * Threads: message thread only.
 */
class NoWaveAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                         public juce::FileDragAndDropTarget,
                                         private juce::Timer
{
public:
    explicit NoWaveAudioProcessorEditor(NoWaveAudioProcessor& processor);
    ~NoWaveAudioProcessorEditor() override;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;

    /**
     * Message thread. Reads a scene JSON (at most 4 MiB), parses it and makes it the room of the
     * processor (setRoomScene). The error text is short and names no path.
     */
    static juce::Result loadSceneFile(NoWaveAudioProcessor& processor, const juce::File& file);
    /**
     * Reads at most kSceneJsonMaxBytes from the stream into `content` (one byte more is read to see
     * an overrun). False if the stream fails or delivers more than the cap. For loadSceneFile and tests.
     */
    static bool readSceneStream(juce::InputStream& stream, std::string& content);
    /** Loads an OBJ/FBX room through the UTF-16 path of the file (umlauts in folder names work). */
    static nowave::SceneLoadResult loadRoomFile(const juce::File& file);
    /** loadSceneFile() plus the editor: shows the room, or the error in the status line. */
    void openSceneFile(const juce::File& file);
    /**
     * Opens a file by its extension: .json as a scene, .obj and .fbx as a room, anything else is
     * reported as unsupported (status line and start screen). What "Open...", Browse and a drop do.
     */
    void openFile(const juce::File& file);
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
    /**
     * Takes the hints of the room again if they differ from the shown ones. A hint can come after
     * the room itself (R6-M1: the engine finds an open room only when it traces it), and the viewport
     * reports a room only when its generation changes. A timer (2 Hz) calls it; for tests too.
     */
    void refreshRoomHints();
    nowave::SourcesPanel& getSourcesPanel() noexcept { return sourcesPanel; }
    /** The 3D view (camera, capture); for tests and the screenshot harness (phase 4). */
    nowave::Viewport3DComponent& getViewport3D() noexcept { return viewport3D; }

    /**
     * Seam for the standalone (P5-13): adds a panel to the dock (after Generator and Materials).
     * Message thread; false if refused (empty or used id, null component, see SidePanelHost).
     */
    bool addExternalPanel(juce::String id, juce::String title, juce::Path icon, std::unique_ptr<juce::Component> content);

    // Files by drag and drop (anywhere on the editor; the start screen takes its own drops and
    // forwards them to openFile()).
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    // For tests: parts of the editor and the rectangles it last laid out.
    nowave::SidePanelHost& getSidePanels() noexcept { return sidePanels; }
    nowave::StartScreenComponent& getStartScreen() noexcept { return startScreen; }
    nowave::BottomControlBar& getBottomBar() noexcept { return bottomControlBar; }
    juce::TextButton& getOpenButton() noexcept { return openButton; }
    juce::Button& getSourcesToggle() noexcept { return sourcesToggle; }
    bool isRoomShown() const noexcept { return isRoomLoaded; }
    const nowave::EditorRects& getLayoutRects() const noexcept { return layoutRects; }

private:
    void loadRoomFromFile(const juce::File& file);
    void loadRoomPreset(nowave::RoomPresetId presetId);
    /** Shows the 3D view instead of the start screen (the viewport takes the room from the processor). */
    void showRoomView();
    /** The viewport took over a room of another generation: hint line, start screen -> 3D view. */
    void roomViewChanged(const nowave::RoomView& view);
    void showRoomHints(const std::vector<juce::String>& hints);
    void timerCallback() override { refreshRoomHints(); }
    std::vector<juce::String> shownHints;
    /** Furniture edits of the viewport: the processor applies them; a failure goes to the status line. */
    juce::Result applyRoomEdit(const nowave::RoomEdit& edit);
    void showStartScreen();
    void showOpenMenu();
    void chooseRoomFile();
    void chooseSceneFile();
    void chooseFile(const juce::String& title, const char* filter);
    void toggleSources();
    void setSceneStatus(const juce::String& message, bool isError);
    /** Runs the layout again and, if the editor is not just being built, writes the size back. */
    void layoutChanged();
    nowave::LayoutState currentLayoutState() const;

    // Held first, so that it outlives every child (they are destroyed in reverse order).
    juce::SharedResourcePointer<nowave::NoCheatsLookAndFeel> lookAndFeel;

    NoWaveAudioProcessor& audioProcessor;
    nowave::MaterialCatalog materialCatalog;

    nowave::StartScreenComponent startScreen;
    nowave::Viewport3DComponent viewport3D;
    nowave::BottomControlBar bottomControlBar;
    nowave::SourcesPanel sourcesPanel;
    nowave::SidePanelHost sidePanels;
    nowave::TextLine brandLine;
    nowave::TextLine sceneStatusLabel;
    nowave::TextLine roomHintLabel;
    juce::TextButton openButton { "Open..." };
    nowave::IconButton sourcesToggle { "Sources", nowave::icons::sources() };
    std::unique_ptr<juce::FileChooser> fileChooser;
    juce::TooltipWindow tooltipWindow { this, 700 };

    nowave::EditorRects layoutRects;
    bool isRoomLoaded { false };
    bool sourcesExpanded { false };
    bool isFileDragOver { false };
    bool sizeTracking { false }; // set once the constructor is done: only then a resize is the user's

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoWaveAudioProcessorEditor)
};
