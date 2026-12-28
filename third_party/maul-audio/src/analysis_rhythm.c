// SPDX-License-Identifier: MIT AND ISC
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2013--2026, librosa development team.
//
// The rhythm (analysis_rhythm.h): the novelty is each hop's rise above
// the mean rise of the surrounding second, in multiples of its mean over
// the signal; onsets are its peaks; the tempo is the period at which it
// correlates best with itself, preferring 120 beats a minute; the beats
// are the chain of hops about a period apart that scores the most
// novelty (D. P. W. Ellis, "Beat tracking by dynamic programming", 2007).
//
// Altered from librosa's beat.py.
// Theirs: the beats: the score with its tightness, over half a period to two
// periods back, and the beats dropped at both ends under half the root mean
// square.
// Ours: C, the novelty, the onsets, the tempo, where the last beat is sought.
// Their license is in LICENSES/ISC-librosa.txt.

#include "analysis_rhythm.h"

#include "portable_math.h"

#include "maul-audio/base.h"

#include <math.h>

enum
{
    // The longest step between beats the search considers, in hops:
    // twice the period of 30 beats a minute at the highest hop rate,
    // 100.63 a second.
    MAX_LAG = 512
};

static const double LN2 = 0.69314718055994530942;
// The beat search's pull toward the tempo's period.
static const double TIGHTNESS = 100.0;

// The frame a hop stands for: the middle of its newest hop of frames,
// where an attack that makes the levels rise has just entered the
// transform's window.
static uint32_t HopFrame(const maudRhythm* r, uint32_t j)
{
    return (uint32_t)((uint64_t)(j + 1u) * r->hop - r->hop / 2u);
}

// The novelty; false when it is 0 throughout.
MAUD_NODISCARD static bool Novelty(maudRhythm* r)
{
    uint32_t n = r->hops;
    uint32_t reach = (r->rate / 2u + r->hop / 2u) / r->hop;
    double total = 0.0;
    for (uint32_t j = 0; j < n; ++j)
    {
        uint32_t from = j > reach ? j - reach : 0u;
        uint32_t to = j + reach < n ? j + reach : n - 1u;
        double sum = 0.0;
        for (uint32_t k = from; k <= to; ++k)
        {
            sum += (double)r->flux[k];
        }
        double above = (double)r->flux[j] - sum / (double)(to - from + 1u);
        r->novelty[j] = above > 0.0 ? above : 0.0;
        total += r->novelty[j];
    }
    if (!(total > 0.0))
    {
        return false;
    }
    double mean = total / n;
    for (uint32_t j = 0; j < n; ++j)
    {
        r->novelty[j] /= mean;
    }
    return true;
}

// The onsets: hops whose novelty reaches the threshold, above the
// MAUD_ONSET_REACH before and at least the ones after.
static void Onsets(maudRhythm* r)
{
    uint32_t n = r->hops;
    uint32_t room = maudMaxOnsets(n);
    r->onsetCount = 0;
    for (uint32_t j = 0; j < n; ++j)
    {
        double s = r->novelty[j];
        bool peak = s > 0.0 && s >= r->threshold;
        for (uint32_t k = 1; peak && k <= MAUD_ONSET_REACH; ++k)
        {
            peak = (j < k || s > r->novelty[j - k]) && (j + k >= n || s >= r->novelty[j + k]);
        }
        if (peak && r->onsetCount < room)
        {
            r->onsetFrames[r->onsetCount] = HopFrame(r, j);
            r->onsetStrengths[r->onsetCount] = (float)s;
            r->onsetCount += 1u;
        }
    }
}

// The novelty's mean and its variance.
static void Moments(const maudRhythm* r, double* meanOut, double* varianceOut)
{
    uint32_t n = r->hops;
    double mean = 0.0;
    for (uint32_t j = 0; j < n; ++j)
    {
        mean += r->novelty[j];
    }
    mean /= n;
    double variance = 0.0;
    for (uint32_t j = 0; j < n; ++j)
    {
        double d = r->novelty[j] - mean;
        variance += d * d;
    }
    *meanOut = mean;
    *varianceOut = variance / n;
}

// The best whole lag from first to last by autocorrelation weighed by
// the preference for 120 beats a minute; 0 when none correlates.
static uint32_t BestLag(const maudRhythm* r, uint32_t first, uint32_t last, double mean,
                        double* correlations, double* values)
{
    uint32_t n = r->hops;
    double preferred = 60.0 * ((double)r->rate / r->hop) / 120.0;
    uint32_t best = 0;
    for (uint32_t lag = first; lag <= last; ++lag)
    {
        double sum = 0.0;
        for (uint32_t j = 0; j + lag < n; ++j)
        {
            sum += (r->novelty[j] - mean) * (r->novelty[j + lag] - mean);
        }
        correlations[lag] = sum / (double)(n - lag);
        double octaves = maudLog((double)lag / preferred) / LN2;
        values[lag] = correlations[lag] * maudExp(-0.5 * octaves * octaves);
        if (values[lag] > 0.0 && (best == 0 || values[lag] > values[best]))
        {
            best = lag;
        }
    }
    return best;
}

// The tempo and its confidence; returns its period in hops, 0 for none.
static double Tempo(maudRhythm* r)
{
    double rate = (double)r->rate / r->hop;
    double shortest = 60.0 * rate / r->highestTempo;
    uint32_t first = (uint32_t)shortest;
    first += (double)first < shortest ? 1u : 0u;
    first = first < 1u ? 1u : first;
    uint32_t last = (uint32_t)(60.0 * rate / r->lowestTempo);
    double mean;
    double variance;
    Moments(r, &mean, &variance);
    if (first > last || last >= r->hops || !(variance > 0.0))
    {
        return 0.0;
    }
    double correlations[MAX_LAG];
    double values[MAX_LAG];
    uint32_t best = BestLag(r, first, last, mean, correlations, values);
    if (best == 0)
    {
        return 0.0;
    }
    double shift = 0.0;
    if (best > first && best < last)
    {
        double curve = values[best - 1u] - 2.0 * values[best] + values[best + 1u];
        shift = curve < 0.0 ? 0.5 * (values[best - 1u] - values[best + 1u]) / curve : 0.0;
        shift = shift < -0.5 ? -0.5 : shift > 0.5 ? 0.5 : shift;
    }
    double period = (double)best + shift;
    double tempo = 60.0 * rate / period;
    r->tempo = tempo < r->lowestTempo    ? r->lowestTempo
               : tempo > r->highestTempo ? r->highestTempo
                                         : tempo;
    double confidence = correlations[best] / variance;
    r->confidence = confidence < 0.0 ? 0.0 : confidence > 1.0 ? 1.0 : confidence;
    return period;
}

static uint32_t Round(double x)
{
    return (uint32_t)(x + 0.5);
}

// Each hop's best score, its novelty over the deviation plus the best
// of a hop shortest to longest back less its stray from the period; the
// links back. Returns the hop the chain ends at.
static uint32_t Scores(maudRhythm* r, double period, double deviation, uint32_t shortest,
                       uint32_t longest)
{
    double penalty[MAX_LAG];
    for (uint32_t lag = shortest; lag <= longest; ++lag)
    {
        double stray = maudLog((double)lag / period);
        penalty[lag] = TIGHTNESS * stray * stray;
    }
    uint32_t n = r->hops;
    for (uint32_t t = 0; t < n; ++t)
    {
        double best = 0.0;
        int32_t link = -1;
        for (uint32_t lag = shortest; lag <= longest && lag <= t; ++lag)
        {
            double candidate = r->score[t - lag] - penalty[lag];
            if (link < 0 || candidate > best)
            {
                best = candidate;
                link = (int32_t)(t - lag);
            }
        }
        double local = r->novelty[t] / deviation;
        r->score[t] = link < 0 ? local : local + best;
        r->back[t] = link;
    }
    uint32_t span = Round(period);
    uint32_t end = n - 1u;
    for (uint32_t t = n > span ? n - span : 0u; t < n; ++t)
    {
        end = r->score[t] > r->score[end] ? t : end;
    }
    return end;
}

// The chain from end back, in order, less the beats at its ends weaker
// than half the beats' root mean square novelty, as frames.
static void Chain(maudRhythm* r, uint32_t end)
{
    uint32_t count = 0;
    for (int32_t t = (int32_t)end; t >= 0; t = r->back[t])
    {
        r->beats[count++] = (uint32_t)t;
    }
    for (uint32_t i = 0; i < count / 2u; ++i)
    {
        uint32_t swap = r->beats[i];
        r->beats[i] = r->beats[count - 1u - i];
        r->beats[count - 1u - i] = swap;
    }
    double energy = 0.0;
    for (uint32_t i = 0; i < count; ++i)
    {
        double s = r->novelty[r->beats[i]];
        energy += s * s;
    }
    double weak = 0.5 * sqrt(energy / count);
    uint32_t from = 0;
    while (from < count && r->novelty[r->beats[from]] < weak)
    {
        ++from;
    }
    while (count > from && r->novelty[r->beats[count - 1u]] < weak)
    {
        --count;
    }
    for (uint32_t i = from; i < count; ++i)
    {
        r->beats[i - from] = HopFrame(r, r->beats[i]);
    }
    r->beatCount = count - from;
}

static void Beats(maudRhythm* r, double period)
{
    double mean;
    double variance;
    Moments(r, &mean, &variance);
    uint32_t shortest = Round(period / 2.0);
    shortest = shortest < 1u ? 1u : shortest;
    uint32_t longest = Round(2.0 * period);
    longest = longest >= MAX_LAG ? MAX_LAG - 1u : longest;
    if (!(variance > 0.0) || shortest > longest)
    {
        return;
    }
    Chain(r, Scores(r, period, sqrt(variance), shortest, longest));
}

void maudFindRhythm(maudRhythm* rhythm)
{
    rhythm->onsetCount = 0;
    rhythm->beatCount = 0;
    rhythm->tempo = 0.0;
    rhythm->confidence = 0.0;
    if (rhythm->hops == 0 || !Novelty(rhythm))
    {
        return;
    }
    Onsets(rhythm);
    double period = Tempo(rhythm);
    if (period > 0.0)
    {
        Beats(rhythm, period);
    }
}
