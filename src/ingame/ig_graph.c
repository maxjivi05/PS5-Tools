#include "ig_graph.h"

#include <stddef.h>

#define FIXED_ALIGN 256u
#define TABLE_ALIGN 64u
#define SIDE_MAX 16384u
#define BINDINGS_MAX 128u
#define TABLE_MAX 0x4000u
#define FIXED_MAX (8u << 20)
#define NO_SLOT 0xffffffffu
#define BIT_WORDS (IG_GRAPH_IMAGES / 32u)

enum { PASS_BARRIER = 1, PASS_CHANGES = 2 };

static uint64_t up(uint64_t value, uint64_t align)
{
    return (value + align - 1) & ~(align - 1);
}

static int inside(const igp_header *h, uint32_t at, uint64_t count, uint32_t size)
{
    return at % 4 == 0 && at >= h->header_bytes && (uint64_t)at + count * size <= h->file_bytes;
}

static const igs_header *shader_at(const uint8_t *file, const igp_shader *s)
{
    return (const igs_header *)(const void *)(file + s->at);
}

static const igs_binding *binding_of(const igs_header *s, uint32_t binding)
{
    const igs_binding *b = (const igs_binding *)(s + 1);
    for (uint32_t i = 0; i < s->binding_count; i++)
        if (b[i].binding == binding)
            return &b[i];
    return NULL;
}

static int shader_ok(const igs_header *s, uint32_t bytes)
{
    if (bytes < sizeof(*s) || s->magic != IGS_MAGIC || s->binding_count > BINDINGS_MAX || s->header_bytes % 16 ||
        s->header_bytes < sizeof(*s) + (uint64_t)s->binding_count * sizeof(igs_binding) || !s->code_bytes || s->code_bytes % 4 ||
        (uint64_t)s->header_bytes + s->code_bytes > bytes)
        return 0;
    if ((s->wave_size != 32 && s->wave_size != 64) || s->user_words > 16 || !s->workgroup[0] || !s->workgroup[1] || !s->workgroup[2])
        return 0;
    if ((s->table_user_word != NO_SLOT && s->table_user_word >= s->user_words) || (s->table_user_word == NO_SLOT) != !s->binding_count ||
        s->table_bytes > TABLE_MAX)
        return 0;
    const igs_binding *b = (const igs_binding *)(s + 1);
    for (uint32_t i = 0; i < s->binding_count; i++) {
        uint32_t want = b[i].type == IGS_SAMPLED_IMAGE ? 48 : b[i].type == IGS_STORAGE_IMAGE ? 32 : 16;
        if (b[i].type < IGS_UNIFORM_BUFFER || b[i].type > IGS_STORAGE_IMAGE || b[i].stride != want || b[i].offset % 16 ||
            (uint64_t)b[i].offset + b[i].stride > s->table_bytes || (i && b[i].binding <= b[i - 1].binding))
            return 0;
    }
    return 1;
}

static int bind_ok(const igp_header *h, const igp_image *images, const igp_bind *b, uint32_t list_kind)
{
    if (b->kind >= IGP_BIND_KINDS || b->edge > 1 || b->nearest > 1 || b->zero)
        return 0;
    if (b->kind == IGP_BLOCK)
        return h->block_bytes && !b->image && !b->edge && !b->nearest;
    if (b->image >= h->image_count || (b->kind == IGP_WRITE && (b->edge || b->nearest)))
        return 0;
    uint32_t role = images[b->image].role;
    if (role == IGP_NEWER || role == IGP_OLDER)
        return b->kind == IGP_READ;
    if (role == IGP_ADDED)
        return b->kind == IGP_WRITE && list_kind == IGP_ADDED_LIST;
    if (role == IGP_SCRATCH)
        return b->kind == IGP_WRITE && list_kind == IGP_REAL;
    return 1;
}

static int pass_ok(const uint8_t *f, const igp_header *h, const igp_pass *pass, uint32_t list_kind)
{
    const igp_image *images = (const void *)(f + h->images_at);
    const igp_shader *shaders = (const void *)(f + h->shaders_at);
    if (pass->shader >= h->shader_count || !pass->groups_x || !pass->groups_y || pass->first_bind > h->bind_count ||
        pass->bind_count > h->bind_count - pass->first_bind)
        return 0;
    const igp_bind *b = (const igp_bind *)(const void *)(f + h->binds_at) + pass->first_bind;
    const igs_header *s = shader_at(f, &shaders[pass->shader]);
    uint32_t given = 0;
    for (uint32_t i = 0; i < pass->bind_count; i++) {
        if (!bind_ok(h, images, &b[i], list_kind) || (i && b[i].binding <= b[i - 1].binding))
            return 0;
        for (uint32_t j = 0; j < i && b[i].kind != IGP_BLOCK; j++)
            if (b[j].kind != IGP_BLOCK && b[j].image == b[i].image && (b[i].kind == IGP_WRITE || b[j].kind == IGP_WRITE))
                return 0;
        const igs_binding *at = binding_of(s, b[i].binding);
        if (at && at->type != (b[i].kind == IGP_BLOCK ? IGS_UNIFORM_BUFFER : b[i].kind == IGP_READ ? IGS_SAMPLED_IMAGE : IGS_STORAGE_IMAGE))
            return 0;
        given += at != NULL;
    }
    return given == s->binding_count;
}

int ig_graph_check(const void *file, uint64_t bytes)
{
    const uint8_t *f = file;
    const igp_header *h = file;
    if (((uintptr_t)file & 15u) || bytes < sizeof(*h) || bytes > IG_PACK_MAX || h->magic != IGP_MAGIC || h->header_bytes != sizeof(*h) ||
        h->file_bytes != bytes || igp_sum(file, bytes) != h->sum)
        return -1;
    if (!h->states || h->states > IGP_STATES_MAX || !h->frame_w || !h->frame_h || h->frame_w > SIDE_MAX || h->frame_h > SIDE_MAX)
        return -2;
    if (!h->image_count || h->image_count > IG_GRAPH_IMAGES || !h->shader_count || h->shader_count > IG_GRAPH_SHADERS || !h->pass_count ||
        h->pass_count > IG_GRAPH_PASSES || h->list_count != 2 * h->states || h->bind_count > 64u * IG_GRAPH_PASSES)
        return -3;
    if (!inside(h, h->images_at, h->image_count, sizeof(igp_image)) || !inside(h, h->shaders_at, h->shader_count, sizeof(igp_shader)) ||
        !inside(h, h->lists_at, h->list_count, sizeof(igp_list)) || !inside(h, h->passes_at, h->pass_count, sizeof(igp_pass)) ||
        !inside(h, h->binds_at, h->bind_count, sizeof(igp_bind)))
        return -4;
    if (h->block_bytes % 16 || h->block_bytes > IGP_BLOCK_MAX || (h->block_bytes && !inside(h, h->block_at, h->block_bytes, 1)) ||
        (h->phase_at != IGP_NONE && (h->phase_at % 4 || (uint64_t)h->phase_at + 4 > h->block_bytes)) || h->reserved[0] || h->reserved[1] ||
        h->reserved[2] || h->reserved[3])
        return -5;
    const igp_image *images = (const void *)(f + h->images_at);
    for (uint32_t i = 0; i < h->image_count; i++) {
        const igp_image *m = &images[i];
        if (!m->width || !m->height || m->width > SIDE_MAX || m->height > SIDE_MAX || m->format > IG_F_R16F || m->role >= IGP_ROLES || m->zero ||
            (m->role != IGP_WORK && (m->width != h->frame_w || m->height != h->frame_h)))
            return -6;
    }
    const igp_shader *shaders = (const void *)(f + h->shaders_at);
    for (uint32_t i = 0; i < h->shader_count; i++)
        if (shaders[i].at % 16 || !inside(h, shaders[i].at, shaders[i].bytes, 1) || !shader_ok(shader_at(f, &shaders[i]), shaders[i].bytes) ||
            shader_at(f, &shaders[i])->address32_hi != shader_at(f, &shaders[0])->address32_hi)
            return -7;
    const igp_list *lists = (const void *)(f + h->lists_at);
    const igp_pass *passes = (const void *)(f + h->passes_at);
    uint32_t seen[IGP_LIST_KINDS] = {0}, next = 0;
    for (uint32_t i = 0; i < h->list_count; i++) {
        const igp_list *l = &lists[i];
        if (l->kind >= IGP_LIST_KINDS || l->state >= h->states || l->zero || l->first_pass != next || !l->pass_count ||
            l->pass_count > h->pass_count - next || seen[l->kind] >> l->state & 1)
            return -8;
        seen[l->kind] |= 1u << l->state;
        for (uint32_t p = 0; p < l->pass_count; p++)
            if (!pass_ok(f, h, &passes[next + p], l->kind))
                return -9;
        next += l->pass_count;
    }
    return next == h->pass_count ? 0 : -8;
}

static int needs_barrier(const ig_lsfg *g, const igp_pass *pass, const uint32_t *read, const uint32_t *written)
{
    for (uint32_t i = 0; i < pass->bind_count; i++) {
        const igp_bind *b = &g->binds[pass->first_bind + i];
        uint32_t word = b->image / 32u, bit = 1u << b->image % 32u;
        if (b->kind != IGP_BLOCK && ((written[word] & bit) || (b->kind == IGP_WRITE && (read[word] & bit))))
            return 1;
    }
    return 0;
}

static uint64_t plan_list(ig_lsfg *g, const igp_list *l, uint64_t at)
{
    uint32_t read[BIT_WORDS] = {0}, written[BIT_WORDS] = {0}, changing = 0;
    for (uint32_t p = l->first_pass; p < l->first_pass + l->pass_count; p++) {
        const igp_pass *pass = &g->passes[p];
        uint8_t flags = l->kind == IGP_ADDED_LIST ? PASS_CHANGES : 0;
        if (p == l->first_pass || needs_barrier(g, pass, read, written)) {
            flags |= PASS_BARRIER;
            for (uint32_t i = 0; i < BIT_WORDS; i++)
                read[i] = written[i] = 0;
        }
        for (uint32_t i = 0; i < pass->bind_count; i++) {
            const igp_bind *b = &g->binds[pass->first_bind + i];
            if (b->kind == IGP_BLOCK)
                continue;
            (b->kind == IGP_WRITE ? written : read)[b->image / 32u] |= 1u << b->image % 32u;
            if (g->images[b->image].role != IGP_WORK)
                flags |= PASS_CHANGES;
        }
        uint32_t table = (uint32_t)up(shader_at(g->file, &g->shaders[pass->shader])->table_bytes, TABLE_ALIGN);
        g->pass_flags[p] = flags;
        if (flags & PASS_CHANGES) {
            g->table_at[p] = changing;
            changing += table;
        } else {
            at = up(at, TABLE_ALIGN);
            g->table_at[p] = (uint32_t)at;
            at += table;
        }
    }
    uint32_t *most = l->kind == IGP_REAL ? &g->ring_real : &g->added_step;
    *most = changing > *most ? changing : *most;
    return at;
}

int ig_graph_open(ig_lsfg *g, const void *file, uint64_t bytes, uint32_t slots)
{
    int rc = ig_graph_check(file, bytes);
    if (rc != 0)
        return rc;
    if (!slots || slots > IG_ADDED_MAX)
        return -10;
    const uint8_t *f = file;
    const igp_header *h = file;
    g->file = f;
    g->pack = h;
    g->images = (const void *)(f + h->images_at);
    g->shaders = (const void *)(f + h->shaders_at);
    g->lists = (const void *)(f + h->lists_at);
    g->passes = (const void *)(f + h->passes_at);
    g->binds = (const void *)(f + h->binds_at);
    g->slots = slots;
    g->address32_hi = shader_at(f, &g->shaders[0])->address32_hi;
    for (uint32_t i = 0; i < h->list_count; i++)
        g->list_of[g->lists[i].kind][g->lists[i].state] = (uint16_t)i;
    uint64_t at = FIXED_ALIGN;
    g->block_step = (uint32_t)up(h->block_bytes, TABLE_ALIGN);
    g->block_at = (uint32_t)at;
    at += up(h->block_bytes, FIXED_ALIGN);
    for (uint32_t i = 0; i < h->shader_count; i++) {
        g->code_at[i] = (uint32_t)at;
        at += up(shader_at(f, &g->shaders[i])->code_bytes, FIXED_ALIGN);
    }
    g->ring_real = g->added_step = 0;
    for (uint32_t i = 0; i < h->list_count; i++)
        at = plan_list(g, &g->lists[i], at);
    g->ring_at = (uint32_t)up(at, FIXED_ALIGN);
    g->ring_blocks = slots * g->block_step;
    g->ring_step = (uint32_t)up((uint64_t)g->ring_blocks + g->ring_real + (uint64_t)slots * g->added_step, FIXED_ALIGN);
    g->fixed_bytes = g->ring_at + (uint64_t)IG_GRAPH_RING * g->ring_step;
    if (g->fixed_bytes > FIXED_MAX)
        return -11;
    at = 0;
    for (uint32_t i = 0; i < IGP_ROLES; i++)
        g->uses[i] = 0;
    for (uint32_t i = 0; i < h->image_count; i++) {
        ig_image image;
        g->image_at[i] = (uint32_t)(at >> 8);
        g->uses[g->images[i].role] = 1;
        if (g->images[i].role == IGP_WORK && ig_image_linear(&image, g->images[i].format, g->images[i].width, g->images[i].height) == 0)
            at = up(at + image.bytes, IG_IMAGE_ALIGN);
    }
    g->images_bytes = at;
    g->images_gpu = 0;
    g->place = g->barrier_no = 0;
    ig_graph_restart(g);
    return at >> 40 ? -11 : 0;
}

int ig_graph_reach(const ig_lsfg *g, uint64_t gpu)
{
    return !(gpu & 0xffu) && (uint32_t)(gpu >> 32) == g->address32_hi && (uint32_t)((gpu + g->fixed_bytes - 1) >> 32) == g->address32_hi;
}

static void bytes_to(uint8_t *to, const void *from, uint64_t count)
{
    const uint8_t *src = from;
    for (uint64_t i = 0; i < count; i++)
        to[i] = src[i];
}

static void write_table(const ig_lsfg *g, uint8_t *table, uint32_t p, uint64_t block, const ig_graph_io *io, const ig_image *added)
{
    const igp_pass *pass = &g->passes[p];
    const igs_header *s = shader_at(g->file, &g->shaders[pass->shader]);
    for (uint32_t i = 0; i < pass->bind_count; i++) {
        const igp_bind *b = &g->binds[pass->first_bind + i];
        const igs_binding *at = binding_of(s, b->binding);
        uint32_t words[12], count = 4;
        if (!at)
            continue;
        if (b->kind == IGP_BLOCK) {
            ig_describe_block(words, block, g->pack->block_bytes);
        } else {
            const igp_image *m = &g->images[b->image];
            ig_image own;
            const ig_image *image = &own;
            if (m->role == IGP_WORK) {
                ig_image_linear(&own, m->format, m->width, m->height);
                own.address = g->images_gpu + ((uint64_t)g->image_at[b->image] << 8);
            } else {
                image = m->role == IGP_NEWER ? io->newer : m->role == IGP_OLDER ? io->older : m->role == IGP_SCRATCH ? io->scratch : added;
            }
            count = b->kind == IGP_READ ? 12 : 8;
            if (b->kind == IGP_READ)
                ig_describe_sampled(words, image, b->nearest, b->edge);
            else
                ig_describe_image(words, image);
        }
        bytes_to(table + at->offset, words, (uint64_t)count * 4);
    }
}

void ig_graph_restart(ig_lsfg *g)
{
    g->state = 0;
    g->frames = 0;
    g->frame_real = g->frame_added = g->frame_count = 0;
}

int ig_graph_place(ig_lsfg *g, uint8_t *cpu, uint64_t gpu, uint64_t images_gpu)
{
    const igp_header *h = g->pack;
    if (!ig_graph_reach(g, gpu) || images_gpu & (IG_IMAGE_ALIGN - 1))
        return -1;
    g->images_gpu = images_gpu;
    __builtin_memset(cpu, 0, g->fixed_bytes);
    bytes_to(cpu + g->block_at, g->file + h->block_at, h->block_bytes);
    for (uint32_t i = 0; i < h->shader_count; i++) {
        const igs_header *s = shader_at(g->file, &g->shaders[i]);
        bytes_to(cpu + g->code_at[i], (const uint8_t *)s + s->header_bytes, s->code_bytes);
    }
    for (uint32_t p = 0; p < h->pass_count; p++)
        if (!(g->pass_flags[p] & PASS_CHANGES))
            write_table(g, cpu + g->table_at[p], p, gpu + g->block_at, NULL, NULL);
    g->place = g->barrier_no = 0;
    ig_graph_restart(g);
    return 0;
}

static int sized(const ig_lsfg *g, const ig_image *image)
{
    return image && image->width == g->pack->frame_w && image->height == g->pack->frame_h;
}

uint32_t ig_graph_frame(ig_lsfg *g, uint8_t *cpu, uint64_t gpu, const ig_graph_io *io)
{
    const igp_header *h = g->pack;
    if (!sized(g, io->newer) || io->count > g->slots || (g->uses[IGP_OLDER] && !sized(g, io->older)) ||
        (g->uses[IGP_SCRATCH] && !sized(g, io->scratch)))
        return 0;
    for (uint32_t k = 0; k < io->count; k++)
        if (!sized(g, &io->added[k]))
            return 0;
    g->state = (g->state + h->states - 1) % h->states;
    g->place = (g->place + 1) % IG_GRAPH_RING;
    uint64_t place = g->ring_at + (uint64_t)g->place * g->ring_step;
    const igp_list *real = &g->lists[g->list_of[IGP_REAL][g->state]], *add = &g->lists[g->list_of[IGP_ADDED_LIST][g->state]];
    for (uint32_t p = real->first_pass; p < real->first_pass + real->pass_count; p++)
        if (g->pass_flags[p] & PASS_CHANGES)
            write_table(g, cpu + place + g->ring_blocks + g->table_at[p], p, gpu + g->block_at, io, NULL);
    uint32_t adds = g->frames ? io->count : 0;
    g->frames = 1;
    for (uint32_t k = 0; k < adds; k++) {
        uint64_t block = place + (uint64_t)k * g->block_step, tables = place + g->ring_blocks + g->ring_real + (uint64_t)k * g->added_step;
        bytes_to(cpu + block, g->file + h->block_at, h->block_bytes);
        if (h->phase_at != IGP_NONE)
            bytes_to(cpu + block + h->phase_at, &io->phase[k], 4);
        for (uint32_t p = add->first_pass; p < add->first_pass + add->pass_count; p++)
            write_table(g, cpu + tables + g->table_at[p], p, gpu + block, io, &io->added[k]);
    }
    g->frame_real = real->pass_count;
    g->frame_added = add->pass_count;
    g->frame_count = adds;
    return g->frame_real + adds * g->frame_added;
}

uint32_t ig_graph_most_words(const ig_lsfg *g, uint32_t added)
{
    uint32_t most[IGP_LIST_KINDS] = {0};
    for (uint32_t i = 0; i < g->pack->list_count; i++) {
        const igp_list *l = &g->lists[i];
        uint32_t words = 0;
        for (uint32_t p = l->first_pass; p < l->first_pass + l->pass_count; p++)
            words += (g->pass_flags[p] & PASS_BARRIER ? IG_BARRIER_WORDS : 0) +
                     IG_DISPATCH_WORDS(shader_at(g->file, &g->shaders[g->passes[p].shader])->user_words, 1);
        most[l->kind] = words > most[l->kind] ? words : most[l->kind];
    }
    return most[IGP_REAL] + added * most[IGP_ADDED_LIST];
}

int ig_graph_emit(ig_lsfg *g, uint64_t gpu, uint32_t i, ig_words *w)
{
    if (i >= g->frame_real + g->frame_count * g->frame_added)
        return -1;
    int added = i >= g->frame_real;
    uint32_t slot = added ? (i - g->frame_real) / g->frame_added : 0, n = added ? (i - g->frame_real) % g->frame_added : i;
    uint32_t p = g->lists[g->list_of[added ? IGP_ADDED_LIST : IGP_REAL][g->state]].first_pass + n;
    const igp_pass *pass = &g->passes[p];
    const igs_header *s = shader_at(g->file, &g->shaders[pass->shader]);
    uint64_t table = gpu + g->table_at[p];
    if (g->pass_flags[p] & PASS_CHANGES)
        table += g->ring_at + (uint64_t)g->place * g->ring_step + g->ring_blocks + (added ? g->ring_real + (uint64_t)slot * g->added_step : 0);
    if (g->pass_flags[p] & PASS_BARRIER)
        ig_emit_barrier(w, gpu, ++g->barrier_no);
    uint32_t user[16] = {0};
    if (s->table_user_word != NO_SLOT)
        user[s->table_user_word] = (uint32_t)table;
    ig_emit_dispatch(w, &(ig_dispatch){
                            .code = gpu + g->code_at[pass->shader],
                            .user = user,
                            .user_count = s->user_words,
                            .rsrc = {s->rsrc[0], s->rsrc[1], s->rsrc[2]},
                            .group = {s->workgroup[0], s->workgroup[1], s->workgroup[2]},
                            .x = pass->groups_x,
                            .y = pass->groups_y,
                            .wave32 = s->wave_size == 32,
                            .flush = 1,
                        });
    return w->overflow ? -1 : 0;
}
