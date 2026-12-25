#include "../src/core/fspolicy.h"
#include "../src/core/json.h"
#include "../src/core/sha256.h"
#include "../src/core/tar.h"
#include "../src/core/util.h"
#include "../src/core/vfs.h"
#include "../src/net/https.h"
#include "../src/net/dnsfb.h"
#include "../src/features/awake.h"
#include "../src/core/logscrub.h"
#include "../src/features/bootlog.h"
#include "../src/features/kraken.h"
#include "../src/features/setup_rules.h"
#include "../src/features/smp_ini.h"
#include "../src/features/source_link.h"

#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_fail;
static int g_pass;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            g_pass++;                                                        \
        } else {                                                             \
            g_fail++;                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                    \
    } while (0)

static void hexdigest(const char *s, char out[65])
{
    sha256_ctx c;
    uint8_t d[32];
    sha256_init(&c);
    sha256_update(&c, s, strlen(s));
    sha256_final(&c, d);
    hex_encode(out, d, 32);
}

static void test_sha256(void)
{
    char h[65];
    hexdigest("", h);
    CHECK(strcmp(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    hexdigest("abc", h);
    CHECK(strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    hexdigest("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", h);
    CHECK(strcmp(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0);
}

static void test_json(void)
{
    const char *s = "{\"a\":1.5,\"b\":\"x\\u00e9\\n\",\"c\":[true,false,null,{\"d\":\"e\"}],\"u\":\"\\ud83d\\ude00\"}";
    jval *o = json_parse(s, strlen(s));
    CHECK(o != NULL);
    CHECK(json_num(o, "a", 0) == 1.5);
    CHECK(strcmp(json_str(o, "b", ""), "x\xc3\xa9\n") == 0);
    CHECK(json_len(json_get(o, "c")) == 4);
    CHECK(strcmp(json_str(o, "u", ""), "\xf0\x9f\x98\x80") == 0);
    jval *c = json_get(o, "c");
    CHECK(c && c->child && c->child->t == J_BOOL && c->child->b == 1);
    json_free(o);
    CHECK(json_parse("{\"a\":", 5) == NULL);
    CHECK(json_parse("[1,2", 4) == NULL);
    char deep[300];
    memset(deep, '[', sizeof(deep));
    CHECK(json_parse(deep, sizeof(deep)) == NULL);
}

static void test_util(void)
{
    CHECK(glob_match("kstuff*.elf", "kstuff-1.15-dr-test3-stable.elf"));
    CHECK(glob_match("etaHEN*.bin", "etaHEN-2.5B.bin"));
    CHECK(!glob_match("*.elf", "kstuff.bin"));
    CHECK(is_title_id("PPSA01650"));
    CHECK(is_title_id("CUSA00001"));
    CHECK(!is_title_id("ppsa01650"));
    CHECK(!is_title_id("PPSA0165"));
    char v[64];
    CHECK(form_get("a=1&key=hello%20w%2Bx+y&z=", "key", v, sizeof(v)) == 0 && strcmp(v, "hello w+x y") == 0);
    CHECK(form_get("a=1", "key", v, sizeof(v)) != 0);
    sbuf b;
    sb_init(&b);
    url_encode(&b, "a b/'c'");
    CHECK(strcmp(b.p, "a%20b%2F%27c%27") == 0);
    sb_reset(&b);
    sb_json_str(&b, "q\"\\\x01");
    CHECK(strcmp(b.p, "\"q\\\"\\\\\\u0001\"") == 0);
    sb_free(&b);
    CHECK(!is_safe_name("../x") && !is_safe_name("..") && is_safe_name("Max"));
}

static int write_file(const char *path, const char *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fwrite(data, 1, n, f);
    return fclose(f);
}

static int list_cb(const char *name, uint64_t size, int is_dir, void *ctx)
{
    (void)size;
    (void)is_dir;
    int *n = ctx;
    if (strstr(name, "/"))
        (*n)++;
    return 0;
}

static int allow_all(const char *rel, void *ctx)
{
    (void)ctx;
    (void)rel;
    return 1;
}

static void test_tar(const char *tmp)
{
    char src[PS5T_PATH_MAX], dst[PS5T_PATH_MAX], path[PS5T_PATH_MAX], arc[PS5T_PATH_MAX];
    snprintf(src, sizeof(src), "%s/src", tmp);
    snprintf(dst, sizeof(dst), "%s/dst", tmp);
    snprintf(arc, sizeof(arc), "%s/a.tar", tmp);
    char longdir[PS5T_PATH_MAX];
    snprintf(longdir, sizeof(longdir), "%s/savedata_prospero/PPSA01234/%s", src,
             "a_very_long_directory_name_that_needs_a_gnu_longlink_entry_because_it_exceeds_one_hundred_bytes_total");
    CHECK(fs_mkdirs(longdir, 0755) == 0);
    char *big = malloc(700000);
    for (int i = 0; i < 700000; i++)
        big[i] = (char)(i * 31 + 7);
    snprintf(path, sizeof(path), "%s/sdimg_save", longdir);
    CHECK(write_file(path, big, 700000) == 0);
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA01234/empty", src);
    CHECK(write_file(path, "", 0) == 0);
    tar_writer w;
    CHECK(tar_open_write(&w, arc) == 0);
    CHECK(tar_add_bytes(&w, "manifest.json", "{}", 2, 0) == 0);
    CHECK(tar_add_tree(&w, src, "savedata_prospero/PPSA01234") == 0);
    CHECK(tar_close(&w) == 0);
    tar_plan plan;
    tar_open_plan(&w, &plan);
    CHECK(tar_add_bytes(&w, "manifest.json", "{}", 2, 0) == 0);
    CHECK(tar_add_tree(&w, src, "savedata_prospero/PPSA01234") == 0);
    CHECK(tar_close(&w) == 0);
    char *whole = NULL, *part = malloc(700000);
    size_t wl = 0;
    CHECK(fs_read_all(arc, &whole, &wl, 1 << 22) == 0 && wl == plan.size && w.bytes == plan.size);
    static const size_t steps[] = {1000, 4096, 65536, 699999};
    for (size_t s = 0; s < sizeof(steps) / sizeof(steps[0]); s++) {
        uint64_t off = 0;
        int64_t r;
        while ((r = tar_plan_read(&plan, off, part, steps[s])) > 0) {
            CHECK(off + (uint64_t)r <= wl && memcmp(whole + off, part, (size_t)r) == 0);
            off += (uint64_t)r;
        }
        CHECK(r == 0 && off == wl);
    }
    CHECK(tar_plan_read(&plan, 1024, part, 4096) == 4096 && memcmp(whole + 1024, part, 4096) == 0);
    snprintf(path, sizeof(path), "%s/sdimg_save", longdir);
    CHECK(write_file(path, big, 600000) == 0);
    plan.open_seg = plan.nsegs;
    int64_t changed = 0;
    for (uint64_t off = 0; changed >= 0 && off < plan.size; off += 65536)
        changed = tar_plan_read(&plan, off, part, 65536);
    CHECK(changed < 0);
    tar_plan_free(&plan);
    CHECK(write_file(path, big, 700000) == 0);
    free(whole);
    free(part);
    int n = 0;
    CHECK(tar_list(arc, list_cb, &n) == 0 && n >= 3);
    char *m = NULL;
    size_t ml = 0;
    CHECK(tar_read_member(arc, "manifest.json", &m, &ml, 100) == 0 && ml == 2 && memcmp(m, "{}", 2) == 0);
    free(m);
    uint64_t files = 0;
    CHECK(tar_extract(arc, dst, allow_all, NULL, &files) == 0);
    CHECK(files == 3);
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA01234/%s/sdimg_save", dst,
             "a_very_long_directory_name_that_needs_a_gnu_longlink_entry_because_it_exceeds_one_hundred_bytes_total");
    char *back = NULL;
    size_t bl = 0;
    CHECK(fs_read_all(path, &back, &bl, 1 << 20) == 0 && bl == 700000 && memcmp(back, big, bl) == 0);
    free(back);
    free(big);

    char evil[PS5T_PATH_MAX], out[PS5T_PATH_MAX];
    snprintf(evil, sizeof(evil), "%s/evil.tar", tmp);
    snprintf(out, sizeof(out), "%s/evil_out", tmp);
    fs_mkdirs(out, 0755);
    CHECK(tar_open_write(&w, evil) == 0);
    tar_add_bytes(&w, "../escaped.txt", "x", 1, 0);
    tar_add_bytes(&w, "/abs.txt", "x", 1, 0);
    tar_add_bytes(&w, "ok/../../up.txt", "x", 1, 0);
    tar_add_bytes(&w, "ok/fine.txt", "x", 1, 0);
    tar_close(&w);
    files = 0;
    CHECK(tar_extract(evil, out, allow_all, NULL, &files) == 0);
    CHECK(files == 1);
    snprintf(path, sizeof(path), "%s/escaped.txt", tmp);
    CHECK(!fs_is_file(path));
    snprintf(path, sizeof(path), "%s/up.txt", tmp);
    CHECK(!fs_is_file(path));
}

static void test_tar_base256(const char *tmp)
{
    char arc[PS5T_PATH_MAX];
    snprintf(arc, sizeof(arc), "%s/b256.tar", tmp);
    tar_writer w;
    CHECK(tar_open_write(&w, arc) == 0);
    CHECK(tar_add_bytes(&w, "m.json", "hello", 5, 0) == 0);
    CHECK(tar_close(&w) == 0);
    FILE *f = fopen(arc, "r+b");
    CHECK(f != NULL);
    if (!f)
        return;
    unsigned char h[512];
    CHECK(fread(h, 1, 512, f) == 512);
    memset(h + 124, 0, 12);
    h[124] = 0x80;
    h[135] = 5;
    memset(h + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < 512; i++)
        sum += h[i];
    snprintf((char *)h + 148, 8, "%06o", sum);
    h[155] = ' ';
    CHECK(fseek(f, 0, SEEK_SET) == 0 && fwrite(h, 1, 512, f) == 512);
    fclose(f);
    char *m = NULL;
    size_t ml = 0;
    CHECK(tar_read_member(arc, "m.json", &m, &ml, 100) == 0 && ml == 5 && memcmp(m, "hello", 5) == 0);
    free(m);
    f = fopen(arc, "r+b");
    if (!f)
        return;
    h[124] = 0xff;
    memset(h + 148, ' ', 8);
    sum = 0;
    for (int i = 0; i < 512; i++)
        sum += h[i];
    snprintf((char *)h + 148, 8, "%06o", sum);
    h[155] = ' ';
    CHECK(fwrite(h, 1, 512, f) == 512);
    fclose(f);
    m = NULL;
    CHECK(tar_read_member(arc, "m.json", &m, &ml, 100) != 0 && m == NULL);
}

static void test_remove_tree(const char *tmp)
{
    char keep[PS5T_PATH_MAX], victim[PS5T_PATH_MAX], link[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    snprintf(keep, sizeof(keep), "%s/keep", tmp);
    snprintf(victim, sizeof(victim), "%s/victim/sub", tmp);
    fs_mkdirs(keep, 0755);
    fs_mkdirs(victim, 0755);
    snprintf(path, sizeof(path), "%s/precious", keep);
    write_file(path, "p", 1);
    snprintf(link, sizeof(link), "%s/victim/sub/link", tmp);
    CHECK(symlink(keep, link) == 0);
    snprintf(path, sizeof(path), "%s/victim", tmp);
    CHECK(fs_remove_tree(path) == 0);
    CHECK(!fs_is_dir(path));
    snprintf(path, sizeof(path), "%s/precious", keep);
    CHECK(fs_is_file(path));
    CHECK(fs_remove_tree("") != 0);
    CHECK(fs_remove_tree("/") != 0);
}

static void test_tar_limits(const char *tmp)
{
    char base[PS5T_PATH_MAX], path[PS5T_PATH_MAX], arc[PS5T_PATH_MAX];
    snprintf(base, sizeof(base), "%s/deep", tmp);
    size_t n = (size_t)snprintf(path, sizeof(path), "%s/r", base);
    for (int i = 0; i < 80 && n + 2 < sizeof(path); i++)
        n += (size_t)snprintf(path + n, sizeof(path) - n, "/d");
    CHECK(fs_mkdirs(path, 0755) == 0);
    snprintf(path, sizeof(path), "%s/r/fifo", base);
    CHECK(mkfifo(path, 0644) == 0);
    snprintf(arc, sizeof(arc), "%s/deep.tar", tmp);
    tar_writer w;
    CHECK(tar_open_write(&w, arc) == 0);
    int64_t t0 = now_mono_ms();
    CHECK(tar_add_tree(&w, base, "r") != 0);
    CHECK(now_mono_ms() - t0 < 2000);
    tar_close(&w);
}

static void test_fspolicy(void)
{
    CHECK(fsp_system("/dev") && fsp_system("/dev/sflash0") && fsp_system("/system/common/lib"));
    CHECK(fsp_system("/system_ex/app") && fsp_system("/system_data/priv/mms/app.db") && fsp_system("/preinst2"));
    CHECK(fsp_system("/mnt/sandbox/PPSA01234_000/app0") && fsp_system("/mnt/pfs") && fsp_system("relative"));
    CHECK(!fsp_system("/devices") && !fsp_system("/systemx") && !fsp_system("/data/dev"));
    CHECK(!fsp_system("/mnt/usb0/system") && !fsp_system("/user/app/PPSA01234") && !fsp_system("/data"));
    CHECK(fsp_locked("/") && fsp_locked("/data") && fsp_locked("/user") && fsp_locked("/mnt"));
    CHECK(fsp_locked("/user/home") && fsp_locked("/user/home/10000000") && fsp_locked("/user/app"));
    CHECK(fsp_locked("/mnt/usb0") && fsp_locked("/mnt/ext1") && fsp_locked("/system_ex/app/NPXS40000"));
    CHECK(!fsp_locked("/data/homebrew") && !fsp_locked("/mnt/usb0/games") && !fsp_locked("/user/app/PPSA01234"));
    CHECK(!fsp_locked("/user/home/10000000/savedata_prospero") && !fsp_locked("/user/download/x.pkg"));
    CHECK(fsp_locked("/update") && !fsp_locked("/update/PS5UPDATE.PUP") && !fsp_locked("/sftptest"));
    CHECK(fsp_may_write("/data/x") && fsp_may_write("/escape.txt") && !fsp_may_write("/system/x"));
    CHECK(!fsp_may_write("/dev/null") && !fsp_may_write("/data/ps5-tools/secure/x"));
    CHECK(fsp_may_remove("/data/x") && !fsp_may_remove("/data") && !fsp_may_remove("/data/ps5-tools/secure"));
    CHECK(!fsp_may_remove("/mnt/sandbox/X") && !fsp_may_remove("/system_data/priv"));
    struct stat d;
    memset(&d, 0, sizeof(d));
    d.st_mode = S_IFDIR;
    d.st_dev = 5;
    CHECK(fsp_descend(&d, 5) && !fsp_descend(&d, 6));
    d.st_mode = S_IFCHR;
    CHECK(!fsp_descend(&d, 5));
}

static void test_utf8(void)
{
    char out[8];
    str_copy_utf8(out, sizeof(out), "abc");
    CHECK(strcmp(out, "abc") == 0);
    str_copy_utf8(out, sizeof(out), "\xe3\x81\x82\xe3\x81\x84\xe3\x81\x86");
    CHECK(strcmp(out, "\xe3\x81\x82\xe3\x81\x84") == 0);
    str_copy_utf8(out, sizeof(out), "a\xff\x01" "b");
    CHECK(strcmp(out, "a??b") == 0);
    str_copy_utf8(out, sizeof(out), "\xc0\xafx\xe3\x81");
    CHECK(strcmp(out, "??x??") == 0);
    str_copy_utf8(out, 1, "abc");
    CHECK(out[0] == 0);
    char big[64];
    str_copy_utf8(big, sizeof(big), "line1\nline2\t\xf0\x9f\x8e\xae");
    CHECK(strcmp(big, "line1\nline2?\xf0\x9f\x8e\xae") == 0);
}

static void test_open_regular(const char *tmp)
{
    char path[PS5T_PATH_MAX];
    snprintf(path, sizeof(path), "%s/fifo", tmp);
    CHECK(mkfifo(path, 0644) == 0);
    int64_t t0 = now_mono_ms();
    int fd = fs_open_regular(path, O_RDONLY, 0);
    CHECK(fd < 0 && errno == EPERM);
    fd = fs_open_regular(path, O_WRONLY | O_TRUNC, 0);
    CHECK(fd < 0);
    char *text = NULL;
    size_t len = 0;
    CHECK(fs_read_all(path, &text, &len, 100) != 0 && text == NULL);
    CHECK(now_mono_ms() - t0 < 2000);
    CHECK(fs_open_regular(tmp, O_RDONLY, 0) < 0 && errno == EISDIR);
    snprintf(path, sizeof(path), "%s/reg", tmp);
    CHECK(fs_open_regular(path, O_RDONLY, 0) < 0 && errno == ENOENT);
    fd = fs_open_regular(path, O_WRONLY | O_CREAT, 0644);
    CHECK(fd >= 0 && write(fd, "hello", 5) == 5);
    if (fd >= 0)
        close(fd);
    fd = fs_open_regular(path, O_WRONLY | O_TRUNC, 0);
    CHECK(fd >= 0 && fs_size(path) == 0 && (fcntl(fd, F_GETFL) & O_NONBLOCK) == 0);
    if (fd >= 0)
        close(fd);
    CHECK(fs_open_regular("/dev/null", O_RDONLY, 0) < 0);
}

static pthread_mutex_t g_tlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_tcond = PTHREAD_COND_INITIALIZER;

static void *spawned(void *arg)
{
    pthread_attr_t at;
    size_t sz = 0;
    if (pthread_getattr_np(pthread_self(), &at) == 0) {
        pthread_attr_getstacksize(&at, &sz);
        pthread_attr_destroy(&at);
    }
    *(size_t *)arg = sz;
    return NULL;
}

static void test_threads(void)
{
    size_t sz = 0;
    pthread_t t;
    CHECK(thread_spawn(&t, PS5T_STACK_SMALL, spawned, &sz) == 0);
    pthread_join(t, NULL);
    CHECK(sz >= PS5T_STACK_SMALL);
    CHECK(cond_init_mono(&g_tcond) == 0);
    pthread_mutex_lock(&g_tlock);
    int64_t t0 = now_mono_ms();
    int rc = cond_wait_ms(&g_tcond, &g_tlock, 150);
    int64_t dt = now_mono_ms() - t0;
    pthread_mutex_unlock(&g_tlock);
    CHECK(rc == ETIMEDOUT && dt >= 100 && dt < 2000);
    CHECK(now_mono() >= 0 && now_mono_ms() >= now_mono() * 1000);
}

int https_do(const https_req *rq, https_resp *rs)
{
    (void)rq;
    (void)rs;
    return -1;
}

static void test_awake(void)
{
    CHECK(!awake_wanted(AWAKE_OFF, 0));
    CHECK(!awake_wanted(AWAKE_OFF, 1));
    CHECK(!awake_wanted(AWAKE_JOBS, 0));
    CHECK(awake_wanted(AWAKE_JOBS, 1));
    CHECK(awake_wanted(AWAKE_ALWAYS, 0));
    CHECK(awake_wanted(AWAKE_ALWAYS, 1));
    CHECK(!awake_woke(2, 2000));
    CHECK(!awake_woke(62, 60000));
    CHECK(!awake_woke(15, 2000));
    CHECK(awake_woke(600, 2000));
    CHECK(awake_woke(30, 2000));
    CHECK(!awake_frozen(2, 2000));
    CHECK(!awake_frozen(5, 5000));
    CHECK(awake_frozen(25, 2000));
    CHECK(awake_frozen(2, 25000));
    CHECK(awake_frozen(25, 25000));
}

static void test_parser_regressions(void)
{
    CHECK(json_parse("[1e999]", 7) == NULL);
    CHECK(json_parse("[-1e999]", 8) == NULL);
    CHECK(json_parse("[-]", 3) == NULL);
    CHECK(json_parse("[1-2]", 5) == NULL);
    CHECK(json_parse("[-.5]", 5) == NULL);
    char longnum[100];
    memset(longnum, '1', sizeof(longnum));
    longnum[0] = '[';
    longnum[sizeof(longnum) - 1] = ']';
    CHECK(json_parse(longnum, sizeof(longnum)) == NULL);
    jval *o = json_parse("[12.5e1,-0.25]", 14);
    CHECK(o && o->child && o->child->n == 125.0 && o->child->next->n == -0.25);
    json_free(o);
    o = json_parse("{\"a\":\"x\\ud800y\",\"b\":\"\\udc00\",\"c\":\"p\\u0000q\"}", strlen("{\"a\":\"x\\ud800y\",\"b\":\"\\udc00\",\"c\":\"p\\u0000q\"}"));
    CHECK(o && strcmp(json_str(o, "a", ""), "x\xef\xbf\xbdy") == 0);
    CHECK(o && strcmp(json_str(o, "b", ""), "\xef\xbf\xbd") == 0);
    CHECK(o && strcmp(json_str(o, "c", ""), "p\xef\xbf\xbdq") == 0);
    json_free(o);
    CHECK(json_parse("[\"a\0b\"]", 7) == NULL);
    CHECK(json_parse("[\"a\\\0\"]", 7) == NULL);
    o = json_parse("{\"big\":1e300,\"neg\":-1e300,\"s\":\"nan\",\"i\":\"12\",\"f\":7.9}", strlen("{\"big\":1e300,\"neg\":-1e300,\"s\":\"nan\",\"i\":\"12\",\"f\":7.9}"));
    CHECK(o != NULL);
    CHECK(json_int(o, "big", 0, 0, 100) == 100 && json_int(o, "neg", 5, -3, 3) == -3);
    CHECK(json_int(o, "s", 9, 1, 4) == 1 && json_int(o, "i", 0, 0, 100) == 12 && json_int(o, "f", 0, 0, 100) == 7);
    CHECK(json_int(o, "missing", 42, 0, 10) == 42 && json_int(o, "big", 0, 0, INT64_MAX) == INT64_MAX);
    CHECK(json_clamp(NAN, -1, 1) == -1 && json_clamp(1e30, 0, 65535) == 65535 && json_clamp(-1e30, 0, 9) == 0);
    json_free(o);

    char as[61];
    memset(as, 'a', 60);
    as[60] = 0;
    int64_t t0 = now_mono_ms();
    CHECK(!glob_match("*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*b", as));
    CHECK(glob_match("*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*", as));
    CHECK(now_mono_ms() - t0 < 1000);
    CHECK(glob_match("a*b?c", "aXXbYc") && glob_match("*", "") && glob_match("**x", "x") && !glob_match("?", ""));
    CHECK(glob_match("*.elf", "a.elf.elf") && !glob_match("*.elf", "a.elf.bin") && glob_match("a*", "a"));

    char big[3000], norm[PS5T_PATH_MAX];
    size_t n = (size_t)snprintf(big, sizeof(big), "/data/victim");
    while (n + 3 < 2100)
        n += (size_t)snprintf(big + n, sizeof(big) - n, "/.");
    snprintf(big + n, sizeof(big) - n, "/child");
    CHECK(vfs_normalize("/", big, norm, sizeof(norm)) != 0);
    CHECK(vfs_normalize("/data/victim", big + 12, norm, sizeof(norm)) != 0);
    CHECK(vfs_normalize("/data", "victim/./child", norm, sizeof(norm)) == 0 && strcmp(norm, "/data/victim/child") == 0);

    char v[8];
    CHECK(form_get("path=%2Fdata%2Fvictim%2Fchild", "path", v, sizeof(v)) != 0 && v[0] == 0);
    CHECK(form_get("path=%2Fdata", "path", v, sizeof(v)) == 0 && strcmp(v, "/data") == 0);
    CHECK(form_get("path=%2Fa%00b", "path", v, sizeof(v)) != 0);
    CHECK(form_get("path=abcdefg", "path", v, sizeof(v)) == 0 && form_get("path=abcdefgh", "path", v, sizeof(v)) != 0);

    https_resp rs;
    https_resp_init(&rs);
    sb_puts(&rs.headers, "HTTP/1.1 308 Resume\r\nRange: bytes=0-524287 \r\n\r\n");
    CHECK(https_range_end(&rs) == 524287);
    sb_reset(&rs.headers);
    sb_puts(&rs.headers, "HTTP/1.1 308 Resume\r\nRange: bytes=0-9223372036854775807\r\n\r\n");
    CHECK(https_range_end(&rs) == -1);
    sb_reset(&rs.headers);
    sb_puts(&rs.headers, "HTTP/1.1 308 Resume\r\nRange: bytes=0-99999999999999999999\r\n\r\n");
    CHECK(https_range_end(&rs) == -1);
    sb_reset(&rs.headers);
    sb_puts(&rs.headers, "Range: bytes=9-3\r\nX: y\r\n");
    CHECK(https_range_end(&rs) == -1);
    sb_reset(&rs.headers);
    sb_puts(&rs.headers, "Range: 0-10\r\n");
    CHECK(https_range_end(&rs) == -1);
    sb_reset(&rs.headers);
    sb_puts(&rs.headers, "Location: https://example.com/a/very/long/session/url\r\n");
    char loc[16];
    CHECK(https_header(&rs, "location", loc, sizeof(loc)) != 0 && loc[0] == 0);
    char loc2[64];
    CHECK(https_header(&rs, "location", loc2, sizeof(loc2)) == 0 && strcmp(loc2, "https://example.com/a/very/long/session/url") == 0);
    https_resp_free(&rs);
}

static void test_fs_hardening(const char *tmp)
{
    char a[PS5T_PATH_MAX], b[PS5T_PATH_MAX], t1[PS5T_PATH_MAX], t2[PS5T_PATH_MAX], other[PS5T_PATH_MAX];
    snprintf(a, sizeof(a), "%s/hard-a", tmp);
    snprintf(b, sizeof(b), "%s/hard-b", tmp);
    write_file(a, "abc", 3);
    CHECK(fs_same_device(a, b) == 1);
    CHECK(fs_same_device(b, a) == 0);
    CHECK(fs_rename(a, b) == 0 && fs_is_file(b) && !fs_is_file(a));
    CHECK(fs_rename(b, a) == 0);
    if (fs_is_dir("/proc/self")) {
        CHECK(fs_same_device(a, "/proc/self/ps5t-nope") == 0);
        errno = 0;
        CHECK(fs_rename(a, "/proc/self/ps5t-nope") != 0 && errno == EXDEV && fs_is_file(a));
        CHECK(fs_is_mount_point("/proc") == 1);
    }
    CHECK(fs_is_mount_point(tmp) == 0);
    CHECK(fs_tmp_name(b, t1, sizeof(t1)) == 0 && fs_tmp_name(b, t2, sizeof(t2)) == 0);
    CHECK(strncmp(t1, tmp, strlen(tmp)) == 0 && strstr(t1, "/.ps5t-") && strcmp(t1, t2) != 0);
    snprintf(other, sizeof(other), "%s.tmp", b);
    write_file(other, "keep", 4);
    CHECK(fs_copy(a, b, 0644) == 0 && fs_size(b) == 3 && fs_size(other) == 4);
    CHECK(fs_avail_bytes(tmp) >= 0 && fs_total_bytes(tmp) > 0);
    CHECK(fs_space_ok(tmp, 0, 0) == 1 && fs_space_ok(tmp, (uint64_t)INT64_MAX, 0) == 0);
    CHECK(fs_tree_bytes(a) == 3 && fs_tree_bytes(tmp) >= 10);
    CHECK(fsp_app_data("/user/app/PPSA01234") && fsp_app_data("/mnt/ext1/user/patch/PPSA01234/x"));
    CHECK(fsp_app_data("/original_user/app/CUSA00001") && !fsp_app_data("/user/appx") && !fsp_app_data("/data/app"));
    CHECK(!fsp_may_remove("/user/app/PPSA01234/eboot.bin") && fsp_system("/mnt/shadowmnt/PPSA01234"));
    CHECK(!fsp_may_write("/mnt/usb7/x") && !fsp_may_remove("/mnt/ext0/x") && fsp_may_write("/data/x"));
    CHECK(vfs_is_private("/user/data/ps5-tools/secure/gdrive.json") && vfs_is_private("/DATA/PS5-Tools/Secure"));
    CHECK(vfs_is_private("/user/data/ps5-tools/lossless/lsfg-vk.dll") && vfs_is_private("/data/ps5-fg-ng/lsfg4.ngp") && !vfs_is_private("/data/ps5-fg-ng/settings.txt"));
    CHECK(vfs_is_private("/original_user/data/ps5-tools/secure") && vfs_covers_private("/user/data"));
    CHECK(fsp_locked("/original_user"));
}

static void test_tar_modes(const char *tmp)
{
    char src[PS5T_PATH_MAX], dst[PS5T_PATH_MAX], path[PS5T_PATH_MAX], arc[PS5T_PATH_MAX];
    snprintf(src, sizeof(src), "%s/msrc", tmp);
    snprintf(dst, sizeof(dst), "%s/mdst", tmp);
    snprintf(arc, sizeof(arc), "%s/m.tar", tmp);
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA04321", src);
    CHECK(fs_mkdirs(path, 0755) == 0);
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA04321/ro", src);
    CHECK(write_file(path, "x", 1) == 0 && chmod(path, 0440) == 0);
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA04321/rw", src);
    CHECK(write_file(path, "y", 1) == 0 && chmod(path, 04755) == 0);
    tar_writer w;
    CHECK(tar_open_write(&w, arc) == 0);
    CHECK(tar_add_tree(&w, src, "savedata_prospero/PPSA04321") == 0);
    CHECK(tar_close(&w) == 0);
    uint64_t files = 0;
    CHECK(tar_extract_as(arc, dst, allow_all, NULL, &files, (int64_t)getuid(), (int64_t)getgid()) == 0 && files == 2);
    struct stat st;
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA04321/ro", dst);
    CHECK(stat(path, &st) == 0 && (st.st_mode & 07777) == 0440 && st.st_uid == getuid());
    snprintf(path, sizeof(path), "%s/savedata_prospero/PPSA04321/rw", dst);
    CHECK(stat(path, &st) == 0 && (st.st_mode & 07777) == 0755);
}

static int busy_ppsa(const char *title)
{
    return strcmp(title, "PPSA01234") == 0;
}

static void test_policy_deep(const char *tmp)
{
    CHECK(fsp_locked("/original_user/home") && fsp_locked("/original_user/home/10000000"));
    CHECK(fsp_locked("/original_user/license") && fsp_locked("/mnt/ext1/user") && fsp_locked("/mnt/ext0/user/home"));
    CHECK(fsp_locked("/mnt/ext1/user/home/10000000") && !fsp_locked("/mnt/ext1/user/home/10000000/x"));
    CHECK(!fsp_may_write("/user/app/PPSA01234/eboot.bin") && !fsp_may_write("/mnt/ext1/user/patch/X/a"));
    CHECK(fsp_may_modify("/data/x", 0, 0) && !fsp_may_modify("/data/d", 1, 0) && fsp_may_modify("/data/d", 1, 0755));
    CHECK(!fsp_may_modify("/user/home/10000000", 1, 0755) && !fsp_may_modify("/", 1, 0755));
    CHECK(fsp_space_margin("/data/x") == (512ull << 20) && fsp_space_margin("/mnt/usb0/x") == (16ull << 20));
    fsp_set_busy_hook(busy_ppsa);
    CHECK(!fsp_may_write("/user/home/10000000/savedata_prospero/PPSA01234/a"));
    CHECK(!fsp_may_remove("/user/home/10000000/savedata/PPSA01234"));
    CHECK(fsp_may_write("/user/home/10000000/savedata_prospero/PPSA09999/a"));
    fsp_set_busy_hook(NULL);
    char *abs = realpath(tmp, NULL);
    CHECK(abs != NULL);
    if (!abs)
        return;
    char link[PS5T_PATH_MAX], norm[PS5T_PATH_MAX], canon[PS5T_PATH_MAX];
    snprintf(link, sizeof(link), "%s/esc", abs);
    CHECK(symlink("/dev", link) == 0);
    snprintf(norm, sizeof(norm), "%s/esc/null", abs);
    CHECK(fsp_canonical(norm, canon, sizeof(canon)) == 0 && strcmp(canon, "/dev/null") == 0);
    CHECK(fsp_system(norm) && !fsp_may_write(norm) && !fsp_may_remove(norm));
    snprintf(norm, sizeof(norm), "%s/esc/missing/deeper", abs);
    CHECK(fsp_canonical(norm, canon, sizeof(canon)) == 0 && strcmp(canon, "/dev/missing/deeper") == 0);
    snprintf(norm, sizeof(norm), "%s/plain/new", abs);
    CHECK(fsp_canonical(norm, canon, sizeof(canon)) == 0 && strcmp(canon, norm) == 0 && fsp_may_write(norm));
    snprintf(link, sizeof(link), "%s/esc-file", abs);
    CHECK(symlink("/etc/hostname", link) == 0);
    errno = 0;
    CHECK(fs_open_regular(link, O_WRONLY | O_CREAT, 0644) < 0);
    unlink(link);
    snprintf(link, sizeof(link), "%s/esc", abs);
    unlink(link);
    char a[PS5T_PATH_MAX], b[PS5T_PATH_MAX];
    snprintf(a, sizeof(a), "%s/tree/sub", abs);
    CHECK(fs_mkdirs(a, 0755) == 0);
    snprintf(a, sizeof(a), "%s/tree", abs);
    snprintf(link, sizeof(link), "%s/alias", abs);
    CHECK(symlink(a, link) == 0);
    snprintf(b, sizeof(b), "%s/alias/sub/new", abs);
    CHECK(fsp_within(b, a) && fsp_within(a, a) && fsp_within("/data/x/y", "/data/x") && fsp_within("/a", "/"));
    snprintf(b, sizeof(b), "%s/treeish", abs);
    CHECK(!fsp_within(b, a) && !fsp_within("/data/xy", "/data/x") && !fsp_within("/data", "/data/x"));
    unlink(link);
    free(abs);
}

static void test_dnsfb(void)
{
    unsigned char q[300];
    size_t n = dns_build_query("oauth2.googleapis.com", 0x1234, q, sizeof(q));
    CHECK(n == 12 + 23 + 4);
    CHECK(q[0] == 0x12 && q[1] == 0x34 && q[5] == 1 && q[12] == 6 && memcmp(q + 13, "oauth2", 6) == 0);
    unsigned char junk[300];
    CHECK(dns_build_query("bad..host", 1, junk, sizeof(junk)) == 0);
    CHECK(dns_build_query("", 1, junk, sizeof(junk)) == 0);
    unsigned char r[400];
    memcpy(r, q, n);
    r[2] = 0x81;
    r[3] = 0x80;
    r[7] = 2;
    size_t m = n;
    const unsigned char cname[] = {0xc0, 0x0c, 0, 5, 0, 1, 0, 0, 0, 60, 0, 2, 0xc0, 0x0c};
    memcpy(r + m, cname, sizeof(cname));
    m += sizeof(cname);
    const unsigned char a[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 142, 250, 1, 2};
    memcpy(r + m, a, sizeof(a));
    m += sizeof(a);
    char ip[64] = "";
    CHECK(dns_parse_a(r, m, 0x1234, ip, sizeof(ip)) == 0 && strcmp(ip, "142.250.1.2") == 0);
    CHECK(dns_parse_a(r, m, 0x9999, ip, sizeof(ip)) != 0);
    CHECK(dns_parse_a(r, m - 3, 0x1234, ip, sizeof(ip)) != 0);
    r[m - 4] = 0;
    CHECK(dns_parse_a(r, m, 0x1234, ip, sizeof(ip)) != 0);
    r[m - 4] = 127;
    CHECK(dns_parse_a(r, m, 0x1234, ip, sizeof(ip)) != 0);
    r[3] = 0x83;
    r[m - 4] = 142;
    CHECK(dns_parse_a(r, m, 0x1234, ip, sizeof(ip)) != 0);
    CHECK(dns_is_ip("127.0.0.1") && dns_is_ip("::1") && !dns_is_ip("example.com"));
    CHECK(dns_public_a("127.0.0.1", ip, sizeof(ip)) != 0);
}

static int scrubs(const char *in, const char *want)
{
    static const char *const names[] = {"VoyagerOne", "Al"};
    sbuf b;
    sb_init(&b);
    scrub_text(&b, in, strlen(in), names, 2);
    int same = strcmp(b.p ? b.p : "", want) == 0;
    if (!same)
        fprintf(stderr, "scrub: %s -> %s\n", in, b.p ? b.p : "");
    sb_free(&b);
    return same;
}

static void test_logscrub(void)
{
    static const char *const kept[] = {
        "2026-12-25T12:05:09Z tools ingame: PPSA09806 closed 1200 ms after",
        "module at 0xffffffff82a40010 rsp 0000000801234560",
        "http 192.168.50.95:8090, 10.0.0.4, 172.16.3.9 and 127.0.0.1",
        "content UP4139-PPSA09806_00-PEPPAPIGWORLD000 ready",
        "guard: the last boot ended after kstuff v1.05 (0123456789ab) was loaded",
        "Al started std::vector and version 1.2.0", "exit code: 5 pid=77", ""};
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++)
        CHECK(scrubs(kept[i], kept[i]));
    CHECK(scrubs("mail some.one+x@example.co.uk now", "mail [email] now"));
    CHECK(scrubs("peer 203.0.113.7:443 and 8.8.8.8.", "peer [ip]:443 and [ip]."));
    CHECK(scrubs("v6 2001:db8:0:1:2:3:4:5 and fe80::1:2:3 up", "v6 [ip] and [ip] up"));
    CHECK(scrubs("mac 00:1a:2B:3c:4d:5e, 00-1a-2b-3c-4d-5e", "mac [mac], [mac]"));
    CHECK(scrubs("GET https://cdn.example.com/game.pkg?sig=abc&x=1 done", "GET https://cdn.example.com/game.pkg?[removed] done"));
    CHECK(scrubs("what? yes", "what? yes"));
    CHECK(scrubs("access_token=abc&x=1 \"refresh_token\": \"1//zz\", Authorization: Bearer qq", "access_token=[removed]&x=1 \"refresh_token\": \"[removed]\", Authorization: Bearer [removed]"));
    CHECK(scrubs("key ya29a0AfH6SMBx1234567890abcdefghijkl end", "key [token] end"));
    CHECK(scrubs("user VoyagerOne signed in, VoyagerOnes", "user [user] signed in, VoyagerOnes"));
    CHECK(scrubs("account 4f1c2b3a99887766 found", "account [id] found"));
    char big[600];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;
    CHECK(scrubs(big, big));
}

static void test_bootlog(void)
{
    static const char up[] = "Thu, 10 Dec 2026 12:00:00 -0500 Boot up (build#1777439, MAIN_SOC)\n";
    static const char again[] = "Thu, 10 Dec 2026 12:10:00 -0500 Boot up (build#1777439, MAIN_SOC)\n";
    const int64_t boot = 1796922000, loaded = boot + 120;
    char log[1024];
    CHECK(bootlog_after(NULL, loaded) == BOOTLOG_UNKNOWN);
    CHECK(bootlog_after("", loaded) == BOOTLOG_UNKNOWN);
    CHECK(bootlog_after("garbage\n\n\x01\x02 Boot up\nThu, 99 Foo 2026 Boot up (x)\n", loaded) == BOOTLOG_UNKNOWN);
    CHECK(bootlog_after(up, loaded) == BOOTLOG_RUNNING);
    CHECK(bootlog_after(up, boot - 1) == BOOTLOG_UNKNOWN);
    CHECK(bootlog_after(up, boot) == BOOTLOG_RUNNING);
    snprintf(log, sizeof(log), "%s%s", up, again);
    CHECK(bootlog_after(log, loaded) == BOOTLOG_CRASH);
    CHECK(bootlog_after(log, boot + 601) == BOOTLOG_RUNNING);
    snprintf(log, sizeof(log), "%sThu, 10 Dec 2026 12:05:00 -0500 Shutdown\n%s", up, again);
    CHECK(bootlog_after(log, loaded) == BOOTLOG_CLEAN);
    snprintf(log, sizeof(log), "%sThu, 10 Dec 2026 17:05:00 +0000 Shutdown for reboot\n%s", up, again);
    CHECK(bootlog_after(log, loaded) == BOOTLOG_CLEAN);
    snprintf(log, sizeof(log), "%sThu, 10 Dec 2026 12:05:00 -0500 Enter main-on-standby mode\n%s", up, again);
    CHECK(bootlog_after(log, loaded) == BOOTLOG_CLEAN);
    snprintf(log, sizeof(log), "%sThu, 10 Dec 2026 12:00:30 -0500 Enter main-on-standby mode\nThu, 10 Dec 2026 12:01:00 -0500 Resume (build#1, EAP, CEC)\n%s", up, again);
    CHECK(bootlog_after(log, loaded) == BOOTLOG_CRASH);
    snprintf(log, sizeof(log), "%sSomething new\n%s", up, again);
    CHECK(bootlog_after(log, loaded) == BOOTLOG_CRASH);

    snprintf(log, sizeof(log), "%s%s", up, again);
    CHECK(bootlog_short_boots(log, boot + 600, boot - 90000, 900) == 1);
    CHECK(bootlog_short_boots(log, boot + 600, boot + 5, 900) == 0);
    CHECK(bootlog_short_boots(log, boot + 600, boot - 90000, 300) == 0);
    CHECK(bootlog_short_boots(log, boot + 90000, boot - 90000, 900) == 0);
    CHECK(bootlog_short_boots(up, boot, boot - 90000, 900) == 0);
    CHECK(bootlog_short_boots(NULL, boot, 0, 900) == 0);
    snprintf(log, sizeof(log), "Thu, 10 Dec 2026 11:50:00 -0500 Boot up (b)\n%s%s", up, again);
    CHECK(bootlog_short_boots(log, boot + 600, boot - 90000, 900) == 2);
    CHECK(bootlog_short_boots(log, boot + 600, boot - 600, 900) == 1);
    snprintf(log, sizeof(log), "%sThu, 10 Dec 2026 12:05:00 -0500 Shutdown\n%s", up, again);
    CHECK(bootlog_short_boots(log, boot + 600, boot - 90000, 900) == 0);
}

static void test_setup_rules(void)
{
    static const struct {
        int fw;
        const char *id;
        kstuff_trust trust;
    } want[] = {{0x0100, "kstuff", KSTUFF_TRUSTED}, {0x0550, "kstuff", KSTUFF_TRUSTED}, {0x1160, "kstuff", KSTUFF_TRUSTED},
                {0x1200, "kstuff-ng", KSTUFF_UNPROVEN}, {0x1320, "kstuff-ng", KSTUFF_UNPROVEN}, {0x1360, "kstuff-ng", KSTUFF_UNPROVEN},
                {0x1400, "kstuff-ng-notf", KSTUFF_TEST}, {0x1410, "kstuff-ng-notf", KSTUFF_TEST}};
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        const kstuff_rule *r = setup_kstuff(want[i].fw);
        CHECK(r && strcmp(r->id, want[i].id) == 0 && r->trust == want[i].trust);
        CHECK(setup_kstuff_fits(r, want[i].id));
    }
    static const int none[] = {0, -1, 0x0099, 0x1161, 0x1199, 0x1361, 0x1399, 0x1411, 0x1500};
    for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++)
        CHECK(setup_kstuff(none[i]) == NULL);
    CHECK(!setup_kstuff_fits(NULL, "kstuff"));
    CHECK(!setup_kstuff_fits(setup_kstuff(0x1320), "kstuff"));
    CHECK(setup_kstuff_fits(setup_kstuff(0x1320), "kstuff-dr"));
    CHECK(setup_kstuff_fits(setup_kstuff(0x1200), "kstuff-ng-p2k") && setup_kstuff_fits(setup_kstuff(0x1360), "kstuff-ng-p2k"));
    CHECK(!setup_kstuff_fits(setup_kstuff(0x1160), "kstuff-ng-p2k") && !setup_kstuff_fits(setup_kstuff(0x1400), "kstuff-ng-p2k"));
    static const int older[] = {0, 0x0550, 0x1160, 0x1200, 0x1360, 0x1399}, newer[] = {0x1400, 0x1410, 0x1500};
    for (size_t i = 0; i < sizeof(older) / sizeof(older[0]); i++)
        CHECK(strcmp(setup_mounter(older[i])->id, "shadowmountplus") == 0);
    for (size_t i = 0; i < sizeof(newer) / sizeof(newer[0]); i++)
        CHECK(strcmp(setup_mounter(newer[i])->id, KRAKEN_ID) == 0);
    CHECK(setup_mounter_other(setup_mounter(0x1400)) == setup_mounter(0x1360));
    CHECK(setup_mounter_other(setup_mounter(0x1360)) == setup_mounter(0x1400));
    static const char *const fits[] = {"1.7beta13", "v1.7beta13", "1.7-beta14", "1.7beta20", "1.7", "1.7.1", "1.8beta1", "2.0"};
    static const char *const old[] = {"", "x", "1", "1.7beta12", "1.7beta", "1.7beta2", "1.7alpha13", "1.7rc", "1.6", "1.6beta13", "0.9"};
    for (size_t i = 0; i < sizeof(fits) / sizeof(fits[0]); i++)
        CHECK(setup_smp_fits(0x1400, fits[i]) && setup_smp_fits(0x1442, fits[i]) && !setup_smp_fits(0x1443, fits[i]));
    for (size_t i = 0; i < sizeof(old) / sizeof(old[0]); i++)
        CHECK(!setup_smp_fits(0x1400, old[i]) && setup_smp_fits(0x1360, old[i]));
    CHECK(setup_is_early(0x1400) && !setup_is_early(0x1360) && !setup_is_early(0));
    const setup_goal *g = setup_goal_find("games");
    CHECK(g && g->kstuff && g->smp);
    g = setup_goal_find("apps");
    CHECK(g && g->kstuff && !g->smp);
    g = setup_goal_find("none");
    CHECK(g && !g->kstuff && !g->smp);
    CHECK(setup_goal_find("") == NULL);
}

static void order_is(const char *in, const char *out)
{
    sbuf b;
    sb_init(&b);
    int changed = setup_order_text(in, &b);
    CHECK(changed == (out != NULL));
    if (out)
        CHECK(b.p && strcmp(b.p, out) == 0);
    sb_free(&b);
}

static void test_setup_order(void)
{
    order_is("", NULL);
    order_is("kstuff.elf\n", NULL);
    order_is("shadowmountplus.elf\n", NULL);
    order_is("shadowmountplus.elf\n!5000\nkstuff-ng.elf\n", NULL);
    order_is("shadowmountplus.elf\nkstuff-ng.elf\n", "shadowmountplus.elf\n!3000\nkstuff-ng.elf\n");
    order_is("a.elf\nkstuff.elf\n!1000\nb.elf\nshadowmountplus.elf", "a.elf\nshadowmountplus.elf\n!3000\nkstuff.elf\n!1000\nb.elf\n");
    order_is("kstuff.elf\n!30000\nshadowmountplus.elf\n!500\nz.elf\n", "shadowmountplus.elf\n!3000\nkstuff.elf\n!500\nz.elf\n");
    order_is("# shadowmountplus.elf\nkstuff.elf\n/data/x/ShadowMountPlus.elf\n", "# shadowmountplus.elf\n/data/x/ShadowMountPlus.elf\n!3000\nkstuff.elf\n");

    autoload_item it[4] = {{.id = "kstuff-ng", .delay_ms = 100}, {.id = "ps5-tools", .delay_ms = 30000}, {.id = "shadowmountplus", .delay_ms = 7}};
    CHECK(setup_order_items(it, 3) == 1);
    CHECK(strcmp(it[0].id, "shadowmountplus") == 0 && it[0].delay_ms == 3000);
    CHECK(strcmp(it[1].id, "kstuff-ng") == 0 && it[1].delay_ms == 100);
    CHECK(strcmp(it[2].id, "ps5-tools") == 0 && it[2].delay_ms == 7);
    CHECK(setup_order_items(it, 3) == 0);
    it[0].delay_ms = 0;
    CHECK(setup_order_items(it, 3) == 1 && it[0].delay_ms == 3000);
    CHECK(setup_order_items(it, 1) == 0);
    CHECK(setup_order_items(it, 0) == 0);
}

static void bind_is(const char *in, const char *out)
{
    sbuf b;
    sb_init(&b);
    smp_ini_bind_local(in, &b);
    CHECK(b.p && strcmp(b.p, out) == 0);
    smp_config c;
    smp_ini_parse(b.p, &c);
    CHECK(c.state == SMP_READY && strcmp(c.bind, "127.0.0.1") == 0);
    sbuf again;
    sb_init(&again);
    smp_ini_bind_local(b.p, &again);
    CHECK(again.p && strcmp(again.p, b.p) == 0);
    sb_free(&again);
    sb_free(&b);
}

static void test_kraken(void)
{
    smp_config c;
    kraken_parse(NULL, &c);
    CHECK(c.state == SMP_READY && c.port == KRAKEN_PORT && c.enabled && c.fakelib && strcmp(c.bind, SMP_LOCAL) != 0);
    kraken_parse("# web_ui = \"loopback\"\nweb_ui_x = \"loopback\"\nweb_ui = \"all\"\nbackports = true\n", &c);
    CHECK(c.fakelib && strcmp(c.bind, SMP_LOCAL) != 0);
    kraken_parse("  web_ui=\"loopback\" # mine\r\nbackports = false\r\n", &c);
    CHECK(c.fakelib && strcmp(c.bind, SMP_LOCAL) == 0);
    kraken_parse("web_ui = \"loopback\"", &c);
    CHECK(strcmp(c.bind, SMP_LOCAL) == 0);
    kraken_parse("web_ui = 'loopback'\n", &c);
    CHECK(strcmp(c.bind, SMP_LOCAL) == 0);
    kraken_parse("web_ui = \"loopback\"\nweb_ui = \"all\"\n", &c);
    CHECK(strcmp(c.bind, SMP_LOCAL) != 0);
    kraken_parse("[games.X]\nweb_ui = \"loopback\"\nbackports = false\n", &c);
    CHECK(c.fakelib && strcmp(c.bind, SMP_LOCAL) != 0);
}

static void test_smp_ini(void)
{
    smp_config c;
    smp_ini_parse("", &c);
    CHECK(c.state == SMP_LEGACY && c.port == 10101 && c.enabled && c.fakelib);
    smp_ini_parse("[config]\nversion = 1\n", &c);
    CHECK(c.state == SMP_LEGACY);
    smp_ini_parse("; top\n[Config]\r\nVersion = \"2\" # x\r\n[API]\r\nport = 9000\r\nbind_address = 10.0.0.2 ; lan\r\nenabled = off\r\n[fakelib]\nenabled = no\n", &c);
    CHECK(c.state == SMP_READY && c.port == 9000 && !c.enabled && !c.fakelib && strcmp(c.bind, "10.0.0.2") == 0);
    static const char *const bad[] = {"[config]\nversion=2\n[api]\nbind_address = localhost\n", "[config]\nversion=2\n[api]\nport = 0\n",
                                      "[config]\nversion=2\n[api\n", "[config]\nversion=2\nnonsense\n", "[config]\nversion=2\n[api]\nenabled = maybe\n",
                                      "[config]\nversion=2\n[x]\na = \"open\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        smp_ini_parse(bad[i], &c);
        CHECK(c.state == SMP_BROKEN);
    }
    bind_is(NULL, "[config]\nversion = 2\n\n[api]\nbind_address = 127.0.0.1\n");
    bind_is("[config]\nversion = 2\n# mine\n[scan]\npath = /mnt/usb0/a b\n",
            "[config]\nversion = 2\n# mine\n[scan]\npath = /mnt/usb0/a b\n\n[api]\nbind_address = 127.0.0.1\n");
    bind_is("[config]\nversion = 2\n[api]\nport = 9\n[x]\nq=1", "[config]\nversion = 2\n[api]\nbind_address = 127.0.0.1\nport = 9\n[x]\nq=1");
    bind_is("[config]\r\nversion = 2\r\n[api]\r\nbind_address = 0.0.0.0 # all\r\nport = 9\r\n",
            "[config]\r\nversion = 2\r\n[api]\r\nbind_address = 127.0.0.1 # all\r\nport = 9\r\n");
    bind_is("[config]\nversion = 2\n[api]", "[config]\nversion = 2\n[api]\nbind_address = 127.0.0.1\n");
}

static void link_is(const char *text, const char *repo, const char *tag, const char *file, const char *url)
{
    source_link l;
    int rc = source_link_parse(text, &l);
    int ok = rc == 0 && strcmp(l.repo, repo) == 0 && strcmp(l.tag, tag) == 0 && strcmp(l.file, file) == 0 && strcmp(l.url, url) == 0;
    if (!ok)
        fprintf(stderr, "link %s: %d repo=%s tag=%s file=%s url=%s\n", text, rc, l.repo, l.tag, l.file, l.url);
    CHECK(ok);
}

static void test_source_link(void)
{
    static const char *const plain[] = {"https://github.com/own/my.repo", " github.com/own/my.repo/ \n", "http://www.github.com/own/my.repo", "own/my.repo",
                                        "https://github.com/own/my.repo.git", "https://github.com/own/my.repo/releases", "https://github.com/own/my.repo?tab=readme#top",
                                        "https://github.com/own/my.repo/tree/main/src", "https://github.com/own/my.repo/blob/main/README.md", "HTTPS://GitHub.com/own/my.repo"};
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++)
        link_is(plain[i], "own/my.repo", "", "", "");
    link_is("https://github.com/a/b/releases/tag/v1.0%2Bx", "a/b", "v1.0+x", "", "");
    link_is("https://github.com/a/b/releases/tag/v1.0+x", "a/b", "v1.0+x", "", "");
    link_is("https://github.com/a/b/releases/download/v2/x-v2.elf", "a/b", "v2", "x-v2.elf", "");
    link_is("https://github.com/a/b/releases/latest/download/x.elf", "a/b", "", "x.elf", "");
    link_is("https://github.com/a/b/blob/main/bin/x.elf", "", "", "", "https://raw.githubusercontent.com/a/b/main/bin/x.elf");
    link_is("https://host.example/d/x.elf?k=1#f", "", "", "", "https://host.example/d/x.elf?k=1");
    static const char *const bad[] = {"", "own", "own/", "https://github.com/own", "https://github.com/../x", "http://host.example/x.elf", "a/b/c", "a b/c",
                                      "https://github.com/own/a\"b", "ftp://host/x.elf"};
    source_link l;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(source_link_parse(bad[i], &l) == -1);
    CHECK(source_link_parse("https://host.example/page", &l) == -2);

    const char *one[] = {"README.txt", "tool.elf", "tool.zip"};
    CHECK(source_file_pick(one, 3, "a/b") == 1);
    const char *named[] = {"helper.elf", "ftpsrv-ps5-v1.2.elf", "extra.elf"};
    CHECK(source_file_pick(named, 3, "a/ftpsrv") == 1);
    const char *side[] = {"x-ps4.elf", "x-ps5.elf", "x-uninstall.elf"};
    CHECK(source_file_pick(side, 3, "a/other") == 1);
    const char *games[] = {"PPSA1-fix.elf", "PPSA2-fix.elf", "PPSA1-fix-restore.elf"};
    CHECK(source_file_pick(games, 3, "a/fix") == -2);
    const char *none[] = {"notes.md", "app.apk"};
    CHECK(source_file_pick(none, 2, "a/b") == -1);

    char p[96];
    static const char *const pat[][3] = {{"x-v1.05.elf", "v1.05", "x-v*.elf"}, {"x_1.7beta13.zip", "1.7beta13", "x_*.zip"}, {"x-ps5.elf", "v0.28", "x-ps5.elf"},
                                         {"x-2.0.1.tar.gz", "nightly", "x-*.tar.gz"}, {"x.elf", "5", "x.elf"}, {"kit7.elf", "v7", "kit7.elf"},
                                         {"mod-20261223.elf", "v2026.12.23", "mod-*.elf"}, {"PPSA01547-fix.elf", "v1", "PPSA01547-fix.elf"}};
    for (size_t i = 0; i < sizeof(pat) / sizeof(pat[0]); i++) {
        source_file_pattern(pat[i][0], pat[i][1], p, sizeof(p));
        CHECK(strcmp(p, pat[i][2]) == 0 && glob_match(p, pat[i][0]));
    }
    char id[32];
    source_link_id("My.Tool__PS5", 1, id, sizeof(id));
    CHECK(strcmp(id, "my-tool-ps5") == 0);
    source_link_id("a-very-long-repository-name-for-a-payload", 12, id, sizeof(id));
    CHECK(strlen(id) <= 31 && str_ends_with(id, "-12"));
    source_link_id("...", 2, id, sizeof(id));
    CHECK(strcmp(id, "payload-2") == 0);
}

int main(void)
{
    char tmpl[] = "build/test-tmp-XXXXXX";
    fs_mkdirs("build", 0755);
    char *tmp = mkdtemp(tmpl);
    if (!tmp) {
        perror("mkdtemp");
        return 2;
    }
    test_sha256();
    test_json();
    test_parser_regressions();
    test_awake();
    test_util();
    test_tar(tmp);
    test_tar_base256(tmp);
    test_remove_tree(tmp);
    test_tar_limits(tmp);
    test_fspolicy();
    test_utf8();
    test_open_regular(tmp);
    test_fs_hardening(tmp);
    test_policy_deep(tmp);
    test_threads();
    test_tar_modes(tmp);
    test_dnsfb();
    test_logscrub();
    test_bootlog();
    test_setup_rules();
    test_setup_order();
    test_kraken();
    test_smp_ini();
    test_source_link();
    fs_remove_tree(tmp);
    printf("core tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
