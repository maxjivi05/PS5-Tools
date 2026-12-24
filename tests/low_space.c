#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

static int asked(const char *name)
{
    const char *flag = getenv(name);
    return flag && flag[0] && access(flag, F_OK) == 0;
}

int statvfs(const char *path, struct statvfs *sv)
{
    static int (*real)(const char *, struct statvfs *);
    if (!real)
        real = (int (*)(const char *, struct statvfs *))dlsym(RTLD_NEXT, "statvfs");
    int rc = real(path, sv);
    if (rc == 0 && strstr(path, "/data/ps5-tools") && asked("LOW_SPACE_FLAG"))
        sv->f_bavail = (100ull << 20) / (sv->f_frsize ? sv->f_frsize : sv->f_bsize);
    return rc;
}

int fsync(int fd)
{
    static int (*real)(int);
    if (!real)
        real = (int (*)(int))dlsym(RTLD_NEXT, "fsync");
    if (asked("FULL_DRIVE_FLAG")) {
        errno = ENOSPC;
        return -1;
    }
    return real(fd);
}
