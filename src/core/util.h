#ifndef PS5T_UTIL_H
#define PS5T_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/types.h>

#define PS5T_PATH_MAX 1024
#define PS5T_STACK_SMALL (256 * 1024)

typedef struct {
    char *p;
    size_t len;
    size_t cap;
    int oom;
} sbuf;

void sb_init(sbuf *b);
void sb_free(sbuf *b);
void sb_reset(sbuf *b);
void sb_putn(sbuf *b, const char *s, size_t n);
void sb_puts(sbuf *b, const char *s);
void sb_putc(sbuf *b, char c);
void sb_printf(sbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_vprintf(sbuf *b, const char *fmt, va_list ap);
void sb_json_str(sbuf *b, const char *s);
char *sb_steal(sbuf *b);

void url_encode(sbuf *b, const char *s);
size_t url_decode(char *dst, size_t cap, const char *src, size_t n);
int form_get(const char *body, const char *key, char *out, size_t cap);

const char *ps5t_root(void);
void ps5t_set_root(const char *root);
int ps5t_path(char *out, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
const char *ps5t_data_dir(void);

int fs_mkdirs(const char *path, mode_t mode);
int fs_is_dir(const char *path);
int fs_is_file(const char *path);
int64_t fs_size(const char *path);
int fs_open_regular(const char *path, int flags, mode_t mode);
int fs_read_all(const char *path, char **out, size_t *len, size_t max);
int fs_write_atomic(const char *path, const void *data, size_t len, mode_t mode);
int fs_copy(const char *src, const char *dst, mode_t mode);
int fs_remove_tree(const char *path);
int fs_rename(const char *src, const char *dst);
int fs_same_device(const char *src, const char *dst);
int fs_is_mount_point(const char *path);
void fs_sync_parent(const char *path);
int fs_tmp_name(const char *dst, char *out, size_t cap);
int64_t fs_avail_bytes(const char *path);
int64_t fs_total_bytes(const char *path);
int fs_space_ok(const char *dir, uint64_t need, uint64_t margin);
uint64_t fs_tree_bytes(const char *path);

int64_t now_unix(void);
int64_t now_mono(void);
int64_t now_mono_ms(void);
void time_stamp(char *out, size_t cap, int64_t t);
void time_iso(char *out, size_t cap, int64_t t);
void sleep_ms(unsigned ms);
int thread_spawn(pthread_t *out, size_t stack, void *(*fn)(void *), void *arg);
int cond_init_mono(pthread_cond_t *c);
int cond_wait_ms(pthread_cond_t *c, pthread_mutex_t *m, int64_t ms);

int is_title_id(const char *s);
int is_safe_name(const char *s);
int is_file_name(const char *s);
int str_ends_with(const char *s, const char *suffix);
void str_copy(char *dst, size_t cap, const char *src);
void str_copy_utf8(char *dst, size_t cap, const char *src);
int glob_match(const char *pattern, const char *s);
void hex_encode(char *out, const uint8_t *in, size_t n);
int hex_decode(const char *in, uint8_t *out, size_t cap);
void b64_encode(char *out, const uint8_t *in, size_t n);

#endif
