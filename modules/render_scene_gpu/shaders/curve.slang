// How a picture's light becomes colors, in Slang: the camera's grade (white
// balance, ASC CDL, saturation, contrast about middle grey, then its grading
// table), then its tonemapper (the closed set: AgX with the light's own color
// given back, the default; AgX; Khronos PBR Neutral; ACES; linear), each
// keeping middle grey where AgX puts it. AgX as Troy Sobotka made it, in
// Blender's Rec.2020 formulation as Filament and three.js write it:
// Blender's inset, Filament's outset, Benjamin Wrensch's curve, and the
// 2.4 power Blender's formation is encoded in.
//
// The table and the tonemapper are worked out once into a volume of colors
// (`colors.slang`), which the picture's pass reads (`tonemap.slang`). The grade
// before them is worked out at each pixel: one that cuts the shadows off has a
// corner near black, which a volume would round by as much as eight steps of 255.

module curve;

import light;

// The grade: the white balance's rows; the slope, with the saturation;
// the offset, with the contrast; the power, with whether to grade at all.
// Then the tonemapper's number, and what it scales light by first.
public struct Grade
{
    public float4 balance[3];
    public float4 slope;
    public float4 offset;
    public float4 power;
    public float4 tonemapper;
    // The bloom's share, one over its chain's levels, and one where it is
    // added to the light and not mixed with it.
    public float4 bloom;
    // One where the picture is dithered; one where its colors are
    // looked up in the grading table; one where it is graded only,
    // its light written for the post processes before the tonemapper; one
    // where table and tonemapper are read from the volume of colors.
    public float4 display;
    // One where each place is lifted or lowered by the local exposure.
    public float4 local;
}

float3 contrast(float3 x)
{
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

// The ACEScct curve (S-2016-001) and its inverse: linear light to the
// encoding a grading table is laid out along, and back.
float3 acescct(float3 light)
{
    return lerp(10.5402377416545 * light + 0.0729055341958355,
                (log2(max(light, float3(1e-10))) + 9.72) / 17.52,
                step(float3(0.0078125), light));
}

float3 linearOf(float3 encoded)
{
    return lerp((encoded - 0.0729055341958355) / 10.5402377416545,
                exp2(encoded * 17.52 - 9.72),
                step(float3(0.155251141552511), encoded));
}

// The light looked up in the grading table, its texels' middles at the
// encoding's nought and one.
float3 tabled(float3 light, Texture3D table, SamplerState blended)
{
    uint width;
    uint height;
    uint depth;
    table.GetDimensions(width, height, depth);
    const float3 side = float3(float(width), float(height), float(depth));
    const float3 at = clamp(acescct(light), 0.0, 1.0) * (side - 1.0) / side + 0.5 / side;
    return linearOf(table.SampleLevel(blended, at, 0.0).rgb);
}

float3 graded(float3 color, Grade grade)
{
    if (grade.power.w < 0.5)
    {
        return color;
    }
    color = float3(dot(grade.balance[0].xyz, color), dot(grade.balance[1].xyz, color), dot(grade.balance[2].xyz, color));
    // A power that changes nothing is not worked out: each is a sixth of a
    // millisecond at 1080p on a small card.
    color = max(color * grade.slope.xyz + grade.offset.xyz, float3(0.0));
    if (any(grade.power.xyz != float3(1.0)))
    {
        color = pow(color, grade.power.xyz);
    }
    const float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = max(float3(luma) + (color - float3(luma)) * grade.slope.w, float3(0.0));
    if (grade.offset.w != 1.0)
    {
        color = 0.18 * pow(color / 0.18, float3(grade.offset.w));
    }
    return color;
}

// Khronos PBR Neutral, as Khronos specifies it.
float3 neutral(float3 color)
{
    const float start = 0.8 - 0.04;
    const float desaturation = 0.15;
    const float least = min(color.r, min(color.g, color.b));
    const float offset = least < 0.08 ? least - 6.25 * least * least : 0.04;
    color -= offset;
    const float peak = max(color.r, max(color.g, color.b));
    if (peak < start)
    {
        return color;
    }
    const float room = 1.0 - start;
    const float newPeak = 1.0 - room * room / (peak + room - start);
    color *= newPeak / peak;
    const float grey = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return lerp(color, float3(newPeak), grey);
}

// ACES's reference and output transforms for an sRGB display, as Stephen
// Hill fitted them: into its working space with the transform's own
// desaturation, along the curve, and out again.
float3 filmic(float3 light)
{
    const float3 worked = float3(dot(float3(0.59719, 0.35458, 0.04823), light),
                                 dot(float3(0.07600, 0.90834, 0.01566), light),
                                 dot(float3(0.02840, 0.13383, 0.83777), light));
    const float3 curved =
        (worked * (worked + 0.0245786) - 0.000090537) / (worked * (0.983729 * worked + 0.4329510) + 0.238081);
    return float3(dot(float3(1.60475, -0.53108, -0.07367), curved),
                  dot(float3(-0.10208, 1.10813, -0.00605), curved),
                  dot(float3(-0.00327, -0.07276, 1.07602), curved));
}

// AgX, as Blender forms it, and its picture steeper through middle grey by the
// share `steep`: what is under grey down by as much as it lies under it, what is
// over it up likewise, so grey, black and white stay where they are and what is
// next to black is not lost in it. 0.4967 is where middle grey stands.
float3 agx(float3 light, float steep)
{
    // AgX's matrices, written a column to a row, as GLSL writes them, so a
    // vector multiplies them from the left: Rec.709 into Rec.2020 and back
    // (ITU-R BT.2087's), Blender's inset, and Filament's outset.
    const float3x3 toWide = float3x3(0.6274038959, 0.0690972894, 0.0163914389, 0.3292830384, 0.9195403951,
                                     0.0880133079, 0.0433130657, 0.0113623156, 0.8955952532);
    const float3x3 fromWide = float3x3(1.6604910021, -0.1245504745, -0.0181507634, -0.5876411388, 1.1328998971,
                                       -0.100578898, -0.0728498633, -0.0083494226, 1.1187296614);
    const float3x3 inset = float3x3(0.856627153315983, 0.137318972929847, 0.11189821299995, 0.0951212405381588,
                                    0.761241990602591, 0.0767994186031903, 0.0482516061458583, 0.101439036467562,
                                    0.811302368396859);
    const float3x3 outset = float3x3(1.1271005818144368, -0.1413297634984383, -0.14132976349843826,
                                     -0.11060664309660323, 1.157823702216272, -0.11060664309660294,
                                     -0.016493938717834573, -0.016493938717834257, 1.2519364065950405);
    const float lowest = -12.47393;
    const float highest = 4.026069;
    float3 color = max(mul(mul(light, toWide), inset), float3(1e-10));
    color = (clamp(log2(color), lowest, highest) - lowest) / (highest - lowest);
    color = clamp(contrast(color), 0.0, 1.0);
    const float grey = 0.4967;
    color = select(color < grey, color * (1.0 - steep * (1.0 - color / grey)),
                   1.0 - (1.0 - color) * (1.0 - steep * (1.0 - (1.0 - color) / (1.0 - grey))));
    color = mul(color, outset);
    return mul(pow(max(color, float3(0.0)), float3(2.4)), fromWide);
}

// Oklab (Ottosson 2020) of linear Rec. 709 light, and back: the lightness, and
// the color beside it, whose way round is the hue and whose length the chroma.
float3 oklab(float3 light)
{
    const float3 cones = pow(max(float3(dot(float3(0.4122214708, 0.5363325363, 0.0514459929), light),
                                        dot(float3(0.2119034982, 0.6806995451, 0.1073969566), light),
                                        dot(float3(0.0883024619, 0.2817188376, 0.6299787005), light)),
                                 0.0),
                             1.0 / 3.0);
    return float3(dot(float3(0.2104542553, 0.7936177850, -0.0040720468), cones),
                  dot(float3(1.9779984951, -2.4285922050, 0.4505937099), cones),
                  dot(float3(0.0259040371, 0.7827717662, -0.8086757660), cones));
}

float3 fromOklab(float3 lab)
{
    const float3 cones = float3(lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z,
                                lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z,
                                lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z);
    const float3 light = cones * cones * cones;
    return float3(dot(float3(4.0767416621, -3.3077115913, 0.2309699292), light),
                  dot(float3(-1.2684380046, 2.6097574011, -0.3413193965), light),
                  dot(float3(-0.0041960863, -0.7034186147, 1.7076147010), light));
}

// How much steeper than AgX the default is: by itself AgX leaves shadows gray,
// as if a veil lay over the picture.
static const float kSteeper = 0.3;

// AgX takes color from all that is light: of a low sun as light as white paper
// it leaves half. So its lightness, and four fifths of the way back to the
// light's own hue and chroma, the less the nearer to white. `plain` is what
// AgX gives, a color the screen has: from there on toward the other as far as
// the screen goes, and softly, or a brightening lamp would show where that ends.
float3 natural(float3 light, float3 plain)
{
    const float3 weights = float3(0.2126, 0.7152, 0.0722);
    const float3 seen = oklab(plain);
    const float3 own = oklab(light * (dot(plain, weights) / max(dot(light, weights), 1e-9)));
    const float back = 0.8 * (1.0 - smoothstep(0.7, 1.0, seen.x));
    const float2 color = lerp(seen.yz, own.yz * (seen.x / max(own.x, 1e-6)), back);
    const float3 further = fromOklab(float3(seen.x, color)) - plain;
    const float3 room = (lerp(plain, 1.0 - plain, step(0.0, further)) + 0.004) / max(abs(further), 1e-6);
    const float reach = min(min(room.x, min(room.y, room.z)), 1e3);
    const float reach2 = reach * reach;
    return plain + further * (reach / sqrt(sqrt(1.0 + reach2 * reach2)));
}

// The sRGB encoding of linear light, and back.
public float3 encoded(float3 light)
{
    return lerp(light * 12.92, 1.055 * pow(light, float3(1.0 / 2.4)) - 0.055, step(float3(0.0031308), light));
}

public float3 decoded(float3 encoding)
{
    return lerp(encoding / 12.92, pow((encoding + 0.055) / 1.055, float3(2.4)), step(float3(0.04045), encoding));
}

// What the camera's grade makes of `seen`, in linear light. It can raise light
// without end.
public float3 gradedLight(float3 seen, Grade grade)
{
    return bounded(graded(seen, grade));
}

// What its grading table then makes of `light`, where it has one.
public float3 tabledLight(float3 light, Grade grade, Texture3D table, SamplerState blended)
{
    return grade.display.y > 0.5 ? bounded(tabled(light, table, blended)) : light;
}

// What the camera's tonemapper makes of `light` for a screen, in linear light.
public float3 mapped(float3 light, Grade grade)
{
    const float3 scaled = light * grade.tonemapper.y;
    if (grade.tonemapper.x > 2.5)
    {
        return filmic(max(scaled, float3(0.0)));
    }
    if (grade.tonemapper.x > 1.5)
    {
        return scaled;
    }
    if (grade.tonemapper.x > 0.5)
    {
        return neutral(max(scaled, float3(0.0)));
    }
    if (grade.tonemapper.x > -0.5)
    {
        return agx(scaled, 0.0);
    }
    return natural(max(scaled, float3(0.0)), clamp(agx(scaled, kSteeper), 0.0, 1.0));
}

// The volume of colors: a texel for each light whose channels are `lightAt` of
// its place along x, y and z, holding what is shown of it as sRGB encodes it.
// The places lie evenly in the logarithm of the light, but for the least of it,
// and reach to as many times white as a lamp is seen.
public static const uint kColors = 48u;
static const float kLeast = 0.005;
static const float kMost = 256.0;
static const float kFirst = -7.643856;
static const float kSpan = 15.643884;

public float3 lightAt(uint3 place)
{
    return max(exp2(float3(place) / float(kColors - 1u) * kSpan + kFirst) - kLeast, float3(0.0));
}

// What the volume holds of `light`, sRGB encoded. Between its texels it is read
// by the four of the tetrahedron the light lies in, and not by the eight of its
// cell: grey lies on an edge that all tetrahedra share, so it stays grey.
public float3 colorOf(Texture3D colors, float3 light)
{
    // Past the volume's end a light goes down as a whole, and keeps its color.
    const float3 held = max(light, float3(0.0)) / max(1.0, max(light.r, max(light.g, light.b)) / kMost);
    const float3 place = clamp((log2(held + kLeast) - kFirst) / kSpan, 0.0, 1.0) * float(kColors - 1u);
    const int3 cell = min(int3(place), int3(int(kColors) - 2));
    const float3 within = place - float3(cell);
    const bool redOverGreen = within.r >= within.g;
    const bool greenOverBlue = within.g >= within.b;
    const bool redOverBlue = within.r >= within.b;
    // From the cell's first corner along its farthest axis, then the next, then the last.
    const int3 first = redOverGreen && redOverBlue ? int3(1, 0, 0) : (!redOverGreen && greenOverBlue ? int3(0, 1, 0) : int3(0, 0, 1));
    const int3 last = !redOverGreen && !redOverBlue ? int3(1, 0, 0) : (redOverGreen && !greenOverBlue ? int3(0, 1, 0) : int3(0, 0, 1));
    const float most = max(within.r, max(within.g, within.b));
    const float least = min(within.r, min(within.g, within.b));
    const float middle = within.r + within.g + within.b - most - least;
    return colors.Load(int4(cell, 0)).rgb * (1.0 - most) + colors.Load(int4(cell + first, 0)).rgb * (most - middle) +
           colors.Load(int4(cell + int3(1) - last, 0)).rgb * (middle - least) + colors.Load(int4(cell + int3(1), 0)).rgb * least;
}
