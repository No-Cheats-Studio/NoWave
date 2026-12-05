// Sources and receivers of a setup -> model placements (phase-4 plan 3.2, P4-06a implements):
// the acoustic point is the mouth (person), membrane centre (box, top), capsule (microphone) or
// ear centre (dummy head); bodies and stands reach down to floorY. Colour group of a source =
// its source group 0..3 (the colour of the receivers is decided in P4-06a).
// Stub since P4-01: no placements.
//
// Threads: pure function. Errors: none; inactive slots and disabled sidechains give no placement.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/sim/EmitterLayout.h>

#include <vector>

namespace nowave::viewport
{
std::vector<Placement> emitterPlacements(const MultiSourceSetup& setup, float floorY);
} // namespace nowave::viewport
