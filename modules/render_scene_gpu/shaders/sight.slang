// Which mirrors a view sees, or soon may, in Slang. One is seen where a pixel of
// the view shows its picture (mirroring.slang): it lies on the mirror's plane,
// faces as the mirror does and is smooth. A meadow as high as a river lies on
// its plane too. It soon may be seen where a pixel sees the plane within its
// surface or a little beside it, or what stands no more than a little over it: a
// bank's foot shows before the water at it does.
//
// Compute entry "look": each invocation a pixel of the view's depth.

import mirroring;

// The plane's normal, and how far the eye is before it; the surface's middle,
// and how far off the plane its material moves it; and half its two sides.
struct Surface
{
    float4 plane;
    float4 middle;
    float4 across;
    float4 along;
}

struct Looking
{
    // From the view's clip space to the World about the eye.
    float4x4 toPoint;
    // The view's size in pixels, and how many surfaces there are.
    float4 size;
    Surface surfaces[8];
}

[[vk::binding(0, 0)]] ConstantBuffer<Looking> looking;
[[vk::binding(1, 0)]] DepthTexture2D depth;
// A bit for each surface.
[[vk::binding(2, 0)]] RWStructuredBuffer<Atomic<uint>> seen;
// Each pixel's normal, and how rough it is.
[[vk::binding(3, 0)]] Texture2D surfaces;

// How much beside a surface, or over it, counts as about to be seen, `away`
// meters off: some twenty pixels of a picture 1080 high.
float beside(float away)
{
    return 0.25 + 0.02 * away;
}

bool sees(Surface surface, float4 at, bool open, float4 shown)
{
    const float3 toward = normalize(at.xyz);
    const float falls = -dot(surface.plane.xyz, toward);
    const float crossed = falls > 1e-5 ? surface.plane.w / falls : -1.0;
    float3 place = toward * crossed;
    if (!open)
    {
        const float3 there = at.xyz / at.w;
        const float away = length(there);
        const float over = dot(surface.plane.xyz, there) + surface.plane.w;
        // A hair more than the reflections' pass takes for on it, which works the
        // place out in a way of its own.
        const bool shows = unmarked(shown.w) < kRoughest &&
                           facesAlike(surface.plane.xyz, normalize(shown.xyz), surface.middle.w);
        if (shows && abs(over) <= 1.02 * offPlane(away, surface.middle.w))
        {
            return true;
        }
        if (over > beside(away) + surface.middle.w)
        {
            return false;
        }
        place = over > 0.0 ? there : place;
    }
    if (falls <= 1e-5)
    {
        return false;
    }
    const float3 from = place - surface.middle.xyz;
    const float most = beside(length(place));
    const float wide = length(surface.across.xyz);
    const float deep = length(surface.along.xyz);
    return abs(dot(from, surface.across.xyz)) <= wide * (wide + most) &&
           abs(dot(from, surface.along.xyz)) <= deep * (deep + most);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void look(uint3 id : SV_DispatchThreadID)
{
    if (float(id.x) >= looking.size.x || float(id.y) >= looking.size.y)
    {
        return;
    }
    const float there = depth.Load(int3(int2(id.xy), 0)).x;
    const float2 middle = (float2(id.xy) + 0.5) / looking.size.xy;
    const float4 at = mul(looking.toPoint, float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, there, 1.0));
    const float4 shown = surfaces.Load(int3(int2(id.xy), 0));
    const uint count = uint(looking.size.z);
    // Most pixels that see one are told of by a neighbor already.
    const uint before = seen[0].load();
    uint found = 0u;
    for (uint each = 0u; each < count; ++each)
    {
        const uint bit = 1u << each;
        if ((before & bit) == 0u && sees(looking.surfaces[each], at, there <= 0.0, shown))
        {
            found |= bit;
        }
    }
    if (found != 0u)
    {
        seen[0].or(found);
    }
}
