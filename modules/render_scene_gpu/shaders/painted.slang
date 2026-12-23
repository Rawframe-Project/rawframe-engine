// The color and the values a mesh gives a vertex, read by the vertex's
// number: of a buffer of the mesh's own, or, for one with neither, of one
// that says so, so meshes with and without them share every pipeline.
module painted;

// First what the mesh has: two a color, four and eight its sets of values.
// Then a vertex after another, each its color, linear, sixteen bits a
// channel, and its sets, four half floats each, only those it has. Two
// words each; decoding sRGB here took longer than all else a vertex does.
[[vk::binding(29, 0)]] StructuredBuffer<uint> paint;

static const uint kColor = 2u;
static const uint kSets = 4u;

uint firstOf(uint has, uint vertex)
{
    return 1u + vertex * ((has & kColor) + ((has & kSets) >> 1u) + ((has & (kSets << 1u)) >> 2u));
}

// The vertex's color in linear light and its alpha; white where the mesh
// has none.
public float4 colorAt(uint vertex)
{
    const uint has = paint[0];
    if ((has & kColor) == 0u)
    {
        return float4(1.0);
    }
    const uint at = firstOf(has, vertex);
    return float4(unpackUnorm2x16ToFloat(paint[at]), unpackUnorm2x16ToFloat(paint[at + 1u]));
}

// The vertex's values of set `which`, nought or one; noughts where the mesh
// has none.
public float4 valuesAt(uint vertex, uint which)
{
    const uint has = paint[0];
    if ((has & (kSets << which)) == 0u)
    {
        return float4(0.0);
    }
    const uint at = firstOf(has, vertex) + (has & kColor) + (which == 1u ? (has & kSets) >> 1u : 0u);
    return float4(unpackHalf2x16ToFloat(paint[at]), unpackHalf2x16ToFloat(paint[at + 1u]));
}
