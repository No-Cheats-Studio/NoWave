#include "sim/VulkanContext.h"

#include <nowave/version.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <vector>

#if defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace nowave
{
namespace
{
constexpr const char* kPortabilitySubsetExtension = "VK_KHR_portability_subset";

#if defined(__APPLE__)
// Load order on macOS (phase-3 decision P3-Q5 a). The candidates relative to this image cover
// cmake/NoWaveMacBundle.cmake: Contents/Frameworks of a bundle (the binary sits in Contents/MacOS:
// VST3, AU, app) and the directory of the CLI. MoltenVK loaded this way is the Vulkan driver itself
// (no loader); VK_KHR_portability_subset is then handled by enumerateCandidates/createLogicalDevice.
// No path comes from the environment (phase-3 plan, section 5: no extra dlopen surface).
constexpr const char* kBundledMoltenVk[] = { "../Frameworks/libMoltenVK.dylib", "./libMoltenVK.dylib" };
constexpr const char* kHomebrewVulkan[] = { "/opt/homebrew/lib/libvulkan.1.dylib",
                                            "/opt/homebrew/lib/libMoltenVK.dylib" };

// Any object of this image: dladdr() on its address names the file NoWave is linked into (plug-in
// binary, app, CLI or libnowave_c_shared.dylib), not the host process.
const char kImageAnchor = 0;

// Opens a Vulkan library (loader or MoltenVK) by path and hands its vkGetInstanceProcAddr to volk.
// On success the library stays loaded for the lifetime of the process.
bool initializeVolkFrom(const char* path) noexcept
{
    void* module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (module == nullptr)
        return false;
    const auto getInstanceProcAddr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(module, "vkGetInstanceProcAddr"));
    if (getInstanceProcAddr == nullptr)
    {
        dlclose(module);
        return false;
    }
    volkInitializeCustom(getInstanceProcAddr);
    return true;
}

// MoltenVK shipped next to this image. False if dladdr gives no usable path, if no candidate
// exists or loads (e.g. macOS older than the dylib's minimum) or if memory runs out.
bool initializeVolkFromOwnImage() noexcept
{
    Dl_info info {};
    if (dladdr(&kImageAnchor, &info) == 0 || info.dli_fname == nullptr)
        return false;
    try
    {
        std::string directory(info.dli_fname);
        const size_t slash = directory.rfind('/');
        if (slash == std::string::npos)
            return false;
        directory.resize(slash + 1);
        for (const char* relative : kBundledMoltenVk)
            if (initializeVolkFrom((directory + relative).c_str()))
                return true;
    }
    catch (const std::exception&)
    {
    }
    return false;
}
#endif

// Points volk at a Vulkan implementation. Windows and Linux: volk's own search (vulkan-1.dll,
// libvulkan.so.1). macOS (P3-Q5 a): (1) the bundled MoltenVK, (2) volk's list (system loader,
// /usr/local/lib), (3) Homebrew on Apple silicon; otherwise false and NoWave uses the CPU.
bool initializeVolk() noexcept
{
#if defined(__APPLE__)
    if (initializeVolkFromOwnImage())
        return true;
    if (volkInitialize() == VK_SUCCESS)
        return true;
    for (const char* path : kHomebrewVulkan)
        if (initializeVolkFrom(path))
            return true;
    return false;
#else
    return volkInitialize() == VK_SUCCESS;
#endif
}

// volk keeps vkGetDeviceProcAddr in a global that volkLoadInstanceTable writes and
// volkLoadDeviceTable reads. Both run under this lock, so contexts on different threads (the
// raytracing worker, the device list of the UI) never race on it.
std::mutex& volkTableMutex()
{
    static std::mutex mutex;
    return mutex;
}

bool vulkanForcedOff() noexcept
{
#if defined(_MSC_VER)
    char* value = nullptr;
    size_t size = 0;
    if (_dupenv_s(&value, &size, "NOWAVE_FORCE_NO_VULKAN") != 0 || value == nullptr)
        return false;
    const bool forced = std::strcmp(value, "1") == 0;
    std::free(value);
    return forced;
#else
    const char* value = std::getenv("NOWAVE_FORCE_NO_VULKAN");
    return value != nullptr && std::strcmp(value, "1") == 0;
#endif
}

DeviceKind kindOf(VkPhysicalDeviceType type) noexcept
{
    switch (type)
    {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return DeviceKind::DiscreteGpu;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return DeviceKind::IntegratedGpu;
        default: return DeviceKind::SoftwareGpu; // CPU (lavapipe, SwiftShader) and OTHER
    }
}

std::string toHex(const uint8_t* bytes, size_t count)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    text.reserve(count * 2);
    for (size_t i = 0; i < count; ++i)
    {
        text.push_back(kDigits[bytes[i] >> 4]);
        text.push_back(kDigits[bytes[i] & 0x0f]);
    }
    return text;
}
} // namespace

bool loadVulkanLoader() noexcept
{
    if (vulkanForcedOff())
        return false;
    static const bool loaded = initializeVolk();
    return loaded;
}

VulkanContext::~VulkanContext()
{
    if (device != VK_NULL_HANDLE)
    {
        deviceTable.vkDeviceWaitIdle(device);
        if (commandPool != VK_NULL_HANDLE)
            deviceTable.vkDestroyCommandPool(device, commandPool, nullptr);
        deviceTable.vkDestroyDevice(device, nullptr);
    }
    if (instance != VK_NULL_HANDLE)
        instanceTable.vkDestroyInstance(instance, nullptr);
}

std::vector<DeviceInfo> VulkanContext::listGpus()
{
    std::vector<DeviceInfo> gpus;
    try
    {
        VulkanContext probe;
        if (!probe.createInstance())
            return gpus;
        for (const auto& candidate : probe.enumerateCandidates())
            gpus.push_back(candidate.info);
    }
    catch (const std::exception&)
    {
        gpus.clear();
    }
    return gpus;
}

bool VulkanContext::initialize(const DeviceId& wanted) noexcept
{
    if (isValid())
        return true;

    try
    {
        if (wanted.isCpu())
        {
            lastError = "The CPU is not a Vulkan device.";
            return false;
        }
        if (!createInstance())
            return false;

        const auto candidates = enumerateCandidates();
        if (candidates.empty())
        {
            lastError = "No Vulkan device with a compute queue is available.";
            return false;
        }
        const Candidate* chosen = nullptr;
        if (wanted.isAutomatic())
            chosen = &candidates.front();
        else
            for (const auto& candidate : candidates)
                if (candidate.info.id == wanted)
                {
                    chosen = &candidate;
                    break;
                }
        if (chosen == nullptr)
        {
            lastError = "Vulkan device " + wanted.str() + " is not available.";
            return false;
        }
        return createLogicalDevice(*chosen) && createCommandPool();
    }
    catch (const std::exception& exception)
    {
        lastError = std::string("Vulkan initialisation failed: ") + exception.what();
        return false;
    }
}

bool VulkanContext::createInstance() noexcept
{
    if (instance != VK_NULL_HANDLE)
        return true;
    if (!loadVulkanLoader())
    {
        lastError = vulkanForcedOff() ? "Vulkan is disabled (NOWAVE_FORCE_NO_VULKAN=1)."
                                      : "No Vulkan loader is installed.";
        return false;
    }

    try
    {
        apiVersion = volkGetInstanceVersion() >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1
                                                                    : VK_API_VERSION_1_0;
        VkApplicationInfo applicationInfo {};
        applicationInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        applicationInfo.pApplicationName = "NoWave";
        applicationInfo.applicationVersion =
            VK_MAKE_VERSION(NOWAVE_VERSION_MAJOR, NOWAVE_VERSION_MINOR, NOWAVE_VERSION_PATCH);
        applicationInfo.pEngineName = "NoWave";
        applicationInfo.engineVersion =
            VK_MAKE_VERSION(NOWAVE_VERSION_MAJOR, NOWAVE_VERSION_MINOR, NOWAVE_VERSION_PATCH);
        applicationInfo.apiVersion = apiVersion;

        // Portability (MoltenVK): without this extension and flag the loader hides devices that
        // only implement the portability subset.
        uint32_t extensionCount = 0;
        std::vector<VkExtensionProperties> extensions;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr) == VK_SUCCESS &&
            extensionCount > 0)
        {
            extensions.resize(extensionCount);
            if (vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, extensions.data()) < 0)
                extensionCount = 0;
            extensions.resize(extensionCount);
        }
        const bool portabilityEnumeration =
            std::any_of(extensions.begin(), extensions.end(), [](const VkExtensionProperties& e)
            { return std::strcmp(e.extensionName, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0; });
        const char* enabledExtensions[] = { VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME };

        VkInstanceCreateInfo createInfo {};
        createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &applicationInfo;
        if (portabilityEnumeration)
        {
            createInfo.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
            createInfo.enabledExtensionCount = 1;
            createInfo.ppEnabledExtensionNames = enabledExtensions;
        }

        const VkResult result = vkCreateInstance(&createInfo, nullptr, &instance);
        if (result != VK_SUCCESS)
        {
            instance = VK_NULL_HANDLE;
            lastError = "vkCreateInstance failed (VkResult " + std::to_string(result) + ").";
            return false;
        }
        const std::lock_guard<std::mutex> lock(volkTableMutex());
        volkLoadInstanceTable(&instanceTable, instance);
        return true;
    }
    catch (const std::exception& exception)
    {
        lastError = std::string("vkCreateInstance failed: ") + exception.what();
        return false;
    }
}

std::vector<VulkanContext::Candidate> VulkanContext::enumerateCandidates() const
{
    std::vector<Candidate> candidates;
    uint32_t deviceCount = 0;
    if (instanceTable.vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr) != VK_SUCCESS ||
        deviceCount == 0)
        return candidates;
    std::vector<VkPhysicalDevice> devices(deviceCount);
    if (instanceTable.vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data()) < 0)
        return candidates;
    devices.resize(deviceCount);

    for (uint32_t index = 0; index < deviceCount; ++index)
    {
        const VkPhysicalDevice handle = devices[index];
        uint32_t familyCount = 0;
        instanceTable.vkGetPhysicalDeviceQueueFamilyProperties(handle, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        instanceTable.vkGetPhysicalDeviceQueueFamilyProperties(handle, &familyCount, families.data());

        // A compute-only family if there is one (no graphics work competes), else any compute family.
        uint32_t family = UINT32_MAX;
        for (uint32_t i = 0; i < familyCount; ++i)
        {
            if (families[i].queueCount == 0 || (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0)
                continue;
            if (family == UINT32_MAX || (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
                family = i;
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
                break;
        }
        if (family == UINT32_MAX)
            continue;

        VkPhysicalDeviceProperties properties {};
        instanceTable.vkGetPhysicalDeviceProperties(handle, &properties);

        Candidate candidate;
        candidate.handle = handle;
        candidate.computeQueueFamily = family;
        candidate.info.name = properties.deviceName;
        candidate.info.kind = kindOf(properties.deviceType);

        // Stable id: the device UUID (Vulkan 1.1); otherwise vendor, device and enumeration index.
        std::string uuid;
        if (apiVersion >= VK_API_VERSION_1_1 && properties.apiVersion >= VK_API_VERSION_1_1 &&
            instanceTable.vkGetPhysicalDeviceProperties2 != nullptr)
        {
            VkPhysicalDeviceIDProperties idProperties {};
            idProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
            VkPhysicalDeviceProperties2 properties2 {};
            properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            properties2.pNext = &idProperties;
            instanceTable.vkGetPhysicalDeviceProperties2(handle, &properties2);
            const bool allZero = std::all_of(std::begin(idProperties.deviceUUID),
                                             std::end(idProperties.deviceUUID),
                                             [](uint8_t b) { return b == 0; });
            if (!allZero)
                uuid = toHex(idProperties.deviceUUID, VK_UUID_SIZE);
        }
        if (uuid.empty())
        {
            char fallback[40] {};
            std::snprintf(fallback, sizeof(fallback), "%08x%08x%016llx", properties.vendorID,
                          properties.deviceID, static_cast<unsigned long long>(index));
            uuid = fallback;
        }
        candidate.info.id = DeviceId::gpu(uuid).value_or(DeviceId::automatic());

        uint32_t extensionCount = 0;
        if (instanceTable.vkEnumerateDeviceExtensionProperties(handle, nullptr, &extensionCount,
                                                               nullptr) == VK_SUCCESS &&
            extensionCount > 0)
        {
            std::vector<VkExtensionProperties> extensions(extensionCount);
            if (instanceTable.vkEnumerateDeviceExtensionProperties(handle, nullptr, &extensionCount,
                                                                   extensions.data()) >= 0)
            {
                extensions.resize(extensionCount);
                candidate.portabilitySubset =
                    std::any_of(extensions.begin(), extensions.end(), [](const VkExtensionProperties& e)
                    { return std::strcmp(e.extensionName, kPortabilitySubsetExtension) == 0; });
            }
        }
        candidates.push_back(std::move(candidate));
    }

    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b)
    { return static_cast<int>(a.info.kind) < static_cast<int>(b.info.kind); });
    return candidates;
}

bool VulkanContext::createLogicalDevice(const Candidate& candidate) noexcept
{
    constexpr float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo {};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = candidate.computeQueueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    // A device that reports VK_KHR_portability_subset (MoltenVK) must have it enabled.
    const char* enabledExtensions[] = { kPortabilitySubsetExtension };
    VkPhysicalDeviceFeatures features {};
    VkDeviceCreateInfo createInfo {};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.queueCreateInfoCount = 1;
    createInfo.pQueueCreateInfos = &queueInfo;
    createInfo.pEnabledFeatures = &features;
    if (candidate.portabilitySubset)
    {
        createInfo.enabledExtensionCount = 1;
        createInfo.ppEnabledExtensionNames = enabledExtensions;
    }

    const VkResult result = instanceTable.vkCreateDevice(candidate.handle, &createInfo, nullptr, &device);
    if (result != VK_SUCCESS)
    {
        device = VK_NULL_HANDLE;
        lastError = "vkCreateDevice failed (VkResult " + std::to_string(result) + ").";
        return false;
    }
    {
        const std::lock_guard<std::mutex> lock(volkTableMutex());
        vkGetDeviceProcAddr = instanceTable.vkGetDeviceProcAddr;
        volkLoadDeviceTable(&deviceTable, device);
    }

    physDevice = candidate.handle;
    computeQFI = candidate.computeQueueFamily;
    deviceInfo = candidate.info;
    deviceTable.vkGetDeviceQueue(device, computeQFI, 0, &computeQueue);
    return true;
}

bool VulkanContext::createCommandPool() noexcept
{
    VkCommandPoolCreateInfo createInfo {};
    createInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    createInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT |
                       VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    createInfo.queueFamilyIndex = computeQFI;

    if (deviceTable.vkCreateCommandPool(device, &createInfo, nullptr, &commandPool) != VK_SUCCESS)
    {
        lastError = "vkCreateCommandPool failed.";
        return false;
    }
    return true;
}

uint32_t VulkanContext::findMemoryType(uint32_t typeBits,
                                      VkMemoryPropertyFlags props) const noexcept
{
    VkPhysicalDeviceMemoryProperties memoryProperties {};
    instanceTable.vkGetPhysicalDeviceMemoryProperties(physDevice, &memoryProperties);
    for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
    {
        if ((typeBits & (1u << i)) != 0 &&
            (memoryProperties.memoryTypes[i].propertyFlags & props) == props)
            return i;
    }
    return UINT32_MAX;
}

VkMemoryPropertyFlags VulkanContext::memoryTypeFlags(uint32_t memoryType) const noexcept
{
    VkPhysicalDeviceMemoryProperties memoryProperties {};
    instanceTable.vkGetPhysicalDeviceMemoryProperties(physDevice, &memoryProperties);
    return memoryType < memoryProperties.memoryTypeCount
               ? memoryProperties.memoryTypes[memoryType].propertyFlags
               : 0;
}
} // namespace nowave
