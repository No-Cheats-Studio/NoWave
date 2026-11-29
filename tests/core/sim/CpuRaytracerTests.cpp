// CPU raytracer (phase-1 P06): the result does not depend on the thread count (blocks are merged
// in work-index order), cancellation, thread defaults (decision E5) and request validation.

#include "SimTestScenes.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
const Shoebox kBox { 6.0f, 4.0f, 5.0f };
const BandAbsorption kAbsorption { 0.10f, 0.15f, 0.20f, 0.25f, 0.30f, 0.35f };

// Two sources, two receivers, partly diffuse walls (random paths), ray paths recorded.
TraceRequest mixedRequest()
{
    TraceRequest request;
    request.emitters.sources = { emitter({ 1.5f, 1.2f, 1.0f }, { 1.0f, 0.0f, 1.0f }, MicrophonePattern::Cardioid),
                                 emitter({ 4.5f, 2.0f, 1.5f }, { -1.0f, 0.0f, 1.0f }) };
    request.emitters.receivers = { emitter({ 4.2f, 1.5f, 3.6f }, { -1.0f, 0.0f, -1.0f }),
                                   emitter({ 1.0f, 1.6f, 4.0f }, { 1.0f, 0.0f, -1.0f },
                                           MicrophonePattern::FigureEight) };
    request.raysPerSource = 3000; // not a multiple of the block size
    request.maxBounces = 12;
    request.maxSeconds = 1.0;
    request.recordRayPaths = true;
    return request;
}

struct CpuResult
{
    EnergyResponse response;
    std::vector<RaySegment> paths;
    std::vector<RayTap> taps;
};

CpuResult traceWithThreads(int threads)
{
    CpuRaytracer raytracer(threads);
    REQUIRE(raytracer.getThreadCount() == threads);
    REQUIRE(raytracer.setScene(makeShoeboxMesh(kBox, makeMaterial(kAbsorption, 0.4f))));
    CpuResult result;
    result.response = traceOrFail(raytracer, mixedRequest(), &result.taps, &result.paths);
    return result;
}

template <typename T>
bool sameBytes(const std::vector<T>& a, const std::vector<T>& b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}
} // namespace

TEST_CASE("CPU raytracer: 1 thread and 3 threads give a bit-identical result", "[sim][cpu]")
{
    const CpuResult single = traceWithThreads(1);
    const CpuResult three = traceWithThreads(3);
    const CpuResult seven = traceWithThreads(7);

    const auto& reference = single.response;
    REQUIRE(reference.numSources == 2);
    REQUIRE(reference.numReceivers == 2);
    REQUIRE(!reference.energy.empty());
    REQUIRE(!single.paths.empty());
    REQUIRE(!single.taps.empty());
    double total = 0.0;
    for (const float e : reference.energy)
        total += e;
    REQUIRE(total > 0.0);

    for (const CpuResult* other : { &three, &seven })
    {
        const auto& response = other->response;
        CHECK(response.numBins == reference.numBins);
        CHECK(sameBytes(response.energy, reference.energy));
        CHECK(response.direct.size() == reference.direct.size());
        for (std::size_t i = 0; i < reference.direct.size() && i < response.direct.size(); ++i)
        {
            CHECK(response.direct[i].visible == reference.direct[i].visible);
            CHECK(response.direct[i].energy == reference.direct[i].energy);
            CHECK(response.direct[i].delaySeconds == reference.direct[i].delaySeconds);
        }
        CHECK(sameBytes(other->paths, single.paths));
        CHECK(sameBytes(other->taps, single.taps));
    }
}

TEST_CASE("CPU raytracer: a set cancel flag stops the trace with an error", "[sim][cpu]")
{
    CpuRaytracer raytracer(2);
    REQUIRE(raytracer.setScene(makeShoeboxMesh(kBox, makeMaterial(kAbsorption, 0.4f))));
    std::atomic<bool> cancel { true };
    raytracer.setCancelFlag(&cancel);
    EnergyResponse response;
    CHECK_FALSE(raytracer.trace(mixedRequest(), response));
    CHECK(raytracer.getLastError().find("cancel") != std::string::npos);

    cancel = false;
    CHECK(raytracer.trace(mixedRequest(), response));
    raytracer.setCancelFlag(nullptr);
}

TEST_CASE("CPU raytracer: thread defaults follow decision E5", "[sim][cpu]")
{
    const int cores = CpuRaytracer::availableCores();
    const int defaults = CpuRaytracer::defaultThreadCount();
    std::printf("available cores %d, default CPU threads %d\n", cores, defaults);
    CHECK(cores >= 1);
    CHECK(defaults == std::max(1, std::min(cores / 2, 64)));

    CpuRaytracer automatic(0);
    CHECK(automatic.getThreadCount() == defaults);
    CpuRaytracer many(1000);
    CHECK(many.getThreadCount() == 64);
    CHECK(automatic.info().kind == DeviceKind::Cpu);
    CHECK(automatic.info().id == DeviceId::cpu());
}

TEST_CASE("CPU raytracer: invalid requests and a missing scene are errors", "[sim][cpu]")
{
    CpuRaytracer raytracer(1);
    EnergyResponse response;
    CHECK_FALSE(raytracer.trace(mixedRequest(), response)); // no scene yet
    CHECK_FALSE(raytracer.getLastError().empty());

    REQUIRE(raytracer.setScene(makeShoeboxMesh(kBox, makeMaterial(kAbsorption, 0.4f))));
    TraceRequest request = mixedRequest();
    request.raysPerSource = 0;
    CHECK_FALSE(raytracer.trace(request, response));
    request = mixedRequest();
    request.emitters.receivers.clear();
    CHECK_FALSE(raytracer.trace(request, response));
    CHECK(raytracer.trace(mixedRequest(), response));
}
