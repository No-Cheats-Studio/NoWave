// Sources and receivers of a setup -> model placements (phase-4 plan 3.2, P4-06a): the acoustic
// point is the mouth (person), membrane centre (box, top), capsule (microphone) or ear centre
// (dummy head); bodies and stands reach down to floorY (see the emitter frame in ModelCatalog.h).
//
// Which model stands where:
//  - Source Vocal: one Person at the pose; SpeakerBox: one box at the centre pose (the middle of
//    the two sources); PA: one top on a stand at each of the two PA poses.
//  - Receiver Microphone: one MicOnStand at the receiver pose; Ears: one DummyHead at the centre
//    pose; PA-In: one MicPair at each of the two PA receiver poses (a pair is two microphones).
//  - Group 0 (the main input) is always shown, the sidechain groups 1..3 only when enabled.
//
// Colour: a source has the colour group of its source group (0..3). A receiver has
// kReceiverColourGroup, which is outside 0..3 and not the furniture group -1, so the renderer
// colours it with the receiver colour of the palette.
// Orientation: the yaw of the pose turns the front (-z of the model) like the emitter direction
// (yaw 0 looks along -z, yaw 90 along +x; directionFromYawPitch). Pitch is ignored.
// Order of the result: group 0, groups 1..3, then the receivers.
//
// Threads: pure function. Errors: none; inactive slots and disabled sidechains give no placement.
// A point lower than 5 cm above floorY is drawn with a model 5 cm high (the point then lies
// above the foot, not on it).
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/sim/EmitterLayout.h>

#include <vector>

namespace nowave::viewport
{
/** Placement::colourGroup of the receiver models. */
inline constexpr int kReceiverColourGroup = -2;

std::vector<Placement> emitterPlacements(const MultiSourceSetup& setup, float floorY);
} // namespace nowave::viewport
