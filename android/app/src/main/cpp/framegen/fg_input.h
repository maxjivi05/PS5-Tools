#ifndef PS5T_FG_INPUT_H
#define PS5T_FG_INPUT_H

#include "fg_core.h"

#include <android/hardware_buffer.h>
#include <media/NdkImageReader.h>
#include <vulkan/vulkan_android.h>

#include <condition_variable>
#include <mutex>
#include <vector>

class FgInput {
public:
    explicit FgInput(FgCore &core) : core_(core) {}
    ~FgInput();

    struct Frame {
        AImage *image = nullptr;
        FgSource source;
        uint32_t width = 0;
        uint32_t height = 0;
        int64_t timestamp = 0;
        int waiting = 0;
    };

    enum class Next { none, frame, failed };

    bool open(uint32_t width, uint32_t height);
    void close();
    ANativeWindow *window() const { return window_; }
    Next next(int timeout_ms, Frame *frame);
    void done(Frame &frame);

private:
    struct Import {
        AHardwareBuffer *buffer = nullptr;
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        uint64_t used = 0;
    };

    static constexpr int kImages = 4;
    static constexpr size_t kImports = 16;

    static void available(void *context, AImageReader *reader);
    const Import *import(AHardwareBuffer *buffer, const AHardwareBuffer_Desc &desc);
    bool match_format(const VkAndroidHardwareBufferFormatPropertiesANDROID &format);
    void free_import(Import &import);
    void free_imports();
    void free_conversion();

    FgCore &core_;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID properties_ = nullptr;
    AImageReader *reader_ = nullptr;
    ANativeWindow *window_ = nullptr;
    std::mutex lock_;
    std::condition_variable arrived_;
    int waiting_ = 0;
    uint64_t external_format_ = 0;
    VkFormat known_format_ = VK_FORMAT_UNDEFINED;
    VkSamplerYcbcrConversion conversion_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    std::vector<Import> imports_;
    uint64_t clock_ = 0;
};

#endif
