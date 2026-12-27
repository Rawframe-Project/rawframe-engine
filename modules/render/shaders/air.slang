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

// The most stretches of a way that rooms of their own light take, the nearest
// where there are more. Rooms in a row of one light take one together.
static const uint kMostStretches = 6u;

// A room of the World, a box: where the eye is in it, along its axes, and its
// row; its half sides, and how much light a way sees more or less at the most
// where it and those before it had the air of the rooms they stand in; how it is
// turned (a quaternion); and the light the air in it scatters. The rooms come in
// the order a place takes them, and those that follow one another with one light
// are a row.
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
    // and what the haze takes of red, over what it takes of green, which is
    // over a half where there is any air at all.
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
    // Where the eye is above their height, in meters; how many rooms there
    // are; which holds the eye, the first where several do, counted from one,
    // nought for none; and what the haze takes of blue, over what it takes of
    // green, which its extinction is of. The mist takes all alike.
    public float4 eye;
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

// What the haze takes of each color, over what it takes of green.
float3 hazeOf(Air air)
{
    return float3(air.around.w, 1.0, air.eye.w);
}

// The extinction at a power, over that at the layer's height.
float2 thickness(float2 power)
{
    return exp(min(power, float2(kThickest)));
}

// How much of the light from `placed`, relative to `start`, arrives there:
// the part of a way from the eye that goes on past `start`, itself relative to
// the eye, as one bent there by a mirror does. One not `bent` starts at the
// eye, whatever `start` says, and costs nothing for it. Of each color its own
// share: a fine haze takes more of the blue, so the light it adds instead is
// bluer near by than endlessly far.
float3 airPassesFrom<let bent : bool>(Air air, float3 start, float3 placed)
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
    const float2 depths = air.layers.xy * clamp(mean, float2(0.0), float2(exp(kThickest))) * far;
    return exp(-(depths.x * hazeOf(air) + depths.y));
}

// How much of the light from `placed`, relative to the eye, arrives.
public float3 airPasses(Air air, float3 placed)
{
    return airPassesFrom<false>(air, float3(0.0), placed);
}

// How much of the light from endlessly far along `toward` arrives: none
// through a layer that never thins, or from below the level, where the way
// goes down into the layer without end, however far above it the eye is.
float3 airPassesSky(Air air, float3 toward)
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
    return exp(-(depths.x * hazeOf(air) + depths.y));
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

// The same light as `airAdded`'s, for a way that ends in the room the eye is in,
// as most from inside one do: a box holds all between two places in it. Of the
// rooms that come before that one, and have the air where they share it, the way
// may go through one; the `first` looked at is the first one not passed over.
// False for any other way, which has to be sorted.
bool airWithin(Air air, float3 toward, float far, float3 passes, uint first, out float3 added)
{
    added = float3(0.0);
    const uint own = uint(air.eye.z);
    if (own <= first)
    {
        return false;
    }
    const Room room = air.rooms[own - 1u];
    if (any(abs(room.eye.xyz + unturned(room.turn, toward) * far) > room.extent.xyz))
    {
        return false;
    }
    added = room.light.rgb * (float3(1.0) - passes);
    bool met = false;
    for (uint before = first; before + 1u < own; ++before)
    {
        const float2 part = through(air.rooms[before], air.rooms[before].eye.xyz, toward, far);
        if (!(part.y > part.x))
        {
            continue;
        }
        if (met)
        {
            return false;
        }
        met = true;
        const float3 into = airPassesFrom<false>(air, float3(0.0), toward * part.x);
        const float3 outOf = airPassesFrom<false>(air, float3(0.0), toward * part.y);
        added += (air.rooms[before].light.rgb - room.light.rgb) * max(into - outOf, float3(0.0));
    }
    return true;
}

// The light the air adds along `toward` as far as `far` meters, past which
// `passes` arrives: a room's own where the way goes through one, and the open
// air's elsewhere. Where rooms share a stretch, the first has it. A `bent` way
// is from `start`, relative to the eye. It may be off by `unseen`: the first
// rooms, whose air is so near that of the ones they stand in, are passed over, as
// a table's in a coach.
float3 airAdded<let bent : bool>(Air air, float3 start, float3 toward, float far, float3 passes, float unseen)
{
    const float3 open = airLight(air, toward);
    const uint rooms = min(uint(air.eye.y), kMostRooms);
    if (rooms == 0u)
    {
        return open * (1.0 - passes);
    }
    uint first = 0u;
    while (first < rooms && air.rooms[first].extent.w < unseen)
    {
        ++first;
    }
    float3 within;
    if (!bent && airWithin(air, toward, far, passes, first, within))
    {
        return within;
    }
    // Where the way enters and leaves each stretch, and the room it is of.
    float2 stretches[kMostStretches];
    uint of[kMostStretches];
    uint count = 0u;
    for (uint each = first; each < rooms; ++each)
    {
        // Most ways pass most rooms by: past the ball round one, no more of it
        // is looked at.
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
            continue;
        }
        const float2 part = through(air.rooms[each], eye, toward, far);
        const float enters = part.x;
        const float leaves = part.y;
        if (!(leaves > enters))
        {
            continue;
        }
        uint at = 0u;
        while (at < count && (air.rooms[of[at]].eye.w != air.rooms[each].eye.w || enters > stretches[at].y ||
                              leaves < stretches[at].x))
        {
            ++at;
        }
        if (at < count)
        {
            stretches[at] = float2(min(stretches[at].x, enters), max(stretches[at].y, leaves));
        }
        else
        {
            if (count == kMostStretches)
            {
                // The farthest goes, and those after it move up, so they stay
                // in the order a place takes them.
                uint last = 0u;
                for (uint held = 1u; held < kMostStretches; ++held)
                {
                    last = stretches[held].x >= stretches[last].x ? held : last;
                }
                if (enters >= stretches[last].x)
                {
                    continue;
                }
                for (uint moved = last + 1u; moved < kMostStretches; ++moved)
                {
                    stretches[moved - 1u] = stretches[moved];
                    of[moved - 1u] = of[moved];
                }
                --count;
            }
            stretches[count] = float2(enters, leaves);
            of[count] = each;
            ++count;
        }
    }
    // From one end of a stretch to the next, each part with the light of the
    // first that holds it.
    float3 added = float3(0.0);
    float3 before = float3(1.0);
    float from = 0.0;
    for (uint step = 0u; step < 2u * kMostStretches && count > 0u && from < far; ++step)
    {
        float next = far;
        uint holds = kMostStretches;
        for (uint at = 0u; at < count && holds == kMostStretches; ++at)
        {
            if (stretches[at].x > from)
            {
                next = min(next, stretches[at].x);
            }
            else if (stretches[at].y > from)
            {
                next = min(next, stretches[at].y);
                holds = at;
            }
        }
        const float3 after = next < far ? clamp(airPassesFrom<bent>(air, start, toward * next), passes, before) : passes;
        added += (before - after) * (holds < kMostStretches ? air.rooms[of[holds]].light.rgb : open);
        before = after;
        from = next;
    }
    return added + open * max(before - passes, float3(0.0));
}

// How much light nobody sees come or go beside `shown`, which is at `exposure`:
// under a step of the picture's 255, which are finest next to black.
float unseenBeside(float3 shown, float exposure)
{
    return (0.0003 + 0.009 * saturate(min(shown.r, min(shown.g, shown.b)))) / max(exposure, 1e-12);
}

// The light the air before `placed`, relative to the eye, adds, of whose
// light `passes` arrives.
public float3 airBefore(Air air, float3 placed, float3 passes)
{
    const float far = max(length(placed), 1e-6);
    return airAdded<false>(air, float3(0.0), placed / far, far, passes, 0.0);
}

// `light` at `placed`, relative to the eye, seen through the air: what
// arrives of it and the air's own, both at `exposure`.
public float3 airOver(Air air, float3 placed, float3 light, float exposure)
{
    const float3 passes = airPasses(air, placed);
    const float far = max(length(placed), 1e-6);
    const float3 arrives = bounded(light) * passes;
    const float unseen = unseenBeside(arrives, exposure);
    return bounded(arrives + airAdded<false>(air, float3(0.0), placed / far, far, passes, unseen) * exposure);
}

// `light` at `placed`, relative to `start`, seen from there through the air:
// a way from the eye goes on past `start` so, bent there by a mirror.
public float3 airOnward(Air air, float3 start, float3 placed, float3 light, float exposure)
{
    const float3 passes = airPassesFrom<true>(air, start, placed);
    const float far = max(length(placed), 1e-6);
    const float3 arrives = bounded(light) * passes;
    const float unseen = unseenBeside(arrives, exposure);
    return bounded(arrives + airAdded<true>(air, start, placed / far, far, passes, unseen) * exposure);
}

// The sky's `light` seen along `toward` through all the air there is.
public float3 airOverSky(Air air, float3 toward, float3 light, float exposure)
{
    const float3 passes = airPassesSky(air, toward);
    const float unseen = unseenBeside(light * passes, exposure);
    return bounded(light * passes + airAdded<false>(air, float3(0.0), toward, 1e7, passes, unseen) * exposure);
}

// The light at `placed`, relative to the eye, of which `seen` arrived with
// the air's: the air before `placed` taken off again, for a surface there
// that lets it through and is itself seen through that air.
// `exposure` is the picture's, as where the air came over it.
public float3 airOff(Air air, float3 placed, float3 seen, float exposure)
{
    const float3 passes = max(airPasses(air, placed), float3(1e-4));
    const float far = max(length(placed), 1e-6);
    const float unseen = unseenBeside(seen * exposure, exposure);
    const float3 added = airAdded<false>(air, float3(0.0), placed / far, far, passes, unseen);
    return max(seen - added, float3(0.0)) / passes;
}

// The same for the part of a way that goes on past `start`, `placed` relative
// to that.
public float3 airOffFrom(Air air, float3 start, float3 placed, float3 seen, float exposure)
{
    const float3 passes = max(airPassesFrom<true>(air, start, placed), float3(1e-4));
    const float far = max(length(placed), 1e-6);
    const float unseen = unseenBeside(seen * exposure, exposure);
    return max(seen - airAdded<true>(air, start, placed / far, far, passes, unseen), float3(0.0)) / passes;
}
