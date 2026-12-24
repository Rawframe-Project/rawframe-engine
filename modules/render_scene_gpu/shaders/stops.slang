// How bright light is in stops over middle grey, in Slang, for the local
// exposure and the picture that asks it.

module stops;

// How many stops the exposed `light` lies over middle grey, by its luminance;
// what is all but black lies some fourteen under it.
public float stopsOf(float3 light)
{
    return log2(max(dot(light, float3(0.2126, 0.7152, 0.0722)), 1e-5) / 0.18);
}
