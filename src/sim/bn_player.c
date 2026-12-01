/* bn_player.c — движение игрока (см. bn_player.h). Целочисленно, детерминированно. */
#include "bn_player.h"
#include "world/bn_portal.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_clip.h"
#include "world/bn_geom.h"
#include "world/bn_ray.h"

#define Z16(units) ((units) * 16)        /* единицы XY → Z-единицы */

void bn_player_params_default(bn_player_params *p)
{
    p->radius        = 96;
    p->stand_height  = Z16(720);
    p->crouch_height = Z16(400);
    p->stand_eye     = Z16(640);         /* как старт карт: −(40 << 8) над полом 0 */
    p->crouch_eye    = Z16(320);
    p->step          = Z16(64);
    p->walk_speed    = 768;
    p->run_speed     = 1536;
    p->crouch_speed  = 384;
    p->swim_speed    = 512;
    p->ground_accel  = 12000;            /* до шага за ~0,06 с */
    p->air_accel     = 2400;
    p->water_accel   = 3000;
    p->gravity       = Z16(2800);
    p->water_gravity = Z16(280);
    p->jump_speed    = Z16(733);         /* √(2·2800·96): прыжок на 96 единиц */
    p->swim_up_speed = Z16(384);
    p->jetpack_speed = Z16(640);
    p->max_fall_speed = Z16(4000);
    p->crouch_rate   = Z16(2000);
}

void bn_player_tune(bn_player_tuning *t, const bn_player_params *p, int32_t hz)
{
    const int64_t h = hz, h2 = (int64_t)hz * hz;
    t->radius = p->radius;
    t->stand_height = p->stand_height;
    t->crouch_height = p->crouch_height;
    t->stand_eye = p->stand_eye;
    t->crouch_eye = p->crouch_eye;
    t->step = p->step;
    t->walk = (int64_t)p->walk_speed * 256 / h;
    t->run = (int64_t)p->run_speed * 256 / h;
    t->crouch = (int64_t)p->crouch_speed * 256 / h;
    t->swim = (int64_t)p->swim_speed * 256 / h;
    t->ground_accel = (int64_t)p->ground_accel * 256 / h2;
    t->air_accel = (int64_t)p->air_accel * 256 / h2;
    t->water_accel = (int64_t)p->water_accel * 256 / h2;
    t->gravity = (int64_t)p->gravity * 256 / h2;
    t->water_gravity = (int64_t)p->water_gravity * 256 / h2;
    t->jump = (int64_t)p->jump_speed * 256 / h;
    t->swim_up = (int64_t)p->swim_up_speed * 256 / h;
    t->jetpack = (int64_t)p->jetpack_speed * 256 / h;
    t->max_fall = (int64_t)p->max_fall_speed * 256 / h;
    t->crouch_rate = (int32_t)(p->crouch_rate / hz);
}

static int64_t isq(int64_t v) { return v <= 0 ? 0 : (int64_t)bn_isqrt64((uint64_t)v); }

/* Приблизить значение к цели не больше чем на step. */
static int64_t approach(int64_t v, int64_t target, int64_t step)
{
    if (v < target) return v + step < target ? v + step : target;
    if (v > target) return v - step > target ? v - step : target;
    return v;
}

static void body_of(const bn_player *pl, const bn_player_tuning *t, bn_body_pos *bp, bn_body *b)
{
    const int32_t feet = (int32_t)(pl->z_q8 >> 8);
    bp->x_q8 = pl->x_q8;
    bp->y_q8 = pl->y_q8;
    bp->zbot = feet;
    bp->ztop = feet - pl->height;
    bp->sector = pl->sector;
    b->radius = t->radius;
    b->step = t->step;
    b->mask = BN_CLIP_BLOCK | BN_CLIP_SPRITES;
    b->ignore_sprite = pl->body;
}

static int32_t eye_for_height(const bn_player_tuning *t, int32_t h)
{
    const int32_t span = t->stand_height - t->crouch_height;
    if (span <= 0) return t->stand_eye;
    return t->crouch_eye + (int32_t)(((int64_t)(t->stand_eye - t->crouch_eye) * (h - t->crouch_height)) / span);
}

void bn_player_spawn(bn_player *pl, const bn_world *w, const bn_player_tuning *t,
                     bn_coord x, bn_coord y, int32_t sector, bn_angle ang)
{
    const uint32_t tp = pl->teleports;
    bn_coord cz = 0, fz = 0;
    if (sector < 0) sector = bn_updatesector(w, x, y, -1);
    if (sector >= 0) bn_getzsofslope(w, sector, x, y, &cz, &fz);
    pl->x_q8 = bn_shl64(x, 8);
    pl->y_q8 = bn_shl64(y, 8);
    pl->z_q8 = bn_shl64(fz, 8);
    pl->vx_q8 = pl->vy_q8 = pl->vz_q8 = 0;
    pl->ang = ang;
    pl->horiz = 0;
    pl->sector = sector;
    pl->height = t->stand_height;
    if (sector >= 0 && fz - cz < pl->height) pl->height = t->crouch_height;   /* низкий старт — сидя */
    pl->eye = eye_for_height(t, pl->height);
    pl->view_dz = 0;
    pl->flags = BN_PL_ON_GROUND | (pl->height < t->stand_height ? BN_PL_CROUCH : 0u);
    pl->prev_buttons = 0;
    pl->teleports = tp + 1;
    pl->use_wall = pl->use_sector = pl->use_sprite = -1;
    if (sector >= 0) {
        bn_body_pos bp;
        bn_body b;
        body_of(pl, t, &bp, &b);
        bn_pushmove(w, &bp, &b);
        pl->x_q8 = bp.x_q8;
        pl->y_q8 = bp.y_q8;
        pl->sector = bp.sector;
    }
}

void bn_player_tick(bn_player *pl, const bn_world *w, const bn_player_tuning *t, const bn_input *in)
{
    const uint32_t btn = in->buttons, pressed = btn & ~pl->prev_buttons;
    pl->prev_buttons = btn;
    pl->ang = (bn_angle)in->ang << 16;
    pl->horiz = in->horiz;
    if (pl->sector < 0 || pl->sector >= w->numsectors) return;
    if (pressed & BN_BTN_JETPACK) pl->flags ^= BN_PL_JETPACK;
    const int water = w->sectors[pl->sector].lotag == BN_LOTAG_WATER;
    const int jet = (pl->flags & BN_PL_JETPACK) != 0;
    pl->flags = (pl->flags & ~BN_PL_IN_WATER) | (water ? BN_PL_IN_WATER : 0u);

    bn_body_pos bp;
    bn_body body;
    bn_zrange zr;
    body_of(pl, t, &bp, &body);
    if (btn & BN_BTN_CROUCH) body.mask |= BN_CLIP_DIVE;      /* M8: присесть в воде «по колено» — нырнуть */
    bn_getzrange(w, &bp, &body, &zr);

    /* рост: присесть по кнопке (на земле), встать — если пускает потолок */
    const int want_crouch = (btn & BN_BTN_CROUCH) && !water && !jet;
    int32_t target_h = want_crouch ? t->crouch_height : t->stand_height;
    if (!want_crouch) {
        const int32_t room = bp.zbot - zr.ceilz - 16;     /* сколько места над ногами */
        if (room < target_h) target_h = room > t->crouch_height ? room : t->crouch_height;
    }
    pl->height = (int32_t)approach(pl->height, target_h, t->crouch_rate);
    pl->eye = eye_for_height(t, pl->height);
    pl->flags = (pl->flags & ~BN_PL_CROUCH) | (pl->height < t->stand_height ? BN_PL_CROUCH : 0u);

    /* желаемая скорость по XY */
    int64_t f = in->fvel, s = in->svel;
    if (f > BN_INPUT_MAX) f = BN_INPUT_MAX;
    if (f < -BN_INPUT_MAX) f = -BN_INPUT_MAX;
    if (s > BN_INPUT_MAX) s = BN_INPUT_MAX;
    if (s < -BN_INPUT_MAX) s = -BN_INPUT_MAX;
    const int64_t mag = isq(f * f + s * s);
    const int64_t speed = water ? t->swim : ((pl->flags & BN_PL_CROUCH) ? t->crouch : ((btn & BN_BTN_RUN) ? t->run : t->walk));
    const int64_t cs = bn_cos_lerp(pl->ang) >> 14, sn = bn_sin_lerp(pl->ang) >> 14;       /* Q16 */
    int64_t wx = 0, wy = 0;
    if (mag > 0) {
        const int64_t div = (int64_t)BN_INPUT_MAX * 65536 * (mag > BN_INPUT_MAX ? mag : BN_INPUT_MAX) / BN_INPUT_MAX;
        wx = bn_muldiv64(f * cs - s * sn, speed, div);
        wy = bn_muldiv64(f * sn + s * cs, speed, div);
    }
    const int on_ground = (pl->flags & BN_PL_ON_GROUND) != 0;
    const int64_t accel = water ? t->water_accel : (on_ground ? t->ground_accel : t->air_accel * (jet ? 2 : 1));
    int64_t dvx = wx - pl->vx_q8, dvy = wy - pl->vy_q8;
    const int64_t dl = isq(dvx * dvx + dvy * dvy);
    if (dl > accel) { dvx = bn_muldiv64(dvx, accel, dl); dvy = bn_muldiv64(dvy, accel, dl); }
    pl->vx_q8 += dvx;
    pl->vy_q8 += dvy;

    /* XY: движение с отсечением; упёрлись — скорость = фактический сдвиг */
    if (pl->vx_q8 || pl->vy_q8) {
        int64_t ox = bp.x_q8, oy = bp.y_q8;
        bn_cliphit hit;
        bn_xform xf;
        bn_clipmove_xf(w, &bp, pl->vx_q8, pl->vy_q8, &body, &hit, &xf);
        if (!bn_xform_is_identity(&xf)) {               /* M8: прошёл стену-портал — всё «едет» с ним */
            bn_xform_q8(&xf, ox, oy, &ox, &oy);
            bn_xform_rotate(xf.q, pl->vx_q8, pl->vy_q8, &pl->vx_q8, &pl->vy_q8);
            pl->ang = bn_xform_angle(&xf, pl->ang);
            pl->z_q8 += bn_shl64(xf.dz, 8);
            pl->teleports++;
        }
        if (hit.type != BN_HIT_NONE) { pl->vx_q8 = bp.x_q8 - ox; pl->vy_q8 = bp.y_q8 - oy; }
        pl->x_q8 = bp.x_q8;
        pl->y_q8 = bp.y_q8;
        pl->sector = bp.sector;
    }

    /* Z: гравитация, прыжок, вода, джетпак */
    bn_getzrange(w, &bp, &body, &zr);
    if (jet) {
        const int64_t target = (btn & BN_BTN_JUMP) ? -t->jetpack : ((btn & BN_BTN_CROUCH) ? t->jetpack : 0);
        pl->vz_q8 = approach(pl->vz_q8, target, t->gravity);
    } else if (water) {
        pl->vz_q8 += t->water_gravity;
        if (btn & BN_BTN_JUMP) pl->vz_q8 = approach(pl->vz_q8, -t->swim_up, t->gravity);
        else if (btn & BN_BTN_CROUCH) pl->vz_q8 = approach(pl->vz_q8, t->swim_up, t->gravity);
        if (pl->vz_q8 > t->swim_up) pl->vz_q8 = t->swim_up;
    } else {
        pl->vz_q8 += t->gravity;
        if (on_ground && (pressed & BN_BTN_JUMP)) pl->vz_q8 = -t->jump;
    }
    if (pl->vz_q8 > t->max_fall) pl->vz_q8 = t->max_fall;
    const int64_t oz = pl->z_q8;
    int64_t z = pl->z_q8 + pl->vz_q8;
    const int64_t florz = bn_shl64(zr.florz, 8), ceilz = bn_shl64(zr.ceilz, 8);
    uint32_t ground = 0;
    if (z >= florz) {
        z = florz;
        if (pl->vz_q8 > 0) pl->vz_q8 = 0;
        ground = BN_PL_ON_GROUND;
    } else if (on_ground && !jet && !water && pl->vz_q8 >= 0 && florz - z <= bn_shl64(t->step, 8)) {
        z = florz;                                   /* спуск по ступеньке или наклону — не «подпрыгивать» */
        pl->vz_q8 = 0;
        ground = BN_PL_ON_GROUND;
    }
    if (z - bn_shl64(pl->height, 8) < ceilz) {       /* голова в потолок */
        z = ceilz + bn_shl64(pl->height, 8);
        if (pl->vz_q8 < 0) pl->vz_q8 = 0;
        if (z > florz) z = florz;
    }
    pl->z_q8 = z;
    pl->flags = (pl->flags & ~BN_PL_ON_GROUND) | ground;
    /* подъём на ступеньку без прыжка — камера догоняет плавно */
    if (ground && on_ground && z < oz) pl->view_dz += (int32_t)((oz - z) >> 8);
    pl->view_dz = (int32_t)(((int64_t)pl->view_dz * 180) >> 8);

    /* M8: центр тела ушёл за пол-портал (потолок-портал) — на этаж ниже (выше) */
    {
        int64_t sx = pl->x_q8, sy = pl->y_q8;
        int32_t zc = (int32_t)(z >> 8) - pl->height / 2;
        bn_xform acc;
        const int32_t ps = bn_portal_settle_z(w, pl->sector, &sx, &sy, &zc, &acc);
        if (ps != pl->sector && ps >= 0) {
            if (!bn_xform_is_identity(&acc)) {
                pl->x_q8 = sx;
                pl->y_q8 = sy;
                pl->z_q8 += bn_shl64(acc.dz, 8);
                z = pl->z_q8;
                bn_xform_rotate(acc.q, pl->vx_q8, pl->vy_q8, &pl->vx_q8, &pl->vy_q8);
                pl->ang = bn_xform_angle(&acc, pl->ang);
                pl->teleports++;
            }
            pl->sector = ps;
        }
    }
    const bn_coord px = (bn_coord)(pl->x_q8 >> 8), py = (bn_coord)(pl->y_q8 >> 8);
    const int32_t sz = bn_updatesector_z(w, px, py, (int32_t)(z >> 8) - pl->height / 2, pl->sector);
    if (sz >= 0) pl->sector = sz;

    if (pressed & BN_BTN_USE) {
        bn_neartag_result nt;
        bn_neartag(w, px, py, bn_player_eye_z(pl), pl->sector, pl->ang, 256, &nt);
        pl->use_wall = nt.wall;
        pl->use_sector = nt.sector;
        pl->use_sprite = nt.sprite;
    }
}

uint64_t bn_player_hash(uint64_t h, const bn_player *pl)
{
    h = bn_hash_u64(h, (uint64_t)pl->x_q8);
    h = bn_hash_u64(h, (uint64_t)pl->y_q8);
    h = bn_hash_u64(h, (uint64_t)pl->z_q8);
    h = bn_hash_u64(h, (uint64_t)pl->vx_q8);
    h = bn_hash_u64(h, (uint64_t)pl->vy_q8);
    h = bn_hash_u64(h, (uint64_t)pl->vz_q8);
    h = bn_hash_u32(h, pl->ang);
    h = bn_hash_u32(h, (uint32_t)pl->horiz);
    h = bn_hash_u32(h, (uint32_t)pl->sector);
    h = bn_hash_u32(h, (uint32_t)pl->height);
    h = bn_hash_u32(h, (uint32_t)pl->eye);
    h = bn_hash_u32(h, (uint32_t)pl->view_dz);
    h = bn_hash_u32(h, pl->flags);
    h = bn_hash_u32(h, pl->prev_buttons);
    h = bn_hash_u32(h, pl->teleports);
    h = bn_hash_u32(h, (uint32_t)pl->use_wall);
    h = bn_hash_u32(h, (uint32_t)pl->use_sector);
    h = bn_hash_u32(h, (uint32_t)pl->use_sprite);
    h = bn_hash_u32(h, (uint32_t)pl->body);
    return h;
}
