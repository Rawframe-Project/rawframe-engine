// The one rule every pass that writes or reads the scene's light keeps, in
// Slang: a texel's light is a number, and at most what its target holds.
//
// Whatever writes light, or adds to it, writes `bounded` of the sum. What is
// drawn blended still adds up in the target, past any bound a shader sets,
// so whatever reads light takes `bounded` of what it read.

module light;

// The most light the scene's target holds, a half float's largest number.
// Past it a texel is infinite, and a mean that takes it in, or a curve that
// divides it by itself, is not a number, which is drawn black.
public static const float kMostLight = 65504.0;

// `light` past what the target holds is the most it does, and what is not a
// number is none. Both are asked by name: where the math is free, neither a
// comparison nor `min` promises an answer for them. Who reads light that a pass
// before drew asks what was loaded, which nothing says has a number; of what a
// shader has just worked out itself it is the next one's reading that is sure.
public float3 bounded(float3 light)
{
    const float3 held = select(isinf(light), float3(kMostLight), min(light, float3(kMostLight)));
    return any(isnan(light)) ? float3(0.0) : held;
}
