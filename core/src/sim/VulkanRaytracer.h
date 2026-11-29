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
/**
 * GPU raytracer (Vulkan compute, shaders/raytracer.comp). trace() splits the rays into chunks
 * whose taps always fit into the tap buffer (ChunkPlan), dispatches them one after another and
 * sums the taps on the CPU into an EnergyResponse with six octave bands for up to
 * kMaxSources x kMaxReceivers paths. Vulkan is loaded at runtime (volk, see VulkanContext).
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

    const std::string& getLastError() const noexcept override { return lastError; }

private:
    struct Buffer
    {
        VkBuffer handle { VK_NULL_HANDLE };
        VkDeviceMemory memory { VK_NULL_HANDLE };
        VkDeviceSize size { 0 };
    };

    bool createPipeline();
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Buffer& buffer);
    bool writeBuffer(const Buffer& buffer, const void* data, VkDeviceSize size);
    void destroyBuffer(Buffer& buffer) noexcept;
    void updateDescriptors();
    bool validate(const TraceRequest& request);
    const VolkDeviceTable& vk() const noexcept { return context.vkd(); }
    bool dispatch(uint32_t workCount);
    bool collectTaps(EnergyResponse& output, std::vector<double>& energy,
                     std::vector<RayTap>* rawTaps);
    bool collectRayPaths(std::vector<RaySegment>& rayPaths);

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

    int tapCapacity { kDefaultTapCapacity };
    int forcedRaysPerChunk { 0 };
    ChunkPlan lastChunkPlan;
    std::string lastError;
};
} // namespace nowave
