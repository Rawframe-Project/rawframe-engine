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
// its texels, which softens it a little each time. Without a picture before,
// or where the texel was off it, the frame alone; and as far as something stood
// before it that is gone, which the picture's depth tells, kept beside its
// light: its color may lie within those about the texel now, a gap between
// leaves, and would show there as a square.

import light;
import screen;

// Whether the picture before may be reused.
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

// How many times nearer than anything about a texel what stood there before has
// to be to have hidden it: more than one that goes away does in a frame.
static const float kHid = 1.5;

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
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const int2 there = clamp(texel + int2(x, y), int2(0), size - 1);
            const float3 around = ycocgOf(bounded(scene.Load(int3(there, 0)).rgb));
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
    // What stood at the eye itself has no place there, and its motion may be no
    // finite number: asked first, as free math promises no comparison's answer
    // for one.
    const bool endless = any(isnan(went)) || any(isinf(went));
    if (temporal.state.x == 0.0 || endless || any(was < float2(0.0)) || any(was > float2(1.0)))
    {
        return float4(now, depths[4]);
    }
    // How much of what is read there is of something nearer that stood before it and
    // is gone; the least a kept depth tells apart on top.
    const float2 read = was * float2(size) - 0.5;
    const int2 corner = int2(floor(read));
    const float2 past = read - floor(read);
    float hidden = 0.0;
    for (int tap = 0; tap < 4; ++tap)
    {
        const int2 step = int2(tap % 2, tap / 2);
        const float2 part = lerp(1.0 - past, past, float2(step));
        const float stood = history.Load(int3(clamp(corner + step, int2(0), size - 1), 0)).a;
        hidden += stood > front * kHid + 1e-6 ? part.x * part.y : 0.0;
    }
    const float3 kept = max(rgbOf(clamp(ycocgOf(cubic(was, float2(size))), lowest, highest)), float3(0.0));
    // How far between two texels it was, one for halfway.
    const float2 moved = went * float2(size);
    const float2 between = abs(moved - round(moved)) * 2.0;
    // The new picture counts for as much more as was hidden there.
    const float weight = lerp(lerp(0.1, 0.3, max(between.x, between.y)), 1.0, saturate(hidden));
    const float nowWeight = weight / (1.0 + lumaOf(now));
    const float keptWeight = (1.0 - weight) / (1.0 + lumaOf(kept));
    return float4((now * nowWeight + kept * keptWeight) / (nowWeight + keptWeight), depths[4]);
}
