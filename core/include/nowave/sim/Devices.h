// Compute devices of the raytracer: every Vulkan GPU with a compute queue plus the CPU.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nowave
{
/** Kind of a compute device; the device list is sorted by it (lower first). */
enum class DeviceKind : int32_t
{
    DiscreteGpu = 0,
    IntegratedGpu = 1, // also virtual GPUs
    SoftwareGpu = 2,   // Vulkan on the CPU (lavapipe, SwiftShader) and unknown device types
    Cpu = 3            // NoWave's own multithreaded CPU raytracer
};

/**
 * Stable identifier of a compute device, stored in plugin states:
 *   "auto"            automatic choice (best hardware GPU, otherwise the CPU raytracer)
 *   "cpu"             the CPU raytracer
 *   "gpu:<32 hex>"    a Vulkan GPU, by VkPhysicalDeviceIDProperties::deviceUUID
 * The default-constructed id is "auto".
 */
class DeviceId
{
public:
    DeviceId() = default;

    static DeviceId automatic() { return DeviceId {}; }
    static DeviceId cpu() { return DeviceId { "cpu" }; }
    /** uuidHex: 32 hexadecimal digits (upper or lower case); nullopt otherwise. */
    static std::optional<DeviceId> gpu(std::string_view uuidHex);
    /** Parses the string form above; nullopt for anything else (e.g. a legacy device name). */
    static std::optional<DeviceId> parse(std::string_view text);

    bool isAutomatic() const noexcept { return value == "auto"; }
    bool isCpu() const noexcept { return value == "cpu"; }
    bool isGpu() const noexcept { return value.rfind("gpu:", 0) == 0; }

    /** String form ("auto", "cpu" or "gpu:<32 lower-case hex digits>"). */
    const std::string& str() const noexcept { return value; }

    friend bool operator==(const DeviceId&, const DeviceId&) = default;

private:
    explicit DeviceId(std::string text) : value(std::move(text)) {}

    std::string value { "auto" };
};

struct DeviceInfo
{
    DeviceId id;
    std::string name;
    DeviceKind kind { DeviceKind::Cpu };

    friend bool operator==(const DeviceInfo&, const DeviceInfo&) = default;
};

/** Display name of the CPU entry. */
inline constexpr std::string_view kCpuDeviceName = "CPU";

/** The CPU entry of the device list. */
DeviceInfo cpuDeviceInfo();

/**
 * All compute devices, best first: Vulkan GPUs with a compute queue (discrete, integrated,
 * software; enumeration order within a kind), then the CPU, which is always present and last.
 * Without a Vulkan loader, without drivers or with the test hook NOWAVE_FORCE_NO_VULKAN=1 the
 * list is just the CPU. Creates a temporary Vulkan instance: not for the audio thread.
 */
std::vector<DeviceInfo> listDevices();

/**
 * The device `wanted` stands for in `devices` (a list from listDevices()): "auto" = the first
 * discrete or integrated GPU, otherwise the CPU entry (a software Vulkan device is never chosen
 * automatically, phase-1 P09); "cpu" = the CPU entry; "gpu:<uuid>" = that GPU, also a software
 * one. nullopt if the GPU is not in the list or the list is empty.
 */
std::optional<DeviceInfo> resolveDevice(const DeviceId& wanted, const std::vector<DeviceInfo>& devices);

/**
 * Device setting from a stored string: the DeviceId string forms are taken as they are; any
 * other non-empty string is a legacy device name (NoWave 0.1 stored the GPU name) and is matched
 * by name against `devices`; empty or unmatched names give "auto".
 */
DeviceId deviceIdFromSetting(std::string_view stored, const std::vector<DeviceInfo>& devices);
} // namespace nowave
