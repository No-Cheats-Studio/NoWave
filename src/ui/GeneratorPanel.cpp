// Stub of ui/GeneratorPanel.h (P5-01); P5-09 implements the panel.

#include "ui/GeneratorPanel.h"

namespace nowave
{
GeneratorPanel::GeneratorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog)
    : audioProcessor(processor), materials(catalog)
{
}

GeneratorPanel::~GeneratorPanel() = default;
} // namespace nowave
