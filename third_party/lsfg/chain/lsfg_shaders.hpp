// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include "lsfg_dll.h"
#include "lsfg_vkd.h"

namespace lsfg {

class Device;

class LsfgShaders {
public:
    LsfgShaders() = default;
    LsfgShaders(const Device& device, const std::string& cache_path);
    ~LsfgShaders();

    LsfgShaders(const LsfgShaders&) = delete;
    LsfgShaders& operator=(const LsfgShaders&) = delete;

    [[nodiscard]] bool HasLsfg3() const {
        return lsfg3;
    }

    [[nodiscard]] VkShaderModule Get(uint32_t shader_id) const;

    [[nodiscard]] bool HasLsfg4() const {
        return lsfg4;
    }

    [[nodiscard]] bool Layered() const {
        return layered;
    }

private:
    bool Load(const ModuleSet& set, Family family, bool half);
    void Release();

    VkDevice device{VK_NULL_HANDLE};
    std::map<uint32_t, VkShaderModule> modules;
    bool lsfg3{};
    bool lsfg4{};
    bool layered{};
};

}
