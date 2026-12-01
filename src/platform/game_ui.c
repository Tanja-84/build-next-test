/*
 * game_ui.c — звук по событиям, HUD и вспышки палитры (см. game_ui.h).
 */
#include "world/bn_portal.h"
#include "game_ui.h"
#include "sim/bn_scripts.h"
#include "bn_platform.h"
#include "render/sw8/sw8_hud.h"
#include "sim/bn_sounds.h"
#include "world/bn_geom.h"
#include "world/bn_pics.h"
#include "world/bn_ray.h"
#include <stdio.h>
#include <string.h>

#define AUDIO_TARGET 3072              /* кадров в очереди устройства (≈ 70 мс) */

static const char *const k_msg[BN_MSG_COUNT] = {
    "", "YOU NEED THE RED KEY", "YOU NEED THE BLUE KEY", "GOT THE RED KEY", "GOT THE BLUE KEY",
    "HEALTH +25", "MEDKIT +50", "ARMOR +50", "BULLETS +20", "ROCKETS +5", "GRENADES +3",
    "GOT THE LAUNCHER!", "GOT GRENADES!", "SECRET FOUND!", "LEVEL COMPLETE!", "YOU DIED", "NO AMMO",
};

int bn_ui_init(bn_ui *ui, int audio)
{
    memset(ui, 0, sizeof *ui);
    if (bn_soundbank_make(&ui->bank) == 0) ui->bank_ok = 1;
    bn_mixer_init(&ui->mixer, ui->bank_ok ? &ui->bank : NULL);
    if (audio && ui->bank_ok) ui->audio_ok = bn_plat_audio_open(BN_AUDIO_RATE);
    if (audio) printf("[bn] audio: %s (%d sounds, %.1f s synthesized)\n", ui->audio_ok ? "on" : "off",
                      (int)BN_SND_COUNT, (double)ui->bank.total / BN_SFX_RATE);
    return ui->bank_ok ? 0 : -1;
}

void bn_ui_shutdown(bn_ui *ui)
{
    bn_soundbank_free(&ui->bank);
}

void bn_ui_reset(bn_ui *ui)
{
    bn_mixer_stop_all(&ui->mixer);
    ui->msg[0] = 0;
    ui->msg_ticks = 0;
}

/* M8: видимое из сектора слушателя положение источника из сектора src (через порталы). */
static void apparent(const bn_world *w, int32_t src, int32_t lsec, int32_t *x, int32_t *y, int32_t *z)
{
    if (w->numportals == 0 || src < 0 || lsec < 0 || src == lsec) return;
    bn_xform t;
    if (bn_portal_path(w, src, lsec, 256, &t)) return;
    bn_xform_xy(&t, *x, *y, x, y);
    *z += t.dz;
}

/* (x, y, z) — уже видимое положение источника из сектора src. */
static int occluded(const bn_world *w, const bn_camera *l, int32_t x, int32_t y, int32_t z, int32_t src)
{
    if (src < 0 || l->sector < 0) return 0;
    return !bn_cansee(w, l->x, l->y, l->z, l->sector, x, y, z, src);
}

void bn_ui_tick_events(bn_ui *ui, const bn_sim_state *s, int32_t me, const bn_camera *listener)
{
    const bn_game *g = &s->game;
    const bn_world *w = s->world;
    if (ui->msg_ticks > 0) ui->msg_ticks--;
    for (int32_t i = 0; i < g->nevents; ++i) {
        const bn_event *e = &g->events[i];
        if (e->type == BN_EV_SOUND && ui->bank_ok) {
            const int32_t hint = e->sprite >= 0 ? w->sprites[e->sprite].sectnum : listener->sector;
            int32_t x = e->x, y = e->y, z = e->z;
            const int32_t src = bn_updatesector_z(w, x, y, z, hint) >= 0 ? bn_updatesector_z(w, x, y, z, hint) : bn_updatesector(w, x, y, hint);
            apparent(w, src, listener->sector, &x, &y, &z);
            bn_mixer_play3d(&ui->mixer, e->id, x, y, z, e->sprite, occluded(w, listener, x, y, z, src));
        } else if (e->type == BN_EV_MESSAGE && (e->player < 0 || e->player == me) && e->id < BN_MSG_COUNT) {
            snprintf(ui->msg, sizeof ui->msg, "%s", k_msg[e->id]);
            ui->msg_ticks = 150;
        }
    }
}

void bn_ui_audio_frame(bn_ui *ui, const bn_sim_state *s, const bn_camera *l, int32_t underwater)
{
    bn_mixer *m = &ui->mixer;
    bn_mixer_listener(m, l->x, l->y, l->z, l->ang, underwater);
    if (s->world)
        for (int32_t i = 0; i < BN_AUDIO_VOICES; ++i) {
            const bn_voice *v = &m->v[i];
            if (!v->active || v->sprite < 0) continue;
            const bn_sprite *sp = &s->world->sprites[v->sprite];
            if (sp->statnum == BN_STAT_FREE) { m->v[i].sprite = -1; continue; }
            int32_t x = sp->x, y = sp->y, z = sp->z;
            apparent(s->world, sp->sectnum, l->sector, &x, &y, &z);
            bn_mixer_move(m, i, x, y, z, v->occluded);
        }
    if (!ui->audio_ok) return;
    static int16_t buf[2 * 4096];
    const int32_t queued = bn_plat_audio_queued();
    int32_t n = AUDIO_TARGET - queued;
    if (n <= 0) return;
    if (n > 4096) n = 4096;
    bn_mixer_mix(m, buf, n);
    bn_plat_audio_put(buf, n);
}

/* ---- HUD ---- */

static void text(bn_frame8 *f, int32_t x, int32_t y, int32_t scale, uint8_t c, const char *str)
{
    bn_sw8_text(f, x + (scale > 1 ? 2 : 1), y + (scale > 1 ? 2 : 1), scale, BN_TC_BLACK, str);
    bn_sw8_text(f, x, y, scale, c, str);
}

static int32_t text_w(const char *s, int32_t scale) { return (int32_t)strlen(s) * 4 * scale; }

static void text_center(bn_frame8 *f, int32_t y, int32_t scale, uint8_t c, const char *s)
{
    text(f, (f->width - text_w(s, scale)) / 2, y, scale, c, s);
}

/* Тайл оружия в руках — из описания оружия в сценарии (bn.weapon: view, view_fire, fire_time). */
static int32_t view_tile(const bn_sim_state *s, const bn_pgame *pg)
{
    const bn_weapon_def *d = bn_scripts_weapon(s->scripts, pg->weapon);
    if (!d || !(pg->weapons & (1u << pg->weapon))) return -1;
    if (pg->fire_timer > 0 && d->interval - pg->fire_timer < d->fire_time) return d->view_fire;   /* сразу после выстрела */
    if (d->hide_empty && pg->ammo[pg->weapon] <= 0) return -1;
    return d->view;
}

void bn_ui_draw_hud(bn_ui *ui, bn_frame8 *f, const bn_tileset *ts, const bn_paldata *pd,
                    const bn_sim_state *s, int32_t me, int64_t t_q16)
{
    const bn_game *g = &s->game;
    const bn_player *pl = &s->players[me];
    const bn_pgame *pg = &g->pl[me];
    const uint8_t white = BN_TC_WHITE, gold = bn_pal_index(BN_RAMP_GOLD, 14), red = (uint8_t)(BN_PAL_FULLBRIGHT + 3);
    char line[64];
    if (!g->active) return;

    /* оружие в руках: покачивание от скорости шага */
    if (!pg->dead) {
        const int32_t pic = view_tile(s, pg);
        if (pic >= 0) {
            const int64_t sp2 = pl->vx_q8 * pl->vx_q8 + pl->vy_q8 * pl->vy_q8;
            const int32_t amp = sp2 > 0 ? (int32_t)(sp2 > ((int64_t)6000 * 6000) ? 6 : sp2 * 6 / ((int64_t)6000 * 6000)) : 0;
            const bn_angle ph = (bn_angle)((uint64_t)t_q16 * (UINT64_C(0x100000000) / 40) >> 16);
            const int32_t bx = (int32_t)(((int64_t)bn_sin_lerp(ph) * amp) >> 30);
            int32_t by = (int32_t)(((int64_t)bn_cos_lerp(ph * 2) * amp) >> 31);
            if (by < 0) by = -by;
            const bn_sw8_src src = bn_sw8_src_tile(bn_tileset_get(ts, pic));
            bn_sw8_rotatesprite(f, &src, pd, (160 + bx) << 16, (158 + by) << 16, 98304, 0, 0, 0, 0, NULL);
        }
        const bn_sw8_src cross = bn_sw8_src_tile(bn_tileset_get(ts, BN_PIC_CROSSHAIR));
        bn_sw8_rotatesprite(f, &cross, pd, 160 << 16, 100 << 16, 65536, 0, 0, 0, 0, NULL);
    }

    /* полоса состояния. Вёрстка — под кадр 640×400 (k = 2); у кадра 426×240 (ADR-0012) надписи
     * вдвое мельче (k = 1), вертикаль — в долях высоты */
    const int32_t k = f->height >= 400 ? 2 : 1, num = k == 2 ? 3 : 2, H = f->height;
#define Y400(v) ((v) * H / 400)
    const int32_t y = f->height - 13 * k;
    snprintf(line, sizeof line, "%d", (int)pg->health);
    text(f, 6 * k, y - 6 * k, 1, white, "HEALTH");
    text(f, 6 * k, y, num, pg->health <= 25 ? red : white, line);
    snprintf(line, sizeof line, "%d", (int)pg->armor);
    text(f, 46 * k, y - 6 * k, 1, white, "ARMOR");
    text(f, 46 * k, y, num, white, line);
    const bn_weapon_def *wd = bn_scripts_weapon(s->scripts, pg->weapon);
    if (wd) {
        snprintf(line, sizeof line, "%d", (int)pg->ammo[pg->weapon]);
        text(f, f->width - 56 * k, y - 6 * k, 1, white, wd->name);
        text(f, f->width - 56 * k, y, num, pg->ammo[pg->weapon] > 0 ? gold : red, line);
    }
    int32_t kx = f->width - 75 * k;
    for (int32_t i = 0; i < 2; ++i) {
        if (!(pg->keys & (i ? BN_KEY_BLUE : BN_KEY_RED))) continue;
        const bn_sw8_src key = bn_sw8_src_tile(bn_tileset_get(ts, i ? BN_PIC_KEY_BLUE : BN_PIC_KEY_RED));
        bn_sw8_rotatesprite(f, &key, pd, kx << 16, (y + 6 * k) << 16, 32768 * k, 0, 0, 0, BN_RS_NOSCALE, NULL);
        kx -= 15 * k;
    }
    /* оружие в наличии: 1 2 3 */
    for (int32_t i = 0; i < bn_scripts_weapon_count(s->scripts); ++i) {
        if (!(pg->weapons & (1u << i))) continue;
        snprintf(line, sizeof line, "%d", (int)(i + 1));
        text(f, f->width - 20 * k + i * 5 * k, y - 6 * k, 1, i == pg->weapon ? gold : white, line);
    }
    snprintf(line, sizeof line, "KILLS %d/%d  SECRETS %d/%d", (int)pg->kills, (int)g->kills_total, (int)pg->secrets, (int)g->secrets_total);
    text(f, f->width - text_w(line, 1) - 4 * k, 4 * k, 1, white, line);

    /* сообщение */
    if (ui->msg_ticks > 0 && ui->msg[0]) text_center(f, Y400(40), k, gold, ui->msg);

    /* смерть и конец уровня */
    if (pg->dead) {
        text_center(f, Y400(150), 2 * k, red, "YOU DIED");
        if (pg->dead > 60) text_center(f, Y400(190), k, white, "PRESS E TO RESTART");
    } else if (g->level_done) {
        const uint32_t secs = (g->level_done - 1) / BN_SIM_HZ;
        text_center(f, Y400(120), 2 * k, gold, "LEVEL COMPLETE");
        snprintf(line, sizeof line, "KILLS %d/%d", (int)pg->kills, (int)g->kills_total);
        text_center(f, Y400(170), k, white, line);
        snprintf(line, sizeof line, "SECRETS %d/%d", (int)pg->secrets, (int)g->secrets_total);
        text_center(f, Y400(190), k, white, line);
        snprintf(line, sizeof line, "TIME %u:%02u", secs / 60u, secs % 60u);
        text_center(f, Y400(210), k, white, line);
        text_center(f, Y400(240), k, white, "PRESS E TO PLAY AGAIN");
    }
#undef Y400
}

/* ---- вспышки палитры ---- */

static void blend(bn_palette *p, const bn_palette *base, int32_t r, int32_t gg, int32_t b, int32_t k)
{
    for (int32_t i = 0; i < 256; ++i) {
        p->rgb[i][0] = (uint8_t)(base->rgb[i][0] + ((r - base->rgb[i][0]) * k >> 8));
        p->rgb[i][1] = (uint8_t)(base->rgb[i][1] + ((gg - base->rgb[i][1]) * k >> 8));
        p->rgb[i][2] = (uint8_t)(base->rgb[i][2] + ((b - base->rgb[i][2]) * k >> 8));
    }
}

const bn_palette *bn_ui_palette(bn_ui *ui, const bn_sim_state *s, int32_t me, int32_t underwater, const bn_palette *base)
{
    const bn_pgame *pg = &s->game.pl[me];
    ui->flash_on = 0;
    ui->flash_rgbk[3] = 0;
    if (!s->game.active) return base;
    int32_t r = 0, gg = 0, b = 0, k = 0;
    if (pg->dead)             { r = 120; gg = 0;   b = 0;   k = 110; }
    else if (pg->hurt > 0)    { r = 255; gg = 20;  b = 10;  k = pg->hurt * 5 > 150 ? 150 : pg->hurt * 5; }
    else if (pg->bonus > 0)   { r = 255; gg = 220; b = 80;  k = pg->bonus * 6; }
    else if (underwater)      { r = 20;  gg = 110; b = 140; k = 90; }
    if (k <= 0) return base;
    ui->flash_rgbk[0] = r; ui->flash_rgbk[1] = gg; ui->flash_rgbk[2] = b; ui->flash_rgbk[3] = k;
    memcpy(&ui->flash, base, sizeof ui->flash);
    blend(&ui->flash, base, r, gg, b, k);
    ui->flash_on = 1;
    return &ui->flash;
}
