// What stands about the eye against the sky, in Slang: the edge a frame's block
// tells at 64 ways (render_scene/src/skyline.h), and the land under it. The
// renderer does the same in plain code for what comes in by a room's windows
// (`Outside` in windows.cpp).

module outside;

static const float kPi = 3.14159265;

// The two of the 64 ways, evenly round from +Z toward +X, that `way` lies
// between, and how far it is on from the first to the second.
public uint2 edgesBeside(float3 way, out float between)
{
    const float turn = atan2(way.x, way.z) * (32.0 / kPi);
    const float low = floor(turn);
    between = turn - low;
    const uint first = uint(int(low) + 64) % 64u;
    return uint2(first, (first + 1u) % 64u);
}

// How much of what lies along `way` is under an edge that rises so high over how
// far off it is, as a surface of `roughness` mirrors it.
public float underEdge(float rise, float3 way, float roughness)
{
    const float soft = 0.03 + roughness;
    return 1.0 - smoothstep(rise - soft, rise + soft, way.y / max(length(way.xz), 1e-4));
}

// How far what stands there faces the sun: half of it lies, and half is upright
// toward the eye.
public float facesSun(float3 way, float3 toSun)
{
    const float2 level = way.xz / max(length(way.xz), 1e-4);
    return 0.5 * (max(toSun.y, 0.0) + max(-dot(level, toSun.xz), 0.0));
}
