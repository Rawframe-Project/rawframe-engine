// The air between the eye and what it sees, in Slang, for every shader
// that draws something at a distance: how much of its light arrives, and
// the light the air adds on the way.
//
// Two layers, each thinning with height: a haze and a mist. The air
// scatters the sun's light, most of it on ahead, and the sky's and the
// ground's evenly, so its color follows theirs. The sky is seen through
// the same air, endlessly far, so a far land fades into just the color
// behind it.

// The air as a frame gives it (std140).
public struct Air
{
    // The light of the sky and the ground it scatters, evenly each way;
    // and one where there is any air.
    public float4 around;
    // The sun's light it scatters, over the ways it goes; and how much of
    // it goes on ahead, nought evenly each way to nearly one.
    public float4 sun;
    // The way to the sun; and how far from the eye the air begins.
    public float4 toSun;
    // The haze's and the mist's extinction at their height, each meter;
    // and one over the meters each thins to 1/e across, nought for one
    // that never does.
    public float4 layers;
    // Where the eye is above their height, in meters.
    public float4 eye;
}

// The power of e each layer's extinction is at, `above` its height. Below
// it a layer thickens no further than two powers, so a pit is not a wall.
float2 powers(Air air, float above)
{
    return min(-above * air.layers.zw, float2(2.0));
}

// How much of the light from `placed`, relative to the eye, arrives.
public float airPasses(Air air, float3 placed)
{
    // Across a layer the extinction runs as a power of e from one end to
    // the other: its mean is their difference over their powers', or,
    // nearly level, the mean of both.
    const float2 from = powers(air, air.eye.x);
    const float2 to = powers(air, air.eye.x + placed.y);
    const float2 here = exp(from);
    const float2 there = exp(to);
    const float2 rises = from - to;
    const bool2 level = abs(rises) < float2(1e-2);
    const float2 mean = select(level, 0.5 * (here + there), (here - there) / select(level, float2(1.0), rises));
    return exp(-dot(air.layers.xy, mean) * max(length(placed) - air.toSun.w, 0.0));
}

// How much of the light from endlessly far along `toward` arrives: none
// from below the level, or through a layer that never thins.
public float airPassesSky(Air air, float3 toward)
{
    const float2 here = air.layers.xy * exp(powers(air, air.eye.x));
    const float2 slant = max(toward.y, 0.0) * air.layers.zw;
    const float2 depths = min(here / max(slant, float2(1e-9)), float2(40.0));
    return exp(-(depths.x + depths.y));
}

// The light a depth of air seen along `toward` adds: the sky's and the
// ground's, and the sun's by Henyey and Greenstein's phase.
public float3 airLight(Air air, float3 toward)
{
    const float g = air.sun.w;
    const float bent = max(1.0 + g * g - 2.0 * g * dot(toward, air.toSun.xyz), 1e-4);
    return air.around.rgb + air.sun.rgb * ((1.0 - g * g) / (bent * sqrt(bent)));
}
