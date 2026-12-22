// LSFG 4 pass chain from ARMSX3 (github.com/ARMSX2/ARMSX3, Lsfg4Chain by jpolo1224), ported to
// DroidDeck's LSFG helpers.
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <deque>
#include <map>
#include <vector>

#include "lsfg_common.hpp"

namespace lsfg {

class LsfgShaders;

// Per real frame: 401/402 copy the frame and build the pyramid, 416-421 features per level,
// 427-431 UI detection, then per level three flow estimates in both directions, and 403.
// Per generated frame only 404, which warps the two real frames.
class Lsfg4Chain {
public:
    Lsfg4Chain(const Device& device, const LsfgShaders& shaders, VkExtent2D extent, VkFormat format,
               float flow_scale);
    ~Lsfg4Chain();

    Lsfg4Chain(const Lsfg4Chain&) = delete;
    Lsfg4Chain& operator=(const Lsfg4Chain&) = delete;

    [[nodiscard]] bool Valid() const {
        return valid;
    }

    // Where the presented frame is copied before DispatchShared of the same frame.
    [[nodiscard]] uint32_t InputLayer(uint64_t frame_count) const {
        return layered ? static_cast<uint32_t>(frame_count & 1) : 0;
    }

    [[nodiscard]] LsfgImage& Input(uint64_t frame_count) {
        if (layered) return *frames[0];
        return direct_capture ? *frames[frame_count & 1] : *input;
    }

    void DispatchShared(VkCommandBuffer cmdbuf, uint64_t frame_count);

    void SetPhase(size_t slot, float phase);

    bool SetTarget(const Device& device, size_t slot, VkImageView view);

    bool DispatchGeneration(VkCommandBuffer cmdbuf, uint64_t frame_count, size_t slot,
                            VkImage image, VkExtent2D extent);

private:
    // What a translated shader binds, in order: constants, samplers, sampled images, storage images.
    struct PassLayout {
        bool uniform;
        bool sampler0;
        bool sampler1;
        uint32_t sampled;
        uint32_t storage;
        uint32_t push = 0;
    };

    // Two descriptor sets per step: even and odd frames swap the history images.
    struct Step {
        const LsfgPass* pass{};
        std::array<VkDescriptorSet, 2> sets{};
        uint32_t groups_x{};
        uint32_t groups_y{};
        LsfgPush push{};
        bool barrier{true};
    };

    // nullptr binds the zero image, which is what an unbound D3D11 slot reads.
    struct StepImages {
        std::vector<const LsfgImage*> sampled;
        std::vector<const LsfgImage*> storage;
    };

    struct Target {
        VkImageView view{VK_NULL_HANDLE};
        std::array<VkDescriptorSet, 2> sets{};
    };

    void BuildSeparate(VkFormat format);
    void BuildLayered();
    LsfgImage* NewImage(VkExtent2D extent, VkFormat format, uint32_t layers = 1);
    void FillConstants(Buffer& buffer, float timestamp, uint32_t parity) const;
    const LsfgPass* Pass(uint32_t id);
    template <typename Bind>
    void AddStep(uint32_t id, uint32_t groups_x, uint32_t groups_y, Bind&& bind,
                 LsfgPush push = {}, bool barrier = true);
    std::array<VkDescriptorSet, 2> AllocateSets(const LsfgPass& pass);
    void WriteSet(VkDescriptorSet set, const PassLayout& layout, VkBuffer buffer,
                  const StepImages& images);
    void Initialize(VkCommandBuffer cmdbuf, uint64_t frame_count);

    [[nodiscard]] VkExtent2D FlowSize(uint32_t shift) const;
    [[nodiscard]] VkExtent2D FlowScaled(float factor) const;

    const Device* device{};
    const LsfgShaders* shaders{};
    VkDevice owner{VK_NULL_HANDLE};

    VkExtent2D extent{};
    VkExtent2D flow{};
    uint32_t levels{};
    float flow_scale{1.0f};
    bool hdr{};
    bool layered{};
    bool images_ok{true};
    bool initialized{};
    bool valid{};

    VkDescriptorPool descriptor_pool{VK_NULL_HANDLE};
    std::map<uint32_t, LsfgPass> passes;
    std::map<uint32_t, PassLayout> layouts;
    VkSampler sampler_border{VK_NULL_HANDLE};
    VkSampler sampler_clamp{VK_NULL_HANDLE};
    std::array<Buffer, 2> shared_constants;
    std::array<std::array<Buffer, 2>, LSFG_GENERATION_SLOTS> slot_constants;

    std::deque<LsfgImage> images;
    LsfgImage* input{};
    // The presented frame is copied straight into frames[], so 401 only builds the pyramid and its
    // copy stores go to the 1x1 sink.
    bool direct_capture{};
    LsfgImage* sink{};
    std::array<LsfgImage*, 2> frames{};
    LsfgImage* zero_sampled{};
    LsfgImage* zero_storage{};

    std::vector<Step> steps;

    std::vector<const LsfgImage*> generate_inputs;
    std::array<Target, LSFG_GENERATION_SLOTS> generation_targets{};
};

}
