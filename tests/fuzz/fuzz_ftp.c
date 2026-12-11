#include "fuzz.h"
#include "../../src/toolbox/ftpd.c"
#include "fsbox.h"

static tb_server g_fake = {.name = "fuzz", .lock = PTHREAD_MUTEX_INITIALIZER, .listen_fd = -1, .stop = 1};
static unsigned long g_runs;

static void fz_one(const uint8_t *d, size_t n)
{
    if (++g_runs % 256 == 0)
        box_reset();
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
        abort();
    int big = 4 << 20;
    setsockopt(sv[1], SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
    setsockopt(sv[0], SOL_SOCKET, SO_RCVBUF, &big, sizeof(big));
    fcntl(sv[1], F_SETFL, O_NONBLOCK);
    tb_client cl;
    memset(&cl, 0, sizeof(cl));
    cl.srv = &g_fake;
    cl.fd = sv[1];
    cl.aux_fd = -1;
    ftp_sess *s = calloc(1, sizeof(*s));
    s->c = &cl;
    s->fd = sv[1];
    s->pasv_fd = -1;
    s->logged = n == 0 || d[0] != 'U';
    str_copy(s->user, sizeof(s->user), "fuzz");
    str_copy(s->cwd, sizeof(s->cwd), "/");
    s->local.sin_family = AF_INET;
    s->local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    s->peer = s->local;
    size_t off = 0;
    int quit = 0;
    char line[FTP_LINE];
    while (!quit) {
        size_t room = sizeof(s->rbuf) - s->rlen;
        size_t take = n - off < room ? n - off : room;
        memcpy(s->rbuf + s->rlen, d + off, take);
        s->rlen += take;
        off += take;
        if (!take_line(s, line, sizeof(line)))
            break;
        if (strlen(line) >= sizeof(line))
            abort();
        quit = dispatch(s, line) != 0;
        char tmp[65536];
        while (recv(sv[0], tmp, sizeof(tmp), MSG_DONTWAIT) > 0) {
        }
        if (strlen(s->cwd) >= sizeof(s->cwd) || s->cwd[0] != '/')
            abort();
    }
    close_pasv(s);
    free(s->buf);
    free(s);
    close(sv[0]);
    close(sv[1]);
    box_check();
}

static const char *const dict[] = {"USER ", "PASS ", "CWD ", "CDUP\r\n", "PWD\r\n", "LIST ", "NLST ", "MLSD ", "MLST ",
                                   "SIZE ", "MDTM ", "RETR ", "STOR ", "APPE ", "REST ", "DELE ", "MKD ", "RMD ",
                                   "RNFR ", "RNTO ", "SITE CHMOD 777 ", "PORT 127,0,0,1,4,1\r\n", "EPRT |1|127.0.0.1|1025|\r\n",
                                   "EPRT |2|::1|1025|\r\n", "PASV\r\n", "EPSV\r\n", "STAT ", "TYPE I\r\n", "OPTS UTF8 ON\r\n",
                                   "/data/ps5-tools/secure", "/data/ps5-tools", "..", "/../", "\xff\xf4", "\xff\xff",
                                   "-la ", "\r\n", "/data/dir", "/mnt/usb0", "/user/home/10000000"};

static void fz_seeds(void)
{
    box_init("ftp");
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 12000;
    fz_add_str("SYST\r\nPWD\r\nCWD /data\r\nSIZE file.txt\r\nMDTM file.txt\r\nMLST file.txt\r\nSTAT dir\r\nCDUP\r\nPWD\r\n");
    fz_add_str("MKD /data/new\r\nRNFR /data/new\r\nRNTO /data/new2\r\nRMD /data/new2\r\nDELE /data/file.txt\r\n");
    fz_add_str("RNFR /data/ps5-tools\r\nRNTO /data/x\r\nRMD /data/ps5-tools/secure\r\nDELE /data/ps5-tools/secure/auth.json\r\n");
    fz_add_str("REST 100\r\nSTOR /data/up.bin\r\nAPPE /data/up.bin\r\nRETR /data/file.txt\r\nLIST -la /data\r\nNLST\r\nMLSD /\r\n");
    fz_add_str("PORT 127,0,0,1,4,1\r\nEPRT |1|127.0.0.1|1025|\r\nPASV\r\nEPSV\r\nABOR\r\nSITE CHMOD 755 /data/dir\r\nQUIT\r\n");
    fz_add_str("USER fuzz\r\nPASS x\r\nPWD\r\n");
}

FUZZ_MAIN("ftp")
