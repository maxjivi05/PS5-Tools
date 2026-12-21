#include "fg_input.h"

#include <algorithm>
#include <chrono>

FgInput::~FgInput()
{
    close();
}

void FgInput::available(void *context, AImageReader *)
{
    auto *self = static_cast<FgInput *>(context);
    std::lock_guard<std::mutex> hold(self->lock_);
    self->waiting_++;
    self->arrived_.notify_one();
}

bool FgInput::open(uint32_t width, uint32_t height)
{
    properties_ = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        core_.vk.GetDeviceProcAddr(core_.device, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (!properties_)
        return false;
    if (AImageReader_newWithUsage(static_cast<int32_t>(width), static_cast<int32_t>(height), AIMAGE_FORMAT_PRIVATE,
                                  AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, kImages, &reader_) != AMEDIA_OK)
        return false;
    AImageReader_ImageListener listener{this, available};
    return AImageReader_setImageListener(reader_, &listener) == AMEDIA_OK && AImageReader_getWindow(reader_, &window_) == AMEDIA_OK && window_;
}

void FgInput::close()
{
    if (reader_)
        AImageReader_delete(reader_);
    reader_ = nullptr;
    window_ = nullptr;
    if (properties_) {
        core_.vk.DeviceWaitIdle(core_.device);
        free_imports();
        free_conversion();
        properties_ = nullptr;
    }
}

void FgInput::free_import(Import &import)
{
    if (import.view)
        core_.vk.DestroyImageView(core_.device, import.view, nullptr);
    if (import.image)
        core_.vk.DestroyImage(core_.device, import.image, nullptr);
    if (import.memory)
        core_.vk.FreeMemory(core_.device, import.memory, nullptr);
    if (import.buffer)
        AHardwareBuffer_release(import.buffer);
    import = {};
}

void FgInput::free_imports()
{
    for (Import &import : imports_)
        free_import(import);
    imports_.clear();
}

void FgInput::free_conversion()
{
    if (sampler_)
        core_.vk.DestroySampler(core_.device, sampler_, nullptr);
    if (conversion_)
        core_.vk.DestroySamplerYcbcrConversion(core_.device, conversion_, nullptr);
    sampler_ = VK_NULL_HANDLE;
    conversion_ = VK_NULL_HANDLE;
}

bool FgInput::match_format(const VkAndroidHardwareBufferFormatPropertiesANDROID &format)
{
    if (sampler_ && external_format_ == format.externalFormat && known_format_ == format.format)
        return true;
    core_.vk.DeviceWaitIdle(core_.device);
    free_imports();
    free_conversion();
    const bool rgb = format.format == VK_FORMAT_R8G8B8A8_UNORM || format.format == VK_FORMAT_R8G8B8_UNORM || format.format == VK_FORMAT_R5G6B5_UNORM_PACK16;
    const bool linear = (format.formatFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_YCBCR_CONVERSION_LINEAR_FILTER_BIT) != 0;
    const VkFilter filter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    VkExternalFormatANDROID external{VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID, nullptr, format.externalFormat};
    VkSamplerYcbcrConversionCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO};
    info.pNext = format.format == VK_FORMAT_UNDEFINED ? &external : nullptr;
    info.format = format.format;
    info.ycbcrModel = rgb ? VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY : VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709;
    info.ycbcrRange = rgb ? VK_SAMPLER_YCBCR_RANGE_ITU_FULL : VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;
    info.components = format.format == VK_FORMAT_UNDEFINED ? VkComponentMapping{} : format.samplerYcbcrConversionComponents;
    info.xChromaOffset = format.suggestedXChromaOffset;
    info.yChromaOffset = format.suggestedYChromaOffset;
    info.chromaFilter = filter;
    if (!rgb && core_.vk.CreateSamplerYcbcrConversion(core_.device, &info, nullptr, &conversion_) != VK_SUCCESS)
        return false;
    VkSamplerYcbcrConversionInfo use{VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO, nullptr, conversion_};
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, conversion_ ? &use : nullptr};
    sampler.magFilter = sampler.minFilter = filter;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (core_.vk.CreateSampler(core_.device, &sampler, nullptr, &sampler_) != VK_SUCCESS)
        return false;
    external_format_ = format.externalFormat;
    known_format_ = format.format;
    return core_.use_sampler(sampler_);
}

const FgInput::Import *FgInput::import(AHardwareBuffer *buffer, const AHardwareBuffer_Desc &desc)
{
    for (Import &known : imports_) {
        if (known.buffer == buffer) {
            known.used = ++clock_;
            return &known;
        }
    }
    VkAndroidHardwareBufferFormatPropertiesANDROID format{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID properties{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, &format};
    if (properties_(core_.device, buffer, &properties) != VK_SUCCESS || !properties.memoryTypeBits || !match_format(format))
        return nullptr;
    if (imports_.size() >= kImports) {
        auto oldest = std::min_element(imports_.begin(), imports_.end(), [](const Import &a, const Import &b) { return a.used < b.used; });
        free_import(*oldest);
        imports_.erase(oldest);
    }
    imports_.emplace_back();
    Import &made = imports_.back();
    AHardwareBuffer_acquire(buffer);
    made.buffer = buffer;
    made.used = ++clock_;

    VkExternalFormatANDROID external{VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID, nullptr, format.externalFormat};
    VkExternalMemoryImageCreateInfo shared{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    shared.pNext = format.format == VK_FORMAT_UNDEFINED ? &external : nullptr;
    shared.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &shared};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format.format;
    info.extent = {desc.width, desc.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    if (core_.vk.CreateImage(core_.device, &info, nullptr, &made.image) != VK_SUCCESS)
        return nullptr;
    VkImportAndroidHardwareBufferInfoANDROID source{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, nullptr, buffer};
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &source, made.image, VK_NULL_HANDLE};
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &dedicated};
    memory.allocationSize = properties.allocationSize;
    memory.memoryTypeIndex = static_cast<uint32_t>(__builtin_ctz(properties.memoryTypeBits));
    if (core_.vk.AllocateMemory(core_.device, &memory, nullptr, &made.memory) != VK_SUCCESS ||
        core_.vk.BindImageMemory(core_.device, made.image, made.memory, 0) != VK_SUCCESS)
        return nullptr;
    VkSamplerYcbcrConversionInfo use{VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO, nullptr, conversion_};
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, conversion_ ? &use : nullptr};
    view.image = made.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (core_.vk.CreateImageView(core_.device, &view, nullptr, &made.view) != VK_SUCCESS)
        return nullptr;
    return &made;
}

FgInput::Next FgInput::next(int timeout_ms, Frame *frame)
{
    bool behind;
    {
        std::unique_lock<std::mutex> hold(lock_);
        if (!arrived_.wait_for(hold, std::chrono::milliseconds(timeout_ms), [this] { return waiting_ > 0; }))
            return Next::none;
        behind = waiting_ > 2;
        waiting_ = behind ? 0 : waiting_ - 1;
        frame->waiting = waiting_;
    }
    const media_status_t got = behind ? AImageReader_acquireLatestImage(reader_, &frame->image) : AImageReader_acquireNextImage(reader_, &frame->image);
    if (got == AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE)
        return Next::none;
    AHardwareBuffer *buffer = nullptr;
    if (got != AMEDIA_OK || AImage_getHardwareBuffer(frame->image, &buffer) != AMEDIA_OK || !buffer) {
        done(*frame);
        return Next::failed;
    }
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(buffer, &desc);
    AImageCropRect crop{};
    if (AImage_getCropRect(frame->image, &crop) != AMEDIA_OK || crop.right <= crop.left || crop.bottom <= crop.top)
        crop = {0, 0, static_cast<int32_t>(desc.width), static_cast<int32_t>(desc.height)};
    AImage_getTimestamp(frame->image, &frame->timestamp);
    const Import *made = import(buffer, desc);
    if (!made) {
        done(*frame);
        return Next::failed;
    }
    const float across = static_cast<float>(desc.width), down = static_cast<float>(desc.height);
    frame->width = static_cast<uint32_t>(crop.right - crop.left);
    frame->height = static_cast<uint32_t>(crop.bottom - crop.top);
    frame->source = {made->image, made->view, true, static_cast<float>(crop.left) / across, static_cast<float>(crop.top) / down,
                     static_cast<float>(crop.right) / across, static_cast<float>(crop.bottom) / down};
    return Next::frame;
}

void FgInput::done(Frame &frame)
{
    if (frame.image)
        AImage_delete(frame.image);
    frame.image = nullptr;
}
