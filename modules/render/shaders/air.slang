// The air between the eye and what it sees, in Slang, for every shader
// that draws something at a distance: how much of its light arrives, and
// the light the air adds on the way.
//
// Two layers, each thinning with height: a haze and a mist. The air
// scatters the sun's light, most of it on ahead, and the sky's and the
// ground's evenly, so its color follows theirs. The sky is seen through
// the same air, endlessly far, so a far land fades into just the color
// behind it. In a room neither the sun nor the sky reaches the air: there it
// scatters the room's own light.

module air;

import light;

// A way of the World along the axes of a box turned by the quaternion `turn`.
public float3 unturned(float4 turn, float3 toward)
{
    const float3 twice = 2.0 * cross(toward, turn.xyz);
    return toward + turn.w * twice + cross(twice, turn.xyz);
}

// The most rooms a way is looked at in.
static const uint kMostRooms = 32u;

// A room of the World, a box: where the eye is in it, along its axes; its half
// sides, and how much light a way sees more or less at the most where it and those
// before it had the air of the rooms they stand in; how it is turned (a
// quaternion); and the light the air in it scatters. The rooms come in the order a
// place takes them. Which of those before it take its air is in the fourth of
// `eye`, a bit for each of the first sixteen, and in that of `light` for the rest,
// whose last says that some of those share air among them.
public struct Room
{
    public float4 eye;
    public float4 extent;
    public float4 turn;
    public float4 light;
}

// The air as a frame gives it (std140).
public struct Air
{
    // The light of the sky and the ground it scatters, evenly each way;
    // and one where there is any air.
    public float4 around;
    // The sun's light it scatters, over the ways it goes; and how much of
    // it goes on ahead, nought evenly each way to nearly one.
    public float4 sun;
    // The way to the sun; and how far from the eye the air begins.
    public float4 toSun;
    // The haze's and the mist's extinction at their height, each meter;
    // and one over the meters each thins to 1/e across, nought for one
    // that never does.
    public float4 layers;
    // Where the eye is above their height, in meters; and how many rooms there
    // are.
    public float4 eye;
    // The light it scatters where the sun does not reach it, evenly each way; and how
    // much of the sun there is to miss, nought where no shade is gathered.
    public float4 shade;
    public Room rooms[kMostRooms];
    // The ball round each room: its middle relative to the eye, and its
    // radius's square.
    public float4 balls[kMostRooms];
}

// Below its height a layer thickens no further than this power of e, so a
// pit is not a wall.
static const float kThickest = 2.0;

// The power of e each layer's extinction is at, `above` its height, were it
// to thicken without end.
float2 powers(Air air, float above)
{
    return -above * air.layers.zw;
}

// The extinction at a power, over that at the layer's height.
float2 thickness(float2 power)
{
    return exp(min(power, float2(kThickest)));
}

// How much of the light from `placed`, relative to `start`, arrives there:
// the part of a way from the eye that goes on past `start`, itself relative to
// the eye, as one bent there by a mirror does. One not `bent` starts at the
// eye, whatever `start` says, and costs nothing for it.
float airPassesFrom<let bent : bool>(Air air, float3 start, float3 placed)
{
    // Up through a layer the extinction runs as a power of e, and below the
    // power it stops at it is even: its mean over the way is both parts'
    // sum over the powers' difference, or, nearly level, the mean of the
    // ends'.
    float height = air.eye.x;
    if (bent)
    {
        height += start.y;
    }
    const float2 from = powers(air, height);
    const float2 to = powers(air, height + placed.y);
    const float2 here = thickness(from);
    const float2 there = thickness(to);
    const float2 rises = placed.y * air.layers.zw;
    const float2 even = (max(from, float2(kThickest)) - max(to, float2(kThickest))) * exp(kThickest);
    const bool2 level = abs(rises) < float2(1e-2);
    const float2 mean = select(level, 0.5 * (here + there), (here - there + even) / select(level, float2(1.0), rises));
    float far = max(length(placed) - air.toSun.w, 0.0);
    if (bent)
    {
        const float gone = length(start);
        far = max(gone + length(placed) - air.toSun.w, 0.0) - max(gone - air.toSun.w, 0.0);
    }
    return exp(-dot(air.layers.xy, clamp(mean, float2(0.0), float2(exp(kThickest)))) * far);
}

// How much of the light from `placed`, relative to the eye, arrives.
public float airPasses(Air air, float3 placed)
{
    return airPassesFrom<false>(air, float3(0.0), placed);
}

// How much of the light from endlessly far along `toward` arrives: none
// through a layer that never thins, or from below the level, where the way
// goes down into the layer without end, however far above it the eye is.
public float airPassesSky(Air air, float3 toward)
{
    // All of a layer above the eye, in meters of its height's extinction
    // times how fast it thins.
    const float2 from = powers(air, air.eye.x);
    const float2 column =
        air.layers.xy * (thickness(from) + max(from - float2(kThickest), float2(0.0)) * exp(kThickest));
    const float2 climbs = toward.y * air.layers.zw;
    const bool2 endless = climbs < float2(1e-9);
    const float2 most = float2(40.0);
    const float2 depths =
        select(air.layers.xy <= float2(0.0),
               float2(0.0),
               select(endless, most, min(column / select(endless, float2(1.0), climbs), most)));
    return exp(-(depths.x + depths.y));
}

// The light a depth of air seen along `toward` adds: the sky's and the
// ground's, and the sun's by Henyey and Greenstein's phase.
float3 airLight(Air air, float3 toward)
{
    const float g = air.sun.w;
    const float bent = max(1.0 + g * g - 2.0 * g * dot(toward, air.toSun.xyz), 1e-4);
    return air.around.rgb + air.sun.rgb * ((1.0 - g * g) / (bent * sqrt(bent)));
}

// Where a way of `far` meters along `toward` goes into `room` and out of it, the
// eye at `eye` along the room's axes: out no later than in where it passes by.
float2 through(Room room, float3 eye, float3 toward, float far)
{
    const float3 way = unturned(room.turn, toward);
    const float3 along = select(abs(way) < float3(1e-6), float3(1e-6), way);
    const float3 one = (-room.extent.xyz - eye) / along;
    const float3 other = (room.extent.xyz - eye) / along;
    const float3 first = min(one, other);
    const float3 last = max(one, other);
    return float2(max(max(first.x, max(first.y, first.z)), 0.0), min(min(last.x, min(last.y, last.z)), far));
}

// Where a way of `far` meters along `toward` goes into the room `each` and out of
// it: out no later than in where it passes by. A `bent` way is from `start`.
float2 partOf<let bent : bool>(Air air, uint each, float3 start, float3 toward, float far)
{
    // Most ways pass most rooms by: past the ball round one, no more of it is looked
    // at.
    const float4 ball = air.balls[each];
    float3 middle = ball.xyz;
    float3 eye = air.rooms[each].eye.xyz;
    if (bent)
    {
        middle -= start;
        eye += unturned(air.rooms[each].turn, start);
    }
    const float3 past = middle - toward * clamp(dot(middle, toward), 0.0, far);
    if (dot(past, past) > ball.w)
    {
        return float2(0.0);
    }
    return through(air.rooms[each], eye, toward, far);
}

// How much of the light from `at` meters along the way arrives, of `far` meters
// past which `passes` does.
float airPassesAt<let bent : bool>(Air air, float3 start, float3 toward, float at, float far, float passes)
{
    if (at <= 0.0)
    {
        return 1.0;
    }
    return at < far ? max(airPassesFrom<bent>(air, start, toward * at), passes) : passes;
}

// Which rooms take air from one, and in the last bit whether some of those share
// air among them.
uint takersOf(Room room)
{
    return uint(room.eye.w) | (uint(room.light.w) << 16u);
}

// How much of the light of the way's `part` the rooms `before` leave there, which
// share air among them. Each step goes on past those that have the air there, or to
// the next of them; one that is behind or passed by is not asked again.
float airPastOthers<let bent : bool>(
    Air air, uint before, float3 start, float3 toward, float2 part, float far, float passes)
{
    float own = 0.0;
    float from = part.x;
    for (uint step = 0u; step <= 2u * kMostRooms && from < part.y; ++step)
    {
        float next = part.y;
        bool taken = false;
        for (uint left = before; left != 0u; left &= left - 1u)
        {
            const float2 other = partOf<bent>(air, firstbitlow(left), start, toward, far);
            if (other.y > max(other.x, from) && other.x > from)
            {
                next = min(next, other.x);
                continue;
            }
            before &= ~(left & (0u - left));
            if (other.y > max(other.x, from))
            {
                from = other.y;
                taken = true;
            }
        }
        if (!taken)
        {
            own += airPassesAt<bent>(air, start, toward, from, far, passes) -
                   airPassesAt<bent>(air, start, toward, next, far, passes);
            from = next;
        }
    }
    return own;
}

// The light the air adds along `toward` as far as `far` meters, past which
// `passes` arrives: a room's own where the way goes through one, and the open
// air's elsewhere. Where rooms share a stretch, the first has it. A `bent` way
// is from `start`, relative to the eye. It may be off by `unseen`: the first
// rooms, whose air is so near that of the ones they stand in, are passed over, as
// a table's in a coach. `shaded` of all light there is comes from open air the sun does
// not reach (`airShaded`).
float3 airAdded<let bent : bool>(
    Air air, float3 start, float3 toward, float far, float passes, float unseen, float shaded)
{
    const float3 open = airLight(air, toward);
    const float3 missed = max(open - air.shade.rgb, float3(0.0)) * shaded;
    const uint rooms = min(uint(air.eye.y), kMostRooms);
    if (rooms == 0u)
    {
        return open * (1.0 - passes) - missed;
    }
    uint first = 0u;
    while (first < rooms && air.rooms[first].extent.w < unseen)
    {
        ++first;
    }
    float3 added = float3(0.0);
    float outside = 1.0 - passes;
    // A way that ends in a room it begins in has nothing left for those after it.
    for (uint each = first; each < rooms && outside > 1e-6; ++each)
    {
        const float2 part = partOf<bent>(air, each, start, toward, far);
        if (!(part.y > part.x))
        {
            continue;
        }
        const Room room = air.rooms[each];
        const uint bits = takersOf(room);
        uint before = ((bits & 0x7fffffffu) >> first) << first;
        // Those that share air among them, which leave the rest between them.
        uint tangled = 0u;
        for (uint left = (bits & 0x80000000u) != 0u ? before : 0u; left != 0u; left &= left - 1u)
        {
            const uint shared = takersOf(air.rooms[firstbitlow(left)]) & before;
            tangled |= shared != 0u ? shared | (left & (0u - left)) : 0u;
        }
        const float into = airPassesAt<bent>(air, start, toward, part.x, far, passes);
        const float outOf = airPassesAt<bent>(air, start, toward, part.y, far, passes);
        float own = tangled == 0u ? into - outOf
                                  : airPastOthers<bent>(air, tangled, start, toward, part, far, passes);
        // Each of the others takes its own part of it.
        for (before &= ~tangled; before != 0u; before &= before - 1u)
        {
            const float2 other = partOf<bent>(air, firstbitlow(before), start, toward, far);
            if (min(part.y, other.y) > max(part.x, other.x))
            {
                own -= (other.x > part.x ? airPassesAt<bent>(air, start, toward, other.x, far, passes) : into) -
                       (other.y < part.y ? airPassesAt<bent>(air, start, toward, other.y, far, passes) : outOf);
            }
        }
        added += own * room.light.rgb;
        outside -= own;
    }
    return added + max(open * max(outside, 0.0) - missed, float3(0.0));
}

// How much light nobody sees come or go beside `shown`, which is at `exposure`:
// under a step of the picture's 255, which are finest next to black.
float unseenBeside(float3 shown, float exposure)
{
    return (0.0003 + 0.009 * saturate(min(shown.r, min(shown.g, shown.b)))) / max(exposure, 1e-12);
}

// The light the air before `placed`, relative to the eye, adds, of whose
// light `passes` arrives.
public float3 airBefore(Air air, float3 placed, float passes)
{
    const float far = max(length(placed), 1e-6);
    return airAdded<false>(air, float3(0.0), placed / far, far, passes, 0.0, 0.0);
}

// `light` at `placed`, relative to the eye, seen through the air: what
// arrives of it and the air's own, both at `exposure`, `shaded` of which the sun does
// not reach (`airShaded`).
public float3 airOver(Air air, float3 placed, float3 light, float exposure, float shaded = 0.0)
{
    const float passes = airPasses(air, placed);
    const float far = max(length(placed), 1e-6);
    const float3 arrives = bounded(light) * passes;
    const float unseen = unseenBeside(arrives, exposure);
    return bounded(arrives + airAdded<false>(air, float3(0.0), placed / far, far, passes, unseen, shaded) * exposure);
}

// `light` at `placed`, relative to `start`, seen from there through the air:
// a way from the eye goes on past `start` so, bent there by a mirror.
public float3 airOnward(Air air, float3 start, float3 placed, float3 light, float exposure)
{
    const float passes = airPassesFrom<true>(air, start, placed);
    const float far = max(length(placed), 1e-6);
    const float3 arrives = bounded(light) * passes;
    const float unseen = unseenBeside(arrives, exposure);
    return bounded(arrives + airAdded<true>(air, start, placed / far, far, passes, unseen, 0.0) * exposure);
}

// The sky's `light` seen along `toward` through all the air there is.
public float3 airOverSky(Air air, float3 toward, float3 light, float exposure, float shaded = 0.0)
{
    const float passes = airPassesSky(air, toward);
    const float unseen = unseenBeside(light * passes, exposure);
    return bounded(light * passes + airAdded<false>(air, float3(0.0), toward, 1e7, passes, unseen, shaded) * exposure);
}

// The light at `placed`, relative to the eye, of which `seen` arrived with
// the air's: the air before `placed` taken off again, for a surface there
// that lets it through and is itself seen through that air.
// `exposure` is the picture's, as where the air came over it.
public float3 airOff(Air air, float3 placed, float3 seen, float exposure, float shaded = 0.0)
{
    const float passes = max(airPasses(air, placed), 1e-4);
    const float far = max(length(placed), 1e-6);
    const float unseen = unseenBeside(seen * exposure, exposure);
    const float3 added = airAdded<false>(air, float3(0.0), placed / far, far, passes, unseen, shaded);
    return max(seen - added, float3(0.0)) / passes;
}

// The same for the part of a way that goes on past `start`, `placed` relative
// to that.
public float3 airOffFrom(Air air, float3 start, float3 placed, float3 seen, float exposure)
{
    const float passes = max(airPassesFrom<true>(air, start, placed), 1e-4);
    const float far = max(length(placed), 1e-6);
    const float unseen = unseenBeside(seen * exposure, exposure);
    return max(seen - airAdded<true>(air, start, placed / far, far, passes, unseen, 0.0), float3(0.0)) / passes;
}

// The volume the shade in the air is gathered in along the view (`mist.slang`): its
// cells across, down and ahead of the eye, and the meters ahead its steps begin and
// end at, each as many times as long as the one before. What lies past the end is as
// the sky has it.
public static const int3 kShadeCells = int3(128, 72, 32);
static const float kShadeNearest = 0.5;
static const float kShadeFarthest = 6000.0;
static const float kShadeGrowth = log2(kShadeFarthest / kShadeNearest) / float(kShadeCells.z);

// How far ahead of the eye the step `at` begins, in meters.
public float shadeAhead(float at)
{
    return at <= 0.0 ? 0.0 : kShadeNearest * exp2(at * kShadeGrowth);
}

// Which step is `ahead` of the eye: the other way round.
public float shadeStep(float ahead)
{
    return log2(max(ahead, 1e-6) / kShadeNearest) / kShadeGrowth;
}

// How much of the air's light may be told wrong where that saves the asking.
public static const float kShadeUnseen = 0.004;

// How much of all the light there is comes from air before a place that the sun does
// not reach, seen at `seen` of the picture and `ahead` of the eye, by what is gathered
// in `gathered`. `passes` of its light comes through that air: what so little of it
// takes that nothing is read comes in by and by, without a line.
public float airShaded(
    Air air, Texture3D<float4> gathered, SamplerState filtered, float2 seen, float ahead, float passes)
{
    if (air.shade.w <= 0.0 || passes > 1.0 - kShadeUnseen)
    {
        return 0.0;
    }
    // A cell holds what the shaded air up to its end has put in: before the first
    // one's end there is less, and none at the eye.
    const float along = shadeStep(min(ahead, kShadeFarthest));
    const float3 at = float3(seen, (along - 0.5) / float(kShadeCells.z));
    const float begun = saturate((1.0 - passes) / kShadeUnseen - 1.0);
    return gathered.SampleLevel(filtered, at, 0.0).r * saturate(along) * begun * air.shade.w;
}
