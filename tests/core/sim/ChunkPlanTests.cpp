// Chunk planning of a trace: the per-ray tap bound and chunks that can never overflow the tap
// buffer (phase-1 plan 3.5, "Akkumulation"). CPU only.

#include "sim/ChunkPlan.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace nowave;

TEST_CASE("Per-ray tap bound is (2 (bounces + 1) + 1) per receiver", "[sim][chunk]")
{
    CHECK(maxTapsPerRay(0, 1) == 3);   // direct + one sphere hit and one NEE per segment (upper bound)
    CHECK(maxTapsPerRay(10, 1) == 23);
    CHECK(maxTapsPerRay(10, 3) == 69);
    CHECK(maxTapsPerRay(16, 8) == 280); // plugin maximum bounces, 8 receivers
}

TEST_CASE("Chunks cover all work and stay within the tap capacity", "[sim][chunk]")
{
    ChunkPlan plan;
    std::string error;

    // 8 sources x 8192 rays, 16 bounces, 8 receivers, 1 Mi taps: 3744 rays per chunk.
    REQUIRE(planChunks(8 * 8192, 16, 8, 1 << 20, 65535LL * 64, plan, error));
    CHECK(plan.tapsPerRay == 280);
    CHECK(plan.raysPerChunk == 3744);
    CHECK(plan.chunkCount == 18);
    CHECK(plan.raysPerChunk * plan.tapsPerRay <= (1 << 20));
    CHECK(plan.chunkCount * plan.raysPerChunk >= 8 * 8192);
    CHECK((plan.chunkCount - 1) * plan.raysPerChunk < 8 * 8192);

    // Small work: one chunk with exactly the work.
    REQUIRE(planChunks(1024, 10, 1, 1 << 20, 65535LL * 64, plan, error));
    CHECK(plan.raysPerChunk == 1024);
    CHECK(plan.chunkCount == 1);

    // Dispatch limit caps the chunk.
    REQUIRE(planChunks(10000, 0, 1, 1 << 20, 1000, plan, error));
    CHECK(plan.raysPerChunk == 1000);
    CHECK(plan.chunkCount == 10);
}

TEST_CASE("A capacity below the per-ray bound is rejected with a message", "[sim][chunk]")
{
    ChunkPlan plan;
    std::string error;
    CHECK_FALSE(planChunks(1024, 10, 3, 68, 65535LL * 64, plan, error));
    CHECK(error.find("below the per-ray bound of 69") != std::string::npos);
    CHECK(plan.raysPerChunk == 0);

    CHECK(planChunks(1024, 10, 3, 69, 65535LL * 64, plan, error));
    CHECK(plan.raysPerChunk == 1);

    CHECK_FALSE(planChunks(0, 10, 3, 1 << 20, 65535LL * 64, plan, error));
    CHECK_FALSE(planChunks(1024, -1, 3, 1 << 20, 65535LL * 64, plan, error));
    CHECK_FALSE(planChunks(1024, 10, 0, 1 << 20, 65535LL * 64, plan, error));
}
