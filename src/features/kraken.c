#include "kraken.h"
#include "../core/config.h"

#include <stdlib.h>
#include <string.h>

#define KRAKEN_CONFIG "/data/krakenmount/config.toml"
#define CONFIG_MAX (1u << 20)

static const char *value_of(const char *line, const char *key)
{
    size_t k = strlen(key);
    line += strspn(line, " \t");
    if (strncmp(line, key, k) != 0)
        return NULL;
    line += k;
    line += strspn(line, " \t");
    if (*line++ != '=')
        return NULL;
    return line + strspn(line, " \t");
}

static int is_text(const char *value, const char *text)
{
    size_t n = strlen(text);
    char quote = *value;
    return (quote == '"' || quote == '\'') && strncmp(value + 1, text, n) == 0 && value[n + 1] == quote &&
           strchr(" \t\r\n#", value[n + 2]) != NULL;
}

void kraken_parse(const char *text, smp_config *out)
{
    smp_ini_defaults(out, SMP_READY);
    out->port = KRAKEN_PORT;
    smp_config open = *out;
    for (const char *p = text; p && *p;) {
        if (p[strspn(p, " \t")] == '[')
            break;
        const char *who = value_of(p, "web_ui");
        if (who)
            str_copy(out->bind, sizeof(out->bind), is_text(who, "loopback") ? SMP_LOCAL : open.bind);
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
