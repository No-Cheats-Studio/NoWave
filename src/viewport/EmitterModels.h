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
// What the viewport draws (P4-07): emitterDrawData(), the models of emitterPlacements() fitted to
// the height of their point with fitEmitterModel() and in world space, the group parts in their
// colour. One batch for all of them, rebuilt when the setup changes (a fitted shape differs per
// height, so one vertex buffer per model with a matrix, as for furniture, does not fit).
//
// Threads: pure functions. Errors: none; inactive slots and disabled sidechains give no placement.
// A point lower than 5 cm above floorY is drawn with a model 5 cm high (the point then lies
// above the foot, not on it).
#pragma once

#include "viewport/ModelCatalog.h"
#include "viewport/ViewportTypes.h"

#include <nowave/sim/EmitterLayout.h>

#include <glm/vec4.hpp>

#include <array>
#include <vector>

namespace nowave::viewport
{
/** Placement::colourGroup of the receiver models. */
inline constexpr int kReceiverColourGroup = -2;

/**
 * Stretch bands may shrink to this share of their length; a point so low that the band would be
 * shorter stretches the whole shape instead (foot on the floor and anchor on the point hold).
 */
inline constexpr float kMinStretchBandScale = 0.1f;

std::vector<Placement> emitterPlacements(const MultiSourceSetup& setup, float floorY);

/**
 * `model` (an emitter model) for an acoustic point `pointAboveFloorM` above the floor, in the
 * frame the transform of emitterPlacements() expects (that transform scales hull y by
 * point / anchor.y): with that transform only ModelMesh::stretchBand changes length, everything
 * below and above it keeps the size of referenceSizeM, the foot stays on the floor and the anchor
 * on the point. Normals follow the change of scale. A point below 5 cm counts as 5 cm (as in
 * emitterPlacements()); a band that would shrink below kMinStretchBandScale, or a model without a
 * band, gives the model unchanged (the transform then stretches all of it).
 */
ModelMesh fitEmitterModel(const ModelMesh& model, float pointAboveFloorM);

/** Colours of the group parts (tint (1, 1, 1, 1)) of the emitter models. */
struct EmitterColours
{
    std::array<glm::vec4, kMaxSourceGroups> sourceGroups {}; // colourGroup 0..3
    glm::vec4 receiver { 1.0f };                             // kReceiverColourGroup
};

/**
 * Every model of emitterPlacements(setup, floorY), fitted with fitEmitterModel() to the height of
 * its point, transformed into world space (positions and normals) and with every vertex of tint
 * (1, 1, 1, 1) set to the colour of its group; the other parts keep their tint. layers is empty
 * (the models are flat colours, layer -1).
 */
DrawBatch emitterDrawData(const MultiSourceSetup& setup, float floorY, const EmitterColours& colours);
} // namespace nowave::viewport
