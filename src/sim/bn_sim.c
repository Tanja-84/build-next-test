#include "bn_sim.h"
#include "core/bn_hash.h"
#include "world/bn_geom.h"
#include <string.h>

void bn_sim_init(bn_sim_state *s, uint64_t seed, uint32_t nplayers)
{
    s->tick         = 0;
    s->nplayers     = nplayers > BN_MAX_PLAYERS ? BN_MAX_PLAYERS : nplayers;
    s->input_digest = BN_HASH_INIT;
    s->last_roll    = 0;
    s->world        = NULL;
    s->scripts      = NULL;
    memset(&s->tuning, 0, sizeof s->tuning);
    memset(s->players, 0, sizeof s->players);
    for (uint32_t p = 0; p < BN_MAX_PLAYERS; ++p) s->players[p].body = -1;
    bn_game_reset(&s->game);
    bn_rng_seed(&s->rng, seed, UINT64_C(0x42) /* поток симуляции */);
}

void bn_sim_attach_world(bn_sim_state *s, bn_world *w, const bn_player_params *params)
{
    bn_player_params def;
    if (!params) { bn_player_params_default(&def); params = &def; }
    s->world = w;
    bn_player_tune(&s->tuning, params, BN_SIM_HZ);
    /* старт карты; остальные игроки — рядом, через 256 единиц вправо от взгляда */
    const int64_t rx = -(int64_t)bn_sin_lerp(w->start.ang) >> 22, ry = (int64_t)bn_cos_lerp(w->start.ang) >> 22;
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        bn_coord x = (bn_coord)(w->start.x + rx * (int64_t)p), y = (bn_coord)(w->start.y + ry * (int64_t)p);
        int32_t sect = bn_updatesector(w, x, y, w->start.sector);
        if (sect < 0) { x = w->start.x; y = w->start.y; sect = w->start.sector; }
        bn_player_spawn(&s->players[p], w, &s->tuning, x, y, sect, w->start.ang);
    }
    bn_game_init(s);       /* M5: эффекты, актёры, тела игроков */
}

void bn_sim_tick(bn_sim_state *s, const bn_input inputs[BN_MAX_PLAYERS])
{
    uint64_t h = s->input_digest;
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        const bn_input *in = &inputs[p];
        h = bn_hash_u32(h, (uint32_t)(uint16_t)in->fvel | ((uint32_t)(uint16_t)in->svel << 16));
        h = bn_hash_u32(h, (uint32_t)in->ang | ((uint32_t)(uint16_t)in->horiz << 16));
        h = bn_hash_u32(h, in->buttons);
    }
    s->input_digest = h;
    s->last_roll    = bn_rng_u32(&s->rng);
    if (s->world) bn_game_tick(s, inputs);
    s->tick++;
}

uint64_t bn_sim_hash(const bn_sim_state *s)
{
    /* Хэшируем поля явно, а не памятью структуры: паддинг и порядок байтов
     * не должны влиять на результат. */
    uint64_t h = BN_HASH_INIT;
    h = bn_hash_u32(h, s->tick);
    h = bn_hash_u32(h, s->nplayers);
    h = bn_hash_u64(h, s->rng.state);
    h = bn_hash_u64(h, s->rng.inc);
    h = bn_hash_u64(h, s->input_digest);
    h = bn_hash_u32(h, s->last_roll);
    if (s->world) {
        for (uint32_t p = 0; p < s->nplayers; ++p) h = bn_player_hash(h, &s->players[p]);
        h = bn_game_hash(h, &s->game);
        h = bn_world_hash(h, s->world);
    }
    return h;
}
