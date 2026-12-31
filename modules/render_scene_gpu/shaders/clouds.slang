// The clouds of the sky, in Slang: two flat layers seen from below, heaps
// and high streaks, each cut from a noise in the World's own place, so they
// drift with the wind and pass overhead as the eye travels. A heap is lit by
// how much of it lies on the way to the sun, bright and rimmed where thin
// and toward it, grey where deep; the streaks are thin everywhere.

module clouds;

import lighting;
import pcg;

// Where the eye is on one size of one of the clouds' noises: the grid's cell,
// which starts over past 2 to the 32nd, as the noise's numbers do, and how far
// within it. So a place far out or long after is as fine as the first.
public struct CloudCell
{
    public uint2 cell;
    public float2 within;
}

// Each noise's sizes in `Clouds.cells`, by its first (`blocks.cpp` lays them).
static const uint kHeapsFirst = 0u;
static const uint kBendFirst = 6u;
static const uint kTornFirst = 8u;
static const uint kBankFirst = 11u;
static const uint kThreadsFirst = 15u;
static const uint kCloudCells = 22u;

// The clouds as a frame gives them (std140).
public struct Clouds
{
    // How thick the noise is where a heap begins, and where a streak does,
    // one for none; how far the heaps' layer is above the eye, in heaps; and
    // one where there are any.
    public float4 cover;
    // The way the streaks are drawn out, and how far their layer is above the
    // eye, in heaps.
    public float4 along;
    // The light a cloud gives back of the sun's, a heap and a streak, which has it
    // longer in the evening; and of the sky's.
    public float4 sun;
    public float4 high;
    public float4 around;
    public CloudCell cells[kCloudCells];
}

// Past where a heap begins, how much thicker the noise is where it is whole
// (`blocks.cpp` finds where it begins, for a share of the sky, by it).
static const float kHeapsEdge = 0.16;
// A streak has no edge. How much ice lies in one goes by the noise's power, as
// radar finds it in cirrus (Hogan and Kew 2005): so one fades out over a long
// way, and few places in it are much thicker than the rest. How thick it is
// where `Clouds.cover` has it begin, a part of the thickest there is, and how fast
// it grows from there.
static const float kStreaksBegin = 0.56;
static const float kStreaksGrow = 23.0;
// How deep the thickest streak and heap are to light that goes straight
// through (Beer and Lambert's optical depth): a veil the sun still dazzles
// through, and a cloud that hides it.
static const float kStreaksDepth = 2.5;
// And how deep it is to what it gives back itself: at the most it hides 70 % of the
// sky behind it, and more than that of a light that goes straight through.
static const float kStreaksVeil = 1.2;
// Of the light a streak turned, how much comes from all around and not from behind it: each
// turn keeps 0.8 of the way it had, so what an optical depth of d turned keeps
// (e^-0.2d - e^-d) / (1 - e^-d) of it, 0.78 of it at 0.3 and 0.71 at one.
static const float kStreaksAround = 0.27;
static const float kHeapsDepth = 60.0;
// The layers bend down to the horizon as if the Earth were smaller than it
// is, by the least a way may climb: the clouds there keep their shape.
static const float kLeastClimb = 0.09;

// A number of nought to one for a place of a noise's grid, each layer's far from the
// others'.
float scattered(uint2 at, uint layer)
{
    return float(pcg(at.x + pcg(at.y + (layer << 24u))) >> 8u) / 16777215.0;
}

// Gradient noise about nought: a slope at each place of a grid, blended
// between them without a crease; `off` is how far from where the eye is.
float noise(CloudCell eye, float2 off, uint layer)
{
    const float2 at = eye.within + off;
    const float2 cell = floor(at);
    const float2 within = at - cell;
    const float2 blend = within * within * within * (within * (within * 6.0 - 15.0) + 10.0);
    float corners[4];
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        const uint2 aside = uint2(corner & 1u, corner >> 1);
        const float turn = scattered(eye.cell + uint2(int2(cell)) + aside, layer) * 2.0 * kPi;
        corners[corner] = dot(float2(cos(turn), sin(turn)), within - float2(aside));
    }
    return lerp(lerp(corners[0], corners[1], blend.x), lerp(corners[2], corners[3], blend.x), blend.y) * 1.5;
}

// The noise whose sizes begin at `first`, `off` from where the eye is, at
// `octaves` sizes, each half of the one before and `rough` times as strong, and
// turned, so no grid shows; one too fine for the pixel, `wide` across, fades out.
float heaped(Clouds clouds, uint first, float2 off, float wide, uint octaves, uint layer, float rough)
{
    float sum = 0.0;
    float weight = 1.0;
    float weights = 0.0;
    for (uint octave = 0u; octave < octaves; ++octave)
    {
        const float shows = saturate(1.5 - 2.0 * wide);
        if (shows > 0.0)
        {
            sum += weight * shows * noise(clouds.cells[first + octave], off, layer + octave);
        }
        weights += weight;
        off = float2(off.x * 1.6 + off.y * 1.2, off.y * 1.6 - off.x * 1.2);
        wide *= 2.0;
        weight *= rough;
    }
    return sum / weights;
}

float heaped(Clouds clouds, uint first, float2 off, float wide, uint octaves, uint layer)
{
    return heaped(clouds, first, off, wide, octaves, layer, 0.52);
}

// How thick the heaps are `off` from over the eye, nought to one about a half.
float heapsAt(Clouds clouds, float2 off, float wide, uint octaves)
{
    return heaped(clouds, kHeapsFirst, off, wide, octaves, 1u) * 0.5 + 0.5;
}

// How much of light toward `cosine` of the sun's way a drop sends on ahead
// (Henyey and Greenstein's phase, one where even).
float ahead(float cosine, float g)
{
    const float bent = 1.0 + g * g - 2.0 * g * cosine;
    return (1.0 - g * g) / (bent * sqrt(bent));
}

// The light `behind` seen along `toward` through the clouds, with theirs. A
// share of it comes through the thickest, scattered. `straight` is how much of
// a light as small as the sun comes through unscattered, next to nothing there.
public float3 throughClouds(Clouds clouds, float3 toward, float3 toSun, float3 behind, out float straight)
{
    straight = 1.0;
    const float climb = max(toward.y, 0.0);
    // How far off the way meets a layer, and how wide the pixel is there, for
    // each it is above the eye.
    const float2 reach = toward.xz / (climb + kLeastClimb);
    const float widens = max(length(ddx(reach)), length(ddy(reach)));
    if (climb <= 0.0)
    {
        return behind;
    }
    const float cosine = dot(toward, toSun);
    // Into the haze toward the horizon.
    const float shows = smoothstep(0.01, 0.14, climb);
    float3 seen = behind;
    if (clouds.cover.y < 1.0)
    {
        // The streaks: banks far apart, long the way they are drawn out, and in them
        // finer threads, ragged, that show where the bank lets them.
        const float2 drawn = clouds.along.xy;
        const float2 high = reach * clouds.along.z;
        const float2 along = float2(dot(high, drawn), dot(high, float2(-drawn.y, drawn.x)));
        const float wide = widens * clouds.along.z;
        const float torn =
            heaped(clouds, kTornFirst, along * float2(0.09, 0.2) + float2(0.0, 5.0), wide * 0.2, 3u, 31u);
        const float bank =
            heaped(clouds, kBankFirst, along * float2(0.09, 0.25) + torn * float2(0.7, 0.4), wide * 0.25, 4u, 53u);
        const float threads = heaped(clouds, kThreadsFirst, along * float2(0.3, 1.2) + torn * float2(0.7, 1.4),
                                     wide * 1.2, 7u, 37u, 0.72);
        const float past = 0.5 + 0.25 * bank + 0.3 * threads - clouds.cover.y;
        const float thin = 1.0 - exp(-kStreaksBegin * exp(kStreaksGrow * past));
        // Ice sends most light on ahead (a mean cosine of 0.8, Baran et al. 2001) and
        // next to none is lost in it. So beside a white wall that faces the sun a streak
        // is brighter toward it and a tenth as bright the other way, where 0.05 is what
        // turns more than once (`tools/walk_ice_light.py`). The sky's light it only
        // turns, and loses none: most of what comes to the eye was behind the streak, on
        // much the same way, and some from all around. So by day it is hardly ever darker
        // than the sky.
        const float3 lit = clouds.high.rgb * (0.25 * ahead(cosine, 0.8) + 0.05) +
                           lerp(seen, clouds.around.rgb, kStreaksAround);
        seen = lerp(seen, lit, (1.0 - exp(-kStreaksVeil * thin)) * shows);
        straight *= exp(-kStreaksDepth * thin * shows);
    }
    if (clouds.cover.x < 1.0)
    {
        const float2 over = reach * clouds.cover.z;
        const float wide = widens * clouds.cover.z;
        const float2 at =
            over + 0.55 * float2(heaped(clouds, kBendFirst, over * 0.7 + float2(3.1, 0.0), wide * 0.7, 2u, 11u),
                                 heaped(clouds, kBendFirst, over * 0.7 + float2(0.0, 7.7), wide * 0.7, 2u, 17u));
        const float edge = clouds.cover.x;
        const float thick = heapsAt(clouds, at, wide, 6u);
        const float body = smoothstep(edge, edge + kHeapsEdge, thick) * shows * 0.95;
        if (body > 0.0)
        {
            // What of the heap is on the way to the sun: two looks along it,
            // coarser, since light spreads as it goes.
            const float2 flat = toSun.xz / max(length(toSun.xz), 1e-4);
            const float before = saturate((heapsAt(clouds, at + flat * 0.10, wide, 4u) - edge) / 0.3) +
                                 saturate((heapsAt(clouds, at + flat * 0.28, wide, 4u) - edge) / 0.3);
            const float deep = saturate((thick - edge) / 0.35);
            // Light goes on from drop to drop, so the far side of a heap is
            // dimmer and never dark.
            const float reaches = lerp(exp(-0.3 * before), exp(-1.5 * before), 0.55) * (1.0 - 0.25 * deep);
            const float phase = 0.7 + 0.3 * ahead(cosine, 0.75) * exp(-2.5 * deep);
            const float3 lit =
                clouds.sun.rgb * (reaches * phase) + clouds.around.rgb * (0.7 + 0.2 * (1.0 - deep));
            seen = lerp(seen, lit, body);
            straight *= exp(-kHeapsDepth * deep * shows);
        }
    }
    return seen;
}
