// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Transmission walks: from the listener towards the source, or towards a
// point of a volumetric one, one closest hit at a time, every query
// starting at the listener with its minimum distance just past the last
// surface, so no offset builds up; each surface crossed multiplies the
// transmission by its material's.

#ifndef MAUL_AUDIO_SRC_TRANSMISSION_H
#define MAUL_AUDIO_SRC_TRANSMISSION_H

#include "maul-audio/spatializer.h"

// The most walks a source makes: a volumetric one walks to this many of
// its hidden points and takes their mean.
#define MAUD_TRANSMISSION_WALKS 8u
// The point of a walk to the source itself.
#define MAUD_WALK_CENTRE UINT32_MAX

typedef struct maudWalk
{
    // The source's slot, and which of its sphere's points the walk goes
    // to, or MAUD_WALK_CENTRE.
    uint32_t source;
    uint32_t point;
    // The surfaces crossed, how far the walk got, and what passed.
    uint32_t surfaces;
    float from;
    float transmission[MAUD_BANDS];
} maudWalk;

// The ray from the listener to a point of the unit ball scaled by radius
// around the source (radius 0 for the source itself), starting at
// minDistance.
maudRay maudPathRay(const maudPose* listener, const maudPose* source, float radius,
                    maudVector3 point, float minDistance);

// Crosses the surface a hit found on a ray, if it found one: multiplies
// transmission by the material's (a material outside the table blocks
// fully) and gives the next minimum distance. False when the hit is a
// miss, which ends the walk.
MAUD_NODISCARD bool maudCrossSurface(const maudRayHit* hit, const maudRay* ray,
                                     const maudAcousticMaterial* materials, uint32_t materialCount,
                                     float* transmission, float* nextMin);

// Takes the walks of one source, the first `count` from `walks` on that
// share its slot: the mean of what they passed, and the most surfaces
// one of them crossed. Returns how many it took.
uint32_t maudTakeWalks(const maudWalk* walks, uint32_t count, maudDirectResult* result);

#endif // MAUL_AUDIO_SRC_TRANSMISSION_H
