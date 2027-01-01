// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A spring step at another rate than the one its values were tuned at.

#ifndef MAUL_ANIM_SRC_SPRING_RATE_H
#define MAUL_ANIM_SRC_SPRING_RATE_H

// What a step takes of each part of a tail's motion: of the tail's way in
// the last step; of the forces' push in a step of the reference rate; of
// the head's way (the mean of this step's and the last one's); and of what
// the head's way grew by from the last step to this one.
typedef struct maniSpringShares
{
    float way;
    float push;
    float head;
    float turn;
} maniSpringShares;

// The shares of a step of ratio reference steps, for a tail that keeps
// `kept` of its way in a reference step (0 to 1) and whose forces push it
// out along its bone by `stretch` of the bone's length there (physics-seam.md,
// "Other step rates").
maniSpringShares maniSpringSharesAt(double kept, double stretch, double ratio);

#endif // MAUL_ANIM_SRC_SPRING_RATE_H
