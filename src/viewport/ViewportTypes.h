// Plain data shared by the modules of nowave_viewport (phase-4 plan 3.1/3.2) and the GL adapter in
// src/ui. JUCE-free and GL-free. Frozen after P4-01: the viewport bahnen (P4-04 rendering, P4-06a
// models and picking) code against these types in parallel.
//
// Units and axes: metres, right-handed, y up; the floor of a room lies at its bounds.min.y.
// Angles are in degrees. Yaw 0 looks along -z, positive yaw turns towards +x; pitch is positive
// upwards (the viewport camera since phase 1).
#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <string>
#include <type_traits>
#include <vector>

namespace nowave::viewport
{
/**
 * One vertex as the room and model shaders read it (interleaved, 12 floats, no padding).
 * layer < 0 draws the flat colour `tint`; layer >= 0 is the index of the texture layer
 * (DrawBatch::layers) and `tint` multiplies the texture. tileSizeM is the edge length in metres
 * that one texture repeat covers (planar projection in world space). tint.a is the opacity.
 */
struct DrawVertex
{
    glm::vec3 position { 0.0f };
    glm::vec3 normal { 0.0f, 1.0f, 0.0f };
    float layer = -1.0f;
    float tileSizeM = 1.0f;
    glm::vec4 tint { 1.0f };
};
static_assert(std::is_standard_layout_v<DrawVertex>);
static_assert(sizeof(DrawVertex) == 12 * sizeof(float), "DrawVertex is uploaded as 12 tightly packed floats");

/** Triangles (3 vertices each, no index buffer) and the texture asset of every layer. */
struct DrawBatch
{
    std::vector<DrawVertex> vertices;
    std::vector<std::string> layers; // layers[i] = asset file of layer i, e.g. "Concrete034_color.jpg"
};

/** A model (ModelCatalog key) placed in the world. colourGroup: 0..3 source group, -1 furniture. */
struct Placement
{
    std::string model;
    glm::mat4 transform { 1.0f };
    int colourGroup = -1;
};

/** Where the camera is and where it looks (see the axis note above). fovDeg is the vertical field. */
struct CameraPose
{
    glm::vec3 position { 0.0f };
    float yawDeg = 0.0f;
    float pitchDeg = 0.0f;
    float fovDeg = 65.0f;
};

/** A half line; direction has unit length. */
struct Ray
{
    glm::vec3 origin { 0.0f };
    glm::vec3 direction { 0.0f, 0.0f, -1.0f };
};
} // namespace nowave::viewport
