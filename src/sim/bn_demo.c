/* bn_demo.c — демо-запись ввода и бот (см. bn_demo.h). Целочисленно, детерминированно. */
#include "bn_demo.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_map_io.h"
#include <stdlib.h>
#include <string.h>

static const char k_magic[8] = { 'B', 'N', 'D', 'E', 'M', 'O', 0, 0 };

void bn_demo_init(bn_demo *d, uint64_t seed, uint32_t nplayers, uint64_t map_hash)
{
    memset(d, 0, sizeof *d);
    d->seed = seed;
    d->nplayers = nplayers > BN_MAX_PLAYERS ? BN_MAX_PLAYERS : nplayers;
    d->map_hash = map_hash;
}

void bn_demo_free(bn_demo *d)
{
    free(d->inputs);
    memset(d, 0, sizeof *d);
}

int bn_demo_append(bn_demo *d, const bn_input in[BN_MAX_PLAYERS])
{
    if (d->ticks >= d->cap) {
        uint32_t nc = d->cap ? d->cap * 2 : 4096;
        bn_input *ni = (bn_input *)realloc(d->inputs, (size_t)nc * d->nplayers * sizeof(bn_input));
        if (!ni) return -1;
        d->inputs = ni;
        d->cap = nc;
    }
    memcpy(d->inputs + (size_t)d->ticks * d->nplayers, in, (size_t)d->nplayers * sizeof(bn_input));
    d->ticks++;
    return 0;
}

void bn_demo_write(const bn_demo *d, bn_wbuf *out)
{
    bn_wbuf_bytes(out, k_magic, 8);
    bn_wbuf_u32(out, 1);
    bn_wbuf_u32(out, (uint32_t)d->seed);
    bn_wbuf_u32(out, (uint32_t)(d->seed >> 32));
    bn_wbuf_u32(out, d->nplayers);
    bn_wbuf_u32(out, (uint32_t)d->map_hash);
    bn_wbuf_u32(out, (uint32_t)(d->map_hash >> 32));
    bn_wbuf_u32(out, d->ticks);
    for (uint32_t i = 0; i < d->ticks * d->nplayers; ++i) {
        const bn_input *in = &d->inputs[i];
        bn_wbuf_i16(out, in->fvel);
        bn_wbuf_i16(out, in->svel);
        bn_wbuf_u16(out, in->ang);
        bn_wbuf_i16(out, in->horiz);
        bn_wbuf_u32(out, in->buttons);
    }
}

int bn_demo_read(bn_demo *d, const void *data, size_t size)
{
    bn_rbuf r;
    char magic[8];
    bn_rbuf_init(&r, data, size);
    memset(d, 0, sizeof *d);
    if (!bn_rbuf_bytes(&r, magic, 8) || memcmp(magic, k_magic, 8)) return -1;
    if (bn_rbuf_u32(&r) != 1) return -1;
    uint64_t seed = bn_rbuf_u32(&r);
    seed |= (uint64_t)bn_rbuf_u32(&r) << 32;
    const uint32_t np = bn_rbuf_u32(&r);
    uint64_t mh = bn_rbuf_u32(&r);
    mh |= (uint64_t)bn_rbuf_u32(&r) << 32;
    const uint32_t ticks = bn_rbuf_u32(&r);
    if (r.failed || np < 1 || np > BN_MAX_PLAYERS) return -1;
    if (bn_rbuf_left(&r) != (size_t)ticks * np * 12u) return -1;
    bn_demo_init(d, seed, np, mh);
    d->inputs = (bn_input *)malloc((size_t)(ticks ? ticks : 1) * np * sizeof(bn_input));
    if (!d->inputs) return -1;
    d->cap = ticks;
    d->ticks = ticks;
    for (uint32_t i = 0; i < ticks * np; ++i) {
        bn_input *in = &d->inputs[i];
        in->fvel = bn_rbuf_i16(&r);
        in->svel = bn_rbuf_i16(&r);
        in->ang = bn_rbuf_u16(&r);
        in->horiz = bn_rbuf_i16(&r);
        in->buttons = bn_rbuf_u32(&r);
    }
    if (r.failed) { bn_demo_free(d); return -1; }
    return 0;
}

uint64_t bn_demo_map_hash(const bn_world *w)
{
    bn_wbuf b;
    bn_wbuf_init(&b);
    uint64_t h = 0;
    if (bn_bnmap_write(w, &b) == BN_MAPIO_OK) h = bn_hash_bytes(BN_HASH_INIT, b.data, b.size);
    bn_wbuf_free(&b);
    return h;
}

/* ---- бот ---- */

void bn_bot_init(bn_bot *b, uint64_t seed)
{
    memset(b, 0, sizeof *b);
    bn_rng_seed(&b->rng, seed, UINT64_C(0xB07));
}

static void pick_goal(bn_bot *b, const bn_world *w)
{
    const int32_t s = (int32_t)bn_rng_below(&b->rng, (uint32_t)w->numsectors);
    const bn_bbox *bb = &w->sect_bbox[s];
    b->goal_x = (int32_t)(((int64_t)bb->x0 + bb->x1) / 2);
    b->goal_y = (int32_t)(((int64_t)bb->y0 + bb->y1) / 2);
    b->goal_ticks = 600 + (int32_t)bn_rng_below(&b->rng, 600);
}

void bn_bot_input(bn_bot *b, const bn_world *w, const bn_player *pl, bn_input *out)
{
    memset(out, 0, sizeof *out);
    const int64_t x = pl->x_q8 >> 8, y = pl->y_q8 >> 8;
    const int64_t gx = b->goal_x - x, gy = b->goal_y - y;
    if (b->goal_ticks-- <= 0 || gx * gx + gy * gy < 128 * 128) pick_goal(b, w);

    /* движение за последние полсекунды */
    if ((b->goal_ticks & 31) == 0) {
        const int64_t mx = x - b->last_x, my = y - b->last_y;
        b->still_ticks = mx * mx + my * my < 16 * 16 ? b->still_ticks + 32 : 0;
        b->last_x = x;
        b->last_y = y;
    }
    /* поворот к цели не быстрее ~3° за тик, с небольшим «дрожанием» */
    const bn_angle want = bn_atan2(b->goal_y - y, b->goal_x - x) + (bn_angle)(bn_rng_range(&b->rng, -8, 8) * (1 << 22));
    const int32_t diff = (int32_t)(want - pl->ang);
    const int32_t turn = 1 << 25;
    const bn_angle ang = pl->ang + (bn_angle)(diff > turn ? turn : (diff < -turn ? -turn : diff));
    out->ang = (uint16_t)(ang >> 16);
    out->horiz = 0;
    out->fvel = BN_INPUT_MAX;

    if (b->strafe_ticks > 0) { b->strafe_ticks--; out->svel = (int16_t)b->strafe; }
    else if (bn_rng_below(&b->rng, 200) == 0) { b->strafe = bn_rng_below(&b->rng, 2) ? BN_INPUT_MAX : -BN_INPUT_MAX; b->strafe_ticks = 30 + (int32_t)bn_rng_below(&b->rng, 60); }
    if (bn_rng_below(&b->rng, 240) == 0) b->run ^= 1u;
    if (b->run) out->buttons |= BN_BTN_RUN;
    if (b->crouch_ticks > 0) { b->crouch_ticks--; out->buttons |= BN_BTN_CROUCH; }
    else if (bn_rng_below(&b->rng, 400) == 0) b->crouch_ticks = 30 + (int32_t)bn_rng_below(&b->rng, 90);
    if (bn_rng_below(&b->rng, 150) == 0) out->buttons |= BN_BTN_JUMP;
    if (bn_rng_below(&b->rng, 300) == 0) out->buttons |= BN_BTN_USE;
    if (bn_rng_below(&b->rng, 50) == 0) out->fvel = (int16_t)bn_rng_range(&b->rng, -BN_INPUT_MAX, BN_INPUT_MAX);

    /* застрял: прыжок и стрейф; надолго — взлёт на джетпаке и новая цель */
    if (b->still_ticks >= 64) {
        if (!(b->last_buttons & BN_BTN_JUMP)) out->buttons |= BN_BTN_JUMP;
        if (b->strafe_ticks == 0) { b->strafe = bn_rng_below(&b->rng, 2) ? BN_INPUT_MAX : -BN_INPUT_MAX; b->strafe_ticks = 40; }
    }
    if (b->still_ticks >= 192 && b->jet_ticks == 0) {
        b->jet_ticks = 120;
        b->still_ticks = 0;
        pick_goal(b, w);
    }
    const int jet_on = (pl->flags & BN_PL_JETPACK) != 0;
    if (b->jet_ticks > 0) {
        b->jet_ticks--;
        if (!jet_on && !(b->last_buttons & BN_BTN_JETPACK)) out->buttons |= BN_BTN_JETPACK;
        else if (jet_on) out->buttons |= b->jet_ticks > 40 ? BN_BTN_JUMP : 0u;
        out->buttons &= ~BN_BTN_CROUCH;
    } else if (jet_on && !(b->last_buttons & BN_BTN_JETPACK)) {
        out->buttons |= BN_BTN_JETPACK;                   /* выключить */
    }
    b->last_buttons = out->buttons;
}

/* ---- replay ---- */

/* Рабочая копия карты для повторов (одна на процесс, создаётся при первом вызове). */
bn_world *bn_demo_work_world(const bn_world *map)
{
    static bn_world *work;
    if (!work) work = bn_world_create();
    if (!work || bn_world_copy(work, map) != 0) return NULL;
    return work;
}

uint64_t bn_replay_record_bots(bn_sim_state *s, const bn_world *map, uint64_t seed, uint32_t nplayers, uint32_t ticks,
                               bn_demo *rec, uint64_t *per_tick, bn_replay_check_fn check, void *ctx)
{
    static bn_bot bots[BN_MAX_PLAYERS];
    bn_input in[BN_MAX_PLAYERS];
    bn_world *w = bn_demo_work_world(map);
    if (!w) return 0;
    if (nplayers > BN_MAX_PLAYERS) nplayers = BN_MAX_PLAYERS;
    bn_sim_init(s, seed, nplayers);
    bn_sim_attach_world(s, w, NULL);
    for (uint32_t p = 0; p < nplayers; ++p) bn_bot_init(&bots[p], seed + p);
    uint64_t fold = BN_HASH_INIT;
    for (uint32_t t = 0; t < ticks; ++t) {
        memset(in, 0, sizeof in);
        for (uint32_t p = 0; p < nplayers; ++p) bn_bot_input(&bots[p], w, &s->players[p], &in[p]);
        if (rec) bn_demo_append(rec, in);
        bn_sim_tick(s, in);
        const uint64_t h = bn_sim_hash(s);
        if (per_tick) per_tick[t] = h;
        fold = bn_hash_u64(fold, h);
        if (check) check(ctx, s, t);
    }
    return fold;
}

uint64_t bn_replay_play(bn_sim_state *s, const bn_world *map, const bn_demo *d, const uint64_t *expect,
                        uint32_t *first_mismatch)
{
    bn_input in[BN_MAX_PLAYERS];
    bn_world *w = bn_demo_work_world(map);
    if (!w) return 0;
    bn_sim_init(s, d->seed, d->nplayers);
    bn_sim_attach_world(s, w, NULL);
    uint64_t fold = BN_HASH_INIT;
    if (first_mismatch) *first_mismatch = d->ticks;
    for (uint32_t t = 0; t < d->ticks; ++t) {
        memset(in, 0, sizeof in);
        memcpy(in, d->inputs + (size_t)t * d->nplayers, (size_t)d->nplayers * sizeof(bn_input));
        bn_sim_tick(s, in);
        const uint64_t h = bn_sim_hash(s);
        fold = bn_hash_u64(fold, h);
        if (expect && first_mismatch && *first_mismatch == d->ticks && h != expect[t]) *first_mismatch = t;
    }
    return fold;
}
