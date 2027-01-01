// The sky behind the scene's models, in Slang: one
// triangle covering the target at the far end of reversed-Z depth, so it
// lands only where no model's depth lies. Its light in candela per square
// meter times the exposure the device holds, which a metered camera moves
// from frame to frame; and no motion. With the sky's picture, its
// light the way each point looks, and how far that way moved on the target
// since the frame before, for the temporal pass; a thousand targets for a way
// that was behind the eye, as the models have it (scene.slang).

import air;
import clouds;
import light;
import lighting;
import stars;

struct Sky
{
    float4 light;
    // The picture's levels, nought for none; where a point of the target
    // looks, the jittered view's inverse; and the view unjittered and the
    // frame before's.
    float4 environment;
    // The ground's light below the horizon, for the sky drawn
    // without a picture, and with one by what its own ground is darkened
    // under clouds; w is 1 where it is drawn graded, an editor's view.
    float4 ground;
    float4x4 toDirection;
    float4x4 unjittered;
    float4x4 previous;
    // The way to the sun and the tangent of half its angle; its disc's
    // light, w one where there is a disc or a glow; and its glow's, w one
    // over the radians it falls to 1/e across.
    float4 toSun;
    float4 disc;
    float4 halo;
    // The stars: the brightest's light, nought for none; the cells along a
    // cube's edge; how much they flicker; and the time.
    float4 stars;
    // The clouds over it, and the air the sky is seen through.
    Clouds clouds;
    Air air;
}

// The exposure's EV100 and the factor it scales light by.
struct Exposure
{
    float4 value;
}

[[vk::binding(0, 0)]] ConstantBuffer<Sky> sky;
[[vk::binding(1, 0)]] StructuredBuffer<Exposure> exposure;
[[vk::binding(2, 0)]] TextureCube environmentTexture;
[[vk::binding(3, 0)]] SamplerState environmentSampler;
// The shade in the air along the view (`airShaded`), where the frame gathers it.
[[vk::binding(4, 0)]] Texture3D<float4> shadeTexture;

// Where on the target each point is, in clip space, for the sky's picture.
struct Corner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 seen;
}

struct Written
{
    float4 color : SV_Target0;
    float2 motion : SV_Target1;
}

// The sun's disc and its glow, `off` from its middle: the disc dims to its
// edge as the Sun's does (Eddington's limb), softened over a pixel at the
// edge itself, and the glow falls off from its middle.
float3 discAt(float off)
{
    const float pixel = max(fwidth(off), 1e-6);
    const float wide = max(sky.toSun.w, 1e-6);
    const float within = min(off / wide, 1.0);
    const float limb = 0.4 + 0.6 * sqrt(max(1.0 - within * within, 0.0));
    const float covers = sky.toSun.w > 0.0 ? saturate((wide - off) / pixel + 0.5) : 0.0;
    return sky.disc.rgb * (limb * covers);
}

float3 haloAt(float off)
{
    return sky.halo.rgb * exp(-off * sky.halo.w);
}

[shader("vertex")]
Corner vs(uint vertex : SV_VulkanVertexID)
{
    const float2 at = float2(float((vertex << 1) & 2), float(vertex & 2));
    Corner corner;
    corner.seen = float2(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0);
    corner.position = float4(corner.seen, 0.0, 1.0);
    return corner;
}

[shader("fragment")]
Written fs(Corner corner)
{
    Written written;
    // A point at the far end of depth is a direction: the view's inverse
    // takes it back to the way it looks.
    const float3 toward = normalize(mul(sky.toDirection, float4(corner.seen, 0.0, 1.0)).xyz);
    if (sky.environment.w < 0.5 && sky.ground.w < 0.5)
    {
        // A game's own view: the sky's light, flat.
        written.color = float4(sky.light.rgb * exposure[0].value.y, 1.0);
    }
    else if (sky.environment.w < 0.5)
    {
        // Without a picture, a clear day's: paler and brighter at
        // the horizon, deeper overhead, and the ground's light below it,
        // as the sky the models are lit by would look.
        const float grey = dot(sky.light.rgb, float3(0.2126, 0.7152, 0.0722));
        const float3 horizon = lerp(sky.light.rgb, float3(grey, grey, grey), 0.45) * 2.4;
        const float3 overhead = sky.light.rgb * 1.3;
        const float3 above = lerp(horizon, overhead, pow(saturate(toward.y), 0.5));
        const float3 below = lerp(horizon * 0.8, sky.ground.rgb, saturate(-toward.y * 8.0));
        written.color = float4((toward.y >= 0.0 ? above : below) * exposure[0].value.y, 1.0);
    }
    else
    {
        const float3 picture = environmentTexture.SampleLevel(environmentSampler, toward, 0.0).rgb;
        // The ground comes in over two degrees, as a clear sky's picture has it.
        const float3 land = lerp(float3(1.0), sky.ground.rgb, saturate(-toward.y / 0.035));
        written.color = float4(picture * sky.light.rgb * land * exposure[0].value.y, 1.0);
    }
    if (sky.stars.x > 0.0)
    {
        written.color.rgb +=
            starlight(sky.stars.x, sky.stars.y, sky.stars.z, sky.stars.w, toward) * exposure[0].value.y;
    }
    // The chord between the way seen and the sun's, near enough the angle where
    // either is bright, and ever longer all the way round.
    const float off = length(toward - sky.toSun.xyz);
    const bool sunned = sky.disc.w > 0.5;
    float3 disc = sunned ? discAt(off) * exposure[0].value.y : float3(0.0);
    if (sunned)
    {
        written.color.rgb += haloAt(off) * exposure[0].value.y;
    }
    if (sky.clouds.cover.w > 0.5)
    {
        const float3 behind = written.color.rgb / max(exposure[0].value.y, 1e-12);
        float straight;
        const float3 through =
            throughClouds(sky.clouds, toward, sky.toSun.xyz, behind, cloudsWide(toward), straight);
        written.color.rgb = through * exposure[0].value.y;
        disc *= straight;
    }
    // Past what the target holds until what lies before it has dimmed it: the
    // sun dazzles through a haze that lets a thousandth of it by.
    written.color.rgb += disc;
    if (sky.air.around.w > 0.5)
    {
        const float2 seen = corner.seen * float2(0.5, -0.5) + 0.5;
        const float shaded = airShaded(sky.air, shadeTexture, environmentSampler, seen, 1e7, 0.0);
        written.color.rgb = airOverSky(sky.air, toward, written.color.rgb, exposure[0].value.y, shaded);
    }
    written.color.rgb = bounded(written.color.rgb);
    const float4 now = mul(sky.unjittered, float4(toward, 0.0));
    const float4 before = mul(sky.previous, float4(toward, 0.0));
    written.motion =
        before.w > 0.0 && now.w > 0.0 ? (now.xy / now.w - before.xy / before.w) * float2(0.5, -0.5) : float2(1000.0);
    return written;
}
