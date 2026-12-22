// LSFG from Camille LaVey / the Eden Emulator Project, following upstream lsfg-vk (PancakeTAS). Ported to WinNative and DroidDeck by @maxjivi05. GPL-3.0-or-later.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace lsfg {

enum class DllStatus {
    Ok = 0,
    Unreadable,
    TooLarge,
    NotPortableExecutable,
    MissingShaders,
    TranslationFailed,
    CacheUnusable,
    Cancelled
};

constexpr uint32_t LSFG_SHADER_MIPMAPS  = 255u;
constexpr uint32_t LSFG_SHADER_GENERATE = 256u;

constexpr size_t kMaxDllBytes    = 64u * 1024u * 1024u;
constexpr size_t kMaxShaderBytes = 256u * 1024u;

constexpr uint32_t kHalf = 0x10000u;

enum class Family { Lsfg3, Lsfg4, Lsfg4Layered };

struct ShaderSource {
    uint32_t       id = 0;
    Family         family = Family::Lsfg3;
    const uint8_t* data = nullptr;
    size_t         size = 0;
};

using ShaderTable = std::vector<ShaderSource>;

struct Module {
    uint32_t              id = 0;
    std::vector<uint32_t> words;
};

struct ModuleSet {
    std::vector<Module> modules;

    bool has(Family family) const;
    bool hasHalf(Family family) const;
    bool hasHalf(uint32_t id) const;
    bool hasLsfg3() const { return has(Family::Lsfg3); }
    bool hasLsfg4() const { return has(Family::Lsfg4) || has(Family::Lsfg4Layered); }
};

Family familyOf(uint32_t id);

using Progress = std::function<bool(uint32_t done, uint32_t total)>;

DllStatus findShaders(const uint8_t* dll, size_t size, ShaderTable& out);

DllStatus translateShaders(const ShaderTable& table, const Progress& progress, ModuleSet& out);

ModuleSet combine(ModuleSet&& kept, ModuleSet&& added);

DllStatus buildCache(const std::string& dllPath, const std::string& cachePath, const Progress& progress);

DllStatus writeCache(const std::string& cachePath, const ModuleSet& set);

DllStatus loadCache(const std::string& cachePath, ModuleSet& out);

}
