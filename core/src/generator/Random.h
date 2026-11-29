// Deterministic random numbers for the room generator and the furnishing (phase-2 plan 3.6).
// Private to nowave_generator; frozen after P2-01.
//
// - SplitMix64 (S. Vigna, splitmix64.c): 64-bit state, period 2^64, the same sequence on every
//   platform and compiler. No std::*_distribution anywhere in the generator: their results differ
//   between standard libraries.
// - uniform01() takes the upper 53 bits: (next() >> 11) * 2^-53, a double in [0, 1).
// - below(n) is unbiased (rejection of the lowest 2^64 mod n raw values).
// - subSeed(seed, tag) derives independent streams ("room", "furnishing", ...): FNV-1a-64 over the
//   8 little-endian bytes of the seed followed by the bytes of the tag, then the SplitMix64
//   finaliser so that similar tags give unrelated seeds.
// Not thread-safe per object; use one generator per thread (the generator is single-threaded).
#pragma once

#include <cstdint>
#include <string_view>

namespace nowave::generator
{
inline constexpr uint64_t kFnv1a64OffsetBasis = 0xcbf29ce484222325ull;
inline constexpr uint64_t kFnv1a64Prime = 0x00000100000001b3ull;
inline constexpr uint64_t kSplitMix64Increment = 0x9e3779b97f4a7c15ull; // golden ratio * 2^64

/** FNV-1a-64 over the bytes of `bytes`, continuing from `hash`. */
constexpr uint64_t fnv1a64(std::string_view bytes, uint64_t hash = kFnv1a64OffsetBasis) noexcept
{
    for (const char c : bytes)
    {
        hash ^= static_cast<unsigned char>(c);
        hash *= kFnv1a64Prime;
    }
    return hash;
}

/** The SplitMix64 output function (a bijective 64-bit mixer). */
constexpr uint64_t mix64(uint64_t z) noexcept
{
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

/** Seed of the sub-stream `tag` of `seed` (see the file comment). */
constexpr uint64_t subSeed(uint64_t seed, std::string_view tag) noexcept
{
    uint64_t hash = kFnv1a64OffsetBasis;
    for (int byte = 0; byte < 8; ++byte)
    {
        hash ^= (seed >> (8 * byte)) & 0xffu;
        hash *= kFnv1a64Prime;
    }
    return mix64(fnv1a64(tag, hash));
}

class SplitMix64
{
public:
    explicit constexpr SplitMix64(uint64_t seed) noexcept : state_(seed) {}

    /** Next raw 64-bit value. */
    constexpr uint64_t next() noexcept
    {
        state_ += kSplitMix64Increment;
        return mix64(state_);
    }

    /** Uniform double in [0, 1) from the upper 53 bits of next(). */
    constexpr double uniform01() noexcept { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

    /** Uniform integer in [0, n) without modulo bias; 0 for n == 0. */
    constexpr uint64_t below(uint64_t n) noexcept
    {
        if (n == 0)
            return 0;
        const uint64_t threshold = (uint64_t { 0 } - n) % n; // 2^64 mod n
        for (;;)
        {
            const uint64_t value = next();
            if (value >= threshold)
                return value % n;
        }
    }

    constexpr uint64_t state() const noexcept { return state_; }

private:
    uint64_t state_;
};
} // namespace nowave::generator
