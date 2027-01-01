// The camera's metering, in Slang: the
// frame's light counted into a histogram, then the exposure the device
// holds moved toward what it meters.

// The exposure's EV100, the factor it scales light by, and that factor over
// the one the frame just metered was drawn with (reexpose.slang).
struct Exposure
{
    float4 value;
}

// The bounds and rates: minimum, maximum, brighten, darken; and the
// fractions left out, the compensation, and the seconds since the frame
// before: low, high, compensation, elapsed; whether to go at once, and
// the middle's weight; and the metered EV100 up to which a compensation for
// the dark holds, that from which the plain one does, above it, the dark's,
// and one where neither is named and the picture is held to `heldTo`.
struct Meter
{
    float4 bounds;
    float4 fractions;
    float4 snap;
    float4 dusk;
}

[[vk::binding(0, 0)]] Texture2D scene;
[[vk::binding(1, 0)]] RWStructuredBuffer<Exposure> exposure;
[[vk::binding(2, 0)]] RWStructuredBuffer<Atomic<uint>> bins;
[[vk::binding(3, 0)]] ConstantBuffer<Meter> meter;

// Atomic, which WGSL asks of what is added to atomically.
groupshared Atomic<uint> counted[128];

static const float kLowest = -8.0;
static const float kSpan = 32.0;

// Every fourth texel each way of the frame's pre-exposed light, its
// luminance taken back to candela per square meter by the exposure it was
// drawn with, counted into 128 bins: the first for no light, the rest
// spanning log2 luminance from -8 to 24, the last also taking light the
// target could not hold. A texel counts more nearer the middle as the
// camera's metering is centered: up to sixteen times a corner's.
// Each workgroup counts its texels in shared bins, then adds them to the
// frame's.
[shader("compute")]
[numthreads(16, 16, 1)]
void histogram(uint3 invocation : SV_DispatchThreadID, uint index : SV_GroupIndex)
{
    if (index < 128u)
    {
        // An exchange, not a store: SPIRV-Cross crosses an atomic store
        // to shared memory into HLSL that does not compile.
        counted[index].exchange(0u);
    }
    GroupMemoryBarrierWithGroupSync();
    uint width;
    uint height;
    scene.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    const int2 texel = int2(invocation.xy) * 4;
    if (texel.x < size.x && texel.y < size.y)
    {
        const float3 color = scene.Load(int3(texel, 0)).rgb;
        const float luminance = dot(color, float3(0.2126, 0.7152, 0.0722)) / max(exposure[0].value.y, 1e-30);
        // Light past what the target holds, or not a number at all, is the
        // brightest there is. That is asked of what was loaded, before any
        // comparison: free math promises none's answer for such a value.
        uint bin = 127u;
        if (!any(isnan(color)) && !any(isinf(color)))
        {
            bin = 0u;
            if (luminance > 0.0)
            {
                bin = uint(clamp((log2(luminance) - kLowest) / kSpan * 127.0 + 1.0, 1.0, 127.0));
            }
        }
        const float outward = length((float2(texel) + 0.5) / float2(size) * 2.0 - 1.0) * 0.70710678;
        counted[bin].add(1u + uint(15.0 * meter.snap.y * (1.0 - smoothstep(0.0, 1.0, outward)) + 0.5));
    }
    GroupMemoryBarrierWithGroupSync();
    if (index < 128u)
    {
        const uint inGroup = counted[index].load();
        if (inGroup > 0u)
        {
            bins[index].add(inGroup);
        }
    }
}

// The stops over the meter's gray a picture metered at `metered` is held to, before what
// the game adds. The meter's gray is a tenth of white. A clear noon,
// 4,000 cd/m², is held a stop and a half over it, and the rest to less and less the darker
// it is, so that a dusk looks darker than the day and a night darker than that.
// By how bright people want to see a picture of a luminance (Krawczyk, Myszkowski and
// Seidel, 2005).
float heldTo(float metered)
{
    const float luminance = exp2(metered) * (12.5 / 100.0);
    const float key = 1.03 - 2.0 / (2.0 + log2(luminance + 1.0) * 0.30103);
    return 1.5 + log2(key / 0.673);
}

// The histogram's lit bins, less the darkest `low` and the brightest past
// `high` of their texels, averaged in log2 luminance into an EV100 (a
// sensor of ISO 100, K 12.5) less the compensation of that EV, kept within the
// bounds; the exposure the device holds moved toward it by at most the
// brightening or darkening rate times the seconds since the frame before,
// or set to it at once when the metering starts or the eye cuts away.
[shader("compute")]
[numthreads(1, 1, 1)]
void adapt()
{
    // A picture without any light is metered to nothing and stays as drawn.
    exposure[0].value.z = 1.0;
    float total = 0.0;
    for (uint bin = 1u; bin < 128u; ++bin)
    {
        total += float(bins[bin].load());
    }
    if (total == 0.0)
    {
        // One that was to go at once does so with the next picture that has light.
        exposure[0].value.w = meter.snap.x > 0.5 ? 0.0 : exposure[0].value.w;
        return;
    }
    const float low = meter.fractions.x * total;
    const float high = meter.fractions.y * total;
    float seen = 0.0;
    float sum = 0.0;
    float weight = 0.0;
    for (uint bin = 1u; bin < 128u; ++bin)
    {
        const float count = float(bins[bin].load());
        const float from = max(seen, low);
        const float to = min(seen + count, high);
        if (to > from)
        {
            sum += (to - from) * (kLowest + (float(bin) - 0.5) / 127.0 * kSpan);
            weight += to - from;
        }
        seen += count;
    }
    if (weight == 0.0)
    {
        return;
    }
    const float metered = sum / weight + log2(100.0 / 12.5);
    // One compensation where the two ends are out of order.
    const float lit = meter.dusk.y > meter.dusk.x ? saturate((metered - meter.dusk.x) / (meter.dusk.y - meter.dusk.x)) : 1.0;
    const float more = meter.dusk.w > 0.5 ? heldTo(metered) + meter.fractions.z : lerp(meter.dusk.z, meter.fractions.z, lit);
    const float target = clamp(metered - more, meter.bounds.x, meter.bounds.y);
    const float now = exposure[0].value.x;
    const float change = target - now;
    // The last is one once a picture with light was metered: until then nothing
    // is known to move from.
    const float moved = meter.snap.x > 0.5 || exposure[0].value.w < 0.5 ? change
                        : change < 0.0       ? max(change, -meter.bounds.z * meter.fractions.w)
                                           : min(change, meter.bounds.w * meter.fractions.w);
    const float ev = clamp(now + moved, meter.bounds.x, meter.bounds.y);
    exposure[0].value = float4(ev, 1.0 / (1.2 * exp2(ev)), exp2(now - ev), 1.0);
}
