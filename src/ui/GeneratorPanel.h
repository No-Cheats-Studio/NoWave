// Generator side panel (phase-5 plan 3.1, Q21; stub from P5-01, P5-09 implements): edits the
// RoomSpec and FurnishingSpec of the current scene (prefilled from RoomView::scene, else the studio
// preset), "Generate" builds the document and hands it to the processor (setRoomScene), "Export
// JSON..." writes it (writeSceneJson). Not automatable: no APVTS parameter (Q21). Only the
// generated document is stored in the state; unapplied edits are lost on close, the panel says
// "unsaved changes" (P5-Q4). Regenerating with furniture overrides asks first (P5-Q5).
//
// The processor and the catalogue are owned by the editor and outlive the panel.
//
// Threads: message thread only (processor calls as in the P4-05b contract).
//
// Stub (P5-01): an empty component that draws nothing.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class NoWaveAudioProcessor;

namespace nowave
{
class MaterialCatalog;

class GeneratorPanel : public juce::Component
{
public:
    GeneratorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog);
    ~GeneratorPanel() override;

private:
    [[maybe_unused]] NoWaveAudioProcessor& audioProcessor; // used from P5-09/P5-10 on
    [[maybe_unused]] MaterialCatalog& materials;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GeneratorPanel)
};
} // namespace nowave
