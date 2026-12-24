// The scene's temporal anti-aliasing, in Slang:
// the frame's pre-exposed light blended with the picture before,
// read where the texel's motion says it was and kept within the colors
// around the texel now (in YCoCg), so what was not there before does not
// ghost. The motion is that of the nearest of the nine texels about it, so
// an edge or a wire before a still sky goes along whole; on one surface it is
// the texel's own, or ground that slopes away would slide. What is one surface
// the depths tell, at any speed: over a plane near over distance changes
// evenly across the picture, whatever its slope. A tenth of each
// frame is kept, the brighter weighted less, so a lone bright texel does not
// flicker; and up to three tenths where the picture before is read between
// its texels, which softens it a little each time.
// Where things pass before one another the picture before does not help: a
// texel holds parts of several, and each was elsewhere. So where what is
// behind the nearest of the nine texels goes several ways itself, by more than
// a part of a texel, the frame stands alone, smoothed over the nine; and the
// same without a picture before, or where the texel was off it. One thing
// before another, as a wire before the sky, is followed by its own motion.

import light;
import screen;

// Whether the picture before may be reused, and how far the frame is shifted
// within a texel, right and down.
struct Temporal
{
    float4 state;
}

[[vk::binding(0, 0)]] Texture2D scene;
[[vk::binding(1, 0)]] Texture2D history;
[[vk::binding(2, 0)]] Texture2D motion;
[[vk::binding(3, 0)]] SamplerState blended;
[[vk::binding(4, 0)]] ConstantBuffer<Temporal> temporal;
[[vk::binding(5, 0)]] DepthTexture2D depth;

// How steeply a texel counts for less the farther it saw from the middle of
// the one smoothed: by a normal curve of 0.55 texels.
static const float kNarrow = 1.653;

float3 ycocgOf(float3 color)
{
    return float3(0.25 * color.r + 0.5 * color.g + 0.25 * color.b,
                  0.5 * color.r - 0.5 * color.b,
                  -0.25 * color.r + 0.5 * color.g - 0.25 * color.b);
}

float3 rgbOf(float3 color)
{
    return float3(color.x + color.y - color.z, color.x + color.z, color.x - color.y - color.z);
}

float lumaOf(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

[shader("vertex")]
Screen vs(uint vertex : SV_VulkanVertexID)
{
    return screenOf(vertex);
}

// The picture before at `was`, by Catmull and Rom's cubic: sharper than the
// blend of four texels, which blurs again in every frame that moves. Its
// sixteen texels in five blended reads, the four corners' small shares left
// out.
float3 cubic(float2 was, float2 size)
{
    const float2 at = was * size;
    const float2 middle = floor(at - 0.5) + 0.5;
    const float2 past = at - middle;
    const float2 first = past * (-0.5 + past * (1.0 - 0.5 * past));
    const float2 last = past * past * (-0.5 + 0.5 * past);
    const float2 second = past * (0.5 + past * (2.0 - 1.5 * past));
    const float2 both = 1.0 - first - last;
    const float2 low = (middle - 1.0) / size;
    const float2 mid = (middle + second / both) / size;
    const float2 high = (middle + 2.0) / size;
    float4 sum = float4(history.SampleLevel(blended, mid, 0.0).rgb, 1.0) * both.x * both.y;
    sum += float4(history.SampleLevel(blended, float2(low.x, mid.y), 0.0).rgb, 1.0) * first.x * both.y;
    sum += float4(history.SampleLevel(blended, float2(high.x, mid.y), 0.0).rgb, 1.0) * last.x * both.y;
    sum += float4(history.SampleLevel(blended, float2(mid.x, low.y), 0.0).rgb, 1.0) * both.x * first.y;
    sum += float4(history.SampleLevel(blended, float2(mid.x, high.y), 0.0).rgb, 1.0) * both.x * last.y;
    return max(sum.rgb / sum.a, float3(0.0));
}

[shader("fragment")]
float4 fs(Screen screen) : SV_Target0
{
    uint width;
    uint height;
    scene.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    const int2 texel = min(int2(screen.uv * float2(size)), size - 1);
    const float3 now = bounded(scene.Load(int3(texel, 0)).rgb);
    float3 lowest = ycocgOf(now);
    float3 highest = lowest;
    int2 nearest = texel;
    float front = depth.Load(int3(texel, 0));
    float depths[9];
    float3 smoothed = float3(0.0);
    float shares = 0.0;
    float2 goes[9];
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const int2 there = clamp(texel + int2(x, y), int2(0), size - 1);
            const float3 light = bounded(scene.Load(int3(there, 0)).rgb);
            const float3 around = ycocgOf(light);
            // By how far from the texel's own middle this one saw the scene.
            const float2 off = float2(float(x), float(y)) - temporal.state.yz;
            const float share = exp(-dot(off, off) * kNarrow) / (1.0 + lumaOf(light));
            smoothed += light * share;
            shares += share;
            goes[(y + 1) * 3 + x + 1] = motion.Load(int3(there, 0)).xy * float2(size);
            lowest = min(lowest, around);
            highest = max(highest, around);
            const float ahead = depth.Load(int3(there, 0));
            depths[(y + 1) * 3 + x + 1] = ahead;
            if (ahead > front)
            {
                front = ahead;
                nearest = there;
            }
        }
    }
    // Two texels that lie opposite are together as far off as the middle twice.
    // Held against how the depth changes there: what stands closer before a
    // slope than that goes on nearly as it does.
    const int2 inside = min(texel, size - 1 - texel);
    bool whole = true;
    for (int pair = 0; pair < 4; ++pair)
    {
        // Two of which one is off the picture tell nothing.
        if (all(abs(int2(pair % 3 - 1, pair / 3 - 1)) <= inside))
        {
            const float bend = abs(depths[pair] + depths[8 - pair] - 2.0 * depths[4]);
            whole = whole && bend <= 0.25 * abs(depths[pair] - depths[8 - pair]) + 1e-4 * depths[4];
        }
    }
    // The nearest of the nine tells where an edge was. On one surface it is
    // only the next texel, which goes farther, and what is read would slide by
    // that much more with each picture.
    const float2 went = motion.Load(int3(whole ? texel : nearest, 0)).xy;
    const float2 was = (float2(texel) + 0.5) / float2(size) - went;
    // What stood at the eye itself has no place there, and no number either.
    if (temporal.state.x == 0.0 || !(all(was >= float2(0.0)) && all(was <= float2(1.0))))
    {
        return float4(smoothed / shares, 1.0);
    }
    const float3 kept = max(rgbOf(clamp(ycocgOf(cubic(was, float2(size))), lowest, highest)), float3(0.0));
    // How far between two texels it was, one for halfway.
    const float2 moved = went * float2(size);
    const float2 between = abs(moved - round(moved)) * 2.0;
    // One where those that do not go with the nearest go apart; on one surface
    // they do so by its slope alone, and its own motion tells enough.
    const float2 leads = motion.Load(int3(nearest, 0)).xy * float2(size);
    float2 least = float2(1e9);
    float2 most = float2(-1e9);
    for (int each = 0; each < 9; ++each)
    {
        const float2 beside = abs(goes[each] - leads);
        if (!(max(beside.x, beside.y) < 0.5))
        {
            least = min(least, goes[each]);
            most = max(most, goes[each]);
        }
    }
    const float differ = max(most.x - least.x, most.y - least.y);
    const float apart = whole ? 0.0 : differ < 2.0 ? clamp((differ - 0.5) / 1.5, 0.0, 1.0) : 1.0;
    const float3 fresh = lerp(now, smoothed / shares, apart);
    const float weight = max(lerp(0.1, 0.3, max(between.x, between.y)), apart);
    const float nowWeight = weight / (1.0 + lumaOf(fresh));
    const float keptWeight = (1.0 - weight) / (1.0 + lumaOf(kept));
    return float4((fresh * nowWeight + kept * keptWeight) / (nowWeight + keptWeight), 1.0);
}
