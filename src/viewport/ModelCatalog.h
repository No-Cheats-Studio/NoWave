// The visible models of nowave_viewport (phase-4 plan 3.2; P4-06a API, P4-06b shapes): one low-poly
// model per catalogue furniture item (23) and per source/receiver type (6, P4-Q2/Q19). The models
// are only drawn; acoustically the furniture stays the phase-2 stand-in (P4-Q3) and the emitter
// models are never part of a RoomMesh.
// Stub since P4-01: no furniture models (stand-in boxes are drawn), empty emitter models, no
// placements.
//
// Threads: the catalogue is immutable after first use and safe from any thread. Errors: none;
// unknown items give nullptr. Limits (plan, assumption 7): <= 600 triangles per furniture model,
// <= 1500 per emitter model.
#pragma once

#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>

#include <span>
#include <string_view>
#include <vector>

namespace nowave::viewport
{
/** Triangles of a model in its own frame (P4-06a may add fields). */
struct ModelMesh
{
    std::vector<DrawVertex> vertices;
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

/** One placement per piece that has a model, scaled into the hull of its stand-in. */
std::vector<Placement> furniturePlacements(std::span<const FurnitureInstance> furniture);
} // namespace nowave::viewport
