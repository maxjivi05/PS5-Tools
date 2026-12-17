#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_left = -1;

static int matches(const char *path)
{
    const char *want = getenv("BUSY_RENAME_SUFFIX");
    if (!want || !want[0] || !path)
        return 0;
    size_t n = strlen(path), w = strlen(want);
    return n >= w && strcmp(path + n - w, want) == 0;
}

static void note(void)
{
    const char *log = getenv("BUSY_RENAME_LOG");
    if (!log)
        return;
    int fd = open(log, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        if (write(fd, "busy\n", 5) < 0)
            errno = 0;
        close(fd);
    }
}

int rename(const char *from, const char *to)
{
    static int (*real)(const char *, const char *);
    if (!real)
        real = (int (*)(const char *, const char *))dlsym(RTLD_NEXT, "rename");
    if (g_left < 0) {
        const char *n = getenv("BUSY_RENAME_FAILS");
        g_left = n ? atoi(n) : 0;
    }
    if (g_left > 0 && (matches(from) || matches(to))) {
        g_left--;
        note();
        errno = EBUSY;
        return -1;
    }
    return real(from, to);
}
