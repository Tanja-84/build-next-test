/*
 * vox_mesh.c — сетка воксельной модели для GPU-бэкенда (M9.6, ADR-0014): открытые грани,
 * жадное слияние при равных цвете и равномерном AO. Целочисленно (проверяется sim_purity).
 */
#include "bn_mesh.h"
#include <stdlib.h>
#include <string.h>

#define KEY_ON      1u
#define KEY_UNIFORM (1u << 17)

static int push(bn_voxmesh *o, const bn_vox_quad *q)
{
    if (o->n >= o->cap) {
        const int32_t cap = o->cap ? o->cap * 2 : 256;
        bn_vox_quad *p = (bn_vox_quad *)realloc(o->q, (size_t)cap * sizeof *p);
        if (!p) return -1;
        o->q = p;
        o->cap = cap;
    }
    o->q[o->n++] = *q;
    return 0;
}

int bn_voxmesh_build(bn_voxmesh *out, const bn_voxmodel *m)
{
    out->n = 0;
    const int32_t dim[3] = { m->sx, m->sy, m->sz };
    uint32_t *mask = (uint32_t *)malloc((size_t)BN_VOX_MAXDIM * BN_VOX_MAXDIM * sizeof(uint32_t));
    if (!mask) return -1;
    int rc = 0;
    for (int32_t face = 0; face < 6 && !rc; ++face) {
        int32_t a, s, u, v;
        bn_vox_face_axes(face, &a, &s, &u, &v);
        const int32_t na = dim[a], nu = dim[u], nv = dim[v];
        for (int32_t i = 0; i < na && !rc; ++i) {
            /* маска слоя: ключ — цвет, AO, «AO равномерный» */
            for (int32_t cv = 0; cv < nv; ++cv)
                for (int32_t cu = 0; cu < nu; ++cu) {
                    int32_t p[3];
                    p[a] = i; p[u] = cu; p[v] = cv;
                    uint32_t key = 0;
                    if (bn_vox_face_open(m, p[0], p[1], p[2], face)) {
                        uint8_t ao[4];
                        bn_vox_face_ao(m, p[0], p[1], p[2], face, ao);
                        const uint32_t pk = (uint32_t)ao[0] | ((uint32_t)ao[1] << 2) | ((uint32_t)ao[2] << 4) | ((uint32_t)ao[3] << 6);
                        const int uni = ao[0] == ao[1] && ao[1] == ao[2] && ao[2] == ao[3];
                        key = KEY_ON | ((uint32_t)bn_vox_get(m, p[0], p[1], p[2]) << 1) | (pk << 9) | (uni ? KEY_UNIFORM : 0u);
                    }
                    mask[cu + cv * nu] = key;
                }
            for (int32_t cv = 0; cv < nv && !rc; ++cv)
                for (int32_t cu = 0; cu < nu && !rc; ++cu) {
                    const uint32_t k = mask[cu + cv * nu];
                    if (!k) continue;
                    int32_t w = 1, h = 1;
                    if (k & KEY_UNIFORM) {
                        while (cu + w < nu && mask[cu + w + cv * nu] == k) ++w;
                        for (;;) {
                            if (cv + h >= nv) break;
                            int32_t t = 0;
                            while (t < w && mask[cu + t + (cv + h) * nu] == k) ++t;
                            if (t < w) break;
                            ++h;
                        }
                    }
                    for (int32_t dv = 0; dv < h; ++dv)
                        for (int32_t du = 0; du < w; ++du) mask[cu + du + (cv + dv) * nu] = 0;
                    bn_vox_quad q;
                    q.face = (uint8_t)face;
                    q.color = (uint8_t)((k >> 1) & 255u);
                    q.ao = (uint8_t)((k >> 9) & 255u);
                    q.pad = 0;
                    q.n = (int16_t)(s > 0 ? i + 1 : i);
                    q.u0 = (int16_t)cu; q.v0 = (int16_t)cv;
                    q.u1 = (int16_t)(cu + w); q.v1 = (int16_t)(cv + h);
                    rc = push(out, &q);
                }
        }
    }
    free(mask);
    return rc;
}

void bn_voxmesh_free(bn_voxmesh *mesh)
{
    free(mesh->q);
    memset(mesh, 0, sizeof *mesh);
}
