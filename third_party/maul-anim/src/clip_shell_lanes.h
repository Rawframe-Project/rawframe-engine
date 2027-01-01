// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The shell metric (clip_shell.h) on eight samples at a time. Each lane has
// the scalar functions' arithmetic in its order, so it gives their bits;
// plain loops over the lanes let any compiler use the vectors it has.

#ifndef MAUL_ANIM_SRC_CLIP_SHELL_LANES_H
#define MAUL_ANIM_SRC_CLIP_SHELL_LANES_H

#include "clip_shell.h"

#include "maul-anim/base.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define MANI_SHELL_LANES 8u

// A bone's locals over eight samples: rotation, translation, scale.
typedef struct maniShellParts
{
    double v[10][MANI_SHELL_LANES];
} maniShellParts;

// A bone's matrices over eight samples, each as maniShellMatrix.
typedef struct maniShellLanes
{
    double m[12][MANI_SHELL_LANES];
} maniShellLanes;

static inline void maniShellSetPart(maniShellParts* out, uint32_t lane, const maniTransform* t)
{
    const float v[10] = {t->rotation.x,    t->rotation.y,    t->rotation.z,    t->rotation.w,
                         t->translation.x, t->translation.y, t->translation.z, t->scale.x,
                         t->scale.y,       t->scale.z};
    for (uint32_t i = 0; i < 10; ++i)
    {
        out->v[i][lane] = (double)v[i];
    }
}

static inline maniTransform maniShellGetPart(const maniShellParts* p, uint32_t lane)
{
    float v[10];
    for (uint32_t i = 0; i < 10; ++i)
    {
        v[i] = (float)p->v[i][lane];
    }
    return (maniTransform){{v[4], v[5], v[6]}, {v[0], v[1], v[2], v[3]}, {v[7], v[8], v[9]}};
}

// maniShellLocal a lane: the turn, then each axis scaled.
static inline void maniShellLocalLanes(const maniShellParts* restrict p,
                                       maniShellLanes* restrict out)
{
    const double* x = p->v[0];
    const double* y = p->v[1];
    const double* z = p->v[2];
    const double* w = p->v[3];
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        out->m[0][l] = (1.0 - 2.0 * (y[l] * y[l] + z[l] * z[l])) * p->v[7][l];
        out->m[1][l] = 2.0 * (x[l] * y[l] + w[l] * z[l]) * p->v[7][l];
        out->m[2][l] = 2.0 * (x[l] * z[l] - w[l] * y[l]) * p->v[7][l];
    }
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        out->m[3][l] = 2.0 * (x[l] * y[l] - w[l] * z[l]) * p->v[8][l];
        out->m[4][l] = (1.0 - 2.0 * (x[l] * x[l] + z[l] * z[l])) * p->v[8][l];
        out->m[5][l] = 2.0 * (y[l] * z[l] + w[l] * x[l]) * p->v[8][l];
    }
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        out->m[6][l] = 2.0 * (x[l] * z[l] + w[l] * y[l]) * p->v[9][l];
        out->m[7][l] = 2.0 * (y[l] * z[l] - w[l] * x[l]) * p->v[9][l];
        out->m[8][l] = (1.0 - 2.0 * (x[l] * x[l] + y[l] * y[l])) * p->v[9][l];
    }
    for (uint32_t i = 0; i < 3; ++i)
    {
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            out->m[9 + i][l] = p->v[4 + i][l];
        }
    }
}

// maniShellMul a lane; out is neither a nor b.
static inline void maniShellMulLanes(const maniShellLanes* restrict a,
                                     const maniShellLanes* restrict b, maniShellLanes* restrict out)
{
    for (uint32_t c = 0; c < 4; ++c)
    {
        for (uint32_t k = 0; k < 3; ++k)
        {
            for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
            {
                out->m[3 * c + k][l] = a->m[k][l] * b->m[3 * c][l] +
                                       a->m[3 + k][l] * b->m[3 * c + 1][l] +
                                       a->m[6 + k][l] * b->m[3 * c + 2][l];
            }
        }
    }
    for (uint32_t k = 0; k < 3; ++k)
    {
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            out->m[9 + k][l] = out->m[9 + k][l] + a->m[9 + k][l];
        }
    }
}

// Where matrices put the three points at a distance on their axes.
typedef struct maniShellPoints
{
    double p[9][MANI_SHELL_LANES];
} maniShellPoints;

static inline void maniShellPointLanes(const maniShellLanes* m, double distance,
                                       maniShellPoints* out)
{
    for (uint32_t i = 0; i < 9; ++i)
    {
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            out->p[i][l] = m->m[i][l] * distance + m->m[9 + i % 3][l];
        }
    }
}

// maniShellError a lane, from the points of one of its matrices, less a
// precision.
static inline void maniShellErrorLanes(const maniShellPoints* restrict a,
                                       const maniShellLanes* restrict b, double distance,
                                       double precision, double out[restrict MANI_SHELL_LANES])
{
    double worst[MANI_SHELL_LANES] = {0.0};
    for (uint32_t axis = 0; axis < 3; ++axis)
    {
        double squared[MANI_SHELL_LANES] = {0.0};
        for (uint32_t k = 0; k < 3; ++k)
        {
            for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
            {
                double pb = b->m[3 * axis + k][l] * distance + b->m[9 + k][l];
                double d = a->p[3 * axis + k][l] - pb;
                squared[l] += d * d;
            }
        }
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            double reach = sqrt(squared[l]);
            worst[l] = reach > worst[l] ? reach : worst[l];
        }
    }
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        out[l] = worst[l] - precision;
    }
}

// A bone's matrices under its parent from its locals, an additive clip's
// over the rest.
void maniShellBoneLanes(const maniSkeleton* skeleton, uint32_t bone, bool additive,
                        const maniShellParts* p, maniShellLanes* out);

// A bone's model matrices from its local ones, under its parent's in a row
// of all bones.
void maniShellUnderLanes(const maniSkeleton* skeleton, const maniShellLanes* row, uint32_t bone,
                         const maniShellLanes* local, maniShellLanes* out);

#endif // MAUL_ANIM_SRC_CLIP_SHELL_LANES_H
