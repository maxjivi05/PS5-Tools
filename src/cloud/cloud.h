#ifndef PS5T_CLOUD_H
#define PS5T_CLOUD_H

#include <stdint.h>
#include "../core/jobs.h"
#include "../net/oauth_device.h"

#define CLOUD_ROOT "PS5 Saves"
#define DEST_PROBE "probe"
#define CLOUD_ID_MAX 384
#define DEST_MAX 8
#define DEST_ID_MAX 16

typedef struct {
    char id[CLOUD_ID_MAX];
    char name[256];
    int64_t size;
    char created[40];
    int is_folder;
} cloud_file;


typedef struct {
    char id[DEST_ID_MAX];
    char type[8];
    char name[64];
    int enabled;
    char host[128];
    int port;
    char share[64];
    char path[256];
    char user[64];
    char domain[64];
    char password[128];
} cloud_dest;

typedef struct cloud_src {
    int64_t size;
    int64_t (*read)(struct cloud_src *s, int64_t off, void *buf, size_t n);
    void *ctx;
    int fd;
    const char *error;
} cloud_src;

typedef struct cloud_provider {
    const char *id;
    const char *name_key;
    int needs_link;
    int (*is_configured)(void);
    int (*is_linked)(void);
    int (*needs_relink)(void);
    int (*link_begin)(cloud_link_info *info, char *err, size_t cap);
    link_result (*link_poll)(const cloud_link_info *info, char *err, size_t cap);
    int (*phone_link)(void);
    int (*link_code)(const char *code, char *err, size_t cap);
    int (*unlink)(void);
    int default_port;
    int (*check)(const cloud_dest *d, char *err, size_t cap);
    int (*ensure_folder)(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap, char *err,
                         size_t ecap);
    int (*find_folder)(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap, char *err,
                       size_t ecap);
    int (*upload)(const cloud_dest *d, const char *folder_id, const char *name, cloud_src *src, job *j, char *err,
                  size_t cap);
    int (*list)(const cloud_dest *d, const char *folder_id, cloud_file *out, int max, char *err, size_t cap);
    int (*download)(const cloud_dest *d, const char *file_id, const char *local_path, job *j, char *err, size_t cap);
    int (*remove)(const cloud_dest *d, const char *file_id, char *err, size_t cap);
} cloud_provider;

int cloud_src_open(cloud_src *s, const char *path);
void cloud_src_close(cloud_src *s);
const char *cloud_src_error(const cloud_src *s);

const cloud_provider *cloud_get(const char *id);
int cloud_count(void);
const cloud_provider *cloud_at(int i);

int token_store_load(const char *provider, char **json, size_t *len);
int token_store_save(const char *provider, const char *json, size_t len);
int token_store_delete(const char *provider);

#endif
