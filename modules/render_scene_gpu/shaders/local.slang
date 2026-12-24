// The camera's local exposure, in Slang: how many stops each place of the
// picture is lifted or lowered, so that a dim room and the day outside its
// window both show. A quarter of the picture's light, in stops over middle
// grey, is laid out in a pyramid beside fifteen pictures of itself, each pressed
// toward middle grey but for what lies about its own brightness, as near as the
// next picture's ("first", "down"). The pressed picture is built up again from the
// smallest level, each level's detail taken from the pictures nearest to its
// brightness there ("last", "up"): Paris, Hasinoff and Kautz's local Laplacian
// filter, by Aubry's few pictures. An edge between light and dark is so
// pressed as an edge and has no halo round it. At last the stops are told as a
// line over the light about each texel ("edges"), which the picture's pass
// asks at its full size (He, Sun and Tang's guided filter).

import light;
import screen;
import stops;

// How far what is darker than middle grey is lifted toward it and what is
// brighter lowered, fractions.
struct Local
{
    float4 pressed;
}

// What a step reads: the light, or a level's brightness and beside it three of
// its pictures; the others, four a texture; the next level's; and what was built
// up of it.
[[vk::binding(0, 0)]] Texture2D level;
[[vk::binding(1, 0)]] Texture2D darker;
[[vk::binding(2, 0)]] Texture2D middle;
[[vk::binding(3, 0)]] Texture2D brighter;
[[vk::binding(4, 0)]] Texture2D nextLevel;
[[vk::binding(5, 0)]] Texture2D nextDarker;
[[vk::binding(6, 0)]] Texture2D nextMiddle;
[[vk::binding(7, 0)]] Texture2D nextBrighter;
[[vk::binding(8, 0)]] Texture2D built;
[[vk::binding(9, 0)]] SamplerState blended;
[[vk::binding(10, 0)]] ConstantBuffer<Local> local;

// The brightness the first of the fifteen pictures is about; each is about a
// stop over the one before, the last about five over middle grey. Each keeps
// what is within a stop of its brightness, as far as the next one is: were it
// less, what lies between two would be in neither, and a wall's grain would come
// and go in rings about a lamp as its light falls off. Were they farther apart
// and kept more, less of a bright window would be pressed.
static const float kDarkest = -9.0;

// Stops over middle grey, pressed: about it hardly, far from it by all of the
// share.
float pressed(float stops)
{
    const float far = abs(stops);
    const float share = stops < 0.0 ? local.pressed.x : local.pressed.y;
    return stops - sign(stops) * share * far * far / (far + 1.0);
}

// The picture about the brightness `about`: what is near it as it is, and past
// that pressed.
float pictured(float stops, float about)
{
    const float near = clamp(stops - about, -1.0, 1.0);
    return pressed(about) + near + pressed(stops) - pressed(about + near);
}

struct Pyramid
{
    float4 level : SV_Target0;
    float4 darker : SV_Target1;
    float4 middle : SV_Target2;
    float4 brighter : SV_Target3;
}

[shader("vertex")]
Screen vs(uint vertex : SV_VulkanVertexID)
{
    return screenOf(vertex);
}

// The light's own quarter, without the bloom, which the picture's pass adds
// after the lift: a lamp's glow on a dark window is not lifted with the window.
[shader("fragment")]
Pyramid first(Screen screen)
{
    uint width;
    uint height;
    level.GetDimensions(width, height);
    const float2 texel = 1.0 / float2(float(width), float(height));
    float stops = 0.0;
    for (int tap = 0; tap < 4; ++tap)
    {
        const float2 aside = float2(tap % 2 == 0 ? -1.0 : 1.0, tap < 2 ? -1.0 : 1.0);
        stops += 0.25 * stopsOf(bounded(level.SampleLevel(blended, screen.uv + aside * texel, 0.0).rgb));
    }
    Pyramid made;
    for (int each = 0; each < 4; ++each)
    {
        made.darker[each] = pictured(stops, kDarkest + float(each));
        made.middle[each] = pictured(stops, kDarkest + float(each + 4));
        made.brighter[each] = pictured(stops, kDarkest + float(each + 8));
        // The last three stand beside the brightness itself.
        made.level[each] = each == 0 ? stops : pictured(stops, kDarkest + float(each + 11));
    }
    return made;
}

// Each halved: four taps, each between four texels, weigh the sixteen about a
// texel as one, three, three, one each way.
[shader("fragment")]
Pyramid down(Screen screen)
{
    uint width;
    uint height;
    level.GetDimensions(width, height);
    const float2 aside = 0.75 / float2(float(width), float(height));
    Pyramid made;
    made.level = float4(0.0);
    made.darker = float4(0.0);
    made.middle = float4(0.0);
    made.brighter = float4(0.0);
    for (int tap = 0; tap < 4; ++tap)
    {
        const float2 at = screen.uv + aside * float2(tap % 2 == 0 ? -1.0 : 1.0, tap < 2 ? -1.0 : 1.0);
        made.level += 0.25 * level.SampleLevel(blended, at, 0.0);
        made.darker += 0.25 * darker.SampleLevel(blended, at, 0.0);
        made.middle += 0.25 * middle.SampleLevel(blended, at, 0.0);
        made.brighter += 0.25 * brighter.SampleLevel(blended, at, 0.0);
    }
    return made;
}

// The smallest level, pressed.
[shader("fragment")]
float4 last(Screen screen) : SV_Target0
{
    return float4(pressed(level.SampleLevel(blended, screen.uv, 0.0).r), 0.0, 0.0, 1.0);
}

// A level built up: the next one's, and the detail of the two pictures whose
// brightness is about the texel's.
[shader("fragment")]
float4 up(Screen screen) : SV_Target0
{
    const float4 darkFine = darker.SampleLevel(blended, screen.uv, 0.0) - nextDarker.SampleLevel(blended, screen.uv, 0.0);
    const float4 middleFine =
        middle.SampleLevel(blended, screen.uv, 0.0) - nextMiddle.SampleLevel(blended, screen.uv, 0.0);
    const float4 brightFine =
        brighter.SampleLevel(blended, screen.uv, 0.0) - nextBrighter.SampleLevel(blended, screen.uv, 0.0);
    const float4 own = level.SampleLevel(blended, screen.uv, 0.0);
    const float3 brightestFine = own.gba - nextLevel.SampleLevel(blended, screen.uv, 0.0).gba;
    const float place = clamp(own.r - kDarkest, 0.0, 14.0);
    const float4 first = place - float4(0.0, 1.0, 2.0, 3.0);
    const float fine = dot(clamp(1.0 - abs(first), 0.0, 1.0), darkFine) +
                       dot(clamp(1.0 - abs(first - 4.0), 0.0, 1.0), middleFine) +
                       dot(clamp(1.0 - abs(first - 8.0), 0.0, 1.0), brightFine) +
                       dot(clamp(1.0 - abs(first.xyz - 12.0), 0.0, 1.0), brightestFine);
    return float4(built.SampleLevel(blended, screen.uv, 0.0).r + fine, 0.0, 0.0, 1.0);
}

// The stops each place is lifted by as a line over its light, fitted to the
// texels about it: how steep, never lifting the brighter of two more nor
// turning them round, and where it begins.
[shader("fragment")]
float4 edges(Screen screen) : SV_Target0
{
    uint width;
    uint height;
    level.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    const int2 texel = int2(screen.uv * float2(size));
    float stops = 0.0;
    float lifts = 0.0;
    float square = 0.0;
    float both = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            const int2 at = clamp(texel + int2(x, y), int2(0), size - 1);
            const float here = level.Load(int3(at, 0)).r;
            const float lift = built.Load(int3(at, 0)).r - here;
            stops += here / 25.0;
            lifts += lift / 25.0;
            square += here * here / 25.0;
            both += here * lift / 25.0;
        }
    }
    const float steep = clamp((both - stops * lifts) / (max(square - stops * stops, 0.0) + 0.02), -1.0, 0.0);
    return float4(steep, lifts - steep * stops, 0.0, 1.0);
}
