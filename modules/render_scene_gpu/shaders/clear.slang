// A clear sky as the processor worked it out of the air (clear_sky.h), in
// Slang: one face of one level of its cube drawn by one triangle covering it,
// the level times eight plus the face being the draw's first instance. Level
// nought is the sky as it is seen, and each other the light as an ever rougher
// surface reflects it, as a picture's levels are.

import cube;
import screen;

// The dome's sides, `SkyDome::kAround` and `SkyDome::kUp`.
static const uint kAround = 32u;
static const uint kUp = 32u;
static const float kPi = 3.14159265;
// How far ahead a haze scatters, as `hazePhase` has it.
static const float kAhead = 0.64;
// How far under the horizon the ground's own light is all that is seen.
static const float kGroundComes = 0.035;

// The way to the sun, and the roughness from one level to the next; the sky's
// own light; the ground's; then the dome without what the haze scatters once,
// a row after the other from the horizon up, and that without its phase.
[[vk::binding(0, 0)]] StructuredBuffer<float4> dome;

struct Face
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] nointerpolation uint at;
}

[shader("vertex")]
Face vs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Screen screen = screenOf(vertex);
    Face face;
    face.position = screen.position;
    face.uv = screen.uv;
    face.at = instance;
    return face;
}

float hazePhase(float cosine)
{
    const float bent = max(1.0 + kAhead * kAhead - 2.0 * kAhead * cosine, 1e-4);
    return 3.0 / (8.0 * kPi) * (1.0 - kAhead * kAhead) * (1.0 + cosine * cosine) /
           ((2.0 + kAhead * kAhead) * bent * sqrt(bent));
}

// The light along a way of unit length, as `seenIn` has it.
float3 seen(float3 toward)
{
    const float ground = saturate(-toward.y / kGroundComes);
    if (ground >= 1.0)
    {
        return dome[2].rgb;
    }
    const float3 toSun = dome[0].xyz;
    const float level = length(toward.xz) * length(toSun.xz);
    const float turned = level > 1e-6 ? acos(clamp(dot(toward.xz, toSun.xz) / level, -1.0, 1.0)) : 0.0;
    const float down =
        clamp(sqrt(asin(saturate(toward.y)) / (0.5 * kPi)) * float(kUp) - 0.5, 0.0, float(kUp) - 1.001);
    const float across = clamp(turned / kPi * float(kAround) - 0.5, 0.0, float(kAround) - 1.001);
    const uint corner = uint(down) * kAround + uint(across) + 3u;
    const float2 far = float2(frac(across), frac(down));
    const float4 share =
        float4((1.0 - far.x) * (1.0 - far.y), far.x * (1.0 - far.y), (1.0 - far.x) * far.y, far.x * far.y);
    const uint beyond = corner + kAround * kUp;
    const float3 even = dome[corner].rgb * share.x + dome[corner + 1u].rgb * share.y +
                        dome[corner + kAround].rgb * share.z + dome[corner + kAround + 1u].rgb * share.w;
    const float3 haze = dome[beyond].rgb * share.x + dome[beyond + 1u].rgb * share.y +
                        dome[beyond + kAround].rgb * share.z + dome[beyond + kAround + 1u].rgb * share.w;
    return lerp(max(dome[1].rgb + even + haze * hazePhase(dot(toward, toSun)), 0.0), dome[2].rgb, ground);
}

[shader("fragment")]
float4 draw(Face face) : SV_Target0
{
    const float3 normal = normalize(towardFace(face.at % 8u, face.uv));
    const uint level = face.at / 8u;
    if (level == 0u)
    {
        return float4(seen(normal), 1.0);
    }
    // The light GGX reflects with the normal and the view along the texel's way,
    // weighted by its cosine, as a cooked picture's levels are filtered.
    const float roughness = float(level) * dome[0].w;
    const float alpha = roughness * roughness;
    const uint samples = level == 1u ? 32u : 64u;
    const float3 up = abs(normal.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    const float3 tangent = normalize(cross(up, normal));
    const float3 beside = cross(normal, tangent);
    float4 sum = float4(0.0);
    for (uint at = 0u; at < samples; ++at)
    {
        const float turn = 2.0 * kPi * (float(at) + 0.5) / float(samples);
        const float part = float(reversebits(at)) * 2.3283064e-10;
        const float cosine = sqrt((1.0 - part) / (1.0 + (alpha * alpha - 1.0) * part));
        const float sine = sqrt(max(1.0 - cosine * cosine, 0.0));
        const float3 middle = (tangent * cos(turn) + beside * sin(turn)) * sine + normal * cosine;
        const float3 light = 2.0 * cosine * middle - normal;
        const float facing = dot(normal, light);
        if (facing > 0.0)
        {
            sum += float4(seen(light), 1.0) * facing;
        }
    }
    return float4(sum.rgb / max(sum.w, 1e-6), 1.0);
}
