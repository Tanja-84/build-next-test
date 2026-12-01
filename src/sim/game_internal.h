/*
 * game_internal.h — общее для модулей игрового слоя (game.c, effects.c, actors.c, weapons.c).
 * Не для приложения: публичный интерфейс — bn_game.h.
 */
#ifndef BN_GAME_INTERNAL_H
#define BN_GAME_INTERNAL_H

#include "bn_sim.h"
#include "bn_scripts.h"
#include "bn_sounds.h"
#include "world/bn_pics.h"

/* типы эффектов */
enum {
    BN_FX_NONE = 0,
    BN_FX_DOOR,         /* двери и лифты на аниматорах: ST 16–22 */
    BN_FX_SWING,        /* распашная дверь: ST 23 + SE 11 */
    BN_FX_SLIDE,        /* раздвижная дверь: ST 25 + SE 15 */
    BN_FX_ROTATE,       /* SE 0 */
    BN_FX_TRAIN,        /* SE 6 (+ вагоны SE 14) */
    BN_FX_TRAIN_CAR,
    BN_FX_LIGHT_SHOT,   /* SE 3 */
    BN_FX_FLICKER,      /* SE 4 */
    BN_FX_LIGHT_SWITCH, /* SE 12 */
    BN_FX_QUAKE,        /* SE 2 */
    BN_FX_TELEPORT,     /* SE 7 / SE 23 */
    BN_FX_DEMOLISH,     /* SE 13 */
    BN_FX_CONVEYOR,     /* SE 24 */
    BN_FX_TRANSPORT     /* ST 15 */
};

/* виды актёров */
enum {
    BN_ACT_NONE = 0,
    BN_ACT_PLAYER = 1,  /* тело игрока */
    /* 2, 3 — свободны (до M6 — пехотинец и дрон); враги — BN_ACT_ENEMY0 + номер описания */
    BN_ACT_ROCKET = 4,  /* снаряды */
    BN_ACT_PLASMA,
    BN_ACT_GRENADE,
    BN_ACT_PUFF,        /* эффекты: искры, взрыв, обломок */
    BN_ACT_EXPLOSION,
    BN_ACT_DEBRIS,
    BN_ACT_ITEM,        /* предмет */
    BN_ACT_LAMP,        /* разбиваемый фонарь (SE 3) */
    BN_ACT_CORPSE,      /* труп врага (неподвижен) */
    BN_ACT_BARREL       /* взрывающаяся бочка */
};

/* враги: вид BN_ACT_ENEMY0 + номер описания в сценариях (bn_scripts_enemy) */
#define BN_ACT_ENEMY0 32

/* состояния дверей и двухпозиционных эффектов */
enum { BN_DS_CLOSED = 0, BN_DS_OPENING, BN_DS_OPEN, BN_DS_CLOSING };

/* флаги эффекта */
#define BN_FXF_OFF      (1u << 0)   /* выключен (вращение, конвейер, поезд, мерцание) */
#define BN_FXF_DONE     (1u << 1)   /* разовый эффект сработал (подрыв) */
#define BN_FXF_DARK     (1u << 2)   /* свет выключен */
#define BN_FXF_ONEWAY   (1u << 3)   /* SE 23: только выход телепорта */

/* виды записей интерполяции */
enum { BN_LERP_CEILZ = 1, BN_LERP_FLOORZ, BN_LERP_WALLX, BN_LERP_WALLY, BN_LERP_SPRX, BN_LERP_SPRY, BN_LERP_SPRZ };

#define G(s) (&(s)->game)

/* ---- game.c ---- */
void    bn_g_event(bn_game *g, uint16_t type, uint16_t id, int32_t x, int32_t y, int32_t z, int32_t sprite, int32_t player);
void    bn_g_sound_at(bn_game *g, uint16_t snd, int32_t x, int32_t y, int32_t z);
void    bn_g_sound_sprite(bn_game *g, const bn_world *w, uint16_t snd, int32_t sprite);
void    bn_g_message(bn_game *g, uint16_t msg, int32_t player);
void    bn_g_lerp_add(bn_game *g, uint8_t kind, int32_t index, int32_t old);
void    bn_g_lerp_forget_sprite(bn_game *g, int32_t sprite);
int32_t bn_g_rand(struct bn_sim_state *s, int32_t lo, int32_t hi);   /* [lo, hi] */

/* тела (игроки и актёры) — для дверей, лифтов, конвейеров, поездов */
typedef struct {
    int32_t  player;          /* ≥ 0 — игрок, иначе актёр */
    int32_t  actor;
    int64_t *x_q8, *y_q8, *z_q8;
    int32_t *sector;          /* у актёра — указатель на sectnum спрайта (менять через sync) */
    int32_t  radius, height;
    int32_t  on_ground;
} bn_g_body;
int32_t bn_g_bodies(struct bn_sim_state *s, bn_g_body *out, int32_t max);
/* После правки позиции тела: обновить сектор (и спрайт актёра). */
void    bn_g_body_sync(struct bn_sim_state *s, bn_g_body *b);
/* Круг тела задевает сектор sect (центр внутри или стена ближе радиуса). */
int     bn_g_body_touches(const bn_world *w, const bn_g_body *b, int32_t sect);
/* Выдавить тело из стен после движения геометрии. 0 — свободно, −1 — зажато. */
int     bn_g_body_push(struct bn_sim_state *s, bn_g_body *b);
/* Сдвинуть тело по XY с отсечением (конвейер). */
void    bn_g_body_slide(struct bn_sim_state *s, bn_g_body *b, int64_t dx_q8, int64_t dy_q8);

/* ---- effects.c ---- */
void    bn_fx_init(struct bn_sim_state *s);
void    bn_fx_tick(struct bn_sim_state *s);
void    bn_fx_lerp_begin(struct bn_sim_state *s);
void    bn_fx_activate(struct bn_sim_state *s, int32_t channel, int32_t player);
int     bn_fx_operate_sector(struct bn_sim_state *s, int32_t sector, int32_t player, int check_key);
void    bn_fx_player_sectors(struct bn_sim_state *s, int32_t p, uint32_t pressed, uint32_t buttons);
void    bn_fx_explosion(struct bn_sim_state *s, int32_t x, int32_t y, int32_t z, int32_t radius);
void    bn_fx_lamp_broken(struct bn_sim_state *s, int32_t channel);
uint64_t bn_fx_hash(uint64_t h, const bn_game *g);

/* ---- actors.c ---- */
void    bn_act_init(struct bn_sim_state *s);
void    bn_act_tick(struct bn_sim_state *s);
void    bn_act_lerp_begin(struct bn_sim_state *s);
void    bn_act_player_bodies(struct bn_sim_state *s);     /* тела игроков → позиции игроков */
void    bn_act_player_body(struct bn_sim_state *s, int32_t p);
int32_t bn_act_alloc(bn_game *g, int32_t sprite, uint8_t kind);
int     bn_act_is_body(uint8_t kind);                    /* враг или тело игрока */
int     bn_act_is_enemy(uint8_t kind);
const bn_enemy_def *bn_act_def(const struct bn_sim_state *s, const bn_actor *a);   /* NULL — не враг */
int32_t bn_act_bodies(struct bn_sim_state *s, bn_g_body *out, int32_t max);   /* тела врагов */
void    bn_act_body_moved(struct bn_sim_state *s, int32_t actor, int32_t sector);
void    bn_act_spawn_debris(struct bn_sim_state *s, int32_t x, int32_t y, int32_t z, int32_t sector, int32_t n);
void    bn_act_free_sprite(struct bn_sim_state *s, int32_t sprite);   /* удалить спрайт и актёра */
uint64_t bn_act_hash(uint64_t h, const bn_game *g);

/* ---- бой (actors.c, weapons.c) ---- */
void    bn_g_damage_sprite(struct bn_sim_state *s, int32_t sprite, int32_t damage, int32_t attacker);
void    bn_g_damage_player(struct bn_sim_state *s, int32_t p, int32_t damage, int32_t attacker);
void    bn_g_explode(struct bn_sim_state *s, int32_t x, int32_t y, int32_t z, int32_t sect, int32_t radius,
                     int32_t damage, int32_t owner);
/* Выстрел лучом из точки: угол, наклон (Z на 16384 единиц XY), урон. Возвращает спрайт попадания или −1. */
int32_t bn_g_shoot_hitscan(struct bn_sim_state *s, int32_t shooter, int32_t x, int32_t y, int32_t z, int32_t sect,
                           bn_angle ang, int32_t vz, int32_t damage);
int32_t bn_act_spawn_projectile(struct bn_sim_state *s, uint8_t kind, int32_t owner, int32_t x, int32_t y, int32_t z,
                                int32_t sect, int64_t vx_q8, int64_t vy_q8, int64_t vz_q8);
void    bn_act_noise(struct bn_sim_state *s, int32_t x, int32_t y, int32_t radius, int32_t player);
int32_t bn_act_spawn_item(struct bn_sim_state *s, int32_t picnum, int32_t x, int32_t y, int32_t z, int32_t sect);
int32_t bn_act_player_of_sprite(const struct bn_sim_state *s, int32_t sprite);   /* −1 — не игрок */

/* службы движка для сценариев (actors.c): «мозг» решает в Lua, движение и физика — здесь */
int32_t bn_act_pick_target(struct bn_sim_state *s, const bn_actor *a);   /* живой игрок-цель, −1 */
int     bn_act_sees(struct bn_sim_state *s, const bn_actor *a, int32_t p);
/* M8: видимое из пространства актёра положение игрока p (путь через порталы, ADR-0009):
 * x, y и поправка высоты dz. На карте без порталов — как есть. 0 — путь есть, −1 — нет. */
#define BN_ACT_PORTAL_SEARCH 256
int     bn_act_player_seen_at(const struct bn_sim_state *s, const bn_actor *a, int32_t p, bn_coord *x, bn_coord *y, int32_t *dz);
int32_t bn_act_eye_z(const struct bn_sim_state *s, const bn_actor *a);
int     bn_act_move(struct bn_sim_state *s, int32_t ai, bn_angle ang, int32_t speed);   /* 1 — упёрся */
void    bn_act_fall(struct bn_sim_state *s, int32_t ai);                 /* тяжесть, пол под ногами */
void    bn_act_hover(struct bn_sim_state *s, int32_t ai, int32_t p);     /* лететь на высоту глаз игрока */
/* Состояние врага; SLEEP ⇔ спрайт в списке BN_STAT_SLEEP, иначе — BN_STAT_ACTOR. */
void    bn_act_set_state(struct bn_sim_state *s, int32_t ai, uint8_t state);

/* ---- scripts.c: хуки сценариев ---- */
void    bn_sc_think(struct bn_sim_state *s, int32_t ai);
void    bn_sc_wake(struct bn_sim_state *s, int32_t ai);
void    bn_sc_pain(struct bn_sim_state *s, int32_t ai, int32_t damage);
void    bn_sc_die(struct bn_sim_state *s, int32_t ai);
void    bn_sc_fire(struct bn_sim_state *s, int32_t p, bn_angle ang, int32_t slope);
int     bn_sc_pickup(struct bn_sim_state *s, int32_t p, int32_t item, uint16_t *msg, uint16_t *snd);   /* 1 — подобран */

/* ---- weapons.c ---- */
void    bn_wpn_player_init(const struct bn_sim_state *s, bn_pgame *pg);
void    bn_wpn_player_tick(struct bn_sim_state *s, int32_t p, const bn_input *in, uint32_t pressed);
void    bn_wpn_dead_tick(struct bn_sim_state *s, int32_t p, const bn_input *in, uint32_t pressed);

#endif /* BN_GAME_INTERNAL_H */
