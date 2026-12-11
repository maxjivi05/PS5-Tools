#include "cloud.h"
#include "../core/util.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const cloud_provider cloud_gdrive;
extern const cloud_provider cloud_smb;
extern const cloud_provider cloud_ftp;
extern const cloud_provider cloud_sftp;
extern const cloud_provider cloud_usb;

static const cloud_provider *const g_providers[] = {
    &cloud_gdrive,
    &cloud_smb,
    &cloud_ftp,
    &cloud_sftp,
    &cloud_usb,
};

int cloud_count(void)
{
    return (int)(sizeof(g_providers) / sizeof(g_providers[0]));
}

const cloud_provider *cloud_at(int i)
{
    return (i >= 0 && i < cloud_count()) ? g_providers[i] : NULL;
}

const cloud_provider *cloud_get(const char *id)
{
    for (int i = 0; i < cloud_count(); i++)
        if (strcmp(g_providers[i]->id, id) == 0)
            return g_providers[i];
    return NULL;
}

static int token_path(const char *provider, char *out, size_t cap)
{
    if (!is_safe_name(provider))
        return -1;
    char dir[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/secure", ps5t_data_dir());
    if (fs_mkdirs(dir, 0700) != 0)
        return -1;
    chmod(dir, 0700);
    return snprintf(out, cap, "%s/%s.json", dir, provider) >= (int)cap ? -1 : 0;
}

int token_store_load(const char *provider, char **json, size_t *len)
{
    char path[PS5T_PATH_MAX];
    if (token_path(provider, path, sizeof(path)) != 0)
        return -1;
    return fs_read_all(path, json, len, 64 * 1024);
}

int token_store_save(const char *provider, const char *json, size_t len)
{
    char path[PS5T_PATH_MAX];
    if (token_path(provider, path, sizeof(path)) != 0)
        return -1;
    return fs_write_atomic(path, json, len, 0600);
}

int token_store_delete(const char *provider)
{
    char path[PS5T_PATH_MAX];
    if (token_path(provider, path, sizeof(path)) != 0)
        return -1;
    return (unlink(path) == 0 || !fs_is_file(path)) ? 0 : -1;
}
