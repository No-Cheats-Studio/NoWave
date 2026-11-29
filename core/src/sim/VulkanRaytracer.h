#pragma once

#include "sim/ChunkPlan.h"
#include "sim/GpuLayout.h"
#include "sim/RaytraceBackend.h"
#include "sim/RaytraceParameters.h"
#include "sim/VulkanContext.h"

#include <nowave/EnergyResponse.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/RaySegment.h>

#include <cstdint>
#include <string>
#include <vector>

namespace nowave
{
/** Dispatches of the last trace (diagnostics and tests of the time slicing). */
struct DispatchStats
{
    int dispatches = 0;
    std::int64_t largestDispatchRays = 0;
    double longestDispatchSeconds = 0.0; // submit to completion, wall clock
    double totalDispatchSeconds = 0.0;
};

/**
 * GPU raytracer (Vulkan compute, shaders/raytracer.comp). trace() splits the rays into chunks
 * whose taps always fit into the tap buffer (ChunkPlan) and dispatches them in time slices of
 * about dispatchTargetSeconds each (far below the Windows TDR of 2 s), then sums the taps on the
 * CPU into an EnergyResponse with six octave bands for up to kMaxSources x kMaxReceivers paths.
 * Vulkan is loaded at runtime (volk, see VulkanContext). After VK_ERROR_DEVICE_LOST every further
 * setScene() and trace() fails; the owner replaces the raytracer (the engine falls back to the CPU).
 */
class VulkanRaytracer final : public RaytraceBackend
{
public:
    VulkanRaytracer() = default;
    ~VulkanRaytracer() override;

    VulkanRaytracer(const VulkanRaytracer&) = delete;
    VulkanRaytracer& operator=(const VulkanRaytracer&) = delete;

    /** wanted: "auto" = best GPU, "gpu:<uuid>" = that GPU (see VulkanContext::initialize). */
    bool initialize(const DeviceId& wanted = DeviceId::automatic());
    const std::string& getDeviceName() const noexcept { return context.getDeviceName(); }
    bool isAvailable() const noexcept { return context.isValid() && pipeline != VK_NULL_HANDLE; }
    bool setScene(const RoomMesh& mesh) override;

    /**
     * See RaytraceBackend::trace. rawTaps are in dispatch order (chunk by chunk, within a chunk in
     * the order the GPU wrote them). Additionally fails on a tap overflow.
     */
    bool trace(const TraceRequest& request, EnergyResponse& output,
               std::vector<RaySegment>* rayPaths = nullptr,
               std::vector<RayTap>* rawTaps = nullptr) override;

    DeviceInfo info() const override { return context.getDeviceInfo(); }

    /** Capacity of the tap buffer per dispatch, in taps (default kDefaultTapCapacity). */
    bool setTapCapacity(int taps);
    int getTapCapacity() const noexcept { return tapCapacity; }

    /**
     * Test hook: dispatch this many rays per chunk regardless of the per-ray tap bound
     * (0 = use the chunk plan). With too many rays the overflow check must fail the trace.
     */
    void setForcedRaysPerChunk(int rays) noexcept { forcedRaysPerChunk = rays; }

    /** Chunk plan of the last successful planning step (diagnostics). */
    const ChunkPlan& getLastChunkPlan() const noexcept { return lastChunkPlan; }

    /** Default and upper limit of the time per dispatch (Windows resets the GPU after 2 s). */
    static constexpr double kDefaultDispatchTargetSeconds = 0.1;
    static constexpr double kMaxDispatchTargetSeconds = 0.5;
    /** Target time per dispatch, (0, kMaxDispatchTargetSeconds]; false (unchanged) otherwise. */
    bool setDispatchTargetSeconds(double seconds) noexcept;
    double getDispatchTargetSeconds() const noexcept { return dispatchTargetSeconds; }
    /** Dispatches of the last successful trace. */
    const DispatchStats& getLastDispatchStats() const noexcept { return lastDispatchStats; }

    /** True once a submission reported VK_ERROR_DEVICE_LOST (or the test hook simulated it). */
    bool isDeviceLost() const noexcept { return deviceLost; }
    /** Memory property flags of the BVH node buffer of the current scene (0 without a scene). */
    VkMemoryPropertyFlags getSceneMemoryFlags() const noexcept { return nodeBuffer.flags; }

    /**
     * Test hook, process-wide and one-shot: the next GPU trace (of any VulkanRaytracer) fails after
     * `dispatches` successful dispatches as if the device were lost (VK_ERROR_DEVICE_LOST); the
     * raytracer then stays lost. -1 switches the hook off.
     */
    static void setSimulatedDeviceLossAfterChunks(int dispatches) noexcept;

    const std::string& getLastError() const noexcept override { return lastError; }

private:
    struct Buffer
    {
        VkBuffer handle { VK_NULL_HANDLE };
        VkDeviceMemory memory { VK_NULL_HANDLE };
        VkDeviceSize size { 0 };
        VkMemoryPropertyFlags flags { 0 }; // of the chosen memory type
    };

    /** Where a buffer lives: host-visible (mapped by the CPU) or device-local (GPU memory). */
    enum class Memory
    {
        HostVisible,
        HostCached, // host-visible and cached: buffers the CPU reads (falls back to HostVisible)
        DeviceLocal // falls back to host-visible memory if the device has no device-local type
    };

    bool createPipeline();
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Buffer& buffer,
                      Memory memory = Memory::HostVisible);
    /** Host-visible buffers are mapped; device-local ones are filled through a staging buffer. */
    bool writeBuffer(const Buffer& buffer, const void* data, VkDeviceSize size);
    /** Records commands into a one-time command buffer, submits it and waits for the queue. */
    template <typename Record>
    bool submitAndWait(Record&& record, const char* what);
    void destroyBuffer(Buffer& buffer) noexcept;
    void updateDescriptors();
    bool validate(const TraceRequest& request);
    const VolkDeviceTable& vk() const noexcept { return context.vkd(); }
    bool dispatch(uint32_t workCount, const RaytraceParameters& parameters, bool resetRayPaths);
    bool collectTaps(EnergyResponse& output, std::vector<double>& energy,
                     std::vector<RayTap>* rawTaps);
    bool collectRayPaths(std::vector<RaySegment>& rayPaths);
    bool readCounter(int index, uint32_t& value);

    VulkanContext context;
    VkDescriptorSetLayout descriptorSetLayout { VK_NULL_HANDLE };
    VkDescriptorPool descriptorPool { VK_NULL_HANDLE };
    VkDescriptorSet descriptorSet { VK_NULL_HANDLE };
    VkPipelineLayout pipelineLayout { VK_NULL_HANDLE };
    VkPipeline pipeline { VK_NULL_HANDLE };

    Buffer nodeBuffer;
    Buffer triangleBuffer;
    Buffer materialBuffer;
    Buffer tapBuffer;
    Buffer counterBuffer;
    Buffer rayPathBuffer;
    Buffer rayPathCounterBuffer;
    Buffer parametersBuffer;
    Buffer counterReadback; // host-visible copy of { tap count, ray-path count } after a dispatch

    int tapCapacity { kDefaultTapCapacity };
    int forcedRaysPerChunk { 0 };
    double dispatchTargetSeconds { kDefaultDispatchTargetSeconds };
    bool deviceLost { false };
    ChunkPlan lastChunkPlan;
    DispatchStats lastDispatchStats;
    std::string lastError;
};
} // namespace nowave
