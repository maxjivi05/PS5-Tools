#include "fuzz.h"
#include "../../src/core/tar.h"
#include "../../src/core/util.h"
#include "../../src/features/savedata.h"

#include <dirent.h>

static char g_work[PS5T_PATH_MAX];

static int list_cb(const char *name, uint64_t size, int is_dir, void *ctx)
{
    (void)size;
    (void)is_dir;
    if (strlen(name) >= PS5T_PATH_MAX)
        abort();
    (*(int *)ctx)++;
    return *(int *)ctx > 100000;
}

static int count_entries(const char *dir, const char *const *allowed)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        int ok = !allowed;
        for (int i = 0; allowed && allowed[i]; i++)
            ok |= !strcmp(allowed[i], e->d_name);
        if (!ok)
            abort();
        n++;
    }
    closedir(d);
    return n;
}

static void check_confined(void)
{
    static const char *const box[] = {"outside", "dest", NULL};
    static const char *const root[] = {"outside", "user", "data", NULL};
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/box", g_work);
    count_entries(p, box);
    snprintf(p, sizeof(p), "%s/root", g_work);
    count_entries(p, root);
    snprintf(p, sizeof(p), "%s/box/outside", g_work);
    if (count_entries(p, NULL) != 0)
        abort();
    snprintf(p, sizeof(p), "%s/root/outside", g_work);
    if (count_entries(p, NULL) != 0)
        abort();
}

static void fz_one(const uint8_t *d, size_t n)
{
    char arch[PS5T_PATH_MAX], dest[PS5T_PATH_MAX], home[PS5T_PATH_MAX];
    snprintf(arch, sizeof(arch), "%s/in.tar", g_work);
    snprintf(dest, sizeof(dest), "%s/box/dest", g_work);
    FILE *f = fopen(arch, "wb");
    if (!f)
        abort();
    fwrite(d, 1, n, f);
    fclose(f);
    int count = 0;
    tar_list(arch, list_cb, &count);
    char *m = NULL;
    size_t ml = 0;
    if (tar_read_member(arch, "ps5-tools-manifest.json", &m, &ml, 1 << 16) == 0) {
        if (strlen(m) > ml)
            abort();
        free(m);
    }
    uint64_t files = 0;
    tar_extract(arch, dest, NULL, NULL, &files);
    check_confined();
    fs_remove_tree(dest);
    plat_user u;
    memset(&u, 0, sizeof(u));
    str_copy(u.hex, sizeof(u.hex), "10000000");
    str_copy(u.name, sizeof(u.name), "fuzz");
    int touched = 0;
    char err[64] = "";
    saves_restore(&u, "CUSA00001", arch, &touched, err, sizeof(err));
    check_confined();
    snprintf(home, sizeof(home), "%s/root/user", g_work);
    fs_remove_tree(home);
}

static void add_tar(void (*build)(tar_writer *w))
{
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/seed.tar", g_work);
    tar_writer w;
    if (tar_open_write(&w, p) != 0)
        abort();
    build(&w);
    tar_close(&w);
    uint8_t *d;
    size_t n;
    if (fz_read_file(p, &d, &n) == 0) {
        fz_add_seed(d, n);
        free(d);
    }
    unlink(p);
}

static void seed_save(tar_writer *w)
{
    const char *man = "{\"format\":1,\"title\":\"CUSA00001\",\"files\":2,\"paths\":[\"savedata_prospero/CUSA00001\"]}";
    tar_add_bytes(w, "ps5-tools-manifest.json", man, strlen(man), 1700000000);
    tar_add_bytes(w, "savedata_prospero/CUSA00001/sce_sys/param.sfo", "PSF", 3, 1700000000);
    tar_add_bytes(w, "savedata_prospero/CUSA00001/data.bin", "hello", 5, 1700000000);
}

static void seed_long(tar_writer *w)
{
    char name[400];
    memset(name, 'a', sizeof(name));
    memcpy(name, "savedata/CUSA00001/", 19);
    name[sizeof(name) - 1] = 0;
    tar_add_bytes(w, name, "x", 1, 1);
    tar_add_bytes(w, "../escape", "y", 1, 1);
    tar_add_bytes(w, "/abs", "z", 1, 1);
}

static const char *const dict[] = {"ustar", "././@LongLink", "ps5-tools-manifest.json", "savedata_prospero/",
                                   "CUSA00001", "/../", "00000000000", "0000644", "\x80\x00\x00\x00", "\xff\xff\xff\xff"};

static void fz_seeds(void)
{
    char cwd[512];
    if (!getcwd(cwd, sizeof(cwd)))
        abort();
    snprintf(g_work, sizeof(g_work), "%s/build/fuzz/work/tar-%d", cwd, (int)getpid());
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/box/outside", g_work);
    fs_mkdirs(p, 0755);
    snprintf(p, sizeof(p), "%s/root/outside", g_work);
    fs_mkdirs(p, 0755);
    snprintf(p, sizeof(p), "%s/root", g_work);
    ps5t_set_root(p);
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 16384;
    add_tar(seed_save);
    add_tar(seed_long);
}

FUZZ_MAIN("tar")
