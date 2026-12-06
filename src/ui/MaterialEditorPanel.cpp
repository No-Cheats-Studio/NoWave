// Stub of ui/MaterialEditorPanel.h (P5-01); P5-10 implements the panel.

#include "ui/MaterialEditorPanel.h"

namespace nowave
{
MaterialEditorPanel::MaterialEditorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog)
    : audioProcessor(processor), materials(catalog)
{
}

MaterialEditorPanel::~MaterialEditorPanel() = default;
} // namespace nowave
