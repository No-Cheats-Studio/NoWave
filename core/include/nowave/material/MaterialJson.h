// Material format JSON v1 ("format": "nowave-material", phase-2 plan 3.3).
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialDefinition.h>

#include <string>
#include <string_view>

namespace nowave
{
/**
 * Parses one material document (UTF-8, optional BOM, at most kMaterialJsonMaxBytes). Fields the
 * document omits take the defaults of its class. Errors (missing or invalid fields, newer version,
 * wrong format, size, depth, duplicate keys, invalid UTF-8) fail the result; unknown keys only add
 * warnings. Every diagnostic carries a JSON pointer. Never throws for input errors. Thread-safe.
 */
Result<MaterialDefinition> parseMaterialJson(std::string_view text);

/**
 * Canonical JSON of a material: fixed key order, two-space indent, LF, trailing newline, numbers
 * rounded to four decimals, scattering as a scalar if all six bands are equal. For valid input
 * write(parse(write(m))) == write(m) byte for byte. Thread-safe.
 */
std::string writeMaterialJson(const MaterialDefinition& material);
} // namespace nowave
