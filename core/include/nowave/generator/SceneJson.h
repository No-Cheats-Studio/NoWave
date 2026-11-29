// Scene format JSON v1 ("format": "nowave-scene", phase-2 plan 3.8).
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <nowave/generator/SceneDocument.h>
#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialLibrary.h>

#include <string>
#include <string_view>

namespace nowave
{
/**
 * Parses a scene document (UTF-8, optional BOM, at most kSceneJsonMaxBytes; limits of
 * GeneratorLimits.h). Embedded materials are validated; redefining a built-in id is an error
 * (E6). Material ids are resolved later by buildScene(). Every diagnostic carries a JSON pointer.
 * Never throws for input errors. Thread-safe.
 */
Result<SceneDocument> parseSceneJson(std::string_view text);

/**
 * Canonical JSON of a scene (fixed key order, two-space indent, LF, four decimals). Every used
 * material that is not built in is embedded from `library` (or kept from scene.materials), so the
 * scene stays portable without the user folder.
 */
std::string writeSceneJson(const SceneDocument& scene,
                           const MaterialLibrary& library = MaterialLibrary::builtIn());
} // namespace nowave
