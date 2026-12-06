// Memory the operating system charges to the test process (review R4a-M1, P3-08b): the real cost
// of buffers such as the convolver's FFT delay lines, measured instead of computed.
#pragma once

#include <cstddef>
#include <optional>

namespace nowave::test
{
/**
 * Private memory of this process in bytes: Windows the commit charge (PrivateUsage), Linux the
 * resident set (pages that were touched, as zero-filled buffers are) after glibc has handed its
 * free heap memory back (malloc_trim). nullopt elsewhere or if the system does not report it.
 * Compare two readings around an allocation; other threads add noise.
 */
std::optional<std::size_t> processMemoryBytes();
} // namespace nowave::test
