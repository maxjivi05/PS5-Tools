#ifndef PS5T_FILES_H
#define PS5T_FILES_H

#include "../net/httpd.h"

int files_readable(const char *path, char *real, size_t cap);
void files_places_json(sbuf *b, int space);
void h_fs_places(http_ctx *c);
void h_fs_list(http_ctx *c);
void h_fs_stat(http_ctx *c);
void h_fs_read(http_ctx *c);
void h_fs_write(http_ctx *c);
void h_fs_mkdir(http_ctx *c);
void h_fs_rename(http_ctx *c);
void h_fs_delete(http_ctx *c);
void h_fs_copy(http_ctx *c);
void h_fs_move(http_ctx *c);
void h_fs_extract(http_ctx *c);
void h_fs_compress(http_ctx *c);
void h_fs_archive(http_ctx *c);
void h_fs_sendelf(http_ctx *c);
void h_fs_download(http_ctx *c);
void h_fs_upload(http_ctx *c);

int fs_copy_tree(const char *src, const char *dst, volatile int *cancel, uint64_t *bytes, unsigned *skipped);

#endif
