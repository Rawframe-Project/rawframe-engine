// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A signal's rhythm from the rise of its spectrum at each hop: the
// novelty, the onsets, the tempo and the beats the signal analyzer
// saves (docs/internals/analysis.md). Everything is computed in double
// in a fixed order with portable_math.h's functions, so the results are
// the same bits everywhere.

#ifndef MAUL_AUDIO_SRC_ANALYSIS_RHYTHM_H
#define MAUL_AUDIO_SRC_ANALYSIS_RHYTHM_H

#include <stdint.h>

// An onset is the strongest within this many hops each side.
#define MAUD_ONSET_REACH 3u

// The most onsets hops of novelty can hold: two are more than the reach
// apart.
static inline uint32_t maudMaxOnsets(uint32_t hops)
{
    return hops / (MAUD_ONSET_REACH + 1u) + 1u;
}

typedef struct maudRhythm
{
    // In: the rise at each hop and their count; the hop in frames, and
    // the rate; the onsets' threshold and the tempos considered.
    const float* flux;
    uint32_t hops;
    uint32_t hop;
    uint32_t rate;
    double threshold;
    double lowestTempo;
    double highestTempo;
    // Scratch of hops entries each.
    double* novelty;
    double* score;
    int32_t* back;
    // Out: the onsets, in room for maudMaxOnsets(hops); the beats, in room
    // for hops; the tempo (0 for none) and its confidence.
    uint32_t* onsetFrames;
    float* onsetStrengths;
    uint32_t onsetCount;
    uint32_t* beats;
    uint32_t beatCount;
    double tempo;
    double confidence;
} maudRhythm;

// Finds the rhythm's outputs from its inputs.
void maudFindRhythm(maudRhythm* rhythm);

#endif // MAUL_AUDIO_SRC_ANALYSIS_RHYTHM_H
