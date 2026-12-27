// What the far land leaves of the sun, in Slang: what every pass that shades by
// the land's map (render_scene_gpu's land.slang) asks of it.
//
// The map tells at each place how high the shadow of the land toward the sun
// reaches, in meters over the map's base, and how far off what casts it is.

module land_shadow;

// What is less than this is no land.
public static const float kSomeLand = -0.5e9;

// How high the land is at `at`, in the map's texels, in meters over its base; less
// than `kSomeLand` where a texel about it has none, and past the edge as high as
// at it.
public float landAt(Texture2D<float4> heights, float2 at)
{
    uint width;
    uint height;
    heights.GetDimensions(width, height);
    const int2 last = int2(int(width), int(height)) - 1;
    const int2 low = clamp(int2(floor(at)), int2(0), last);
    const int2 high = min(low + 1, last);
    const float2 within = saturate(at - float2(low));
    const float4 corners = float4(heights.Load(int3(low, 0)).r,
                                  heights.Load(int3(high.x, low.y, 0)).r,
                                  heights.Load(int3(low.x, high.y, 0)).r,
                                  heights.Load(int3(high, 0)).r);
    const float2 rows = lerp(corners.xz, corners.yw, within.x);
    return all(corners > float4(kSomeLand)) ? lerp(rows.x, rows.y, within.y) : 2.0 * kSomeLand;
}

// The share of the sun's light that the land leaves at `at`, in the map's
// texels, `here` meters over its base; `lens` is how wide the sun is, twice the
// tangent of half its angle, and the meters between two texels. All of it past
// the map's edge.
public float leftByLand(Texture2D<float4> reaches, float2 at, float here, float2 lens)
{
    uint width;
    uint height;
    reaches.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    if (any(at < float2(0.0)) || any(at > float2(size - 1)))
    {
        return 1.0;
    }
    const int2 low = int2(floor(at));
    const float2 within = at - float2(low);
    float2 shadow = float2(0.0);
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        const int2 aside = int2(int(corner & 1u), int(corner >> 1));
        const float2 share = lerp(1.0 - within, within, float2(aside));
        const float2 held = reaches.Load(int3(min(low + aside, size - 1), 0)).rg;
        // Nothing casts there: as if it reached just this high.
        shadow += share.x * share.y * (held.r < kSomeLand ? float2(here, 0.0) : held);
    }
    // All of the sun is seen from the shadow's height on, and less of it
    // below, over the sun's width as far off as what hides it; and never
    // over less than what the map's texels leave open.
    return saturate(1.0 + (here - shadow.x) / (shadow.y * lens.x + 0.05 * lens.y));
}
