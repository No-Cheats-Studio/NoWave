#include "sim/VulkanRaytracer.h"

#include "sim/BVHBuilder.h"
#include "raytracer_spv.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace nowave
{
namespace
{
constexpr uint32_t kDescriptorCount = 8;
constexpr uint32_t kWorkgroupSize = 64; // local_size_x of raytracer.comp
} // namespace

VulkanRaytracer::~VulkanRaytracer()
{
    if (context.getDevice() != VK_NULL_HANDLE)
    {
        vk().vkDeviceWaitIdle(context.getDevice());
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

    if (!createPipeline() ||
        !createBuffer(static_cast<VkDeviceSize>(tapCapacity) * sizeof(RayTap),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, tapBuffer) ||
        !createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, counterBuffer) ||
        !createBuffer(static_cast<VkDeviceSize>(kMaxRaySegments) * sizeof(RaySegment),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, rayPathBuffer) ||
        !createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      rayPathCounterBuffer) ||
        !createBuffer(sizeof(RaytraceParameters), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      parametersBuffer))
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
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, replacement))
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

    VkDescriptorSetLayoutCreateInfo setLayoutInfo {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO
    };
    setLayoutInfo.bindingCount = kDescriptorCount;
    setLayoutInfo.pBindings = bindings;
    if (vk().vkCreateDescriptorSetLayout(context.getDevice(), &setLayoutInfo, nullptr,
                                    &descriptorSetLayout) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan descriptor set layout.";
        return false;
    }

    VkPipelineLayoutCreateInfo layoutInfo { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &descriptorSetLayout;
    if (vk().vkCreatePipelineLayout(context.getDevice(), &layoutInfo, nullptr,
                               &pipelineLayout) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan compute pipeline layout.";
        return false;
    }

    VkShaderModuleCreateInfo shaderInfo { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    shaderInfo.codeSize = shaders::kRaytracerSPVSizeBytes;
    shaderInfo.pCode = reinterpret_cast<const uint32_t*>(shaders::kRaytracerSPV);
    VkShaderModule shaderModule = VK_NULL_HANDLE;
    if (vk().vkCreateShaderModule(context.getDevice(), &shaderInfo, nullptr, &shaderModule) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan raytracing shader module.";
        return false;
    }

    VkPipelineShaderStageCreateInfo stageInfo {
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO
    };
    stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stageInfo.module = shaderModule;
    stageInfo.pName = "main";

    VkComputePipelineCreateInfo pipelineInfo { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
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
    VkDescriptorPoolCreateInfo poolInfo { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    if (vk().vkCreateDescriptorPool(context.getDevice(), &poolInfo, nullptr,
                               &descriptorPool) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan descriptor pool.";
        return false;
    }

    VkDescriptorSetAllocateInfo allocInfo { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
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
                                   Buffer& buffer)
{
    VkBufferCreateInfo bufferInfo { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk().vkCreateBuffer(context.getDevice(), &bufferInfo, nullptr, &buffer.handle) != VK_SUCCESS)
    {
        lastError = "Failed to create Vulkan storage buffer.";
        return false;
    }

    VkMemoryRequirements requirements {};
    vk().vkGetBufferMemoryRequirements(context.getDevice(), buffer.handle, &requirements);
    const uint32_t memoryType = context.findMemoryType(
        requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memoryType == UINT32_MAX)
    {
        lastError = "No host-visible coherent Vulkan memory type is available.";
        destroyBuffer(buffer);
        return false;
    }

    VkMemoryAllocateInfo allocInfo { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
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

bool VulkanRaytracer::writeBuffer(const Buffer& buffer,
                                 const void* data,
                                 VkDeviceSize size)
{
    if (data == nullptr || size > buffer.size)
    {
        lastError = "Invalid Vulkan buffer upload size.";
        return false;
    }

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

    Buffer newNodes, newTriangles, newMaterials;
    if (!createBuffer(nodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, newNodes) ||
        !createBuffer(triangleBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, newTriangles) ||
        !createBuffer(materialBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, newMaterials))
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
    if (!isAvailable() || nodeBuffer.handle == VK_NULL_HANDLE)
    {
        lastError = "Raytracer is not initialized with a valid scene.";
        return false;
    }
    return validateTraceRequest(request, lastError);
}

bool VulkanRaytracer::dispatch(uint32_t workCount)
{
    VkCommandBufferAllocateInfo allocInfo { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    allocInfo.commandPool = context.getCommandPool();
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (vk().vkAllocateCommandBuffers(context.getDevice(), &allocInfo, &commandBuffer) != VK_SUCCESS)
    {
        lastError = "Failed to allocate Vulkan command buffer.";
        return false;
    }

    VkCommandBufferBeginInfo beginInfo { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bool success = vk().vkBeginCommandBuffer(commandBuffer, &beginInfo) == VK_SUCCESS;
    if (success)
    {
        vk().vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vk().vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                pipelineLayout, 0, 1, &descriptorSet, 0, nullptr);
        vk().vkCmdDispatch(commandBuffer, (workCount + kWorkgroupSize - 1) / kWorkgroupSize, 1, 1);
        success = vk().vkEndCommandBuffer(commandBuffer) == VK_SUCCESS;
    }
    if (success)
    {
        VkSubmitInfo submitInfo { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffer;
        success = vk().vkQueueSubmit(context.getComputeQueue(), 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS &&
                  vk().vkQueueWaitIdle(context.getComputeQueue()) == VK_SUCCESS;
    }
    vk().vkFreeCommandBuffers(context.getDevice(), context.getCommandPool(), 1, &commandBuffer);
    if (!success)
        lastError = "Vulkan raytracing command submission failed.";
    return success;
}

// Sums the taps of one dispatch: the direct sound into output.direct, everything else into the
// double-precision histogram `energy` (same layout as output.energy). A counter above the
// capacity means taps were lost: that is an error, never silently ignored.
bool VulkanRaytracer::collectTaps(EnergyResponse& output, std::vector<double>& energy,
                                  std::vector<RayTap>* rawTaps)
{
    uint32_t* counter = nullptr;
    if (vk().vkMapMemory(context.getDevice(), counterBuffer.memory, 0, sizeof(uint32_t), 0,
                    reinterpret_cast<void**>(&counter)) != VK_SUCCESS)
    {
        lastError = "Failed to map Vulkan tap counter.";
        return false;
    }
    const uint32_t count = *counter;
    vk().vkUnmapMemory(context.getDevice(), counterBuffer.memory);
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
    uint32_t* counter = nullptr;
    if (vk().vkMapMemory(context.getDevice(), rayPathCounterBuffer.memory, 0, sizeof(uint32_t), 0,
                    reinterpret_cast<void**>(&counter)) != VK_SUCCESS)
    {
        lastError = "Failed to map Vulkan ray path counter.";
        return false;
    }
    const uint32_t count = std::min(*counter, static_cast<uint32_t>(kMaxRaySegments));
    vk().vkUnmapMemory(context.getDevice(), rayPathCounterBuffer.memory);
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

    RaytraceParameters parameters = makeRaytraceParameters(request, numBins, tapCapacity);
    const uint32_t zero = 0;
    if (!writeBuffer(rayPathCounterBuffer, &zero, sizeof(zero)))
        return false;
    for (std::int64_t chunk = 0; chunk < plan.chunkCount; ++chunk)
    {
        const std::int64_t offset = chunk * plan.raysPerChunk;
        const std::int64_t count = std::min(plan.raysPerChunk, totalWork - offset);
        parameters.work[0] = static_cast<int32_t>(offset);
        parameters.work[1] = static_cast<int32_t>(count);
        if (!writeBuffer(counterBuffer, &zero, sizeof(zero)) ||
            !writeBuffer(parametersBuffer, &parameters, sizeof(parameters)) ||
            !dispatch(static_cast<uint32_t>(count)) || !collectTaps(result, energy, rawTaps))
        {
            if (rawTaps != nullptr)
                rawTaps->clear();
            return false;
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
