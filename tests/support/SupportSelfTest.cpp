// Self-test of the test helpers: if these are wrong, every test built on them is meaningless.

#include "support/AllocationCounter.h"
#include "support/Schroeder.h"
#include "support/Shoebox.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

using namespace nowave::test;

namespace
{
// Escaping through a volatile global keeps the compiler from eliding new/delete pairs.
void* volatile gSink = nullptr;
} // namespace

TEST_CASE("Allocation counter sees new and delete on the counting thread", "[support]")
{
    std::size_t allocations = 0, deallocations = 0;
    {
        ScopedAllocationCounter counter;
        gSink = new int(42);
        delete static_cast<int*>(gSink);
        gSink = new double[16];
        delete[] static_cast<double*>(gSink);
        allocations = counter.allocations();
        deallocations = counter.deallocations();
    }
    REQUIRE(allocations == 2);
    REQUIRE(deallocations == 2);
}

TEST_CASE("Allocation counter reports zero for allocation-free code", "[support]")
{
    std::size_t allocations = 1, deallocations = 1;
    {
        ScopedAllocationCounter counter;
        volatile double acc = 0.0;
        for (int i = 0; i < 1000; ++i)
            acc = acc + std::sqrt(static_cast<double>(i));
        allocations = counter.allocations();
        deallocations = counter.deallocations();
    }
    REQUIRE(allocations == 0);
    REQUIRE(deallocations == 0);
}

TEST_CASE("Allocation counter ignores other threads", "[support]")
{
    std::atomic<int> phase { 0 };
    std::thread other([&phase] {
        while (phase.load() != 1)
            std::this_thread::yield();
        gSink = new int(7);
        delete static_cast<int*>(gSink);
        phase.store(2);
    });

    std::size_t allocations = 1;
    {
        ScopedAllocationCounter counter;
        phase.store(1);
        while (phase.load() != 2)
            std::this_thread::yield();
        allocations = counter.allocations();
    }
    other.join();
    REQUIRE(allocations == 0);
}

TEST_CASE("Schroeder fit recovers the T60 of an exponential decay", "[support]")
{
    // Amplitude falls by 60 dB over T60 = 0.5 s: a(t) = 10^(-3 t / T60).
    constexpr double sampleRate = 48000.0;
    constexpr double t60 = 0.5;
    std::vector<float> ir(static_cast<std::size_t>(sampleRate * 2.0));
    for (std::size_t i = 0; i < ir.size(); ++i)
        ir[i] = static_cast<float>(std::pow(10.0, -3.0 * (static_cast<double>(i) / sampleRate) / t60));

    CHECK(measureRt60(ir, sampleRate, -5.0, -25.0) == Catch::Approx(0.5).epsilon(0.01));
    CHECK(measureRt60(ir, sampleRate, -5.0, -35.0) == Catch::Approx(0.5).epsilon(0.01));
}

TEST_CASE("Schroeder fit rejects silent and too short responses", "[support]")
{
    const std::vector<float> silent(4800, 0.0f);
    CHECK(measureRt60(silent, 48000.0, -5.0, -25.0) == -1.0);
    CHECK(energyDecayCurveDb(silent).empty());

    const std::vector<float> click { 1.0f, 0.0f, 0.0f };
    CHECK(measureRt60(click, 48000.0, -5.0, -25.0) == -1.0);
}

TEST_CASE("Shoebox geometry and reverberation formulas", "[support]")
{
    const Shoebox box { 6.0f, 4.0f, 5.0f };
    CHECK(box.volume() == Catch::Approx(120.0));
    CHECK(box.surface() == Catch::Approx(148.0));

    // Sum of the triangle areas equals the wall area.
    const auto v = box.vertices();
    double area = 0.0;
    for (const auto& t : Shoebox::triangles())
    {
        const auto& a = v[t[0]];
        const auto& b = v[t[1]];
        const auto& c = v[t[2]];
        const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
        const double wx = c[0] - a[0], wy = c[1] - a[1], wz = c[2] - a[2];
        const double cx = uy * wz - uz * wy, cy = uz * wx - ux * wz, cz = ux * wy - uy * wx;
        area += 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
    }
    CHECK(area == Catch::Approx(148.0));

    // Worked values for V = 120 m^3, S = 148 m^2, alpha = 0.2.
    CHECK(sabineRt60(120.0, 148.0, 0.2) == Catch::Approx(0.65270).epsilon(1e-4));
    CHECK(eyringRt60(120.0, 148.0, 0.2) == Catch::Approx(0.58501).epsilon(1e-4));
}
