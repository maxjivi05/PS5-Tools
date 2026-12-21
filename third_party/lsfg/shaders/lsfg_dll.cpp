// LSFG from Camille LaVey / the Eden Emulator Project, following upstream lsfg-vk (PancakeTAS). Ported to WinNative and DroidDeck by @maxjivi05. GPL-3.0-or-later.

#include "lsfg_dll.h"
#include "lsfg_dxbc.h"
#include "lsfg_spirv.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>

#include <unistd.h>

namespace lsfg {
namespace {

constexpr uint16_t kDosMagic       = 0x5A4Du;
constexpr uint32_t kPeSignature    = 0x00004550u;
constexpr uint16_t kPe32Magic      = 0x010Bu;
constexpr uint16_t kPe32PlusMagic  = 0x020Bu;
constexpr uint16_t kMaxSections    = 96u;

constexpr size_t kDosLfanewOffset        = 0x3Cu;
constexpr size_t kCoffHeaderSize         = 20u;
constexpr size_t kOptionalHeaderSizeOff  = 16u;
constexpr size_t kDataDirectoryEntrySize = 8u;
constexpr size_t kDataDirectoryOffPe32   = 96u;
constexpr size_t kDataDirectoryOffPe32P  = 112u;
constexpr size_t kResourceDirectoryIndex = 2u;
constexpr size_t kSectionHeaderSize      = 40u;

constexpr size_t   kResourceDirectorySize   = 16u;
constexpr size_t   kResourceNamedCountOff   = 12u;
constexpr size_t   kResourceIdCountOff      = 14u;
constexpr size_t   kResourceEntrySize       = 8u;
constexpr uint32_t kResourceSubdirectoryBit = 0x80000000u;
constexpr uint32_t kResourceTypeRcData      = 10u;
constexpr uint32_t kMaxResourceEntries      = 16384u;

constexpr uint32_t kSpirvMagic          = 0x07230203u;
constexpr size_t   kSpirvHeaderWords    = 5u;
constexpr uint32_t kSpirvWordCountShift = 16u;
constexpr uint32_t kSpirvOpcodeMask     = 0xFFFFu;
constexpr uint32_t kSpirvOpFunction     = 54u;
constexpr uint32_t kSpirvOpDecorate     = 71u;
constexpr uint32_t kDecorationBinding       = 33u;
constexpr uint32_t kDecorationDescriptorSet = 34u;
constexpr size_t   kDecorationLiteralWord   = 3u;

constexpr uint32_t kCacheMagic    = 0x4C534642u;
constexpr uint32_t kCacheVersion  = 2u;
constexpr size_t   kMaxCacheBytes = 64u * 1024u * 1024u;

struct CacheHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t moduleCount;
    uint32_t wordCount;
    uint64_t hash;
};

struct FileCloser {
    void operator()(FILE* f) const { fclose(f); }
};
using File = std::unique_ptr<FILE, FileCloser>;

DllStatus readFile(const std::string& path, size_t limit, std::vector<uint8_t>& out) {
    File f(fopen(path.c_str(), "rb"));
    if (!f || fseek(f.get(), 0, SEEK_END) != 0) return DllStatus::Unreadable;
    const long size = ftell(f.get());
    if (size < 0 || fseek(f.get(), 0, SEEK_SET) != 0) return DllStatus::Unreadable;
    if ((unsigned long)size > limit) return DllStatus::TooLarge;
    out.resize((size_t)size);
    return fread(out.data(), 1, out.size(), f.get()) == out.size() ? DllStatus::Ok : DllStatus::Unreadable;
}

struct PeSection {
    uint32_t virtualAddress = 0;
    uint32_t rawAddress     = 0;
    uint32_t rawSize        = 0;
};

class PeImage {
public:
    PeImage(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    template <typename T>
    bool read(size_t off, T& out) const {
        if (off > size_ || size_ - off < sizeof(T)) return false;
        memcpy(&out, data_ + off, sizeof(T));
        return true;
    }

    bool open(size_t& optionalHeader) {
        uint16_t dos = 0, count = 0, optSize = 0;
        uint32_t peOff = 0, sig = 0;
        if (!read(0, dos) || dos != kDosMagic || !read(kDosLfanewOffset, peOff) ||
            !read(peOff, sig) || sig != kPeSignature) return false;
        const size_t coff = (size_t)peOff + 4;
        if (!read(coff + 2, count) || !read(coff + kOptionalHeaderSizeOff, optSize) ||
            count == 0 || count > kMaxSections) return false;

        optionalHeader = coff + kCoffHeaderSize;
        sections_.resize(count);
        for (size_t i = 0; i < count; i++) {
            const size_t off = optionalHeader + optSize + i * kSectionHeaderSize;
            PeSection& s = sections_[i];
            if (!read(off + 12, s.virtualAddress) || !read(off + 16, s.rawSize) ||
                !read(off + 20, s.rawAddress)) return false;
            if (s.rawSize != 0 && (s.rawAddress > size_ || s.rawSize > size_ - s.rawAddress)) return false;
        }
        return true;
    }

    bool slice(uint32_t rva, size_t size, size_t& outOffset) const {
        for (const PeSection& s : sections_) {
            if (rva < s.virtualAddress) continue;
            const size_t rel = rva - s.virtualAddress;
            if (rel >= s.rawSize || size > s.rawSize - rel) continue;
            outOffset = (size_t)s.rawAddress + rel;
            return outOffset <= size_ && size <= size_ - outOffset;
        }
        return false;
    }

    const uint8_t* at(size_t off) const { return data_ + off; }

private:
    const uint8_t* data_;
    size_t         size_;
    std::vector<PeSection> sections_;
};

constexpr uint32_t kFirstId = 101u;
constexpr uint32_t kLastId  = 432u;
constexpr uint32_t kNativeHalfOffset = 49u;
constexpr uint32_t kNativeFullOffset = 98u;
constexpr uint32_t kLayeredHalfOffset = 30u;

struct Expected {
    uint32_t  id;
    Interface interface;
};

constexpr Expected kLsfg3[] = {
    {255, {1, 1, 1, 7, 0}}, {256, {1, 2, 5, 1, 0}}, {280, {1, 2, 5, 3, 0}}, {281, {1, 2, 6, 1, 0}}, {282, {0, 1, 3, 2, 0}},
    {283, {0, 1, 2, 2, 0}}, {284, {0, 1, 2, 2, 0}}, {285, {1, 2, 4, 1, 0}}, {286, {0, 1, 3, 2, 0}}, {287, {0, 1, 2, 2, 0}},
    {288, {0, 1, 2, 2, 0}}, {289, {1, 2, 4, 1, 0}}, {290, {0, 1, 1, 1, 0}}, {291, {0, 1, 1, 1, 0}}, {292, {0, 1, 1, 2, 0}},
    {293, {0, 1, 2, 2, 0}}, {294, {0, 1, 1, 1, 0}}, {295, {0, 1, 1, 1, 0}}, {296, {0, 1, 1, 1, 0}}, {297, {1, 2, 2, 1, 0}},
    {298, {0, 1, 6, 2, 0}}, {299, {0, 1, 2, 2, 0}}, {300, {0, 1, 2, 2, 0}}, {301, {0, 1, 2, 2, 0}}, {302, {1, 1, 2, 6, 0}},
};

constexpr Expected kLayered[] = {
    {101, {0, 1, 1, 3, 0}}, {102, {0, 2, 4, 1, 0}}, {103, {1, 2, 9, 1, 0}}, {104, {0, 1, 2, 1, 2}}, {105, {0, 1, 1, 1, 2}},
    {106, {1, 1, 2, 1, 2}}, {107, {1, 1, 1, 1, 2}}, {108, {1, 1, 2, 1, 2}}, {109, {1, 1, 1, 1, 2}}, {110, {1, 1, 1, 1, 0}},
    {111, {0, 1, 2, 1, 0}}, {112, {0, 1, 1, 1, 0}}, {113, {0, 1, 1, 1, 0}}, {114, {0, 1, 1, 2, 0}}, {115, {1, 2, 2, 1, 3}},
    {116, {0, 1, 1, 1, 2}}, {117, {0, 1, 1, 1, 2}}, {118, {0, 1, 1, 1, 2}}, {119, {0, 1, 1, 1, 2}}, {120, {0, 1, 1, 1, 2}},
    {121, {0, 2, 2, 1, 2}}, {122, {1, 2, 3, 1, 3}}, {123, {0, 1, 1, 1, 2}}, {124, {0, 1, 1, 1, 2}}, {125, {0, 1, 1, 1, 2}},
    {126, {0, 1, 1, 1, 2}}, {127, {0, 2, 2, 1, 2}}, {128, {1, 2, 2, 1, 3}}, {129, {0, 1, 1, 1, 2}}, {130, {0, 1, 1, 1, 2}},
    {131, {0, 1, 1, 1, 2}}, {132, {0, 1, 1, 1, 2}}, {133, {0, 2, 2, 1, 2}},
};

constexpr uint32_t kLsfg4First = 401u;
constexpr uint32_t kLsfg4Last  = 432u;
constexpr uint32_t kFirstDual  = 104u;

std::vector<uint32_t> familyIds(Family family, bool half) {
    std::vector<uint32_t> ids;
    if (family == Family::Lsfg3)
        for (const Expected& e : kLsfg3) ids.push_back(e.id);
    else if (family == Family::Lsfg4Layered)
        for (const Expected& e : kLayered) {
            if (!half || e.id >= kFirstDual) ids.push_back(e.id);
        }
    else if (!half)
        for (uint32_t id = kLsfg4First; id <= kLsfg4Last; id++) ids.push_back(id);
    if (half)
        for (uint32_t& id : ids) id |= kHalf;
    return ids;
}

const Interface& expectedInterface(uint32_t id) {
    id &= ~kHalf;
    for (const Expected& e : kLsfg3)
        if (e.id == id) return e.interface;
    return kLayered[id - kFirstId].interface;
}

using Blobs = std::map<uint32_t, ShaderSource>;

class ResourceWalk {
public:
    ResourceWalk(const PeImage& image, size_t base) : image_(image), base_(base) {}

    template <typename Visit>
    bool each(size_t directory, Visit&& visit) {
        uint16_t named = 0, ids = 0;
        if (!image_.read(base_ + directory + kResourceNamedCountOff, named) ||
            !image_.read(base_ + directory + kResourceIdCountOff, ids)) return false;
        const uint32_t total = (uint32_t)named + ids;
        for (uint32_t i = 0; i < total; i++) {
            if (++visited_ > kMaxResourceEntries) return false;
            const size_t off = base_ + directory + kResourceDirectorySize + i * kResourceEntrySize;
            uint32_t name = 0, data = 0;
            if (!image_.read(off, name) || !image_.read(off + 4, data)) return false;
            if (!visit(name, data & ~kResourceSubdirectoryBit, (data & kResourceSubdirectoryBit) != 0))
                return false;
        }
        return true;
    }

    bool leaf(size_t entry, ShaderSource& out) const {
        uint32_t rva = 0, size = 0;
        size_t offset = 0;
        if (!image_.read(base_ + entry, rva) || !image_.read(base_ + entry + 4, size)) return false;
        if (size < 32 || size > kMaxShaderBytes || !image_.slice(rva, size, offset)) return false;
        if (memcmp(image_.at(offset), "DXBC", 4) != 0 && !isSpirv(image_.at(offset), size)) return false;
        out.data = image_.at(offset);
        out.size = size;
        return true;
    }

private:
    const PeImage& image_;
    size_t         base_;
    uint32_t       visited_ = 0;
};

bool collectShaders(const PeImage& image, size_t base, Blobs& blobs) {
    ResourceWalk walk(image, base);
    return walk.each(0, [&](uint32_t type, size_t names, bool typeIsDir) {
        if (type != kResourceTypeRcData || !typeIsDir) return true;
        return walk.each(names, [&](uint32_t id, size_t languages, bool nameIsDir) {
            if (!nameIsDir || id < kFirstId || id > kLastId || blobs.count(id)) return true;
            return walk.each(languages, [&](uint32_t, size_t entry, bool isDir) {
                ShaderSource found;
                if (!isDir && walk.leaf(entry, found)) blobs.emplace(id, found);
                return true;
            });
        });
    });
}

bool addFamily(const Blobs& blobs, Family family, bool half, bool spirv, uint32_t offset, ShaderTable& out) {
    ShaderTable sources;
    for (const uint32_t id : familyIds(family, half)) {
        const auto found = blobs.find((id & ~kHalf) + offset);
        if (found == blobs.end() || isSpirv(found->second.data, found->second.size) != spirv) return false;
        sources.push_back({id, family, found->second.data, found->second.size});
    }
    out.insert(out.end(), sources.begin(), sources.end());
    return true;
}

template <typename Visit>
bool eachDecoration(const std::vector<uint32_t>& w, Visit&& visit) {
    size_t off = kSpirvHeaderWords;
    while (off < w.size()) {
        const uint32_t length = w[off] >> kSpirvWordCountShift;
        const uint32_t opcode = w[off] & kSpirvOpcodeMask;
        if (length == 0 || length > w.size() - off) return false;
        if (opcode == kSpirvOpFunction) break;
        if (opcode == kSpirvOpDecorate && length >= 4) visit(off);
        off += length;
    }
    return true;
}

bool renumberBindingsSetOrder(std::vector<uint32_t>& w) {
    struct Slot { uint32_t set; uint32_t binding; size_t literalOffset; };
    std::vector<Slot> slots;
    const bool ok = eachDecoration(w, [&](size_t off) {
        if (w[off + 2] != kDecorationBinding) return;
        uint32_t set = 0;
        eachDecoration(w, [&](size_t other) {
            if (w[other + 2] == kDecorationDescriptorSet && w[other + 1] == w[off + 1])
                set = w[other + 3];
        });
        slots.push_back(Slot{set, w[off + 3], off + kDecorationLiteralWord});
    });
    if (!ok) return false;

    std::sort(slots.begin(), slots.end(), [](const Slot& a, const Slot& b) {
        return a.set != b.set ? a.set < b.set : a.binding < b.binding;
    });
    for (size_t i = 0; i < slots.size(); i++) w[slots[i].literalOffset] = (uint32_t)i;
    return true;
}

uint64_t fnv1a64(uint64_t hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; i++) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

constexpr uint64_t kHashStart = 14695981039346656037ULL;

}

Family familyOf(uint32_t id) {
    id &= ~kHalf;
    return id >= kLsfg4First ? Family::Lsfg4 : id >= LSFG_SHADER_MIPMAPS ? Family::Lsfg3 : Family::Lsfg4Layered;
}

bool ModuleSet::hasHalf(uint32_t id) const {
    return std::any_of(modules.begin(), modules.end(), [&](const Module& m) { return m.id == (id | kHalf); });
}

bool ModuleSet::has(Family family) const {
    const std::vector<uint32_t> ids = familyIds(family, false);
    return std::all_of(ids.begin(), ids.end(), [&](uint32_t id) {
        return std::any_of(modules.begin(), modules.end(), [&](const Module& m) { return m.id == id; });
    });
}

bool ModuleSet::hasHalf(Family family) const {
    const std::vector<uint32_t> ids = familyIds(family, true);
    return !ids.empty() && std::all_of(ids.begin(), ids.end(), [&](uint32_t id) { return hasHalf(id); });
}

DllStatus findShaders(const uint8_t* dll, size_t size, ShaderTable& out) {
    out.clear();
    if (!dll) return DllStatus::Unreadable;
    if (size > kMaxDllBytes) return DllStatus::TooLarge;

    PeImage image(dll, size);
    size_t optionalHeader = 0;
    uint16_t magic = 0;
    if (!image.open(optionalHeader) || !image.read(optionalHeader, magic) ||
        (magic != kPe32Magic && magic != kPe32PlusMagic)) return DllStatus::NotPortableExecutable;

    const size_t directories = optionalHeader + (magic == kPe32Magic ? kDataDirectoryOffPe32 : kDataDirectoryOffPe32P);
    uint32_t resourceRva = 0;
    size_t base = 0;
    Blobs blobs;
    if (!image.read(directories + kResourceDirectoryIndex * kDataDirectoryEntrySize, resourceRva) ||
        resourceRva == 0 || !image.slice(resourceRva, kResourceDirectorySize, base) ||
        !collectShaders(image, base, blobs)) return DllStatus::MissingShaders;

    if (addFamily(blobs, Family::Lsfg3, false, true, kNativeFullOffset, out))
        addFamily(blobs, Family::Lsfg3, true, true, kNativeHalfOffset, out);
    else
        addFamily(blobs, Family::Lsfg3, false, false, 0, out);
    if (addFamily(blobs, Family::Lsfg4Layered, false, true, 0, out))
        addFamily(blobs, Family::Lsfg4Layered, true, true, kLayeredHalfOffset, out);
    else
        addFamily(blobs, Family::Lsfg4, false, false, 0, out);
    return out.empty() ? DllStatus::MissingShaders : DllStatus::Ok;
}

DllStatus translateShaders(const ShaderTable& table, const Progress& progress, ModuleSet& out) {
    out.modules.clear();
    const uint32_t total = (uint32_t)table.size();
    for (uint32_t i = 0; i < total; i++) {
        if (progress && !progress(i, total)) return DllStatus::Cancelled;
        const ShaderSource& source = table[i];
        Module m;
        m.id = source.id;
        bool ok = false;
        if (isSpirv(source.data, source.size))
            ok = normaliseSpirv(source.data, source.size, expectedInterface(m.id), (m.id & kHalf) != 0, m.words);
        else if (source.family == Family::Lsfg3)
            ok = translateDxbc(source.data, source.size, m.words);
        else
            ok = translateDxbc(source.data, source.size, m.words, true) && renumberBindingsSetOrder(m.words);
        if (ok) out.modules.push_back(std::move(m));
    }
    if (progress && !progress(total, total)) return DllStatus::Cancelled;
    ModuleSet none;
    out = combine(std::move(none), std::move(out));
    return out.modules.empty() ? DllStatus::TranslationFailed : DllStatus::Ok;
}

ModuleSet combine(ModuleSet&& kept, ModuleSet&& added) {
    const auto take = [](ModuleSet& from, Family family, ModuleSet& to) {
        if (!from.has(family)) return false;
        const bool half = from.hasHalf(family);
        for (Module& m : from.modules)
            if (familyOf(m.id) == family && (half || !(m.id & kHalf))) to.modules.push_back(std::move(m));
        return true;
    };
    ModuleSet out;
    take(added, Family::Lsfg3, out) || take(kept, Family::Lsfg3, out);
    take(added, Family::Lsfg4Layered, out) || take(kept, Family::Lsfg4Layered, out) ||
        take(added, Family::Lsfg4, out) || take(kept, Family::Lsfg4, out);
    return out;
}

DllStatus writeCache(const std::string& cachePath, const ModuleSet& set) {
    CacheHeader header{kCacheMagic, kCacheVersion, (uint32_t)set.modules.size(), 0, kHashStart};
    std::vector<uint32_t> body;
    for (const Module& m : set.modules) {
        body.push_back(m.id);
        body.push_back((uint32_t)m.words.size());
        body.insert(body.end(), m.words.begin(), m.words.end());
    }
    header.wordCount = (uint32_t)body.size();
    header.hash = fnv1a64(kHashStart, body.data(), body.size() * sizeof(uint32_t));

    const std::string tempPath = cachePath + ".tmp";
    File f(fopen(tempPath.c_str(), "wb"));
    if (!f) return DllStatus::CacheUnusable;
    bool ok = fwrite(&header, sizeof(header), 1, f.get()) == 1 &&
              fwrite(body.data(), sizeof(uint32_t), body.size(), f.get()) == body.size() &&
              fflush(f.get()) == 0 && fsync(fileno(f.get())) == 0;
    f.reset();
    if (!ok || rename(tempPath.c_str(), cachePath.c_str()) != 0) {
        unlink(tempPath.c_str());
        return DllStatus::CacheUnusable;
    }
    return DllStatus::Ok;
}

DllStatus buildCache(const std::string& dllPath, const std::string& cachePath, const Progress& progress) {
    std::vector<uint8_t> dll;
    ShaderTable table;
    ModuleSet set, kept;
    DllStatus status = readFile(dllPath, kMaxDllBytes, dll);
    if (status == DllStatus::Ok) status = findShaders(dll.data(), dll.size(), table);
    if (status == DllStatus::Ok) status = translateShaders(table, progress, set);
    if (status != DllStatus::Ok) return status;
    loadCache(cachePath, kept);
    return writeCache(cachePath, combine(std::move(kept), std::move(set)));
}

DllStatus loadCache(const std::string& cachePath, ModuleSet& out) {
    out.modules.clear();
    std::vector<uint8_t> file;
    if (readFile(cachePath, kMaxCacheBytes, file) != DllStatus::Ok) return DllStatus::Unreadable;

    CacheHeader header{};
    if (file.size() < sizeof(header)) return DllStatus::CacheUnusable;
    memcpy(&header, file.data(), sizeof(header));
    const uint8_t* body = file.data() + sizeof(header);
    const size_t bytes = file.size() - sizeof(header);
    if (header.magic != kCacheMagic || header.version != kCacheVersion ||
        header.wordCount != bytes / sizeof(uint32_t) || bytes % sizeof(uint32_t) != 0 ||
        header.hash != fnv1a64(kHashStart, body, bytes)) return DllStatus::CacheUnusable;

    std::vector<uint32_t> words(header.wordCount);
    memcpy(words.data(), body, bytes);
    size_t off = 0;
    while (words.size() - off >= 2) {
        const uint32_t id = words[off], count = words[off + 1];
        off += 2;
        if (count <= kSpirvHeaderWords || count > words.size() - off || words[off] != kSpirvMagic) break;
        out.modules.push_back({id, {words.begin() + (std::ptrdiff_t)off, words.begin() + (std::ptrdiff_t)(off + count)}});
        off += count;
    }
    if (off == words.size() && out.modules.size() == header.moduleCount && (out.hasLsfg3() || out.hasLsfg4())) return DllStatus::Ok;
    out.modules.clear();
    return DllStatus::CacheUnusable;
}

}
