// Statistical room acoustics of a room mesh (phase-5 P5-07b, decision P5-Q11 A2): air volume,
// surface, mean absorption per band and the Eyring reverberation time. Private to the core
// (nowave_scene; the engine uses it to continue the late decay of the traced histograms).
#pragma once

#include <nowave/scene/RoomMesh.h>
#include <nowave/types.h>

#include <array>

namespace nowave
{
/** Per-band values in kBandCenters order (double; MaterialDefinition's BandValues are float). */
using RoomBandValues = std::array<double, kBandCount>;

struct RoomStatistics
{
    double volume = 0.0;              // enclosed air volume in m^3; 0 unless `closed`
    double surface = 0.0;             // total triangle area in m^2 (both sides of thin parts count once)
    RoomBandValues meanAbsorption {}; // area-weighted mean absorption per band, 0..1
    bool closed = false;              // a closed shell encloses the mesh (see roomStatistics)
};

/**
 * Volume, surface and mean absorption of a mesh. The triangles are split into connected parts
 * (vertices welded by exact position). A part is closed when its vector area is at most
 * kClosedVectorAreaTolerance of its area (a closed, consistently wound surface has the vector
 * area 0; open geometry such as furniture without a bottom face, a missing wall or mixed winding
 * do not). The shell is the closed part with the largest volume (divergence theorem, magnitude);
 * `closed` is set when it spans the bounding box of the whole mesh. The air volume is the shell's
 * volume minus the volumes of the other closed parts (furniture hulls). Open parts count for the
 * surface and the absorption only: the generator's furniture has no bottom face, so the presets
 * get the shell volume (floor area x height, V1 of the RT60 diagnosis; the furniture takes up
 * 0.5-8 % of it). Otherwise `volume` is 0. Triangles with an index or material
 * id out of range or a non-finite vertex are skipped. Deterministic; allocates O(vertices +
 * triangles) (welding sorts the vertices), so it belongs to the simulation thread.
 */
RoomStatistics roomStatistics(const RoomMesh& mesh);

/** Largest vector area of a closed part, relative to its area. */
inline constexpr double kClosedVectorAreaTolerance = 0.05;

/** How far the shell may stay inside the mesh's bounding box, relative to its largest extent. */
inline constexpr double kShellBoundsTolerance = 0.01;

/**
 * Eyring reverberation time per band: T60 = 24 ln(10) V / (c * -S ln(1 - alpha)). A band gets 0
 * (no statistical decay) if the room is not closed, the surface or the speed of sound is not
 * positive, or the mean absorption is not in (0, 1).
 */
RoomBandValues eyringReverbTimes(const RoomStatistics& room, double speedOfSound) noexcept;

/** Mean free path 4 V / S in metres; 0 if the room is not closed or has no surface. */
double meanFreePath(const RoomStatistics& room) noexcept;
} // namespace nowave
