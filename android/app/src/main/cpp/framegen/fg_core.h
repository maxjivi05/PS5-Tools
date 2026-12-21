#ifndef PS5T_FG_CORE_H
#define PS5T_FG_CORE_H

#include "fg_vk.h"
#include "zerofg/zerofg.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct FgSource {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool foreign = false;
    float left = 0.0f;
    float top = 0.0f;
    float right = 1.0f;
    float bottom = 1.0f;
};

struct FgChange {
    float mean = 1.0f;
    float peak = 1.0f;
    float histogram = 1.0f;
};

struct FgImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkAccessFlags access = 0;
    uint64_t sequence = 0;
};

enum class FgPicture { real, generated };

enum class FgResult { ok, late, failed };

class FgCore {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    static constexpr uint32_t kColumns = 128;
    static constexpr uint32_t kRows = 72;

    ~FgCore();

    bool open(PFN_vkGetInstanceProcAddr loader, const std::vector<const char *> &instance_extensions, const std::vector<const char *> &required,
              const std::vector<const char *> &optional, uint32_t adapter);
    void close();
    bool resize(uint32_t width, uint32_t height);
    bool use_sampler(VkSampler sampler);
    bool ingest(const FgSource &source, FgChange *change);
    void accept();
    FgResult generate(uint64_t timeout_ns);

    VkCommandBuffer begin();
    bool submit(VkCommandBuffer commands, VkSemaphore wait, VkSemaphore signal, VkFence *fence);
    void to_layout(VkCommandBuffer commands, FgImage &image, VkImageLayout layout, VkPipelineStageFlags stage, VkAccessFlags access, bool write);
    FgImage *picture(FgPicture which);
    uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) const;
    bool has(const char *extension) const;

    FgVk vk;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string adapter_name;

private:
    struct Slot {
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool pending = false;
    };

    struct Pass {
        VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };

    static constexpr uint32_t kSlots = 6;
    static constexpr uint32_t kContexts = 3;

    bool open_device(const std::vector<const char *> &required, const std::vector<const char *> &optional);
    bool make_image(FgImage &image);
    void free_image(FgImage &image);
    void free_images();
    bool make_cells();
    bool make_pass(Pass &pass, const uint32_t *code, size_t bytes, VkSampler sampler, VkDescriptorType output, uint32_t push_bytes);
    void free_pass(Pass &pass);
    bool wait(Slot &slot, uint64_t timeout_ns);
    FgChange compare() const;

    std::vector<std::string> extensions_;
    VkPhysicalDeviceMemoryProperties memory_{};
    zerofg::Capabilities capabilities_;
    std::unique_ptr<zerofg::Interpolator> interpolator_;
    zerofg::Backend backend_ = zerofg::Backend::kAuto;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::array<Slot, kSlots> slots_{};
    uint32_t next_slot_ = 0;
    std::array<int, kContexts> context_slot_{{-1, -1, -1}};
    uint32_t next_context_ = 0;
    std::array<FgImage, 3> reals_{};
    FgImage generated_;
    int previous_ = -1;
    int current_ = -1;
    int incoming_ = -1;
    uint64_t sequence_ = 0;
    VkSampler linear_ = VK_NULL_HANDLE;
    Pass convert_;
    Pass thumb_;
    VkBuffer cells_ = VK_NULL_HANDLE;
    VkDeviceMemory cells_memory_ = VK_NULL_HANDLE;
    const uint32_t *cells_data_ = nullptr;
    std::array<std::vector<uint32_t>, 3> thumbs_;
};

#endif
