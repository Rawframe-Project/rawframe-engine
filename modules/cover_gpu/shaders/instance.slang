// How a plant is written for the scene's models to be drawn from, for every
// pass that places plants (grow.slang, choose.slang).
module instance;

__exported import wind;

// The words of an instance: the model's rows relative to the eye, the
// color, the model's rows the frame before (the same: a plant stands), its
// material's place among the frame's, and the wind at its foot, now and the
// frame before.
public static const uint kInstanceWords = 33;

// The World's wind as the frame's materials read it: as it is, as it was the
// frame before, its drift at both, and where the air its sources move begins
// among the materials' rows at both, with one last where any of it is given.
public struct Blowing
{
    public float4 wind;
    public float4 before;
    public float4 drift;
    public float4 from;
}

// The wind at `place` in the World, along x and z, now and the frame before.
public float4 sweptAt(StructuredBuffer<float4> rows, Blowing blowing, float3 place)
{
    if (!(blowing.from.w > 0.0))
    {
        return float4(kNoWind);
    }
    return float4(windAndAirAt(rows, blowing.wind, blowing.drift.xy, uint(blowing.from.x), place),
                  windAndAirAt(rows, blowing.before, blowing.drift.zw, uint(blowing.from.y), place));
}

// A plant as it stands: where its foot is from the eye, the cosine and the
// sine of its turn, how many times as wide and as high as its mesh, and the
// ground's slope along X and Z, which it is slid along so its foot lies on
// the ground while it stands upright.
public struct Placed
{
    public float3 at;
    public float cosine;
    public float sine;
    public float wide;
    public float tall;
    public float2 slope;
    public float3 color;
    public float material;
    public float4 swept;
}

void write(RWStructuredBuffer<float> instances, uint at, float4 value)
{
    instances[at] = value.x;
    instances[at + 1] = value.y;
    instances[at + 2] = value.z;
    instances[at + 3] = value.w;
}

// `placed` as the instance at `slot`.
public void place(RWStructuredBuffer<float> instances, uint slot, Placed placed)
{
    const uint first = slot * kInstanceWords;
    const float2 across = float2(placed.cosine, -placed.sine) * placed.wide;
    const float2 along = float2(placed.sine, placed.cosine) * placed.wide;
    const float4 row0 = float4(across.x, 0.0, along.x, placed.at.x);
    const float4 row1 = float4(dot(placed.slope, across), placed.tall, dot(placed.slope, along), placed.at.y);
    const float4 row2 = float4(across.y, 0.0, along.y, placed.at.z);
    write(instances, first, row0);
    write(instances, first + 4, row1);
    write(instances, first + 8, row2);
    write(instances, first + 12, float4(placed.color, 1.0));
    write(instances, first + 16, row0);
    write(instances, first + 20, row1);
    write(instances, first + 24, row2);
    instances[first + 28] = placed.material;
    write(instances, first + 29, placed.swept);
}
