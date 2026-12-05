#include "sim/VulkanRaytracer.h"

#include "sim/BVHBuilder.h"
#include "raytracer_spv.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace nowave
{
namespace
{
constexpr uint32_t kDescriptorCount = 8;
constexpr uint32_t kWorkgroupSize = 64; // local_size_x of raytracer.comp
constexpr std::int64_t kFirstSliceRays = 256;

// Test hook (setSimulatedDeviceLossAfterChunks): -1 = off.
std::atomic<int> gSimulatedDeviceLossAfterChunks { -1 };
} // namespace

void VulkanRaytracer::setSimulatedDeviceLossAfterChunks(int dispatches) noexcept
{
    gSimulatedDeviceLossAfterChunks.store(dispatches < 0 ? -1 : dispatches, std::memory_order_release);
}

bool VulkanRaytracer::setDispatchTargetSeconds(double seconds) noexcept
{
    if (!(seconds > 0.0) || seconds > kMaxDispatchTargetSeconds)
        return false;
    dispatchTargetSeconds = seconds;
    return true;
}

VulkanRaytracer::~VulkanRaytracer()
{
    if (context.getDevice() != VK_NULL_HANDLE)
    {
        vk().vkDeviceWaitIdle(context.getDevice());
        destroyBuffer(counterReadback);
        destroyBuffer(rayPathCounterBuffer);
        destroyBuffer(rayPathBuffer);
        destroyBuffer(counterBuffer);
        destroyBuffer(tapBuffer);
        destroyBuffer(parametersBuffer);
        destroyBuffer(materialBuffer);
        destroyBuffer(triangleBuffer);
        destroyBuffer(nodeBuffer);
        if (pipeline != VK_NULL_HANDLE)
            vk().vkDestroyPipeline(context.getDevice(), pipeline, nullptr);
        if (pipelineLayout != VK_NULL_HANDLE)
            vk().vkDestroyPipelineLayout(context.getDevice(), pipelineLayout, nullptr);
        if (descriptorPool != VK_NULL_HANDLE)
            vk().vkDestroyDescriptorPool(context.getDevice(), descriptorPool, nullptr);
        if (descriptorSetLayout != VK_NULL_HANDLE)
            vk().vkDestroyDescriptorSetLayout(context.getDevice(), descriptorSetLayout, nullptr);
    }
}

bool VulkanRaytracer::initialize(const DeviceId& wanted)
{
    if (isAvailable())
        return true;

    if (!context.initialize(wanted))
    {
        lastError = context.getLastError();
        return false;
    }

    // Memory placement (phase-1 P09; measured on the Studio 2 x 2 full-load trace, see
    // ENTSCHEIDUNGEN.md P09): the CPU reads the taps and ray-path segments field by field, which
    // from uncached (write-combined) host memory took 1.6 s for 480 000 taps while the dispatch
    // itself took 2 ms. Buffers the CPU reads therefore use cached host memory. The counters (an
    // atomicAdd per tap or segment) and the parameters (read by every invocation) live in
    // device-local memory; the counters are cleared and copied to the readback buffer in the
    // dispatch command buffer, the parameters are written there with vkCmdUpdateBuffer.
    constexpr VkBufferUsageFlags kCounterUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                                                 | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                                                 | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!createPipeline() ||
        !createBuffer(static_cast<VkDeviceSize>(tapCapacity) * sizeof(RayTap),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, tapBuffer, Memory::HostCached) ||
        !createBuffer(sizeof(uint32_t), kCounterUsage, counterBuffer, Memory::DeviceLocal) ||
        !createBuffer(static_cast<VkDeviceSize>(kMaxRaySegments) * sizeof(RaySegment),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, rayPathBuffer, Memory::HostCached) ||
        !createBuffer(sizeof(uint32_t), kCounterUsage, rayPathCounterBuffer, Memory::DeviceLocal) ||
        !createBuffer(sizeof(RaytraceParameters), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      parametersBuffer, Memory::DeviceLocal) ||
        !createBuffer(2 * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT, counterReadback,
                      Memory::HostCached))
        return false;

    return true;
}

bool VulkanRaytracer::setTapCapacity(int taps)
{
    if (taps <= 0)
    {
        lastError = "Tap capacity must be positive.";
        return false;
    }
    if (!context.isValid())
    {
        tapCapacity = taps; // allocated by initialize()
        return true;
    }

    Buffer replacement;
    if (!createBuffer(static_cast<VkDeviceSize>(taps) * sizeof(RayTap),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, replacement, Memory::HostCached))
        return false;
    vk().vkDeviceWaitIdle(context.getDevice());
    destroyBuffer(tapBuffer);
    tapBuffer = replacement;
    tapCapacity = taps;
    if (nodeBuffer.handle != VK_NULL_HANDLE)
        updateDescriptors();
    return true;
}

bool VulkanRaytracer::createPipeline()
{
    VkDescriptorSetLayoutBinding bindings[kDescriptorCount] {};
    for (uint32_t i = 0; i < kDescriptorCount; ++i)
    {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }

    VkDescriptorSetLayoutCreateInfo setLayoutInfo {};
    setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setLayoutInfo.bindingCount = kDescriptorCount;
    setLayoutInfo.pBindings = bindings;
    if (vk().vkCreateDescriptorSetLayout(context.getDevice(), &setLayoutInfo, nullptr,
                                    &descriptorSetLayout) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan descriptor set layout.";
        return false;
    }

    VkPipelineLayoutCreateInfo layoutInfo {};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &descriptorSetLayout;
    if (vk().vkCreatePipelineLayout(context.getDevice(), &layoutInfo, nullptr,
                               &pipelineLayout) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan compute pipeline layout.";
        return false;
    }

    VkShaderModuleCreateInfo shaderInfo {};
    shaderInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    shaderInfo.codeSize = shaders::kRaytracerSPVSizeBytes;
    shaderInfo.pCode = reinterpret_cast<const uint32_t*>(shaders::kRaytracerSPV);
    VkShaderModule shaderModule = VK_NULL_HANDLE;
    if (vk().vkCreateShaderModule(context.getDevice(), &shaderInfo, nullptr, &shaderModule) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan raytracing shader module.";
        return false;
    }

    VkPipelineShaderStageCreateInfo stageInfo {};
    stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stageInfo.module = shaderModule;
    stageInfo.pName = "main";

    VkComputePipelineCreateInfo pipelineInfo {};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipelineInfo.stage = stageInfo;
    pipelineInfo.layout = pipelineLayout;
    const VkResult pipelineResult = vk().vkCreateComputePipelines(
        context.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
    vk().vkDestroyShaderModule(context.getDevice(), shaderModule, nullptr);
    if (pipelineResult != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan raytracing compute pipeline.";
        return false;
    }

    VkDescriptorPoolSize poolSize {};
    poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSize.descriptorCount = kDescriptorCount;
    VkDescriptorPoolCreateInfo poolInfo {};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    if (vk().vkCreateDescriptorPool(context.getDevice(), &poolInfo, nullptr,
                               &descriptorPool) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan descriptor pool.";
        return false;
    }

    VkDescriptorSetAllocateInfo allocInfo {};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &descriptorSetLayout;
    if (vk().vkAllocateDescriptorSets(context.getDevice(), &allocInfo, &descriptorSet) != VK_SUCCESS)
    {
        lastError = "Failed to allocate Vulkan descriptor set.";
        return false;
    }
    return true;
}

bool VulkanRaytracer::createBuffer(VkDeviceSize size,
                                   VkBufferUsageFlags usage,
                                   Buffer& buffer,
                                   Memory memory)
{
    constexpr VkMemoryPropertyFlags kHostVisible =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkBufferCreateInfo bufferInfo {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    if (memory == Memory::DeviceLocal)
        bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT; // filled through a staging buffer
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk().vkCreateBuffer(context.getDevice(), &bufferInfo, nullptr, &buffer.handle) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan storage buffer.";
        return false;
    }

    VkMemoryRequirements requirements {};
    vk().vkGetBufferMemoryRequirements(context.getDevice(), buffer.handle, &requirements);
    uint32_t memoryType = UINT32_MAX;
    if (memory == Memory::DeviceLocal)
        memoryType = context.findMemoryType(requirements.memoryTypeBits,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    else if (memory == Memory::HostCached)
        memoryType = context.findMemoryType(requirements.memoryTypeBits,
                                            kHostVisible | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (memoryType == UINT32_MAX)
        memoryType = context.findMemoryType(requirements.memoryTypeBits, kHostVisible);
    if (memoryType == UINT32_MAX)
    {
        lastError = "No suitable Vulkan memory type is available.";
        destroyBuffer(buffer);
        return false;
    }
    buffer.flags = context.memoryTypeFlags(memoryType);

    VkMemoryAllocateInfo allocInfo {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = requirements.size;
    allocInfo.memoryTypeIndex = memoryType;
    if (vk().vkAllocateMemory(context.getDevice(), &allocInfo, nullptr, &buffer.memory) != VK_SUCCESS)
    {
        lastError = "Failed to allocate Vulkan buffer memory.";
        destroyBuffer(buffer);
        return false;
    }
    if (vk().vkBindBufferMemory(context.getDevice(), buffer.handle, buffer.memory, 0) != VK_SUCCESS)
    {
        lastError = "Failed to bind Vulkan buffer memory.";
        destroyBuffer(buffer);
        return false;
    }

    buffer.size = size;
    return true;
}

template <typename Record>
bool VulkanRaytracer::submitAndWait(Record&& record, const char* what)
{
    VkCommandBufferAllocateInfo allocInfo {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = context.getCommandPool();
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (vk().vkAllocateCommandBuffers(context.getDevice(), &allocInfo, &commandBuffer) != VK_SUCCESS)
    {
        lastError = std::string("Failed to allocate a Vulkan command buffer (") + what + ").";
        return false;
    }

    VkCommandBufferBeginInfo beginInfo {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bool success = vk().vkBeginCommandBuffer(commandBuffer, &beginInfo) == VK_SUCCESS;
    if (success)
    {
        record(commandBuffer);
        success = vk().vkEndCommandBuffer(commandBuffer) == VK_SUCCESS;
    }
    VkResult result = VK_SUCCESS;
    if (success)
    {
        VkSubmitInfo submitInfo {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffer;
        result = vk().vkQueueSubmit(context.getComputeQueue(), 1, &submitInfo, VK_NULL_HANDLE);
        if (result == VK_SUCCESS)
            result = vk().vkQueueWaitIdle(context.getComputeQueue());
        success = result == VK_SUCCESS;
    }
    vk().vkFreeCommandBuffers(context.getDevice(), context.getCommandPool(), 1, &commandBuffer);
    if (!success)
    {
        lastError = std::string("Vulkan command submission failed (") + what
                    + (result == VK_ERROR_DEVICE_LOST ? ", device lost)." : ").");
        if (result == VK_ERROR_DEVICE_LOST)
            deviceLost = true;
    }
    return success;
}

bool VulkanRaytracer::writeBuffer(const Buffer& buffer,
                                 const void* data,
                                 VkDeviceSize size)
{
    if (data == nullptr || size > buffer.size)
    {
        lastError = "Invalid Vulkan buffer upload size.";
        return false;
    }
    if (size == 0)
        return true;

    constexpr VkMemoryPropertyFlags kHostVisible =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if ((buffer.flags & kHostVisible) == kHostVisible)
    {
        void* mapped = nullptr;
        if (vk().vkMapMemory(context.getDevice(), buffer.memory, 0, size, 0, &mapped) != VK_SUCCESS)
        {
            lastError = "Failed to map Vulkan buffer memory for upload.";
            return false;
        }
        std::memcpy(mapped, data, static_cast<size_t>(size));
        vk().vkUnmapMemory(context.getDevice(), buffer.memory);
        return true;
    }

    // Device-local memory: copy through a temporary host-visible staging buffer.
    Buffer staging;
    if (!createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging, Memory::HostVisible))
        return false;
    bool success = writeBuffer(staging, data, size);
    if (success)
        success = submitAndWait(
            [&](VkCommandBuffer commandBuffer)
            {
                VkBufferCopy region {};
                region.size = size;
                vk().vkCmdCopyBuffer(commandBuffer, staging.handle, buffer.handle, 1, &region);
            },
            "buffer upload");
    destroyBuffer(staging);
    return success;
}

void VulkanRaytracer::destroyBuffer(Buffer& buffer) noexcept
{
    if (context.getDevice() != VK_NULL_HANDLE)
    {
        if (buffer.handle != VK_NULL_HANDLE)
            vk().vkDestroyBuffer(context.getDevice(), buffer.handle, nullptr);
        if (buffer.memory != VK_NULL_HANDLE)
            vk().vkFreeMemory(context.getDevice(), buffer.memory, nullptr);
    }
    buffer = {};
}

void VulkanRaytracer::updateDescriptors()
{
    const Buffer* buffers[] = {
        &nodeBuffer, &triangleBuffer, &materialBuffer, &tapBuffer, &counterBuffer,
        &parametersBuffer, &rayPathBuffer, &rayPathCounterBuffer
    };
    VkDescriptorBufferInfo bufferInfos[kDescriptorCount] {};
    VkWriteDescriptorSet writes[kDescriptorCount] {};
    for (uint32_t i = 0; i < kDescriptorCount; ++i)
    {
        bufferInfos[i].buffer = buffers[i]->handle;
        bufferInfos[i].offset = 0;
        bufferInfos[i].range = buffers[i]->size;
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = descriptorSet;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &bufferInfos[i];
    }
    vk().vkUpdateDescriptorSets(context.getDevice(), kDescriptorCount, writes, 0, nullptr);
}

bool VulkanRaytracer::setScene(const RoomMesh& mesh)
{
    if (deviceLost)
    {
        lastError = "Vulkan device lost (VK_ERROR_DEVICE_LOST); the raytracer must be recreated.";
        return false;
    }
    auto build = BVHBuilder::build(mesh);
    if (!build.success)
    {
        lastError = "Could not build a BVH for the loaded room mesh.";
        return false;
    }

    VkPhysicalDeviceProperties properties {};
    context.vki().vkGetPhysicalDeviceProperties(context.getPhysDevice(), &properties);
    const VkDeviceSize maxRange = properties.limits.maxStorageBufferRange;
    const VkDeviceSize nodeBytes = static_cast<VkDeviceSize>(build.nodes.size()) * sizeof(GPUBVHNode);
    const VkDeviceSize triangleBytes =
        static_cast<VkDeviceSize>(build.triangles.size()) * sizeof(GPUTriangle);
    const VkDeviceSize materialBytes =
        static_cast<VkDeviceSize>(build.materials.size()) * sizeof(GPUMaterial);
    if (nodeBytes > maxRange || triangleBytes > maxRange || materialBytes > maxRange)
    {
        lastError = "Room mesh exceeds the Vulkan storage-buffer size limit.";
        return false;
    }

    // The BVH, the triangles and the materials are read at every ray step: they live in
    // device-local memory (uploaded once per scene through a staging buffer) instead of host
    // memory that the GPU reads over PCIe (phase-1 P09, session decision after P06-14).
    Buffer newNodes, newTriangles, newMaterials;
    if (!createBuffer(nodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, newNodes, Memory::DeviceLocal) ||
        !createBuffer(triangleBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, newTriangles, Memory::DeviceLocal) ||
        !createBuffer(materialBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, newMaterials, Memory::DeviceLocal))
    {
        destroyBuffer(newMaterials);
        destroyBuffer(newTriangles);
        destroyBuffer(newNodes);
        return false;
    }

    if (!writeBuffer(newNodes, build.nodes.data(), nodeBytes) ||
        !writeBuffer(newTriangles, build.triangles.data(), triangleBytes) ||
        !writeBuffer(newMaterials, build.materials.data(), materialBytes))
    {
        destroyBuffer(newMaterials);
        destroyBuffer(newTriangles);
        destroyBuffer(newNodes);
        return false;
    }

    vk().vkDeviceWaitIdle(context.getDevice());
    destroyBuffer(nodeBuffer);
    destroyBuffer(triangleBuffer);
    destroyBuffer(materialBuffer);
    nodeBuffer = newNodes;
    triangleBuffer = newTriangles;
    materialBuffer = newMaterials;
    updateDescriptors();
    return true;
}

bool VulkanRaytracer::validate(const TraceRequest& request)
{
    if (deviceLost)
    {
        lastError = "Vulkan device lost (VK_ERROR_DEVICE_LOST); the raytracer must be recreated.";
        return false;
    }
    if (!isAvailable() || nodeBuffer.handle == VK_NULL_HANDLE)
    {
        lastError = "Raytracer is not initialized with a valid scene.";
        return false;
    }
    return validateTraceRequest(request, lastError);
}

// One chunk: clear the tap counter (and at the start of a trace the ray-path counter), write the
// parameters, dispatch, then copy both counters to the readback buffer. Barriers order the
// transfers against the shader and make the shader's writes to host-visible memory available to
// the host after the wait.
bool VulkanRaytracer::dispatch(uint32_t workCount, const RaytraceParameters& parameters,
                               bool resetRayPaths)
{
    const auto barrier = [&](VkCommandBuffer commandBuffer, VkPipelineStageFlags srcStage,
                             VkAccessFlags srcAccess, VkPipelineStageFlags dstStage, VkAccessFlags dstAccess)
    {
        VkMemoryBarrier memoryBarrier {};
        memoryBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        memoryBarrier.srcAccessMask = srcAccess;
        memoryBarrier.dstAccessMask = dstAccess;
        vk().vkCmdPipelineBarrier(commandBuffer, srcStage, dstStage, 0, 1, &memoryBarrier, 0, nullptr,
                                  0, nullptr);
    };
    const bool updatable = (parametersBuffer.flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0;
    if (!updatable && !writeBuffer(parametersBuffer, &parameters, sizeof(parameters)))
        return false;
    return submitAndWait(
        [&](VkCommandBuffer commandBuffer)
        {
            vk().vkCmdFillBuffer(commandBuffer, counterBuffer.handle, 0, sizeof(uint32_t), 0u);
            if (resetRayPaths)
                vk().vkCmdFillBuffer(commandBuffer, rayPathCounterBuffer.handle, 0, sizeof(uint32_t), 0u);
            if (updatable)
                vk().vkCmdUpdateBuffer(commandBuffer, parametersBuffer.handle, 0, sizeof(parameters),
                                       &parameters);
            barrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            vk().vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            vk().vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                         pipelineLayout, 0, 1, &descriptorSet, 0, nullptr);
            vk().vkCmdDispatch(commandBuffer, (workCount + kWorkgroupSize - 1) / kWorkgroupSize, 1, 1);
            barrier(commandBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT);
            const VkBufferCopy tapCount { 0, 0, sizeof(uint32_t) };
            const VkBufferCopy pathCount { 0, sizeof(uint32_t), sizeof(uint32_t) };
            vk().vkCmdCopyBuffer(commandBuffer, counterBuffer.handle, counterReadback.handle, 1, &tapCount);
            vk().vkCmdCopyBuffer(commandBuffer, rayPathCounterBuffer.handle, counterReadback.handle, 1,
                                 &pathCount);
            barrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        },
        "raytracing dispatch");
}

// Counter `index` (0 = taps, 1 = ray-path segments) of the last dispatch.
bool VulkanRaytracer::readCounter(int index, uint32_t& value)
{
    uint32_t* counters = nullptr;
    if (vk().vkMapMemory(context.getDevice(), counterReadback.memory, 0, 2 * sizeof(uint32_t), 0,
                         reinterpret_cast<void**>(&counters)) != VK_SUCCESS)
    {
        lastError = "Failed to map the Vulkan counter readback buffer.";
        return false;
    }
    value = counters[index];
    vk().vkUnmapMemory(context.getDevice(), counterReadback.memory);
    return true;
}

// Sums the taps of one dispatch: the direct sound into output.direct, everything else into the
// double-precision histogram `energy` (same layout as output.energy). A counter above the
// capacity means taps were lost: that is an error, never silently ignored.
bool VulkanRaytracer::collectTaps(EnergyResponse& output, std::vector<double>& energy,
                                  std::vector<RayTap>* rawTaps)
{
    uint32_t count = 0;
    if (!readCounter(0, count))
        return false;
    if (count > static_cast<uint32_t>(tapCapacity))
    {
        lastError = "Tap buffer overflow: a chunk produced " + std::to_string(count)
                    + " taps, capacity " + std::to_string(tapCapacity) + ".";
        return false;
    }
    if (count == 0)
        return true;

    RayTap* taps = nullptr;
    const VkDeviceSize tapBytes = static_cast<VkDeviceSize>(count) * sizeof(RayTap);
    if (vk().vkMapMemory(context.getDevice(), tapBuffer.memory, 0, tapBytes, 0,
                    reinterpret_cast<void**>(&taps)) != VK_SUCCESS)
    {
        lastError = "Failed to map Vulkan ray tap buffer.";
        return false;
    }

    const bool valid = accumulateTaps(taps, count, output, energy, lastError);
    if (valid && rawTaps != nullptr)
        rawTaps->insert(rawTaps->end(), taps, taps + count);
    vk().vkUnmapMemory(context.getDevice(), tapBuffer.memory);
    return valid;
}

bool VulkanRaytracer::collectRayPaths(std::vector<RaySegment>& rayPaths)
{
    uint32_t written = 0;
    if (!readCounter(1, written))
        return false;
    const uint32_t count = std::min(written, static_cast<uint32_t>(kMaxRaySegments));
    if (count == 0)
        return true;

    RaySegment* paths = nullptr;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(count) * sizeof(RaySegment);
    if (vk().vkMapMemory(context.getDevice(), rayPathBuffer.memory, 0, bytes, 0,
                    reinterpret_cast<void**>(&paths)) != VK_SUCCESS)
    {
        lastError = "Failed to map Vulkan ray path buffer.";
        return false;
    }
    rayPaths.assign(paths, paths + count);
    vk().vkUnmapMemory(context.getDevice(), rayPathBuffer.memory);
    return true;
}

bool VulkanRaytracer::trace(const TraceRequest& request, EnergyResponse& output,
                            std::vector<RaySegment>* rayPaths, std::vector<RayTap>* rawTaps)
{
    output = EnergyResponse {};
    if (rayPaths != nullptr)
        rayPaths->clear();
    if (rawTaps != nullptr)
        rawTaps->clear();
    if (!validate(request))
        return false;

    const int numSources = static_cast<int>(request.emitters.sources.size());
    const int numReceivers = static_cast<int>(request.emitters.receivers.size());
    const int numBins = binCount(request);
    const std::int64_t totalWork = static_cast<std::int64_t>(request.raysPerSource) * numSources;

    VkPhysicalDeviceProperties properties {};
    context.vki().vkGetPhysicalDeviceProperties(context.getPhysDevice(), &properties);
    const std::int64_t maxRaysPerDispatch =
        static_cast<std::int64_t>(properties.limits.maxComputeWorkGroupCount[0]) * kWorkgroupSize;
    ChunkPlan plan;
    if (!planChunks(totalWork, request.maxBounces, numReceivers, tapCapacity, maxRaysPerDispatch,
                    plan, lastError))
        return false;
    if (forcedRaysPerChunk > 0)
    {
        plan.raysPerChunk = std::min<std::int64_t>(
            { static_cast<std::int64_t>(forcedRaysPerChunk), maxRaysPerDispatch, totalWork });
        plan.chunkCount = (totalWork + plan.raysPerChunk - 1) / plan.raysPerChunk;
    }
    lastChunkPlan = plan;

    EnergyResponse result;
    prepareEnergyResponse(request, numBins, result);
    std::vector<double> energy(result.energy.size(), 0.0);

    // Time slices (review R1-W3): every submission must end well below the Windows TDR (2 s), also
    // on slow GPUs. The first dispatch is small; each further one is sized from the measured
    // throughput to dispatchTargetSeconds, grows at most 4x per step and never exceeds the tap
    // bound of the plan. The ray seeds depend on the global work index only, so the slicing does
    // not change the result. The test hook setForcedRaysPerChunk() bypasses the slicing.
    RaytraceParameters parameters = makeRaytraceParameters(request, numBins, tapCapacity);
    lastDispatchStats = {};
    std::int64_t offset = 0;
    std::int64_t nextCount = forcedRaysPerChunk > 0 ? plan.raysPerChunk
                                                    : std::min(kFirstSliceRays, plan.raysPerChunk);
    while (offset < totalWork)
    {
        const std::int64_t count = std::min(nextCount, totalWork - offset);
        parameters.work[0] = static_cast<int32_t>(offset);
        parameters.work[1] = static_cast<int32_t>(count);

        bool success = true;
        int lossAfter = gSimulatedDeviceLossAfterChunks.load(std::memory_order_acquire);
        if (lossAfter >= 0 && lastDispatchStats.dispatches >= lossAfter
            && gSimulatedDeviceLossAfterChunks.compare_exchange_strong(lossAfter, -1))
        {
            deviceLost = true; // the test hook stands for VK_ERROR_DEVICE_LOST of this dispatch
        }
        if (deviceLost)
        {
            lastError = "Vulkan device lost (VK_ERROR_DEVICE_LOST) during the raytracing dispatch.";
            success = false;
        }
        const auto start = std::chrono::steady_clock::now();
        success = success && dispatch(static_cast<uint32_t>(count), parameters, offset == 0);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        success = success && collectTaps(result, energy, rawTaps);
        if (!success)
        {
            if (lastError.find("device lost") != std::string::npos)
                deviceLost = true;
            if (rawTaps != nullptr)
                rawTaps->clear();
            return false;
        }

        ++lastDispatchStats.dispatches;
        lastDispatchStats.largestDispatchRays = std::max(lastDispatchStats.largestDispatchRays, count);
        lastDispatchStats.longestDispatchSeconds = std::max(lastDispatchStats.longestDispatchSeconds, seconds);
        lastDispatchStats.totalDispatchSeconds += seconds;
        offset += count;

        if (forcedRaysPerChunk <= 0)
        {
            const double raysPerSecond = static_cast<double>(count) / std::max(seconds, 1.0e-6);
            const auto byTime = static_cast<std::int64_t>(raysPerSecond * dispatchTargetSeconds);
            const std::int64_t upper = std::min(4 * count, plan.raysPerChunk);
            const std::int64_t lower = std::min<std::int64_t>(kWorkgroupSize, upper);
            nextCount = std::clamp(byTime, lower, upper);
        }
    }

    for (size_t i = 0; i < energy.size(); ++i)
        result.energy[i] = static_cast<float>(energy[i]);
    if (request.recordRayPaths && rayPaths != nullptr && !collectRayPaths(*rayPaths))
        return false;

    output = std::move(result);
    return true;
}
} // namespace nowave
