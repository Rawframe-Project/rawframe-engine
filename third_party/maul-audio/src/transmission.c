// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Transmission walks (transmission.h). The next query starts a
// millimetre past the surface just crossed, enough to clear it at any
// distance a float position holds to that precision (a kilometre).

#include "transmission.h"

#include <math.h>

#define PAST 1e-3f

maudRay maudPathRay(const maudPose* listener, const maudPose* source, float radius,
                    maudVector3 point, float minDistance)
{
    double r = (double)radius;
    double d[3] = {(double)source->position.x + r * (double)point.x - (double)listener->position.x,
                   (double)source->position.y + r * (double)point.y - (double)listener->position.y,
                   (double)source->position.z + r * (double)point.z - (double)listener->position.z};
    double length = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    maudRay ray = {listener->position, {0.0f, 0.0f, -1.0f}, minDistance, (float)length};
    if (length > 0.0)
    {
        ray.direction =
            (maudVector3){(float)(d[0] / length), (float)(d[1] / length), (float)(d[2] / length)};
    }
    return ray;
}

bool maudCrossSurface(const maudRayHit* hit, const maudRay* ray,
                      const maudAcousticMaterial* materials, uint32_t materialCount,
                      float* transmission, float* nextMin)
{
    if (!(hit->distance >= ray->minDistance) || !(hit->distance <= ray->maxDistance))
    {
        return false;
    }
    for (int b = 0; b < MAUD_BANDS; ++b)
    {
        transmission[b] *=
            hit->material < materialCount ? materials[hit->material].transmission[b] : 0.0f;
    }
    *nextMin = hit->distance + PAST;
    return true;
}

uint32_t maudTakeWalks(const maudWalk* walks, uint32_t count, maudDirectResult* result)
{
    double sum[MAUD_BANDS] = {0.0};
    uint32_t taken = 0;
    result->surfaceCount = 0;
    for (; taken < count && walks[taken].source == walks[0].source; ++taken)
    {
        const maudWalk* walk = &walks[taken];
        for (int b = 0; b < MAUD_BANDS; ++b)
        {
            sum[b] += (double)walk->transmission[b];
        }
        if (walk->surfaces > result->surfaceCount)
        {
            result->surfaceCount = walk->surfaces;
        }
    }
    for (int b = 0; b < MAUD_BANDS; ++b)
    {
        result->transmission[b] = (float)(sum[b] / (double)taken);
    }
    return taken;
}
