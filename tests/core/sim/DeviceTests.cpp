// Device list and device ids (phase-1 P06): "auto", "cpu", "gpu:<uuid>", the order of the list,
// the mapping of legacy device names, and the engine without Vulkan (hidden test, run by its own
// ctest entries with NOWAVE_FORCE_NO_VULKAN=1 and VK_LOADER_DRIVERS_DISABLE=*). From P11 on the
// tests drive nowave::Engine (the raytracing worker is gone).

#include "SimTestScenes.h"

#include <nowave/engine/Engine.h>
#include <nowave/engine/SimulationSetup.h>
#include <nowave/sim/Devices.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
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
    // An id of a missing GPU stays as stored (the engine then falls back).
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

namespace
{
std::shared_ptr<const RoomMesh> deviceTestRoom()
{
    return std::make_shared<const RoomMesh>(makeShoeboxMesh({ 6.0f, 4.0f, 5.0f }, uniformMaterial(0.3f, 0.3f)));
}

void setDeviceTestEmitters(Engine& engine)
{
    SimulationSetup setup;
    setup.source.position = { 1.5f, 1.2f, 1.0f };
    setup.receiver.position = { 4.2f, 1.5f, 3.6f };
    const EmitterLayout layout = makeEmitterLayout(setup);
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
}
} // namespace

// Run by the ctest entries "sim/devices: without Vulkan ..." (environment set there). Fails if
// started without one of the two variables, so the entries cannot pass by accident.
// Fallback rule (decision option B, P11): "auto" without a hardware GPU computes on the CPU by
// design (no fallback); a GPU that was asked for but is missing makes the CPU a fallback.
TEST_CASE("Without Vulkan only the CPU is listed and the engine computes on it", "[.no-vulkan]")
{
    const bool forced = environmentSet("NOWAVE_FORCE_NO_VULKAN");
    const bool driversDisabled = environmentSet("VK_LOADER_DRIVERS_DISABLE");
    INFO("NOWAVE_FORCE_NO_VULKAN=" << forced << ", VK_LOADER_DRIVERS_DISABLE=" << driversDisabled);
    REQUIRE((forced || driversDisabled));

    const auto devices = Engine::listDevices();
    REQUIRE(devices.size() == 1);
    CHECK(devices.front() == cpuDeviceInfo());

    std::mutex logMutex;
    std::vector<std::string> log;
    EngineConfig config; // device "auto"
    config.cpuThreads = kTestCpuThreads;
    config.log = [&](LogLevel, std::string_view message)
    {
        const std::lock_guard<std::mutex> lock(logMutex);
        log.emplace_back(message);
    };
    Engine engine(config);
    engine.setScene(deviceTestRoom());
    setDeviceTestEmitters(engine);
    SimulationSettings settings;
    settings.rays = 1024;
    settings.bounces = 8;
    engine.setSettings(settings);

    const SimulationResult automatic = engine.simulate();
    {
        const std::lock_guard<std::mutex> lock(logMutex);
        for (const auto& line : log)
            std::printf("log: %s\n", line.c_str());
    }
    INFO(automatic.error);
    REQUIRE(automatic.status == SimulationStatus::Ready);
    REQUIRE(automatic.impulseResponses != nullptr);
    CHECK(automatic.impulseResponses->numPaths() >= 1);
    EngineStatus status = engine.status();
    REQUIRE(status.activeDevice.has_value());
    CHECK(status.activeDevice->kind == DeviceKind::Cpu);
    CHECK_FALSE(status.fallbackActive); // "auto" without a hardware GPU: the CPU by design

    // A stored GPU that is missing here (project from another machine): the CPU is a fallback.
    CHECK_FALSE(engine.setDevice(*DeviceId::gpu(kUuidA)));
    REQUIRE(engine.simulate().status == SimulationStatus::Ready);
    status = engine.status();
    REQUIRE(status.activeDevice.has_value());
    CHECK(status.activeDevice->kind == DeviceKind::Cpu);
    CHECK(status.fallbackActive);

    // The CPU chosen explicitly is no fallback either.
    CHECK(engine.setDevice(DeviceId::cpu()));
    REQUIRE(engine.simulate().status == SimulationStatus::Ready);
    CHECK_FALSE(engine.status().fallbackActive);
}

// May trace on the GPU (automatic device), hence [gpu]. "auto" is never a fallback as long as the
// device it stands for works: a hardware GPU if there is one, the CPU otherwise.
TEST_CASE("Engine switches between CPU and automatic device at runtime", "[sim][gpu][devices]")
{
    EngineConfig config;
    config.cpuThreads = 2;
    config.device = DeviceId::cpu();
    Engine engine(config);
    engine.setScene(deviceTestRoom());
    setDeviceTestEmitters(engine);
    SimulationSettings settings;
    settings.rays = 512;
    settings.bounces = 6;
    engine.setSettings(settings);
    REQUIRE(engine.start());

    const auto waitReady = [&](std::uint64_t afterTraces)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (;;)
        {
            const EngineStatus status = engine.status();
            if (status.status == SimulationStatus::Ready && status.traces > afterTraces)
                return true;
            if (status.status == SimulationStatus::Failed || std::chrono::steady_clock::now() > deadline)
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };

    REQUIRE(waitReady(0));
    REQUIRE(engine.status().activeDevice.has_value());
    CHECK(engine.status().activeDevice->kind == DeviceKind::Cpu);
    CHECK_FALSE(engine.status().fallbackActive); // the CPU was chosen

    const auto automatic = resolveDevice(DeviceId::automatic(), Engine::listDevices());
    REQUIRE(automatic.has_value());
    // Switch several times while traces run; every switch recomputes on the new device.
    for (int round = 0; round < 3; ++round)
    {
        const std::uint64_t before = engine.status().traces;
        engine.setDevice(round % 2 == 0 ? DeviceId::automatic() : DeviceId::cpu());
        REQUIRE(waitReady(before));
        const EngineStatus status = engine.status();
        REQUIRE(status.activeDevice.has_value());
        std::printf("round %d: active device %s, fallback %d\n", round, status.activeDevice->name.c_str(),
                    status.fallbackActive ? 1 : 0);
        if (round % 2 == 0)
            CHECK(status.activeDevice->id == automatic->id);
        else
            CHECK(status.activeDevice->kind == DeviceKind::Cpu);
        CHECK_FALSE(status.fallbackActive);
    }
    CHECK(engine.stop());
}
