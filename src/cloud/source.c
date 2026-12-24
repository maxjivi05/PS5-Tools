#include "cloud.h"
#include "../core/util.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int64_t read_file(cloud_src *s, int64_t off, void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = pread(s->fd, (char *)buf + got, n - got, (off_t)(off + (int64_t)got));
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            return -1;
        if (r == 0)
            break;
        got += (size_t)r;
    }
    return (int64_t)got;
}

int cloud_src_open(cloud_src *s, const char *path)
{
    memset(s, 0, sizeof(*s));
    s->read = read_file;
    s->fd = fs_open_regular(path, O_RDONLY, 0);
    struct stat st;
    if (s->fd >= 0 && fstat(s->fd, &st) == 0) {
        s->size = (int64_t)st.st_size;
        return 0;
    }
    cloud_src_close(s);
    return -1;
}

void cloud_src_close(cloud_src *s)
{
    if (s->fd >= 0)
        close(s->fd);
    s->fd = -1;
}

const char *cloud_src_error(const cloud_src *s)
{
    return s->error ? s->error : "error.io";
}
