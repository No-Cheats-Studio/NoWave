// Generator side panel (phase-5 plan 3.1, P5-09, Q21): edits the room parameters of a scene
// document and builds the room from them. The fields hold a draft:
//   Room        name, size (width x length x height, m), floor plan (walls, rotation), patch size, room seed
//   Walls, Floor, Ceiling
//               a list of material shares each (material from the MaterialCatalog, percent or "fill");
//               the placement rule of a share is not shown and stays as it was (R3-N2)
//   Furnishing  on/off, style, density, furnishing seed
// "Generate" turns the draft into a scene document, checks it and hands it to the processor
// (setRoomScene); "Export JSON..." writes the same document as a scene file (writeSceneJson). The
// limits of the fields are those of nowave/generator/GeneratorLimits.h.
//
// Prefill: from RoomView::scene (a preset or a scene), else from the studio preset (a room file or no
// room). Keep-clear zones, the description and the embedded materials come along unchanged. The panel
// follows the room as long as it holds no edits: when the room changes (another scene, a furniture
// edit) it takes the new document; with edits ("unsaved changes") it keeps them.
//
// Not automatable (Q21): the panel adds no parameter and writes nothing to the state itself. Only the
// generated document is stored, by the processor (P5-Q4): edits that were not generated are gone when
// the editor closes, and the status line says "Unsaved changes" while there are some.
//
// Furniture changes (P5-Q5): the document of the room keeps the moved and added pieces; they refer to
// generated ids, which move when the room or the furnishing is generated differently. If the new
// settings differ from the room's document in anything but name and description, and the room has
// such changes, "Generate" asks first (confirmation function, see setConfirmFunction) and drops them
// on "Generate"; "Cancel" leaves everything as it was. A change of the name alone keeps them without a
// question. "Export JSON..." writes what "Generate" would store (changes dropped if they would be).
// A room opened from a file (OBJ/FBX) is only a mesh: "Generate" asks once ("Replace the room file?")
// before it replaces it by a generated scene (P5-14); afterwards the room is a scene and nothing more
// is asked about the file.
//
// Errors: short English texts without paths in the status line (the first problem of the document, the
// error of setRoomScene, "The file could not be written."). Typed numbers are clamped to their range;
// text that is no number goes back to the last value.
//
// Keyboard: Tab goes through the fields in reading order, then "Generate" and "Export JSON..."; a
// focused field scrolls into view. Up/Down change a number by its step (Shift: ten steps), Return or
// leaving the field takes a typed number, Esc is passed on (it closes the panel, SidePanelHost).
//
// The processor and the catalogue are owned by the editor and outlive the panel.
//
// Threads: message thread only (processor calls as in the P4-05b contract). setRoomScene builds the
// room on the calling thread (up to 250 000 triangles).
#pragma once

#include <nowave/generator/SceneDocument.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class NoWaveAudioProcessor;

namespace nowave
{
class MaterialCatalog;

class GeneratorPanel : public juce::Component, private juce::Timer, private juce::FocusChangeListener
{
public:
    GeneratorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog);
    ~GeneratorPanel() override;

    /**
     * The question before furniture changes are dropped: `message` is the text, `answer(true)` goes
     * on with "Generate", `answer(false)` cancels. May answer later (the default shows a dialog and
     * answers when it closes); answering after the panel is gone does nothing.
     */
    using ConfirmFunction = std::function<void(const juce::String& message, std::function<void(bool)> answer)>;
    /** Replaces the default dialog (tests; an empty function restores it). */
    void setConfirmFunction(ConfirmFunction function);

    /** What the fields hold (see the file comment); description and keep-clear zones as prefilled. */
    const nowave::SceneDocument& getDraft() const noexcept;
    /** True while the fields differ from the document they started from ("Unsaved changes"). */
    bool hasUnsavedChanges() const noexcept;
    /** The status line: an error, a note ("Room generated."), "Unsaved changes", or empty. */
    juce::String getStatusText() const;
    bool isStatusError() const noexcept;

    /** Drops the edits and takes the room's document again (studio preset if it has none). */
    void reloadFromRoom();
    /** What the timer does: takes a changed room if there are no unsaved changes. */
    void refresh();
    /**
     * "Generate": checks the draft, asks if furniture changes would be dropped, then sets the room.
     * The outcome is in the status line; a question that is answered later finishes later.
     */
    void generate();
    /**
     * Writes the scene document of the draft (what "Generate" would store) to `file`, replacing it.
     * Fails with a short text without a path if the document is invalid, larger than 4 MiB or the
     * file cannot be written. "Export JSON..." runs this after a file chooser.
     */
    juce::Result exportTo(const juce::File& file);
    /**
     * The control with this component id; nullptr if none. Ids: name, seed, width, length, height,
     * plan.walls, plan.rotation, patch; walls.add, floor.add, ceiling.add; <surface>.<n>.material,
     * .percent, .fill, .remove (row n from 0 of walls, floor, ceiling); furnish.enabled, furnish.style,
     * furnish.density, furnish.seed; status, generate, export.
     */
    juce::Component* findControl(const juce::String& id) const;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;

private:
    class NumberField;
    class ShareRow;
    struct SurfaceBlock;
    struct Controls;
    class Content;

    static void setFurnishingControlsEnabled(Controls& controls, bool enabled);
    void timerCallback() override;
    void globalFocusChanged(juce::Component* focused) override;

    void commitName();
    void commitPendingEdits();
    void editedDraft();
    void updateStatus();
    void applyDraftToControls();
    bool rebuildMaterialChoices(); // true if the list changed
    void rebuildSurface(SurfaceBlock& block);
    void updateSurfaceNumbers(SurfaceBlock& block);
    void addShare(SurfaceBlock& block);
    void removeShare(SurfaceBlock& block, int index);
    void layoutContent();
    void exportWithChooser();
    juce::Result checkDocument(const nowave::SceneDocument& document) const;
    nowave::SceneDocument documentToStore(bool* dropsFurnitureChanges, int* furnitureChangeCount) const;
    void applyGenerated();

    NoWaveAudioProcessor& audioProcessor;
    MaterialCatalog& materials;

    nowave::SceneDocument draft;
    std::string baselineJson;       // canonical JSON of the document the fields started from
    std::uint64_t seenGeneration = 0;
    bool seenAnyRoom = false;
    bool dirty = false;
    juce::String errorText;
    juce::String noteText;
    ConfirmFunction confirmFunction;
    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<Controls> ui;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GeneratorPanel)
};
} // namespace nowave
