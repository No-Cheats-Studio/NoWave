// RoutingMatrix (P3-13 step 1): cross points from the device inputs to the 8 bus channels and from
// the 2 processor outputs to the device outputs; several sources on one channel are summed at unit
// gain. The audio thread reads whole states published by the message thread, wait-free and without
// allocation, also while the message thread switches (triple buffer). The settings text is checked
// strictly.

#include "plugin/MallocCounter.h"
#include "standalone/RoutingMatrix.h"
#include "support/AllocationCounter.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace nowave::standalone;

namespace
{
constexpr int kSamples = 16;

std::vector<float> constant(float value) { return std::vector<float>(kSamples, value); }

void requireAll(const float* channel, float expected)
{
    for (int s = 0; s < kSamples; ++s)
        REQUIRE(channel[s] == expected);
}
} // namespace

TEST_CASE("Routing matrix routes device inputs to bus channels and processor outputs to device outputs, summing at unit gain",
          "[standalone][matrix]")
{
    RoutingState state;
    state.setInput(0, 0, true); // device inputs 1 and 3 both on main L: summed
    state.setInput(2, 0, true);
    state.setInput(3, 5, true); // device input 4 -> sidechain 2 R
    state.setOutput(0, 1, true); // both processor outputs on device output 2: summed
    state.setOutput(1, 1, true);
    state.setOutput(1, 2, true); // out R also on device output 3

    SECTION("inputs")
    {
        auto in0 = constant(0.25f), in1 = constant(0.5f), in2 = constant(0.125f), in3 = constant(-0.75f);
        const std::array<const float*, 4> inputs { in0.data(), in1.data(), in2.data(), in3.data() };
        const std::array<int, 4> numbers { 0, 1, 2, 3 };
        std::array<std::vector<float>, kBusChannels> bus;
        std::array<float*, kBusChannels> busPointers {};
        for (int b = 0; b < kBusChannels; ++b)
        {
            bus[static_cast<std::size_t>(b)].assign(kSamples, 99.0f); // garbage: every channel must be written
            busPointers[static_cast<std::size_t>(b)] = bus[static_cast<std::size_t>(b)].data();
        }

        routeInputs(state, inputs.data(), numbers.data(), 4, busPointers.data(), kSamples);
        requireAll(busPointers[0], 0.375f); // 0.25 + 0.125, no gain reduction
        requireAll(busPointers[5], -0.75f);
        for (int b : { 1, 2, 3, 4, 6, 7 })
            requireAll(busPointers[static_cast<std::size_t>(b)], 0.0f);

        // The cross points name device channels, not positions: with only device channels 2 and 6
        // active, the second input of the callback is device channel 6 (index 5).
        RoutingState byNumber;
        byNumber.setInput(5, 1, true);
        const std::array<int, 2> sparseNumbers { 1, 5 };
        routeInputs(byNumber, inputs.data(), sparseNumbers.data(), 2, busPointers.data(), kSamples);
        requireAll(busPointers[1], 0.5f);
        requireAll(busPointers[0], 0.0f);

        // nullptr inputs and channel numbers the matrix cannot address are ignored.
        RoutingState all;
        for (int b = 0; b < kBusChannels; ++b)
            all.inputs[static_cast<std::size_t>(b)] = ~std::uint64_t { 0 };
        const std::array<const float*, 3> odd { nullptr, in1.data(), in3.data() };
        const std::array<int, 3> oddNumbers { 0, 64, -1 };
        routeInputs(all, odd.data(), oddNumbers.data(), 3, busPointers.data(), kSamples);
        for (int b = 0; b < kBusChannels; ++b)
            requireAll(busPointers[static_cast<std::size_t>(b)], 0.0f);
    }

    SECTION("outputs")
    {
        auto left = constant(0.1f), right = constant(0.2f);
        const std::array<const float*, kOutputChannels> processed { left.data(), right.data() };
        std::array<std::vector<float>, 4> out;
        std::array<float*, 4> outPointers {};
        for (std::size_t j = 0; j < out.size(); ++j)
        {
            out[j].assign(kSamples, 99.0f);
            outPointers[j] = out[j].data();
        }
        const std::array<int, 4> numbers { 0, 1, 2, 3 };

        routeOutputs(state, processed.data(), outPointers.data(), numbers.data(), 4, kSamples);
        requireAll(outPointers[0], 0.0f);
        requireAll(outPointers[1], 0.1f + 0.2f);
        requireAll(outPointers[2], 0.2f);
        requireAll(outPointers[3], 0.0f);

        // A device output with a number beyond the matrix is written silent, not left as it was.
        std::fill(out[0].begin(), out[0].end(), 99.0f);
        const std::array<int, 1> beyond { 70 };
        routeOutputs(state, processed.data(), outPointers.data(), beyond.data(), 1, kSamples);
        requireAll(outPointers[0], 0.0f);
    }
}

TEST_CASE("Routing state: cross points, defaults, settings text round trip and hostile texts", "[standalone][matrix]")
{
    const auto defaults = RoutingState::defaults();
    CHECK(defaults.input(0, 0));
    CHECK(defaults.input(1, 1));
    CHECK(defaults.output(0, 0));
    CHECK(defaults.output(1, 1));
    CHECK_FALSE(defaults.input(0, 1));
    CHECK_FALSE(defaults.input(2, 0));
    CHECK_FALSE(defaults.output(0, 1));

    RoutingState state;
    state.setInput(63, 7, true);
    CHECK(state.input(63, 7));
    state.setInput(64, 0, true);  // ignored
    state.setInput(-1, 0, true);  // ignored
    state.setInput(0, kBusChannels, true); // ignored
    state.setOutput(2, 0, true);  // ignored
    CHECK(state.inputs[7] == (std::uint64_t { 1 } << 63));
    for (int b = 0; b < 7; ++b)
        CHECK(state.inputs[static_cast<std::size_t>(b)] == 0);
    CHECK(state.outputs == std::array<std::uint64_t, kOutputChannels> {});
    CHECK_FALSE(state.input(64, 0));
    CHECK_FALSE(state.output(-1, 0));
    state.setInput(63, 7, false);
    CHECK_FALSE(state.input(63, 7));

    std::mt19937_64 random(7);
    for (int i = 0; i < 200; ++i)
    {
        RoutingState any;
        for (auto& mask : any.inputs)
            mask = random() >> (random() % 64);
        for (auto& mask : any.outputs)
            mask = random() >> (random() % 64);
        const auto text = any.toText();
        const auto back = RoutingState::fromText(text);
        REQUIRE(back.has_value());
        CHECK(*back == any);
    }
    CHECK(RoutingState::fromText(defaults.toText()) == defaults);

    const std::string good = defaults.toText();
    const std::vector<std::string> hostile {
        "",
        "nowave-routing 1",
        "nowave-routing 2 1 2 0 0 0 0 0 0 1 2",
        "nowave-routing 1 1 2 0 0 0 0 0 0 1",          // 9 masks
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 2 0",      // 11 masks
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 2 ",       // trailing space
        "nowave-routing 1  1 2 0 0 0 0 0 0 1 2",       // double space
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 A",        // upper case
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 -2",
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 0x2",
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 10000000000000000", // 17 digits
        "nowave-routing 1 1 2 0 0 0 0 0 0 1 2\n",
        good + std::string(300, '0'),
        std::string("nowave-routing 1 1 2 0 0 0 0 0 0 1 2").replace(15, 1, "\0", 1),
    };
    for (const auto& text : hostile)
    {
        INFO("text: " << text);
        CHECK_FALSE(RoutingState::fromText(text).has_value());
    }
}

TEST_CASE("Routing matrix: the audio thread sees whole states while the message thread switches, without allocation",
          "[standalone][matrix]")
{
    // Two states whose masks all differ: a reader that saw parts of both would find mixed masks.
    RoutingState a, b;
    for (auto& mask : a.inputs)
        mask = 0x5555555555555555ull;
    for (auto& mask : a.outputs)
        mask = 0x5555555555555555ull;
    for (auto& mask : b.inputs)
        mask = 0xAAAAAAAAAAAAAAAAull;
    for (auto& mask : b.outputs)
        mask = 0xAAAAAAAAAAAAAAAAull;

    RoutingMatrix matrix(a);
    // Patches the import table once, on this thread, before the reader counts.
    const bool cHeapCounted = nowave::test::mallocCountingAvailable();
    INFO("C heap counted: " << cHeapCounted);

    std::atomic<bool> stop { false };
    std::atomic<bool> readerReady { false };
    std::size_t torn = 0, reads = 0, changes = 0, allocations = 0;

    std::thread reader([&] {
        // The audio thread also routes a block with every state it takes.
        std::array<float, 64> input {};
        input.fill(0.5f);
        std::array<std::array<float, 64>, kBusChannels> bus {};
        std::array<float*, kBusChannels> busPointers {};
        for (int c = 0; c < kBusChannels; ++c)
            busPointers[static_cast<std::size_t>(c)] = bus[static_cast<std::size_t>(c)].data();
        std::array<const float*, 4> inputs { input.data(), input.data(), input.data(), input.data() };
        const std::array<int, 4> numbers { 0, 1, 2, 3 };
        std::uint64_t last = 0;

        const nowave::test::ScopedAllocationCounter heap;
        const nowave::test::ScopedMallocCounter cHeap;
        readerReady.store(true);
        while (!stop.load(std::memory_order_acquire))
        {
            const RoutingState& now = matrix.acquire();
            const std::uint64_t first = now.inputs[0];
            bool whole = first == a.inputs[0] || first == b.inputs[0];
            for (const auto mask : now.inputs)
                whole = whole && mask == first;
            for (const auto mask : now.outputs)
                whole = whole && mask == first;
            torn += whole ? 0u : 1u;
            changes += first != last ? 1u : 0u;
            last = first;
            ++reads;
            routeInputs(now, inputs.data(), numbers.data(), 4, busPointers.data(), 64);
        }
        allocations = heap.allocations() + heap.deallocations() + cHeap.allocations() + cHeap.deallocations();
    });

    while (!readerReady.load())
        std::this_thread::yield();
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    std::size_t writes = 0;
    while (std::chrono::steady_clock::now() < end)
    {
        matrix.set(writes % 2 == 0 ? b : a);
        ++writes;
    }
    matrix.set(b);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    stop.store(true, std::memory_order_release);
    reader.join();

    INFO(writes << " writes, " << reads << " reads, " << changes << " changes seen");
    CHECK(torn == 0);
    CHECK(allocations == 0);
    CHECK(writes > 1000);
    CHECK(changes > 100); // the reader really saw the states switch
    CHECK(matrix.acquire() == b); // the last state set is the one the reader ends with
    CHECK(matrix.state() == b);
}
