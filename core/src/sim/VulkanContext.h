#pragma once

#include <nowave/sim/Devices.h>

// volk loads Vulkan at runtime (no import of vulkan-1 / libvulkan): every Vulkan function is
// called through the instance and device tables of a VulkanContext.
#include <volk.h>

#include <cstdint>
#include <string>
#include <vector>

namespace nowave
{
/**
 * Loads the Vulkan loader once per process (volkInitialize). Returns false if no loader is
 * installed or the test hook NOWAVE_FORCE_NO_VULKAN=1 is set; then there are no GPU devices.
 * Thread-safe. Not for the audio thread.
 *
 * macOS: Vulkan runs on Metal through MoltenVK (bundled version 1.4.2), which needs macOS 12 or
 * newer. NoWave itself targets macOS 11; there, or if no loader or MoltenVK can be loaded
 * (a library or SDK without MoltenVK next to it and without a system Vulkan loader), this
 * returns false or no device is found and the simulation falls back to the CPU raytracer.
 */
bool loadVulkanLoader() noexcept;

/**
 * Owns the headless Vulkan instance, physical device, logical device and a single compute queue,
 * plus their volk function tables. No swapchain, no surface: purely for GPU compute.
 * Portability (MoltenVK): VK_KHR_portability_enumeration is enabled with
 * VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR if the loader offers it, and
 * VK_KHR_portability_subset on the device if the device reports it.
 *
 * Lifecycle:
 *   VulkanContext ctx;
 *   if (!ctx.initialize(id))   // log ctx.getLastError()
 *   ctx.vkd().vkCreateBuffer(ctx.getDevice(), ...);
 *   // destructor cleans up
 */
class VulkanContext
{
public:
    VulkanContext() = default;
    ~VulkanContext();

    VulkanContext(const VulkanContext&)            = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;

    /**
     * All Vulkan devices with a compute queue, best first (discrete, integrated, software;
     * enumeration order within a kind). Uses a temporary instance; empty without Vulkan.
     */
    static std::vector<DeviceInfo> listGpus();

    /**
     * wanted: "auto" = the first device of listGpus(), "gpu:<uuid>" = that device. Fails for
     * "cpu", for a GPU that is not present and without Vulkan (see getLastError()).
     */
    bool initialize(const DeviceId& wanted = DeviceId::automatic()) noexcept;
    bool isValid() const noexcept { return device != VK_NULL_HANDLE; }

    VkInstance       getInstance()    const noexcept { return instance; }
    VkPhysicalDevice getPhysDevice()  const noexcept { return physDevice; }
    VkDevice         getDevice()      const noexcept { return device; }
    VkQueue          getComputeQueue()const noexcept { return computeQueue; }
    VkCommandPool    getCommandPool() const noexcept { return commandPool; }
    uint32_t         getComputeQueueFamilyIndex() const noexcept { return computeQFI; }

    /** Instance-level functions (valid after a successful initialize()). */
    const VolkInstanceTable& vki() const noexcept { return instanceTable; }
    /** Device-level functions (valid after a successful initialize()). */
    const VolkDeviceTable& vkd() const noexcept { return deviceTable; }

    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const noexcept;
    /** Property flags of a memory type of the physical device (0 for an invalid index). */
    VkMemoryPropertyFlags memoryTypeFlags(uint32_t memoryType) const noexcept;

    const std::string& getLastError() const noexcept { return lastError; }
    const DeviceInfo& getDeviceInfo() const noexcept { return deviceInfo; }
    const std::string& getDeviceName() const noexcept { return deviceInfo.name; }

private:
    struct Candidate
    {
        DeviceInfo info;
        VkPhysicalDevice handle { VK_NULL_HANDLE };
        uint32_t computeQueueFamily { UINT32_MAX };
        bool portabilitySubset { false };
    };

    bool createInstance() noexcept;
    std::vector<Candidate> enumerateCandidates() const;
    bool createLogicalDevice(const Candidate& candidate) noexcept;
    bool createCommandPool() noexcept;

    VkInstance       instance     { VK_NULL_HANDLE };
    VkPhysicalDevice physDevice   { VK_NULL_HANDLE };
    VkDevice         device       { VK_NULL_HANDLE };
    VkQueue          computeQueue { VK_NULL_HANDLE };
    VkCommandPool    commandPool  { VK_NULL_HANDLE };
    uint32_t         computeQFI   { UINT32_MAX };
    uint32_t         apiVersion   { VK_API_VERSION_1_0 }; // of the instance

    VolkInstanceTable instanceTable {};
    VolkDeviceTable deviceTable {};

    std::string lastError;
    DeviceInfo deviceInfo;
};
} // namespace nowave
