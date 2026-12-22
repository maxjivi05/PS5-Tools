#include "kraken.h"
#include "../core/config.h"

#include <stdlib.h>
#include <string.h>

#define KRAKEN_CONFIG "/data/krakenmount/config.toml"
#define CONFIG_MAX (1u << 20)

static int line_is(const char *line, const char *key, const char *value)
{
    size_t k = strlen(key), v = strlen(value);
    line += strspn(line, " \t");
    if (strncmp(line, key, k) != 0)
        return 0;
    line += k;
    line += strspn(line, " \t");
    if (*line++ != '=')
        return 0;
    line += strspn(line, " \t");
    return strncmp(line, value, v) == 0 && strchr(" \t\r\n#", line[v]) != NULL;
}

void kraken_parse(const char *text, smp_config *out)
{
    smp_ini_defaults(out, SMP_READY);
    out->port = KRAKEN_PORT;
    for (const char *p = text; p && *p;) {
        if (p[strspn(p, " \t")] == '[')
            break;
        if (line_is(p, "web_ui", "\"loopback\""))
            str_copy(out->bind, sizeof(out->bind), SMP_LOCAL);
        else if (line_is(p, "backports", "false"))
            out->fakelib = 0;
        const char *end = strchr(p, '\n');
        p = end ? end + 1 : NULL;
    }
}

void kraken_read(smp_config *out)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    ps5t_path(path, sizeof(path), "%s", KRAKEN_CONFIG);
    if (fs_read_all(path, &text, &len, CONFIG_MAX) != 0)
        text = NULL;
    kraken_parse(text, out);
    free(text);
}
