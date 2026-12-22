#ifndef PS5T_FG_VK_H
#define PS5T_FG_VK_H

#include <vulkan/vulkan.h>

#define FG_INSTANCE_FUNCTIONS(X) \
    X(DestroyInstance) \
    X(EnumeratePhysicalDevices) \
    X(GetPhysicalDeviceProperties2) \
    X(GetPhysicalDeviceFeatures2) \
    X(GetPhysicalDeviceMemoryProperties) \
    X(GetPhysicalDeviceQueueFamilyProperties) \
    X(GetPhysicalDeviceFormatProperties) \
    X(EnumerateDeviceExtensionProperties) \
    X(CreateDevice) \
    X(GetDeviceProcAddr)

#define FG_DEVICE_FUNCTIONS(X) \
    X(DestroyDevice) \
    X(GetDeviceQueue) \
    X(DeviceWaitIdle) \
    X(QueueSubmit) \
    X(CreateCommandPool) \
    X(DestroyCommandPool) \
    X(AllocateCommandBuffers) \
    X(BeginCommandBuffer) \
    X(EndCommandBuffer) \
    X(CreateFence) \
    X(DestroyFence) \
    X(ResetFences) \
    X(WaitForFences) \
    X(GetFenceStatus) \
    X(CreateSemaphore) \
    X(DestroySemaphore) \
    X(CreateImage) \
    X(DestroyImage) \
    X(CreateImageView) \
    X(DestroyImageView) \
    X(GetImageMemoryRequirements) \
    X(BindImageMemory) \
    X(CreateBuffer) \
    X(DestroyBuffer) \
    X(GetBufferMemoryRequirements) \
    X(BindBufferMemory) \
    X(AllocateMemory) \
    X(FreeMemory) \
    X(MapMemory) \
    X(CreateSampler) \
    X(DestroySampler) \
    X(CreateSamplerYcbcrConversion) \
    X(DestroySamplerYcbcrConversion) \
    X(CreateShaderModule) \
    X(DestroyShaderModule) \
    X(CreateDescriptorSetLayout) \
    X(DestroyDescriptorSetLayout) \
    X(CreateDescriptorPool) \
    X(DestroyDescriptorPool) \
    X(AllocateDescriptorSets) \
    X(UpdateDescriptorSets) \
    X(CreatePipelineLayout) \
    X(DestroyPipelineLayout) \
    X(CreateComputePipelines) \
    X(DestroyPipeline) \
    X(CmdBindPipeline) \
    X(CmdBindDescriptorSets) \
    X(CmdPushConstants) \
    X(CmdDispatch) \
    X(CmdPipelineBarrier) \
    X(CmdCopyImage) \
    X(CmdBlitImage)

struct FgVk {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
#define FG_DECLARE(name) PFN_vk##name name = nullptr;
    FG_INSTANCE_FUNCTIONS(FG_DECLARE)
    FG_DEVICE_FUNCTIONS(FG_DECLARE)
#undef FG_DECLARE

    bool load_instance(VkInstance instance);
    bool load_device(VkDevice device);
};

#endif
