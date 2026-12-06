// Start screen of the editor while there is no room (phase-5 plan 3.3, P5-08a): the brand, one drop
// card for a room file or a scene (.obj, .fbx, .json; click or "Browse files..."), and the built-in
// room presets as cards (name, size; the description is the tooltip). The screen adapts to its
// size: it keeps its content centred, uses two or three preset columns and a compact height for
// small editors, and needs no scrolling from 480 x 520 px upwards.
//
// A file chosen or dropped is handed to the file callback whatever its extension, the editor decides
// what it is (a scene JSON or a mesh) and reports errors through setStatusMessage(). The screen
// itself only accepts the drag of files (isInterestedInFileDrag) and shows the drop highlight when
// one of them has a supported extension.
//
// Threads: message thread only.
#pragma once

#include <nowave/scene/RoomPresets.h>

#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>

namespace nowave
{
class TextLine;

class StartScreenComponent final : public juce::Component,
                                   public juce::FileDragAndDropTarget
{
public:
    using FileSelectedCallback = std::function<void(const juce::File&)>;
    using PresetSelectedCallback = std::function<void(RoomPresetId)>;

    /** Extensions the editor opens: room meshes (.obj, .fbx) and scenes (.json); case does not matter. */
    static bool isSupportedFile(const juce::String& path);
    /** True for a scene file (.json). */
    static bool isSceneFile(const juce::String& path);
    /** Wildcard of the file dialogs: "*.obj;*.fbx;*.json". */
    static const char* fileFilter() noexcept;
    /** The message for a file that is none of the supported kinds (no path). */
    static juce::String unsupportedFileMessage();

    StartScreenComponent(FileSelectedCallback onFileSelected,
                         PresetSelectedCallback onPresetSelected);
    ~StartScreenComponent() override;

    void setStatusMessage(const juce::String& message, bool isError = false);

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseUp(const juce::MouseEvent& event) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    // For tests.
    juce::Button& getBrowseButton() noexcept;
    int getNumPresetCards() const noexcept { return static_cast<int>(presetButtons.size()); }
    juce::Button& getPresetCard(int index) noexcept;
    juce::String getStatusMessage() const;

private:
    void openFileBrowser();

    FileSelectedCallback fileCallback;
    PresetSelectedCallback presetCallback;

    std::unique_ptr<TextLine> brandLine;
    std::unique_ptr<TextLine> taglineLine;
    std::unique_ptr<TextLine> dropTitleLine;
    std::unique_ptr<TextLine> dropCaptionLine;
    std::unique_ptr<TextLine> presetHeaderLine;
    std::unique_ptr<TextLine> statusLine;

    juce::Rectangle<int> dropZoneBounds;
    bool isDragOver { false };

    juce::TextButton browseButton;
    std::vector<std::unique_ptr<juce::Button>> presetButtons;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StartScreenComponent)
};
} // namespace nowave
