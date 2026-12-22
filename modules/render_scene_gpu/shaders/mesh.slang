// A mesh's streams as its cooked file lays them out (rawframe/mesh/mesh.h):
// the directions folded onto a square, and what a material reads a vertex.
module mesh;

// A direction from the square it is folded onto, x in the low half: the
// octahedron's lower half is folded back over the square's edges.
public float3 unfolded(uint folded)
{
    const int2 sides = int2(int(folded << 16u) >> 16u, int(folded) >> 16u);
    const float2 on = max(float2(sides) / 32767.0, float2(-1.0));
    const float up = 1.0 - abs(on.x) - abs(on.y);
    const float over = max(-up, 0.0);
    return normalize(float3(on + select(on >= float2(0.0), float2(-over), float2(over)), up));
}

// The square's place of a direction of any length but nought, as the cook
// folds it.
public uint folded(float3 direction)
{
    const float2 on = direction.xy / (abs(direction.x) + abs(direction.y) + abs(direction.z));
    const float2 sides = select(on >= float2(0.0), float2(1.0), float2(-1.0));
    const float2 at = direction.z < 0.0 ? (1.0 - abs(on.yx)) * sides : on;
    const int2 whole = int2(floor(at * 32767.0 + 0.5));
    return (uint(whole.x) & 0xffffu) | (uint(whole.y) << 16u);
}

// The tangent's lowest bit of y: set where the bitangent turns the other way.
static const uint kTurned = 0x10000u;

// A tangent and the bitangent's sign.
public float4 tangentOf(uint folded)
{
    return float4(unfolded(folded & ~kTurned), (folded & kTurned) != 0u ? -1.0 : 1.0);
}

public uint foldedTangent(float3 tangent, uint turned)
{
    return (folded(tangent) & ~kTurned) | (turned & kTurned);
}

// A normal kept across the surface its model's rows turn and scale it with:
// by the rows' cofactors, turned over where the model is mirrored. Of no
// particular length, which is all a normal made a unit later needs; dividing
// by the determinant took as long as the rest of this.
public float3 normalBy(float4 model0, float4 model1, float4 model2, float3 normal)
{
    const float3 a = cross(model1.xyz, model2.xyz);
    const float3 b = cross(model2.xyz, model0.xyz);
    const float3 c = cross(model0.xyz, model1.xyz);
    const float3 turned = float3(dot(a, normal), dot(b, normal), dot(c, normal));
    return dot(model0.xyz, a) < 0.0 ? -turned : turned;
}
