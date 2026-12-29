// The soft shadows of the lamps that have a size, in Slang: what of all their
// light gets past what stands before them, for each channel, at half the
// target's side.
//
// The lamps' light itself is worked out for every one of them by the models'
// pass and is free of noise; only the share of it that is left is found here, of
// two lamps a pixel, and smoothed. So nothing blurs but the shade (Heitz, Hill
// and McGuire's ratio of two sums, with the shadows and without). "find" draws
// the lamps by lot and asks them, "even" smooths over like neighbors, "join"
// joins the frames before, and "keep" keeps for the next how far each place
// went. In the last channel stands how far ahead of the eye the place lies,
// nought where there is none.

import air;
import lamps;
import screen;

struct Shades
{
    float4x4 toClip;
    float4x4 toPoint;
    float4 clusterGrid;
    float4 clusterDepth;
    float4 forward;
    // The frame's place in the noise; how much of the shades is new; and how far
    // those before may lie past what is found about their place now; and whether
    // the frame has closed rooms.
    float4 state;
}

[[vk::binding(0, 0)]] ConstantBuffer<Shades> shades;
[[vk::binding(1, 0)]] DepthTexture2D depth;
[[vk::binding(2, 0)]] Texture2D surfaces;
[[vk::binding(3, 0)]] StructuredBuffer<Light> lights;
[[vk::binding(4, 0)]] StructuredBuffer<uint4> ranges;
[[vk::binding(5, 0)]] StructuredBuffer<uint> indices;
[[vk::binding(6, 0)]] DepthTexture2D lightShadowMap;
[[vk::binding(7, 0)]] StructuredBuffer<ShadowSlot> slots;
// The pass before this one's picture; what was joined up to the frame before;
// and how far each place went, in the target's coordinates.
[[vk::binding(8, 0)]] Texture2D found;
[[vk::binding(9, 0)]] Texture2D kept;
[[vk::binding(10, 0)]] Texture2D went;
// The frame's probes, as the models' pass has them (scene.slang).
[[vk::binding(11, 0)]] StructuredBuffer<uint4> rooms;

static const float kTurn = 6.2831853;
static const int kLooks = 5;
static const float kThick = 0.05;
static const int kSteps = 6;
// How many texels of its square a lamp's light is followed on the picture.
static const float kNear = 4.0;
static const int kReach = 2;
// How far apart, in texels, the three by three places lie by which a shade is
// seen to have gone on, as far as what is found is smoothed about each; and by
// how much this frame's and those before must differ over them all for it to have
// begun to, and to have. Over fewer places the noise of a shade that stands
// passes for that, and it flickers: so it does on a thing so small or bent that
// few of the nine lie on it.
static const int kApart = 5;
static const float2 kGone = float2(0.02, 0.05);

[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

float2 sizeOf(Texture2D picture)
{
    uint width;
    uint height;
    picture.GetDimensions(width, height);
    return float2(float(width), float(height));
}

// Interleaved gradient noise: over any few neighbors spread evenly.
float noiseOf(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// Four numbers for the place's ask `ask` of two: which lamp, and where on it and
// about it is looked. Within a square of five by five places, over as many of which
// what is found is smoothed, each takes every twenty-fifth part of its range once,
// the second ask halfway between the first's; from frame to frame they go on by
// irrational steps. Each square begins elsewhere: with one beginning for all of
// them their errors would be the same, and a whole shade would flicker as one.
float4 numbersOf(float2 pixel, uint ask)
{
    const uint2 at = uint2(pixel);
    const uint4 cell = ((at.x + 5u * at.y) % 25u * uint4(1u, 7u, 11u, 18u)) % 25u;
    const float2 square = floor(pixel / 5.0);
    const float4 begins = float4(noiseOf(square),
                                 noiseOf(square + float2(47.0, 17.0)),
                                 noiseOf(square + float2(13.0, 71.0)),
                                 noiseOf(square + float2(89.0, 31.0)));
    const float within = (float(ask) + noiseOf(pixel)) * 0.5;
    const float4 inside = frac(float4(within) + float(ask) * float4(0.0, 0.37, 0.74, 0.11));
    const float4 past = shades.state.x * float4(0.6180339887, 0.7548776662, 0.5698402910, 0.8191725134);
    return frac((float4(cell) + inside) / 25.0 + begins + past +
                float(ask) * float4(0.5, 0.25, 0.3819660113, 0.2763932023));
}

// The place the target's texel `at` shows, from the eye.
float3 placeAt(int2 at)
{
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float2 middle = (float2(at) + 0.5) / float2(float(width), float(height));
    const float4 seen = mul(shades.toPoint,
                            float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, depth.Load(int3(at, 0)), 1.0));
    return seen.xyz / seen.w;
}

// The way from the eye through the middle of the target's texel `at`, as long as
// it goes on by one ahead: a place is it times how far ahead that lies, and from
// texel to texel it goes on evenly.
float3 wayAt(int2 at)
{
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float2 middle = (float2(at) + 0.5) / float2(float(width), float(height));
    const float4 seen = mul(shades.toPoint, float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, 0.5, 1.0));
    return seen.xyz / dot(seen.xyz, shades.forward.xyz);
}

// What is left of a lamp at `placed`, of a surface that faces `up`: the share of
// the ways to points of the lamp that meet nothing the lamp's squares hold. Two
// spokes go out from the way to the lamp's middle, in even steps of the
// logarithm of the angle, as many for what lies on the surface as for what hangs
// by the lamp, and past a square's edge on in the next. The ways to four points
// of the lamp lie along each, and pass every angle at a distance of their own: a
// look stands for all they pass from the last one to the next, and a thing there
// blocks those that go through it. The square has only the side of a thing the
// lamp sees, so it is taken to be a twentieth of the way thick. What is lower
// than the surface's own plane blocks nothing.
float leftOf(Light light, float3 placed, float3 up, float3 numbers)
{
    const float3 way = placed - light.placeRange.xyz;
    const float away = max(length(way), 1e-3);
    const float3 along = way / away;
    const float3 right = normalize(cross(abs(along.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0), along));
    const float3 aside = cross(along, right);
    const uint first = uint(light.shadow.x);
    const bool around = light.shadow.y > 1.5;
    const float texel = slots[first].position.w;
    uint width;
    uint height;
    lightShadowMap.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    const float angle = kTurn * numbers.x;
    const float goes = numbers.y;
    const float on = numbers.z;
    // Out to some 27 degrees off the way.
    const float least = 0.75 * texel;
    // The fourth root, for the four steps between the looks, and no `pow`: that
    // one raised to a power again below, NVIDIA's compiler for Direct3D 12 (driver
    // 617.14, an RTX 5080) got wrong once log2(exp2(x)) had been made x, as free
    // math allows, and left whole places without their light.
    const float grown = sqrt(sqrt(0.5 / least));
    float blocked = 0.0;
    for (int side = 0; side < 2; ++side)
    {
        const float turned = angle + 0.5 * kTurn * float(side);
        const float3 spoke = cos(turned) * right + sin(turned) * aside;
        // How far from the lamp's middle the four points lie: each for a quarter
        // of its face.
        const float4 points =
            light.shadow.z * sqrt((float4(0.0, 1.0, 2.0, 3.0) + (side == 0 ? on : 1.0 - on)) * 0.25);
        float outer = least * pow(grown, frac(goes + 0.5 * float(side)));
        float inner = 0.0;
        float4 met = float4(0.0);
        for (int look = 0; look < kLooks; ++look)
        {
            const float3 toward = along + (look == 0 ? 0.6 * outer : sqrt(inner * outer)) * spoke;
            const ShadowSlot slot = slots[first + (around ? faceOf(toward, light.direction) : 0u)];
            const float ahead = dot(toward, slot.forward.xyz);
            const float2 across = float2(dot(toward, slot.right.xyz), dot(toward, slot.up.xyz)) / (ahead * slot.right.w);
            if (ahead > 0.0 && all(abs(across) < 1.0))
            {
                const float cells = slot.rect.z * size.x;
                const float2 inside = floor(float2(across.x * 0.5 + 0.5, 0.5 - across.y * 0.5) * cells);
                const float held = lightShadowMap.Load(int3(int2(slot.rect.xy * size + inside), 0));
                const float2 middle = float2((inside.x + 0.5) * 2.0 / cells - 1.0, 1.0 - (inside.y + 0.5) * 2.0 / cells);
                // The place the lamp sees there, from the lamp, and how far along
                // the way that is.
                const float3 seen =
                    (slot.forward.xyz + slot.right.w * (middle.x * slot.right.xyz + middle.y * slot.up.xyz)) *
                    (slot.rect.w / max(held, 1e-6));
                const float down = dot(seen, along);
                if (held > 0.0 && dot(seen - way, up) > texel * down && down < away && down > 0.0)
                {
                    // How far from the lamp the ways are where the look begins,
                    // and where it ends.
                    const float4 from = away * points / (inner * away + points);
                    const float4 to = away * points / (outer * away + points);
                    met = max(met, step(down, from) * step(to, down + kThick * away));
                }
            }
            inner = outer;
            outer *= grown;
        }
        blocked += 0.125 * dot(met, float4(1.0));
    }
    return 1.0 - blocked;
}

// What is left of a lamp at `placed` by what stands within `near` meters of there
// toward it: a plate's rim, a knife. Its square does not tell those apart from
// what they lie on; the depth picture does, where the eye sees them.
float leftNear(float3 placed, float3 toward, float near, float noise)
{
    uint width;
    uint height;
    depth.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    for (int step = 0; step < kSteps; ++step)
    {
        const float gone = (float(step) + 0.5 + noise) / (float(kSteps) + 0.5);
        const float3 there = placed + toward * (near * gone);
        const float4 seen = mul(shades.toClip, float4(there, 1.0));
        const float2 on = float2(seen.x / seen.w * 0.5 + 0.5, 0.5 - seen.y / seen.w * 0.5) * size;
        if (seen.w <= 0.0 || any(on < float2(0.0)) || any(on >= size))
        {
            return 1.0;
        }
        // Before the way by more than the picture's grain, and by no more than a
        // thing of this size is thick.
        const float ahead = dot(there, shades.forward.xyz);
        const float before = ahead - dot(placeAt(int2(on)), shades.forward.xyz);
        if (depth.Load(int3(int2(on), 0)) > 0.0 && before > 0.0015 * ahead && before < near)
        {
            return smoothstep(0.6, 1.0, gone);
        }
    }
    return 1.0;
}

// The closed rooms `placed` stands in, as the models' pass has it (scene.slang): a
// lamp whose light is not there is not to be drawn by lot either.
Standing standingOf(uint4 range, float3 placed, float3 normal)
{
    Standing standing = inTheOpen();
    if (shades.state.w < 0.5)
    {
        return standing;
    }
    const uint firstProbe = range.x + range.y + range.z;
    for (uint each = firstProbe; each < firstProbe + range.w && standing.open > 0.0; ++each)
    {
        const uint named = indices[each];
        if (named < kClosedProbe)
        {
            continue;
        }
        const uint first = (named & ~(kClosedProbe | kWholeProbe)) * 17u;
        const uint room = uint(asfloat(rooms[first + 3u].w));
        if ((named & kWholeProbe) != 0u)
        {
            standsWhole(standing, room);
            continue;
        }
        const float4 turn = asfloat(rooms[first + 2u]);
        standsIn(standing,
                 room,
                 asfloat(rooms[first + 1u].xyz),
                 unturned(turn, placed - asfloat(rooms[first].xyz)),
                 unturned(turn, normal));
    }
    settle(standing);
    return standing;
}

[shader("fragment")]
float4 find(Bare bare) : SV_Target0
{
    const int2 at = int2(bare.position.xy) * 2;
    if (depth.Load(int3(at, 0)) <= 0.0)
    {
        return float4(1.0, 1.0, 1.0, 0.0);
    }
    const float3 placed = placeAt(at);
    const float3 normal = surfaces.Load(int3(at, 0)).xyz;
    const float ahead = dot(placed, shades.forward.xyz);
    uint4 range = uint4(0u);
    if (shades.clusterDepth.y > 0.0)
    {
        range = ranges[cellOf(mul(shades.toClip, float4(placed, 1.0)),
                              ahead,
                              shades.clusterGrid.xyz,
                              shades.clusterDepth.xy)];
    }
    const float2 pixel = bare.position.xy;
    // Two lots, each drawn as the lamps go by.
    const float4 numbers[2] = {numbersOf(pixel, 0u), numbersOf(pixel, 1u)};
    float2 lots = float2(numbers[0].x, numbers[1].x);
    float3 whole = float3(0.0);
    float weight = 0.0;
    uint2 drawn = uint2(0u);
    float3 gives[2] = {float3(0.0), float3(0.0)};
    float2 weighs = float2(0.0);
    const Standing standing = standingOf(range, placed, normal);
    for (uint each = range.x; each < range.x + range.y; ++each)
    {
        const uint index = indices[each];
        const Light light = lights[index];
        const float3 toLight = light.placeRange.xyz - placed;
        const float square = dot(toLight, toLight);
        const float3 toward = toLight * rsqrt(max(square, 1e-8));
        const float3 given = light.intensity.rgb * shinesInto(light, standing) * falloffOf(light, toward, square) *
                             max(dot(normal, toward), 0.0);
        const float weighed = dot(given, float3(0.2126, 0.7152, 0.0722));
        if (light.shadow.z > 0.0 && light.shadow.y > 0.5 && weighed > 0.0)
        {
            whole += given;
            weight += weighed;
            const float chance = weighed / weight;
            for (uint lot = 0u; lot < 2u; ++lot)
            {
                // The first is always drawn, whatever the lot.
                const bool wins = weighs[lot] <= 0.0 || lots[lot] < chance;
                lots[lot] = saturate(wins ? lots[lot] / chance : (lots[lot] - chance) / max(1.0 - chance, 1e-6));
                drawn[lot] = wins ? index : drawn[lot];
                gives[lot] = wins ? given : gives[lot];
                weighs[lot] = wins ? weighed : weighs[lot];
            }
        }
    }
    if (weight <= 0.0)
    {
        return float4(1.0, 1.0, 1.0, ahead);
    }
    float3 sum = float3(0.0);
    for (uint lot = 0u; lot < 2u; ++lot)
    {
        const Light light = lights[drawn[lot]];
        const float3 toLight = light.placeRange.xyz - placed;
        const float away = max(length(toLight), 1e-3);
        const float near = kNear * slots[uint(light.shadow.x)].position.w * away;
        const float left = min(leftOf(light, placed, normal, numbers[lot].yzw),
                               leftNear(placed, toLight / away, near, numbers[lot].w));
        sum += 0.5 * left * gives[lot] * (weight / weighs[lot]);
    }
    return float4(sum / max(whole, float3(1e-12)), ahead);
}

[shader("fragment")]
float4 even(Bare bare) : SV_Target0
{
    const int2 at = int2(bare.position.xy);
    const float4 here = found.Load(int3(at, 0));
    if (here.a <= 0.0)
    {
        return here;
    }
    const int2 size = int2(sizeOf(found));
    const float3 normal = surfaces.Load(int3(at * 2, 0)).xyz;
    const float3 way = wayAt(at * 2);
    const float3 right = wayAt(at * 2 + int2(2, 0)) - way;
    const float3 below = wayAt(at * 2 + int2(0, 2)) - way;
    // How far each lies off the place's own plane, along its normal.
    const float3 leans = float3(dot(way, normal), dot(right, normal), dot(below, normal));
    const float plane = here.a * leans.x;
    const float tight = 0.003 * here.a;
    float3 sum = float3(0.0);
    float weight = 0.0;
    for (int down = -kReach; down <= kReach; ++down)
    {
        for (int across = -kReach; across <= kReach; ++across)
        {
            const int2 there = at + int2(across, down);
            if (all(there >= int2(0)) && all(there < size))
            {
                const float4 seen = found.Load(int3(there, 0));
                const float off =
                    (seen.a * dot(leans, float3(1.0, float(across), float(down))) - plane) / tight;
                const float like = saturate(dot(surfaces.Load(int3(there * 2, 0)).xyz, normal));
                const float near = exp(-float(across * across + down * down) / (1.2 * float(kReach * kReach)));
                const float counts = seen.a > 0.0 ? near * exp(-off * off) * pow(like, 32.0) : 0.0;
                sum += counts * seen.rgb;
                weight += counts;
            }
        }
    }
    return float4(weight > 1e-4 ? sum / weight : here.rgb, here.a);
}

// The shades joined with those before, read where the place stood then: by how
// far it went in the frame before, since how far it goes in this one is told
// only as the models are drawn.
[shader("fragment")]
float4 join(Bare bare) : SV_Target0
{
    const int2 at = int2(bare.position.xy);
    const float4 here = found.Load(int3(at, 0));
    if (here.a <= 0.0 || shades.state.y >= 1.0)
    {
        return here;
    }
    const float2 size = sizeOf(found);
    const float2 then = float2(at) - went.Load(int3(at, 0)).xy * size;
    const float2 low = floor(then);
    // What is found about here bounds them: a shade that has gone on leaves no
    // trail, and a lamp put out no shade.
    float3 least = here.rgb;
    float3 most = here.rgb;
    for (int beside = 0; beside < 4; ++beside)
    {
        const int2 one = at + (beside < 2 ? int2(beside * 4 - 2, 0) : int2(0, beside * 4 - 10));
        const float4 seen = found.Load(int3(clamp(one, int2(0), int2(size) - 1), 0));
        if (abs(seen.a - here.a) < 0.03 * here.a)
        {
            least = min(least, seen.rgb);
            most = max(most, seen.rgb);
        }
    }
    float3 sum = float3(0.0);
    float weight = 0.0;
    for (int corner = 0; corner < 4; ++corner)
    {
        const float2 one = low + float2(float(corner & 1), float(corner >> 1));
        if (all(one >= float2(0.0)) && all(one < size))
        {
            const float4 seen = kept.Load(int3(int2(one), 0));
            const float2 near = 1.0 - abs(then - one);
            // Another thing stood there if it was not about as far.
            const float counts = abs(seen.a - here.a) < 0.03 * here.a ? near.x * near.y : 0.0;
            sum += counts * seen.rgb;
            weight += counts;
        }
    }
    if (weight <= 0.05)
    {
        return here;
    }
    // A shade that goes on would lag behind and tear: what is found is too noisy
    // to bound it tightly at one place, but not over several. Where it differs
    // from what stood there before all to one side, the shade has gone on, and
    // the frames before are moved by as much. They are not given up for what the
    // several find: that would keep a small shade blurred once it stands again.
    const float3 stoodHere = sum / weight;
    // In the light, or wholly in the shade, there is nothing to go on.
    if (all(most - least < float3(0.01)) && all(abs(stoodHere - here.rgb) < float3(0.01)))
    {
        return here;
    }
    float3 differs = float3(0.0);
    float count = 0.0;
    const float2 parts = then - low;
    const float3 normal = surfaces.Load(int3(at * 2, 0)).xyz;
    for (int place = 0; place < 9; ++place)
    {
        const int2 aside = int2(place % 3 - 1, place / 3 - 1);
        const int2 one = at + kApart * aside;
        // Read at whole texels, on this side or that of the place as often as it
        // lies between them, so that over them all none of its way is lost.
        const float2 turns = (float2(float(place), float((place * 4) % 9)) + 0.5) / 9.0;
        const float2 beyond = float2(parts.x < turns.x ? 0.0 : 1.0, parts.y < turns.y ? 0.0 : 1.0);
        const int2 past = int2(low + beyond) + kApart * aside;
        if (all(one >= int2(0)) && all(one < int2(size)) && all(past >= int2(0)) && all(past < int2(size)))
        {
            const float4 seen = found.Load(int3(one, 0));
            const float4 stood = kept.Load(int3(past, 0));
            const float near = exp(-float(aside.x * aside.x + aside.y * aside.y) / 1.2);
            const bool same = max(abs(seen.a - here.a), abs(stood.a - here.a)) < 0.03 * here.a &&
                              dot(surfaces.Load(int3(one * 2, 0)).xyz, normal) > 0.9;
            const float counts = same ? near : 0.0;
            differs += counts * (seen.rgb - stood.rgb);
            count += counts;
        }
    }
    const float3 off = differs / max(count, 1e-3);
    const float gone = smoothstep(kGone.x, kGone.y, max(abs(off.r), max(abs(off.g), abs(off.b))));
    // Moved past what is found about here it could be less than no light, or more
    // than all.
    const float3 before = clamp(stoodHere + gone * off,
                                max(least - shades.state.z, float3(0.0)),
                                max(min(most + shades.state.z, float3(1.0)), most));
    return float4(lerp(before, here.rgb, shades.state.y), here.a);
}

[shader("fragment")]
float2 keep(Bare bare) : SV_Target0
{
    return went.Load(int3(int2(bare.position.xy) * 2, 0)).xy;
}
