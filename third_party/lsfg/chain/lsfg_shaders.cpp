// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsfg_shaders.hpp"
#include "lsfg_common.hpp"
#include "lsfg_dll.h"

namespace lsfg {

LsfgShaders::LsfgShaders(const Device& device_, const std::string& cache_path)
    : device{device_.Handle()} {
    ModuleSet set;
    if (loadCache(cache_path, set) != DllStatus::Ok) return;
    lsfg3 = Load(set, Family::Lsfg3, device_.Half());
    layered = device_.Gather() && Load(set, Family::Lsfg4Layered, device_.Half());
    lsfg4 = layered || Load(set, Family::Lsfg4, false);
}

bool LsfgShaders::Load(const ModuleSet& set, Family family, bool half) {
    if (!set.has(family)) return false;
    const bool use_half = half && set.hasHalf(family);
    std::map<uint32_t, VkShaderModule> made;
    bool ok = true;
    for (const Module& module : set.modules) {
        const uint32_t id = module.id & ~kHalf;
        const bool is_half = (module.id & kHalf) != 0;
        if (familyOf(id) != family || (is_half ? !use_half : use_half && set.hasHalf(module.id))) {
            continue;
        }
        const VkShaderModule handle =
            CreateLsfgModule(device, module.words.data(), module.words.size() * sizeof(uint32_t));
        if (handle == VK_NULL_HANDLE) {
            ok = false;
            break;
        }
        made.emplace(id, handle);
    }
    if (!ok) {
        for (auto& [id, module] : made) vkd.DestroyShaderModule(device, module, nullptr);
        return false;
    }
    modules.merge(made);
    return true;
}

LsfgShaders::~LsfgShaders() {
    Release();
}

void LsfgShaders::Release() {
    if (device != VK_NULL_HANDLE) {
        for (auto& [id, module] : modules) {
            vkd.DestroyShaderModule(device, module, nullptr);
        }
    }
    modules.clear();
    lsfg3 = lsfg4 = layered = false;
}

VkShaderModule LsfgShaders::Get(uint32_t shader_id) const {
    const auto it = modules.find(shader_id);
    return it == modules.end() ? VK_NULL_HANDLE : it->second;
}

}
