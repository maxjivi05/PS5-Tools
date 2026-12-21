#include "fg_lsfg.h"
#include "lsfg4_chain.hpp"
#include "lsfg_chain.hpp"
#include "lsfg_shaders.hpp"

namespace {

constexpr float kFlow3 = 0.8f;
constexpr float kFlow4 = 0.5f;

}

FgLsfg::FgLsfg() = default;
FgLsfg::~FgLsfg() = default;

bool FgLsfg::open(const FgVk &vk, VkInstance instance, VkPhysicalDevice physical, VkDevice device, bool half, bool gather, const std::string &cache)
{
    vk_ = &vk;
    if (!lsfgVkdInit(vk.GetInstanceProcAddr, instance))
        return false;
    device_ = lsfg::Device(device, physical, half, gather);
    shaders_ = std::make_unique<lsfg::LsfgShaders>(device_, cache);
    return shaders_->HasLsfg3() || shaders_->HasLsfg4();
}

bool FgLsfg::resize(uint32_t width, uint32_t height)
{
    chain3_.reset();
    chain4_.reset();
    extent_ = {width, height};
    count_ = 0;
    if (shaders_->HasLsfg4() && !failed4_) {
        chain4_ = std::make_unique<lsfg::Lsfg4Chain>(device_, *shaders_, extent_, kFormat, kFlow4);
        if (chain4_->Valid())
            return true;
        chain4_.reset();
        failed4_ = true;
    }
    if (!shaders_->HasLsfg3())
        return false;
    chain3_ = std::make_unique<lsfg::LsfgChain>(device_, *shaders_, extent_, kFormat, kFlow3);
    return chain3_->Valid();
}

void FgLsfg::analyse(VkCommandBuffer commands, VkImage picture)
{
    count_++;
    lsfg::LsfgImage &input = chain4_ ? chain4_->Input(count_) : chain3_->Input(count_);
    const uint32_t layer = chain4_ ? chain4_->InputLayer(count_) : 0;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = input.Handle();
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
    vk_->CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkImageCopy area{};
    area.srcSubresource = area.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    area.dstSubresource.baseArrayLayer = layer;
    area.extent = {extent_.width, extent_.height, 1};
    vk_->CmdCopyImage(commands, picture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, input.Handle(), VK_IMAGE_LAYOUT_GENERAL, 1, &area);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    vk_->CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    input.SetLayout(VK_IMAGE_LAYOUT_GENERAL);
    if (chain4_)
        chain4_->DispatchShared(commands, count_);
    else
        chain3_->DispatchShared(commands, count_);
}

bool FgLsfg::generate(VkCommandBuffer commands, uint32_t slot, float phase, VkImage image, VkImageView view)
{
    if (chain4_) {
        chain4_->SetPhase(slot, phase);
        return chain4_->SetTarget(device_, slot, view) && chain4_->DispatchGeneration(commands, count_, slot, image, extent_);
    }
    chain3_->SetPhase(slot, phase);
    chain3_->SetTarget(device_, slot, view);
    chain3_->DispatchGeneration(commands, count_, slot, image, extent_);
    return true;
}

uint32_t FgLsfg::warmup() const
{
    return chain4_ ? 1 : 2;
}

FgModel FgLsfg::model() const
{
    return chain4_ ? FgModel::lsfg4 : chain3_ ? FgModel::lsfg3 : FgModel::none;
}
