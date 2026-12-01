#include "bn_interp.h"
#include <string.h>

static int64_t read_entry(const bn_interp_entry *e) { return e->p64 ? *e->p64 : (int64_t)*e->p32; }

void bn_interp_clear(bn_interp *ip) { ip->n = 0; }

static int32_t add(bn_interp *ip, int64_t *p64, int32_t *p32)
{
    if (ip->n >= BN_INTERP_MAX) return -1;
    bn_interp_entry *e = &ip->e[ip->n];
    e->p64 = p64;
    e->p32 = p32;
    e->prev = e->cur = read_entry(e);
    return ip->n++;
}

int32_t bn_interp_add64(bn_interp *ip, int64_t *p) { return add(ip, p, NULL); }
int32_t bn_interp_add32(bn_interp *ip, int32_t *p) { return add(ip, NULL, p); }

void bn_interp_before_tick(bn_interp *ip)
{
    for (int32_t i = 0; i < ip->n; ++i) ip->e[i].prev = read_entry(&ip->e[i]);
}

void bn_interp_after_tick(bn_interp *ip)
{
    for (int32_t i = 0; i < ip->n; ++i) ip->e[i].cur = read_entry(&ip->e[i]);
}

void bn_interp_reset(bn_interp *ip, int32_t idx)
{
    if (idx < 0 || idx >= ip->n) return;
    ip->e[idx].prev = ip->e[idx].cur = read_entry(&ip->e[idx]);
}

int64_t bn_interp_value(const bn_interp *ip, int32_t idx, int32_t alpha_q16)
{
    if (idx < 0 || idx >= ip->n) return 0;
    const bn_interp_entry *e = &ip->e[idx];
    const int64_t d = e->cur - e->prev;
    /* (d·alpha) >> 16 без переполнения при больших d: делим пополам на части */
    return e->prev + (d >> 16) * alpha_q16 + (((d & 0xFFFF) * alpha_q16) >> 16);
}
