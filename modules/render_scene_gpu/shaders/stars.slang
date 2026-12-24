// The stars of the sky, in Slang: one in each cell of a grid on a cube round
// the eye, in a place, a brightness and a color of its own, that no picture
// has to hold. Few are bright and many are faint, as the real ones: of so
// many, the one at each rank is dimmer by that rank to the power 0.8. A star
// is a point smaller than a pixel, so it is drawn as wide as one and as
// much dimmer, and neither shimmers nor changes with the target's size.

module stars;

import lighting;

// How far a star's light spreads where a pixel is finer, in radians.
static const float kStarWide = 0.0005;

// Three numbers of nought to one for a cell of the cube's grid.
float3 drawnFor(uint3 cell)
{
    uint3 mixed = cell * uint3(1597334677u, 3812015801u, 2798796415u);
    uint3 once = (mixed.x ^ mixed.y ^ mixed.z) * uint3(1597334677u, 3812015801u, 2798796415u);
    once ^= once >> 15;
    once *= uint3(2246822519u, 3266489917u, 668265263u);
    once ^= once >> 13;
    return float3(once & 0xFFFFFFu) / 16777215.0;
}

// The stars' light along `toward`: `luminance` is the brightest's, `side`
// the cells along a face's edge, `twinkle` how much they flicker, and
// `seconds` the time, which may start over every 1,024.
public float3 starlight(float luminance, float side, float twinkle, float seconds, float3 toward)
{
    // How far apart two pixels look.
    const float pixel = max(length(ddx(toward)), length(ddy(toward)));
    const float3 size = abs(toward);
    const uint axis = size.x >= size.y && size.x >= size.z ? 0u : (size.y >= size.z ? 1u : 2u);
    const float along = axis == 0u ? toward.x : (axis == 1u ? toward.y : toward.z);
    const float2 across = axis == 0u ? toward.yz : (axis == 1u ? toward.zx : toward.xy);
    const float2 on = across / abs(along);
    const float2 cell = min(floor((on * 0.5 + 0.5) * side), float2(side - 1.0));
    const uint3 named = uint3(uint2(cell), axis * 2u + (along < 0.0 ? 1u : 0u));
    const float3 place = drawnFor(named);
    const float2 there = (cell + 0.15 + 0.7 * place.xy) / side * 2.0 - 1.0;
    // A face's corners see more cells than its middle does, so some there
    // are empty.
    const float farther = 1.0 + dot(there, there);
    if (place.z * farther * sqrt(farther) > 1.0)
    {
        return float3(0.0);
    }
    const float turned = along < 0.0 ? -1.0 : 1.0;
    const float3 star = normalize(axis == 0u ? float3(turned, there)
                                             : (axis == 1u ? float3(there.y, turned, there.x) : float3(there, turned)));
    const float3 own = drawnFor(named + uint3(0u, 0u, 8u));
    const float bright = pow(1.0 + own.x * kPi * side * side, -0.8);
    const float wide = max(kStarWide, 0.6 * pixel);
    const float3 off = toward - star;
    const float shape = exp(-0.5 * dot(off, off) / (wide * wide)) * (kStarWide * kStarWide) / (wide * wide);
    // From blue-white to orange, each as bright.
    const float3 tint = lerp(float3(0.80, 1.00, 1.52), float3(1.45, 0.92, 0.50), own.y * own.y);
    // More of the air is before a star near the horizon.
    const float beat = floor(lerp(250.0, 1300.0, own.z)) * (2.0 * kPi / 1024.0);
    const float flicker = 1.0 + twinkle * (1.0 - 0.7 * saturate(toward.y)) * sin(seconds * beat + own.x * 400.0);
    return luminance * bright * shape * tint * max(flicker, 0.0);
}
