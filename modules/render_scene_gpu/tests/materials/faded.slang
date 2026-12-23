// modules/material/tests/seeds/faded.material written by hand:
// the base texture's color faded by its own alpha, its roughness
// that alpha, lit; the rest at the Surface's defaults. faded_graph.slang is
// what rawframe.material writes from that graph, and the two are
// built by tools/gen_shaders.py alike, as the cook builds a game's.
import material;

struct Faded : IMaterial
{
    static Evaluated evaluate(Point point)
    {
        const float4 texel = baseTexture.Sample(baseSampler, point.uv);
        const float3 faded = texel.rgb * texel.a;
        Evaluated made;
        made.color = point.color.rgb * faded;
        made.metalness = 0.0;
        made.specular = float3(1.0);
        made.roughness = texel.a;
        made.glowing = float3(0.0);
        made.ior = 1.5;
        made.opacity = point.color.a;
        made.occlusion = 1.0;
        made.normal = point.normal;
        made.coat = 0.0;
        made.coatRoughness = 0.0;
        made.coatNormal = point.normal;
        made.anisotropy = 0.0;
        made.anisotropyRotation = 0.0;
        made.transmission = 0.0;
        made.transmissionColor = float3(1.0, 1.0, 1.0);
        made.transmissionDepth = 0.0;
        made.transmissionScatter = float3(0.0, 0.0, 0.0);
        made.thickness = 0.0;
        made.thinWalled = false;
        made.subsurface = 0.0;
        made.subsurfaceColor = float3(0.8, 0.8, 0.8);
        made.subsurfaceAnisotropy = 0.0;
        made.unlit = false;
        return made;
    }

    static float3 offset(Placed placed)
    {
        return float3(0.0);
    }
}

export struct Material : IMaterial = Faded;
