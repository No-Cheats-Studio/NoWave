// Device list and device ids (phase-1 P06): "auto", "cpu", "gpu:<uuid>", the order of the list,
// the mapping of legacy device names, and the engine without Vulkan (hidden test, run by its own
// ctest entries with NOWAVE_FORCE_NO_VULKAN=1 and VK_LOADER_DRIVERS_DISABLE=*).

#include "SimTestScenes.h"

#include <nowave/engine/RaytracingWorker.h>
#include <nowave/sim/Devices.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
const std::string kUuidA = "0123456789abcdef0123456789abcdef";
const std::string kUuidB = "fedcba9876543210fedcba9876543210";

std::vector<DeviceInfo> sampleList()
{
    return { { *DeviceId::gpu(kUuidA), "Discrete GPU", DeviceKind::DiscreteGpu },
             { *DeviceId::gpu(kUuidB), "Integrated GPU", DeviceKind::IntegratedGpu },
             cpuDeviceInfo() };
}

bool environmentSet(const char* name)
{
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t size = 0;
    const bool set = _dupenv_s(&value, &size, name) == 0 && value != nullptr && value[0] != '\0';
    std::free(value);
    return set;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
#endif
}
} // namespace

TEST_CASE("DeviceId parses auto, cpu and gpu:<32 hex digits>", "[sim][devices]")
{
    CHECK(DeviceId {}.isAutomatic());
    CHECK(DeviceId::parse("auto") == DeviceId::automatic());
    CHECK(DeviceId::parse("cpu") == DeviceId::cpu());
    const auto gpu = DeviceId::parse("gpu:" + kUuidA);
    REQUIRE(gpu.has_value());
    CHECK(gpu->isGpu());
    CHECK(gpu->str() == "gpu:" + kUuidA);
    // Upper-case hex digits are normalised, so a stored id always compares equal.
    CHECK(DeviceId::parse("gpu:0123456789ABCDEF0123456789ABCDEF") == gpu);

    for (const char* invalid : { "", "Auto", "CPU", "gpu:", "gpu:0123", "gpu:0123456789abcdef0123456789abcdeg",
                                 "gpu:0123456789abcdef0123456789abcdef0", "NVIDIA GeForce RTX 4070" })
    {
        INFO("'" << invalid << "'");
        CHECK_FALSE(DeviceId::parse(invalid).has_value());
    }
}

TEST_CASE("resolveDevice: auto takes the best hardware GPU, ids match exactly", "[sim][devices]")
{
    const auto devices = sampleList();
    CHECK(resolveDevice(DeviceId::automatic(), devices)->name == "Discrete GPU");
    CHECK(resolveDevice(DeviceId::automatic(), { devices[1], devices[2] })->name == "Integrated GPU");
    CHECK(resolveDevice(*DeviceId::gpu(kUuidB), devices)->name == "Integrated GPU");
    CHECK(resolveDevice(DeviceId::cpu(), devices)->kind == DeviceKind::Cpu);
    CHECK_FALSE(resolveDevice(*DeviceId::gpu("00000000000000000000000000000000"), devices).has_value());
    CHECK_FALSE(resolveDevice(DeviceId::automatic(), {}).has_value());
    // The CPU is always available, even if the list lacks it.
    CHECK(resolveDevice(DeviceId::cpu(), { devices[0] })->kind == DeviceKind::Cpu);
}

TEST_CASE("resolveDevice: auto prefers the CPU raytracer over a software Vulkan device", "[sim][devices]")
{
    // Phase-1 P09: lavapipe or SwiftShader is slower than NoWave's own CPU raytracer.
    const DeviceInfo software { *DeviceId::gpu(kUuidA), "llvmpipe", DeviceKind::SoftwareGpu };
    const auto automatic = resolveDevice(DeviceId::automatic(), { software, cpuDeviceInfo() });
    REQUIRE(automatic.has_value());
    CHECK(automatic->kind == DeviceKind::Cpu);
    // Also when the list lacks the CPU entry.
    CHECK(resolveDevice(DeviceId::automatic(), { software })->kind == DeviceKind::Cpu);
    // Chosen explicitly, the software device is used.
    CHECK(resolveDevice(*DeviceId::gpu(kUuidA), { software, cpuDeviceInfo() })->name == "llvmpipe");
    // A hardware GPU after the software one still wins.
    const DeviceInfo hardware { *DeviceId::gpu(kUuidB), "Integrated GPU", DeviceKind::IntegratedGpu };
    CHECK(resolveDevice(DeviceId::automatic(), { software, hardware, cpuDeviceInfo() })->name
          == "Integrated GPU");
}

TEST_CASE("A stored setting maps to a DeviceId; legacy names map by name", "[sim][devices]")
{
    const auto devices = sampleList();
    CHECK(deviceIdFromSetting("", devices) == DeviceId::automatic());
    CHECK(deviceIdFromSetting("auto", devices) == DeviceId::automatic());
    CHECK(deviceIdFromSetting("cpu", devices) == DeviceId::cpu());
    CHECK(deviceIdFromSetting("gpu:" + kUuidB, devices) == *DeviceId::gpu(kUuidB));
    // An id of a missing GPU stays as stored (the worker then falls back).
    CHECK(deviceIdFromSetting("gpu:" + kUuidB, {}) == *DeviceId::gpu(kUuidB));
    // State saved before P06 holds the device name.
    CHECK(deviceIdFromSetting("Integrated GPU", devices) == *DeviceId::gpu(kUuidB));
    CHECK(deviceIdFromSetting("Discrete GPU", devices) == *DeviceId::gpu(kUuidA));
    CHECK(deviceIdFromSetting("Unknown GPU", devices) == DeviceId::automatic());
}

TEST_CASE("listDevices lists the GPUs best first and the CPU last", "[sim][devices]")
{
    const auto devices = listDevices();
    REQUIRE(!devices.empty());
    for (const auto& device : devices)
        std::printf("device: %-40s %s (kind %d)\n", device.name.c_str(), device.id.str().c_str(),
                    static_cast<int>(device.kind));
    CHECK(devices.back() == cpuDeviceInfo());
    std::set<std::string> ids;
    for (std::size_t i = 0; i < devices.size(); ++i)
    {
        const auto& device = devices[i];
        INFO(device.name);
        CHECK(ids.insert(device.id.str()).second);
        CHECK(DeviceId::parse(device.id.str()) == device.id);
        CHECK(!device.name.empty());
        if (i + 1 < devices.size())
        {
            CHECK(device.id.isGpu());
            CHECK(device.kind != DeviceKind::Cpu);
            CHECK(static_cast<int>(device.kind) <= static_cast<int>(devices[i + 1].kind));
        }
    }
}

// Run by the ctest entries "sim/devices: without Vulkan ..." (environment set there). Fails if
// started without one of the two variables, so the entries cannot pass by accident.
TEST_CASE("Without Vulkan only the CPU is listed and the worker computes on it", "[.no-vulkan]")
{
    using namespace std::chrono_literals;
    const bool forced = environmentSet("NOWAVE_FORCE_NO_VULKAN");
    const bool driversDisabled = environmentSet("VK_LOADER_DRIVERS_DISABLE");
    INFO("NOWAVE_FORCE_NO_VULKAN=" << forced << ", VK_LOADER_DRIVERS_DISABLE=" << driversDisabled);
    REQUIRE((forced || driversDisabled));

    const auto devices = RaytracingWorker::listDevices();
    REQUIRE(devices.size() == 1);
    CHECK(devices.front() == cpuDeviceInfo());

    const auto mesh = std::make_shared<const RoomMesh>(
        makeShoeboxMesh({ 6.0f, 4.0f, 5.0f }, uniformMaterial(0.3f, 0.3f)));
    SimulationSetup setup;
    setup.source.position = { 1.5f, 1.2f, 1.0f };
    setup.receiver.position = { 4.2f, 1.5f, 3.6f };
    setup.rayCount = 1024;
    setup.rayBounces = 8;

    std::mutex logMutex;
    std::vector<std::string> log;
    std::atomic<int> irCount { 0 };
    std::atomic<int> irPaths { 0 };
    RaytracingWorker worker(
        [&] { return setup; },
        [&](const ImpulseResponseSet& irs)
        {
            irPaths = irs.empty() ? 0 : irs.numPaths();
            ++irCount;
            return true;
        },
        [&] { return mesh; },
        [&](LogLevel, std::string_view message)
        {
            const std::lock_guard<std::mutex> lock(logMutex);
            log.emplace_back(message);
        });
    worker.setCpuThreads(kTestCpuThreads);
    worker.start(48000.0); // device "auto": no GPU, so the CPU takes over

    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (worker.getStatus() != SimulationStatus::Ready && worker.getStatus() != SimulationStatus::Failed
           && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    {
        const std::lock_guard<std::mutex> lock(logMutex);
        for (const auto& line : log)
            std::printf("log: %s\n", line.c_str());
    }
    REQUIRE(worker.getStatus() == SimulationStatus::Ready);
    const auto active = worker.getActiveDevice();
    REQUIRE(active.has_value());
    CHECK(active->kind == DeviceKind::Cpu);
    CHECK(worker.isFallbackActive());
    CHECK(irCount.load() >= 1);
    CHECK(irPaths.load() >= 1);
    worker.stop();
    CHECK(worker.getStatus() == SimulationStatus::NoDevice);
}

// May trace on the GPU (automatic device), hence [gpu].
TEST_CASE("Worker switches between CPU and automatic device at runtime", "[sim][gpu][devices]")
{
    using namespace std::chrono_literals;
    const auto mesh = std::make_shared<const RoomMesh>(
        makeShoeboxMesh({ 6.0f, 4.0f, 5.0f }, uniformMaterial(0.3f, 0.3f)));
    SimulationSetup setup;
    setup.source.position = { 1.5f, 1.2f, 1.0f };
    setup.receiver.position = { 4.2f, 1.5f, 3.6f };
    setup.rayCount = 512;
    setup.rayBounces = 6;

    std::atomic<int> irCount { 0 };
    RaytracingWorker worker([&] { return setup; },
                            [&](const ImpulseResponseSet&)
                            {
                                ++irCount;
                                return true;
                            },
                            [&] { return mesh; });
    worker.setCpuThreads(2);
    worker.setDevice(DeviceId::cpu());
    worker.start(48000.0);

    auto waitReady = [&](int minimumIrs)
    {
        const auto deadline = std::chrono::steady_clock::now() + 60s;
        while ((worker.getStatus() != SimulationStatus::Ready || irCount.load() < minimumIrs)
               && worker.getStatus() != SimulationStatus::Failed
               && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(10ms);
        return worker.getStatus() == SimulationStatus::Ready;
    };

    REQUIRE(waitReady(1));
    REQUIRE(worker.getActiveDevice().has_value());
    CHECK(worker.getActiveDevice()->kind == DeviceKind::Cpu);
    CHECK_FALSE(worker.isFallbackActive()); // the CPU was chosen

    // Switch several times while traces run; every switch recomputes on the new device.
    for (int round = 0; round < 3; ++round)
    {
        const int before = irCount.load();
        worker.setDevice(round % 2 == 0 ? DeviceId::automatic() : DeviceId::cpu());
        REQUIRE(waitReady(before + 1));
        const auto active = worker.getActiveDevice();
        REQUIRE(active.has_value());
        std::printf("round %d: active device %s, fallback %d\n", round, active->name.c_str(),
                    worker.isFallbackActive() ? 1 : 0);
        if (round % 2 == 0)
            CHECK(worker.isFallbackActive() == (active->kind == DeviceKind::Cpu));
        else
            CHECK(active->kind == DeviceKind::Cpu);
    }
    worker.stop();
    CHECK_FALSE(worker.getActiveDevice().has_value());
}
