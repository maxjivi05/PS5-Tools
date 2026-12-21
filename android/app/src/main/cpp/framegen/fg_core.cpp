#include "fg_core.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

const uint32_t convert_code[] = {
#include "fg_convert.inc"
};

const uint32_t thumb_code[] = {
#include "fg_thumb.inc"
};

constexpr uint64_t kPatience = 1000000000ull;

struct ConvertPush {
    float origin[2];
    float span[2];
    int32_t size[2];
};

}

FgCore::~FgCore()
{
    close();
}

bool FgCore::has(const char *extension) const
{
    return std::find(extensions_.begin(), extensions_.end(), extension) != extensions_.end();
}

bool FgCore::open(PFN_vkGetInstanceProcAddr loader, const std::vector<const char *> &instance_extensions, const std::vector<const char *> &required,
                  const std::vector<const char *> &optional, uint32_t adapter)
{
    vk.GetInstanceProcAddr = loader;
    auto version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(loader(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    auto create = reinterpret_cast<PFN_vkCreateInstance>(loader(VK_NULL_HANDLE, "vkCreateInstance"));
    uint32_t loader_version = 0;
    if (!version || !create || version(&loader_version) != VK_SUCCESS || loader_version < VK_API_VERSION_1_3)
        return false;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "PS5-Tools";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<uint32_t>(instance_extensions.size());
    info.ppEnabledExtensionNames = instance_extensions.data();
    if (create(&info, nullptr, &instance) != VK_SUCCESS)
        return false;
    if (!vk.load_instance(instance))
        return false;
    uint32_t count = 0;
    vk.EnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> found(count);
    if (count <= adapter || vk.EnumeratePhysicalDevices(instance, &count, found.data()) < 0)
        return false;
    physical = found[adapter];
    return open_device(required, optional);
}

bool FgCore::open_device(const std::vector<const char *> &required, const std::vector<const char *> &optional)
{
    VkPhysicalDeviceVulkan13Properties p13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
    VkPhysicalDeviceVulkan11Properties p11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES, &p13};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p11};
    vk.GetPhysicalDeviceProperties2(physical, &properties);
    if (properties.properties.apiVersion < VK_API_VERSION_1_3)
        return false;
    adapter_name = properties.properties.deviceName;

    uint32_t count = 0;
    vk.EnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> offered(count);
    vk.EnumerateDeviceExtensionProperties(physical, nullptr, &count, offered.data());
    auto offers = [&](const char *name) {
        return std::any_of(offered.begin(), offered.end(), [&](const VkExtensionProperties &e) { return strcmp(e.extensionName, name) == 0; });
    };
    std::vector<const char *> names;
    for (const char *name : required) {
        if (!offers(name))
            return false;
        names.push_back(name);
    }
    for (const char *name : optional)
        if (offers(name))
            names.push_back(name);
    extensions_.assign(names.begin(), names.end());

    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f13};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
    vk.GetPhysicalDeviceFeatures2(physical, &features);
    if (!f13.synchronization2 || !f11.samplerYcbcrConversion || !features.features.shaderStorageImageExtendedFormats)
        return false;

    vk.GetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vk.GetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    const VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    auto match = std::find_if(families.begin(), families.end(), [&](const VkQueueFamilyProperties &f) { return (f.queueFlags & needed) == needed; });
    if (match == families.end())
        return false;
    family = static_cast<uint32_t>(match - families.begin());

    VkPhysicalDeviceVulkan13Features want13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    want13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan11Features want11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &want13};
    want11.samplerYcbcrConversion = VK_TRUE;
    VkPhysicalDeviceFeatures2 want{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &want11};
    want.features.shaderStorageImageExtendedFormats = VK_TRUE;
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queues.queueFamilyIndex = family;
    queues.queueCount = 1;
    queues.pQueuePriorities = &priority;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &want};
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queues;
    info.enabledExtensionCount = static_cast<uint32_t>(names.size());
    info.ppEnabledExtensionNames = names.data();
    if (vk.CreateDevice(physical, &info, nullptr, &device) != VK_SUCCESS)
        return false;
    if (!vk.load_device(device))
        return false;
    vk.GetDeviceQueue(device, family, 0, &queue);
    vk.GetPhysicalDeviceMemoryProperties(physical, &memory_);

    capabilities_.effective_api_version = VK_API_VERSION_1_3;
    capabilities_.synchronization2_enabled = true;
    capabilities_.shader_storage_image_extended_formats_enabled = true;
    capabilities_.subgroup_size = p11.subgroupSize;
    capabilities_.subgroup_min_size = p13.minSubgroupSize;
    capabilities_.subgroup_max_size = p13.maxSubgroupSize;
    capabilities_.subgroup_supported_stages = p11.subgroupSupportedStages;
    capabilities_.subgroup_supported_operations = p11.subgroupSupportedOperations;

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = family;
    if (vk.CreateCommandPool(device, &pool, nullptr, &pool_) != VK_SUCCESS)
        return false;
    for (Slot &slot : slots_) {
        VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commands.commandPool = pool_;
        commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commands.commandBufferCount = 1;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vk.AllocateCommandBuffers(device, &commands, &slot.commands) != VK_SUCCESS || vk.CreateFence(device, &fence, nullptr, &slot.fence) != VK_SUCCESS)
            return false;
    }
    VkSamplerCreateInfo linear{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    linear.magFilter = linear.minFilter = VK_FILTER_LINEAR;
    linear.addressModeU = linear.addressModeV = linear.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vk.CreateSampler(device, &linear, nullptr, &linear_) != VK_SUCCESS)
        return false;
    return make_cells() && make_pass(thumb_, thumb_code, sizeof(thumb_code), linear_, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0);
}

void FgCore::close()
{
    if (device) {
        if (vk.DeviceWaitIdle)
            vk.DeviceWaitIdle(device);
        interpolator_.reset();
        if (pool_) {
            free_images();
            free_pass(convert_);
            free_pass(thumb_);
            if (linear_)
                vk.DestroySampler(device, linear_, nullptr);
            if (cells_)
                vk.DestroyBuffer(device, cells_, nullptr);
            if (cells_memory_)
                vk.FreeMemory(device, cells_memory_, nullptr);
            for (Slot &slot : slots_)
                if (slot.fence)
                    vk.DestroyFence(device, slot.fence, nullptr);
            vk.DestroyCommandPool(device, pool_, nullptr);
        }
        if (vk.DestroyDevice)
            vk.DestroyDevice(device, nullptr);
    }
    if (instance && vk.DestroyInstance)
        vk.DestroyInstance(instance, nullptr);
    pool_ = VK_NULL_HANDLE;
    linear_ = VK_NULL_HANDLE;
    cells_ = VK_NULL_HANDLE;
    cells_memory_ = VK_NULL_HANDLE;
    cells_data_ = nullptr;
    slots_ = {};
    device = VK_NULL_HANDLE;
    instance = VK_NULL_HANDLE;
}

uint32_t FgCore::memory_type(uint32_t bits, VkMemoryPropertyFlags flags) const
{
    for (uint32_t i = 0; i < memory_.memoryTypeCount; i++)
        if ((bits >> i & 1) && (memory_.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    return UINT32_MAX;
}

bool FgCore::make_cells()
{
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = kColumns * kRows * sizeof(uint32_t);
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (vk.CreateBuffer(device, &info, nullptr, &cells_) != VK_SUCCESS)
        return false;
    VkMemoryRequirements needs;
    vk.GetBufferMemoryRequirements(device, cells_, &needs);
    const VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = memory_type(needs.memoryTypeBits, coherent | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (type == UINT32_MAX)
        type = memory_type(needs.memoryTypeBits, coherent);
    if (type == UINT32_MAX)
        return false;
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = needs.size;
    memory.memoryTypeIndex = type;
    void *mapped = nullptr;
    if (vk.AllocateMemory(device, &memory, nullptr, &cells_memory_) != VK_SUCCESS || vk.BindBufferMemory(device, cells_, cells_memory_, 0) != VK_SUCCESS ||
        vk.MapMemory(device, cells_memory_, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
        return false;
    cells_data_ = static_cast<const uint32_t *>(mapped);
    return true;
}

bool FgCore::make_pass(Pass &pass, const uint32_t *code, size_t bytes, VkSampler sampler, VkDescriptorType output, uint32_t push_bytes)
{
    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &sampler};
    bindings[1] = {1, output, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = 2;
    layout.pBindings = bindings;
    if (vk.CreateDescriptorSetLayout(device, &layout, nullptr, &pass.set_layout) != VK_SUCCESS)
        return false;
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes};
    VkPipelineLayoutCreateInfo pipeline_layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout.setLayoutCount = 1;
    pipeline_layout.pSetLayouts = &pass.set_layout;
    pipeline_layout.pushConstantRangeCount = push_bytes ? 1 : 0;
    pipeline_layout.pPushConstantRanges = &push;
    if (vk.CreatePipelineLayout(device, &pipeline_layout, nullptr, &pass.layout) != VK_SUCCESS)
        return false;
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = bytes;
    module_info.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    if (vk.CreateShaderModule(device, &module_info, nullptr, &module) != VK_SUCCESS)
        return false;
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
    pipeline.layout = pass.layout;
    VkResult made = vk.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pass.pipeline);
    vk.DestroyShaderModule(device, module, nullptr);
    if (made != VK_SUCCESS)
        return false;
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}, {output, 1}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    if (vk.CreateDescriptorPool(device, &pool, nullptr, &pass.pool) != VK_SUCCESS)
        return false;
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool = pass.pool;
    set.descriptorSetCount = 1;
    set.pSetLayouts = &pass.set_layout;
    return vk.AllocateDescriptorSets(device, &set, &pass.set) == VK_SUCCESS;
}

void FgCore::free_pass(Pass &pass)
{
    if (pass.pool)
        vk.DestroyDescriptorPool(device, pass.pool, nullptr);
    if (pass.pipeline)
        vk.DestroyPipeline(device, pass.pipeline, nullptr);
    if (pass.layout)
        vk.DestroyPipelineLayout(device, pass.layout, nullptr);
    if (pass.set_layout)
        vk.DestroyDescriptorSetLayout(device, pass.set_layout, nullptr);
    pass = {};
}

bool FgCore::use_sampler(VkSampler sampler)
{
    vk.DeviceWaitIdle(device);
    free_pass(convert_);
    return make_pass(convert_, convert_code, sizeof(convert_code), sampler, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sizeof(ConvertPush));
}

bool FgCore::make_image(FgImage &image)
{
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = kFormat;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (vk.CreateImage(device, &info, nullptr, &image.image) != VK_SUCCESS)
        return false;
    VkMemoryRequirements needs;
    vk.GetImageMemoryRequirements(device, image.image, &needs);
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = needs.size;
    memory.memoryTypeIndex = memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory.memoryTypeIndex == UINT32_MAX || vk.AllocateMemory(device, &memory, nullptr, &image.memory) != VK_SUCCESS ||
        vk.BindImageMemory(device, image.image, image.memory, 0) != VK_SUCCESS)
        return false;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = kFormat;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return vk.CreateImageView(device, &view, nullptr, &image.view) == VK_SUCCESS;
}

void FgCore::free_image(FgImage &image)
{
    if (image.view)
        vk.DestroyImageView(device, image.view, nullptr);
    if (image.image)
        vk.DestroyImage(device, image.image, nullptr);
    if (image.memory)
        vk.FreeMemory(device, image.memory, nullptr);
    image = {};
}

void FgCore::free_images()
{
    for (FgImage &image : reals_)
        free_image(image);
    free_image(generated_);
}

bool FgCore::resize(uint32_t to_width, uint32_t to_height)
{
    vk.DeviceWaitIdle(device);
    free_images();
    width = to_width;
    height = to_height;
    previous_ = current_ = incoming_ = -1;
    for (FgImage &image : reals_)
        if (!make_image(image))
            return false;
    if (!make_image(generated_))
        return false;
    zerofg::CreateInfo info;
    info.vulkan = {instance, physical, device, vk.GetInstanceProcAddr, nullptr};
    info.mode = zerofg::Mode::kReallyZero;
    info.capabilities = capabilities_;
    info.frame_context_count = kContexts;
    for (;;) {
        if (!interpolator_) {
            info.backend = backend_;
            interpolator_ = zerofg::Interpolator::Create(info);
        }
        if (interpolator_ && interpolator_->Resize(width, height, kFormat, kFormat) == zerofg::Status::kSuccess)
            return true;
        interpolator_.reset();
        if (backend_ == zerofg::Backend::kCompat)
            return false;
        backend_ = zerofg::Backend::kCompat;
    }
}

bool FgCore::wait(Slot &slot, uint64_t timeout_ns)
{
    if (!slot.pending)
        return true;
    if (vk.WaitForFences(device, 1, &slot.fence, VK_TRUE, timeout_ns) != VK_SUCCESS)
        return false;
    slot.pending = false;
    return true;
}

VkCommandBuffer FgCore::begin()
{
    Slot &slot = slots_[next_slot_];
    if (!wait(slot, kPatience))
        return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    return vk.BeginCommandBuffer(slot.commands, &info) == VK_SUCCESS ? slot.commands : VK_NULL_HANDLE;
}

bool FgCore::submit(VkCommandBuffer commands, VkSemaphore wait_for, VkSemaphore signal, VkFence *fence)
{
    Slot &slot = slots_[next_slot_];
    if (commands != slot.commands || vk.EndCommandBuffer(commands) != VK_SUCCESS || vk.ResetFences(device, 1, &slot.fence) != VK_SUCCESS)
        return false;
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.waitSemaphoreCount = wait_for ? 1 : 0;
    info.pWaitSemaphores = &wait_for;
    info.pWaitDstStageMask = &stage;
    info.commandBufferCount = 1;
    info.pCommandBuffers = &commands;
    info.signalSemaphoreCount = signal ? 1 : 0;
    info.pSignalSemaphores = &signal;
    if (vk.QueueSubmit(queue, 1, &info, slot.fence) != VK_SUCCESS)
        return false;
    slot.pending = true;
    if (fence)
        *fence = slot.fence;
    next_slot_ = (next_slot_ + 1) % kSlots;
    return true;
}

void FgCore::to_layout(VkCommandBuffer commands, FgImage &image, VkImageLayout layout, VkPipelineStageFlags stage, VkAccessFlags access, bool write)
{
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = image.access;
    barrier.dstAccessMask = access;
    barrier.oldLayout = write ? VK_IMAGE_LAYOUT_UNDEFINED : image.layout;
    barrier.newLayout = layout;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk.CmdPipelineBarrier(commands, image.stage, stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    image.layout = layout;
    image.stage = stage;
    image.access = access;
}

FgImage *FgCore::picture(FgPicture which)
{
    if (which == FgPicture::generated)
        return generated_.image ? &generated_ : nullptr;
    return current_ >= 0 ? &reals_[current_] : nullptr;
}

bool FgCore::ingest(const FgSource &source, FgChange *change)
{
    if (!convert_.set || !interpolator_)
        return false;
    for (int i = 0; i < 3; i++)
        if (i != previous_ && i != current_)
            incoming_ = i;
    FgImage &target = reals_[incoming_];
    const uint32_t index = next_slot_;
    VkCommandBuffer commands = begin();
    if (!commands)
        return false;
    VkDescriptorImageInfo from{VK_NULL_HANDLE, source.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo into{VK_NULL_HANDLE, target.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo seen{VK_NULL_HANDLE, target.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo cells{cells_, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[4]{};
    for (VkWriteDescriptorSet &write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.descriptorCount = 1;
    }
    writes[0].dstSet = writes[1].dstSet = convert_.set;
    writes[2].dstSet = writes[3].dstSet = thumb_.set;
    writes[1].dstBinding = writes[3].dstBinding = 1;
    writes[0].descriptorType = writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pImageInfo = &from;
    writes[1].pImageInfo = &into;
    writes[2].pImageInfo = &seen;
    writes[3].pBufferInfo = &cells;
    vk.UpdateDescriptorSets(device, 4, writes, 0, nullptr);

    VkImageMemoryBarrier shared{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    shared.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    shared.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    shared.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    shared.srcQueueFamilyIndex = source.foreign ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_IGNORED;
    shared.dstQueueFamilyIndex = source.foreign ? family : VK_QUEUE_FAMILY_IGNORED;
    shared.image = source.image;
    shared.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &shared);
    to_layout(commands, target, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, true);

    ConvertPush push{{source.left, source.top},
                     {source.right - source.left, source.bottom - source.top},
                     {static_cast<int32_t>(width), static_cast<int32_t>(height)}};
    vk.CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, convert_.pipeline);
    vk.CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, convert_.layout, 0, 1, &convert_.set, 0, nullptr);
    vk.CmdPushConstants(commands, convert_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vk.CmdDispatch(commands, (width + 7) / 8, (height + 7) / 8, 1);

    std::swap(shared.srcQueueFamilyIndex, shared.dstQueueFamilyIndex);
    shared.srcAccessMask = 0;
    shared.dstAccessMask = 0;
    shared.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    shared.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    vk.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &shared);
    to_layout(commands, target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);

    vk.CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, thumb_.pipeline);
    vk.CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, thumb_.layout, 0, 1, &thumb_.set, 0, nullptr);
    vk.CmdDispatch(commands, kColumns / 8, kRows / 8, 1);
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    vk.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
    if (!submit(commands, VK_NULL_HANDLE, VK_NULL_HANDLE, nullptr) || !wait(slots_[index], kPatience))
        return false;
    thumbs_[incoming_].assign(cells_data_, cells_data_ + kColumns * kRows);
    *change = compare();
    return true;
}

FgChange FgCore::compare() const
{
    FgChange change;
    if (current_ < 0)
        return change;
    const std::vector<uint32_t> &now = thumbs_[incoming_];
    const std::vector<uint32_t> &before = thumbs_[current_];
    constexpr int kBins = 32;
    int bins[kBins]{};
    uint64_t sum = 0;
    uint32_t peak = 0;
    for (size_t i = 0; i < now.size(); i++) {
        const uint32_t apart = now[i] > before[i] ? now[i] - before[i] : before[i] - now[i];
        sum += apart;
        peak = std::max(peak, apart);
        bins[now[i] * kBins >> 16]++;
        bins[before[i] * kBins >> 16]--;
    }
    int moved = 0;
    for (int bin : bins)
        moved += std::abs(bin);
    change.mean = static_cast<float>(static_cast<double>(sum) / static_cast<double>(now.size()) / 65535.0);
    change.peak = static_cast<float>(peak) / 65535.0f;
    change.histogram = static_cast<float>(moved) / 2.0f / static_cast<float>(now.size());
    return change;
}

void FgCore::accept()
{
    if (incoming_ < 0)
        return;
    previous_ = current_;
    current_ = incoming_;
    incoming_ = -1;
    reals_[current_].sequence = ++sequence_;
}

FgResult FgCore::generate(uint64_t timeout_ns)
{
    if (previous_ < 0 || current_ < 0 || !interpolator_)
        return FgResult::failed;
    const uint32_t context = next_context_;
    if (context_slot_[context] >= 0 && !wait(slots_[context_slot_[context]], kPatience))
        return FgResult::failed;
    const uint32_t index = next_slot_;
    VkCommandBuffer commands = begin();
    if (!commands)
        return FgResult::failed;
    auto wrap = [&](const FgImage &image) {
        zerofg::Image out;
        out.image = image.image;
        out.view = image.view;
        out.layout = image.layout;
        out.format = kFormat;
        out.width = width;
        out.height = height;
        out.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        out.creation_facts_known = true;
        out.sequence = image.sequence;
        return out;
    };
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    to_layout(commands, reals_[previous_], read, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);
    to_layout(commands, reals_[current_], read, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);
    to_layout(commands, generated_, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, true);
    if (interpolator_->Interpolate(commands, context, wrap(reals_[previous_]), wrap(reals_[current_]), 0.5f, wrap(generated_)) != zerofg::Status::kSuccess)
        return FgResult::failed;
    if (!submit(commands, VK_NULL_HANDLE, VK_NULL_HANDLE, nullptr))
        return FgResult::failed;
    context_slot_[context] = static_cast<int>(index);
    next_context_ = (next_context_ + 1) % kContexts;
    Slot &slot = slots_[index];
    const VkResult done = vk.WaitForFences(device, 1, &slot.fence, VK_TRUE, timeout_ns);
    if (done == VK_TIMEOUT)
        return FgResult::late;
    if (done != VK_SUCCESS)
        return FgResult::failed;
    slot.pending = false;
    return FgResult::ok;
}
