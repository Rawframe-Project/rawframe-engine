// How a plant is written for the scene's models to be drawn from, for every
// pass that places plants (grow.slang, choose.slang).
module instance;

// The words of an instance: the model's rows relative to the eye, the
// normals' columns, the color, the model's rows the frame before (the same:
// a plant stands), and its material's place among the frame's.
public static const uint kInstanceWords = 38;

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
    instances[first + 12] = placed.cosine / placed.wide;
    instances[first + 13] = 0.0;
    instances[first + 14] = -placed.sine / placed.wide;
    instances[first + 15] = -placed.slope.x / placed.tall;
    instances[first + 16] = 1.0 / placed.tall;
    instances[first + 17] = -placed.slope.y / placed.tall;
    instances[first + 18] = placed.sine / placed.wide;
    instances[first + 19] = 0.0;
    instances[first + 20] = placed.cosine / placed.wide;
    write(instances, first + 21, float4(placed.color, 1.0));
    write(instances, first + 25, row0);
    write(instances, first + 29, row1);
    write(instances, first + 33, row2);
    instances[first + 37] = placed.material;
}
