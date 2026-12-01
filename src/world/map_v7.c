/*
 * map_v7.c — импорт и экспорт карт Build MAP v7 (Duke3D) и v8 (EDuke32, та же раскладка).
 * Формат — buildinf.txt (BUILD-REFERENCE §4.3): заголовок 20 байт, затем секторы
 * (по 40 байт), стены (по 32), спрайты (по 44), счётчики int16, little-endian.
 * Поля читаются по одному, поэтому выравнивание и порядок байтов платформы не важны.
 *
 * Преобразования: углы 0..2047 ↔ BAM (<<21), panning 0..255 ↔ 8.8 (<<8),
 * int16 → int32 (picnum, extra…). Байты filler отбрасываются.
 */
#include "bn_map_io.h"
#include "bn_geom.h"
#include <stdio.h>
#include <string.h>

#define V7_MAXSECTORS 1024
#define V7_MAXWALLS   8192
#define V7_MAXSPRITES 4096
#define V8_MAXSECTORS 4096
#define V8_MAXWALLS   16384
#define V8_MAXSPRITES 16384

static void set_msg(bn_mapio_info *info, const char *m)
{
    if (info) snprintf(info->message, sizeof info->message, "%s", m);
}

static void read_plane_part1(bn_rbuf *r, bn_plane *p)   /* picnum, heinum */
{
    p->picnum = bn_rbuf_i16(r);
    p->heinum = bn_rbuf_i16(r);
}

static void read_plane_part2(bn_rbuf *r, bn_plane *p)   /* shade, pal, xpanning, ypanning */
{
    p->shade = bn_rbuf_i8(r);
    p->pal   = bn_rbuf_u8(r);
    p->xpan  = (uint16_t)(bn_rbuf_u8(r) << 8);
    p->ypan  = (uint16_t)(bn_rbuf_u8(r) << 8);
    p->portal = -1;
}

bn_mapio_status bn_mapv7_read(bn_world *w, const void *data, size_t size, bn_mapio_info *info)
{
    if (info) memset(info, 0, sizeof *info);
    bn_world_clear(w);
    bn_rbuf r;
    bn_rbuf_init(&r, data, size);

    int32_t version = bn_rbuf_i32(&r);
    if (r.failed || (version != 7 && version != 8)) { set_msg(info, "not a Build MAP v7/v8"); return BN_MAPIO_ERR_FORMAT; }
    int32_t maxs = version == 7 ? V7_MAXSECTORS : V8_MAXSECTORS;
    int32_t maxw = version == 7 ? V7_MAXWALLS : V8_MAXWALLS;
    int32_t maxp = version == 7 ? V7_MAXSPRITES : V8_MAXSPRITES;

    bn_spawn st;
    st.x = bn_rbuf_i32(&r);
    st.y = bn_rbuf_i32(&r);
    st.z = bn_rbuf_i32(&r);
    st.ang = bn_angle_from_build(bn_rbuf_i16(&r));
    st.sector = bn_rbuf_i16(&r);

    int32_t ns = bn_rbuf_i16(&r);
    if (r.failed) return BN_MAPIO_ERR_TRUNCATED;
    if (ns < 1 || ns > maxs || ns > BN_MAXSECTORS) { set_msg(info, "sector count out of range"); return BN_MAPIO_ERR_LIMITS; }
    if (bn_rbuf_left(&r) < (size_t)ns * 40u) return BN_MAPIO_ERR_TRUNCATED;
    for (int32_t i = 0; i < ns; ++i) {
        bn_sector *s = &w->sectors[i];
        memset(s, 0, sizeof *s);
        s->wallptr = bn_rbuf_i16(&r);
        s->wallnum = bn_rbuf_i16(&r);
        s->ceiling.z = bn_rbuf_i32(&r);
        s->floor.z = bn_rbuf_i32(&r);
        s->ceiling.stat = bn_rbuf_u16(&r);
        s->floor.stat = bn_rbuf_u16(&r);
        read_plane_part1(&r, &s->ceiling);
        read_plane_part2(&r, &s->ceiling);
        read_plane_part1(&r, &s->floor);
        read_plane_part2(&r, &s->floor);
        s->visibility = bn_rbuf_u8(&r);
        (void)bn_rbuf_u8(&r);                  /* filler */
        s->lotag = bn_rbuf_i16(&r);
        s->hitag = bn_rbuf_i16(&r);
        s->extra = bn_rbuf_i16(&r);
    }
    w->numsectors = ns;

    int32_t nw = bn_rbuf_i16(&r);
    if (r.failed) return BN_MAPIO_ERR_TRUNCATED;
    if (nw < 3 || nw > maxw || nw > BN_MAXWALLS) { set_msg(info, "wall count out of range"); bn_world_clear(w); return BN_MAPIO_ERR_LIMITS; }
    if (bn_rbuf_left(&r) < (size_t)nw * 32u) { bn_world_clear(w); return BN_MAPIO_ERR_TRUNCATED; }
    for (int32_t i = 0; i < nw; ++i) {
        bn_wall *wl = &w->walls[i];
        memset(wl, 0, sizeof *wl);
        wl->x = bn_rbuf_i32(&r);
        wl->y = bn_rbuf_i32(&r);
        wl->point2 = bn_rbuf_i16(&r);
        wl->nextwall = bn_rbuf_i16(&r);
        wl->nextsector = bn_rbuf_i16(&r);
        wl->cstat = bn_rbuf_u16(&r);
        wl->picnum = bn_rbuf_i16(&r);
        wl->overpicnum = bn_rbuf_i16(&r);
        wl->shade = bn_rbuf_i8(&r);
        wl->pal = bn_rbuf_u8(&r);
        wl->xrepeat = bn_rbuf_u8(&r);
        wl->yrepeat = bn_rbuf_u8(&r);
        wl->xpan = (uint16_t)(bn_rbuf_u8(&r) << 8);
        wl->ypan = (uint16_t)(bn_rbuf_u8(&r) << 8);
        wl->lotag = bn_rbuf_i16(&r);
        wl->hitag = bn_rbuf_i16(&r);
        wl->extra = bn_rbuf_i16(&r);
        wl->portal = -1;
    }
    w->numwalls = nw;

    int32_t np = bn_rbuf_i16(&r);
    if (r.failed) { bn_world_clear(w); return BN_MAPIO_ERR_TRUNCATED; }
    if (np < 0 || np > maxp || np > BN_MAXSPRITES) { set_msg(info, "sprite count out of range"); bn_world_clear(w); return BN_MAPIO_ERR_LIMITS; }
    if (bn_rbuf_left(&r) < (size_t)np * 44u) { bn_world_clear(w); return BN_MAPIO_ERR_TRUNCATED; }
    int32_t kept = 0;
    for (int32_t i = 0; i < np; ++i) {
        bn_sprite sp;
        memset(&sp, 0, sizeof sp);
        sp.x = bn_rbuf_i32(&r);
        sp.y = bn_rbuf_i32(&r);
        sp.z = bn_rbuf_i32(&r);
        sp.cstat = bn_rbuf_u16(&r);
        sp.picnum = bn_rbuf_i16(&r);
        sp.shade = bn_rbuf_i8(&r);
        sp.pal = bn_rbuf_u8(&r);
        sp.clipdist = bn_rbuf_u8(&r);
        (void)bn_rbuf_u8(&r);                  /* filler */
        sp.xrepeat = bn_rbuf_u8(&r);
        sp.yrepeat = bn_rbuf_u8(&r);
        sp.xoffset = bn_rbuf_i8(&r);
        sp.yoffset = bn_rbuf_i8(&r);
        sp.sectnum = bn_rbuf_i16(&r);
        sp.statnum = bn_rbuf_i16(&r);
        sp.ang = bn_angle_from_build(bn_rbuf_i16(&r));
        sp.owner = bn_rbuf_i16(&r);
        sp.xvel = bn_rbuf_i16(&r);
        sp.yvel = bn_rbuf_i16(&r);
        sp.zvel = bn_rbuf_i16(&r);
        sp.lotag = bn_rbuf_i16(&r);
        sp.hitag = bn_rbuf_i16(&r);
        sp.extra = bn_rbuf_i16(&r);
        if (sp.sectnum < 0 || sp.sectnum >= ns || sp.statnum < 0 || sp.statnum >= BN_MAXSTATUS) {
            if (info) info->dropped_sprites++;
            continue;
        }
        /* owner в карте Build обычно -1 или мусор; индексы после пропусков меняются */
        sp.owner = -1;
        w->sprites[kept++] = sp;
    }
    if (r.failed) { bn_world_clear(w); return BN_MAPIO_ERR_TRUNCATED; }

    /* структура: те же проверки, что для BNMAP (иначе производные данные строить нельзя) */
    for (int32_t s = 0; s < ns; ++s) {
        const bn_sector *sec = &w->sectors[s];
        if (sec->wallptr < 0 || sec->wallnum < 1 || sec->wallptr > nw - sec->wallnum) {
            set_msg(info, "sector wall range out of bounds"); bn_world_clear(w); return BN_MAPIO_ERR_STRUCTURE;
        }
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
            if (w->walls[i].point2 < sec->wallptr || w->walls[i].point2 >= sec->wallptr + sec->wallnum) {
                set_msg(info, "point2 outside its sector"); bn_world_clear(w); return BN_MAPIO_ERR_STRUCTURE;
            }
    }
    for (int32_t i = 0; i < nw; ++i)
        if (w->walls[i].nextwall < -1 || w->walls[i].nextwall >= nw || w->walls[i].nextsector < -1 || w->walls[i].nextsector >= ns) {
            set_msg(info, "wall reference out of range"); bn_world_clear(w); return BN_MAPIO_ERR_STRUCTURE;
        }
    if (bn_world_relink_sprites(w, kept) != 0 || bn_world_rebuild_derived(w) != 0) {
        bn_world_clear(w);
        return BN_MAPIO_ERR_STRUCTURE;
    }
    w->start = st;
    return BN_MAPIO_OK;
}

/* ---- экспорт ---- */
static int16_t to_i16(int64_t v, bn_mapio_info *info)
{
    if (v < INT16_MIN || v > INT16_MAX) { if (info) info->lossy_fields++; return v < 0 ? INT16_MIN : INT16_MAX; }
    return (int16_t)v;
}

static uint8_t pan_to_u8(uint16_t pan, bn_mapio_info *info)
{
    if ((pan & 0xFF) && info) info->lossy_fields++;
    return (uint8_t)(pan >> 8);
}

static int16_t ang_to_build(bn_angle a, bn_mapio_info *info)
{
    if ((a & ((1u << 21) - 1u)) && info) info->lossy_fields++;
    return (int16_t)bn_angle_to_build(a);
}

static void write_plane_part1(bn_wbuf *b, const bn_plane *p, bn_mapio_info *info)
{
    bn_wbuf_i16(b, to_i16(p->picnum, info));
    bn_wbuf_i16(b, p->heinum);
}

static void write_plane_part2(bn_wbuf *b, const bn_plane *p, bn_mapio_info *info)
{
    bn_wbuf_u8(b, (uint8_t)p->shade);
    bn_wbuf_u8(b, p->pal);
    bn_wbuf_u8(b, pan_to_u8(p->xpan, info));
    bn_wbuf_u8(b, pan_to_u8(p->ypan, info));
}

bn_mapio_status bn_mapv7_write(const bn_world *w, bn_wbuf *out, bn_mapio_info *info)
{
    if (info) memset(info, 0, sizeof *info);
    int32_t nspr = 0;
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) nspr += w->sprites[i].statnum != BN_STAT_FREE;
    int32_t version;
    if (w->numsectors <= V7_MAXSECTORS && w->numwalls <= V7_MAXWALLS && nspr <= V7_MAXSPRITES) version = 7;
    else if (w->numsectors <= V8_MAXSECTORS && w->numwalls <= V8_MAXWALLS && nspr <= V8_MAXSPRITES) version = 8;
    else { set_msg(info, "map exceeds MAP v8 limits"); return BN_MAPIO_ERR_LIMITS; }
    if (w->numportals > 0 && info) info->lossy_fields += w->numportals;   /* порталы в v7 не выражаются */

    bn_wbuf_i32(out, version);
    bn_wbuf_i32(out, w->start.x);
    bn_wbuf_i32(out, w->start.y);
    bn_wbuf_i32(out, w->start.z);
    bn_wbuf_i16(out, ang_to_build(w->start.ang, info));
    bn_wbuf_i16(out, to_i16(w->start.sector, info));

    bn_wbuf_i16(out, (int16_t)w->numsectors);
    for (int32_t i = 0; i < w->numsectors; ++i) {
        const bn_sector *s = &w->sectors[i];
        bn_wbuf_i16(out, (int16_t)s->wallptr);
        bn_wbuf_i16(out, (int16_t)s->wallnum);
        bn_wbuf_i32(out, s->ceiling.z);
        bn_wbuf_i32(out, s->floor.z);
        bn_wbuf_u16(out, s->ceiling.stat);
        bn_wbuf_u16(out, s->floor.stat);
        write_plane_part1(out, &s->ceiling, info);
        write_plane_part2(out, &s->ceiling, info);
        write_plane_part1(out, &s->floor, info);
        write_plane_part2(out, &s->floor, info);
        bn_wbuf_u8(out, s->visibility);
        bn_wbuf_u8(out, 0);
        bn_wbuf_i16(out, s->lotag);
        bn_wbuf_i16(out, s->hitag);
        bn_wbuf_i16(out, to_i16(s->extra, info));
        if ((s->ceiling.portal >= 0 || s->floor.portal >= 0) && info) info->lossy_fields++;
    }
    bn_wbuf_i16(out, (int16_t)w->numwalls);
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *wl = &w->walls[i];
        bn_wbuf_i32(out, wl->x);
        bn_wbuf_i32(out, wl->y);
        bn_wbuf_i16(out, (int16_t)wl->point2);
        bn_wbuf_i16(out, (int16_t)wl->nextwall);
        bn_wbuf_i16(out, (int16_t)wl->nextsector);
        bn_wbuf_u16(out, wl->cstat);
        bn_wbuf_i16(out, to_i16(wl->picnum, info));
        bn_wbuf_i16(out, to_i16(wl->overpicnum, info));
        bn_wbuf_u8(out, (uint8_t)wl->shade);
        bn_wbuf_u8(out, wl->pal);
        bn_wbuf_u8(out, wl->xrepeat);
        bn_wbuf_u8(out, wl->yrepeat);
        bn_wbuf_u8(out, pan_to_u8(wl->xpan, info));
        bn_wbuf_u8(out, pan_to_u8(wl->ypan, info));
        bn_wbuf_i16(out, wl->lotag);
        bn_wbuf_i16(out, wl->hitag);
        bn_wbuf_i16(out, to_i16(wl->extra, info));
    }
    bn_wbuf_i16(out, (int16_t)nspr);
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) {
        const bn_sprite *sp = &w->sprites[i];
        if (sp->statnum == BN_STAT_FREE) continue;
        bn_wbuf_i32(out, sp->x);
        bn_wbuf_i32(out, sp->y);
        bn_wbuf_i32(out, sp->z);
        bn_wbuf_u16(out, sp->cstat);
        bn_wbuf_i16(out, to_i16(sp->picnum, info));
        bn_wbuf_u8(out, (uint8_t)sp->shade);
        bn_wbuf_u8(out, sp->pal);
        bn_wbuf_u8(out, sp->clipdist);
        bn_wbuf_u8(out, 0);
        bn_wbuf_u8(out, sp->xrepeat);
        bn_wbuf_u8(out, sp->yrepeat);
        bn_wbuf_u8(out, (uint8_t)sp->xoffset);
        bn_wbuf_u8(out, (uint8_t)sp->yoffset);
        bn_wbuf_i16(out, (int16_t)sp->sectnum);
        bn_wbuf_i16(out, sp->statnum);
        bn_wbuf_i16(out, ang_to_build(sp->ang, info));
        bn_wbuf_i16(out, -1);                                  /* owner: в карте не хранится */
        bn_wbuf_i16(out, to_i16(sp->xvel, info));
        bn_wbuf_i16(out, to_i16(sp->yvel, info));
        bn_wbuf_i16(out, to_i16(sp->zvel, info));
        bn_wbuf_i16(out, sp->lotag);
        bn_wbuf_i16(out, sp->hitag);
        bn_wbuf_i16(out, to_i16(sp->extra, info));
    }
    return out->failed ? BN_MAPIO_ERR_MEMORY : BN_MAPIO_OK;
}
