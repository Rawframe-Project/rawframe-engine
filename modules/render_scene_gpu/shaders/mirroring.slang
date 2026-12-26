// Which places show the picture of a view's mirror, in Slang: for the
// reflections' pass, which gives it to them, and for the question which mirrors
// are seen. One the other knew nothing of would draw a mirror for nobody, or
// rest one that is seen.

module mirroring;

// A surface this rough, or rougher, shows nothing of a mirror's picture.
public static const float kRoughest = 0.7;

// How far off the mirror's plane a place `away` meters off may seem to lie: the
// depth places a far point some way off, and `waves` any.
public float offPlane(float away, float waves)
{
    return 0.05 + 0.0005 * away + max(waves, 0.0);
}

// Whether a surface that faces `normal` lies as the mirror does, whose own
// normal is `across`: a wavy one's leans.
public bool facesAlike(float3 across, float3 normal, float waves)
{
    return dot(normal, across) >= (waves > 0.0 ? 0.5 : 0.99);
}

// The roughness the prepass left, without the mark of what casts nothing
// (scene.slang's surfaceOf).
public float unmarked(float roughness)
{
    return roughness - 2.0 * floor(roughness * 0.5);
}
