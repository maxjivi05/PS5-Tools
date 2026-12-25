#include "log.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define LOG_LINES 200
#define LOG_LINE_LEN 256
#define LOG_FILE_MAX (1024 * 1024)

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_ring[LOG_LINES][LOG_LINE_LEN];
static int g_head;
static int g_count;
static FILE *g_file;
static char g_path[PS5T_PATH_MAX];
static void (*g_sink)(const char *line);

void log_init(const char *path)
{
    tzset();
    pthread_mutex_lock(&g_lock);
    if (!g_file && path) {
        str_copy(g_path, sizeof(g_path), path);
        g_file = fopen(path, "a");
    }
    pthread_mutex_unlock(&g_lock);
}

void log_set_sink(void (*sink)(const char *line))
{
    __atomic_store_n(&g_sink, sink, __ATOMIC_RELEASE);
}

void log_msg(const char *fmt, ...)
{
    char line[LOG_LINE_LEN];
    char ts[32];
    time_iso(ts, sizeof(ts), now_unix());
    int off = snprintf(line, sizeof(line), "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + off, sizeof(line) - (size_t)off, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_lock);
    memcpy(g_ring[g_head], line, sizeof(line));
    g_head = (g_head + 1) % LOG_LINES;
    if (g_count < LOG_LINES)
        g_count++;
    if (g_file) {
        fprintf(g_file, "%s\n", line);
        fflush(g_file);
        if (ftell(g_file) > LOG_FILE_MAX) {
            char old[PS5T_PATH_MAX + 4];
            snprintf(old, sizeof(old), "%s.1", g_path);
            fclose(g_file);
            rename(g_path, old);
            g_file = fopen(g_path, "a");
        }
    }
    pthread_mutex_unlock(&g_lock);
    void (*sink)(const char *) = __atomic_load_n(&g_sink, __ATOMIC_ACQUIRE);
    if (sink)
        sink(line);
    fprintf(stderr, "[ps5-tools] %s\n", line);
}

void log_dump_json(sbuf *out)
{
    pthread_mutex_lock(&g_lock);
    sb_putc(out, '[');
    int start = (g_head - g_count + LOG_LINES) % LOG_LINES;
    for (int i = 0; i < g_count; i++) {
        if (i)
            sb_putc(out, ',');
        sb_json_str(out, g_ring[(start + i) % LOG_LINES]);
    }
    sb_putc(out, ']');
    pthread_mutex_unlock(&g_lock);
}
