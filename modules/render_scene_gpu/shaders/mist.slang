// What the air loses where the sun does not reach it, in Slang: mist in the
// shade of a hill, a wood or a wall is darker than mist in the sun beside it, and
// has the sky's color.
//
// The models' pass, the sky's and the water's lay the air over what they
// draw as if all of it stood in the sun. This fills a volume along the view,
// small across and with steps that grow with their distance: each cell asks once
// whether the sun reaches the air in it, by its shadow maps as far as they go and
// past them by the land's (`land_shadow.slang`), and is evened with what the frames
// before found there. It keeps how much of the picture's light the air in the shade
// up to there has put in, and whoever lays the air on takes the sun's part of that off
// (`airShaded`).

import air;
import land_shadow;

struct Mist
{
    // The view's inverse, from clip space to the eye-relative World; the sun's
    // cascades, each one's far end and texel, and how they are laid out, as the
    // models' pass has them (scene.slang).
    float4x4 toPoint;
    float4x4 cascades[4];
    float4 cascadeFar;
    float4 shadow;
    float4 forward;
    // Where the eye is on the land's map, and the sun's width with the meters
    // between two texels, nought for no map (contact.slang).
    float4 eye;
    float4 land;
    // The frame before's view and projection of this frame's places; where in
    // its cell each one is asked (across, down and along), and one where the
    // volume of the frame before holds.
    float4x4 before;
    float4 asked;
    Air air;
}

[[vk::binding(0, 0)]] ConstantBuffer<Mist> mist;
[[vk::binding(1, 0)]] DepthTexture2D shadowMap;
[[vk::binding(2, 0)]] SamplerComparisonState shadowSampler;
[[vk::binding(3, 0)]] Texture2D<float4> reaches;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] WTexture3D<float4> made;
[[vk::binding(5, 0)]] Texture3D<float4> before;
[[vk::binding(6, 0)]] SamplerState filtered;

// How much of a cell is the frame's own, the rest being the frames' before.
static const float kFresh = 0.1;

// How much of the sun reaches the air at `placed`, relative to the eye.
float sunAt(float3 placed)
{
    float lit = 1.0;
    if (mist.land.y > 0.0)
    {
        lit = leftByLand(reaches, mist.eye.xy + placed.xz * mist.eye.z, mist.eye.w + placed.y, mist.land.xy);
    }
    const int count = int(mist.shadow.x);
    const float ahead = dot(placed, mist.forward.xyz);
    if (count == 0 || ahead > mist.shadow.y || lit <= 0.0)
    {
        return lit;
    }
    int at = 0;
    while (at < count - 1 && ahead > mist.cascadeFar[at])
    {
        at += 1;
    }
    const float4 clip = mul(mist.cascades[at], float4(placed, 1.0));
    const float halfTexel = 0.5 / mist.shadow.z;
    const float2 inSquare =
        clamp(float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5), float2(halfTexel), float2(1.0 - halfTexel));
    const float2 inMap = (inSquare + float2(float(at % 2), float(at / 2))) * 0.5;
    const float fade = clamp((mist.shadow.y - ahead) / (0.1 * mist.shadow.y), 0.0, 1.0);
    return lit * lerp(1.0, shadowMap.SampleCmpLevelZero(shadowSampler, inMap, clip.z), fade);
}

// Whether `placed`, relative to the eye, is in a room, whose air neither the sun nor
// the sky lights.
bool inRoom(float3 placed)
{
    const uint rooms = uint(mist.air.eye.y);
    for (uint each = 0u; each < rooms; ++each)
    {
        const float4 ball = mist.air.balls[each];
        const float3 away = placed - ball.xyz;
        if (dot(away, away) < ball.w && all(abs(mist.air.rooms[each].eye.xyz + unturned(mist.air.rooms[each].turn, placed)) <
                                            mist.air.rooms[each].extent.xyz))
        {
            return true;
        }
    }
    return false;
}

// How much of the sun reaches the air at `placed`, which a room's does not take.
float reaching(float3 placed)
{
    return inRoom(placed) ? 1.0 : sunAt(placed);
}

// The way through `seen`, a place of the picture, as far as it goes for each meter
// ahead of the eye.
float3 wayThrough(float4x4 toPoint, float3 forward, float2 seen)
{
    const float4 place = mul(toPoint, float4(seen.x * 2.0 - 1.0, 1.0 - seen.y * 2.0, 0.5, 1.0));
    const float3 toward = place.xyz / place.w;
    return toward / max(dot(toward, forward), 1e-6);
}

// The way through the place `aside` of `cell`, a fraction across and down it.
float3 wayIn(int2 cell, float2 aside)
{
    return wayThrough(mist.toPoint, mist.forward.xyz, (float2(cell) + aside) / float2(kShadeCells.xy));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void gather(uint3 at : SV_DispatchThreadID)
{
    const int2 cell = int2(at.xy);
    if (any(cell >= kShadeCells.xy))
    {
        return;
    }
    const float3 way = wayIn(cell, float2(0.5));
    // This frame asks each column at one place of its own, and each of its steps as
    // far on, which the frames even out; neighbors ask at other ones.
    const float3 asked = wayIn(cell, mist.asked.xy);
    const float along = frac(mist.asked.z + frac(52.9829189 * frac(dot(float2(cell), float2(0.06711056, 0.00583715)))));
    // Where the column was seen the frame before: this much more each meter on.
    const float4 was = mul(mist.before, float4(way, 0.0));
    const float4 from = mul(mist.before, float4(0.0, 0.0, 0.0, 1.0));
    float shaded = 0.0;
    float arrives = 1.0;
    float begins = 0.0;
    for (int each = 0; each < kShadeCells.z; ++each)
    {
        const float ends = shadeAhead(float(each + 1));
        const float passes = airPasses(mist.air, way * ends);
        float sun = 1.0;
        // Nothing is asked of the first of the air and the last, which add next to
        // nothing that is seen.
        if (passes < 1.0 - kShadeUnseen && arrives > kShadeUnseen)
        {
            // At the cell's middle among the steps, which is before the one of the way:
            // read past it, a view that stands would take a little of the next each time.
            const float4 then = was * shadeAhead(float(each) + 0.5) + from;
            const float2 seen = float2(then.x, -then.y) / max(then.w, 1e-6) * 0.5 + 0.5;
            if (mist.asked.w > 0.0 && then.w > 0.0 && all(seen > float2(0.0)) && all(seen < float2(1.0)))
            {
                const float held = before.SampleLevel(filtered, float3(seen, shadeStep(then.w) / float(kShadeCells.z)), 0.0).g;
                sun = lerp(held, reaching(asked * lerp(begins, ends, along)), kFresh);
            }
            else
            {
                // Seen for the first time: four places at once.
                sun = 0.25 * (reaching(wayIn(cell, float2(0.25, 0.375)) * lerp(begins, ends, 0.125)) +
                              reaching(wayIn(cell, float2(0.75, 0.125)) * lerp(begins, ends, 0.375)) +
                              reaching(wayIn(cell, float2(0.375, 0.875)) * lerp(begins, ends, 0.625)) +
                              reaching(wayIn(cell, float2(0.875, 0.625)) * lerp(begins, ends, 0.875)));
            }
        }
        shaded += (arrives - passes) * (1.0 - sun);
        arrives = passes;
        begins = ends;
        made.Store(int3(cell, each), float4(shaded, sun, 0.0, 0.0));
    }
}
