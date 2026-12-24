// The scene's contact shadows, in Slang:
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
// near plane, how many bodies there are, and whether a model in view casts
// nothing.
struct Contact
{
    float4x4 toPoint;
    float4x4 viewProjection;
    float4 toSun;
    float4 settings;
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

[shader("fragment")]
float shade(Bare bare) : SV_Target0
{
    const int2 at = int2(bare.position.xy);
    const float here = depth.Load(int3(at, 0));
    if (here <= 0.0)
    {
        return 1.0;
    }
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    const float2 middle = (float2(at) + 0.5) / size;
    const float4 seen = mul(contact.toPoint, float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, here, 1.0));
    const float3 place = seen.xyz / seen.w;
    const float passed = passedBodies(place);
    const float reach = contact.settings.x;
    if (reach <= 0.0)
    {
        return passed;
    }
    const float near = contact.settings.y;
    const float step = reach / float(kSteps);
    const float thickness = reach;
    // Interleaved gradient noise (Jimenez 2014).
    const float jitter = frac(52.9829189 * frac(dot(bare.position.xy, float2(0.06711056, 0.00583715))));
    for (int taken = 0; taken < kSteps; ++taken)
    {
        const float along = step * (float(taken) + 0.5 + jitter);
        const float3 on = seenAt(place + contact.toSun.xyz * along);
        if (on.z <= near || any(on.xy < float2(0.0)) || any(on.xy >= float2(1.0)))
        {
            return passed;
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
            if (contact.settings.w > 0.0 && surfaces.Load(met).w >= 2.0)
            {
                continue;
            }
            return passed * smoothstep(0.5, 1.0, along / reach);
        }
    }
    return passed;
}
