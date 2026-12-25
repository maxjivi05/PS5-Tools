#include "logscrub.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

#define TOKEN_MIN 32
#define TOKEN_DIGITS 4
#define ACCOUNT_LEN 16
#define CONTENT_ID_LEN 36

static int is_word(char c)
{
    return isalnum((unsigned char)c) || c == '_' || c == '-';
}

static int is_break(char c)
{
    return isspace((unsigned char)c) || c == '"' || c == '\'' || c == '<' || c == '>' || c == 0;
}

static size_t span(const char *s, size_t n, int (*ok)(char))
{
    size_t i = 0;
    while (i < n && ok(s[i]))
        i++;
    return i;
}

static int mail_char(char c)
{
    return isalnum((unsigned char)c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-';
}

static int host_char(char c)
{
    return isalnum((unsigned char)c) || c == '.' || c == '-';
}

static int v6_char(char c)
{
    return isxdigit((unsigned char)c) || c == ':';
}

static size_t match_mail(const char *s, size_t n)
{
    size_t a = span(s, n, mail_char);
    if (a == 0 || a >= n || s[a] != '@')
        return 0;
    size_t b = span(s + a + 1, n - a - 1, host_char);
    return b > 2 && memchr(s + a + 1, '.', b) ? a + 1 + b : 0;
}

static size_t match_mac(const char *s, size_t n)
{
    if (n < 17 || (n > 17 && isalnum((unsigned char)s[17])))
        return 0;
    for (int i = 0; i < 17; i++)
        if (i % 3 == 2 ? s[i] != s[2] || (s[i] != ':' && s[i] != '-') : !isxdigit((unsigned char)s[i]))
            return 0;
    return 17;
}

static size_t match_v4(const char *s, size_t n, int *local)
{
    int v[4];
    size_t i = 0;
    for (int k = 0; k < 4; k++) {
        size_t from = i;
        v[k] = 0;
        while (i < n && isdigit((unsigned char)s[i]) && i - from < 3)
            v[k] = v[k] * 10 + (s[i++] - '0');
        if (i == from || v[k] > 255)
            return 0;
        if (k < 3 && (i >= n || s[i++] != '.'))
            return 0;
    }
    if (i < n && (isalnum((unsigned char)s[i]) || (s[i] == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1]))))
        return 0;
    *local = v[0] == 0 || v[0] == 10 || v[0] == 127 || v[0] == 255 || (v[0] == 192 && v[1] == 168) || (v[0] == 172 && v[1] >= 16 && v[1] <= 31);
    return i;
}

static size_t match_v6(const char *s, size_t n)
{
    size_t len = span(s, n, v6_char), colons = 0;
    int pair = 0;
    for (size_t i = 0; i < len; i++) {
        colons += s[i] == ':';
        pair |= i && s[i] == ':' && s[i - 1] == ':';
    }
    if (len < 6 || (len < n && isalnum((unsigned char)s[len])))
        return 0;
    return colons == 7 || (pair && colons >= 3) ? len : 0;
}

static size_t match_name(const char *s, size_t n, const char *const *names, int nnames)
{
    for (int i = 0; i < nnames; i++) {
        size_t len = strlen(names[i]);
        if (len >= 3 && len <= n && memcmp(s, names[i], len) == 0 && (len == n || !is_word(s[len])))
            return len;
    }
    return 0;
}

static size_t match_secret(const char *s, size_t n, size_t *keep)
{
    static const char *const keys[] = {"access_token", "refresh_token", "id_token", "token", "password", "passwd", "secret", "client_secret",
                                       "user_code", "device_code", "auth_code", "authorization", "cookie", "session", "psn_id", "online_id",
                                       "onlineid", "account_id", "accountid", "serial"};
    size_t w = span(s, n, is_word);
    int known = 0;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && !known; i++)
        known = strlen(keys[i]) == w && strncasecmp(s, keys[i], w) == 0;
    size_t i = w;
    if (known && i < n && s[i] == '"')
        i++;
    while (known && i < n && s[i] == ' ')
        i++;
    if (!known || i >= n || (s[i] != '=' && s[i] != ':'))
        return 0;
    i++;
    while (i < n && s[i] == ' ')
        i++;
    if (i < n && s[i] == '"')
        i++;
    if (n - i > 7 && strncasecmp(s + i, "bearer ", 7) == 0)
        i += 7;
    *keep = i;
    while (i < n && !is_break(s[i]) && s[i] != '&' && s[i] != ',' && s[i] != ';')
        i++;
    return i > *keep ? i : 0;
}

static const char *run_label(const char *s, size_t len)
{
    size_t digits = 0, letters = 0, hex = 0;
    for (size_t i = 0; i < len; i++) {
        digits += isdigit((unsigned char)s[i]) != 0;
        letters += isalpha((unsigned char)s[i]) != 0;
        hex += isxdigit((unsigned char)s[i]) != 0;
    }
    if (len == ACCOUNT_LEN && hex == len && strncasecmp(s, "ffff", 4) != 0 && strncmp(s, "0000", 4) != 0)
        return "[id]";
    if (len == CONTENT_ID_LEN && s[6] == '-' && s[16] == '_' && s[19] == '-')
        return NULL;
    return len >= TOKEN_MIN && digits >= TOKEN_DIGITS && letters ? "[token]" : NULL;
}

void scrub_text(sbuf *out, const char *s, size_t n, const char *const *names, int nnames)
{
    int url = 0;
    for (size_t i = 0; i < n;) {
        const char *p = s + i;
        size_t left = n - i, len = 0, keep = 0;
        int local = 0;
        if (is_break(*p))
            url = 0;
        if (left >= 3 && memcmp(p, "://", 3) == 0) {
            url = 1;
            sb_putn(out, p, 3);
            i += 3;
            continue;
        }
        if (url && *p == '?') {
            while (i < n && !is_break(s[i]))
                i++;
            sb_puts(out, "?[removed]");
            continue;
        }
        if (!is_word(*p) && *p != ':') {
            sb_putc(out, *p);
            i++;
            continue;
        }
        if ((len = match_mail(p, left))) {
            sb_puts(out, "[email]");
        } else if ((len = match_name(p, left, names, nnames))) {
            sb_puts(out, "[user]");
        } else if ((len = match_mac(p, left))) {
            sb_puts(out, "[mac]");
        } else if ((len = match_v4(p, left, &local))) {
            if (local)
                sb_putn(out, p, len);
            else
                sb_puts(out, "[ip]");
        } else if ((len = match_v6(p, left))) {
            sb_puts(out, "[ip]");
        } else if ((len = match_secret(p, left, &keep))) {
            sb_putn(out, p, keep);
            sb_puts(out, "[removed]");
        } else if (*p == ':') {
            len = 1;
            sb_putc(out, ':');
        } else {
            len = span(p, left, is_word);
            const char *label = run_label(p, len);
            if (label)
                sb_puts(out, label);
            else
                sb_putn(out, p, len);
        }
        i += len;
    }
}
