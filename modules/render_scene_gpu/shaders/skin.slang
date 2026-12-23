// Skinned models' vertices, in Slang: each vertex
// of a posed model's mesh, as the scene's pipelines read it, moved by the
// joints it follows into a buffer of the same layout, which the frame's
// draws of that model read in its mesh's place. One dispatch skins one
// mesh with every palette it is posed with this frame, a palette a row of
// workgroups.

import mesh;

// One mesh's skinning: its vertex count, its first job among the frame's,
// and all the vertices the frame poses.
struct Skinned
{
    uint4 counts;
}

// The mesh's streams: each vertex's position, three floats; and its normal
// and tangent, folded, and its texture coordinates, four words.
[[vk::binding(0, 0)]] StructuredBuffer<float> positions;
[[vk::binding(6, 0)]] StructuredBuffer<uint> shading;
// Each vertex's four joints, then its four weights in 65535ths, two to a
// word, low half first; four words.
[[vk::binding(1, 0)]] StructuredBuffer<uint> influences;
// The frame's joint matrices, each four columns.
[[vk::binding(2, 0)]] StructuredBuffer<float4> palette;
// The posed vertices, as the scene's pipelines read a mesh's: every position,
// then every normal, tangent and coordinates.
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> posed;
[[vk::binding(4, 0)]] ConstantBuffer<Skinned> skinned;
// Each job's first joint matrix among the frame's and first vertex among
// the frame's skinned ones.
[[vk::binding(5, 0)]] StructuredBuffer<uint4> jobs;

// A joint's columns, weighed, added to `columns`.
void weigh(uint firstJoint, uint joint, float weight, inout float4 columns[4])
{
    const uint first = (firstJoint + joint) * 4u;
    for (uint column = 0u; column < 4u; ++column)
    {
        columns[column] += palette[first + column] * weight;
    }
}

// One vertex a thread: its joints' matrices weighed and summed, the
// position moved by it, the normal and the tangent turned and folded again,
// the texture coordinates and the tangent's sign kept.
[shader("compute")]
[numthreads(64, 1, 1)]
void skin(uint3 invocation : SV_DispatchThreadID)
{
    const uint which = invocation.x;
    if (which >= skinned.counts.x)
    {
        return;
    }
    const uint4 job = jobs[skinned.counts.y + invocation.y];
    const uint2 follows = uint2(influences[which * 4u], influences[which * 4u + 1u]);
    const uint2 much = uint2(influences[which * 4u + 2u], influences[which * 4u + 3u]);
    const uint4 joints = uint4(follows.x & 0xFFFFu, follows.x >> 16u, follows.y & 0xFFFFu, follows.y >> 16u);
    const float4 weights = float4(uint4(much.x & 0xFFFFu, much.x >> 16u, much.y & 0xFFFFu, much.y >> 16u)) / 65535.0;
    float4 columns[4] = { float4(0.0), float4(0.0), float4(0.0), float4(0.0) };
    weigh(job.x, joints.x, weights.x, columns);
    weigh(job.x, joints.y, weights.y, columns);
    weigh(job.x, joints.z, weights.z, columns);
    weigh(job.x, joints.w, weights.w, columns);
    // Columns given; Slang's constructor takes rows.
    const float4x4 moved = transpose(float4x4(columns[0], columns[1], columns[2], columns[3]));
    const uint from = which * 3u;
    const float3 place = mul(moved, float4(positions[from], positions[from + 1u], positions[from + 2u], 1.0)).xyz;
    const uint lit = which * 4u;
    const float3x3 turn = (float3x3)moved;
    const float3 normal = mul(turn, unfolded(shading[lit]));
    const float3 tangent = mul(turn, tangentOf(shading[lit + 1u]).xyz);
    const uint to = (job.y + which) * 3u;
    posed[to] = asuint(place.x);
    posed[to + 1u] = asuint(place.y);
    posed[to + 2u] = asuint(place.z);
    const uint into = skinned.counts.z * 3u + (job.y + which) * 4u;
    posed[into] = dot(normal, normal) > 0.0 ? folded(normal) : shading[lit];
    posed[into + 1u] = dot(tangent, tangent) > 0.0 ? foldedTangent(tangent, shading[lit + 1u]) : shading[lit + 1u];
    posed[into + 2u] = shading[lit + 2u];
    posed[into + 3u] = shading[lit + 3u];
}
