// The overlay laid over the frame's finished picture, in Slang: the
// ground's grid an editor shows, where the frame asks for it, and over it
// the overlay's target, resolved, its pieces premultiplied; both blended
// over the picture.
//
// The grid lies on the plane where Y is nought, found along each pixel's
// ray from the eye, so it reaches the horizon however high the eye is.
// Its lines are about a pixel wide, smoothed by how far the ground moves
// across a pixel. A line a meter, brighter every ten, near the ground; as
// the eye rises, each spacing fades into the next, ten times wider, so
// the lines never crowd; and they fade toward the horizon and where their
// cells shrink under a few pixels, which would shimmer. The X axis is red
// and the Z axis blue where they pass. What the scene has nearer hides
// the grid, as the ground's.

import screen;

// The grid's block: the view and projection unjittered, taking
// eye-relative places, and its inverse; the eye's X and Z folded into the
// widest spacing drawn, so a float holds the lines far out, its height,
// and whether the grid is drawn; the eye's X and Z as they are, for the
// axes, the finest spacing, by the eye's height, and how far it has faded
// into the next; and the target's width and height in pixels and their
// inverses.
struct Ground
{
    float4x4 seen;
    float4x4 toEye;
    float4 eye;
    float4 spacing;
    float4 size;
}

[[vk::binding(0, 0)]] Texture2D drawn;
[[vk::binding(1, 0)]] ConstantBuffer<Ground> ground;
[[vk::binding(2, 0)]] DepthTexture2D depth;

static const float3 kLineColor = float3(0.62, 0.63, 0.66);
static const float kMinorAlpha = 0.22;
static const float kMajorAlpha = 0.45;
static const float3 kAxisXColor = float3(0.90, 0.24, 0.24);
static const float3 kAxisZColor = float3(0.24, 0.45, 0.95);
static const float kAxisAlpha = 0.85;
// A line's width in pixels, and an axis's.
static const float kLineWidth = 1.0;
static const float kAxisWidth = 1.75;
// How much nearer the scene's depth must be to hide the grid, as a share,
// so a floor on the plane does not.
static const float kNearer = 1.002;

// How much of a line `spacing` apart a pixel at `place` covers, the lines
// `width` pixels wide and smoothed across their last pixel, `across` how
// far the place moves across a pixel. Lines whose cells shrink under a
// few pixels fade out.
float lineAt(float2 place, float2 across, float spacing, float width)
{
    const float2 pixels = max(across / spacing, 1e-6);
    const float2 off = abs(frac(place / spacing - 0.5) - 0.5) / pixels;
    const float2 on = saturate(width * 0.5 + 0.5 - off);
    const float2 fade = saturate(1.5 - pixels * 5.0);
    return max(on.x * fade.x, on.y * fade.y);
}

// How much of an axis a pixel covers, `offset` meters from it, `across`
// how far the place moves across a pixel.
float axisAt(float offset, float across)
{
    return saturate(kAxisWidth * 0.5 + 0.5 - abs(offset) / max(across, 1e-6));
}

// The grid's color at `pixel`, premultiplied; none where it is not drawn.
float4 gridAt(float2 pixel)
{
    const float2 seen = float2(pixel.x * ground.size.z * 2.0 - 1.0, 1.0 - pixel.y * ground.size.w * 2.0);
    // A point at the far end of depth is a direction: the way the pixel
    // looks, and where it meets the plane.
    const float3 toward = mul(ground.toEye, float4(seen, 0.0, 1.0)).xyz;
    const float height = ground.eye.y;
    // Endless along a way level with the ground, or no number, which is asked
    // below before it is compared: no compiler may take it that it never is.
    precise const float ahead = -height / toward.y;
    const float3 hit = toward * ahead;
    const float2 place = ground.eye.xz + hit.xz;
    const float2 fromAxes = ground.spacing.xy + hit.xz;
    // How far the ground moves across a pixel, found where every pixel
    // still runs, as derivatives need.
    const float2 across =
        float2(length(float2(ddx(place.x), ddy(place.x))), length(float2(ddx(place.y), ddy(place.y))));
    if (ground.eye.w < 0.5 || isnan(ahead) || isinf(ahead) || ahead <= 0.0)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    const float4 clip = mul(ground.seen, float4(hit, 1.0));
    const float scene = depth.Load(int3(int2(pixel), 0));
    if (scene > (clip.z / clip.w) * kNearer)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    // The spacings by the eye's height, each fading into the next.
    const float fine = ground.spacing.z;
    const float into = ground.spacing.w;
    const float minor = lineAt(place, across, fine, kLineWidth) * kMinorAlpha * (1.0 - into);
    const float middle = lineAt(place, across, fine * 10.0, kLineWidth) * lerp(kMajorAlpha, kMinorAlpha, into);
    const float major = lineAt(place, across, fine * 100.0, kLineWidth) * kMajorAlpha;
    float3 color = kLineColor;
    float alpha = max(minor, max(middle, major));
    // The axes over the lines.
    const float onZ = axisAt(fromAxes.x, across.x) * kAxisAlpha;
    if (onZ > alpha)
    {
        color = kAxisZColor;
        alpha = onZ;
    }
    const float onX = axisAt(fromAxes.y, across.y) * kAxisAlpha;
    if (onX > alpha)
    {
        color = kAxisXColor;
        alpha = onX;
    }
    // Toward the horizon, faded: by how far along the ground the point
    // lies against the eye's height, and by how flat the ray meets it.
    const float far = length(hit.xz);
    const float reach = max(abs(height) * 40.0, 60.0);
    const float flat = saturate(abs(toward.y) / length(toward) * 12.0);
    alpha *= (1.0 - smoothstep(reach * 0.4, reach, far)) * flat;
    return float4(color * alpha, alpha);
}

[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

[shader("fragment")]
float4 over(Bare bare) : SV_Target0
{
    const float4 pieces = drawn.Load(int3(int2(bare.position.xy), 0));
    return pieces + gridAt(bare.position.xy) * (1.0 - pieces.a);
}
