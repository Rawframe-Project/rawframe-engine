// What of the sun's light reaches each point past what no cascade holds, in
// Slang: the scene's contact shadows, and the far land's.
//
// The far land's: a point lower than the land's shadow reaches at its place
// (`land.slang`) is shaded, whatever stands there, softer the farther off
// what casts it is.
//
// The contact shadows:
// from each point the prepass left, sixteen steps toward the sun over the
// camera's length, each seen from the eye. Where one passes behind what
// the prepass left there by less than the length (what stands there is
// taken to be at least as thick), something stands between the point and
// the sun, and the point is shaded from it, less so the farther along the
// meeting is. The first step is jittered per pixel, which the temporal
// pass averages away. And the shadows of the bodies of lit particles, steam
// and smoke: what of the sun's light the ones between it and the point leave.

import screen;

// The jittered view's inverse, from clip space to the eye-relative World;
// the view; the direction toward the sun; the length (nought for none), the
// near plane, how many bodies there are, and one where the land's shadow is;
// where the eye is on the land's map, in texels, the texels a meter, and its
// height over the map's base; and how wide the sun is, twice the tangent of
// half its angle, the meters between two texels, and whether a model in view
// casts nothing.
struct Contact
{
    float4x4 toPoint;
    float4x4 viewProjection;
    float4 toSun;
    float4 settings;
    float4 eye;
    float4 land;
    // How far off half a line of the picture lies a meter ahead, and how much of
    // the sun's disc is over the horizon.
    float4 far;
}

[[vk::binding(0, 0)]] DepthTexture2D depth;
// A body's shadow: its map's corner, relative to the eye, on the side of the
// sun; its two edges; the way from there to the body's farthest part; and its
// first cell and its cells a side.
struct Body
{
    float4 corner;
    float4 edgeX;
    float4 edgeY;
    float4 away;
    uint4 cells;
}

[[vk::binding(1, 0)]] ConstantBuffer<Contact> contact;
[[vk::binding(2, 0)]] StructuredBuffer<Body> bodies;
// The optical depth at each, and that times how far along the body's way it
// stands on the mean (halves).
[[vk::binding(3, 0)]] StructuredBuffer<uint> cells;
// The prepass's surfaces where a model in view casts nothing: a pixel's
// roughness is two or more where one of its samples shows it.
[[vk::binding(4, 0)]] Texture2D surfaces;

// The least of the sun's light a body leaves, however deep: what it scatters
// on, as its own particles have it (particles_gpu's particle.slang).
static const float kLeast = 0.2;

// How much of the sun's light the bodies before `place` leave it.
float passedBodies(float3 place)
{
    float passed = 1.0;
    const uint count = uint(contact.settings.z);
    for (uint index = 0u; index < count; ++index)
    {
        const Body body = bodies[index];
        const float3 from = place - body.corner.xyz;
        const float2 across = float2(dot(from, body.edgeX.xyz) / dot(body.edgeX.xyz, body.edgeX.xyz),
                                     dot(from, body.edgeY.xyz) / dot(body.edgeY.xyz, body.edgeY.xyz));
        const float along = dot(from, body.away.xyz) / max(dot(body.away.xyz, body.away.xyz), 1e-6);
        if (along <= 0.0 || any(across <= float2(0.0)) || any(across >= float2(1.0)))
        {
            continue;
        }
        const int side = int(body.cells.y);
        const float2 at = clamp(across * float(side) - 0.5, float2(0.0), float2(float(side) - 1.001));
        const int2 cell = int2(at);
        const float2 between = at - float2(cell);
        float2 value = float2(0.0);
        for (int corner = 0; corner < 4; ++corner)
        {
            const int2 which = int2(corner & 1, corner >> 1);
            const float2 share = lerp(1.0 - between, between, float2(which));
            const int2 there = cell + which;
            value += share.x * share.y * unpackHalf2x16ToFloat(cells[body.cells.x + uint(there.y * side + there.x)]);
        }
        // All of it behind the body; within it, what is before.
        const float mean = value.y / max(value.x, 1e-4);
        const float before = value.x * clamp(along / max(mean, 1e-3), 0.0, 1.0);
        passed *= lerp(kLeast, 1.0, exp(-before));
    }
    return passed;
}
// The land's map, and the land's heights in it.
[[vk::binding(5, 0)]] Texture2D<float4> reaches;
[[vk::binding(6, 0)]] Texture2D<float4> heights;

static const int kSteps = 16;

// Where a place is on the target, rows top first, and how far ahead.
float3 seenAt(float3 place)
{
    const float4 clip = mul(contact.viewProjection, float4(place, 1.0));
    return float3(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5, clip.w);
}

// The pass reads only where its fragment is, so its vertex half passes
// nothing on.
[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

// What the far land leaves of the sun at `place`, and what the horizon does as
// the sun's disc goes under it.
float pastLand(float3 place)
{
    uint width;
    uint height;
    reaches.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    const float2 at = contact.eye.xy + place.xz * contact.eye.z;
    if (any(at < float2(0.0)) || any(at > float2(size - 1)))
    {
        return contact.far.y;
    }
    const int2 low = int2(floor(at));
    const float2 within = at - float2(low);
    float shares[4];
    float2 held[4];
    float ground = 0.0;
    float on = 0.0;
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        const int2 aside = int2(int(corner & 1u), int(corner >> 1));
        const int2 there = min(low + aside, size - 1);
        const float2 share = lerp(1.0 - within, within, float2(aside));
        shares[corner] = share.x * share.y;
        held[corner] = reaches.Load(int3(there, 0)).rg;
        const float stands = heights.Load(int3(there, 0)).r;
        if (stands > -0.5e9)
        {
            ground += shares[corner] * stands;
            on += shares[corner];
        }
    }
    // Far ground is drawn in fewer triangles, higher or lower than it is by as
    // much as half a line of the picture. There it is the ground all the same,
    // and its shadow is the ground's own, whichever level is drawn.
    float here = contact.eye.w + place.y;
    const float off = contact.far.x * length(place) + 0.05 * contact.land.y;
    if (on > 0.999 && abs(here - ground) <= off)
    {
        here = ground;
    }
    float2 shadow = float2(0.0);
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        // Nothing casts there: as if it reached just this high.
        shadow += shares[corner] * (held[corner].r < -0.5e9 ? float2(here, 0.0) : held[corner]);
    }
    // All of the sun is seen from the shadow's height on, and less of it
    // below, over the sun's width as far off as what hides it; and never
    // over less than what the map's texels leave open.
    const float soft = shadow.y * contact.land.x + 0.05 * contact.land.y;
    return contact.far.y * saturate(1.0 + (here - shadow.x) / soft);
}

// What stands close by leaves of it.
float pastContact(float3 place, float2 pixel, float2 size)
{
    const float reach = contact.settings.x;
    const float near = contact.settings.y;
    const float step = reach / float(kSteps);
    const float thickness = reach;
    // Interleaved gradient noise (Jimenez 2014).
    const float jitter = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    for (int taken = 0; taken < kSteps; ++taken)
    {
        const float along = step * (float(taken) + 0.5 + jitter);
        const float3 on = seenAt(place + contact.toSun.xyz * along);
        if (on.z <= near || any(on.xy < float2(0.0)) || any(on.xy >= float2(1.0)))
        {
            return 1.0;
        }
        const int3 met = int3(int2(on.xy * size), 0);
        const float there = depth.Load(met);
        if (there <= 0.0)
        {
            continue;
        }
        const float behind = on.z - near / there;
        if (behind > 0.002 * on.z && behind < thickness)
        {
            if (contact.land.z > 0.0 && surfaces.Load(met).w >= 2.0)
            {
                continue;
            }
            return smoothstep(0.5, 1.0, along / reach);
        }
    }
    return 1.0;
}

// What reaches the side the eye sees; and what a thin wall lit from behind
// takes, which is not hidden by what stands close by, itself the first of it.
[shader("fragment")]
float2 shade(Bare bare) : SV_Target0
{
    const int2 at = int2(bare.position.xy);
    const float here = depth.Load(int3(at, 0));
    if (here <= 0.0)
    {
        return float2(1.0);
    }
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    const float2 middle = (float2(at) + 0.5) / size;
    const float4 seen = mul(contact.toPoint, float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, here, 1.0));
    const float3 place = seen.xyz / seen.w;
    float left = 1.0;
    if (contact.settings.w > 0.5)
    {
        left = pastLand(place);
    }
    if (left > 0.0)
    {
        left *= passedBodies(place);
    }
    const float beyond = left;
    if (contact.settings.x > 0.0 && left > 0.0)
    {
        left *= pastContact(place, bare.position.xy, size);
    }
    return float2(left, beyond);
}
