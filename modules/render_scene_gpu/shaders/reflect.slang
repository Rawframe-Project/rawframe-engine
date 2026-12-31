// What the scene's smooth points reflect, in Slang. A point on the view's
// mirror takes the mirror's picture where its own reflection, turned by its
// material's normal, goes on to what is reflected there. Any other takes
// the screen-space reflections:
// from each point the prepass left smooth enough, its reflection is followed
// through the World in steps, each seen from the eye, until it passes behind
// what the prepass left there by less than a step and a half; the meeting is
// narrowed by halving four times, and where a face that looks toward it is
// there, what the view saw there the frame before, where that place was then,
// is what the point reflects. Its weight fades as the surface roughens, toward
// the target's edges, toward the far end of the distance, and for reflections
// turning back toward the eye, which the view cannot have seen. It reads only
// where its fragment is, so the vertex half passes nothing on.

import air;
import light;
import mirroring;
import screen;

// The jittered view's inverse, from clip space to the eye-relative World;
// the view; the frame before's view taking this frame's places; and the
// distance followed, the near plane, and one where there is a picture before,
// then nought where there is no mirror, and where there is, one and how many
// meters its material moves it off its plane. The mirror's view, taking places
// relative to its own eye, and that view's inverse; its surface's normal and
// how far the eye is before it; the way from its eye to the view's, and its
// picture's levels; the part of that picture that is drawn, its low corner
// and its high one; how far round this frame turns the places a rough surface
// is looked at, and one where a later pass smooths over them; and the air the
// view is seen through.
struct Reflections
{
    float4x4 toPoint;
    float4x4 viewProjection;
    float4x4 previous;
    float4 settings;
    float4x4 mirror;
    float4x4 mirrorToPoint;
    float4 surface;
    float4 shift;
    float4 window;
    float4 turned;
    Air air;
}

// The exposure the device holds, as the lit shaders read it.
struct Exposure
{
    float4 value;
}

[[vk::binding(0, 0)]] DepthTexture2D depth;
[[vk::binding(1, 0)]] Texture2D surfaces;
[[vk::binding(2, 0)]] Texture2D before;
[[vk::binding(3, 0)]] SamplerState blended;
[[vk::binding(4, 0)]] ConstantBuffer<Reflections> reflections;
// The normals the materials bent, folded onto an octahedron (scene.slang).
[[vk::binding(5, 0)]] Texture2D bent;
// The mirror's picture, each level half the one before, and its depth.
[[vk::binding(6, 0)]] Texture2D mirrored;
[[vk::binding(7, 0)]] DepthTexture2D mirroredDepth;
[[vk::binding(8, 0)]] StructuredBuffer<Exposure> exposure;
// The opaque models' depth: where a surface one sees into lies before them,
// `depth` has that.
[[vk::binding(9, 0)]] DepthTexture2D solid;

static const int kSteps = 32;
// Of a leaning way across the mirror's picture, and the share of it taken for
// the whole, which goes on for ever.
static const int kStrides = 16;
static const float kWhole = 0.9999;
// The places a rough surface is looked at about a reflection.
static const int kTurns = 8;

// The direction scene.slang's "folded" folded.
float3 unfolded(float2 on)
{
    const float up = 1.0 - abs(on.x) - abs(on.y);
    const float under = max(-up, 0.0);
    return normalize(float3(on.x + (on.x >= 0.0 ? -under : under), up, on.y + (on.y >= 0.0 ? -under : under)));
}

// Where a place is on the target, rows top first, and how far ahead.
float3 seenAt(float4x4 view, float3 place)
{
    const float4 clip = mul(view, float4(place, 1.0));
    return float3(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5, clip.w);
}

// Where in the World, relative to the eye, what is drawn in `texel` at the depth
// `there` is.
float3 placeAt(int2 texel, float there, float2 size)
{
    const float2 middle = (float2(texel) + 0.5) / size;
    const float4 seen = mul(reflections.toPoint, float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, there, 1.0));
    return seen.xyz / seen.w;
}

// The way along the face seen in `texel`, at `there`, to the texel `beside` it: by
// the one of the two sides that lies nearer in depth. Where neither does, as on a
// thing one texel wide, the face is taken to stand across the view.
float3 alongFace(int2 texel, int2 beside, float there, float2 size)
{
    const float before = solid.Load(int3(max(texel - beside, int2(0)), 0));
    const float after = solid.Load(int3(min(texel + beside, int2(size) - 1), 0));
    const bool onward = abs(after - there) <= abs(before - there);
    const float next = onward ? after : before;
    const float side = onward ? 1.0 : -1.0;
    const float3 to = placeAt(texel + (onward ? beside : -beside), abs(next - there) < 0.1 * there ? next : there, size);
    return (to - placeAt(texel, there, size)) * side;
}

// Which way the opaque model's face in `texel` looks, toward the eye, and where it is.
// By the depths about it: a model's normals say how it is shaded, and those of a blade
// of grass or of a tree's leaves say nothing of how it stands.
float3 facingAt(int2 texel, float2 size, out float3 face)
{
    const float there = max(solid.Load(int3(texel, 0)), 1e-7);
    face = placeAt(texel, there, size);
    const float3 across = cross(alongFace(texel, int2(1, 0), there, size), alongFace(texel, int2(0, 1), there, size));
    return across * ((dot(across, face) > 0.0 ? -1.0 : 1.0) / max(length(across), 1e-20));
}

bool outside(float2 on)
{
    return any(on < float2(0.0)) || any(on >= float2(1.0));
}

[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

// Whether a place of the mirror's picture is past the part that is drawn.
bool undrawn(float2 on)
{
    return any(on < reflections.window.xy) || any(on >= reflections.window.zw);
}

// The place of the mirror's picture that a place in the World is at: at the
// drawn part's edge where it lies outside, and at the right one where the way
// there turns behind the mirror's eye.
float2 heldAt(float3 place, float2 rim)
{
    const float4 clip = mul(reflections.mirror, float4(place, 1.0));
    const float2 on = clip.xy / max(clip.w, 1e-4 * length(clip.xy) + 1e-6);
    return clamp(float2(on.x * 0.5 + 0.5, 0.5 - on.y * 0.5),
                 reflections.window.xy + rim,
                 reflections.window.zw - rim);
}

// How far away the sky is taken to be, in meters.
static const float kSky = 1e5;

// What the mirror shows at a place of its picture, relative to its eye: xyz,
// and w one, or nought for the sky.
float4 mirroredAt(float2 on)
{
    uint width;
    uint height;
    mirroredDepth.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    const float there = mirroredDepth.Load(int3(int2(clamp(on, float2(0.0), float2(0.99999)) * size), 0));
    if (there <= 0.0)
    {
        return float4(0.0);
    }
    const float4 seen =
        mul(reflections.mirrorToPoint, float4(on.x * 2.0 - 1.0, 1.0 - on.y * 2.0, there, 1.0));
    return float4(seen.xyz / seen.w, 1.0);
}

// Whether `place`, relative to the mirror's eye, lies behind what the mirror
// shows there, or so little before it that a pixel on it may be past it.
bool passedAt(float3 place)
{
    const float3 on = seenAt(reflections.mirror, place);
    const float4 there = mirroredAt(on.xy);
    return !undrawn(on.xy) && there.w > 0.5 && on.z * 1.03 > seenAt(reflections.mirror, there.xyz).z;
}

// Whether the mirror shows the inside of the ground at `on`, whose light
// counts for next to nothing.
bool insideAt(float2 on)
{
    uint width;
    uint height;
    mirrored.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    return mirrored.Load(int3(int2(clamp(on, float2(0.0), float2(0.99999)) * size), 0)).a <= 0.5;
}

// What the mirror shows about `on`, blurred as `level` is: the light of what
// is seen from outside there, or where nothing is, of the ground's inside.
float3 clearAt(float2 on, float level)
{
    const float4 light = mirrored.SampleLevel(blended, on, level);
    return bounded(light.rgb / max(light.a, 1e-4));
}

// Whether `place` is under the bank: past the water's edge the mirror's eye
// looks into the ground, cut open by the mirror's plane, and sees its inside,
// and the view sees the ground above that place of the plane. Neither is
// enough: a far ridge shows a thread of its inside, and reeds cover open
// water. `above` is how high the mirror's eye has its surface.
bool buriedAt(float3 place, float above)
{
    if (!insideAt(seenAt(reflections.mirror, place).xy))
    {
        return false;
    }
    const float3 through = place * (above / max(dot(reflections.surface.xyz, place), 1e-6)) - reflections.shift.xyz;
    const float3 seen = seenAt(reflections.viewProjection, through);
    const float near = reflections.settings.y;
    if (seen.z <= near || outside(seen.xy))
    {
        return true;
    }
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float there = depth.Load(int3(int2(seen.xy * float2(float(width), float(height))), 0));
    return there > 0.0 && seen.z - near / there > 0.02 + 0.005 * seen.z;
}

// How far from `from`, on the mirror's surface, the way `toward` meets what
// the mirror shows: as far as the sky where it meets nothing. An even
// surface's way is one point of the picture however far it goes; a leaning
// one's is a line across it, so it is followed there, by steps that begin
// within a pixel and grow, and then halved between the last two. The first
// ones count: of a bank the water runs up to, the mirror shows the side
// toward the water only where the way sets out, and behind that the ground
// is cut open by the mirror's own plane. A way that leaves what is drawn is
// taken no farther than its edge.
float metAlong(float3 from, float3 toward)
{
    const float start = seenAt(reflections.mirror, from).z;
    const float gained = seenAt(reflections.mirror, from + toward).z - start;
    if (gained <= 0.0)
    {
        return kSky;
    }
    const float scale = start / gained;
    const float above = dot(reflections.surface.xyz, from);
    float nearer = 0.0;
    float farther = 0.0;
    bool met = false;
    for (int taken = 1; taken <= kStrides && !met; ++taken)
    {
        nearer = farther;
        const float share = float(taken) / float(kStrides);
        farther = min(share * share, kWhole);
        const float3 there = from + toward * (scale * farther / (1.0 - farther));
        if (undrawn(seenAt(reflections.mirror, there).xy))
        {
            return scale * nearer / (1.0 - nearer);
        }
        met = passedAt(there) || buriedAt(there, above);
    }
    if (!met)
    {
        return kSky;
    }
    for (int halving = 0; halving < 5; ++halving)
    {
        const float between = (nearer + farther) * 0.5;
        const float3 there = from + toward * (scale * between / (1.0 - between));
        if (passedAt(there) || buriedAt(there, above))
        {
            farther = between;
        }
        else
        {
            nearer = between;
        }
    }
    const float kept = buriedAt(from + toward * (scale * farther / (1.0 - farther)), above) ? nearer : farther;
    return scale * kept / (1.0 - kept);
}

// How far from `from`, on the mirror's surface, what the mirror shows at `on`
// is.
float goneTo(float2 on, float3 from)
{
    const float4 there = mirroredAt(on);
    return there.w > 0.5 ? length(there.xyz - from) : kSky;
}

// The light a rough surface shows about `on`, where the way `toward` goes: its
// facets lean to all sides alike, which turns a way within the plane it comes
// and goes in by twice as much, and aside by that the less the flatter it
// comes in. So what stands on water is drawn out toward the eye and keeps its
// sides, and what hangs in a mirror one looks straight into softens to all
// sides. A thing spreads by the share of its way that lies behind the surface:
// it is sharp where it touches that, and what is behind it does not spread
// over it. `gone` is how far what is met at `on` is, and what a place is taken
// for that shows the ground's inside: its light is that of its neighbors.
// `lean` is how far the facets lean, `middle` the light at `on`, which is left
// where all about it is under the bank, and `turned` how far round the
// places looked at are, and by it how far out, so that eight of them do not
// show as eight once a later pass has smoothed them.
float3 spreadAbout(
    float3 from, float3 toward, float gone, float3 middle, float lean, float turned, float2 rim, float levels)
{
    const float3 across = reflections.surface.xyz;
    const float rises = clamp(dot(toward, across), 0.02, 1.0);
    const float3 raised = across - toward * dot(across, toward);
    const float3 other = abs(toward.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 up = normalize(dot(raised, raised) > 1e-6 ? raised : other - toward * dot(other, toward));
    const float3 aside = cross(toward, up);
    const float texels = length(reflections.mirror[0].xyz) * 0.25 / rim.x;
    const float shifted = frac(turned * 3.236068 + 0.5);
    const float before = max(length(from), 1e-3);
    const float here = max(gone / (gone + before), 1e-3);
    float4 lights[kTurns];
    float reaches[kTurns];
    // The nearest thing whose light comes here, which hides what is behind it.
    float nearest = here;
    for (int tap = 0; tap < kTurns; ++tap)
    {
        // As many near as far, each for as much as lies about it.
        const float out = (float(tap) + shifted) / float(kTurns);
        const float round = (float(tap) * 0.38196601 + turned) * 6.2831853;
        const float2 leant = float2(cos(round), sin(round)) * (out * 2.0 * lean);
        const float3 way = toward + up * leant.x + aside * (leant.y * rises);
        const float2 at = heldAt(from + way * gone, rim);
        const float wide = 2.0 * lean * here * texels * sqrt(6.2831853 * out * rises) / float(kTurns);
        lights[tap] = mirrored.SampleLevel(blended, at, clamp(log2(max(wide, 1.0)), 0.0, levels - 1.0));
        const float there = insideAt(at) ? gone : goneTo(at, from);
        // Nought for one that goes under the surface.
        reaches[tap] = dot(way, across) > 0.0 ? max(there / (there + before), 1e-3) : 0.0;
        nearest = out * here < reaches[tap] ? min(nearest, reaches[tap]) : nearest;
    }
    float4 sum = float4(middle, 1.0) * 1e-3;
    for (int tap = 0; tap < kTurns; ++tap)
    {
        const float reach = min(reaches[tap], nearest);
        if (reach <= 0.0)
        {
            continue;
        }
        const float out = (float(tap) + shifted) / float(kTurns);
        const float far = out * here / reach;
        const float weight = exp(-2.0 * far * far) * out * here * here / (reach * reach);
        sum += float4(bounded(lights[tap].rgb), lights[tap].a) * weight;
    }
    return sum.rgb / sum.a;
}

// What `place`, relative to the eye, reflects where it is on the mirror's
// surface, and how much of it: nought where it is not.
float4 shownAt(float3 place, float3 normal, float3 leaning, float roughness, float turned)
{
    const float3 across = reflections.surface.xyz;
    const float waves = reflections.settings.w - 1.0;
    const float smooth = 1.0 - smoothstep(0.4, kRoughest, roughness);
    if (reflections.settings.w < 0.5 || smooth <= 0.0 ||
        abs(dot(across, place) + reflections.surface.w) > offPlane(length(place), waves) ||
        !facesAlike(across, normal, waves))
    {
        return float4(0.0);
    }
    const float3 from = place + reflections.shift.xyz;
    const float3 way = normalize(place);
    float3 toward = reflect(way, leaning);
    const float least = min(0.02, abs(dot(way, across)));
    toward = normalize(toward + across * max(least - dot(toward, across), 0.0));
    const float along = metAlong(from, toward);
    uint width;
    uint height;
    uint levels;
    mirrored.GetDimensions(0, width, height, levels);
    const float2 rim = 0.5 / float2(float(width), float(height));
    const float2 on = heldAt(from + toward * along, rim);
    const float lean = roughness * roughness;
    // How wide the light is spread there in the picture, where it is looked at
    // once: with nothing to smooth them, eight places would show as eight.
    const bool smoothed = reflections.turned.y > 0.5;
    const float widest = lean * length(reflections.mirror[0].xyz) * float(width) * 0.5;
    const float gone = insideAt(on) ? along : goneTo(on, from);
    const float spread = smoothed ? 1.0 : max(widest * gone / (gone + max(length(from), 1e-3)), 1.0);
    float3 light = clearAt(on, min(log2(spread), reflections.shift.w - 1.0));
    if (smoothed && widest > 0.5)
    {
        light = spreadAbout(from, toward, gone, light, lean, turned, rim, reflections.shift.w);
    }
    if (reflections.air.around.w > 0.5)
    {
        // The mirror's picture has the air from the surface on; this is the
        // air before it.
        light = airOver(reflections.air, place, light, exposure[0].value.y);
    }
    return float4(light, smooth * reflections.turned.z);
}

// What the reflection of what the prepass left at `at` meets in the picture
// before, and how much of it.
float4 followed(int2 at, float3 place, float4 surface)
{
    const float smooth = 1.0 - smoothstep(0.2, 0.4, surface.w);
    if (smooth <= 0.0)
    {
        return float4(0.0);
    }
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    const float distance = reflections.settings.x;
    const float near = reflections.settings.y;
    const float3 normal = normalize(surface.xyz);
    const float3 way = normalize(place);
    float3 toward = reflect(way, unfolded(bent.Load(int3(at, 0)).xy));
    // A normal leaning far turns it into the surface itself, where it would
    // meet nothing but that: along the surface at the least, or as near it
    // as the mesh's own normal sends it.
    const float least = min(0.02, abs(dot(way, normal)));
    toward = normalize(toward + normal * max(least - dot(toward, normal), 0.0));
    // Turning back toward the eye, it meets what the view cannot see.
    const float away = smoothstep(-0.2, 0.2, dot(toward, way));
    if (away <= 0.0)
    {
        return float4(0.0);
    }
    const float step = distance / float(kSteps);
    const float thickness = max(step * 1.5, 0.05);
    // From a little off the surface, so it does not meet itself.
    const float3 from = place + normal * 0.02;
    float nearer = 0.0;
    float farther = -1.0;
    for (int taken = 1; taken <= kSteps; ++taken)
    {
        const float along = step * float(taken);
        const float3 on = seenAt(reflections.viewProjection, from + toward * along);
        if (on.z <= near || outside(on.xy))
        {
            break;
        }
        const float there = solid.Load(int3(int2(on.xy * size), 0));
        const float behind = there > 0.0 ? on.z - near / there : -1.0;
        if (behind > 0.0 && behind < thickness)
        {
            farther = along;
            break;
        }
        nearer = along;
    }
    if (farther < 0.0)
    {
        return float4(0.0);
    }
    for (int halving = 0; halving < 4; ++halving)
    {
        const float between = (nearer + farther) * 0.5;
        const float3 on = seenAt(reflections.viewProjection, from + toward * between);
        const float there = solid.Load(int3(int2(clamp(on.xy, float2(0.0), float2(0.999)) * size), 0));
        if (there > 0.0 && on.z > near / there)
        {
            farther = between;
        }
        else
        {
            nearer = between;
        }
    }
    const float3 met = from + toward * farther;
    const float3 then = seenAt(reflections.previous, met);
    if (then.z <= 0.0 || outside(then.xy))
    {
        return float4(0.0);
    }
    const float3 onNow = seenAt(reflections.viewProjection, met);
    // A way that goes past behind a thin thing meets nothing, and is found as far
    // behind it as the steps are long. One that meets a face ends within the last
    // halving's length of it, and as much nearer its plane as it comes in flatter. Past
    // that it counts less, down to nought at twice as far, and so it does on a face that
    // hardly looks toward it: with a yes or no the edge of what is mirrored would be
    // stepped.
    const int2 texel = int2(clamp(onNow.xy, float2(0.0), float2(0.99999)) * size);
    float3 face;
    const float3 outward = facingAt(texel, size, face);
    const float into = max(-dot(toward, outward), 0.0);
    const float past = abs(dot(met - face, outward)) / (step / 16.0 * into + 0.002 * onNow.z);
    const float counts = (1.0 - smoothstep(1.0, 2.0, past)) * smoothstep(0.0, 0.05, into);
    const float2 fromEdge = min(onNow.xy, 1.0 - onNow.xy);
    const float edge = smoothstep(0.0, 0.1, min(fromEdge.x, fromEdge.y));
    const float fade = 1.0 - smoothstep(0.7, 1.0, farther / distance);
    const float3 light = bounded(before.SampleLevel(blended, then.xy, 0.0).rgb);
    return float4(light, smooth * away * edge * fade * counts);
}

[shader("fragment")]
float4 march(Bare bare) : SV_Target0
{
    const int2 at = int2(bare.position.xy);
    const float here = depth.Load(int3(at, 0));
    if (here <= 0.0)
    {
        return float4(0.0);
    }
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float3 place = placeAt(at, here, float2(float(width), float(height)));
    float4 surface = surfaces.Load(int3(at, 0));
    surface.w = unmarked(surface.w);
    const float3 leaning = unfolded(bent.Load(int3(at, 0)).xy);
    // Interleaved gradient noise (Jimenez 2014), another each frame.
    const float noise = 52.9829189 * frac(dot(bare.position.xy, float2(0.06711056, 0.00583715)));
    const float turned = frac(noise + reflections.turned.x);
    float4 met = shownAt(place, normalize(surface.xyz), leaning, surface.w, turned);
    if (met.a <= 0.0 && reflections.settings.z > 0.5)
    {
        met = followed(at, place, surface);
    }
    // A share below nought is that of a surface one sees into: the opaque
    // model beneath it takes none of it.
    return float4(met.rgb, here > solid.Load(int3(at, 0)) ? -met.a : met.a);
}
