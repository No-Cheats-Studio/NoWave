// Material editor side panel (phase-5 plan 3.1, Q11; stub from P5-01, P5-10 implements): lists the
// MaterialCatalog, edits id, name, class, absorption and scattering per band, texture and placement;
// built-in materials are read-only with "Duplicate". "Save" writes one JSON per material into the
// user folder, "Import.../Export..." read and write single files (hostile input, messages without
// paths), "Apply to scene" embeds the material and hands the document to the processor
// (setRoomScene, P5-Q6).
//
// The processor and the catalogue are owned by the editor and outlive the panel.
//
// Threads: message thread only.
//
// Stub (P5-01): an empty component that draws nothing.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class NoWaveAudioProcessor;

namespace nowave
{
class MaterialCatalog;

class MaterialEditorPanel : public juce::Component
{
public:
    MaterialEditorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog);
    ~MaterialEditorPanel() override;

private:
    [[maybe_unused]] NoWaveAudioProcessor& audioProcessor; // used from P5-09/P5-10 on
    [[maybe_unused]] MaterialCatalog& materials;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MaterialEditorPanel)
};
} // namespace nowave
