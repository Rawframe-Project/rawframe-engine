// The faces of a cube as Vulkan addresses them, in Slang, for the passes
// that draw into one.

module cube;

// The direction through the point `uv` of a face, from its top left to its
// bottom right: +X, -X, +Y, -Y, +Z, -Z; not of unit length.
public float3 towardFace(uint side, float2 uv)
{
    const float s = uv.x * 2.0 - 1.0;
    const float t = uv.y * 2.0 - 1.0;
    if (side == 0u)
    {
        return float3(1.0, -t, -s);
    }
    if (side == 1u)
    {
        return float3(-1.0, -t, s);
    }
    if (side == 2u)
    {
        return float3(s, 1.0, t);
    }
    if (side == 3u)
    {
        return float3(s, -1.0, -t);
    }
    if (side == 4u)
    {
        return float3(s, -t, 1.0);
    }
    return float3(-s, -t, -1.0);
}
