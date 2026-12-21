#include "lsfg_spirv.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace lsfg {
namespace {

constexpr uint32_t kMagic = 0x07230203u;
constexpr uint32_t kNewestVersion = 0x00010300u;
constexpr uint32_t kMaxBound = 65536u;
constexpr size_t kHeaderWords = 5;

enum Op : uint32_t {
    OpSource = 3,
    OpName = 5,
    OpMemberName = 6,
    OpExtInstImport = 11,
    OpMemoryModel = 14,
    OpEntryPoint = 15,
    OpCapability = 17,
    OpTypeImage = 25,
    OpTypeSampler = 26,
    OpTypeSampledImage = 27,
    OpTypeArray = 28,
    OpTypeStruct = 30,
    OpTypePointer = 32,
    OpConstant = 43,
    OpFunction = 54,
    OpVariable = 59,
    OpLoad = 61,
    OpAccessChain = 65,
    OpDecorate = 71,
};

constexpr uint32_t kAllowed[] = {
    3, 5, 6, 11, 12, 14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 30,
    32, 33, 42, 43, 44, 46, 54, 56, 59, 61, 62, 65, 71, 72, 79, 80, 81, 82, 86, 88,
    95, 99, 103, 104, 109, 112, 115, 124, 127, 128, 129, 130, 131, 132, 133, 134, 136, 137, 142, 145,
    148, 168, 170, 171, 172, 176, 184, 190, 194, 196, 199, 224, 245, 247, 248, 249, 250, 251, 253, 255,
};

constexpr uint32_t kCapabilityShader = 1;
constexpr uint32_t kCapabilityFloat16 = 9;
constexpr uint32_t kCapabilityImageGatherExtended = 25;
constexpr uint32_t kCapabilityStorageImageExtendedFormats = 49;
constexpr uint32_t kCapabilityImageQuery = 50;
constexpr uint32_t kCapabilityStorageImageWriteWithoutFormat = 56;

constexpr uint32_t kStorageUniformConstant = 0;
constexpr uint32_t kStorageUniform = 2;
constexpr uint32_t kStoragePushConstant = 9;
constexpr uint32_t kDecorationBinding = 33;
constexpr uint32_t kDecorationDescriptorSet = 34;
constexpr uint32_t kFormatR16f = 9;
constexpr uint32_t kFormatR16 = 14;
constexpr uint32_t kModelGlCompute = 5;

enum class Kind : uint8_t { uniform, sampler, sampled, storage };

struct Instruction {
    const uint32_t* w;
    uint32_t length;
    uint32_t op;
};

struct Resource {
    uint32_t id = 0;
    uint32_t type = 0;
    Kind kind = Kind::uniform;
    bool array = false;
    bool dynamic = false;
    uint32_t binding = 0;
    std::set<uint32_t> indices;
    std::map<uint32_t, uint32_t> parts;
};

class Normaliser {
public:
    bool parse(const uint8_t* data, size_t size)
    {
        if (!isSpirv(data, size) || size % 4 != 0)
            return false;
        words_.resize(size / 4);
        memcpy(words_.data(), data, size);
        bound_ = words_[3];
        if (words_[1] > kNewestVersion || bound_ == 0 || bound_ > kMaxBound || words_[4] != 0)
            return false;
        for (size_t at = kHeaderWords; at < words_.size();) {
            const uint32_t length = words_[at] >> 16, op = words_[at] & 0xFFFFu;
            if (length == 0 || length > words_.size() - at || !std::binary_search(std::begin(kAllowed), std::end(kAllowed), op))
                return false;
            code_.push_back({&words_[at], length, op});
            at += length;
        }
        return true;
    }

    bool inspect(bool half)
    {
        bool shader = false, model = false, entry = false, uses_half = false;
        for (const Instruction& i : code_) {
            switch (i.op) {
            case OpCapability:
                if (i.length != 2)
                    return false;
                switch (i.w[1]) {
                case kCapabilityShader: shader = true; break;
                case kCapabilityFloat16: uses_half = true; break;
                case kCapabilityImageGatherExtended:
                case kCapabilityStorageImageExtendedFormats:
                case kCapabilityImageQuery:
                case kCapabilityStorageImageWriteWithoutFormat: break;
                default: return false;
                }
                break;
            case OpMemoryModel:
                model = i.length == 3 && i.w[1] == 0 && i.w[2] == 1;
                break;
            case OpEntryPoint:
                if (entry || i.length < 5 || i.w[1] != kModelGlCompute || i.w[3] != 0x6E69616Du || i.w[4] != 0)
                    return false;
                entry = true;
                break;
            case OpTypeImage:
                if (i.length != 9)
                    return false;
                image_[i.w[1]] = i.w[7];
                break;
            case OpTypeSampler:
                if (i.length != 2)
                    return false;
                sampler_.insert(i.w[1]);
                break;
            case OpTypeArray:
                if (i.length != 4)
                    return false;
                element_[i.w[1]] = i.w[2];
                break;
            case OpTypeStruct:
                if (i.length < 2)
                    return false;
                members_[i.w[1]] = i.length - 2;
                break;
            case OpTypePointer:
                if (i.length != 4)
                    return false;
                pointer_[i.w[1]] = {i.w[2], i.w[3]};
                if (i.w[2] == kStorageUniformConstant)
                    to_[i.w[3]] = i.w[1];
                break;
            case OpConstant:
                if (i.length < 4)
                    return false;
                constant_[i.w[2]] = i.w[3];
                break;
            case OpDecorate:
                if (i.length < 3)
                    return false;
                if (i.w[2] == kDecorationBinding && i.length == 4)
                    binding_[i.w[1]] = i.w[3];
                break;
            case OpVariable:
                if (i.length < 4 || !variable(i))
                    return false;
                break;
            case OpAccessChain:
                if (i.length < 4 || !access(i))
                    return false;
                break;
            case OpLoad:
                if (i.length < 4)
                    return false;
                break;
            default:
                break;
            }
        }
        return shader && model && entry && (half || !uses_half);
    }

    bool assign(const Interface& expected)
    {
        struct Slot {
            Kind kind;
            uint32_t binding;
            uint32_t index;
            Resource* resource;
        };
        std::vector<Slot> slots;
        Interface found;
        found.pushWords = push_;
        for (auto& [id, r] : resources_) {
            if (!binding_.count(id) || (r.array && !to_.count(r.type)))
                return false;
            r.binding = binding_[id];
            if (!r.array || r.dynamic || r.indices.empty())
                r.indices = {0};
            for (uint32_t index : r.indices)
                slots.push_back({r.kind, r.binding, index, &r});
        }
        if (slots.size() > 64)
            return false;
        std::sort(slots.begin(), slots.end(), [](const Slot& a, const Slot& b) {
            return a.kind != b.kind ? a.kind < b.kind : a.binding != b.binding ? a.binding < b.binding : a.index < b.index;
        });
        for (size_t i = 0; i < slots.size(); i++) {
            const Slot& s = slots[i];
            const uint32_t id = s.resource->parts.empty() ? s.resource->id : bound_++;
            s.resource->parts[s.index] = id;
            place_[id] = static_cast<uint32_t>(i);
            (s.kind == Kind::uniform ? found.uniforms : s.kind == Kind::sampler ? found.samplers : s.kind == Kind::sampled ? found.sampled : found.storage)++;
        }
        return found == expected;
    }

    bool write(std::vector<uint32_t>& out)
    {
        out.assign(words_.begin(), words_.begin() + kHeaderWords);
        out[3] = bound_;
        for (const Instruction& i : code_) {
            switch (i.op) {
            case OpSource:
            case OpName:
            case OpMemberName:
                break;
            case OpDecorate:
                if (!resources_.count(i.w[1]))
                    copy(out, i);
                else if (i.w[2] == kDecorationBinding)
                    for (const auto& [index, id] : resources_[i.w[1]].parts) {
                        put(out, OpDecorate, {id, kDecorationDescriptorSet, 0});
                        put(out, OpDecorate, {id, kDecorationBinding, place_[id]});
                    }
                else if (i.w[2] != kDecorationDescriptorSet)
                    return false;
                break;
            case OpTypeImage:
                copy(out, i);
                if (i.w[8] == kFormatR16)
                    out.back() = kFormatR16f;
                pointer(out, i.w[1]);
                break;
            case OpTypeSampler:
                copy(out, i);
                pointer(out, i.w[1]);
                break;
            case OpTypeArray:
                if (!image_.count(i.w[2]))
                    copy(out, i);
                break;
            case OpTypePointer:
                if (i.w[2] != kStorageUniformConstant)
                    copy(out, i);
                break;
            case OpVariable: {
                const auto found = resources_.find(i.w[2]);
                if (found == resources_.end() || !found->second.array) {
                    copy(out, i);
                    break;
                }
                for (const auto& [index, id] : found->second.parts)
                    put(out, OpVariable, {to_[found->second.type], id, kStorageUniformConstant});
                break;
            }
            case OpAccessChain:
                if (!replaced_.count(i.w[2]))
                    copy(out, i);
                break;
            case OpLoad: {
                copy(out, i);
                const auto found = replaced_.find(i.w[3]);
                if (found != replaced_.end()) {
                    const Resource& r = resources_[found->second.first];
                    out[out.size() - i.length + 3] = r.dynamic ? r.parts.begin()->second : r.parts.at(found->second.second);
                }
                break;
            }
            default:
                copy(out, i);
            }
        }
        return true;
    }

private:
    bool variable(const Instruction& i)
    {
        const auto type = pointer_.find(i.w[1]);
        if (type == pointer_.end() || type->second.first != i.w[3])
            return false;
        Resource r;
        r.id = i.w[2];
        r.type = type->second.second;
        if (i.w[3] == kStoragePushConstant) {
            push_ = static_cast<uint8_t>(std::min(members_[r.type], 255u));
            return true;
        }
        if (i.w[3] == kStorageUniform) {
            resources_[r.id] = r;
            return members_.count(r.type) != 0;
        }
        if (i.w[3] != kStorageUniformConstant)
            return true;
        if (const auto array = element_.find(r.type); array != element_.end()) {
            r.array = true;
            r.type = array->second;
        }
        if (sampler_.count(r.type))
            r.kind = Kind::sampler;
        else if (const auto image = image_.find(r.type); image != image_.end())
            r.kind = image->second == 2 ? Kind::storage : Kind::sampled;
        else
            return false;
        resources_[r.id] = r;
        return true;
    }

    bool access(const Instruction& i)
    {
        const auto found = resources_.find(i.w[3]);
        if (found == resources_.end() || found->second.kind == Kind::uniform)
            return true;
        Resource& r = found->second;
        if (!r.array || i.length != 5)
            return false;
        const auto index = constant_.find(i.w[4]);
        if (index == constant_.end())
            r.dynamic = true;
        else
            r.indices.insert(index->second);
        replaced_[i.w[2]] = {r.id, index == constant_.end() ? 0 : index->second};
        return true;
    }

    void pointer(std::vector<uint32_t>& out, uint32_t type)
    {
        if (const auto found = to_.find(type); found != to_.end())
            put(out, OpTypePointer, {found->second, kStorageUniformConstant, type});
    }

    static void copy(std::vector<uint32_t>& out, const Instruction& i)
    {
        out.insert(out.end(), i.w, i.w + i.length);
    }

    static void put(std::vector<uint32_t>& out, uint32_t op, std::initializer_list<uint32_t> operands)
    {
        out.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 | op);
        out.insert(out.end(), operands);
    }

    std::vector<uint32_t> words_;
    std::vector<Instruction> code_;
    uint32_t bound_ = 0;
    uint8_t push_ = 0;
    std::map<uint32_t, uint32_t> image_, element_, members_, constant_, binding_, to_, place_;
    std::set<uint32_t> sampler_;
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> pointer_, replaced_;
    std::map<uint32_t, Resource> resources_;
};

}

bool isSpirv(const uint8_t* data, size_t size)
{
    uint32_t magic = 0;
    if (size < kHeaderWords * 4)
        return false;
    memcpy(&magic, data, sizeof(magic));
    return magic == kMagic;
}

bool normaliseSpirv(const uint8_t* data, size_t size, const Interface& expected, bool half, std::vector<uint32_t>& out)
{
    Normaliser n;
    return n.parse(data, size) && n.inspect(half) && n.assign(expected) && n.write(out);
}

}
