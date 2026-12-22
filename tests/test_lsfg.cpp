#include "lsfg_dll.h"
#include "lsfg_spirv.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

using namespace lsfg;

static int failures;

#define CHECK(cond)                                                                                                                                            \
    do {                                                                                                                                                       \
        if (!(cond)) {                                                                                                                                         \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                                                                                              \
            failures++;                                                                                                                                        \
        }                                                                                                                                                      \
    } while (0)

using Bytes = std::vector<uint8_t>;
using Shaders = std::map<uint32_t, Bytes>;

static const Interface kOld[] = {
    {1, 1, 1, 7, 0}, {1, 2, 5, 1, 0}, {1, 2, 5, 3, 0}, {1, 2, 6, 1, 0}, {0, 1, 3, 2, 0}, {0, 1, 2, 2, 0}, {0, 1, 2, 2, 0}, {1, 2, 4, 1, 0}, {0, 1, 3, 2, 0},
    {0, 1, 2, 2, 0}, {0, 1, 2, 2, 0}, {1, 2, 4, 1, 0}, {0, 1, 1, 1, 0}, {0, 1, 1, 1, 0}, {0, 1, 1, 2, 0}, {0, 1, 2, 2, 0}, {0, 1, 1, 1, 0}, {0, 1, 1, 1, 0},
    {0, 1, 1, 1, 0}, {1, 2, 2, 1, 0}, {0, 1, 6, 2, 0}, {0, 1, 2, 2, 0}, {0, 1, 2, 2, 0}, {0, 1, 2, 2, 0}, {1, 1, 2, 6, 0},
};

static const Interface kNew[] = {
    {0, 1, 1, 3, 0}, {0, 2, 4, 1, 0}, {1, 2, 9, 1, 0}, {0, 1, 2, 1, 2}, {0, 1, 1, 1, 2}, {1, 1, 2, 1, 2}, {1, 1, 1, 1, 2}, {1, 1, 2, 1, 2}, {1, 1, 1, 1, 2},
    {1, 1, 1, 1, 0}, {0, 1, 2, 1, 0}, {0, 1, 1, 1, 0}, {0, 1, 1, 1, 0}, {0, 1, 1, 2, 0}, {1, 2, 2, 1, 3}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2},
    {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 2, 2, 1, 2}, {1, 2, 3, 1, 3}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 2, 2, 1, 2},
    {1, 2, 2, 1, 3}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 1, 1, 1, 2}, {0, 2, 2, 1, 2},
};

static uint32_t old_id(size_t i)
{
    return i < 2 ? 255 + static_cast<uint32_t>(i) : 278 + static_cast<uint32_t>(i);
}

static Bytes spirv(const Interface &face, uint32_t extra = 0)
{
    std::vector<uint32_t> w = {0x07230203, 0x00010000, 0, 0, 0};
    const auto put = [&](uint32_t op, std::initializer_list<uint32_t> args) {
        w.push_back(static_cast<uint32_t>(args.size() + 1) << 16 | op);
        w.insert(w.end(), args);
    };
    enum { tVoid = 1, tFn, tFloat, tSampler, tImage, tStorage, tVec, tBlock, tPush, pSampler, pImage, pStorage, pBlock, pPush, fn, label, first };
    put(17, {1});
    if (extra)
        put(17, {extra});
    put(14, {0, 1});
    put(15, {5, fn, 0x6E69616D, 0});
    put(16, {fn, 17, 8, 8, 1});
    const uint32_t kinds[] = {face.uniforms, face.samplers, face.sampled, face.storage};
    uint32_t id = first;
    for (uint32_t kind = 0, binding = 0; kind < 4; kind++)
        for (uint32_t i = 0; i < kinds[kind]; i++, id++) {
            put(71, {id, 34, 0});
            put(71, {id, 33, 7 * binding++});
        }
    put(19, {tVoid});
    put(33, {tFn, tVoid});
    put(22, {tFloat, 32});
    put(23, {tVec, tFloat, 4});
    put(26, {tSampler});
    put(25, {tImage, tFloat, 1, 0, 0, 0, 1, 0});
    put(25, {tStorage, tFloat, 1, 0, 0, 0, 2, 2});
    put(30, {tBlock, tVec});
    if (face.pushWords == 2)
        put(30, {tPush, tFloat, tFloat});
    else
        put(30, {tPush, tFloat, tFloat, tFloat});
    put(32, {pBlock, 2, tBlock});
    put(32, {pSampler, 0, tSampler});
    put(32, {pImage, 0, tImage});
    put(32, {pStorage, 0, tStorage});
    put(32, {pPush, 9, tPush});
    const uint32_t types[] = {pBlock, pSampler, pImage, pStorage};
    id = first;
    for (uint32_t kind = 0; kind < 4; kind++)
        for (uint32_t i = 0; i < kinds[kind]; i++)
            put(59, {types[kind], id++, kind ? 0u : 2u});
    if (face.pushWords)
        put(59, {pPush, id++, 9});
    put(54, {tVoid, fn, 0, tFn});
    put(248, {label});
    put(253, {});
    put(56, {});
    w[3] = id;
    Bytes out(w.size() * 4);
    memcpy(out.data(), w.data(), out.size());
    return out;
}

static void p16(Bytes &b, size_t at, uint32_t v)
{
    b[at] = static_cast<uint8_t>(v);
    b[at + 1] = static_cast<uint8_t>(v >> 8);
}

static void p32(Bytes &b, size_t at, uint32_t v)
{
    p16(b, at, v);
    p16(b, at + 2, v >> 16);
}

constexpr size_t kPe = 0x80, kOptional = kPe + 24, kSection = kOptional + 240, kBase = 0x400;
constexpr uint32_t kRva = 0x1000;

static Bytes portable(const Shaders &shaders)
{
    const size_t n = shaders.size(), names = 24, languages = names + 16 + n * 8, entries = languages + n * 24;
    size_t end = kBase + entries + n * 16;
    Bytes b(end);
    size_t i = 0;
    for (const auto &[id, data] : shaders) {
        const size_t language = languages + i * 24, entry = entries + i * 16;
        p32(b, kBase + names + 16 + i * 8, id);
        p32(b, kBase + names + 20 + i * 8, static_cast<uint32_t>(language) | 0x80000000u);
        p16(b, kBase + language + 14, 1);
        p32(b, kBase + language + 16, 1033);
        p32(b, kBase + language + 20, static_cast<uint32_t>(entry));
        p32(b, kBase + entry, kRva + static_cast<uint32_t>(end - kBase));
        p32(b, kBase + entry + 4, static_cast<uint32_t>(data.size()));
        b.resize(end + data.size());
        memcpy(b.data() + end, data.data(), data.size());
        end += data.size();
        i++;
    }
    p16(b, 0, 0x5A4D);
    p32(b, 0x3C, kPe);
    p32(b, kPe, 0x4550);
    p16(b, kPe + 6, 1);
    p16(b, kPe + 20, 240);
    p16(b, kOptional, 0x20B);
    p32(b, kOptional + 112 + 16, kRva);
    p32(b, kSection + 12, kRva);
    p32(b, kSection + 16, static_cast<uint32_t>(end - kBase));
    p32(b, kSection + 20, kBase);
    p16(b, kBase + 14, 1);
    p32(b, kBase + 16, 10);
    p32(b, kBase + 20, static_cast<uint32_t>(names) | 0x80000000u);
    p16(b, kBase + names + 14, static_cast<uint32_t>(n));
    return b;
}

static Shaders old_file()
{
    Shaders s;
    for (size_t i = 0; i < std::size(kOld); i++) {
        s[old_id(i) + 98] = spirv(kOld[i]);
        s[old_id(i) + 49] = spirv(kOld[i], 9);
    }
    return s;
}

static Shaders new_file()
{
    Shaders s;
    for (uint32_t i = 0; i < std::size(kNew); i++) {
        s[101 + i] = spirv(kNew[i]);
        if (i >= 3)
            s[131 + i] = spirv(kNew[i], 9);
    }
    return s;
}

static DllStatus read(const Bytes &file, ModuleSet &set)
{
    ShaderTable table;
    const DllStatus found = findShaders(file.data(), file.size(), table);
    return found == DllStatus::Ok ? translateShaders(table, nullptr, set) : found;
}

static void models()
{
    ModuleSet set;
    CHECK(read(portable(old_file()), set) == DllStatus::Ok);
    CHECK(set.hasLsfg3() && !set.hasLsfg4() && set.hasHalf(Family::Lsfg3));
    CHECK(read(portable(new_file()), set) == DllStatus::Ok);
    CHECK(!set.hasLsfg3() && set.hasLsfg4() && set.hasHalf(Family::Lsfg4Layered));
    Shaders both = old_file();
    both.merge(new_file());
    CHECK(read(portable(both), set) == DllStatus::Ok);
    CHECK(set.hasLsfg3() && set.hasLsfg4());
}

static void missing()
{
    ModuleSet set;
    Shaders s = old_file();
    s.erase(255 + 98);
    CHECK(read(portable(s), set) == DllStatus::MissingShaders);
    s = new_file();
    s.erase(120);
    CHECK(read(portable(s), set) == DllStatus::MissingShaders);
    s = new_file();
    s.erase(150);
    CHECK(read(portable(s), set) == DllStatus::Ok && set.hasLsfg4() && !set.hasHalf(Family::Lsfg4Layered));
    CHECK(read(portable({}), set) == DllStatus::MissingShaders);
    s = new_file();
    s[110] = spirv(kOld[0]);
    CHECK(read(portable(s), set) == DllStatus::TranslationFailed);
    s = new_file();
    s[110] = spirv(kNew[9], 5);
    CHECK(read(portable(s), set) == DllStatus::TranslationFailed);
    s = old_file();
    for (size_t i = 0; i < std::size(kOld); i++) {
        Bytes fake(64);
        memcpy(fake.data(), "DXBC", 4);
        s.erase(old_id(i) + 98);
        s[old_id(i)] = fake;
    }
    CHECK(read(portable(s), set) == DllStatus::TranslationFailed);
}

static void broken()
{
    ModuleSet set;
    const Bytes good = portable(new_file());
    const Bytes none, text(4096, 'a');
    CHECK(read(none, set) == DllStatus::Unreadable);
    CHECK(read(text, set) == DllStatus::NotPortableExecutable);
    for (size_t size = 1; size < good.size(); size += size < kBase + 4096 ? 1 : 997) {
        const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size));
        CHECK(read(cut, set) != DllStatus::Ok);
    }
    const struct {
        size_t at;
        DllStatus status;
    } hostile[] = {{0x3C, DllStatus::NotPortableExecutable}, {kOptional + 128, DllStatus::MissingShaders}, {kSection + 12, DllStatus::MissingShaders},
                   {kSection + 20, DllStatus::NotPortableExecutable}, {kBase + 20, DllStatus::MissingShaders}, {kBase + 24 + 20, DllStatus::MissingShaders},
                   {kBase + 24 + 12, DllStatus::MissingShaders}};
    for (const auto &h : hostile)
        for (const uint32_t value : {0xFFFFFFFFu, 0x7FFFFFFFu, 0xFFFFFFF0u}) {
            Bytes b = good;
            p32(b, h.at, value);
            CHECK(read(b, set) == h.status);
        }
    Bytes loop = good;
    p32(loop, kBase + 20, 0x80000000u);
    CHECK(read(loop, set) == DllStatus::MissingShaders);
}

static void fuzz()
{
    std::mt19937 random(11);
    const Bytes good = portable(new_file());
    ModuleSet set;
    for (int round = 0; round < 3000; round++) {
        Bytes b = good;
        const size_t reach = round % 2 ? b.size() : kBase + 1200;
        for (int i = 0; i < 1 + round % 8; i++)
            b[random() % reach] = static_cast<uint8_t>(random());
        read(b, set);
    }
    const Interface &face = kNew[21];
    const Bytes shader = spirv(face);
    std::vector<uint32_t> out;
    CHECK(normaliseSpirv(shader.data(), shader.size(), face, false, out));
    for (int round = 0; round < 20000; round++) {
        Bytes b = shader;
        for (int i = 0; i < 1 + round % 4; i++)
            p32(b, random() % (b.size() / 4) * 4, round % 3 ? random() % 64 : random());
        normaliseSpirv(b.data(), b.size(), face, false, out);
    }
}

static void save(const std::string &path, const Bytes &b)
{
    FILE *f = fopen(path.c_str(), "wb");
    CHECK(f && fwrite(b.data(), 1, b.size(), f) == b.size());
    if (f)
        fclose(f);
}

static void cache()
{
    char dir[] = "/tmp/lsfg-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string dll = std::string(dir) + "/dll", path = std::string(dir) + "/cache";
    ModuleSet set;
    CHECK(buildCache(dll, path, nullptr) == DllStatus::Unreadable);
    save(dll, portable(old_file()));
    CHECK(buildCache(dll, path, [](uint32_t done, uint32_t) { return done < 5; }) == DllStatus::Cancelled);
    CHECK(access(path.c_str(), F_OK) != 0);
    uint32_t steps = 0;
    CHECK(buildCache(dll, path, [&](uint32_t done, uint32_t total) { return steps = done, done <= total; }) == DllStatus::Ok);
    CHECK(steps == 50);
    CHECK(loadCache(path, set) == DllStatus::Ok && set.hasLsfg3() && !set.hasLsfg4());
    save(dll, portable(new_file()));
    CHECK(buildCache(dll, path, nullptr) == DllStatus::Ok);
    CHECK(loadCache(path, set) == DllStatus::Ok && set.hasLsfg3() && set.hasLsfg4());
    save(dll, Bytes(100, 'x'));
    CHECK(buildCache(dll, path, nullptr) == DllStatus::NotPortableExecutable);
    CHECK(loadCache(path, set) == DllStatus::Ok && set.hasLsfg3() && set.hasLsfg4());
    CHECK(access((path + ".tmp").c_str(), F_OK) != 0);
    CHECK(truncate(dll.c_str(), 65 * 1024 * 1024) == 0);
    CHECK(buildCache(dll, path, nullptr) == DllStatus::TooLarge);
    FILE *f = fopen(path.c_str(), "r+b");
    CHECK(f && fseek(f, 400, SEEK_SET) == 0 && fputc(0xA5, f) == 0xA5);
    if (f)
        fclose(f);
    CHECK(loadCache(path, set) == DllStatus::CacheUnusable && set.modules.empty());
    unlink(dll.c_str());
    unlink(path.c_str());
    rmdir(dir);
}

int main()
{
    models();
    missing();
    broken();
    fuzz();
    cache();
    printf(failures ? "test_lsfg: %d failures\n" : "test_lsfg: ok\n", failures);
    return failures != 0;
}
