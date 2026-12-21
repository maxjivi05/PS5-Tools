#include "fg_output.h"

#include <algorithm>

FgOutput::~FgOutput()
{
    close();
}

bool FgOutput::open(ANativeWindow *window)
{
    const FgVk &vk = core_.vk;
#define FG_INSTANCE(member, name) member = reinterpret_cast<PFN_vk##name>(vk.GetInstanceProcAddr(core_.instance, "vk" #name))
#define FG_DEVICE(member, name) member = reinterpret_cast<PFN_vk##name>(vk.GetDeviceProcAddr(core_.device, "vk" #name))
    FG_INSTANCE(create_surface_, CreateAndroidSurfaceKHR);
    FG_INSTANCE(destroy_surface_, DestroySurfaceKHR);
    FG_INSTANCE(surface_support_, GetPhysicalDeviceSurfaceSupportKHR);
    FG_INSTANCE(surface_capabilities_, GetPhysicalDeviceSurfaceCapabilitiesKHR);
    FG_INSTANCE(surface_formats_, GetPhysicalDeviceSurfaceFormatsKHR);
    FG_DEVICE(create_chain_, CreateSwapchainKHR);
    FG_DEVICE(destroy_chain_, DestroySwapchainKHR);
    FG_DEVICE(chain_images_, GetSwapchainImagesKHR);
    FG_DEVICE(acquire_, AcquireNextImageKHR);
    FG_DEVICE(present_, QueuePresentKHR);
#undef FG_INSTANCE
#undef FG_DEVICE
    if (!create_surface_ || !destroy_surface_ || !surface_support_ || !surface_capabilities_ || !surface_formats_ || !create_chain_ || !destroy_chain_ ||
        !chain_images_ || !acquire_ || !present_)
        return false;
    ANativeWindow_acquire(window);
    window_ = window;
    VkAndroidSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    info.window = window;
    if (create_surface_(core_.instance, &info, nullptr, &surface_) != VK_SUCCESS)
        return false;
    VkBool32 supported = VK_FALSE;
    if (surface_support_(core_.physical, core_.family, surface_, &supported) != VK_SUCCESS || !supported)
        return false;
    for (VkSemaphore &semaphore : acquired_) {
        VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vk.CreateSemaphore(core_.device, &semaphore_info, nullptr, &semaphore) != VK_SUCCESS)
            return false;
    }
    timed_ = core_.has(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    return rebuild();
}

void FgOutput::free_chain()
{
    core_.vk.DeviceWaitIdle(core_.device);
    for (VkSemaphore semaphore : drawn_)
        core_.vk.DestroySemaphore(core_.device, semaphore, nullptr);
    drawn_.clear();
    images_.clear();
    if (chain_)
        destroy_chain_(core_.device, chain_, nullptr);
    chain_ = VK_NULL_HANDLE;
}

void FgOutput::close()
{
    if (core_.device && window_) {
        free_chain();
        for (VkSemaphore &semaphore : acquired_)
            if (semaphore)
                core_.vk.DestroySemaphore(core_.device, semaphore, nullptr);
        acquired_ = {};
        if (surface_)
            destroy_surface_(core_.instance, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (window_)
        ANativeWindow_release(window_);
    window_ = nullptr;
}

bool FgOutput::rebuild()
{
    free_chain();
    VkSurfaceCapabilitiesKHR limits;
    if (surface_capabilities_(core_.physical, surface_, &limits) != VK_SUCCESS || !(limits.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return false;
    uint32_t count = 0;
    surface_formats_(core_.physical, surface_, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    if (!count || surface_formats_(core_.physical, surface_, &count, formats.data()) < 0)
        return false;
    auto format = std::find_if(formats.begin(), formats.end(), [](const VkSurfaceFormatKHR &f) {
        return f.format == VK_FORMAT_R8G8B8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    });
    if (format == formats.end())
        return false;
    extent_.width = std::clamp(core_.width, limits.minImageExtent.width, limits.maxImageExtent.width);
    extent_.height = std::clamp(core_.height, limits.minImageExtent.height, limits.maxImageExtent.height);
    const uint32_t wanted = std::max(limits.minImageCount + 3, 6u);
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface_;
    info.minImageCount = limits.maxImageCount ? std::min(wanted, limits.maxImageCount) : wanted;
    info.imageFormat = format->format;
    info.imageColorSpace = format->colorSpace;
    info.imageExtent = extent_;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.preTransform =
        (limits.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : limits.currentTransform;
    info.compositeAlpha = (limits.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                                                                            : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    if (create_chain_(core_.device, &info, nullptr, &chain_) != VK_SUCCESS)
        return false;
    if (chain_images_(core_.device, chain_, &count, nullptr) != VK_SUCCESS)
        return false;
    images_.resize(count);
    if (chain_images_(core_.device, chain_, &count, images_.data()) != VK_SUCCESS)
        return false;
    for (uint32_t i = 0; i < count; i++) {
        VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore semaphore = VK_NULL_HANDLE;
        if (core_.vk.CreateSemaphore(core_.device, &semaphore_info, nullptr, &semaphore) != VK_SUCCESS)
            return false;
        drawn_.push_back(semaphore);
    }
    return true;
}

FgOutput::Shown FgOutput::show(FgPicture which, uint64_t at_ns)
{
    constexpr uint64_t kPatience = 100000000ull;
    FgImage *picture = core_.picture(which);
    if (!picture || !chain_)
        return Shown::failed;
    const VkSemaphore acquired = acquired_[next_acquired_];
    uint32_t index = 0;
    VkResult got = acquire_(core_.device, chain_, kPatience, acquired, VK_NULL_HANDLE, &index);
    if (got == VK_ERROR_OUT_OF_DATE_KHR) {
        if (!rebuild())
            return Shown::failed;
        got = acquire_(core_.device, chain_, kPatience, acquired, VK_NULL_HANDLE, &index);
    }
    if (got == VK_TIMEOUT || got == VK_NOT_READY)
        return Shown::skipped;
    if (got != VK_SUCCESS && got != VK_SUBOPTIMAL_KHR)
        return Shown::failed;
    next_acquired_ = (next_acquired_ + 1) % acquired_.size();
    VkCommandBuffer commands = core_.begin();
    if (!commands)
        return Shown::failed;
    core_.to_layout(commands, *picture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, false);
    FgImage target;
    target.image = images_[index];
    target.stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    core_.to_layout(commands, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, true);
    VkImageBlit area{};
    area.srcSubresource = area.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    area.srcOffsets[1] = {static_cast<int32_t>(core_.width), static_cast<int32_t>(core_.height), 1};
    area.dstOffsets[1] = {static_cast<int32_t>(extent_.width), static_cast<int32_t>(extent_.height), 1};
    core_.vk.CmdBlitImage(commands, picture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &area,
                          VK_FILTER_LINEAR);
    core_.to_layout(commands, target, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, false);
    if (!core_.submit(commands, acquired, drawn_[index], nullptr))
        return Shown::failed;
    VkPresentTimeGOOGLE time{++present_id_, at_ns};
    VkPresentTimesInfoGOOGLE times{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE, nullptr, 1, &time};
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, timed_ && at_ns ? &times : nullptr};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &drawn_[index];
    info.swapchainCount = 1;
    info.pSwapchains = &chain_;
    info.pImageIndices = &index;
    const VkResult presented = present_(core_.queue, &info);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR)
        return rebuild() ? Shown::skipped : Shown::failed;
    return presented == VK_SUCCESS || presented == VK_SUBOPTIMAL_KHR ? Shown::yes : Shown::failed;
}
