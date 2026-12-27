// Written by tools/fit_split_sum.py: change that, not this.
//
// How much of the light from all around a surface gives the eye, in Slang: the
// integral over every way light may come of the lobe that lighting.slang gives a
// lamp, as two quotients fitted to it.

module split_sum;

static const float4 kWholeUpper = float4(0.02554, -0.06419, -0.00879, 0.83817);
static const float3 kWholeLower = float3(0.11109, -0.32218, 0.36095);
static const float3 kPartUpper = float3(1.00537, 1.68355, -0.99332);
static const float4 kPartLower = float4(1.22281, 12.69968, -49.70287, 113.50048);

// The scale on what a surface of `roughness` reflects head on, and what is added
// of what it reflects at a grazing angle, `nv` the cosine to the eye.
public float2 splitSum(float roughness, float nv)
{
    const float a = max(roughness * roughness, 1e-3);
    const float an = a * nv;
    // What is lost behind the facets of a surface that reflects all.
    const float lost = a * a * dot(kWholeUpper, float4(1.0, nv, a, an)) /
                       (a * an + dot(kWholeLower, float3(nv * nv, an, a * a)));
    // The part that Schlick's fifth power weighs.
    const float less = 1.0 - nv;
    const float square = less * less;
    const float part = square * square * less * dot(kPartUpper, float3(1.0, nv, a)) /
                       (1.0 + dot(kPartLower, float4(nv, a, an, an * nv)));
    // No more than the whole, as at the very edge the two curves would have it.
    const float whole = 1.0 - lost;
    const float weighed = min(part, whole);
    return float2(whole - weighed, weighed);
}
