#include "fuzz.h"
#include "sshfake.h"

static unsigned long g_runs;

static void fz_one(const uint8_t *d, size_t n)
{
    if (++g_runs % 256 == 0)
        box_reset();
    uint8_t *framed = NULL;
    if (n && d[0] == 'F') {
        framed = malloc(n * 5 + 16);
        size_t o = 0, i = 1;
        while (i < n) {
            size_t l = d[i++];
            if (l > n - i)
                l = n - i;
            framed[o++] = 0;
            framed[o++] = 0;
            framed[o++] = (uint8_t)(l >> 8);
            framed[o++] = (uint8_t)l;
            memcpy(framed + o, d + i, l);
            o += l;
            i += l;
        }
        d = framed;
        n = o;
    }
    tb_client cl;
    ssh_sess *s = ssh_new(&cl, d, n);
    sftp_loop(s);
    for (int i = 0; i < SFTP_HANDLES; i++)
        if (s->h[i].used || s->h[i].fd >= 0 || s->h[i].dir)
            abort();
    free(s);
    free(framed);
    box_check();
}

static void q32(sbuf *b, uint32_t v)
{
    char p[4] = {(char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v};
    sb_putn(b, p, 4);
}

static void pstr(sbuf *b, const char *s)
{
    q32(b, (uint32_t)strlen(s));
    sb_puts(b, s);
}

static sbuf g_pkt;
static sbuf g_framed;
static uint32_t g_id;

static void pbegin(int type)
{
    sb_reset(&g_pkt);
    sb_putc(&g_pkt, (char)type);
    if (type != FX_INIT)
        q32(&g_pkt, ++g_id);
    else
        q32(&g_pkt, 3);
}

static void pend(sbuf *stream)
{
    q32(stream, (uint32_t)g_pkt.len);
    sb_putn(stream, g_pkt.p, g_pkt.len);
    if (g_pkt.len < 256) {
        sb_putc(&g_framed, (char)g_pkt.len);
        sb_putn(&g_framed, g_pkt.p, g_pkt.len);
    }
}

static void seed_basic(void)
{
    sbuf st;
    sb_init(&st);
    sb_reset(&g_framed);
    sb_putc(&g_framed, 'F');
    pbegin(FX_INIT); pend(&st);
    pbegin(FX_REALPATH); pstr(&g_pkt, "."); pend(&st);
    pbegin(FX_OPENDIR); pstr(&g_pkt, "/data"); pend(&st);
    pbegin(FX_READDIR); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_READDIR); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_CLOSE); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_OPEN); pstr(&g_pkt, "/data/file.txt"); q32(&g_pkt, 1); q32(&g_pkt, 0); pend(&st);
    pbegin(FX_READ); pstr(&g_pkt, "fh00"); q32(&g_pkt, 0); q32(&g_pkt, 0); q32(&g_pkt, 4096); pend(&st);
    pbegin(FX_FSTAT); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_CLOSE); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_OPEN); pstr(&g_pkt, "/data/new.bin"); q32(&g_pkt, 0x1a); q32(&g_pkt, 4); q32(&g_pkt, 0644); pend(&st);
    pbegin(FX_WRITE); pstr(&g_pkt, "fh00"); q32(&g_pkt, 0); q32(&g_pkt, 10); pstr(&g_pkt, "payload"); pend(&st);
    pbegin(FX_FSETSTAT); pstr(&g_pkt, "fh00"); q32(&g_pkt, 0x8000000d); q32(&g_pkt, 0); q32(&g_pkt, 3);
    q32(&g_pkt, 0600); q32(&g_pkt, 1); q32(&g_pkt, 2); q32(&g_pkt, 1); pstr(&g_pkt, "k"); pstr(&g_pkt, "v"); pend(&st);
    pbegin(FX_EXTENDED); pstr(&g_pkt, "fsync@openssh.com"); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_CLOSE); pstr(&g_pkt, "fh00"); pend(&st);
    pbegin(FX_MKDIR); pstr(&g_pkt, "/data/d2"); q32(&g_pkt, 4); q32(&g_pkt, 0755); pend(&st);
    pbegin(FX_RENAME); pstr(&g_pkt, "/data/new.bin"); pstr(&g_pkt, "/data/d2/n.bin"); pend(&st);
    pbegin(FX_EXTENDED); pstr(&g_pkt, "posix-rename@openssh.com"); pstr(&g_pkt, "/data/d2/n.bin"); pstr(&g_pkt, "/data/m.bin"); pend(&st);
    pbegin(FX_EXTENDED); pstr(&g_pkt, "statvfs@openssh.com"); pstr(&g_pkt, "/"); pend(&st);
    pbegin(FX_STAT); pstr(&g_pkt, "/data/m.bin"); pend(&st);
    pbegin(FX_LSTAT); pstr(&g_pkt, "/data/ps5-tools/secure/auth.json"); pend(&st);
    pbegin(FX_SETSTAT); pstr(&g_pkt, "/data/m.bin"); q32(&g_pkt, 1); q32(&g_pkt, 0); q32(&g_pkt, 1); pend(&st);
    pbegin(FX_READLINK); pstr(&g_pkt, "/data/m.bin"); pend(&st);
    pbegin(FX_REMOVE); pstr(&g_pkt, "/data/m.bin"); pend(&st);
    pbegin(FX_RMDIR); pstr(&g_pkt, "/data/d2"); pend(&st);
    pbegin(FX_RMDIR); pstr(&g_pkt, "/data/ps5-tools"); pend(&st);
    pbegin(FX_SYMLINK); pstr(&g_pkt, "/a"); pstr(&g_pkt, "/b"); pend(&st);
    fz_add_seed(st.p, st.len);
    fz_add_seed(g_framed.p, g_framed.len);
    sb_free(&st);
}

static const char *const dict[] = {"fh00", "fh01", "fh31", "fh99", "/data/ps5-tools/secure", "/../", "/data/file.txt",
                                   "posix-rename@openssh.com", "statvfs@openssh.com", "fsync@openssh.com",
                                   "\x00\x00\x00\x04", "\xff\xff\xff\xff", "\x80\x00\x00\x00"};

static void fz_seeds(void)
{
    box_init("sftp");
    sb_init(&ssh_out);
    sb_init(&g_pkt);
    sb_init(&g_framed);
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 8192;
    seed_basic();
}

FUZZ_MAIN("sftp")
