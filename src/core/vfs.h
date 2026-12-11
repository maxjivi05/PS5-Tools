#ifndef PS5T_VFS_H
#define PS5T_VFS_H

#include <stddef.h>

int vfs_normalize(const char *base, const char *path, char *out, size_t cap);
int vfs_real(const char *norm, char *out, size_t cap);
int vfs_resolve(const char *base, const char *path, char *norm, size_t ncap, char *real, size_t rcap);
int vfs_is_private(const char *norm);
int vfs_covers_private(const char *norm);

#endif
