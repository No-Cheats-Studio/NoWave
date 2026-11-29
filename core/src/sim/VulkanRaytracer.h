#pragma once

#include "sim/GpuLayout.h"
#include "sim/RaytraceParameters.h"
#include "sim/VulkanContext.h"

#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/IrMatrix3Band.h>

#include <string>
#include <vector>

namespace nowave
{
class VulkanRaytracer
{
public:
    VulkanRaytracer() = default;
    ~VulkanRaytracer();

    VulkanRaytracer(const VulkanRaytracer&) = delete;
    VulkanRaytracer& operator=(const VulkanRaytracer&) = delete;

    bool initialize(const std::string& preferredDevice = {});
    const std::string& getDeviceName() const noexcept { return context.getDeviceName(); }
    bool isAvailable() const noexcept { return context.isValid() && pipeline != VK_NULL_HANDLE; }
    bool setScene(const RoomMesh& mesh);
    bool trace(const RaytraceParameters& parameters,
               int numRays, int maxBounces, IrMatrix3Band& output,
               std::vector<RaySegment>& rayPaths);

    const std::string& getLastError() const noexcept { return lastError; }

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

    std::vector<GPUBVHNode> nodes;
    std::vector<GPUTriangle> triangles;
    std::vector<GPUMaterial> materials;
    std::string lastError;
};
} // namespace nowave
