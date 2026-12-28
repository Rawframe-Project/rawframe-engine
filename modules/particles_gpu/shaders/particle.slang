// The particles and ribbons, in Slang,
// from which the SPIR-V and the WGSL are compiled.
//
// Vertex entry "vs": one square facing the eye for each of an emitter's
// particles, drawn as its instance, where the simulation put it. Vertex
// entry "ribbon": a trail's or a beam's points joined by quads facing the
// eye. Fragment entry "fs", the fragments of both. "endsVs" and "ends": where the
// lit bodies begin and end along the eye's way, in a small picture; "thickVs" and
// "thick": how thick they are down to four places between the two, in another.
// "weigh": those of one lit body added up in any order, each by how much of it is
// seen past what lies before it; "putVs" and "put" lay that sum over the picture.
// "sunVs", "sunEnds" and "sunQuarters": how deep they are
// toward the sun, in a small picture as the sun sees them.

import air;
import lamps;
import land_shadow;
import light;

// The most rooms a view's particles know.
static const uint kMostLitRooms = 32u;

// A room of its own light or closed to lamps: its box's middle relative to the eye,
// with its number where it is closed; its half sides, with one where its light is
// known; its turn; and the light in it, as `TakenLight` has the open's.
struct LitRoom
{
    float4 place;
    float4 extent;
    float4 turn;
    float4 around[4];
}

// The light a lit particle takes, in physical units: the way to the sun, and
// its shadows' cascades (nought where it casts none); the sun's illuminance,
// and how far its shadows go; the luminance from all around, what a surface
// takes whichever way it faces, and what one facing +X, +Y or +Z takes more;
// the eye's forward; each cascade's far end; what sees the World relative to
// the eye through each; the rooms whose light is their own, as many as the
// first of what comes from all around has in its fourth; and the grid the view's
// lamps are listed by, as `cellOf` takes it, how many lamps there are in the
// fourth; and where the eye is on the land's map, in texels, the texels a meter,
// and its height over the map's base; and how wide the sun is, the meters between
// two texels, how much of the sun's disc is over the horizon, and one where there
// is a map.
struct TakenLight
{
    float4 toSun;
    float4 sun;
    float4 around[4];
    float4 forward;
    float4 cascadeFar;
    float4x4 cascades[4];
    LitRoom rooms[kMostLitRooms];
    float4 clusterGrid;
    float4 clusterDepth;
    float4 land;
    float4 landSun;
}

// The view: its projection of the World relative to the eye;
// the eye's right and up in the World's axes; and the near plane, and one
// where the view is flat (a canvas's), facing straight down its forward, and how
// many pixels it is wide and high.
struct View
{
    float4x4 viewProjection;
    float4 right;
    float4 up;
    float4 lens;
    // The air the particles are seen through; none on a canvas.
    Air air;
    // The light on those it falls on.
    TakenLight light;
    // How far ahead of the eye each lit body ends, a channel each; nought where
    // there is none.
    float4 bodyFar;
}

// The emitter: the acceleration its particles have, and their drag; and
// the seconds of a particle's past its streak shows (nought for none), the
// fewest seconds one lives, and its flipbook's columns and rows; and one
// where light falls on it, and the share of its life after which the air eats
// more of a particle, or for a surface that it eats nothing of how thick a puff of
// the smoke about it is, and its body's channel of the thicknesses, and nought
// for a haze, or one and the share of its light that a surface lets through;
// and what the air eats: how much at birth, how much more by death, what
// makes meters cubes of the billows' noise (nought where it eats none), and
// how thick a whole puff of it is, nought where its particles are pictures and
// hide as their opacity says; where the eye is in those
// cubes, and how far the smaller billows have gone on over the great ones, in
// cubes of their own.
struct Emitter
{
    float4 acceleration;
    float4 shown;
    float4 lit;
    float4 wear;
    float4 billows;
    // The square a lit one's body has in its picture toward the sun: its middle
    // relative to the eye, and its width; nought where no sun shines.
    float4 sunken;
}

// A particle: where it is relative to the eye, and its size; its color; its
// velocity, and how far through its life it is; and its flipbook's cell,
// with where it is across the body its emitter's particles make (three signed
// bytes, one 1.25 times the body's edge) and its own radius in the body's (a
// fourth, one twice as large), how deep in it the sky above is hidden from it
// (an optical depth, the second of two half floats),
// and, in the last word's low half, how far it is turned (radians, a half
// float, counterclockwise as the eye sees it).
struct Particle
{
    float4 placeSize;
    float4 color;
    float4 velocityThrough;
    uint4 cell;
}

// The ribbon: its first point among the frame's, and how many.
struct Ribbon
{
    uint4 range;
}

// A point: where it is relative to the eye and its width; its color; and
// its texture's coordinate along the ribbon.
struct Point
{
    float4 placeWidth;
    float4 color;
    float4 along;
}

// The material: its color, and what multiplies its texture's; its
// emission, and what multiplies its emission texture's color; each
// texture's scale and offset; and its flags: one where its texture's
// alpha shapes it, two where it multiplies what is behind, four where it
// is drawn over everything, nothing hiding it, eight where its normal
// texture bends a lit particle's, by the second word's float.
struct Material
{
    float4 color;
    float4 colorTexture;
    float4 emission;
    float4 emissionTexture;
    float4 baseMap;
    float4 emissionMap;
    float4 normalMap;
    uint4 flags;
}

// The device's exposure: its second the multiplier on light.
struct Exposure
{
    float4 value;
}

[[vk::binding(0, 0)]] ConstantBuffer<View> view;
// Slot 1 is a ribbon's range, for "ribbon" alone; slot 2 its points, and the
// frame's particles for the others.
[[vk::binding(1, 0)]] ConstantBuffer<Ribbon> drawnRibbon;
[[vk::binding(2, 0)]] StructuredBuffer<Particle> particles;
[[vk::binding(2, 0)]] StructuredBuffer<Point> points;
// The emitters of the particles, sixteen rows of four each; a particle's word
// for its flipbook's cell has its emitter's place in the upper half.
[[vk::binding(18, 0)]] StructuredBuffer<float4> emitters;
[[vk::binding(3, 0)]] StructuredBuffer<Exposure> exposure;
[[vk::binding(4, 0)]] ConstantBuffer<Material> material;
[[vk::binding(5, 0)]] DepthTexture2D depth;
[[vk::binding(6, 0)]] Texture2D baseTexture;
[[vk::binding(7, 0)]] SamplerState baseSampler;
[[vk::binding(8, 0)]] Texture2D emissionTexture;
[[vk::binding(9, 0)]] SamplerState emissionSampler;
// The sun's shadow map, its cascades two by two; any depth where it has none.
[[vk::binding(10, 0)]] DepthTexture2D sunMap;
[[vk::binding(11, 0)]] Texture2D normalTexture;
[[vk::binding(12, 0)]] SamplerState normalSampler;
// The billows' noise (billows.slang), and a sampler that runs on past its edges.
[[vk::binding(13, 0)]] Texture3D billowsTexture;
[[vk::binding(14, 0)]] SamplerState billowsSampler;
// The lit bodies as the eye sees them, two by two: how thick each is from where it
// begins down to a quarter, a half, three quarters and all of the way to its end;
// and how far ahead of the eye the two are there, the first turned over.
[[vk::binding(15, 0)]] Texture2D thicknessMap;
[[vk::binding(19, 0)]] Texture2D wayEnds;
// And how thick each is over all of the eye's way with its puffs whole, as its
// light is reckoned by: the other tells what the air has left of them, as they are
// drawn.
[[vk::binding(20, 0)]] Texture2D wholeMap;
// How high the far land's shadow reaches; any texture where there is no map.
[[vk::binding(21, 0)]] Texture2D<float4> landMap;
// And how high the land is.
[[vk::binding(22, 0)]] Texture2D<float4> landHeights;
// For "put" alone, in the places of two others: a body's particles added up, and
// how thick they are together.
[[vk::binding(16, 0)]] Texture2D weighedLight;
[[vk::binding(17, 0)]] Texture2D weighedThick;
[[vk::binding(20, 0)]] Texture2D halfLight;
[[vk::binding(11, 0)]] Texture2D halfThick;
// The lit bodies as the sun sees them, two by two: how high along the way to
// the sun each ends, and how low, both told from its middle and the second
// turned over; and how thick it is from its end nearest the sun down to a
// quarter, a half, three quarters and all of the way between the two.
[[vk::binding(16, 0)]] Texture2D sunBounds;
[[vk::binding(17, 0)]] Texture2D sunSteps;
// The lamps' shadows, and their squares; any depth and any numbers where no
// lamp has one.
[[vk::binding(0, 1)]] DepthTexture2D lampMap;
[[vk::binding(1, 1)]] StructuredBuffer<ShadowSlot> lampSquares;
// The view's lamps, and as the surfaces read them, each cluster's first index and
// how many lamps it has, and the indices.
[[vk::binding(2, 1)]] StructuredBuffer<Light> lamps;
[[vk::binding(3, 1)]] StructuredBuffer<uint4> ranges;
[[vk::binding(4, 1)]] StructuredBuffer<uint> indices;

struct Corner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] float4 color;
    // How deep the particle fades into what is behind it: half its size.
    [[vk::location(2)]] float soft;
    // How far from its middle toward its edges, a particle's both ways, a
    // ribbon's across it.
    [[vk::location(3)]] float2 shape;
    // Where it is, relative to the eye.
    [[vk::location(4)]] float3 placed;
    // Of a lit particle: where it is across its body, out along that way, and
    // its own radius in the body's; and where this is across the particle, one
    // at its edge.
    [[vk::location(5)]] float4 body;
    [[vk::location(6)]] float3 across;
    // The share of the sun's light that reaches it, and that of the light
    // from around that does so straight; and one where light falls on it, two
    // and the share that comes out of its other side where it is a surface.
    [[vk::location(7)]] float3 lit;
    // The cosine and the sine of its angle.
    [[vk::location(8)]] float2 angled;
    // The light the air before it adds, and how much of its own arrives
    // through it. Taken at the corners: smoke lies in many layers.
    [[vk::location(9)]] float4 air;
    // Of a lit particle: the light from around it, of the open, of the two rooms
    // that hold most of its middle and of the lamps, as `packed` has it, by its
    // triangle's first corner alone.
    [[vk::location(10)]] nointerpolation uint4 around;
    // Where it is in the billows' noise, and how much of the particle the air
    // has eaten; less than nought where it eats none.
    [[vk::location(11)]] float4 worn;
    // How far the smaller billows have gone on, and its flipbook's columns, nought
    // for a ribbon;
    // and of a lit particle, its body's channel of the thicknesses; and how
    // thick a whole puff of it is, nought for a picture.
    [[vk::location(12)]] nointerpolation float4 gone;
    // Of a lit particle: its body's square toward the sun, the middle by the
    // sun's three ways (`sunAcross`).
    [[vk::location(13)]] nointerpolation float4 sunken;
    // And where it is itself, relative to the eye, by that body's three ways.
    [[vk::location(14)]] float3 sunward;
    // And the rest of `around`; and in halves how much of it is drawn into the
    // picture of half the side (`inHalf`) and the power of its mean. This is the last place there is: WebGPU promises sixteen,
    // so what comes next is packed into one of these.
    [[vk::location(15)]] nointerpolation uint3 aroundMore;
}

// The quads a streak is cut into.
static const uint kStreakSegments = 8u;

// Corners of a quad, two triangles: (0,0), (1,0), (0,1), (0,1), (1,0),
// (1,1).
static const uint kCorners[6] = { 0u, 1u, 2u, 2u, 1u, 3u };

// The farthest back a streak goes, in times its drag slows a particle by e:
// past it the way back grows from the rounding of the velocity.
static const float kMostSlowed = 8.0;

// How far a particle went in the `back` seconds before now, where
// x'' = a - k x', `slowed` its emitter's a and k: its velocity taken back in closed form.
float3 cameIn(float4 slowed, float3 velocity, float back)
{
    const float drag = slowed.w;
    const float3 acceleration = slowed.xyz;
    if (drag > 1e-3)
    {
        const float3 settled = acceleration / drag;
        return (velocity - settled) * ((exp(drag * back) - 1.0) / drag) + settled * back;
    }
    return velocity * back - 0.5 * acceleration * back * back;
}

// How much of the sun reaches `placed` past the World's own shadows: its
// cascade chosen by how far ahead it is, and the map's four texels about it
// compared, nearer the sun being greater (reversed-Z), and blended. Past the
// shadows' distance the sun reaches everything, fading in over its last
// tenth, as it does for the models.
float sunlit(float3 placed)
{
    const int count = int(view.light.toSun.w);
    const float ahead = dot(placed, view.light.forward.xyz);
    const float most = view.light.sun.w;
    if (count == 0 || ahead > most)
    {
        return 1.0;
    }
    int at = 0;
    while (at < count - 1 && ahead > view.light.cascadeFar[at])
    {
        at += 1;
    }
    const float4 clip = mul(view.light.cascades[at], float4(placed, 1.0));
    uint width;
    uint height;
    sunMap.GetDimensions(width, height);
    const float side = 0.5 * float(width);
    const float2 inSquare =
        clamp(float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5) * side - 0.5, float2(0.0), float2(side - 1.0));
    const int2 corner = min(int2(inSquare), int2(int(side) - 2));
    const float2 between = inSquare - float2(corner);
    const int2 from = corner + int2(at % 2, at / 2) * int(side);
    float2 rows[2];
    for (int row = 0; row < 2; ++row)
    {
        rows[row] = float2(clip.z >= sunMap.Load(int3(from + int2(0, row), 0)) ? 1.0 : 0.0,
                           clip.z >= sunMap.Load(int3(from + int2(1, row), 0)) ? 1.0 : 0.0);
    }
    const float2 columns = lerp(rows[0], rows[1], between.y);
    const float reached = lerp(columns.x, columns.y, between.x);
    return lerp(1.0, reached, clamp((most - ahead) / (0.1 * most), 0.0, 1.0));
}

// How far light spreads along a body before it comes out, in what the body is
// from its middle to its edge: followed through tubes 6 to 60 of its free paths
// thick, seen from every side, it is 1.0 to 2.2, and 1.3 to 1.9 for a plume.
// `asksAbout` in rawframe/particles/particles.h has it too: what shades so far
// about a particle is drawn into the sun's shadows, in view or not.
static const float kSpreads = 1.4;
// The points the sun is asked at for a particle's corner, the most and for one
// as tall as the picture: one of ten pixels asks at one.
static const float kSunPoints = 12.0;
static const float kPointsATall = 120.0;

// What of the sun reaches a body about `placed`: the mean over a disc of
// `reach` that faces it. It is a thing of the place and not of a particle, so
// none goes dark or lights up as one. Nothing is asked for beneath `lowest`,
// where the ground may be.
float sunAbout(float3 placed, float reach, float points, float lowest)
{
    const float3 toSun = view.light.toSun.xyz;
    const float3 beside =
        normalize(abs(toSun.y) < 0.9 ? cross(toSun, float3(0.0, 1.0, 0.0)) : cross(toSun, float3(1.0, 0.0, 0.0)));
    const float3 over = cross(beside, toSun);
    float reached = 0.0;
    // Evenly over the disc, each a golden angle on; the last counts as far as
    // it is one, so that a particle that comes nearer changes nothing at once.
    for (float point = 0.0; point < points; point += 1.0)
    {
        const float away = reach * min(points - 1.0, 1.0) * sqrt((point + 0.5) / points);
        const float angle = 2.3999632 * point;
        float3 at = placed + (beside * cos(angle) + over * sin(angle)) * away;
        at.y = max(at.y, lowest);
        reached += sunlit(at) * min(points - point, 1.0);
    }
    return reached / points;
}

// The two rooms that hold most of `here`, and how much of it each does. All of
// a point is held in a room's box, and less of it across a tenth of the box's
// size past it; each room over what those before it leave, as a surface there
// takes them. Where more than two hold it, the two have what all do.
float4 roomsAt(float3 here)
{
    const uint count = min(uint(view.light.around[0].w), kMostLitRooms);
    float4 most = float4(0.0);
    float open = 1.0;
    for (uint at = 0u; at < count && open > 0.0; ++at)
    {
        if (view.light.rooms[at].extent.w < 0.5)
        {
            continue;
        }
        const float3 extent = view.light.rooms[at].extent.xyz;
        const float3 past = (abs(unturned(view.light.rooms[at].turn, here - view.light.rooms[at].place.xyz)) - extent) /
                            (0.1 * extent);
        const float share = open * clamp(1.0 - max(max(past.x, past.y), past.z), 0.0, 1.0);
        open -= share;
        if (share > most.y)
        {
            most = float4(float(at), share, most.xy);
        }
        else if (share > most.w)
        {
            most.zw = float2(float(at), share);
        }
    }
    const float scale = (1.0 - open) / max(most.y + most.w, 1e-6);
    return most * float4(1.0, scale, 1.0, scale);
}

// The closed rooms `here` is in, for the lamps' light.
Standing closedAt(float3 here)
{
    const uint count = min(uint(view.light.around[0].w), kMostLitRooms);
    Standing standing = inTheOpen();
    for (uint at = 0u; at < count && standing.open > 0.0; ++at)
    {
        const LitRoom room = view.light.rooms[at];
        if (room.place.w > 0.5)
        {
            driftsIn(standing, uint(room.place.w), room.extent.xyz, unturned(room.turn, here - room.place.xyz));
        }
    }
    return standing;
}

// A signed byte of `word`, `at` bytes up, from minus one to one.
float signedByte(uint word, uint at)
{
    return max(float(int(word << (24u - 8u * at)) >> 24) / 127.0, -1.0);
}

// What of the light from around is left a particle however deep in its body it
// stands: steam takes next to none of the light and scatters it on, many
// times, so its inside is grey and not black. What a dark smoke takes is its
// color's. The light from around that has come so deep has lost where it came
// from: it is the mean of all sides, in its own hue. Followed through a plume
// of 420 puffs, by day and at dusk.
static const float kFromAll = 0.8;

// What wear leaves of a puff on the mean, as `wornTo` in effect.cpp has it: a
// particle's opacity comes with it, for its body to be shaded by.
float wornTo(float wear)
{
    return pow(max(1.0 - wear * wear, 0.0), 1.8);
}

// How much of a particle the air has eaten by its age.
float wearOf(Particle particle, Emitter emitter)
{
    const float gone = max(particle.velocityThrough.w - emitter.lit.y, 0.0) / max(1.0 - emitter.lit.y, 1e-4);
    return clamp(emitter.wear.x + emitter.wear.y * gone, 0.0, 1.0);
}

// A place as a lamp's square of the shadows has it: the four texels about it,
// the first and how far it lies between them, and the depth it has there
// (reversed-Z), nought where it is nearer than the square begins.
struct InSquare
{
    int2 from;
    float2 between;
    float depth;
}

InSquare inSquareOf(Light lamp, float3 placed)
{
    const float3 along = placed - lamp.placeRange.xyz;
    const ShadowSlot square = lampSquares[uint(lamp.shadow.x) + (lamp.shadow.y < 2.0 ? 0u : faceOf(along, lamp.direction))];
    const float ahead = dot(along, square.forward.xyz);
    uint width;
    uint height;
    lampMap.GetDimensions(width, height);
    const float side = square.rect.z * float(width);
    const float2 seen =
        float2(dot(along, square.right.xyz), dot(along, square.up.xyz)) / (max(ahead, square.rect.w) * square.right.w);
    const float2 texel =
        clamp(float2(seen.x * 0.5 + 0.5, 0.5 - seen.y * 0.5) * side - 0.5, float2(0.0), float2(side - 1.001));
    InSquare made;
    made.from = int2(square.rect.xy * float2(float(width), float(height)) + 0.5) + int2(texel);
    made.between = frac(texel);
    made.depth = ahead > square.rect.w ? square.rect.w / ahead : 0.0;
    return made;
}

// The most places about a particle that a lamp's shadow is asked at.
static const float kLampPoints = 9.0;

// How much of a lamp reaches a particle in the middle of `here` past what stands
// between, `way` the way to it: asked at so many `points`, as far out as light
// spreads along its body (`reach`, as the sun's), or as the shadow of what stands
// there is soft by the lamp's own size.
float reachedBy(Light lamp, float3 here, float3 way, float reach, float points)
{
    const float3 across = normalize(cross(way, abs(way.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
    const float3 upward = cross(across, way);
    const float radius = lamp.shadow.z;
    const float about = max(reach, 3.0 * radius);
    float nearer = 0.0;
    float found = 0.0;
    // Spread as the sun's points are, the last counting as far as it is one.
    for (float look = 0.0; look < points; look += 1.0)
    {
        const float away = about * min(points - 1.0, 1.0) * sqrt((look + 0.5) / points);
        const float angle = 2.3999632 * look;
        const InSquare there = inSquareOf(lamp, here + (across * cos(angle) + upward * sin(angle)) * away);
        const float stands = lampMap.Load(int3(there.from + int2(there.between + 0.5), 0));
        if (there.depth > 0.0 && stands > there.depth)
        {
            // How far from the lamp it stands, of the way to here.
            const float counts = min(points - look, 1.0);
            nearer += counts * there.depth / stands;
            found += counts;
        }
    }
    if (found == 0.0)
    {
        return 1.0;
    }
    const float share = nearer / found;
    const float soft = max(reach, min(radius * (1.0 - share) / max(share, 0.02), 8.0 * radius));
    float lit = 0.0;
    for (float at = 0.0; at < points; at += 1.0)
    {
        const float away = soft * min(points - 1.0, 1.0) * sqrt((at + 0.5) / points);
        const float angle = 2.3999632 * at;
        const float counts = min(points - at, 1.0);
        const InSquare there = inSquareOf(lamp, here + (across * cos(angle) + upward * sin(angle)) * away);
        if (there.depth <= 0.0)
        {
            lit += counts;
            continue;
        }
        float2 rows[2];
        for (int row = 0; row < 2; ++row)
        {
            rows[row] = float2(there.depth >= lampMap.Load(int3(there.from + int2(0, row), 0)) ? 1.0 : 0.0,
                               there.depth >= lampMap.Load(int3(there.from + int2(1, row), 0)) ? 1.0 : 0.0);
        }
        const float2 columns = lerp(rows[0], rows[1], there.between.y);
        lit += counts * lerp(columns.x, columns.y, there.between.x);
    }
    return lit / points;
}

// What a lamp gives a particle `size` wide, `toward` the way to it from there,
// before anything stands between. Within a particle the lamp is all round it, and
// no nearer than its rim.
float3 givenBy(Light lamp, float3 toward, float size)
{
    const float square = max(dot(toward, toward), 1e-8);
    const float nearest = max(square, 1e-4);
    return lamp.intensity.rgb *
           (falloffOf(lamp, toward * rsqrt(square), square) * nearest / max(nearest, 0.25 * size * size));
}

// The place in the view nearest to `here`, as far ahead of the eye: `here` itself
// where it is in it. What is seen of a particle whose middle is not lies about
// there, and the view's lamps are all known there.
float3 inView(float3 here)
{
    const float4 clip = mul(view.viewProjection, float4(here, 1.0));
    const float2 off = clamp(clip.xy, float2(-clip.w), float2(clip.w)) - clip.xy;
    // How far each of the picture's sides is from here, by the eye's right and up.
    const float2 a = float2(dot(view.viewProjection[0].xyz, view.right.xyz), dot(view.viewProjection[0].xyz, view.up.xyz));
    const float2 b = float2(dot(view.viewProjection[1].xyz, view.right.xyz), dot(view.viewProjection[1].xyz, view.up.xyz));
    const float whole = a.x * b.y - a.y * b.x;
    if (clip.w <= 0.0 || whole == 0.0)
    {
        return here;
    }
    return here + (view.right.xyz * (off.x * b.y - off.y * a.y) + view.up.xyz * (off.y * a.x - off.x * b.x)) / whole;
}

// Adds the lamps' light at a particle `size` wide in the middle of `here`, along
// whose body light spreads by `reach`: its mean from all sides, in color, and how it
// leans to one side, of all colors as one. Taken once for all of
// a particle: a lamp is seldom so near that one side has much more of it than the
// middle. They are the lamps a surface at `here` takes, all of them, so it has to
// be in the view: the clusters name no lamp that reaches nothing of it. Of the `points` each may ask its shadow
// at, all together ask twice as many and one each at the most, shared by what they
// give: so many shadowed lamps cost little more than two, and one that comes into
// reach changes nothing at once.
void addLamps(inout float3 around[4], float3 here, float size, float reach, float points)
{
    if (view.light.clusterGrid.w < 0.5)
    {
        return;
    }
    const uint4 range = ranges[cellOf(mul(view.viewProjection, float4(here, 1.0)), dot(here, view.light.forward.xyz),
                                      view.light.clusterGrid.xyz, view.light.clusterDepth.xy)];
    const Standing standing = closedAt(here);
    const float3 bright = float3(0.2126, 0.7152, 0.0722);
    float3 mean = float3(0.0);
    float3 lean = float3(0.0);
    float whole = 0.0;
    bool hidden = false;
    // Those without a shadow, and what all give; then those with one.
    for (uint each = 0u; each < range.y; ++each)
    {
        const Light lamp = lamps[indices[range.x + each]];
        const float3 toward = lamp.placeRange.xyz - here;
        const float3 given = shinesInto(lamp, standing) * givenBy(lamp, toward, size);
        const float light = dot(given, bright);
        whole += light;
        if (lamp.shadow.y > 0.5)
        {
            hidden = hidden || light > 0.0;
            continue;
        }
        mean += given;
        lean += toward * (light * rsqrt(max(dot(toward, toward), 1e-8)));
    }
    for (uint at = 0u; hidden && at < range.y; ++at)
    {
        const Light lamp = lamps[indices[range.x + at]];
        const float3 toward = lamp.placeRange.xyz - here;
        float3 given =
            lamp.shadow.y > 0.5 ? shinesInto(lamp, standing) * givenBy(lamp, toward, size) : float3(0.0);
        const float light = dot(given, bright);
        if (light <= 0.0)
        {
            continue;
        }
        const float3 way = toward * rsqrt(max(dot(toward, toward), 1e-8));
        given *= reachedBy(lamp, here, way, reach, clamp(2.0 * points * light / whole, 1.0, points));
        mean += given;
        lean += way * dot(given, bright);
    }
    // A quarter of what a face toward a lamp gives back, which is over pi; and
    // twice that toward it.
    lean *= 2.0 / max(dot(mean, bright), 1e-9);
    mean /= 4.0 * 3.14159265;
    around[0] += mean;
    around[1] += mean * lean.x;
    around[2] += mean * lean.y;
    around[3] += mean * lean.z;
}

// How high a particle is, in pixels, from which on some of it is drawn into the
// picture of half the side, and from which on all of it is.
static const float2 kInHalf = float2(128.0, 256.0);

// How much of a lit body's particle that is `tall` of the view's height is drawn at
// half the side. One that covers many pixels has nothing in it that is as fine as
// two of them, and those are what smoke that fills the picture costs; a small one
// keeps every pixel. Between them it is part in the one and part in the other: a
// body's particles are summed, in any order, and so are the two pictures. So none
// changes at once as it comes nearer. The emitter says how much of its large ones may
// be, for a second picture is worth it only where they cover much of the view. The
// processor asks the same (`inHalf`).
float inHalf(Emitter emitter, float tall)
{
    return max(emitter.lit.x - 1.0, 0.0) * smoothstep(kInHalf.x, kInHalf.y, tall * view.lens.w);
}

// The light from around as it goes to the pixels: its mean over a power of two, and
// how much each color leans to +X, +Y and +Z over its own mean, twelve numbers in
// halves; and that power, for beside a fire light is brighter than a half can say.
struct Around
{
    uint4 first;
    uint2 more;
    float power;
}

// The light from around a particle, of the open and of the rooms it is in as one,
// and its lamps': all that is the same at each of its pixels, which are many where
// smoke fills the picture. They only turn it by where they face.
Around aroundAt(float3 here, float size, float reach, float points)
{
    const float4 rooms = roomsAt(here);
    float3 around[4];
    for (int term = 0; term < 4; ++term)
    {
        around[term] = view.light.around[term].rgb * (1.0 - rooms.y - rooms.w);
        if (rooms.y > 0.0)
        {
            around[term] += view.light.rooms[uint(rooms.x)].around[term].rgb * rooms.y;
        }
        if (rooms.w > 0.0)
        {
            around[term] += view.light.rooms[uint(rooms.z)].around[term].rgb * rooms.w;
        }
    }
    addLamps(around, inView(here), size, reach, points);
    const float3 over = 1.0 / max(around[0], float3(1e-9));
    const float3 x = around[1] * over;
    const float3 y = around[2] * over;
    const float3 z = around[3] * over;
    const float most = max(max(around[0].r, around[0].g), max(around[0].b, 1e-9));
    Around made;
    made.power = clamp(ceil(log2(most)), -30.0, 60.0);
    const float3 mean = around[0] * exp2(-made.power);
    made.first = uint4(packHalf2x16(mean.rg), packHalf2x16(float2(mean.b, x.r)), packHalf2x16(x.gb), packHalf2x16(y.rg));
    made.more = uint2(packHalf2x16(float2(y.b, z.r)), packHalf2x16(z.gb));
    return made;
}

// What the air does to what is seen at `placed`, as `Corner` holds it.
float4 airTo(float3 placed)
{
    if (view.air.around.w < 0.5)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float passes = airPasses(view.air, placed);
    return float4(airBefore(view.air, placed, passes), passes);
}

// A corner of a particle's square: where it is across the particle, turned
// about its middle, its texture and its soft edge with it; the cosine and the
// sine of that; and its flipbook's cell, left to right and top to bottom, the
// whole texture where it has none.
struct Square
{
    float2 turned;
    float2 angled;
    float2 uv;
    float2 shape;
}

Square squareOf(Particle particle, uint at, uint2 cells)
{
    const float2 square = float2(float(at & 1u), float(at >> 1u));
    const float angle = unpackHalf2x16ToFloat(particle.cell.w).y;
    const float2 across = square - 0.5;
    const uint frame = particle.cell.x & 0xffffu;
    const float2 cell = float2(float(frame % cells.x), float(frame / cells.x));
    Square made;
    made.angled = float2(cos(angle), sin(angle));
    made.turned = float2(across.x * made.angled.x - across.y * made.angled.y,
                         across.x * made.angled.y + across.y * made.angled.x);
    made.uv = (cell + float2(square.x, 1.0 - square.y)) / float2(cells);
    made.shape = square * 2.0 - 1.0;
    return made;
}

// How many columns and rows an emitter's flipbook has.
uint2 cellsOf(float4 shown)
{
    return max(uint2(shown.zw), uint2(1u));
}

Emitter emitterOf(Particle particle)
{
    const uint row = 16u * (particle.cell.x >> 16u);
    Emitter found;
    found.acceleration = emitters[row];
    found.shown = emitters[row + 1u];
    found.lit = emitters[row + 2u];
    found.wear = emitters[row + 3u];
    found.billows = emitters[row + 4u];
    found.sunken = emitters[row + 5u];
    return found;
}

// Whether an emitter's particles are a part of a lit body: a surface is none,
// nor a streak.
bool isHaze(Emitter emitter)
{
    return emitter.lit.x > 0.5 && emitter.lit.w == 0.0 && emitter.shown.x <= 0.0;
}

// A particle where the simulation put it, its flipbook's cell its own; or,
// for an emitter with a streak, a ribbon through where it was over its last
// moments.
[shader("vertex")]
Corner vs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Particle particle = particles[instance];
    const Emitter emitter = emitterOf(particle);
    const float3 here = particle.placeSize.xyz;
    const float size = particle.placeSize.w;
    const uint at = kCorners[vertex % 6];
    Corner corner;
    corner.color = particle.color;
    corner.soft = max(0.5 * size, 1e-4);
    corner.body = float4(0.0);
    corner.across = float3(0.0);
    corner.lit = float3(0.0);
    corner.angled = float2(1.0, 0.0);
    corner.around = uint4(0u);
    corner.aroundMore = uint3(0u);
    corner.worn = float4(0.0, 0.0, 0.0, -1.0);
    corner.gone = float4(0.0, 1.0, 0.0, emitter.wear.w);
    corner.sunken = float4(0.0);
    corner.sunward = float3(0.0);
    const float streak = emitter.shown.x;
    if (streak > 0.0)
    {
        // A streak: its segments through where it was over its last
        // `streak` seconds (none before its birth), facing the eye, its
        // size across at its head narrowing to nothing.
        const float3 velocity = particle.velocityThrough.xyz;
        // How long ago it was born, at least.
        float past = particle.velocityThrough.w * emitter.shown.y;
        past = min(past, kMostSlowed / max(emitter.acceleration.w, 1e-3));
        const uint joint = vertex / 6u + (at >> 1u);
        const float step = streak / float(kStreakSegments);
        const float back = step * float(joint);
        const float3 there = here - cameIn(emitter.acceleration, velocity, min(back, past));
        // The way it ran there; at its head, where it goes next.
        const float3 runs = cameIn(emitter.acceleration, velocity, min(back + step, past)) - cameIn(emitter.acceleration, velocity, min(back - step, past));
        const float3 toEye = view.lens.y > 0.5 ? cross(view.right.xyz, view.up.xyz) : -there;
        float3 across = cross(runs, toEye);
        across = dot(across, across) > 1e-12 ? normalize(across) : view.up.xyz;
        const float side = float(at & 1u) - 0.5;
        const float width = size * (1.0 - float(joint) / float(kStreakSegments));
        corner.uv = float2(float(joint) / float(kStreakSegments), float(at & 1u));
        corner.shape = float2(0.0, side * 2.0);
        const float3 edge = there + across * (side * width);
        corner.placed = edge;
        corner.air = airTo(edge);
        corner.position = mul(view.viewProjection, float4(edge, 1.0));
        return corner;
    }
    // Its flipbook's columns, for its wear too.
    const uint2 cells = cellsOf(emitter.shown);
    const Square square = squareOf(particle, at, cells);
    corner.angled = square.angled;
    corner.uv = square.uv;
    corner.shape = square.shape;
    const float2 turned = square.turned;
    const float3 placed = here + (view.right.xyz * turned.x + view.up.xyz * turned.y) * size;
    corner.placed = placed;
    corner.air = airTo(placed);
    corner.position = mul(view.viewProjection, float4(placed, 1.0));
    if (emitter.wear.z > 0.0)
    {
        const float wear = wearOf(particle, emitter);
        corner.worn = float4(placed * emitter.wear.z + emitter.billows.xyz, wear);
        corner.gone.xy = float2(emitter.billows.w, float(cells.x));
        // Where it is worn away is asked of the noise, not of the mean.
        corner.color.a = min(corner.color.a / max(wornTo(wear), 1e-3), 1.0);
    }
    if (emitter.lit.x > 0.5)
    {
        const uint body = particle.cell.y;
        const float share = 2.0 * signedByte(body, 3u);
        corner.across = 2.0 * (view.right.xyz * turned.x + view.up.xyz * turned.y);
        corner.body =
            float4(1.25 * float3(signedByte(body, 0u), signedByte(body, 1u), signedByte(body, 2u)), share);
        corner.gone.z = emitter.lit.z;
        // The body's shade counts its puffs as opaque particles are thick.
        const float puffs = emitter.lit.w > 0.0 && emitter.wear.w == 0.0 ? emitter.lit.y : emitter.wear.w;
        const float thicker = puffs > 0.0 ? puffs / kColored : 1.0;
        const float reach = share > 0.0 ? 0.5 * kSpreads * size / share : 0.5 * size;
        // How much of the picture's height it takes.
        const float tall =
            abs(mul(view.viewProjection, float4(view.up.xyz * size, 0.0)).y) / max(2.0 * corner.position.w, 1e-3);
        float reached = sunAbout(placed, reach, clamp(tall * kPointsATall, 1.0, kSunPoints), here.y - 0.5 * size);
        // The far land's shadow is soft over meters: once a corner is enough. One
        // under the ground is not seen, and passes on the light that the ground has.
        if (view.light.landSun.w > 0.5)
        {
            const float2 at = view.light.land.xy + placed.xz * view.light.land.z;
            const float high = max(view.light.land.w + placed.y, landAt(landHeights, at));
            reached *= view.light.landSun.z * leftByLand(landMap, at, high, view.light.landSun.xy);
        }
        // A triangle's pixels read its first corner's.
        if (vertex % 3u == 0u)
        {
            const Around around = aroundAt(here, size, reach, clamp(tall * kPointsATall, 1.0, kLampPoints));
            corner.around = around.first;
            corner.aroundMore = uint3(around.more, packHalf2x16(float2(inHalf(emitter, tall), around.power)));
        }
        corner.sunken = float4(mul(sunAcross(), emitter.sunken.xyz), emitter.sunken.w);
        corner.sunward = mul(sunAcross(), placed);
        corner.lit = float3(reached, exp(-thicker * max(unpackHalf2x16ToFloat(particle.cell.z).y, 0.0)), 1.0 + emitter.lit.w);
    }
    return corner;
}

// The ribbons: two triangles between each point and the next, each
// point's edges across the way the ribbon runs there (from the point
// before it to the one after) and the way to the eye, half its width each
// side.
[shader("vertex")]
Corner ribbon(uint vertex : SV_VulkanVertexID)
{
    // Corners of a segment: its first point's two edges, then its next's.
    const uint at = kCorners[vertex % 6];
    const uint first = drawnRibbon.range.x;
    const uint last = drawnRibbon.range.x + drawnRibbon.range.y - 1u;
    const uint index = first + vertex / 6u + (at >> 1u);
    const Point node = points[index];
    const float3 runs = points[min(index + 1u, last)].placeWidth.xyz - points[max(index, first + 1u) - 1u].placeWidth.xyz;
    // The way to the eye: back along a flat view's forward, else from the
    // point to the eye.
    const float3 toEye = view.lens.y > 0.5 ? cross(view.right.xyz, view.up.xyz) : -node.placeWidth.xyz;
    float3 across = cross(runs, toEye);
    across = dot(across, across) > 1e-12 ? normalize(across) : view.right.xyz;
    const float side = float(at & 1u) - 0.5;
    Corner corner;
    corner.uv = float2(node.along.x, float(at & 1u));
    corner.color = node.color;
    corner.soft = max(0.5 * node.placeWidth.w, 1e-4);
    corner.shape = float2(0.0, side * 2.0);
    corner.placed = node.placeWidth.xyz + across * (side * node.placeWidth.w);
    corner.air = airTo(corner.placed);
    corner.position = mul(view.viewProjection, float4(corner.placed, 1.0));
    corner.body = float4(0.0);
    corner.across = float3(0.0);
    corner.lit = float3(0.0);
    corner.angled = float2(1.0, 0.0);
    corner.around = uint4(0u);
    corner.aroundMore = uint3(0u);
    corner.worn = float4(0.0, 0.0, 0.0, -1.0);
    corner.gone = float4(0.0);
    corner.sunken = float4(0.0);
    corner.sunward = float3(0.0);
    return corner;
}

// How much of its own roundness a lit particle shows beside its body's.
static const float kOwnRound = 0.4;
// The sun's light through a body, by how thick the body is along the eye's
// way: followed through a plume, dust and clouds from every side of the sun.
// Light keeps its way through thin steam, and loses it in thick (Henyey and
// Greenstein's g to the power of one, and one more for each `kWidens` of
// thickness and each `kWidensDeep` of depth toward the sun): so against the sun
// the thin places shine, and with it behind the eye the thick ones do. More
// comes out of the side that faces the sun, and less the deeper it lies.
// `kThickOfDrawn` is how thick a body so opaque is.
static const float kThickOfDrawn = 1.35;
static const float kAheadWay = 0.75;
static const float kWidens = 7.77;
static const float kWidensDeep = 11.9;
static const float kFills = 0.86;
static const float kLostDeeper = 0.057;
static const float kGives = 1.54;
static const float kSided = 0.58;
// How thick a body is that shows its particles' color as it is given: one
// opaque particle's. What a smoke takes of the light it takes at every turn, so
// thin places keep more of it than their color says and thick ones less, by the
// root of how much thicker they are: followed through a plume with soot in it.
static const float kColored = 5.28;

// A body's picture as the sun sees it: texels a side, bodies a side.
static const float kSunSide = 128.0;
static const float kSunBodies = 2.0;
// How many of its texels past a particle know of it: more than a cell is across.
static const float kSunSkirt = 1.5;
// Where on a round particle's face the eye sees most of, in its radius.
static const float kSeenOn = 0.7;
// The light behind a body comes on through it, the less the thicker it is: nine
// tenths of it through one opaque particle, half through a body of twelve.
static const float kComesThrough = 2.3;
static const float kHeldBack = 3.4;

// The share of the sun's illuminance a body gives toward the eye from a place
// `deep` in it toward the sun, `thick` along the eye's way, as a white card's
// would be over pi: light comes on through steam forward, and spreads the more
// the deeper it has gone, both ways. `ahead` is how far the eye looks into the
// sun, and `faces` how far the place faces it. Followed through three plumes
// from seven sides.
float sunThrough(float thick, float deep, float ahead, float faces)
{
    const float way = pow(kAheadWay, 1.0 + deep / kWidensDeep + thick / kWidens);
    const float scattered = (1.0 - way * way) / (12.5663706 * pow(max(1.0 + way * way - 2.0 * way * ahead, 1e-4), 1.5));
    return kGives * scattered * (1.0 - exp(-thick / kFills)) * (1.0 + kSided * faces) * exp(-kLostDeeper * deep);
}

// Two ways across the one to the sun, as its shadows and its map have them.
float3x3 sunAcross()
{
    const float3 toSun = view.light.toSun.xyz;
    const float3 beside =
        normalize(abs(toSun.y) < 0.9 ? cross(toSun, float3(0.0, 1.0, 0.0)) : cross(toSun, float3(1.0, 0.0, 0.0)));
    return float3x3(beside, cross(beside, toSun), toSun);
}

// How deep `sunward` lies in its body toward the sun, in free paths of light.
float sunDeep(float3 sunward, float4 sunken, float channel)
{
    if (sunken.w <= 0.0)
    {
        return 0.0;
    }
    const float3 seen = sunward - sunken.xyz;
    const float2 half = 0.5 / kSunSide;
    const float2 within = clamp(seen.xy / sunken.w + 0.5, half, 1.0 - half);
    const float2 at = (float2(float(uint(channel) & 1u), float(uint(channel) >> 1u)) + within) / kSunBodies;
    const float2 ends = sunBounds.SampleLevel(billowsSampler, at, 0.0).xy;
    // What many thick puffs add up to is not finite there.
    const float4 steps = min(sunSteps.SampleLevel(billowsSampler, at, 0.0), float4(kThickest));
    // Four straight pieces, one after the other.
    const float down = clamp((ends.x - seen.z) / max(ends.x + ends.y, 1e-3), 0.0, 1.0) * 4.0;
    const float4 taken = clamp(float4(down, down - 1.0, down - 2.0, down - 3.0), 0.0, 1.0);
    return dot(taken, float4(steps.x, steps.yzw - steps.xyz));
}

// The most the map may tell, for what thousands of thick ones add up to is not
// finite there.
static const float kThickest = 10000.0;

// The lit bodies in a row of `thicknessMap`.
static const float kThickBodies = 2.0;

// How many cells a body's square has in the two pictures. That of the ends is
// coarse, for a puff's rim must not show in where the body begins: read between
// its cells, the two run smoothly over many puffs.
static const float2 kThickCells = float2(384.0, 216.0);
static const float2 kEndsCells = float2(64.0, 36.0);

// Where a picture of so many `cells` a body has a place of the view, from nought to
// one across and down: of its own square alone, whose neighbors are other bodies'.
float2 squareAt(float2 within, uint channel, float2 cells)
{
    const float2 half = 0.5 / cells;
    return (float2(float(channel & 1u), float(channel >> 1u)) + clamp(within, half, 1.0 - half)) / kThickBodies;
}

// Where the view has `placed`, from nought to one across and down.
float2 withinView(float3 placed)
{
    const float4 clip = mul(view.viewProjection, float4(placed, 1.0));
    return float2(0.5, 0.5) + float2(0.5, -0.5) * clip.xy / clip.w;
}

// How thick a body is over all of the eye's way where `placed` is seen.
float thickAt(float3 placed, uint channel)
{
    const float2 at = squareAt(withinView(placed), channel, kThickCells);
    return min(wholeMap.SampleLevel(billowsSampler, at, 0.0).x, kThickest);
}

// The thickest that is told apart before a place: past it nothing is seen of it,
// and what is left holds its color.
static const float kUnseen = 8.0;

// How much the thickness down to each of a body's four places counts before a place
// `ahead` of the eye, where it begins and ends at `ends`: by a line between each of
// them and the next.
float4 countsTo(float2 ends, float ahead)
{
    const float down = clamp((ahead + ends.x) / max(ends.x + ends.y, 1e-3), 0.0, 1.0) * 4.0;
    const float4 taken = clamp(float4(down, down - 1.0, down - 2.0, down - 3.0), 0.0, 1.0);
    return taken - float4(taken.yzw, 0.0);
}

// Where a body begins and ends, seen at `within` the view.
float2 endsAt(float2 within, uint channel)
{
    return wayEnds.SampleLevel(billowsSampler, squareAt(within, channel, kEndsCells), 0.0).xy;
}

float4 countsBefore(float2 within, uint channel, float ahead)
{
    return countsTo(endsAt(within, channel), ahead);
}

// How much is seen of a place `ahead` of the eye, where `placed` is seen, past what
// of a body lies before it. It is the mean of what is seen in the four cells about
// it, and not what is seen past their mean: beside a thick puff's rim half is seen,
// and not nothing.
float seenBy(float3 placed, uint channel, float ahead)
{
    const float2 within = withinView(placed);
    const float4 counts = countsBefore(within, channel, ahead);
    const float2 cell = squareAt(within, channel, kThickCells) * kThickBodies * kThickCells - 0.5;
    const int2 from = int2(cell);
    const float2 between = cell - float2(from);
    float4 seen;
    for (int each = 0; each < 4; ++each)
    {
        const float4 steps = thicknessMap.Load(int3(from + int2(each & 1, each >> 1), 0));
        seen[each] = exp(-min(dot(min(steps, float4(kThickest)), counts), kUnseen));
    }
    const float2 columns = lerp(seen.xz, seen.yw, between.x);
    return lerp(columns.x, columns.y, between.y);
}

// The same for a body's own particle, which shares a pixel with the others by it:
// there only how much more is seen of one than of the next tells, and not how much.
// Past the mean thickness of the four cells that runs evenly from cell to cell. The
// mean of what is seen leaps next to a cell that hides it, and draws the cell's edge.
// Where the nearest ones end, all that is left may lie past `kUnseen`. There too the
// nearer has to outweigh the farther, or a bright one far behind shows through the
// dark ones before it: the share goes on falling, as fast at first and ever slower
// then, and ends half as far down again, where 16 bits still hold a color.
float seenAmong(float3 placed, uint channel, float ahead)
{
    const float2 within = withinView(placed);
    const float4 steps = thicknessMap.SampleLevel(billowsSampler, squareAt(within, channel, kThickCells), 0.0);
    const float before = dot(min(steps, float4(kThickest)), countsBefore(within, channel, ahead));
    const float past = max(before - kUnseen, 0.0);
    return exp(-(min(before, kUnseen) + past / (1.0 + past / (0.5 * kUnseen))));
}

// What of a particle that is no part of a lit body is seen past the smoke before
// it. A body that ends nearer than it lies over it whole, laid down after it.
float seenPast(Corner corner)
{
    const float ahead = view.lens.x / corner.position.z;
    float seen = 1.0;
    for (uint channel = 0u; channel < 4u; ++channel)
    {
        if (ahead <= view.bodyFar[channel])
        {
            seen *= seenBy(corner.placed, channel, ahead);
        }
    }
    return seen;
}

// What the light from around a particle gives a place in its body: the share `open`
// of it straight, from about `way`, which is as long as that share at most; and of the share `shut`
// what comes through the body, from all sides.
//
// The four terms are the light's mean and how it leans to one side. Added up
// straight they fall below nought on the side away from a light that comes from
// one side alone, in one channel sooner than in the next: cut off there, what is
// left of warm light is pure red. So the lean goes into a curve of the same mean
// and the same lean that never does (Geomerics, "Reconstructing Diffuse Lighting
// from Spherical Harmonic Data"): light from one point gives four times its mean
// toward it, as a face's cosine does, and none away from it.
//
// With `h` half the lean over the mean and `x` how far a place faces the light,
// nought to one, the curve is (1 - h) / (1 + h) + 4 h x^(1 + 2 h) of the mean.
// Its power is read off x, x^2 and x^3, where h is 0, 1/2 and 1: this runs at
// each pixel of each layer of smoke, and a power costs what all the rest does.
// It is within 0.03 of the mean of the true one, and still never below nought.
float3 facing(Corner corner, float3 way, float open, float shut)
{
    const float2 second = unpackHalf2x16ToFloat(corner.around.y);
    const float2 third = unpackHalf2x16ToFloat(corner.around.z);
    const float2 fourth = unpackHalf2x16ToFloat(corner.around.w);
    const float2 fifth = unpackHalf2x16ToFloat(corner.aroundMore.x);
    const float2 sixth = unpackHalf2x16ToFloat(corner.aroundMore.y);
    const float3 mean =
        float3(unpackHalf2x16ToFloat(corner.around.x), second.x) * exp2(unpackHalf2x16ToFloat(corner.aroundMore.z).y);
    const float3 alongX = float3(second.y, third);
    const float3 alongY = float3(fourth, fifth.x);
    const float3 alongZ = float3(fifth.y, sixth);
    const float3 toward = alongX * way.x + alongY * way.y + alongZ * way.z;
    const float3 square = (alongX * alongX + alongY * alongY + alongZ * alongZ) * dot(way, way);
    const float3 over = rsqrt(max(square, float3(1e-18)));
    const float3 h = min(0.5 * square * over / max(open, 1e-6), float3(1.0));
    const float3 x = clamp(0.5 + 0.5 * toward * over, 0.0, 1.0);
    const float3 power = x * ((1.0 - h) * (1.0 - 2.0 * h) + x * (4.0 * h * (1.0 - h) + x * h * (2.0 * h - 1.0)));
    const float3 straight = open * max((1.0 - h) / (1.0 + h) + 4.0 * h * power, float3(0.0));
    return mean * (straight + kFromAll * shut);
}

// What of the sun's light a body keeps from a leaf or a stone in it, or past it, each
// free path: six tenths over one opaque particle, as its shadow on the ground has it.
static const float kShadesDeeper = 0.9163 / kColored;

// The light a white particle gives back toward the eye, in physical units: the
// sun's through its body, by how thick that is here; and the sky's and the
// ground's from all around, or that of the rooms it is in. `bent` is the normal
// its material's texture gives, in the particle's own axes (right, up, and
// toward the eye); a ball's where it has none. A `surface` is no steam: `beyond`
// of the light on its one side comes out of the other, as of a thin leaf, and of its
// effect's steam it takes the shade alone.
float3 lightOn(Corner corner, float3 bent, float thick, bool surface, float beyond)
{
    const float away = max(length(corner.placed), 1e-6);
    const float3 toEye = corner.placed / -away;
    float3 round = corner.across + toEye * sqrt(max(1.0 - dot(corner.across, corner.across), 0.0));
    if ((material.flags.x & 8u) != 0u)
    {
        const float3 right = view.right.xyz * corner.angled.x + view.up.xyz * corner.angled.y;
        const float3 up = view.up.xyz * corner.angled.x - view.right.xyz * corner.angled.y;
        round = normalize(right * bent.x + up * bent.y + toEye * bent.z);
    }
    // Its creases show where it stands alone. In a body thicker than one
    // opaque particle light goes about for longer than a crease is wide, and
    // comes out as if there were none: there it is a face toward the eye.
    const float alone = kColored / max(thick, kColored);
    const float own = alone * alone;
    // In a body it is where this very point is across it that counts, and not
    // the particle's middle: all that is seen at a pixel then faces one way,
    // whichever particle it is of, and none shows as a disc of its own.
    const float3 faces =
        corner.body.xyz + corner.across * (corner.body.w * (1.0 - own)) + kOwnRound * lerp(toEye, round, own);
    const float3 normal = faces / max(length(faces), 1e-3);
    const float3 toSun = view.light.toSun.xyz;
    // A leaf or a stone gives back what falls on its face, as a matte model
    // does, and a leaf some of what falls on its back.
    const float faced = dot(normal, toSun);
    // The place of the particle's face that most of the light comes from: on the
    // eye's way before the particle, so by any three ways the same share nearer.
    const float before = kSeenOn * corner.soft * sqrt(max(1.0 - dot(corner.shape, corner.shape), 0.0));
    const float3 face = corner.sunward * (1.0 - before / away);
    const float deep = sunDeep(face, corner.sunken, corner.gone.z);
    const float given = surface ? (max(faced, 0.0) * (1.0 - beyond) + max(-faced, 0.0) * beyond) / 3.14159265 *
                                      exp(-kShadesDeeper * deep)
                                : sunThrough(thick, deep, -dot(toEye, toSun), faced);
    const float3 sun = view.light.sun.rgb * (given * corner.lit.x);
    // In a body what lies behind it, as the eye sees it, shines on through: the
    // rest is what falls on its face.
    const float through = surface ? 0.0 : min(kComesThrough / (1.0 + thick / kHeldBack), 1.0);
    const float open = corner.lit.y * (1.0 - through);
    const float3 way = normal * (open * (1.0 - 2.0 * beyond)) - toEye * through;
    const float shut = 1.0 - through - open;
    return sun + facing(corner, way, open + through, shut);
}

// How much of a noise is left where a pixel is `wide` of its texels and its
// billows are `across` of them: none before they are smaller than a pixel.
float seenOf(float wide, float across)
{
    return 1.0 - smoothstep(0.25, 0.75, wide / across);
}

// How many texels wide the picture is that tells how near a texture's outline is:
// from there inward a puff gets thick within half a texel of it. A thick one so ends
// over some 6 hundredths of its radius. With 32 it was half of that, a pixel or two,
// and a plume's outline looked like torn paper. As the air eats a puff the picture
// gets coarser yet, to 2 texels at the end, when no outline of its own is left.
static const float kOutlineCells = 8.0;

// How thick a puff is here, one at its middle: a ball's, and nought at its
// texture's own outline, which its smaller pictures tell how near it is. They
// are the smaller the more is worn, so an old puff's outline is a softer one yet.
float thickness(Corner corner)
{
    float inside = 1.0;
    if ((material.flags.x & 1u) != 0u)
    {
        uint width;
        uint height;
        uint levels;
        baseTexture.GetDimensions(0u, width, height, levels);
        const float across = float(width) * abs(material.baseMap.x) / corner.gone.y;
        const float level = max(log2(across / kOutlineCells) + 2.0 * corner.worn.w, 0.0);
        const float covers = baseTexture.SampleLevel(baseSampler, corner.uv * material.baseMap.xy + material.baseMap.zw, level).a;
        inside = clamp(2.0 * covers - 1.0, 0.0, 1.0);
    }
    return sqrt(max(1.0 - dot(corner.shape, corner.shape) / 1.04, 0.0) * inside);
}

// How thick a puff is once the air has eaten most of it, in free paths of
// light through its middle; a young one is as thick as its emitter says.
static const float kWornPuff = 2.7;

// How deep the air has mixed into what is left of a puff from its rim, as twice
// its share of the radius: over so much of the way in it goes from none to as dense
// as inside. The inside is the denser for it, by so much that a puff holds as much
// as one that is whole at once.
static const float kSkin = 0.2;
static const float kSkinned = 1.4111;

// What the air has left of a puff that covers `alpha` here, in thicknesses of a
// whole one: its own less what the billows' noise takes of it. The rim goes
// first, and where the noise is thin; every particle asks the same noise at the
// same place, so a tear runs through the whole plume. What is left is a smaller
// ball and not a flatter one, with a skin of its own.
float leftOf(Corner corner, float alpha, float wide)
{
    if (alpha <= 0.0)
    {
        return 0.0;
    }
    const float4 great = billowsTexture.SampleLevel(billowsSampler, corner.worn.xyz, 0.0);
    const float3 bent = 1.5 * corner.worn.xyz + float3(0.37, 0.11 - corner.gone.x, 0.71) +
                        (great.w - 0.5) * float3(0.12, 0.12, -0.12);
    const float4 small = billowsTexture.SampleLevel(billowsSampler, bent, 0.0);
    const float noise = 0.5 * (great.x - 0.5) * seenOf(wide, 16.0) + 0.32 * (small.y - 0.5) * seenOf(wide * 1.5, 8.0) +
                        0.18 * (small.z - 0.5) * seenOf(wide * 1.5, 4.0);
    const float thin = 1.0 - clamp(noise * 1.7 + 0.5, 0.0, 1.0);
    const float wear = corner.worn.w;
    const float thick = alpha * thickness(corner);
    const float taken = (0.18 + 1.15 * wear) * thin + 0.4 * wear * wear;
    const float past = max(thick * thick - taken * taken, 0.0);
    const float skin = kSkin * max(1.0 - taken * taken, 1e-3);
    return kSkinned * past * sqrt(past) / (past + skin);
}

// The depth at a pixel, held to the depth's sides: a canvas's is one texel.
float depthAt(int2 pixel)
{
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    return depth.Load(int3(min(pixel, int2(int(width), int(height)) - 1), 0));
}

// A particle's or a ribbon's color times its material's color, a
// constant plus a constant times its texture's, standing as it is whatever
// the exposure, as an unlit model's does; soft at its edges (a particle a
// disc, a ribbon along its sides) where the texture's alpha does not shape
// it; its material's emission added, a constant plus a constant times its
// emission texture's, in physical units times the exposure the device
// holds, one on a canvas. Hidden behind the depth it is given, and
// faded where it meets it across half its size, so it never cuts a hard
// line through the surface behind; a canvas gives a depth of nought, the
// farthest, and nothing is hidden or faded. Written premultiplied, so its
// emission adds even where it covers nothing; or, for a material that
// multiplies, what multiplies what is behind.
float4 shownOf(Corner corner, float there)
{
    const float4 sampled = baseTexture.Sample(baseSampler, corner.uv * material.baseMap.xy + material.baseMap.zw);
    const float3 glowing =
        emissionTexture.Sample(emissionSampler, corner.uv * material.emissionMap.xy + material.emissionMap.zw).rgb;
    float3 bent =
        normalTexture.Sample(normalSampler, corner.uv * material.normalMap.xy + material.normalMap.zw).xyz * 2.0 - 1.0;
    bent.xy *= asfloat(material.flags.y);
    // How many of the noise's texels a pixel is.
    const float wide = 64.0 * length(fwidth(corner.worn.xyz));
    // How much of its radius a pixel is.
    const float across = length(fwidth(corner.shape));
    // Behind the depth it is given (reversed-Z: nearer is greater), hidden,
    // once its textures are sampled; nearer, faded in over half its size.
    // The sky is never in front. A material drawn over everything (flag four,
    // a line's) is neither hidden nor faded: the depth is taken as
    // the farthest.
    const bool over = (material.flags.x & 4u) != 0u;
    const float behind = over ? 0.0 : there;
    if (corner.position.z < behind)
    {
        discard;
    }
    const float fade =
        behind > 0.0 ? clamp((view.lens.x / behind - view.lens.x / corner.position.z) / corner.soft, 0.0, 1.0) : 1.0;
    const bool shaped = (material.flags.x & 1u) != 0u;
    const float4 tinted = material.color + material.colorTexture * sampled;
    float disc = shaped ? sampled.a : 1.0 - smoothstep(0.5, 1.0, length(corner.shape));
    float kept = shaped ? 1.0 : disc;
    // How thick a whole puff is by now, and what is left of all of them.
    const bool matter = corner.gone.w > 0.0;
    float whole = corner.gone.w;
    float fades = 1.0;
    if (corner.worn.w >= 0.0)
    {
        const float wear = corner.worn.w;
        const float left = leftOf(corner, disc, wide);
        fades = 1.0 - wear * wear * wear;
        whole = lerp(whole, min(whole, kWornPuff), clamp((wear - 0.25) / 0.6, 0.0, 1.0));
        kept *= left / max(disc, 1e-4);
        disc = left;
    }
    float3 color = corner.color.rgb * tinted.rgb;
    float opacity = clamp(tinted.a * corner.color.a * kept * fade, 0.0, 1.0);
    // Of smoke the particle's opacity is how much of a whole puff there is, and
    // the rest its shape. It hides as much as so much of it does, and is lit by
    // that same number: nothing is read back out of how much it hides. From a
    // ball's rim inward the way through it grows as the root of how far in that
    // is, so its rim is some 2.6 of its radius wide over the square of how thick
    // it is; none is drawn narrower than a pixel.
    const float full = whole * corner.color.a;
    const float shape = max(tinted.a * kept, 0.0);
    float shines = corner.color.a * disc;
    if (matter)
    {
        const float finest = 1.6 / sqrt(max(across, 1e-4));
        const float dense = min(full, finest);
        opacity = (1.0 - exp(-dense * shape)) * fades * fade;
        // Smoke stands in its own light as in that from behind it. What hides
        // nothing does not: a spark shines by how much of it there is.
        const float alone = corner.worn.w < 0.0 ? shines : corner.color.a * (1.0 - exp(-min(whole, finest) * disc)) * fades;
        shines = lerp(alone, (1.0 - exp(-dense * disc)) * fades, clamp(material.color.a + material.colorTexture.a, 0.0, 1.0));
    }
    // Where light falls on it, its color is what it gives back of it. Where
    // nothing of it is left that color is not seen, and not worked out: smoke
    // lies in many layers, and much of each is eaten.
    if (corner.lit.z > 0.5 && opacity > 0.0)
    {
        // One alone is as thick as it is drawn, and so is a surface: what
        // lies before or behind it is no part of it.
        const bool surface = corner.lit.z > 1.5;
        const float drawn = matter ? full * shape : kThickOfDrawn * -log(1.0 - min(opacity, 0.98));
        const float thick = surface ? drawn : max(thickAt(corner.placed, uint(corner.gone.z)), drawn);
        // What is brighter than white takes nothing: that light is on top.
        // The particle's color is what is in the air, the material's what
        // the surface looks like: that one is as it is however thick.
        const float3 air = corner.color.rgb;
        const float over = max(max(max(air.r, air.g), air.b), 1.0);
        const float3 taken = over * pow(max(air / over, float3(1e-4)), float3(sqrt(thick / kColored)));
        const float3 left = tinted.rgb * (surface ? air : taken);
        color = bounded(left * lightOn(corner, bent, thick, surface, max(corner.lit.z - 2.0, 0.0)) * exposure[0].value.y);
    }
    // Seen through the air: what arrives of it, and the air's own light
    // before what it covers. What multiplies does so less, for the air in
    // front of it is not multiplied.
    const float passes = corner.air.w;
    if ((material.flags.x & 2u) != 0u)
    {
        return float4(lerp(float3(1.0), color * opacity + float3(1.0 - opacity), passes), opacity);
    }
    // Its emission in physical units, over the coverage alone: a material
    // of no opacity only adds its light.
    const float3 glow = (material.emission.rgb + material.emissionTexture.rgb * glowing) *
                        (shines * fade * exposure[0].value.y);
    const float3 before = corner.air.rgb * exposure[0].value.y;
    return float4(bounded(bounded(color * opacity + glow) * passes + before * opacity), opacity);
}

[shader("fragment")]
float4 fs(Corner corner) : SV_Target0
{
    const float4 shown = shownOf(corner, depthAt(int2(corner.position.xy)));
    // What is drawn over everything is dimmed by nothing, and ribbons lie behind
    // all smoke.
    if (!any(view.bodyFar > 0.0) || (material.flags.x & 4u) != 0u || corner.gone.y == 0.0)
    {
        return shown;
    }
    const float seen = seenPast(corner);
    return (material.flags.x & 2u) != 0u ? float4(lerp(float3(1.0), shown.rgb, seen), shown.a * seen) : shown * seen;
}

// All weights are this many times the share that is seen. `put` divides by their sum,
// so it changes no color, but the least of them, some millionths, keep theirs in 16
// bits.
static const float kWeighed = 8.0;

// The most light one of them adds to the sum, held by its hue: four of the brightest
// still add up to what 16 bits hold. Past that one channel ends before the next, and
// fire turns pure red.
static const float kMostSeen = kMostLight / (4.0 * kWeighed);

struct Weighed
{
    float4 light : SV_Target0;
    float thick : SV_Target1;
}

// A lit body's particle, by how much of it is seen past what of the body lies
// before it: before the middle of its nearer half, for it lies in the others. In
// any order: two that pass each other change nothing at once.
Weighed weighed(Corner corner, float there, float share)
{
    const float4 shown = shownOf(corner, there);
    const float inside = sqrt(max(1.0 - dot(corner.shape, corner.shape), 0.0));
    const float ahead = view.lens.x / corner.position.z - 0.5 * corner.soft * inside;
    Weighed made;
    made.thick = -log(1.0 - min(shown.a, 0.9999));
    // A quarter of what lies before that place is its own, which `shownOf` has
    // counted: taken twice, a thick one would weigh less than a rim before it.
    const float seen = min(seenAmong(corner.placed, uint(corner.gone.z), ahead) * exp(0.25 * made.thick), 1.0);
    const float3 light = shown.rgb * seen;
    const float brightest = max(max(light.r, light.g), max(light.b, kMostSeen));
    made.light = float4(light * (kMostSeen / brightest), shown.a * seen) * (kWeighed * share);
    made.thick *= share;
    return made;
}

[shader("fragment")]
Weighed weigh(Corner corner)
{
    return weighed(corner, depthAt(int2(corner.position.xy)), 1.0 - unpackHalf2x16ToFloat(corner.aroundMore.z).x);
}

// The depth a pixel of the half picture goes by: that of the odd one out of its
// four, for what the others see its neighbors have too. So a hole of a pixel is met,
// and a wire. Of two near and two far ones it is the farthest here and the nearest
// there, so that no line goes by one kind alone for more than three.
float depthOfCell(int2 cell)
{
    const int2 at = cell * 2;
    const float4 four =
        float4(depthAt(at), depthAt(at + int2(1, 0)), depthAt(at + int2(0, 1)), depthAt(at + int2(1, 1)));
    const float nearest = max(max(four.x, four.y), max(four.z, four.w));
    const float farthest = min(min(four.x, four.y), min(four.z, four.w));
    // The sky a thousand times as far as the nearest is no farther than any land.
    const float4 away = nearest / max(four, 1e-3 * nearest + 1e-9);
    const float past = dot(float4(away > 0.5 * (1.0 + nearest / max(farthest, 1e-3 * nearest + 1e-9))), float4(1.0));
    const bool far = past == 2.0 ? ((cell.x ^ (cell.y >> 1)) & 1) != 0 : past < 2.0;
    return far ? farthest : nearest;
}

[shader("fragment")]
Weighed weighHalf(Corner corner)
{
    return weighed(corner, depthOfCell(int2(corner.position.xy)), unpackHalf2x16ToFloat(corner.aroundMore.z).x);
}

// The whole view, by one triangle.
[shader("vertex")]
float4 putVs(uint vertex : SV_VulkanVertexID) : SV_Position
{
    return float4(float(vertex & 1u) * 4.0 - 1.0, float(vertex >> 1u) * 4.0 - 1.0, 0.5, 1.0);
}

// The same with where in the view a pixel is, from its upper left; and the body's
// channel, which the draw's first instance is.
struct PutCorner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 within;
    [[vk::location(1)]] nointerpolation uint channel;
}

[shader("vertex")]
PutCorner putHalfVs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const float2 at = float2(float(vertex & 1u), float(vertex >> 1u)) * 2.0;
    return PutCorner(float4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, 0.5, 1.0), at, instance);
}

// A body over what is behind it: the mean of its particles' light by what is seen
// of each, and as much hidden as they are thick together.
float4 laid(float4 light, float thick)
{
    const float hidden = 1.0 - exp(-min(thick, kThickest));
    // What many bright ones add up to is not finite there.
    return light.a > 0.0 ? float4(bounded(light.rgb / light.a) * hidden, hidden) : float4(0.0);
}

[shader("fragment")]
float4 put(float4 position : SV_Position) : SV_Target0
{
    const int3 texel = int3(int2(position.xy), 0);
    return laid(weighedLight.Load(texel), weighedThick.Load(texel).x);
}

// How much of a body lies before what is behind it, at that depth, its places'
// `steps` and `ends` being those there.
float beforeAll(float there, float4 steps, float2 ends)
{
    return dot(steps, countsTo(ends, view.lens.x / max(there, 1e-9)));
}

// How much of a body two pixels differ by in what lies before them, for the farther
// to count half of the nearer; and the least that is told from none.
static const float kAlike = 0.02;
// What a pixel of the half picture may be taken for at most, in times itself.
static const float kMostOver = 8.0;
// What those a step farther out count against the four about a pixel, and how much
// of the four must be alike for them not to be asked.
static const float kFartherOut = 0.1;
static const float kEnoughAlike = 0.05;

// The half picture about a pixel, as it is gathered.
struct Halves
{
    float4 light;
    float thick;
    float whole;
}

// Adds a pixel of the half picture to it, one that `counts` so much by where it is,
// by how much of the body lies before what it went by, against `before` here.
void addHalf(inout Halves halves, int2 cell, float counts, float before, float4 steps, float2 ends)
{
    const float its = beforeAll(depthOfCell(cell), steps, ends);
    const float alike = counts / (kAlike + abs(before - its));
    const float taken = alike * min((before + kAlike) / (its + kAlike), kMostOver);
    halves.light += halfLight.Load(int3(cell, 0)) * taken;
    halves.thick += halfThick.Load(int3(cell, 0)).x * taken;
    halves.whole += alike;
}

// The same where some of the body is in the picture of half the side. Of the four
// pixels of that about this one each went by the depth of one of its own four, so by
// a rod before the smoke one has next to none of it, and the next all. They count by
// how much of the body lies before what each went by, against how much does here:
// where no smoke is between the two they are alike however far apart, and the
// picture is smooth. Where none is alike, as in a hole between leaves or on a wire
// that none of the four met, those about them are asked too, for smoke this large is
// the same a few pixels on; and what differs still is taken by as much as there is
// more or less of the body before this pixel.
[shader("fragment")]
float4 putHalf(PutCorner corner) : SV_Target0
{
    const int2 here = int2(corner.position.xy);
    const float4 steps =
        min(thicknessMap.SampleLevel(billowsSampler, squareAt(corner.within, corner.channel, kThickCells), 0.0),
            float4(kThickest));
    const float2 ends = endsAt(corner.within, corner.channel);
    const float before = beforeAll(depthAt(here), steps, ends);
    const float2 at = corner.position.xy * 0.5 - 0.5;
    const int2 from = int2(floor(at));
    const float2 between = at - float2(from);
    // The view's own pixels alone: beside them may lie another's.
    // And of an odd side none is over the last one, whose middle would lie on the
    // view's edge (`within` in particles.cpp).
    const int2 corners = int2(round(corner.position.xy - corner.within * view.lens.zw));
    const int2 first = corners / 2;
    const int2 last = max((corners + int2(view.lens.zw)) / 2 - 1, first);
    Halves halves = Halves(float4(0.0), 0.0, 0.0);
    for (int each = 0; each < 4; ++each)
    {
        const int2 next = int2(each & 1, each >> 1);
        const float2 nears = lerp(1.0 - between, between, float2(next));
        addHalf(halves, clamp(from + next, first, last), nears.x * nears.y + 1e-3, before, steps, ends);
    }
    if (halves.whole * kAlike < kEnoughAlike)
    {
        for (int each = 0; each < 16; ++each)
        {
            const int2 next = int2(each & 3, each >> 2) - 1;
            addHalf(halves, clamp(from + next, first, last), kFartherOut, before, steps, ends);
        }
    }
    const int3 texel = int3(here, 0);
    return laid(weighedLight.Load(texel) + halves.light / halves.whole,
                weighedThick.Load(texel).x + halves.thick / halves.whole);
}

// How many cells past its rim a particle is drawn to tell its middle, as `sunEnds`
// does.
static const float kWaySkirt = 1.5;

struct EndsCorner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 shape;
    [[vk::location(1)]] nointerpolation float radius;
}

[shader("vertex")]
EndsCorner endsVs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Particle particle = particles[instance];
    const float radius = 0.5 * particle.placeSize.w;
    const float4 middle = mul(view.viewProjection, float4(particle.placeSize.xyz, 1.0));
    if (!isHaze(emitterOf(particle)) || radius <= 0.0 || middle.w <= 0.0)
    {
        return EndsCorner(float4(2.0, 2.0, 0.0, 1.0), float2(0.0), 0.0);
    }
    const uint at = kCorners[vertex % 6];
    const float2 to = float2(float(at & 1u), float(at >> 1u)) * 2.0 - 1.0;
    const float2 wide = radius * float2(abs(dot(view.viewProjection[0].xyz, view.right.xyz)),
                                        abs(dot(view.viewProjection[1].xyz, view.up.xyz)));
    const float2 out = to * (1.0 + kWaySkirt * 2.0 * middle.w / (kEndsCells * max(wide, float2(1e-6))));
    EndsCorner corner;
    corner.position = middle + float4(out * wide, 0.0, 0.0);
    corner.shape = out;
    corner.radius = radius;
    return corner;
}

// Where a particle begins and ends here along the eye's way, no nearer than the
// eye. The cells about it hold none of it, and are told its middle: a place on it
// is read from between four cells, and none of them may be without ends.
[shader("fragment")]
float4 ends(EndsCorner corner) : SV_Target0
{
    const float off = length(corner.shape);
    if (off > 1.0 + kWaySkirt * max(fwidth(corner.shape.x), fwidth(corner.shape.y)))
    {
        discard;
    }
    const float ahead = view.lens.x / corner.position.z;
    const float reach = corner.radius * sqrt(max(1.0 - off * off, 0.0));
    return float4(-max(ahead - reach, 0.0), ahead + reach, 0.0, 0.0);
}

// A lit particle's corner as its thickness is drawn: as "vs" puts it.
struct ThickCorner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] float opacity;
    [[vk::location(2)]] float2 shape;
    // How thick a whole one is, its radius, and its body's channel.
    [[vk::location(3)]] nointerpolation float3 ball;
    // What the air has eaten of it, as "vs" has them.
    [[vk::location(4)]] float4 worn;
    [[vk::location(5)]] nointerpolation float2 gone;
}

[shader("vertex")]
ThickCorner thickVs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Particle particle = particles[instance];
    const Emitter emitter = emitterOf(particle);
    if (!isHaze(emitter))
    {
        // Among them and of their material, it adds to no thickness.
        return ThickCorner(float4(2.0, 2.0, 0.0, 1.0), float2(0.0), 0.0, float2(0.0), float3(0.0), float4(0.0), float2(0.0));
    }
    const Square square = squareOf(particle, kCorners[vertex % 6], cellsOf(emitter.shown));
    ThickCorner corner;
    corner.uv = square.uv;
    corner.shape = square.shape;
    corner.opacity = particle.color.a;
    corner.ball = float3(emitter.wear.w, 0.5 * particle.placeSize.w, emitter.lit.z);
    const float3 placed =
        particle.placeSize.xyz + (view.right.xyz * square.turned.x + view.up.xyz * square.turned.y) * particle.placeSize.w;
    corner.worn = float4(0.0, 0.0, 0.0, -1.0);
    corner.gone = float2(0.0, 1.0);
    if (emitter.wear.z > 0.0)
    {
        corner.worn = float4(placed * emitter.wear.z + emitter.billows.xyz, wearOf(particle, emitter));
        corner.gone = float2(emitter.billows.w, float(cellsOf(emitter.shown).x));
    }
    corner.position = mul(view.viewProjection, float4(placed, 1.0));
    return corner;
}

struct Thicknesses
{
    float4 before : SV_Target0;
    float whole : SV_Target1;
}

// Nothing hides it: where it is hidden nothing reads it, and beside what hides
// it the light must not see an edge.
[shader("fragment")]
Thicknesses thick(ThickCorner corner)
{
    const float covers =
        baseTexture.Sample(baseSampler, corner.uv * material.baseMap.xy + material.baseMap.zw).a;
    const bool shaped = (material.flags.x & 1u) != 0u;
    const float disc = shaped ? 1.0 : 1.0 - smoothstep(0.5, 1.0, length(corner.shape));
    const float shape = max((material.color.a + material.colorTexture.a * covers) * disc, 0.0);
    const float share = shape * corner.opacity;
    const float wide = 64.0 * length(fwidth(corner.worn.xyz));
    Thicknesses made;
    made.whole = corner.ball.x > 0.0 ? corner.ball.x * share : kThickOfDrawn * -log(1.0 - min(share, 0.98));
    // What the air has left of it hides as `shownOf` has it, or its rim would hide
    // what is behind before there is any of it to see.
    float thick = made.whole;
    if (corner.ball.x > 0.0 && corner.worn.w >= 0.0)
    {
        Corner worn = (Corner)0;
        worn.uv = corner.uv;
        worn.shape = corner.shape;
        worn.worn = corner.worn;
        worn.gone = float4(corner.gone, 0.0, corner.ball.x);
        const float alpha = shaped ? covers : disc;
        const float left = shape * leftOf(worn, alpha, wide) / max(alpha, 1e-4);
        const float wear = corner.worn.w;
        const float whole = lerp(corner.ball.x, min(corner.ball.x, kWornPuff), clamp((wear - 0.25) / 0.6, 0.0, 1.0));
        const float opacity = min(corner.opacity / max(wornTo(wear), 1e-3), 1.0);
        const float hides = (1.0 - exp(-whole * opacity * left)) * (1.0 - wear * wear * wear);
        thick = -log(1.0 - min(hides, 0.9999));
    }
    // A ball about its middle: what of it lies before each of the body's places here,
    // and past the eye. The ends run smoothly over the balls' own, so some reach out
    // of them: what lies nearer counts at the first place, and all of it at the last.
    const float2 square = corner.position.xy / kThickCells;
    const uint channel = uint(corner.ball.z);
    const float2 ends = wayEnds.SampleLevel(billowsSampler, squareAt(frac(square), channel, kEndsCells), 0.0).xy;
    const float3 places = -ends.x + (ends.x + ends.y) * float3(0.25, 0.5, 0.75);
    const float reach = max(corner.ball.y * sqrt(max(1.0 - dot(corner.shape, corner.shape), 0.0)), 1e-3);
    const float ahead = view.lens.x / corner.position.z;
    const float4 before = float4(clamp((places - ahead) / (2.0 * reach) + 0.5, 0.0, 1.0), 1.0);
    // What of it is behind the eye.
    const float past = clamp(0.5 - ahead / (2.0 * reach), 0.0, 1.0);
    made.before = thick * max(before - past, 0.0);
    made.whole *= 1.0 - past;
    return made;
}

// A lit particle as the sun sees it, in its body's square of the map.
struct SunCorner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 shape;
    // How high its middle is along the way to the sun, from its body's; its
    // radius there; and how thick it is through its middle.
    [[vk::location(1)]] nointerpolation float3 ball;
}

[shader("vertex")]
SunCorner sunVs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Particle particle = particles[instance];
    const Emitter emitter = emitterOf(particle);
    if (!isHaze(emitter) || emitter.sunken.w <= 0.0)
    {
        return SunCorner(float4(2.0, 2.0, 0.0, 1.0), float2(0.0), float3(0.0));
    }
    const uint at = kCorners[vertex % 6];
    const float2 to = float2(float(at & 1u), float(at >> 1u)) * 2.0 - 1.0;
    const float3 seen = mul(sunAcross(), particle.placeSize.xyz - emitter.sunken.xyz);
    const float radius = max(0.5 * particle.placeSize.w, 1e-4);
    // None is smaller than a texel's half diagonal: it is spread, and thinner.
    const float drawn = max(radius, 0.75 * emitter.sunken.w / kSunSide);
    // Out to the texels about it: `sunEnds` has a use for them.
    const float2 out = to * (1.0 + kSunSkirt * emitter.sunken.w / (kSunSide * drawn));
    const float2 within = (seen.xy + out * drawn) / max(emitter.sunken.w, 1e-4) + 0.5;
    const uint channel = uint(emitter.lit.z);
    const float2 place = (float2(float(channel & 1u), float(channel >> 1u)) + within) / kSunBodies;
    SunCorner corner;
    corner.position = float4(place.x * 2.0 - 1.0, 1.0 - place.y * 2.0, 0.5, 1.0);
    corner.shape = out;
    corner.ball = float3(seen.z, radius, emitter.wear.w * particle.color.a * (radius * radius) / (drawn * drawn));
    return corner;
}

// Where a particle begins and ends here along the way to the sun. The texels
// about it hold none of it, and are told its middle: a place on it is read from
// between four texels, and none of them may be without ends.
[shader("fragment")]
float4 sunEnds(SunCorner corner) : SV_Target0
{
    const float off = length(corner.shape);
    if (off > 1.0 + kSunSkirt * fwidth(corner.shape.x) || corner.ball.z <= 0.0)
    {
        discard;
    }
    const float reach = corner.ball.y * sqrt(max(1.0 - off * off, 0.0));
    return float4(corner.ball.x + reach, reach - corner.ball.x, 0.0, 0.0);
}

// How much of a particle lies above each quarter of its body here.
[shader("fragment")]
float4 sunQuarters(SunCorner corner) : SV_Target0
{
    const float inside = max(1.0 - dot(corner.shape, corner.shape), 0.0);
    const float reach = corner.ball.y * sqrt(inside);
    const float2 ends = sunBounds.Load(int3(int2(corner.position.xy), 0)).xy;
    const float4 quarters = ends.x - (ends.x + ends.y) * float4(0.25, 0.5, 0.75, 1.0);
    // What is seen through by its material holds as much less of the light.
    const float drawn = clamp(material.color.a + material.colorTexture.a, 0.0, 1.0);
    const float thick = corner.ball.z * drawn * (1.0 - smoothstep(0.5, 1.0, length(corner.shape)));
    return thick * clamp((corner.ball.x + reach - quarters) / max(2.0 * reach, 1e-3), 0.0, 1.0);
}
