// The noise the air wears smoke away by, in Slang, from which the SPIR-V and
// the WGSL are compiled.
//
// Compute entry "billows": a cube of 64 cells a side, once, that runs on into
// itself past its edges. In its channels: great billows, four across the cube;
// smaller ones, eight; the creases of a smooth noise, sixteen; and a smooth
// noise of eight that bends the place the second and the third are asked at.
// Each is made as even as its spread lets it be, from nought to one, so the
// same share of a puff is worn away whichever billows it lies in.

[[vk::binding(0, 0)]] [[vk::image_format("rgba8")]] RWTexture3D<float4> made;

static const uint kSide = 64u;

// Three numbers from nought to one for a cell of `cells` a side, the cell past
// the last being the first (Jarzynski and Olano's pcg3d).
float3 dice(int3 cell, int cells, uint salt)
{
    uint3 value = uint3((cell + cells) % cells) + uint3(salt, salt * 7u, salt * 13u);
    value = value * 1664525u + 1013904223u;
    value.x += value.y * value.z;
    value.y += value.z * value.x;
    value.z += value.x * value.y;
    value = value ^ (value >> 16u);
    value.x += value.y * value.z;
    value.y += value.z * value.x;
    value.z += value.x * value.y;
    return float3(value >> 8u) / 16777216.0;
}

// Round billows: one at a cell's point, less the farther from the nearest.
float round(float3 at, int cells, uint salt)
{
    const float3 place = at * float(cells);
    const int3 cell = int3(floor(place));
    float nearest = 9.0;
    for (int z = -1; z <= 1; ++z)
    {
        for (int y = -1; y <= 1; ++y)
        {
            for (int x = -1; x <= 1; ++x)
            {
                const int3 other = cell + int3(x, y, z);
                const float3 away = float3(other) + dice(other, cells, salt) - place;
                nearest = min(nearest, dot(away, away));
            }
        }
    }
    return 1.0 - min(sqrt(nearest), 1.0);
}

// A smooth noise about nought.
float smooth(float3 at, int cells, uint salt)
{
    const float3 place = at * float(cells);
    const int3 cell = int3(floor(place));
    const float3 within = place - float3(cell);
    const float3 eased = within * within * within * (within * (within * 6.0 - 15.0) + 10.0);
    float all = 0.0;
    for (int corner = 0; corner < 8; ++corner)
    {
        const int3 step = int3(corner & 1, (corner >> 1) & 1, corner >> 2);
        const float3 share = lerp(1.0 - eased, eased, float3(step));
        const float3 slope = dice(cell + step, cells, salt) * 2.0 - 1.0;
        all += share.x * share.y * share.z * dot(slope, within - float3(step));
    }
    return all;
}

// A value of a noise with this middle and spread, made even from nought to one.
float even(float value, float middle, float spread)
{
    return 1.0 / (1.0 + exp(-1.7 * (value - middle) / spread));
}

[shader("compute")]
[numthreads(4, 4, 4)]
void billows(uint3 cell : SV_DispatchThreadID)
{
    const float3 at = (float3(cell) + 0.5) / float(kSide);
    made[cell] = float4(even(0.6 * round(at, 4, 11u) + 0.4 * (smooth(at, 4, 23u) + 0.5), 0.4896, 0.1215),
                        even(0.7 * round(at, 8, 37u) + 0.3 * (smooth(at, 8, 53u) + 0.5), 0.4875, 0.1309),
                        even(1.0 - 2.0 * abs(smooth(at, 16, 71u)), 0.6916, 0.2275),
                        even(smooth(at, 8, 89u), 0.0, 0.1921));
}
