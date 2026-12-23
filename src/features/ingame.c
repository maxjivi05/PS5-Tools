#include "ingame.h"
#include "gamefix.h"
#include "lossless_convert.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../ingame/ig_graph.h"
#include "../platform/ingame.h"
#include "../platform/platform.h"

#include <dirent.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define GAMES_MAX 512
#define IDLE_MS 200
#define WATCH_MS 20
#define LOAD_MS 50
#define ARMED_MS 10
#define PULSE_MS 1000
#define PULSES 40
#define SEND_MS 1000
#define LOAD_WAIT_MS 15000
#define LATE_MS 20000
#define SLEPT_MS 5000
#define SETTLE_MS 10000
#define READ_MS 500
#define FG_LOG_MS 30000
#define HOLD_AGAIN_MS 50
#define HOLDS_MAX 14
#define MISSES_MAX 10
#define PROCS_MAX 512
#define PACK_CHUNK (64u << 10)
#define EARLY_MS 15000
#define FIRMWARE_UNKNOWN_FROM 0x1400
#define PACK_OTHER "/data/ps5-fg-ng/lsfg4.ngp"

extern const unsigned char ps5t_ingame[];
extern const size_t ps5t_ingame_len;
extern const unsigned char ps5t_ingame_stub[];
extern const size_t ps5t_ingame_stub_len;

#ifdef PS5T_INGAME_STAGE
#define MAY_ENABLE 0
#define PS5T_FG_STAGE IG_FG_STAGE_OFF
#else
#define MAY_ENABLE 1
#define PS5T_INGAME_STAGE IG_STAGE_FULL
#endif
#ifndef PS5T_FG_STAGE
#define PS5T_FG_STAGE IG_FG_STAGE_FULL
#endif

typedef struct {
    char title[16];
    int on;
    int own;
    int closed;
    int unfixed;
    ig_settings settings;
} game_choice;

enum { CLOSED_NO, CLOSED_FG, CLOSED_ALL, CLOSED_COUNT };
typedef enum { SESSION_NONE, SESSION_LOADING, SESSION_ACTIVE, SESSION_REFUSED } session_state;

typedef struct {
    session_state state;
    char title[16];
    plat_game game;
    uint64_t shared;
    int64_t since;
    int64_t sent_at;
    ig_why why;
    char detail[40];
    uint32_t seq;
    uint32_t revision;
    uint32_t enabled;
    uint32_t language;
    int misses;
    int holds;
    int saved;
    int marked;
    int64_t next_try;
    int64_t read_at;
    ig_settings sent;
    ig_outbox out;
    ig_fg_calls calls;
    int calls_said;
    ig_offer offers[IG_OFFERS];
    uint32_t offers_model;
    uint32_t pack_token;
    uint32_t pack_bytes;
    int64_t fg_logged;
    uint32_t make_w;
    int room_tried;
    int roomy;
    uint32_t make_h;
    uint32_t make_model;
    int64_t loaded_at;
} session;

static const char *const g_readings[IG_R_COUNT] = {"fps", "graph", "low1", "cpu", "cpu_temp", "soc_temp", "gpu_clock", "power", "fan", "memory"};
static const char *const g_closed[] = {"", "fg", "all"};
static const char *const g_positions[] = {"top", "bottom"};
static const char *const g_shortcuts[IG_KEYS_COUNT] = {"l3_r3", "l1_r1_l3", "l1_r1_touch"};
static const char *const g_models[IG_MODEL_COUNT] = {"3.1-fast", "3.1", "4"};
static const char *const g_targets[IG_TARGET_COUNT] = {"2x", "60", "90", "120"};
static const char *const g_fg_states[] = {"off", "waiting", "on", "refused"};
static const char *const g_languages[IG_LANG_COUNT] = {"en", "de", "es", "fr", "ja"};
static const char *const g_whys[IG_WHY_COUNT] = {
    [IG_WHY_LATE] = "ingame.why_late",           [IG_WHY_FORMAT] = "ingame.why_format",   [IG_WHY_COMPRESSED] = "ingame.why_compressed",
    [IG_WHY_LAYOUT] = "ingame.why_layout",       [IG_WHY_SIZE] = "ingame.why_size",       [IG_WHY_MEMORY] = "ingame.why_memory",
    [IG_WHY_COMMANDS] = "ingame.why_commands",   [IG_WHY_GPU] = "ingame.why_gpu",         [IG_WHY_OTHER_MOD] = "ingame.why_other_mod",
    [IG_WHY_NO_FLIP] = "ingame.why_no_flip",     [IG_WHY_NO_PAD] = "ingame.why_no_pad",   [IG_WHY_SYMBOLS] = "ingame.why_symbols",
    [IG_WHY_ACCESS] = "ingame.why_access",       [IG_WHY_FIRMWARE] = "ingame.why_firmware",
};
static const char *const g_fg_whys[IG_FG_WHY_COUNT] = {
    [IG_FG_NEXT_START] = "ingame.fg_why_next_start", [IG_FG_NO_PACK] = "ingame.fg_why_no_pack",     [IG_FG_BAD_PACK] = "ingame.fg_why_bad_pack",
    [IG_FG_MEMORY] = "ingame.fg_why_memory",         [IG_FG_BUFFERS] = "ingame.fg_why_buffers",     [IG_FG_FUNCTIONS] = "ingame.fg_why_functions",
    [IG_FG_DISPLAY] = "ingame.fg_why_display",       [IG_FG_FLIPS] = "ingame.fg_why_flips",
    [IG_FG_COMMANDS] = "ingame.fg_why_commands",     [IG_FG_SLOW] = "ingame.fg_why_slow",
};
static const struct {
    const char *library;
    const char *name;
    size_t at;
} g_fg_calls[] = {
    {"libkernel.sprx", "sceKernelMunmap", offsetof(ig_fg_calls, unmap)},
    {"libSceVideoOut.sprx", "sceVideoOutGetVblankStatus", offsetof(ig_fg_calls, vblank_status)},
    {"libSceVideoOut.sprx", "sceVideoOutGetResolutionStatus", offsetof(ig_fg_calls, resolution_status)},
    {"libSceVideoOut.sprx", "sceVideoOutSubmitFlip", offsetof(ig_fg_calls, submit_flip)},
    {"libkernel.sprx", "scePthreadCreate", offsetof(ig_fg_calls, thread_create)},
    {"libkernel.sprx", "sceKernelUsleep", offsetof(ig_fg_calls, sleep_us)},
};
static const char *const g_other_mods[] = {"ps5-mvfg", "auto-ps5-mvfg", "ps5-fg-ng", "ViceTuner", "ps5-lsfg", "ps5-fsr", "FloridaPerf", "120hz", "ps5-force-120hz"};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_thread;
static int g_started;
static int g_quit;
static int g_enabled;
static char g_firmware[16];
static ig_settings g_defaults;
static game_choice g_games[GAMES_MAX];
static int g_ngames;
static session g_now;
static ig_load g_load;

static int index_of(const char *const *names, int count, const char *name, int fallback)
{
    for (int i = 0; name && i < count; i++)
        if (strcmp(names[i], name) == 0)
            return i;
    return fallback;
}

static void settings_json(sbuf *b, const ig_settings *s)
{
    sb_printf(b, "{\"hud\":%s,\"position\":\"%s\",\"opacity\":%u,\"size\":%u,\"shortcut\":\"%s\",\"hold_ms\":%u,\"fg\":%s,\"fg_model\":\"%s\",\"fg_target\":\"%s\",\"readings\":[", s->hud ? "true" : "false",
              g_positions[s->position], s->opacity, s->size, g_shortcuts[s->shortcut], s->hold_ms, s->fg ? "true" : "false", g_models[s->fg_model], g_targets[s->fg_target]);
    for (int i = 0, n = 0; i < IG_R_COUNT; i++)
        if (s->readings >> i & 1)
            sb_printf(b, "%s\"%s\"", n++ ? "," : "", g_readings[i]);
    sb_puts(b, "]}");
}

static void settings_read(ig_settings *s, const jval *o)
{
    s->hud = (uint32_t)json_bool(o, "hud", (int)s->hud);
    s->position = (uint32_t)index_of(g_positions, 2, json_str(o, "position", NULL), (int)s->position);
    s->opacity = (uint32_t)json_int(o, "opacity", s->opacity, IG_OPACITY_MIN, IG_OPACITY_MAX);
    s->size = (uint32_t)json_int(o, "size", s->size, IG_SIZE_MIN, IG_SIZE_MAX);
    s->shortcut = (uint32_t)index_of(g_shortcuts, IG_KEYS_COUNT, json_str(o, "shortcut", NULL), (int)s->shortcut);
    s->hold_ms = (uint32_t)json_int(o, "hold_ms", s->hold_ms, IG_HOLD_MIN, IG_HOLD_MAX);
    s->fg = (uint32_t)json_bool(o, "fg", (int)s->fg);
    s->fg_model = (uint32_t)index_of(g_models, IG_MODEL_COUNT, json_str(o, "fg_model", NULL), (int)s->fg_model);
    s->fg_target = (uint32_t)index_of(g_targets, IG_TARGET_COUNT, json_str(o, "fg_target", NULL), (int)s->fg_target);
    const jval *list = json_get(o, "readings");
    if (list && list->t == J_ARR) {
        s->readings = 0;
        for (const jval *v = list->child; v; v = v->next) {
            int i = v->t == J_STR ? index_of(g_readings, IG_R_COUNT, v->s, -1) : -1;
            if (i >= 0)
                s->readings |= 1u << i;
        }
    }
    ig_settings_fix(s);
}

static game_choice *choice(const char *title, int make)
{
    for (int i = 0; i < g_ngames; i++)
        if (strcmp(g_games[i].title, title) == 0)
            return &g_games[i];
    if (!make || g_ngames == GAMES_MAX)
        return NULL;
    game_choice *g = &g_games[g_ngames++];
    memset(g, 0, sizeof(*g));
    str_copy(g->title, sizeof(g->title), title);
    g->settings = g_defaults;
    return g;
}

static int64_t early_ms(void)
{
    const char *own = plat_is_console() ? NULL : getenv("PS5T_INGAME_EARLY_MS");
    return own ? atoi(own) : EARLY_MS;
}

static int title_ok(const char *title)
{
    return title && is_title_id(title) && strncmp(title, "PPSA", 4) == 0;
}

static void choices_json(sbuf *b)
{
    sb_printf(b, "\"enabled\":%s,\"defaults\":", g_enabled ? "true" : "false");
    settings_json(b, &g_defaults);
    sb_puts(b, ",\"games\":{");
    for (int i = 0; i < g_ngames; i++) {
        sb_printf(b, "%s\"%s\":{\"on\":%s", i ? "," : "", g_games[i].title, g_games[i].on ? "true" : "false");
        if (g_games[i].closed)
            sb_printf(b, ",\"closed\":\"%s\"", g_closed[g_games[i].closed]);
        if (g_games[i].unfixed)
            sb_puts(b, ",\"close_fix\":false");
        if (g_games[i].own) {
            sb_puts(b, ",\"settings\":");
            settings_json(b, &g_games[i].settings);
        }
        sb_putc(b, '}');
    }
    sb_putc(b, '}');
}

static int save(void)
{
    char path[PS5T_PATH_MAX];
    sbuf b;
    sb_init(&b);
    sb_putc(&b, '{');
    choices_json(&b);
    sb_putc(&b, '}');
    config_path(path, sizeof(path), "ingame.json");
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0600);
    sb_free(&b);
    if (rc != 0)
        log_msg("ingame: could not save the settings");
    return rc;
}

static jval *read_json(const char *name)
{
    char path[PS5T_PATH_MAX];
    char *text = NULL;
    size_t len = 0;
    config_path(path, sizeof(path), name);
    if (fs_read_all(path, &text, &len, 1 << 20) != 0)
        return NULL;
    jval *o = json_parse(text, len);
    free(text);
    return o;
}

static void load(void)
{
    ig_settings_defaults(&g_defaults);
    jval *o = read_json("ingame.json");
    if (!o)
        return;
    g_enabled = json_bool(o, "enabled", 0);
    const jval *d = json_get(o, "defaults"), *games = json_get(o, "games");
    if (d)
        settings_read(&g_defaults, d);
    for (const jval *v = games && games->t == J_OBJ ? games->child : NULL; v; v = v->next) {
        game_choice *g = title_ok(v->key) ? choice(v->key, 1) : NULL;
        if (!g)
            continue;
        const jval *own = json_get(v, "settings");
        g->on = json_bool(v, "on", 0);
        g->closed = index_of(g_closed, CLOSED_COUNT, json_str(v, "closed", NULL), 0);
        g->unfixed = !json_bool(v, "close_fix", 1);
        g->own = own && own->t == J_OBJ;
        if (g->own)
            settings_read(&g->settings, own);
    }
    json_free(o);
}

int ingame_apply(const jval *o)
{
    const char *title = json_str(o, "title", NULL);
    if (title && !title_ok(title))
        return -1;
    pthread_mutex_lock(&g_lock);
    const jval *defaults = json_get(o, "defaults"), *own = json_get(o, "settings");
    int had_games = g_ngames, had_enabled = g_enabled;
    ig_settings had_defaults = g_defaults;
    game_choice *g = title ? choice(title, 1) : NULL;
    if (title && !g) {
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    game_choice had = g ? *g : (game_choice){0};
    g_enabled = json_bool(o, "enabled", g_enabled);
    if (defaults && defaults->t == J_OBJ)
        settings_read(&g_defaults, defaults);
    if (g) {
        g->closed = 0;
        g->on = json_bool(o, "on", g->on);
        g->unfixed = !json_bool(o, "close_fix", !g->unfixed);
        if (own && own->t == J_OBJ) {
            if (!g->own)
                g->settings = g_defaults;
            g->own = 1;
            settings_read(&g->settings, own);
        } else if (own && own->t == J_NULL) {
            g->own = 0;
        }
    }
    int rc = save() == 0 ? 0 : -2;
    if (rc != 0) {
        g_enabled = had_enabled;
        g_defaults = had_defaults;
        g_ngames = had_games;
        if (g)
            *g = had;
    }
    pthread_mutex_unlock(&g_lock);
    changes_bump(CH_INGAME);
    return rc;
}

static const char *state_name(const session *s)
{
    if (s->state == SESSION_LOADING)
        return "loading";
    if (s->state == SESSION_REFUSED || s->out.state == IG_REFUSED)
        return "refused";
    if (s->out.state == IG_READY)
        return "ready";
    if (s->out.state == IG_QUIET)
        return "quiet";
    return s->out.state == IG_DISABLED ? "disabled" : "waiting";
}

void ingame_json(sbuf *b)
{
    pthread_mutex_lock(&g_lock);
    const session *s = &g_now;
    sb_putc(b, '{');
    choices_json(b);
    const gamefix *fix;
    sb_puts(b, ",\"close_fixes\":[");
    for (size_t i = 0; (fix = gamefix_at(i)); i++)
        sb_printf(b, "%s\"%s\"", i ? "," : "", fix->title);
    sb_putc(b, ']');
    if (g_firmware[0])
        sb_printf(b, ",\"blocked\":\"%s\",\"firmware\":\"%s\"", g_whys[IG_WHY_FIRMWARE], g_firmware);
    if (s->state != SESSION_NONE) {
        ig_why why = s->state == SESSION_REFUSED ? s->why : (ig_why)s->out.why;
        char format[24];
        snprintf(format, sizeof(format), "%016llx", (unsigned long long)s->out.format);
        sb_printf(b, ",\"session\":{\"title\":\"%s\",\"state\":\"%s\",\"width\":%u,\"height\":%u", s->title, state_name(s), s->out.width, s->out.height);
        if (strcmp(state_name(s), "refused") == 0 && why > IG_WHY_NONE && why < IG_WHY_COUNT) {
            sb_printf(b, ",\"why\":\"%s\",\"detail\":", g_whys[why]);
            sb_json_str(b, why == IG_WHY_FORMAT ? format : s->detail);
        }
        const ig_outbox *f = &s->out;
        if (f->fg_state > IG_FG_OFF && f->fg_state <= IG_FG_REFUSED) {
            sb_printf(b, ",\"fg\":{\"state\":\"%s\",\"model\":\"%s\",\"fps\":%u,\"shown\":%u,\"hz\":%u,\"vrr\":%s,\"mb\":%u", g_fg_states[f->fg_state],
                      g_models[f->settings.fg_model < IG_MODEL_COUNT ? f->settings.fg_model : 0], (f->fps_x10 + 5) / 10, (f->shown_x10 + 5) / 10, f->display_hz,
                      f->vrr ? "true" : "false", f->fg_mb);
            if (f->fg_why > IG_FG_NONE && f->fg_why < IG_FG_WHY_COUNT)
                sb_printf(b, ",\"why\":\"%s\"", f->fg_why == IG_FG_NO_PACK && s->make_w ? "ingame.fg_why_after_close" : g_fg_whys[f->fg_why]);
            sb_putc(b, '}');
        }
        sb_putc(b, '}');
    }
    sb_putc(b, '}');
    pthread_mutex_unlock(&g_lock);
}

static int remember(const session *s)
{
    char path[PS5T_PATH_MAX], text[256];
    config_path(path, sizeof(path), "ingame-session.json");
    int n = snprintf(text, sizeof(text), "{\"title\":\"%s\",\"pid\":%d,\"started\":\"%lld\",\"shared\":\"%llx\"}", s->title, s->game.pid,
                     (long long)s->game.started, (unsigned long long)s->shared);
    if (fs_write_atomic(path, text, (size_t)n, 0600) == 0)
        return 0;
    log_msg("ingame: could not save the session, the module stays off");
    return -1;
}

static int read_block(session *s, uint64_t at, void *buf, size_t bytes)
{
    ig_ops ops;
    plat_game_ops(&s->game, &ops);
    return ops.read(ops.ctx, at, buf, bytes);
}

static int read_outbox(session *s, ig_outbox *out)
{
    for (int i = 0; i < 3; i++)
        if (read_block(s, s->shared + offsetof(ig_shared, outbox), out, sizeof(*out)) == 0 && ig_outbox_ok(out))
            return 0;
    return -1;
}

static void readopt(session *s)
{
    jval *o = read_json("ingame-session.json");
    if (!o)
        return;
    ig_shared seen;
    s->game.pid = (int)json_int(o, "pid", 0, 0, INT32_MAX);
    s->game.started = strtoll(json_str(o, "started", "0"), NULL, 10);
    s->shared = strtoull(json_str(o, "shared", "0"), NULL, 16);
    str_copy(s->title, sizeof(s->title), json_str(o, "title", ""));
    json_free(o);
    if (s->game.pid > 1 && s->shared && title_ok(s->title) && plat_game_alive(&s->game) && read_block(s, s->shared, &seen, sizeof(seen)) == 0 &&
        seen.magic == IG_MAGIC && seen.abi == IG_ABI && seen.bytes == sizeof(seen) && ig_inbox_ok(&seen.inbox)) {
        s->state = SESSION_ACTIVE;
        s->saved = 1;
        s->seq = seen.inbox.seq;
        s->revision = seen.inbox.revision;
        s->sent = seen.inbox.settings;
        s->enabled = seen.inbox.enabled;
        s->language = seen.inbox.language;
        s->calls = seen.inbox.calls;
        s->pack_token = seen.inbox.pack_token;
        s->pack_bytes = seen.inbox.pack_bytes;
        memcpy(s->offers, seen.inbox.offers, sizeof(s->offers));
        s->offers_model = s->sent.fg ? s->sent.fg_model : IG_MODEL_COUNT;
        log_msg("ingame: found the module again in %s", s->title);
    } else {
        if (s->game.pid > 1 && plat_game_wake(&s->game) != 0)
            log_msg("ingame: could not wake %s", s->title);
        memset(s, 0, sizeof(*s));
    }
}

static uint32_t language(void)
{
    ps5t_config c;
    config_get(&c);
    return (uint32_t)index_of(g_languages, IG_LANG_COUNT, c.language, IG_LANG_EN);
}

static void wanted(const char *title, uint32_t *on, ig_settings *settings)
{
    const game_choice *g = choice(title, 0);
    *on = g_enabled && g && g->on;
    *settings = g && g->own ? g->settings : g_defaults;
}

static int read_pack(const char *path, char **file, size_t *bytes)
{
    *file = NULL;
    if (fs_read_all(path, file, bytes, IG_PACK_MAX) == 0 && ig_graph_check(*file, *bytes) == 0)
        return 0;
    free(*file);
    *file = NULL;
    return -1;
}

static int pack_name(const char *name, uint32_t model)
{
    char tail[24];
    size_t n = strlen(name), t = (size_t)snprintf(tail, sizeof(tail), "-%s.ngp", g_models[model]);
    return n > t && name[0] >= '1' && name[0] <= '9' && strcmp(name + n - t, tail) == 0 && strspn(name, "0123456789x") == n - t;
}

static int other_pack(uint32_t model, char *path, size_t cap)
{
    char *file;
    size_t bytes;
    ps5t_path(path, cap, "%s", PACK_OTHER);
    if (read_pack(path, &file, &bytes) != 0)
        return -1;
    uint32_t states = ((const igp_header *)(const void *)file)->states;
    free(file);
    return (model == IG_MODEL_4) == (states == 2) ? 0 : -1;
}

static int add_offer(session *s, int n, const char *path)
{
    static ig_lsfg graph;
    char *file;
    size_t bytes;
    if (n == IG_OFFERS || read_pack(path, &file, &bytes) != 0)
        return n;
    if (ig_graph_open(&graph, file, bytes, IG_ADDED_MAX) == 0) {
        int seen = 0;
        for (int i = 0; i < n; i++)
            seen |= s->offers[i].width == graph.pack->frame_w && s->offers[i].height == graph.pack->frame_h;
        if (!seen)
            s->offers[n++] = (ig_offer){graph.pack->frame_w, graph.pack->frame_h, (uint32_t)graph.images_bytes, (uint32_t)graph.fixed_bytes};
    }
    free(file);
    return n;
}

static void find_offers(session *s)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    int n = 0;
    memset(s->offers, 0, sizeof(s->offers));
    s->offers_model = s->sent.fg ? s->sent.fg_model : IG_MODEL_COUNT;
    config_path(dir, sizeof(dir), "lossless");
    DIR *d = s->sent.fg ? opendir(dir) : NULL;
    for (struct dirent *e = d ? readdir(d) : NULL; e; e = readdir(d))
        if (pack_name(e->d_name, s->sent.fg_model) && (size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < sizeof(path))
            n = add_offer(s, n, path);
    if (d)
        closedir(d);
    if (s->sent.fg && other_pack(s->sent.fg_model, path, sizeof(path)) == 0)
        add_offer(s, n, path);
}

static void find_calls(session *s)
{
    for (size_t i = 0; i < sizeof(g_fg_calls) / sizeof(g_fg_calls[0]); i++) {
        int wish = ig_inject_wish(&g_load, g_fg_calls[i].library, g_fg_calls[i].name);
        uint64_t at = wish < 0 ? 0 : g_load.wishes[wish].at;
        memcpy((uint8_t *)&s->calls + g_fg_calls[i].at, &at, sizeof(at));
        if (!at && s->sent.fg && g_load.surveyed && !s->calls_said)
            log_msg("ingame: %s was not found", g_fg_calls[i].name);
    }
    s->calls_said = g_load.surveyed;
}

static int send_pack(session *s, const char *path)
{
    char *file;
    size_t bytes;
    if (read_pack(path, &file, &bytes) != 0)
        return -1;
    const igp_header *h = (const void *)file;
    int rc = h->frame_w == s->out.width && h->frame_h == s->out.height ? 0 : -1;
    for (size_t at = 0; at < bytes && rc == 0; at += PACK_CHUNK)
        rc = plat_game_write(&s->game, s->out.pack_at + at, file + at, bytes - at < PACK_CHUNK ? bytes - at : PACK_CHUNK);
    free(file);
    if (rc == 0) {
        s->pack_bytes = (uint32_t)bytes;
        log_msg("ingame: %s handed over (%u bytes)", path, s->pack_bytes);
    }
    return rc;
}

static void answer_pack(session *s)
{
    char name[64], path[PS5T_PATH_MAX];
    uint32_t model = s->out.settings.fg_model;
    s->pack_token = s->out.pack_token;
    s->pack_bytes = 0;
    if (model >= IG_MODEL_COUNT || !s->out.pack_at)
        return;
    snprintf(name, sizeof(name), "lossless/%ux%u-%s.ngp", s->out.width, s->out.height, g_models[model]);
    config_path(path, sizeof(path), name);
    if (send_pack(s, path) != 0 && (other_pack(model, path, sizeof(path)) != 0 || send_pack(s, path) != 0))
        log_msg("ingame: no LSFG %s file for %u x %u", g_models[model], s->out.width, s->out.height);
}

static void log_fg(session *s, const ig_outbox *is)
{
    const ig_outbox *was = &s->out;
    int64_t now = now_mono_ms();
    int due = is->fg_state == IG_FG_ON && now > s->fg_logged + FG_LOG_MS;
    if (!due && was->fg_state == is->fg_state && was->fg_why == is->fg_why && was->fg_times == is->fg_times && was->display_hz == is->display_hz && was->vrr == is->vrr &&
        was->fg_mb == is->fg_mb)
        return;
    s->fg_logged = now;
    const char *why = is->fg_why && is->fg_why < IG_FG_WHY_COUNT ? g_fg_whys[is->fg_why] : "";
    log_msg("ingame: frame generation %s %s x%u, game %u.%u, shown %u.%u, screen %u%s, %u MB, %u lost, %u us", g_fg_states[is->fg_state & 3], why, is->fg_times,
            is->fps_x10 / 10, is->fps_x10 % 10, is->shown_x10 / 10, is->shown_x10 % 10, is->display_hz, is->vrr ? " VRR" : "", is->fg_mb, is->fg_lost, is->cost_us);
}

static ig_inbox next_inbox(session *s)
{
    ig_inbox in = {.seq = ++s->seq ? s->seq : (s->seq = 1), .enabled = s->enabled, .language = s->language, .revision = s->revision, .settings = s->sent, .calls = s->calls, .stage = PS5T_FG_STAGE, .pack_token = s->pack_token, .pack_bytes = s->pack_bytes};
    memcpy(in.offers, s->offers, sizeof(in.offers));
    if (s->state == SESSION_ACTIVE)
        plat_sensors(&in.sensors);
    else
        in.sensors = (ig_sensors){-1, -1, -1, -1, -1, -1};
    in.sum = ig_sum(&in, offsetof(ig_inbox, sum));
    return in;
}

static void refuse(session *s, ig_why why, const char *detail)
{
    s->state = SESSION_REFUSED;
    s->why = why;
    str_copy(s->detail, sizeof(s->detail), detail);
    log_msg("ingame: %s left alone: %s %s", s->title, g_whys[why], detail);
}

static const char *other_mod(void)
{
    plat_proc *procs = malloc(PROCS_MAX * sizeof(*procs));
    const char *found = NULL;
    int n = procs ? plat_proc_list(procs, PROCS_MAX) : 0;
    for (int i = 0; i < n && !found; i++)
        for (size_t k = 0; k < sizeof(g_other_mods) / sizeof(g_other_mods[0]) && !found; k++)
            if (strncmp(procs[i].name, g_other_mods[k], strlen(g_other_mods[k])) == 0)
                found = g_other_mods[k];
    free(procs);
    return found;
}

static void look(session *s)
{
    char ids[PLAT_MAX_TITLES][16];
    pthread_mutex_lock(&g_lock);
    int enabled = g_enabled;
    pthread_mutex_unlock(&g_lock);
    int n = enabled ? plat_running_titles(ids, PLAT_MAX_TITLES) : 0;
    for (int i = 0; i < n; i++) {
        uint32_t on;
        pthread_mutex_lock(&g_lock);
        wanted(ids[i], &on, &s->sent);
        pthread_mutex_unlock(&g_lock);
        if (!on || !title_ok(ids[i]) || plat_game_find(ids[i], &s->game) != 0)
            continue;
        str_copy(s->title, sizeof(s->title), ids[i]);
        s->state = SESSION_LOADING;
        s->since = now_mono_ms();
        memset(&g_load, 0, sizeof(g_load));
        s->enabled = 0;
        s->revision = 1;
        s->language = language();
        if (g_firmware[0]) {
            refuse(s, IG_WHY_FIRMWARE, g_firmware);
            return;
        }
        log_msg("ingame: %s found %lld ms after its start", s->title, (long long)plat_game_age_ms(&s->game));
        const char *mod = other_mod();
        if (plat_game_age_ms(&s->game) > LATE_MS)
            refuse(s, IG_WHY_LATE, "");
        else if (mod)
            refuse(s, IG_WHY_OTHER_MOD, mod);
        return;
    }
}

static int watching(void)
{
    int any = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; g_enabled && i < g_ngames; i++)
        any |= g_games[i].on;
    pthread_mutex_unlock(&g_lock);
    return any;
}

static int64_t pause_ms(const session *s)
{
    if (s->state == SESSION_NONE)
        return watching() ? WATCH_MS : IDLE_MS;
    if (s->state == SESSION_LOADING)
        return g_load.armed ? ARMED_MS : LOAD_MS;
    return IDLE_MS;
}

static int running(void)
{
    return !__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE);
}

static int slept(int64_t mono, int64_t wall)
{
    return now_mono_ms() - mono > SLEPT_MS || now_unix() - wall > SLEPT_MS / 1000 + 1;
}

typedef struct {
    const session *s;
    int64_t mono;
    int64_t wall;
} attempt;

static int switched_on(const session *s)
{
    uint32_t on;
    ig_settings settings;
    pthread_mutex_lock(&g_lock);
    wanted(s->title, &on, &settings);
    pthread_mutex_unlock(&g_lock);
    return (int)on;
}

static int on_time(const session *s)
{
    int64_t age = plat_game_age_ms(&s->game);
    return age > -SLEPT_MS && age <= LATE_MS;
}

static int may_load(void *asker)
{
    const attempt *a = asker;
    return running() && !slept(a->mono, a->wall) && switched_on(a->s) && (g_load.armed || on_time(a->s));
}

static void disarm(session *s)
{
    ig_ops ops;
    if (!g_load.armed)
        return;
    plat_game_ops(&s->game, &ops);
    log_msg("ingame: import of %s %s", s->title, ig_inject_undo(&g_load, &ops) == 0 ? "put back" : "NOT put back, it passes every call on");
}

static void fix_closing(const session *s, const ig_ops *ops)
{
    static const char *const said[] = {
        [GAMEFIX_DONE] = "is in", [GAMEFIX_THERE] = "was in already", [GAMEFIX_OTHER_CODE] = "does not fit this version", [GAMEFIX_FAILED] = "could not be written"};
    const gamefix *f = MAY_ENABLE ? gamefix_find(s->title) : NULL;
    uint8_t seen[GAMEFIX_WINDOW];
    char hex[GAMEFIX_WINDOW * 2 + 1];
    if (!f)
        return;
    pthread_mutex_lock(&g_lock);
    const game_choice *g = choice(s->title, 0);
    int off = g && g->unfixed;
    pthread_mutex_unlock(&g_lock);
    if (off)
        return;
    gamefix_result r = gamefix_apply(f, &g_load.target, ops, seen);
    for (size_t i = 0; i < sizeof(seen); i++)
        snprintf(hex + i * 2, 3, "%02x", seen[i]);
    log_msg("ingame: the closing fix for %s %s (%s)", s->title, said[r], hex);
}

static void make_room(session *s, const ig_ops *ops)
{
    static const char *const said[] = {
        [GAMEFIX_DONE] = "lowered to make room", [GAMEFIX_THERE] = "was lowered already", [GAMEFIX_OTHER_CODE] = "is not where this version keeps it", [GAMEFIX_FAILED] = "could not be changed"};
    const gameroom *r = MAY_ENABLE && s->sent.fg ? gameroom_find(s->title) : NULL;
    if (!r || s->room_tried)
        return;
    s->room_tried = 1;
    gamefix_result got = gameroom_set(r, &g_load.target, ops, 1);
    s->roomy = got == GAMEFIX_DONE || got == GAMEFIX_THERE;
    log_msg("ingame: the graphics memory limit of %s %s", s->title, said[got]);
}

static void give_room_back(session *s, const ig_ops *ops)
{
    const gameroom *r = s->roomy ? gameroom_find(s->title) : NULL;
    if (!r)
        return;
    s->roomy = 0;
    log_msg("ingame: the graphics memory limit of %s %s", s->title, gameroom_set(r, &g_load.target, ops, 0) == GAMEFIX_DONE ? "put back" : "NOT put back");
}

static void try_load(session *s)
{
    if (now_mono_ms() < s->next_try)
        return;
    if (!switched_on(s)) {
        ig_ops back;
        plat_game_ops(&s->game, &back);
        give_room_back(s, &back);
        disarm(s);
        memset(s, 0, sizeof(*s));
        return;
    }
    if (!g_load.armed && !on_time(s)) {
        refuse(s, IG_WHY_LATE, "");
        return;
    }
    ig_ops ops;
    ig_inject_result r;
    attempt a = {s, now_mono_ms(), now_unix()};
    plat_game_ops(&s->game, &ops);
    ops.asker = &a;
    ops.allowed = may_load;
    if (!s->calls_said)
        find_calls(s);
    if (!s->marked)
        find_offers(s);
    ig_inbox in = next_inbox(s);
    const ig_images images = {ps5t_ingame, ps5t_ingame_len, ps5t_ingame_stub, ps5t_ingame_stub_len, plat_tsc_hz()};
    g_load.stage = PS5T_INGAME_STAGE;
    if (!s->marked) {
        s->marked = 1;
        remember(s);
    }
    ig_inject_state state = ig_inject(&g_load, &ops, &images, &in, &r);
    if (state == IG_INJECT_ARMED) {
        make_room(s, &ops);
        return;
    }
    if (state == IG_INJECT_DONE) {
        s->state = SESSION_ACTIVE;
        s->shared = r.shared;
        s->sent_at = s->loaded_at = now_mono_ms();
        s->saved = remember(s) == 0;
        log_msg("ingame: module loaded into %s (pid %d)", s->title, s->game.pid);
        fix_closing(s, &ops);
    } else if (state != IG_INJECT_LATER || now_mono_ms() > s->since + LOAD_WAIT_MS || (r.held && ++s->holds == HOLDS_MAX) || slept(a.mono, a.wall)) {
        give_room_back(s, &ops);
        disarm(s);
        refuse(s, r.why, r.detail);
    } else if (r.held) {
        s->next_try = now_mono_ms() + s->holds * HOLD_AGAIN_MS;
    }
}

static void adopt(session *s, const ig_outbox *out)
{
    ig_settings got = out->settings;
    ig_settings_fix(&got);
    s->revision = out->revision;
    s->sent = got;
    game_choice *g = choice(s->title, 1);
    if (!g)
        return;
    g->own = 1;
    if (got.fg && g->closed == CLOSED_FG)
        g->closed = CLOSED_NO;
    g->settings = got;
    save();
}

static void learn_from_end(const session *s)
{
    if (!s->loaded_at || now_mono_ms() - s->loaded_at >= early_ms())
        return;
    pthread_mutex_lock(&g_lock);
    game_choice *g = choice(s->title, 1);
    if (g) {
        g->closed = s->sent.fg ? CLOSED_FG : CLOSED_ALL;
        if (g->closed == CLOSED_ALL) {
            g->on = 0;
        } else {
            if (!g->own)
                g->settings = g_defaults;
            g->own = 1;
            g->settings.fg = 0;
        }
        log_msg("ingame: %s closed %lld ms after the module went in, %s switched off for it", s->title, (long long)(now_mono_ms() - s->loaded_at), g->closed == CLOSED_ALL ? "the module is" : "frame generation is");
        save();
    }
    pthread_mutex_unlock(&g_lock);
    changes_bump(CH_INGAME);
}

static void plan_pack(session *s, const ig_outbox *is)
{
    uint32_t model = is->settings.fg_model;
    int needed = is->fg_state == IG_FG_REFUSED && is->fg_why == IG_FG_NO_PACK && is->width && is->height && model < IG_MODEL_COUNT;
    if (is->fg_state == IG_FG_ON)
        s->make_w = 0;
    if (!needed || (s->make_w == is->width && s->make_h == is->height && s->make_model == model) || !lossless_convert_can(g_models[model]))
        return;
    s->make_w = is->width;
    s->make_h = is->height;
    s->make_model = model;
    log_msg("ingame: LSFG %s for %u x %u is made after the game", g_models[model], s->make_w, s->make_h);
}

static void talk(session *s)
{
    ig_outbox out;
    uint32_t on, lang = language();
    ig_settings want;
    int64_t now = now_mono_ms();
    int heard = now >= s->read_at + READ_MS && read_outbox(s, &out) == 0, changed = 0;
    if (now >= s->read_at + READ_MS)
        s->read_at = now;
    if (heard)
        plan_pack(s, &out);
    pthread_mutex_lock(&g_lock);
    if (heard) {
        log_fg(s, &out);
        s->out = out;
        if (out.revision > s->revision || (out.revision == s->revision && !ig_settings_same(&out.settings, &s->sent))) {
            adopt(s, &out);
            changed = 1;
        }
    }
    wanted(s->title, &on, &want);
    pthread_mutex_unlock(&g_lock);
    if (changed)
        changes_bump_quiet(CH_INGAME);
    if (!s->saved && now >= s->sent_at + SEND_MS)
        s->saved = remember(s) == 0;
    on = on && s->saved && MAY_ENABLE;
    int differs = !ig_settings_same(&want, &s->sent), asked = heard && out.fg_flags & IG_FG_ASKING && out.pack_token != s->pack_token;
    if (asked)
        answer_pack(s);
    if (!differs && !asked && on == s->enabled && lang == s->language && now < s->sent_at + SEND_MS)
        return;
    if (differs) {
        s->revision++;
        s->sent = want;
    }
    if (s->sent.fg && s->offers_model != s->sent.fg_model)
        find_offers(s);
    s->enabled = on;
    s->language = lang;
    s->sent_at = now;
    ig_inbox in = next_inbox(s);
    if (plat_game_write(&s->game, s->shared + offsetof(ig_shared, inbox), &in, sizeof(in)) == 0)
        s->misses = 0;
    else if (++s->misses >= MISSES_MAX)
        refuse(s, IG_WHY_ACCESS, "write");
}

static void publish(const session *s)
{
    pthread_mutex_lock(&g_lock);
    g_now = *s;
    pthread_mutex_unlock(&g_lock);
}

static void rest(int64_t ms)
{
    int64_t until = now_mono_ms() + ms;
    while (running() && now_mono_ms() < until)
        sleep_ms(ms < LOAD_MS ? (unsigned)ms : LOAD_MS);
}

static void pulse(const session *s)
{
    static int64_t next;
    static int left;
    char text[96];
    if (PS5T_INGAME_STAGE == IG_STAGE_FULL)
        return;
    if (s->state == SESSION_NONE)
        left = PULSES;
    if (s->state == SESSION_NONE || !left || now_mono_ms() < next)
        return;
    next = now_mono_ms() + PULSE_MS;
    left--;
    plat_game_pulse(&s->game, text, sizeof(text));
    log_msg("ingame: test build, %lld ms after the start: %s", (long long)plat_game_age_ms(&s->game), text);
}

static void *ingame_thread(void *arg)
{
    (void)arg;
    session s = {0};
    if (!g_firmware[0])
        readopt(&s);
    while (running()) {
        publish(&s);
        int64_t mono = now_mono_ms(), wall = now_unix();
        rest(pause_ms(&s));
        pulse(&s);
        if (slept(mono, wall)) {
            if (s.state == SESSION_LOADING) {
                disarm(&s);
                refuse(&s, IG_WHY_LATE, "");
            }
            rest(SETTLE_MS);
        }
        if (s.state != SESSION_NONE && !plat_game_alive(&s.game)) {
            log_msg("ingame: %s closed", s.title);
            learn_from_end(&s);
            if (s.make_w)
                lossless_convert_size(g_models[s.make_model], (int)s.make_w, (int)s.make_h);
            memset(&s, 0, sizeof(s));
            memset(&g_load, 0, sizeof(g_load));
        }
        if (s.state != SESSION_NONE && plat_game_halted(&s.game))
            continue;
        if (s.state == SESSION_NONE)
            look(&s);
        else if (s.state == SESSION_LOADING)
            try_load(&s);
        else if (s.state == SESSION_ACTIVE)
            talk(&s);
    }
    disarm(&s);
    return NULL;
}

int ingame_start(void)
{
    if (g_started)
        return 0;
    load();
    int firmware = plat_firmware();
    if (firmware >= FIRMWARE_UNKNOWN_FROM)
        snprintf(g_firmware, sizeof(g_firmware), "%x.%02x", (unsigned)firmware >> 8, (unsigned)firmware & 0xff);
    if (thread_spawn(&g_thread, PS5T_STACK_SMALL, ingame_thread, NULL) != 0)
        return -1;
    g_started = 1;
    return 0;
}

void ingame_stop(void)
{
    if (!g_started)
        return;
    __atomic_store_n(&g_quit, 1, __ATOMIC_RELEASE);
    pthread_join(g_thread, NULL);
    g_started = 0;
}
