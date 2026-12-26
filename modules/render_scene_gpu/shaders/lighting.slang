// The scene's lighting model: a point's surface as
// the BRDF takes it, and what it reflects and lets through of the light
// arriving from one way. A module the scene imports, not a container of
// its own.

module lighting;

public static const float kPi = 3.14159265;

// Schlick's fifth power of one less a cosine. Two unit vectors that point
// the same way can round to a cosine a hair over one, and `pow` of the
// little below nought that is left is not a number; a product of it is
// nought, as it should be.
public float fifth(float cosine)
{
    const float less = 1.0 - cosine;
    const float square = less * less;
    return square * square * less;
}

// A point's surface as the BRDF takes it: the diffuse color (the base
// color less what metal takes), what it reflects head on (a dielectric's
// by its index of refraction and specular color, or a metal's base color)
// and at a grazing angle, and its roughness; the coat over it, its weight,
// nought for none, its roughness, and its normal; and its anisotropy,
// nought for none, and the directions across the surface its roughness
// stretches along and stays across.
public struct Surface
{
    public float3 diffuse;
    public float3 headOn;
    public float3 grazing;
    public float roughness;
    public float coat;
    public float coatRoughness;
    public float3 coatNormal;
    public float anisotropy;
    public float3 along;
    public float3 across;
    // What a transmitting model lets through, and the color it is
    // tinted as it passes, its base's and its volume's.
    public float transmission;
    public float3 tint;
    public float ior;
    // What a thin wall scatters through to its other side, as the diffuse
    // color is what it scatters back; read only where `scatters`.
    public bool scatters;
    public float3 beyond;
}

// A coat's index of refraction, OpenPBR's, and what it reflects head on.
static const float kCoatIndex = 1.6;
public static const float kCoatHeadOn = 0.0532544;

// What a surface that reflects `headOn` in air does where it lies in a coat:
// by the ratio of its index of refraction, which `headOn` tells, to the coat's
// (OpenPBR, and Filament's "Base layer modification").
public float3 inCoat(float3 headOn)
{
    const float3 root = sqrt(saturate(headOn));
    const float3 left = (1.0 + root) - kCoatIndex * (1.0 - root);
    const float3 whole = left / ((1.0 + root) + kCoatIndex * (1.0 - root));
    return whole * whole;
}

// GGX's distribution about `normal` at `roughness` times Smith's
// height-correlated visibility, times the cosine the light arrives at: a
// specular lobe before its Fresnel.
public float lobe(float3 normal, float3 toEye, float3 toward, float3 halfway, float roughness)
{
    const float nl = max(dot(normal, toward), 0.0);
    const float nv = max(dot(normal, toEye), 1e-4);
    const float nh = max(dot(normal, halfway), 0.0);
    const float alpha = max(roughness * roughness, 1e-3);
    const float alpha2 = alpha * alpha;
    const float spread = nh * nh * (alpha2 - 1.0) + 1.0;
    const float distribution = alpha2 / (kPi * spread * spread);
    const float visibility =
        0.5 / (nl * sqrt(nv * nv * (1.0 - alpha2) + alpha2) + nv * sqrt(nl * nl * (1.0 - alpha2) + alpha2));
    return distribution * visibility * nl;
}

// An anisotropic surface's GGX distribution times its height-correlated
// visibility, as KHR_materials_anisotropy states them: the roughness
// stretched along `surface.along` toward one by the anisotropy squared.
public float anisotropic(Surface surface, float3 toEye, float3 toward, float3 halfway, float nl, float nv, float nh)
{
    const float alpha = max(surface.roughness * surface.roughness, 1e-3);
    const float stretched = lerp(alpha, 1.0, surface.anisotropy * surface.anisotropy);
    const float both = stretched * alpha;
    const float3 spread = float3(alpha * dot(surface.along, halfway), stretched * dot(surface.across, halfway), both * nh);
    const float weight = both / dot(spread, spread);
    const float distribution = both * weight * weight / kPi;
    const float fromEye = nl * length(float3(stretched * dot(surface.along, toEye), alpha * dot(surface.across, toEye), nv));
    const float fromLight =
        nv * length(float3(stretched * dot(surface.along, toward), alpha * dot(surface.across, toward), nl));
    return distribution * saturate(0.5 / (fromEye + fromLight));
}

// The BRDF beneath any coat.
public float3 beneath(Surface surface, float3 normal, float3 toEye, float3 toward)
{
    const float nl = max(dot(normal, toward), 0.0);
    if (nl <= 0.0)
    {
        return float3(0.0);
    }
    const float3 halfway = normalize(toEye + toward);
    const float nv = max(dot(normal, toEye), 1e-4);
    const float nh = max(dot(normal, halfway), 0.0);
    const float alpha = max(surface.roughness * surface.roughness, 1e-3);
    const float alpha2 = alpha * alpha;
    const float3 fresnel =
        surface.headOn + (surface.grazing - surface.headOn) * fifth(max(dot(toEye, halfway), 0.0));
    const float spread = nh * nh * (alpha2 - 1.0) + 1.0;
    const float distribution = alpha2 / (kPi * spread * spread);
    const float visibility =
        0.5 / (nl * sqrt(nv * nv * (1.0 - alpha2) + alpha2) + nv * sqrt(nl * nl * (1.0 - alpha2) + alpha2));
    const float specular =
        surface.anisotropy > 0.0 ? anisotropic(surface, toEye, toward, halfway, nl, nv, nh) : distribution * visibility;
    return ((1.0 - fresnel) * surface.diffuse / kPi + fresnel * specular) * nl;
}

// Of the light arriving from `toward`, per unit of illuminance, what leaves
// toward the eye, times the cosine it arrives at: glTF's metallic-roughness
// BRDF, the diffuse color's Lambert under Schlick's Fresnel, and GGX with
// Smith's height-correlated visibility; under a coat, as
// KHR_materials_clearcoat layers it, what the coat lets through of that
// and the coat's own lobe, each by the coat's Fresnel.
public float3 reflected(Surface surface, float3 normal, float3 toEye, float3 toward)
{
    const float3 under = beneath(surface, normal, toEye, toward);
    if (surface.coat <= 0.0)
    {
        return under;
    }
    const float3 halfway = normalize(toEye + toward);
    const float coatFresnel = kCoatHeadOn + (1.0 - kCoatHeadOn) * fifth(max(dot(toEye, halfway), 0.0));
    const float coatLobe = dot(surface.coatNormal, toward) > 0.0
                               ? lobe(surface.coatNormal, toEye, toward, halfway, surface.coatRoughness)
                               : 0.0;
    return under * (1.0 - surface.coat * coatFresnel) + surface.coat * coatFresnel * coatLobe;
}

// No less than a highlight is before its Fresnel, `nh` and `nv` the cosines of the
// normal to the halfway and to the eye: GGX's distribution, `wider` than `alpha`
// for a lamp's size as `spreadOver` has it, and stretched it reaches as far to
// every side as to its wide one; by the visibility and the light's cosine, which
// together are the most for a lamp overhead.
float lobeAtMost(float nh, float nv, float alpha, float stretch, float wider)
{
    const float seen = max(nv, 1e-4);
    const float narrow = min(alpha + wider, 1.0);
    const float wide = lerp(narrow, 1.0, stretch * stretch);
    const float spread = nh * nh * (wide * wide - 1.0) + 1.0;
    const float distribution = wide * wide * wide / (narrow * kPi * spread * spread);
    return distribution * 0.5 / (seen + sqrt(seen * seen * (1.0 - alpha * alpha) + alpha * alpha));
}

// About how much of a lamp's light, per unit of illuminance, a surface gives the
// eye in the color it gives most of, `half` the lamp's radius over its distance
// and `shines` how much of its mirror image is its own: what `reflected`,
// `fromLamp`, `passed` and `scattered` say in full, so that a lamp nobody would
// see is known before. It says no less than they do, but toward the rim of a
// large lamp's mirror image, where it falls to a quarter.
public float roughlyGiven(Surface surface, float3 normal, float3 toEye, float3 toward, float half, float shines)
{
    const float cosine = dot(normal, toward);
    // A lamp whose middle lies behind the surface may still stand out before it.
    const bool before = cosine > -half;
    const bool through = cosine < 0.0 && (surface.scatters || surface.transmission > 0.0);
    if (!before && !through && surface.coat <= 0.0)
    {
        return 0.0;
    }
    const float nv = dot(normal, toEye);
    const float wider = 0.5 * half;
    const float3 halfway = normalize(toEye + toward);
    const float fresnel = fifth(max(dot(toEye, halfway), 0.0));
    float3 sum = float3(0.0);
    if (before)
    {
        const float alpha = max(surface.roughness * surface.roughness, 1e-3);
        const float image = lobeAtMost(max(dot(normal, halfway), 0.0), nv, alpha, surface.anisotropy, wider);
        sum = surface.diffuse * (max(cosine, 0.0) / kPi) +
              (surface.headOn + (surface.grazing - surface.headOn) * fresnel) * (shines * image);
    }
    if (through)
    {
        // The way mirrored through the wall. Whatever shows the lamp itself, its
        // light through the glass is the whole of it, and no wider for its size.
        const float3 beyond = normalize(toEye + toward - 2.0 * cosine * normal);
        const float rough = surface.roughness * clamp(surface.ior * 2.0 - 2.0, 0.0, 1.0);
        const float image = lobeAtMost(max(dot(normal, beyond), 0.0), nv, max(rough * rough, 1e-3), 0.0, 0.0);
        sum += surface.transmission * surface.tint * image;
        sum += surface.scatters ? surface.beyond * (-cosine / kPi) : float3(0.0);
    }
    float given = max(max(sum.r, sum.g), sum.b);
    if (surface.coat > 0.0)
    {
        const float alpha = max(surface.coatRoughness * surface.coatRoughness, 1e-3);
        const float image = lobeAtMost(
            max(dot(surface.coatNormal, halfway), 0.0), dot(surface.coatNormal, toEye), alpha, 0.0, wider);
        given += shines * surface.coat * (kCoatHeadOn + (1.0 - kCoatHeadOn) * fresnel) * image;
    }
    return given;
}

// What a lamp with a size gives a surface: what it spreads all about, and the
// lamp's mirror image in it.
public struct FromLamp
{
    public float3 matt;
    public float3 image;
}

// The way to the point of a lamp, a ball of `radius` at `toLamp`, that the
// surface mirrors to the eye, or that lies nearest to what it does (Karis's
// representative point).
float3 mirroredPart(float3 normal, float3 toEye, float3 toLamp, float radius)
{
    const float3 ray = 2.0 * dot(normal, toEye) * normal - toEye;
    const float3 aside = dot(toLamp, ray) * ray - toLamp;
    // Nought where the way lies across the lamp's and the lamp reaches here.
    const float3 part = toLamp + aside * saturate(radius / max(length(aside), 1e-6));
    return part / max(length(part), 1e-6);
}

// What is left of a lobe of `roughness` for a lamp that looks `half` as wide
// as it is far: the same light, over all of the lamp and not over a point.
float spreadOver(float roughness, float half)
{
    const float alpha = max(roughness * roughness, 1e-3);
    const float share = alpha / saturate(alpha + 0.5 * half);
    return share * share;
}

// What `reflected` is for a lamp with a size, per unit of illuminance: the
// diffuse light as from its middle, and its mirror image as large as the lamp is
// seen from here, of which `shines` is the lamp's own and not its model's.
public FromLamp fromLamp(Surface surface, float3 normal, float3 toEye, float3 toLamp, float radius, float shines)
{
    const float away = max(length(toLamp), 1e-4);
    const float3 toward = toLamp / away;
    const float half = radius / away;
    Surface glossy = surface;
    glossy.diffuse = float3(0.0);
    // The diffuse light by what the Fresnel at the lamp's middle leaves.
    const float3 halfway = normalize(toEye + toward);
    const float3 fresnel =
        surface.headOn + (surface.grazing - surface.headOn) * fifth(max(dot(toEye, halfway), 0.0));
    FromLamp given;
    given.matt = (1.0 - fresnel) * surface.diffuse * (max(dot(normal, toward), 0.0) / kPi);
    given.image = float3(0.0);
    if (shines > 0.0)
    {
        given.image = beneath(glossy, normal, toEye, mirroredPart(normal, toEye, toLamp, radius)) *
                      spreadOver(surface.roughness, half);
    }
    if (surface.coat > 0.0)
    {
        const float3 shine = mirroredPart(surface.coatNormal, toEye, toLamp, radius);
        const float3 coatHalfway = normalize(toEye + shine);
        const float coatFresnel = kCoatHeadOn + (1.0 - kCoatHeadOn) * fifth(max(dot(toEye, coatHalfway), 0.0));
        const float coatLobe = dot(surface.coatNormal, shine) > 0.0
                                   ? lobe(surface.coatNormal, toEye, shine, coatHalfway, surface.coatRoughness) *
                                         spreadOver(surface.coatRoughness, half)
                                   : 0.0;
        given.matt *= 1.0 - surface.coat * coatFresnel;
        given.image = given.image * (1.0 - surface.coat * coatFresnel) + surface.coat * coatFresnel * coatLobe;
    }
    given.image *= shines;
    return given;
}

// Of the light arriving from `toward` behind a transmitting surface, per
// unit of illuminance, what passes through it toward the eye, as
// KHR_materials_transmission's sample renderer has it: the way to the
// light mirrored through the surface's plane, GGX's lobe about the normal
// at the roughness its index of refraction spreads, by what the Fresnel
// does not reflect, tinted, times the cosine the mirrored light arrives at.
public float3 passed(Surface surface, float3 normal, float3 toEye, float3 toward)
{
    const float behind = -dot(normal, toward);
    if (surface.transmission <= 0.0 || behind <= 0.0)
    {
        return float3(0.0);
    }
    const float3 mirrored = toward + 2.0 * behind * normal;
    const float3 halfway = normalize(mirrored + toEye);
    const float3 fresnel =
        surface.headOn + (surface.grazing - surface.headOn) * fifth(max(dot(toEye, halfway), 0.0));
    const float spread = surface.roughness * clamp(surface.ior * 2.0 - 2.0, 0.0, 1.0);
    return surface.transmission * (1.0 - fresnel) * surface.tint * lobe(normal, toEye, mirrored, halfway, spread);
}

// Of the light arriving from `toward` behind a thin wall, per unit of
// illuminance, what the wall scatters through it toward the eye, times the
// cosine it arrives at: Lambert on the far side, as
// KHR_materials_diffuse_transmission's sample renderer has it, by what the
// Fresnel of the way mirrored through the wall does not reflect, and under
// a coat by what the coat lets out.
public float3 scattered(Surface surface, float3 normal, float3 toEye, float3 toward)
{
    const float behind = -dot(normal, toward);
    if (!surface.scatters || behind <= 0.0)
    {
        return float3(0.0);
    }
    const float3 mirrored = toward + 2.0 * behind * normal;
    const float grazing = fifth(max(dot(toEye, normalize(mirrored + toEye)), 0.0));
    const float3 fresnel = surface.headOn + (surface.grazing - surface.headOn) * grazing;
    const float coated = surface.coat * (kCoatHeadOn + (1.0 - kCoatHeadOn) * grazing);
    return (1.0 - coated) * (1.0 - fresnel) * surface.beyond * (behind / kPi);
}

public FromLamp fromLampBefore(Surface surface, float3 normal, float3 toEye, float3 toLamp, float radius)
{
    const float away = max(length(toLamp), 1e-4);
    const float3 toward = toLamp / away;
    const float half = radius / away;
    Surface glossy = surface;
    glossy.diffuse = float3(0.0);
    Surface matt = surface;
    matt.headOn = float3(0.0);
    matt.grazing = float3(0.0);
    // The diffuse light by what the Fresnel at the lamp's middle leaves.
    const float3 halfway = normalize(toEye + toward);
    const float3 fresnel =
        surface.headOn + (surface.grazing - surface.headOn) * fifth(max(dot(toEye, halfway), 0.0));
    FromLamp given;
    given.matt = (1.0 - fresnel) * beneath(matt, normal, toEye, toward);
    given.image = beneath(glossy, normal, toEye, mirroredPart(normal, toEye, toLamp, radius)) *
                  spreadOver(surface.roughness, half);
    if (surface.coat > 0.0)
    {
        const float3 shine = mirroredPart(surface.coatNormal, toEye, toLamp, radius);
        const float3 coatHalfway = normalize(toEye + shine);
        const float coatFresnel = kCoatHeadOn + (1.0 - kCoatHeadOn) * fifth(max(dot(toEye, coatHalfway), 0.0));
        const float coatLobe = dot(surface.coatNormal, shine) > 0.0
                                   ? lobe(surface.coatNormal, toEye, shine, coatHalfway, surface.coatRoughness) *
                                         spreadOver(surface.coatRoughness, half)
                                   : 0.0;
        given.matt *= 1.0 - surface.coat * coatFresnel;
        given.image = given.image * (1.0 - surface.coat * coatFresnel) + surface.coat * coatFresnel * coatLobe;
    }
    return given;
}
