/* world.c — память мира и двусвязные списки спрайтов по секторам и статусам. */
#include "bn_world.h"
#include "bn_geom.h"
#include "core/bn_hash.h"
#include <stdlib.h>
#include <string.h>

static void *zalloc(size_t n, size_t sz) { return calloc(n, sz); }

bn_world *bn_world_create(void)
{
    bn_world *w = (bn_world *)zalloc(1, sizeof *w);
    if (!w) return NULL;
    w->sectors   = (bn_sector *)zalloc(BN_MAXSECTORS, sizeof(bn_sector));
    w->walls     = (bn_wall *)zalloc(BN_MAXWALLS, sizeof(bn_wall));
    w->sprites   = (bn_sprite *)zalloc(BN_MAXSPRITES, sizeof(bn_sprite));
    w->portals   = (bn_portal *)zalloc(BN_MAXPORTALS, sizeof(bn_portal));
    w->head_sect = (int32_t *)zalloc(BN_MAXSECTORS, sizeof(int32_t));
    w->head_stat = (int32_t *)zalloc(BN_MAXSTATUS + 1, sizeof(int32_t));
    w->prev_sect = (int32_t *)zalloc(BN_MAXSPRITES, sizeof(int32_t));
    w->next_sect = (int32_t *)zalloc(BN_MAXSPRITES, sizeof(int32_t));
    w->prev_stat = (int32_t *)zalloc(BN_MAXSPRITES, sizeof(int32_t));
    w->next_stat = (int32_t *)zalloc(BN_MAXSPRITES, sizeof(int32_t));
    w->wall_sect = (int32_t *)zalloc(BN_MAXWALLS, sizeof(int32_t));
    w->sect_bbox = (bn_bbox *)zalloc(BN_MAXSECTORS, sizeof(bn_bbox));
    w->sect_reach = (bn_bbox *)zalloc(BN_MAXSECTORS, sizeof(bn_bbox));
    if (!w->sectors || !w->walls || !w->sprites || !w->portals || !w->head_sect || !w->head_stat ||
        !w->prev_sect || !w->next_sect || !w->prev_stat || !w->next_stat || !w->wall_sect || !w->sect_bbox ||
        !w->sect_reach) {
        bn_world_destroy(w);
        return NULL;
    }
    bn_world_clear(w);
    return w;
}

void bn_world_destroy(bn_world *w)
{
    if (!w) return;
    free(w->sectors);   free(w->walls);     free(w->sprites);   free(w->portals);
    free(w->head_sect); free(w->head_stat);
    free(w->prev_sect); free(w->next_sect); free(w->prev_stat); free(w->next_stat);
    free(w->wall_sect); free(w->sect_bbox); free(w->sect_reach);
    free(w->grid_start); free(w->grid_items);
    free(w);
}

static void free_list_reset(bn_world *w, int32_t first_free)
{
    /* Свободные слоты — по возрастанию индекса, как initspritelists() в Build:
     * insert берёт голову списка (наименьший свободный), delete кладёт в голову (LIFO). */
    w->head_stat[BN_STAT_FREE] = first_free < BN_MAXSPRITES ? first_free : -1;
    for (int32_t i = first_free; i < BN_MAXSPRITES; ++i) {
        w->prev_stat[i] = i > first_free ? i - 1 : -1;
        w->next_stat[i] = i + 1 < BN_MAXSPRITES ? i + 1 : -1;
        w->prev_sect[i] = w->next_sect[i] = -1;
        memset(&w->sprites[i], 0, sizeof(bn_sprite));
        w->sprites[i].statnum = BN_STAT_FREE;
        w->sprites[i].sectnum = -1;
        w->sprites[i].owner   = -1;
    }
}

void bn_world_clear(bn_world *w)
{
    w->numsectors = w->numwalls = w->numportals = 0;
    memset(&w->start, 0, sizeof w->start);
    w->start.sector = -1;
    for (int32_t i = 0; i < BN_MAXSECTORS; ++i) w->head_sect[i] = -1;
    for (int32_t i = 0; i <= BN_MAXSTATUS; ++i) w->head_stat[i] = -1;
    free_list_reset(w, 0);
    w->sprites_used = 0;
    w->sprite_hiwater = 0;
    free(w->grid_start); free(w->grid_items);
    w->grid_start = w->grid_items = NULL;
    w->grid_n = w->grid_cell = 0;
    w->derived_ok = 0;
}

/* ---- низкоуровневые операции со списками (вставка в голову, как в Build) ---- */
static void link_sect(bn_world *w, int32_t i, int32_t s)
{
    w->prev_sect[i] = -1;
    w->next_sect[i] = w->head_sect[s];
    if (w->head_sect[s] >= 0) w->prev_sect[w->head_sect[s]] = i;
    w->head_sect[s] = i;
    w->sprites[i].sectnum = s;
}

static void unlink_sect(bn_world *w, int32_t i)
{
    int32_t s = w->sprites[i].sectnum;
    if (w->prev_sect[i] >= 0) w->next_sect[w->prev_sect[i]] = w->next_sect[i];
    else                      w->head_sect[s] = w->next_sect[i];
    if (w->next_sect[i] >= 0) w->prev_sect[w->next_sect[i]] = w->prev_sect[i];
    w->prev_sect[i] = w->next_sect[i] = -1;
}

static void link_stat(bn_world *w, int32_t i, int32_t st)
{
    w->prev_stat[i] = -1;
    w->next_stat[i] = w->head_stat[st];
    if (w->head_stat[st] >= 0) w->prev_stat[w->head_stat[st]] = i;
    w->head_stat[st] = i;
    w->sprites[i].statnum = (int16_t)st;
}

static void unlink_stat(bn_world *w, int32_t i)
{
    int32_t st = w->sprites[i].statnum;
    if (w->prev_stat[i] >= 0) w->next_stat[w->prev_stat[i]] = w->next_stat[i];
    else                      w->head_stat[st] = w->next_stat[i];
    if (w->next_stat[i] >= 0) w->prev_stat[w->next_stat[i]] = w->prev_stat[i];
    w->prev_stat[i] = w->next_stat[i] = -1;
}

int32_t bn_sprite_insert(bn_world *w, int32_t sectnum, int16_t statnum)
{
    if (sectnum < 0 || sectnum >= w->numsectors) return -1;
    if (statnum < 0 || statnum >= BN_MAXSTATUS) return -1;
    int32_t i = w->head_stat[BN_STAT_FREE];
    if (i < 0) return -1;
    unlink_stat(w, i);
    memset(&w->sprites[i], 0, sizeof(bn_sprite));
    w->sprites[i].owner = -1;
    w->sprites[i].xrepeat = w->sprites[i].yrepeat = 64;
    link_sect(w, i, sectnum);
    link_stat(w, i, statnum);
    w->sprites_used++;
    if (i + 1 > w->sprite_hiwater) w->sprite_hiwater = i + 1;
    return i;
}

int bn_sprite_delete(bn_world *w, int32_t i)
{
    if (!bn_sprite_is_used(w, i)) return -1;
    unlink_sect(w, i);
    unlink_stat(w, i);
    w->sprites[i].sectnum = -1;
    link_stat(w, i, BN_STAT_FREE);
    w->sprites_used--;
    return 0;
}

int bn_sprite_change_sect(bn_world *w, int32_t i, int32_t sectnum)
{
    if (!bn_sprite_is_used(w, i) || sectnum < 0 || sectnum >= w->numsectors) return -1;
    if (w->sprites[i].sectnum == sectnum) return 0;
    unlink_sect(w, i);
    link_sect(w, i, sectnum);
    return 0;
}

int bn_sprite_change_stat(bn_world *w, int32_t i, int16_t statnum)
{
    if (!bn_sprite_is_used(w, i) || statnum < 0 || statnum >= BN_MAXSTATUS) return -1;
    if (w->sprites[i].statnum == statnum) return 0;
    unlink_stat(w, i);
    link_stat(w, i, statnum);
    return 0;
}

int bn_sprite_set_pos(bn_world *w, int32_t i, bn_coord x, bn_coord y, bn_coord z)
{
    if (!bn_sprite_is_used(w, i)) return -1;
    int32_t s = bn_updatesector(w, x, y, w->sprites[i].sectnum);
    if (s < 0) return -1;
    w->sprites[i].x = x;
    w->sprites[i].y = y;
    w->sprites[i].z = z;
    return bn_sprite_change_sect(w, i, s);
}

int bn_world_relink_sprites(bn_world *w, int32_t n)
{
    if (n < 0 || n > BN_MAXSPRITES) return -1;
    for (int32_t i = 0; i < n; ++i) {
        if (w->sprites[i].sectnum < 0 || w->sprites[i].sectnum >= w->numsectors) return -1;
        if (w->sprites[i].statnum < 0 || w->sprites[i].statnum >= BN_MAXSTATUS) return -1;
    }
    for (int32_t i = 0; i < BN_MAXSECTORS; ++i) w->head_sect[i] = -1;
    for (int32_t i = 0; i <= BN_MAXSTATUS; ++i) w->head_stat[i] = -1;
    free_list_reset(w, n);
    for (int32_t i = 0; i < n; ++i) {
        link_sect(w, i, w->sprites[i].sectnum);
        link_stat(w, i, w->sprites[i].statnum);
    }
    w->sprites_used = n;
    w->sprite_hiwater = n;
    return 0;
}

int32_t bn_world_resector_sprites(bn_world *w, const int32_t *newsect, int32_t old_numsectors)
{
    int32_t removed = 0;
    for (int32_t i = 0; i < BN_MAXSECTORS; ++i) w->head_sect[i] = -1;
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) {
        if (w->sprites[i].statnum == BN_STAT_FREE) continue;
        const int32_t old = w->sprites[i].sectnum;
        int32_t ns = old >= 0 && old < old_numsectors ? newsect[old] : -1;
        if (ns == -2) ns = bn_updatesector(w, w->sprites[i].x, w->sprites[i].y, -1);
        if (ns < 0 || ns >= w->numsectors) {
            unlink_stat(w, i);
            w->sprites[i].sectnum = -1;
            w->prev_sect[i] = w->next_sect[i] = -1;
            link_stat(w, i, BN_STAT_FREE);
            w->sprites_used--;
            removed++;
            continue;
        }
        w->prev_sect[i] = w->next_sect[i] = -1;
        link_sect(w, i, ns);
    }
    return removed;
}

int bn_world_check_lists(const bn_world *w)
{
    int32_t used = 0, seen_sect = 0, seen_stat = 0, seen_free = 0;
    for (int32_t i = 0; i < BN_MAXSPRITES; ++i) {
        if (w->sprites[i].statnum == BN_STAT_FREE) continue;
        if (w->sprites[i].statnum < 0 || w->sprites[i].statnum > BN_MAXSTATUS) return 1;
        if (w->sprites[i].sectnum < 0 || w->sprites[i].sectnum >= w->numsectors) return 2;
        if (i >= w->sprite_hiwater) return 3;
        used++;
    }
    if (used != w->sprites_used) return 4;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        int32_t prev = -1;
        for (int32_t i = w->head_sect[s]; i >= 0; i = w->next_sect[i]) {
            if (i >= BN_MAXSPRITES || w->sprites[i].sectnum != s || w->prev_sect[i] != prev) return 5;
            prev = i;
            if (++seen_sect > BN_MAXSPRITES) return 6;   /* цикл */
        }
    }
    for (int32_t st = 0; st <= BN_MAXSTATUS; ++st) {
        int32_t prev = -1;
        for (int32_t i = w->head_stat[st]; i >= 0; i = w->next_stat[i]) {
            if (i >= BN_MAXSPRITES || w->sprites[i].statnum != st || w->prev_stat[i] != prev) return 7;
            prev = i;
            if (st == BN_STAT_FREE) seen_free++; else seen_stat++;
            if (seen_stat + seen_free > BN_MAXSPRITES) return 8;
        }
    }
    if (seen_sect != used || seen_stat != used || seen_free != BN_MAXSPRITES - used) return 9;
    return 0;
}

/* ---- хэш состояния ---- */

static uint64_t hash_plane(uint64_t h, const bn_plane *p)
{
    h = bn_hash_mix32(h, (uint32_t)p->z);
    h = bn_hash_mix32(h, (uint32_t)(uint16_t)p->heinum | ((uint32_t)p->stat << 16));
    h = bn_hash_mix32(h, (uint32_t)p->picnum);
    h = bn_hash_mix32(h, (uint32_t)(uint8_t)p->shade | ((uint32_t)p->pal << 8));
    h = bn_hash_mix32(h, (uint32_t)p->xpan | ((uint32_t)p->ypan << 16));
    return bn_hash_mix32(h, (uint32_t)p->portal);
}

uint64_t bn_world_hash(uint64_t h, const bn_world *w)
{
    h = bn_hash_mix32(h, (uint32_t)w->numsectors);
    h = bn_hash_mix32(h, (uint32_t)w->numwalls);
    h = bn_hash_mix32(h, (uint32_t)w->numportals);
    for (int32_t i = 0; i < w->numsectors; ++i) {
        const bn_sector *s = &w->sectors[i];
        h = bn_hash_mix32(h, (uint32_t)s->wallptr);
        h = bn_hash_mix32(h, (uint32_t)s->wallnum);
        h = hash_plane(h, &s->ceiling);
        h = hash_plane(h, &s->floor);
        h = bn_hash_mix32(h, (uint32_t)s->visibility | ((uint32_t)s->flags << 8));
        h = bn_hash_mix32(h, (uint32_t)(uint16_t)s->lotag | ((uint32_t)(uint16_t)s->hitag << 16));
        h = bn_hash_mix32(h, (uint32_t)s->extra);
        h = bn_hash_mix32(h, (uint32_t)w->head_sect[i]);
    }
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *l = &w->walls[i];
        h = bn_hash_mix32(h, (uint32_t)l->x);
        h = bn_hash_mix32(h, (uint32_t)l->y);
        h = bn_hash_mix32(h, (uint32_t)l->point2);
        h = bn_hash_mix32(h, (uint32_t)l->nextwall);
        h = bn_hash_mix32(h, (uint32_t)l->nextsector);
        h = bn_hash_mix32(h, (uint32_t)l->cstat | ((uint32_t)(uint8_t)l->shade << 16) | ((uint32_t)l->pal << 24));
        h = bn_hash_mix32(h, (uint32_t)l->picnum);
        h = bn_hash_mix32(h, (uint32_t)l->overpicnum);
        h = bn_hash_mix32(h, (uint32_t)l->xrepeat | ((uint32_t)l->yrepeat << 8));
        h = bn_hash_mix32(h, (uint32_t)l->xpan | ((uint32_t)l->ypan << 16));
        h = bn_hash_mix32(h, (uint32_t)l->portal);
        h = bn_hash_mix32(h, (uint32_t)(uint16_t)l->lotag | ((uint32_t)(uint16_t)l->hitag << 16));
        h = bn_hash_mix32(h, (uint32_t)l->extra);
    }
    for (int32_t i = 0; i <= BN_MAXSTATUS; ++i)
        if (w->head_stat[i] >= 0 && i != BN_STAT_FREE) { h = bn_hash_mix32(h, (uint32_t)i); h = bn_hash_mix32(h, (uint32_t)w->head_stat[i]); }
    h = bn_hash_mix32(h, (uint32_t)w->sprites_used);
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) {
        const bn_sprite *sp = &w->sprites[i];
        if (sp->statnum == BN_STAT_FREE) continue;
        h = bn_hash_mix32(h, (uint32_t)i);
        h = bn_hash_mix32(h, (uint32_t)sp->x);
        h = bn_hash_mix32(h, (uint32_t)sp->y);
        h = bn_hash_mix32(h, (uint32_t)sp->z);
        h = bn_hash_mix32(h, (uint32_t)sp->cstat | ((uint32_t)(uint8_t)sp->shade << 16) | ((uint32_t)sp->pal << 24));
        h = bn_hash_mix32(h, (uint32_t)sp->picnum);
        h = bn_hash_mix32(h, (uint32_t)sp->clipdist | ((uint32_t)sp->xrepeat << 8) | ((uint32_t)sp->yrepeat << 16));
        h = bn_hash_mix32(h, (uint32_t)(uint8_t)sp->xoffset | ((uint32_t)(uint8_t)sp->yoffset << 8));
        h = bn_hash_mix32(h, (uint32_t)sp->sectnum);
        h = bn_hash_mix32(h, (uint32_t)(uint16_t)sp->statnum);
        h = bn_hash_mix32(h, sp->ang);
        h = bn_hash_mix32(h, (uint32_t)sp->owner);
        h = bn_hash_mix32(h, (uint32_t)sp->xvel);
        h = bn_hash_mix32(h, (uint32_t)sp->yvel);
        h = bn_hash_mix32(h, (uint32_t)sp->zvel);
        h = bn_hash_mix32(h, (uint32_t)(uint16_t)sp->lotag | ((uint32_t)(uint16_t)sp->hitag << 16));
        h = bn_hash_mix32(h, (uint32_t)sp->extra);
        h = bn_hash_mix32(h, (uint32_t)w->next_sect[i]);
        h = bn_hash_mix32(h, (uint32_t)w->next_stat[i]);
    }
    return h;
}

int bn_world_copy(bn_world *dst, const bn_world *src)
{
    if (dst == src) return 0;
    dst->numsectors = src->numsectors;
    dst->numwalls = src->numwalls;
    dst->numportals = src->numportals;
    dst->start = src->start;
    memcpy(dst->sectors, src->sectors, sizeof(bn_sector) * (size_t)src->numsectors);
    memcpy(dst->walls, src->walls, sizeof(bn_wall) * (size_t)src->numwalls);
    memcpy(dst->portals, src->portals, sizeof(bn_portal) * (size_t)src->numportals);
    memcpy(dst->sprites, src->sprites, sizeof(bn_sprite) * BN_MAXSPRITES);
    memcpy(dst->head_sect, src->head_sect, sizeof(int32_t) * BN_MAXSECTORS);
    memcpy(dst->head_stat, src->head_stat, sizeof(int32_t) * (BN_MAXSTATUS + 1));
    memcpy(dst->prev_sect, src->prev_sect, sizeof(int32_t) * BN_MAXSPRITES);
    memcpy(dst->next_sect, src->next_sect, sizeof(int32_t) * BN_MAXSPRITES);
    memcpy(dst->prev_stat, src->prev_stat, sizeof(int32_t) * BN_MAXSPRITES);
    memcpy(dst->next_stat, src->next_stat, sizeof(int32_t) * BN_MAXSPRITES);
    dst->sprites_used = src->sprites_used;
    dst->sprite_hiwater = src->sprite_hiwater;
    return bn_world_rebuild_derived(dst);
}
