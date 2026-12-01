/*
 * sw8_tiles_internal.h — общее для генераторов тайлов (sw8_tiles.c, sw8_tiles_m5.c).
 */
#ifndef BN_SW8_TILES_INTERNAL_H
#define BN_SW8_TILES_INTERNAL_H
#include "sw8_tiles.h"

/* Детерминированный «шум»: хэш координат (без ГПСЧ с состоянием). */
static inline uint32_t bn_tl_hash2(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = x * 0x9E3779B1u ^ (y + 0x7F4A7C15u) * 0x85EBCA77u ^ seed * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}

static inline int32_t bn_tl_sq(int32_t v) { return v * v; }

typedef uint8_t (*bn_tile_fn)(int32_t u, int32_t v);

typedef struct {
    bn_tile_fn fn;
    uint8_t    wlog, hlog;
    uint16_t   flags;
    int8_t     xoff, yoff;
} bn_tile_def;

/* Тайлы M5 (бой): номера BN_PIC_TROOPER_WALK_A … BN_PIC_COUNT − 1. */
extern const bn_tile_def bn_sw8_tiles_m5[];
#define BN_TILES_M5_FIRST BN_PIC_TROOPER_WALK_A

#endif /* BN_SW8_TILES_INTERNAL_H */
