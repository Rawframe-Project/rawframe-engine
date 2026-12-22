// A cover's clumps, in Slang, from which the SPIR-V and the WGSL are
// compiled: rawframe::cover's placement, the same steps in the same order,
// which the module's tests hold it to.
// `precise` keeps a step as it is written: two made one would round another
// way, and another clump might stand.
//
// Compute entry "grow": each invocation one cell of a block of cells, and
// each row of workgroups a block. It finds what grows in the cell, asks the
// ground there, and leaves the clump as an instance a model's draw reads, in
// the range of each mesh its kind draws in the ring, counting it in that
// draw's arguments. Compute entry "limit" holds each draw to the instances
// its range has room for.

static const uint kBlock = 32;
static const uint kInstanceWords = 38;
static const uint kNone = 0xFFFFFFFF;
static const uint kBare = 1;
static const uint kDrifts = 2;
static const uint kWide = 4;

// One ring of one cover on one ground.
struct Growing
{
    // The cover's seed, the ring, how many kinds, and the first block's
    // place among the words.
    uint4 what;
    // The kinds' place among the words, the ground's columns and rows, and
    // how many planes hide what is past them.
    uint4 where;
    // The side of a cell, where the ring thins out and is gone, and the
    // share of the clumps shown.
    float4 ring;
    // Where the ring before thins out and is gone, and one where there is
    // one; and how much of the thinning a clump takes to shrink.
    float4 before;
    // Meters between the ground's samples, and its origin's height from the
    // eye.
    float4 ground;
    // What is in view is on the inside of each: a direction, and how far
    // the eye is inside.
    float4 planes[6];
}

[[vk::binding(0, 0)]] ConstantBuffer<Growing> growing;
// The blocks, what they clear, their holes and squares of noise, the kinds,
// what each grows on, and the ranges they are written in (src/plan.cpp).
[[vk::binding(1, 0)]] StructuredBuffer<uint> words;
[[vk::binding(2, 0)]] RWStructuredBuffer<float> instances;
[[vk::binding(3, 0)]] RWStructuredBuffer<Atomic<uint>> arguments;
[[vk::binding(4, 0)]] Texture2D<float> heights;
[[vk::binding(5, 0)]] Texture2D<float4> weights0;
[[vk::binding(6, 0)]] Texture2D<float4> weights1;
[[vk::binding(7, 0)]] Texture2D<float4> weights2;
[[vk::binding(8, 0)]] Texture2D<float4> weights3;

float real(uint at)
{
    return asfloat(words[at]);
}

uint mixed(uint value)
{
    value ^= value >> 16u;
    value *= 0x85EBCA6Bu;
    value ^= value >> 13u;
    value *= 0xC2B2AE35u;
    return value ^ (value >> 16u);
}

uint cellHash(uint seed, uint salt, int column, int row)
{
    uint hash = mixed(seed ^ (salt * 0x9E3779B9u));
    hash = mixed(hash ^ uint(column));
    return mixed(hash + (uint(row) * 0x9E3779B1u));
}

float unitOf(uint hash)
{
    return float(hash >> 8u) * (1.0 / 16777216.0);
}

// The draws of one cell, by their place: across, along, thinning, the kind,
// steepness, height, yaw, and its own number.
float drawn(uint hash, uint asked)
{
    return unitOf(mixed(hash + ((asked + 1u) * 0x9E3779B9u)));
}

float smoothly(float from, float to, float value)
{
    precise float at = clamp((value - from) / (to - from), 0.0, 1.0);
    precise float made = at * at * (3.0 - (2.0 * at));
    return made;
}

// A smooth noise from nought to one, a number at each corner of a square;
// `square` is the block's place in it among the words.
float noiseAt(uint seed, uint salt, uint square, float scale, float2 at)
{
    precise float x = real(square + 2) + (at.x * scale);
    precise float z = real(square + 3) + (at.y * scale);
    const float left = floor(x);
    const float top = floor(z);
    const int column = int(words[square]) + int(left);
    const int row = int(words[square + 1]) + int(top);
    precise float across = x - left;
    precise float along = z - top;
    const float first = unitOf(cellHash(seed, salt, column, row));
    const float second = unitOf(cellHash(seed, salt, column + 1, row));
    const float third = unitOf(cellHash(seed, salt, column, row + 1));
    const float fourth = unitOf(cellHash(seed, salt, column + 1, row + 1));
    precise float u = across * across * (3.0 - (2.0 * across));
    precise float v = along * along * (3.0 - (2.0 * along));
    precise float near = first + ((second - first) * u);
    precise float far = third + ((fourth - third) * u);
    precise float made = near + ((far - near) * v);
    return made;
}

// Whether `at` is within reach of one of the block's cleared pieces.
bool clearedAt(uint piece, uint count, float2 at)
{
    for (uint each = 0; each < count; ++each)
    {
        const uint of = piece + (each * 5);
        const float2 from = float2(real(of), real(of + 1));
        precise float2 along = float2(real(of + 2), real(of + 3)) - from;
        precise float square = (along.x * along.x) + (along.y * along.y);
        precise float part =
            square > 0.0 ? clamp((((at.x - from.x) * along.x) + ((at.y - from.y) * along.y)) / square, 0.0, 1.0) : 0.0;
        precise float2 apart = at - (from + (along * part));
        precise float reach = (apart.x * apart.x) + (apart.y * apart.y);
        if (reach < real(of + 4))
        {
            return true;
        }
    }
    return false;
}

float4 weightsAt(uint picture, int3 texel)
{
    switch (picture)
    {
    case 0:
        return weights0.Load(texel);
    case 1:
        return weights1.Load(texel);
    case 2:
        return weights2.Load(texel);
    default:
        return weights3.Load(texel);
    }
}

void write(uint at, float4 value)
{
    for (uint each = 0; each < 4; ++each)
    {
        instances[at + each] = value[each];
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void grow(uint3 invocation : SV_DispatchThreadID)
{
    // The block: its first cell, the eye from its corner, its corner from
    // the ground's origin, what it clears, its holes, and its squares.
    const uint block = growing.what.w + (invocation.y * 12);
    const uint2 inside = uint2(invocation.x % kBlock, invocation.x / kBlock);
    const int column = int(words[block]) + int(inside.x);
    const int row = int(words[block + 1]) + int(inside.y);
    const uint hash = cellHash(growing.what.x, growing.what.y + 1u, column, row);
    precise float2 at = float2((float(inside.x) + ((drawn(hash, 0u) * 0.92) + 0.04)) * growing.ring.x,
                               (float(inside.y) + ((drawn(hash, 1u) * 0.92) + 0.04)) * growing.ring.x);
    precise float2 apart = at - float2(real(block + 2), real(block + 3));
    precise float flat = (apart.x * apart.x) + (apart.y * apart.y);
    if (flat > growing.ring.z * growing.ring.z || clearedAt(words[block + 6], words[block + 7], at))
    {
        return;
    }
    // The ground's cell there: a clump is this ground's from the first
    // sample up to the last, which is the next one's.
    precise float2 grid = (float2(real(block + 4), real(block + 5)) + at) / growing.ground.x;
    const int2 texel = int2(floor(grid));
    if (any(texel < 0) || any(texel > int2(growing.where.yz) - 2))
    {
        return;
    }
    const uint holes = words[block + 8];
    if (holes != 0)
    {
        const int2 hole = texel - int2(int(words[holes]), int(words[holes + 1]));
        const uint bit = uint(hole.y) * words[holes + 2] + uint(hole.x);
        if (all(hole >= 0) && uint(hole.x) < words[holes + 2] && uint(hole.y) < words[holes + 3] &&
            ((words[holes + 4 + (bit >> 5u)] >> (bit & 31u)) & 1u) != 0)
        {
            return;
        }
    }
    // Its two triangles, which meet along alternating lines: how much of
    // each corner is at the clump.
    precise float2 within = grid - float2(texel);
    float4 corners;
    if (((texel.x + texel.y) & 1) == 0)
    {
        corners = within.x >= within.y ? float4(1.0 - within.x, within.x - within.y, 0.0, within.y)
                                       : float4(1.0 - within.y, 0.0, within.y - within.x, within.x);
    }
    else
    {
        corners = within.x + within.y <= 1.0 ? float4(1.0 - within.x - within.y, within.x, within.y, 0.0)
                                             : float4(0.0, 1.0 - within.y, 1.0 - within.x, within.x + within.y - 1.0);
    }
    const int3 a = int3(texel, 0);
    const int3 b = int3(texel + int2(1, 0), 0);
    const int3 c = int3(texel + int2(0, 1), 0);
    const int3 d = int3(texel + int2(1, 1), 0);
    const float4 high = float4(heights.Load(a), heights.Load(b), heights.Load(c), heights.Load(d));
    const float height = dot(high, corners);
    float2 slope;
    if (((texel.x + texel.y) & 1) == 0)
    {
        slope = within.x >= within.y ? float2(high.y - high.x, high.w - high.y) : float2(high.w - high.z, high.z - high.x);
    }
    else
    {
        slope = within.x + within.y <= 1.0 ? float2(high.y - high.x, high.z - high.x)
                                           : float2(high.w - high.z, high.w - high.y);
    }
    slope /= growing.ground.x;
    // One draw falls among every kind's shares laid end to end; past them
    // all, nothing grows.
    const float kindDrawn = drawn(hash, 3u);
    float upTo = 0.0;
    uint picture = kNone;
    float4 shares = float4(0.0);
    for (uint kind = 0; kind < growing.what.z; ++kind)
    {
        const uint of = growing.where.x + (kind * 12);
        const uint flags = words[of + 2];
        const float gathered =
            (flags & kDrifts) != 0
                ? smoothly(real(of + 5),
                           real(of + 6),
                           noiseAt(growing.what.x, 0x10000u + kind, words[block + 9] + (kind * 4), real(of + 7), at))
                : 1.0;
        for (uint each = 0; each < words[of + 1]; ++each)
        {
            const uint growth = words[of] + (each * 4);
            const uint channel = words[growth];
            if (channel == kNone)
            {
                continue;
            }
            if (picture != channel / 4)
            {
                picture = channel / 4;
                shares = (weightsAt(picture, a) * corners.x) + (weightsAt(picture, b) * corners.y) +
                         (weightsAt(picture, c) * corners.z) + (weightsAt(picture, d) * corners.w);
            }
            upTo += shares[channel % 4] * real(growth + 1) * gathered * growing.ring.w;
            if (kindDrawn >= upTo)
            {
                continue;
            }
            if (words[of + 9] == 0 ||
                ((flags & kBare) != 0 && drawn(hash, 4u) < smoothly(real(of + 3), real(of + 4), length(slope))))
            {
                return;
            }
            // One draw against both edges: a ring comes in as the one before
            // it thins out, and what an edge takes away shrinks first.
            const float up = growing.ground.y + height;
            const float away = sqrt(flat + (up * up));
            const float out = 1.0 - smoothly(growing.ring.y, growing.ring.z, away);
            const float in =
                growing.before.z != 0.0 ? smoothly(growing.before.x, growing.before.y, away) : 1.0;
            const float fade = growing.before.w;
            const float kept = ((out * in * (1.0 + fade)) - drawn(hash, 2u)) / fade;
            if (kept <= 0.0)
            {
                return;
            }
            const float least = real(growth + 2);
            const float most = real(growth + 3);
            const float whole = min(kept, 1.0);
            const float tall = (least + ((most - least) * drawn(hash, 5u))) * whole;
            const float wide = (flags & kWide) != 0
                                   ? (real(of + 10) + ((real(of + 11) - real(of + 10)) * drawn(hash, 8u))) * whole
                                   : tall / most;
            const float3 place = float3(apart.x, up, apart.y);
            for (uint plane = 0; plane < growing.where.w; ++plane)
            {
                const float4 seen = growing.planes[plane];
                if (dot(seen.xyz, place + float3(0.0, tall * 0.5, 0.0)) + seen.w < -(tall + (growing.ring.x * max(wide, 1.0))))
                {
                    return;
                }
            }
            const float yaw = drawn(hash, 6u) * 6.2831855;
            const float cosine = cos(yaw);
            const float sine = sin(yaw);
            // A model a meter high, turned, stood as high as the clump, and
            // slid so its foot lies along the ground while it stands upright.
            const float2 across = float2(cosine, -sine) * wide;
            const float2 along = float2(sine, cosine) * wide;
            const float4 row0 = float4(across.x, 0.0, along.x, place.x);
            const float4 row1 = float4(dot(slope, across), tall, dot(slope, along), place.y);
            const float4 row2 = float4(across.y, 0.0, along.y, place.z);
            for (uint slot = 0; slot < words[of + 9]; ++slot)
            {
                const uint into = words[of + 8] + (slot * 4);
                const uint taken = arguments[(words[into + 2] * 5) + 1].add(1u);
                if (taken >= words[into + 1])
                {
                    continue;
                }
                const uint first = (words[into] + taken) * kInstanceWords;
                write(first, row0);
                write(first + 4, row1);
                write(first + 8, row2);
                instances[first + 12] = cosine / wide;
                instances[first + 13] = 0.0;
                instances[first + 14] = -sine / wide;
                instances[first + 15] = -slope.x / tall;
                instances[first + 16] = 1.0 / tall;
                instances[first + 17] = -slope.y / tall;
                instances[first + 18] = sine / wide;
                instances[first + 19] = 0.0;
                instances[first + 20] = cosine / wide;
                write(first + 21, float4(1.0));
                write(first + 25, row0);
                write(first + 29, row1);
                write(first + 33, row2);
                instances[first + 37] = real(into + 3);
            }
            return;
        }
    }
}

// The ranges follow one another among the words, in the draws' order, from
// the first block's place on.
[shader("compute")]
[numthreads(64, 1, 1)]
void limit(uint3 invocation : SV_DispatchThreadID)
{
    if (invocation.x >= growing.what.z)
    {
        return;
    }
    const uint room = words[growing.what.w + (invocation.x * 4) + 1];
    arguments[(invocation.x * 5) + 1].min(room);
}
