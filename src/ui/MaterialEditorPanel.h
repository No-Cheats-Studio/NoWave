// Material editor side panel (phase-5 plan 3.1, Q11, P5-10): lists the MaterialCatalog (scene and
// user materials first, then the built-in ones) and edits one material: name, id, class, surfaces,
// absorption and scattering per octave band, viewport style, texture and placement rule. The
// values come from the material format (nowave/material/MaterialDefinition.h) and keep its limits;
// the controls cannot leave them, anything else the format forbids (an id with capitals, a band
// whose top lies below its bottom, no surface) is named in the status line and blocks Save, Apply
// and Export.
//
// Built-in materials are read-only ("Duplicate" makes an editable copy with a new id).
//   New        a draft from the generic class defaults.
//   Duplicate  a draft copy of the material shown now, edits included.
//   Import...  reads one .json file as a draft (hostile input: at most kMaterialJsonMaxBytes, the
//              parser's checks, an id that is taken gets a free one). A PBR import is not part of 1.0
//              (P5-Q7).
//   Export...  writes the material shown as canonical JSON.
//   Save       one JSON per material in the user folder (MaterialCatalog::saveUser).
//   Apply      embeds the material in the scene document and hands the document to the processor
//              (setRoomScene, P5-Q6); only for a preset or a scene, never for a room file.
// Messages are short English sentences without paths, in the status line above the buttons (the
// full text is its tooltip). A new problem scrolls the control that holds it into the visible part
// of the body (a small dock shows only a few rows, P5-14), a focused control does the same.
//
// The catalogue is read again when the panel is shown, and the scene is compared twice a second
// while it is shown (another room, the Generator embedding materials). The panel never watches the
// user folder (plan section 5). Edits are kept until Save or Apply; leaving them by choosing another
// material, New or Import asks first (confirmDiscard).
//
// Controls carry component ids for the tests: "catalogue", "new", "duplicate", "import", "export",
// "save", "apply", "name", "id", "class", "surface-wall|floor|ceiling|furniture",
// "absorption-0..5", "scattering-0..5", "style", "texture", "tile", "rule", "opening",
// "placement-heightFrom|heightTo|panelWidth|panelHeight|spacing|sill|cornerMargin|cluster|gridPeriod".
//
// The processor and the catalogue are owned by the editor and outlive the panel.
//
// Threads: message thread only. Errors: results and the status line; nothing throws.
#pragma once

#include <nowave/material/MaterialDefinition.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

class NoWaveAudioProcessor;

namespace nowave
{
class MaterialCatalog;

class MaterialEditorPanel : public juce::Component
{
public:
    MaterialEditorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog);
    ~MaterialEditorPanel() override;

    /** Reads the user folder and the scene again and shows the list; keeps the material being edited. */
    void refresh();

    /** The material as shown (edits included). */
    const MaterialDefinition& getMaterial() const;
    /** True for a built-in material: nothing can be changed. */
    bool isReadOnly() const;
    /** True for a material that is not in the catalogue yet (New, Duplicate, Import). */
    bool isDraft() const;
    /** True while edits are neither saved nor applied. */
    bool hasUnsavedChanges() const;
    /** The status line: the last message or the first problem of the material; empty if none. */
    juce::String getStatus() const;
    /** Whether the status line shows an error. */
    bool isStatusError() const;

    /** Shows the catalogue material with this id, dropping edits without asking; false if unknown. */
    bool selectMaterial(const juce::String& id);
    /** Draft from the generic class defaults (edits are dropped; the buttons ask first). */
    juce::Result newMaterial();
    /** Draft copy of the material shown (id and name get a free variant). */
    juce::Result duplicateMaterial();
    /** Writes the user file; fails for a read-only or invalid material. */
    juce::Result saveMaterial();
    /** Embeds the material in the scene and rebuilds the room; fails without an editable scene. */
    juce::Result applyToScene();
    /** Reads `file` as a draft (the dialog's work, public for the tests). */
    juce::Result importMaterial(const juce::File& file);
    /** Writes the material shown to `file` (replacing it). */
    juce::Result exportMaterial(const juce::File& file);

    /**
     * Asks whether edits may be dropped and calls `answer(true)` for yes. The default shows a
     * dialog; tests set their own. Called only while there are unsaved changes.
     */
    std::function<void(std::function<void(bool)> answer)> confirmDiscard;

    void resized() override;
    void visibilityChanged() override;

private:
    struct Ui;
    std::unique_ptr<Ui> ui;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MaterialEditorPanel)
};
} // namespace nowave
