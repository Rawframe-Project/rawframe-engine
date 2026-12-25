// Where the visible places of a view stand in its shadow maps, in Slang: a grid
// over each map, of how far from the light the farthest of them in a cell is.
// It is kept in three sizes, so that a large caster asks a few cells too. The
// plain code's half is src/asked.cpp.

module asks;

// Each size's cells a side, where it begins, and what all take, in words.
public static const uint kSizes = 3u;
public static const uint kSides[3] = { 32u, 8u, 2u };
public static const uint kFirsts[3] = { 0u, 1024u, 1088u };
public static const uint kGridWords = 1092u;
// What tells a depth: nought is a cell nobody asks.
public static const float kSteps = 65534.0;

// How far from the light `depth` of a map is, whose depth is one at the light's
// end: one at the least.
public uint farOf(float depth)
{
    return 1u + uint(clamp(1.0 - depth, 0.0, 1.0) * kSteps);
}
