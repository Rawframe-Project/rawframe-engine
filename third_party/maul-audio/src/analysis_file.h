// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The saved form of a signal analysis (docs/internals/file-formats.md):
// writing what the signal analyzer found, value by value, and the
// counting rules the reader checks a file's counts against.

#ifndef MAUL_AUDIO_SRC_ANALYSIS_FILE_H
#define MAUL_AUDIO_SRC_ANALYSIS_FILE_H

#include <stddef.h>
#include <stdint.h>

// What an analysis holds, as the analyzer found it.
typedef struct maudAnalysisContent
{
    uint32_t sampleRate;
    uint32_t channelCount;
    uint32_t frameCount;
    uint32_t curvePointCount;
    const float* momentary;
    const float* shortTerm;
    float integratedLoudness;
    float loudnessRange;
    float samplePeak;
    float truePeak;
    float tempo;
    float tempoConfidence;
    uint32_t onsetCount;
    const uint32_t* onsetFrames;
    const float* onsetStrengths;
    uint32_t beatCount;
    const uint32_t* beats;
} maudAnalysisContent;

// The frames between the analyzer's spectra: a hundredth of a second,
// rounded.
static inline uint32_t maudAnalysisHop(uint32_t rate)
{
    return (rate + 50u) / 100u;
}

// The whole 100 ms segments in frames: segment k ends at
// floor((k + 1) * rate / 10).
static inline uint32_t maudAnalysisSegments(uint32_t frames, uint32_t rate)
{
    return (uint32_t)(((uint64_t)frames * 10u + 9u) / rate);
}

// The bytes the content saves to.
uint64_t maudAnalysisFileSize(const maudAnalysisContent* content);

// Writes the content into size bytes, maudAnalysisFileSize's.
void maudWriteAnalysisFile(const maudAnalysisContent* content, uint8_t* out, size_t size);

#endif // MAUL_AUDIO_SRC_ANALYSIS_FILE_H
