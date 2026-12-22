#ifndef PS5T_FG_OUTPUT_H
#define PS5T_FG_OUTPUT_H

#include "fg_core.h"

#include <android/native_window.h>
#include <vulkan/vulkan_android.h>

#include <array>
#include <vector>

class FgOutput {
public:
    explicit FgOutput(FgCore &core) : core_(core) {}
    ~FgOutput();

    enum class Shown { yes, skipped, failed };

    bool open(ANativeWindow *window);
    void close();
    bool rebuild();
    Shown show(FgPicture which, uint64_t at_ns);
    bool timed() const { return timed_; }

private:
    void free_chain();

    FgCore &core_;
    PFN_vkCreateAndroidSurfaceKHR create_surface_ = nullptr;
    PFN_vkDestroySurfaceKHR destroy_surface_ = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR surface_support_ = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR surface_capabilities_ = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR surface_formats_ = nullptr;
    PFN_vkCreateSwapchainKHR create_chain_ = nullptr;
    PFN_vkDestroySwapchainKHR destroy_chain_ = nullptr;
    PFN_vkGetSwapchainImagesKHR chain_images_ = nullptr;
    PFN_vkAcquireNextImageKHR acquire_ = nullptr;
    PFN_vkQueuePresentKHR present_ = nullptr;
    ANativeWindow *window_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR chain_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
    std::vector<VkImage> images_;
    std::vector<VkSemaphore> drawn_;
    std::array<VkSemaphore, 8> acquired_{};
    uint32_t next_acquired_ = 0;
    uint32_t present_id_ = 0;
    bool timed_ = false;
};

#endif
