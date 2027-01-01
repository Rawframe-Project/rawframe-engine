// Whether the sun reaches a place nothing is drawn at, in Slang: air, or the eye.

module sun_reach;

import land_shadow;

// The sun's shadow maps, as the models' pass has them (scene.slang): its cascades,
// each one's far end, how they are laid out and the eye's forward; then where the eye
// is on the land's map, and the sun's width with the meters between two texels of it,
// nought for no map (contact.slang).
public struct SunMaps
{
    public float4x4 cascades[4];
    public float4 cascadeFar;
    public float4 shadow;
    public float4 forward;
    public float4 eye;
    public float4 land;
}

// How much of the sun reaches `placed`, relative to the eye.
public float sunAt(
    SunMaps sun, DepthTexture2D map, SamplerComparisonState compared, Texture2D<float4> reaches, float3 placed)
{
    float lit = 1.0;
    if (sun.land.y > 0.0)
    {
        lit = leftByLand(reaches, sun.eye.xy + placed.xz * sun.eye.z, sun.eye.w + placed.y, sun.land.xy);
    }
    const int count = int(sun.shadow.x);
    const float ahead = dot(placed, sun.forward.xyz);
    if (count == 0 || ahead > sun.shadow.y || lit <= 0.0)
    {
        return lit;
    }
    int at = 0;
    while (at < count - 1 && ahead > sun.cascadeFar[at])
    {
        at += 1;
    }
    const float4 clip = mul(sun.cascades[at], float4(placed, 1.0));
    const float halfTexel = 0.5 / sun.shadow.z;
    const float2 inSquare =
        clamp(float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5), float2(halfTexel), float2(1.0 - halfTexel));
    const float2 inMap = (inSquare + float2(float(at % 2), float(at / 2))) * 0.5;
    const float fade = clamp((sun.shadow.y - ahead) / (0.1 * sun.shadow.y), 0.0, 1.0);
    return lit * lerp(1.0, map.SampleCmpLevelZero(compared, inMap, clip.z), fade);
}
