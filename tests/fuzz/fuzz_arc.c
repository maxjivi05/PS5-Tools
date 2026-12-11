#include "fuzz.h"
#include "../../src/core/arc.h"
#include "../../src/core/util.h"

#include <dirent.h>

static char g_work[PS5T_PATH_MAX];

static void check_rel(const char *in)
{
    char out[256];
    if (arc_safe_rel(in, out, sizeof(out)) != 0)
        return;
    size_t n = strlen(out);
    if (!n || n >= sizeof(out) || out[0] == '/' || out[n - 1] == '/' || strchr(out, '\\') || strstr(out, "//"))
        abort();
    if (n >= 2 && out[1] == ':')
        abort();
    const char *p = out;
    for (;;) {
        const char *s = strchr(p, '/');
        size_t l = s ? (size_t)(s - p) : strlen(p);
        if ((l == 1 && p[0] == '.') || (l == 2 && p[0] == '.' && p[1] == '.'))
            abort();
        for (size_t i = 0; i < l; i++)
            if ((unsigned char)p[i] < 0x20)
                abort();
        if (!s)
            break;
        p = s + 1;
    }
    char again[256];
    if (arc_safe_rel(out, again, sizeof(again)) != 0 || strcmp(out, again) != 0)
        abort();
}

static int list_cb(const char *name, uint64_t size, int is_dir, void *ctx)
{
    (void)size;
    (void)is_dir;
    check_rel(name);
    return ++*(int *)ctx > 5000;
}

static void check_dir(const char *dir, const char *const *allowed)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    int n = 0;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        int ok = 0;
        for (int i = 0; allowed && allowed[i]; i++)
            ok |= !strcmp(allowed[i], e->d_name);
        if (!ok)
            abort();
        n++;
    }
    closedir(d);
}

static int deny_some(const char *rel, void *ctx)
{
    (void)ctx;
    return strstr(rel, "skip") == NULL;
}

static void fz_one(const uint8_t *d, size_t n)
{
    char s[1100];
    size_t sl = n < sizeof(s) - 1 ? n : sizeof(s) - 1;
    memcpy(s, d, sl);
    s[sl] = 0;
    check_rel(s);
    char arch[PS5T_PATH_MAX], dest[PS5T_PATH_MAX], member[PS5T_PATH_MAX];
    snprintf(arch, sizeof(arch), "%s/in.bin", g_work);
    snprintf(dest, sizeof(dest), "%s/box/dest", g_work);
    snprintf(member, sizeof(member), "%s/box/member.out", g_work);
    FILE *f = fopen(arch, "wb");
    if (!f)
        abort();
    fwrite(d, 1, n, f);
    fclose(f);
    char fmt[64];
    if (arc_detect(arch, fmt, sizeof(fmt)) != 0)
        return;
    int count = 0;
    arc_list(arch, list_cb, &count);
    sbuf b;
    sb_init(&b);
    arc_list_json(arch, &b, 50);
    sb_free(&b);
    arc_opts o;
    memset(&o, 0, sizeof(o));
    o.max_bytes = 1 << 20;
    o.max_entries = 2000;
    o.flatten = (int)(fz_hash(d, n) & 1);
    uint64_t files = 0;
    char err[64] = "";
    arc_extract(arch, dest, (fz_hash(d, n) & 2) ? deny_some : NULL, NULL, &o, &files, err, sizeof(err));
    static const char *const box[] = {"outside", "dest", "member.out", NULL};
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/box", g_work);
    check_dir(p, box);
    snprintf(p, sizeof(p), "%s/box/outside", g_work);
    check_dir(p, NULL);
    fs_remove_tree(dest);
    char matched[PS5T_PATH_MAX];
    arc_extract_member(arch, (fz_hash(d, n) & 4) ? "*.elf" : "a*b?c*", member, matched, sizeof(matched), 1 << 20);
    unlink(member);
    check_dir(p, NULL);
}

static void add_archive(const char *fmt)
{
    char base[PS5T_PATH_MAX], out[PS5T_PATH_MAX];
    snprintf(base, sizeof(base), "%s/seedtree", g_work);
    snprintf(out, sizeof(out), "%s/seed.%s", g_work, fmt);
    const char *rels[] = {"dir"};
    char err[64];
    if (arc_create(out, fmt, base, rels, 1, NULL, err, sizeof(err)) != 0)
        return;
    uint8_t *d;
    size_t n;
    if (fz_read_file(out, &d, &n) == 0) {
        fz_add_seed(d, n);
        free(d);
    }
    unlink(out);
}

static const char *const dict[] = {"PK\x03\x04", "PK\x01\x02", "PK\x05\x06", "7z\xbc\xaf\x27\x1c", "ustar", "../",
                                   "/etc/passwd", "C:\\", "\x1f\x8b\x08", "\xfd" "7zXZ", "payload.elf", "skip"};

static void fz_seeds(void)
{
    char cwd[512];
    if (!getcwd(cwd, sizeof(cwd)))
        abort();
    snprintf(g_work, sizeof(g_work), "%s/build/fuzz/work/arc-%d", cwd, (int)getpid());
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/box/outside", g_work);
    fs_mkdirs(p, 0755);
    snprintf(p, sizeof(p), "%s/seedtree/dir/sub", g_work);
    fs_mkdirs(p, 0755);
    snprintf(p, sizeof(p), "%s/seedtree/dir/sub/payload.elf", g_work);
    fs_write_atomic(p, "\x7f" "ELF\x02\x01\x01", 7, 0644);
    snprintf(p, sizeof(p), "%s/seedtree/dir/readme.txt", g_work);
    fs_write_atomic(p, "hello hello hello", 17, 0644);
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 8192;
    add_archive("zip");
    add_archive("7z");
    add_archive("tar");
    add_archive("tar.gz");
    add_archive("tar.xz");
    fz_add_str("../../etc/passwd");
    fz_add_str("./a/./b//c");
}

FUZZ_MAIN("arc")
