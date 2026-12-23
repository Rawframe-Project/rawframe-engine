// The ways a place of a light volume is asked, in Slang: a square of them for
// the half above its box's horizon and one for the half below, each unfolded
// from half an octahedron, as rawframe/light_volume/seen.h has them in plain
// code, which the module's tests hold this to.

module ways;

public static const uint kWaysAcross = 6u;
public static const uint kWays = 72u;

// The way `toward` lies in.
public uint wayOf(float3 toward)
{
    const float all = max(abs(toward.x) + abs(toward.y) + abs(toward.z), 1e-12);
    const float2 on = float2(toward.x + toward.z, toward.x - toward.z) / all;
    const uint2 at = uint2(clamp((on + 1.0) * 0.5 * float(kWaysAcross), float2(0.0), float2(float(kWaysAcross) - 1.0)));
    return (toward.y < 0.0 ? kWays / 2u : 0u) + at.y * kWaysAcross + at.x;
}

// The direction in `way` that `from` says, sixteenths across the way's square
// in its low four bits and along it in the high.
public float3 withinWay(uint way, uint from)
{
    const float2 place = float2(float(way % kWaysAcross), float((way / kWaysAcross) % kWaysAcross));
    const float2 on = (place + (float2(float(from & 15u), float((from >> 4u) & 15u)) + 0.5) / 16.0) * 2.0 / float(kWaysAcross) - 1.0;
    const float x = (on.x + on.y) * 0.5;
    const float z = (on.x - on.y) * 0.5;
    const float y = 1.0 - abs(x) - abs(z);
    return normalize(float3(x, way < kWays / 2u ? y : -y, z));
}
