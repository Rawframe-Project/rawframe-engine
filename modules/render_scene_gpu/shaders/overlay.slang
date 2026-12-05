// What an editor draws over the frame's finished picture, in Slang: the
// overlay's pieces into a multisampled target of their own, which
// overlaid lays over the picture once it is resolved. A piece is a line,
// widened across the screen to its width in pixels and smoothed at its
// sides, or a triangle, its edges smoothed by the samples. Where the
// scene's depth is nearer, a piece keeps only a share of its alpha, so
// what an object hides still shows faintly.

// A piece: its three points about the eye, the first's fourth its width
// in pixels, nought for a triangle; and its linear color with its alpha.
struct Piece
{
    float4 a;
    float4 b;
    float4 c;
    float4 color;
}

// The view and projection, unjittered, taking the pieces' places; the
// target's width and height in pixels and their inverses; and the share
// of its alpha a piece keeps behind the scene.
struct Overlay
{
    float4x4 seen;
    float4 size;
    float4 behind;
}

[[vk::binding(0, 0)]] ConstantBuffer<Overlay> overlay;
[[vk::binding(1, 0)]] StructuredBuffer<Piece> pieces;
[[vk::binding(2, 0)]] DepthTexture2D depth;

// A point drawn: its color, and how far across its line it lies and the
// line's half width, both in pixels, the half width nought for a
// triangle's.
struct Drawn
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color;
    [[vk::location(1)]] float2 across;
}

// A clip-space point no nearer the eye than this.
static const float kNearest = 1e-4;

// Six points a piece: a line's quad, two triangles; a triangle's three,
// then three on its first, which draw nothing.
[shader("vertex")]
Drawn vs(uint vertex : SV_VulkanVertexID)
{
    const Piece piece = pieces[vertex / 6u];
    const uint corner = vertex % 6u;
    Drawn made;
    made.color = piece.color;
    made.across = float2(0.0, 0.0);
    if (piece.a.w <= 0.0)
    {
        const float3 place = corner == 1u ? piece.b.xyz : (corner == 2u ? piece.c.xyz : piece.a.xyz);
        made.position = mul(overlay.seen, float4(place, 1.0));
        return made;
    }
    // The line held ahead of the eye at both ends: an end behind it moved
    // along the line to where it is just ahead.
    float4 from = mul(overlay.seen, float4(piece.a.xyz, 1.0));
    float4 to = mul(overlay.seen, float4(piece.b.xyz, 1.0));
    if (from.w < kNearest && to.w < kNearest)
    {
        made.position = float4(0.0, 0.0, 0.0, 0.0);
        return made;
    }
    if (from.w < kNearest)
    {
        from = lerp(from, to, (kNearest - from.w) / (to.w - from.w));
    }
    else if (to.w < kNearest)
    {
        to = lerp(to, from, (kNearest - to.w) / (from.w - to.w));
    }
    // Across the screen in pixels: its direction, the side, and a pixel
    // past its half width each way for the smoothing, and as far past
    // each end, so the pieces of a curve meet.
    const float2 halfSize = overlay.size.xy * 0.5;
    const float2 fromAt = from.xy / from.w * halfSize;
    const float2 toAt = to.xy / to.w * halfSize;
    const float2 apart = toAt - fromAt;
    const float span = sqrt(dot(apart, apart));
    const float2 along = span > 1e-6 ? apart / span : float2(1.0, 0.0);
    const float2 side = float2(-along.y, along.x);
    const float halfWidth = piece.a.w * 0.5;
    const float reach = halfWidth + 1.0;
    const bool atTo = corner == 1u || corner == 2u || corner == 4u;
    const float across = (corner == 2u || corner == 4u || corner == 5u) ? reach : -reach;
    const float4 end = atTo ? to : from;
    const float2 offset = (side * across + along * (atTo ? reach : -reach)) / halfSize;
    made.position = float4(end.xy + offset * end.w, end.z, end.w);
    made.across = float2(across, halfWidth);
    return made;
}

// Its color with its alpha, premultiplied: a line's falling off across
// its last pixel, and a share of it where the scene is nearer.
[shader("fragment")]
float4 fs(Drawn point) : SV_Target0
{
    float alpha = point.color.a;
    if (point.across.y > 0.0)
    {
        alpha *= saturate(point.across.y + 0.5 - abs(point.across.x));
    }
    const float scene = depth.Load(int3(int2(point.position.xy), 0));
    if (scene > point.position.z * 1.0005)
    {
        alpha *= overlay.behind.x;
    }
    return float4(point.color.rgb * alpha, alpha);
}
