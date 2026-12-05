// The visible models of nowave_viewport (phase-4 plan 3.2; P4-06a API, P4-06b shapes): one low-poly
// model per catalogue furniture item (23) and per source/receiver type (6, P4-Q2/Q19). The models
// are only drawn; acoustically the furniture stays the phase-2 stand-in (P4-Q3) and the emitter
// models are never part of a RoomMesh.
// Since P4-06a every model is a placeholder: one box that fills the hull (P4-06b designs the real
// shapes inside the same hull and the same frames).
//
// Model frames (the contract between the shapes and the placements):
//  - Furniture: the normalised hull. x and z -0.5..0.5, y 0..1, front = -z (like the generator's
//    local frame). furniturePlacements() scales it to the footprint (2 * footprintHalfSize) and
//    the height of the stand-in, turns it by the yaw of the piece (the generator's rotation) and
//    puts the foot of the hull at transform.position. All vertices stay inside the hull.
//  - Emitters: also x and z -0.5..0.5, y 0..1, front (the direction the source or microphone
//    points to) = -z, y = 0 is the foot (floor). ModelMesh::anchor is the acoustic point in this
//    frame (mouth, membrane centre, capsule, ear centre) and ModelMesh::footprintM the width and
//    depth in metres. emitterPlacements() stretches y so that the foot reaches the floor and the
//    anchor sits on the acoustic point (a body or stand is as long as the point is high).
//  - Tint: vertex tint is the colour of the part. A part with tint (1, 1, 1, 1) takes the colour
//    of the source group (Placement::colourGroup) in the renderer (decision of P4-07).
//
// Placement::model is a key of modelForKey(): the item key for furniture, emitterModelKey() for
// sources and receivers.
//
// Threads: the catalogue is immutable after first use and safe from any thread. Errors: none;
// unknown items give nullptr. Limits (plan, assumption 7): <= 600 triangles per furniture model,
// <= 1500 per emitter model.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace nowave::viewport
{
/** Triangles of a model in its own frame (see the frames above). */
struct ModelMesh
{
    std::vector<DrawVertex> vertices;
    /** Acoustic point in the normalised hull (emitter models; unused for furniture). */
    glm::vec3 anchor { 0.0f, 0.5f, 0.0f };
    /** Width (x) and depth (z) in metres (emitter models; furniture takes them from the piece). */
    glm::vec2 footprintM { 0.5f, 0.5f };
};

enum class EmitterModel
{
    Person,       // source Vocal
    SpeakerBox,   // source Speaker Box
    PaTopOnStand, // source PA
    MicOnStand,   // receiver Microphone
    DummyHead,    // receiver Ears
    MicPair       // receiver PA-In
};

/** Model of a catalogue item; nullptr if there is none (the viewport draws the stand-in box). */
const ModelMesh* furnitureModel(std::string_view item) noexcept;

/** Model of a source or receiver type. */
const ModelMesh& emitterModel(EmitterModel model) noexcept;

/** Key of an emitter model in Placement::model ("emitter:person", ...; never an item key). */
std::string_view emitterModelKey(EmitterModel model) noexcept;

/** Model of a Placement::model key (item or emitter key); nullptr if unknown. */
const ModelMesh* modelForKey(std::string_view key) noexcept;

/**
 * One placement per piece that has a model, in the order of `furniture`, scaled into the hull of
 * its stand-in. Pieces without a model or without a hull (height or half size <= 0) give none.
 */
std::vector<Placement> furniturePlacements(std::span<const FurnitureInstance> furniture);
} // namespace nowave::viewport
