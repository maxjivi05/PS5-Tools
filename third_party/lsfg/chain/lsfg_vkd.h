#pragma once

#include <vulkan/vulkan.h>

#define LSFG_VK_FUNCTIONS(X) \
    X(AllocateDescriptorSets) \
    X(AllocateMemory) \
    X(BindBufferMemory) \
    X(BindImageMemory) \
    X(CmdBindDescriptorSets) \
    X(CmdBindPipeline) \
    X(CmdCopyImage) \
    X(CmdDispatch) \
    X(CmdPipelineBarrier) \
    X(CmdPushConstants) \
    X(CreateBuffer) \
    X(CreateComputePipelines) \
    X(CreateDescriptorPool) \
    X(CreateDescriptorSetLayout) \
    X(CreateImage) \
    X(CreateImageView) \
    X(CreatePipelineLayout) \
    X(CreateSampler) \
    X(CreateShaderModule) \
    X(DestroyBuffer) \
    X(DestroyDescriptorPool) \
    X(DestroyDescriptorSetLayout) \
    X(DestroyImage) \
    X(DestroyImageView) \
    X(DestroyPipeline) \
    X(DestroyPipelineLayout) \
    X(DestroySampler) \
    X(DestroyShaderModule) \
    X(FreeMemory) \
    X(GetBufferMemoryRequirements) \
    X(GetImageMemoryRequirements) \
    X(GetPhysicalDeviceMemoryProperties) \
    X(MapMemory) \
    X(UnmapMemory) \
    X(UpdateDescriptorSets) \
    X(CmdClearColorImage)

struct LsfgVkDispatch {
#define LSFG_DECLARE(name) PFN_vk##name name = nullptr;
    LSFG_VK_FUNCTIONS(LSFG_DECLARE)
#undef LSFG_DECLARE
};

extern LsfgVkDispatch vkd;

bool lsfgVkdInit(PFN_vkGetInstanceProcAddr lookup, VkInstance instance);
