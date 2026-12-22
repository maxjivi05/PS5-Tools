#ifndef PS5T_FG_LSFG_H
#define PS5T_FG_LSFG_H

#include "fg_vk.h"
#include "lsfg_common.hpp"

#include <memory>
#include <string>

namespace lsfg {
class LsfgShaders;
class LsfgChain;
class Lsfg4Chain;
}

enum class FgModel { none, lsfg3, lsfg4 };

class FgLsfg {
public:
    static constexpr uint32_t kPhases = lsfg::LSFG_GENERATION_SLOTS;
    static constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

    FgLsfg();
    ~FgLsfg();

    bool open(const FgVk &vk, VkInstance instance, VkPhysicalDevice physical, VkDevice device, bool half, bool gather, const std::string &cache);
    bool resize(uint32_t width, uint32_t height);
    void analyse(VkCommandBuffer commands, VkImage picture);
    bool generate(VkCommandBuffer commands, uint32_t slot, float phase, VkImage image, VkImageView view);
    uint32_t warmup() const;
    FgModel model() const;

private:
    const FgVk *vk_ = nullptr;
    lsfg::Device device_;
    std::unique_ptr<lsfg::LsfgShaders> shaders_;
    std::unique_ptr<lsfg::LsfgChain> chain3_;
    std::unique_ptr<lsfg::Lsfg4Chain> chain4_;
    bool failed4_ = false;
    VkExtent2D extent_{};
    uint64_t count_ = 0;
};

#endif
