#include "fuzz.h"
#include "sshfake.h"

static unsigned long g_runs;

static void fz_one(const uint8_t *d, size_t n)
{
    if (++g_runs % 128 == 0)
        box_reset();
    tb_client cl;
    ssh_sess *s = ssh_new(&cl, d, n);
    s->pty = n && (d[0] & 1);
    char *nl = memchr(d, '\n', n);
    size_t first = nl ? (size_t)(nl - (const char *)d) : n;
    char line[SH_LINE + 64];
    if (first < sizeof(line)) {
        memcpy(line, d, first);
        line[first] = 0;
        if (strlen(line) < SH_LINE) {
            int quit = 0;
            sh_run_all(s, line, &quit);
        }
    }
    shell_loop(s);
    if (strlen(s->cwd) >= sizeof(s->cwd) || s->cwd[0] != '/')
        abort();
    free(s);
    box_check();
}

static const char *const dict[] = {"ls -la ", "cd ", "pwd\n", "cat ", "mkdir -p ", "rm -rf ", "rmdir ", "mv ", "cp ",
                                   "df ", "uptime\n", "uname -a\n", "echo ", "help\n", "exit\n", ";", "\"", "'", "\\",
                                   "\x1b[A", "\x7f", "\x03", "\x04", "\r\n", "/data/ps5-tools/secure", "/data/ps5-tools",
                                   "/data/dir", "..", "/", "*"};

static void fz_seeds(void)
{
    box_init("shell");
    sb_init(&ssh_out);
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 6000;
    fz_add_str("ls -la /data; cd /data; pwd; cat file.txt\nmkdir -p a/b/c; cp file.txt a/b/c/x; mv a/b/c/x y\n");
    fz_add_str("rm -rf /data/dir; rmdir /data/ps5-tools; rm -rf /data/ps5-tools/secure; rm -r /\n");
    fz_add_str("echo \"a;b\" 'c d' e\\ f; df /; uptime; uname -a; help; nosuch\nexit\n");
    fz_add_str("\x1b[Als\x7f\x7fpwd\r\n\x03" "cd /mnt/usb0\r\n\x04");
    fz_add_str("mv /data/file.txt /data/ps5-tools/secure/x; cp /data/ps5-tools/secure/auth.json /data/z\n");
}

FUZZ_MAIN("shell")
