# The camera and the light

What a 3D picture looks like is made of components: the camera and its effects on the client's own player, and the sun, the sky and the air on any entity. They are types of `rawframe.model`; a server carries them as plain values and draws nothing. How it is drawn is in [rendering internals](../internals/rendering.md), and the settings a player's device decides, as shadow sizes and antialiasing, are among [the client's picture settings](exporting.md).

## The camera and its effects

A game declares a component for each effect it wants, attaches them to the player's entity, and fills them in a present system:

```text
component 67ca0422-9c21-40e5-bc10-083deaeff406 lighting.occlusion rawframe.model.AmbientOcclusion
component 477b7caf-1743-41df-828a-9a73f450ae2c lighting.bloom rawframe.model.Bloom
presentation lighting.occlusion lighting.bloom on player
present lighting.lens lens read lighting.orbit write lighting.occlusion write lighting.bloom
```

```kest
fn lens(count: i32, orbits: [Orbit], hidden: [model.AmbientOcclusion], blooms: [model.Bloom]) {
    let i = 0
    while i < count {
        hidden[i] = model.AmbientOcclusion(0.8, 1.0)
        blooms[i] = model.Bloom(0.04, 0.0)
        i = i + 1
    }
}
```

`games/lighting` is a small game that does this, with its `Camera` in the same way. Fields stand in the order the type has them. An effect that is there but not filled in yet, all nought, does nothing; a `Camera` whose `fovY` or `near` is nought draws nothing at all.

| Component | Fields | What it does |
|---|---|---|
| `Camera` | `offsetX`, `offsetY`, `offsetZ`, `yaw`, `pitch`, `fovY`, `near`, `exposure`, `tonemapper`, `anchor`, `roll` | Where the eye is and where it looks, in meters and radians. `exposure` is its EV100: 15 for a sunny day, lower for dimmer scenes. `anchor` says what the offsets are from: `model.FOLLOW`, the entity it is on; `model.FIXED`, the World's origin, for a view that stays put; or `model.RIDE`, the entity with its turn, so offsets, `yaw`, `pitch` and `roll` are in its axes: a seat in a coach or a plane then banks with it. `roll` leans the eye's head to its right, in radians. A headset looks where the head does and is never leaned by either: its player only faces the way the seat does, so a `RIDE` that passes through straight up or down, as in a loop, turns the player half round in one picture. |
| `Clearance` | `radius`, `height`, `settle`, `collisionClass` | Keeps the eye out of walls, trunks and the ground, for a view of the player from outside. [Below](#a-camera-that-stays-out-of-walls). |
| `AutoExposure` | `minimum`, `maximum`, `brighten`, `darken`, `compensation`, `low`, `high`, `centered`, `dark`, `bright`, `darkCompensation`, `flat` | The exposure measured from the picture and kept between two EV100. It moves by `brighten` and `darken` EV a second. `low` and `high` are the shares of the darkest and up to the brightest pixels it goes by, as 0.1 and 0.9. `centered`, up to one, lets the middle of the picture count more: at one, sixteen times a corner. Each hour looks like itself: the meter's gray is a tenth of white, and a clear noon (EV100 15) is a stop and a half brighter than it, a lit room by night (6) half a stop, a dusk (3) half a stop darker and a night (-1) two and a half. `compensation` makes every hour that many stops brighter still, as a player's brightness slider does. For other numbers of your own, name `dark` and, above it, `bright`: a picture measured at EV100 `dark` or less is then `darkCompensation` stops from the gray, one at `bright` or more `compensation`, and one between them its share of both. Keep the two ends at least twice as many EV apart as the compensations differ in stops: closer than they differ, the crossing is nearly a step, and wavering light there moves the picture by the whole difference. `flat` holds every hour to the gray, but for the compensations. |
| `LocalExposure` | `shadows`, `highlights` | A dim room and the day outside its window, both shown. Places darker than middle grey are lifted toward it by the share `shadows`, and brighter ones lowered by `highlights`, up to 0.9. A half does much, and past that a picture turns flat. What is within a stop of its neighbors keeps its contrast, and an evenly lit picture hardly changes. `AutoExposure` still measures the light as it is, and `Bloom` adds a lamp's glow as strong as without it. |
| `Grading` | `slopeR` to `slopeB`, `offsetR` to `offsetB`, `powerR` to `powerB`, `saturation`, `contrast`, `temperature`, `tint`, `table` | White balance and color, [below](#white-balance-and-color). |
| `Bloom` | `intensity`, `threshold` | Bright light spread wide, as a lens spreads it. With no `threshold` that share of the whole picture is spread, and 0.04 is a good start. With one, only what is brighter spreads and is added: one is the light the exposure makes white. Then 0.02 is a good lens's share, which leaves what stands before a low sun its form, and 0.1 an eye's, whose veil hides it. The glow is made of eight rings, each twice as wide as the one before and with an eighth of the share, so it falls with the square of the angle as an eye's does. A glow is as wide a part of the picture's height at any number of lines, upright or level, so a view of fewer degrees shows it narrower; an upright picture shows somewhat more of it. |
| `AmbientOcclusion` | `radius`, `intensity` | Corners and gaps take less of the light from all around, by what stands within `radius` meters. An intensity of one is as it is found. |
| `ContactShadows` | `length` | The sun's small shadows where things touch, looked for over that many meters. |
| `ScreenSpaceReflections` | `distance` | Smooth surfaces reflect what the view saw the frame before, up to that many meters off. It needs `scene.anti_aliasing` at `taa`. |
| `DepthOfField` | `focus`, `aperture` | Sharp at `focus` meters, blurred before and behind it as by a lens of that f-number: 1.4 blurs much, 16 little. |
| `MotionBlur` | `shutter` | What moves is smeared over that share of a frame's time. A half is a film camera's. |
| `PostProcess` | `material`, `weight` | The game's own effect: a material of the kind `post_process`, run over the picture `weight` of the way, so a fade is a weight that moves. A camera may have several, a component each, run in the order the game declares them. `games/plaza` has one, `warmth.rfmaterial`. |

`tonemapper` says how light brighter than a screen is brought onto one:

- `model.NATURAL`, the default: bright light is bent down and keeps its color, so a sunset stays orange and a clear sky blue, and only what is far past white goes to white.
- `model.AGX`: as Blender shows it, paler the lighter it is, and with softer shadows, for a game that grades its picture itself.
- `model.ACES`: a film's stronger contrast. It turns bright orange to yellow and bright blue pale.
- `model.PBR_NEUTRAL`: colors as they were authored, for a product or a picture on a wall.
- `model.LINEAR`: no bend at all, for measuring.

Middle grey comes out the same in all of them, so an `exposure` need not change with it. A game's own `Grading` is made for one of them: look at it again after a change. On a screen with a high range the picture is the same as on any other.

## A camera that stays out of walls

A camera behind its player ends up inside a wall as soon as the player stands with their back to it. A `Clearance` beside the `Camera` prevents that: a ball of `radius` meters goes from `height` meters above the player's pose, which may be its middle or its feet, toward the eye, and where something stops it, there the eye is.

```text
component 4c1e7a90-83d2-4f6b-a5c7-19e0b2d4f683 mygame.clearance rawframe.model.Clearance
presentation mygame.camera mygame.clearance on player
```

```kest
clearances[i] = model.Clearance(0.25, 0.6, 0.5, 0)
```

- **It comes in at once and goes out slowly:** nineteen twentieths of the way in `settle` seconds, however many pictures a second there are. A half is a good start. With nought it jumps out, and at every trunk one passes. After a cut it starts where it has to be.
- **The radius** is to be no more than the player's own, or a wall at the player's shoulder holds the eye at the start. Where the pose is the player's feet, the `height` is to be more than the radius, or the look starts in the ground they stand on. And it is to be at least 1.6 times the camera's `near`, or the corners of the picture reach into the wall; more for a wider view than a `fovY` of a radian.
- **Only static bodies hold it:** walls, ground, terrain, the trunks of a stand. The player's own parts, other players, crates and doors do not, and neither do the walls of a train one rides in. There, keep the offset shorter than the carriage.
- **What is to let it by** is said by a collision class. Give the camera one with `collisionClass`, and rule that it and the class of the thin posts `ignore` each other. A camera with a class is also stopped by a mesh with `sensor=true`, such as [the surface of a river](gameplay-in-kest.md#doors), unless its class ignores that too.
- **It needs** a game with `physics3d` whose client predicts its player. Without that the client has no walls to ask, and the eye is where the `Camera` puts it. The camera of a render texture is not kept clear either, and in a headset, where the eye is the player's own head, leave the component out.

## A cut to another place

What a view shows for the first time has to go to the graphics card, a part of it each frame. After a cut to a new place the hills or the trees can therefore be missing for some pictures. A game that knows its next camera says so with a `Coming`, on any entity of the client's:

```text
component 9f0c5d1e-6a43-4b7e-8f35-2d1c7b90a6e4 mygame.next rawframe.model.Coming
```

```kest
nexts[i] = model.Coming(120.0, 14.0, -30.0, 1.57, -0.1, 0.9, model.FIXED, 0.0)
```

Its fields are those of a `Camera` with the same names: `offsetX`, `offsetY`, `offsetZ`, `yaw`, `pitch`, `fovY`, `anchor`, `roll`. Nothing is drawn for it. What that camera would show, and what casts shadows into it, is loaded before all else that is out of view, and its materials' own shaders are compiled first.

- **Name it early.** At most some 4 MB go ahead in a frame, so a view of 100 MB takes half a second at 60 frames a second, and longer while the present view has much to load itself. Two seconds are a good start, and a game that knows its cuts can name them all the time.
- **Its rooms come with it:** the pictures of the reflection probes it would show go before its models. A room that is in view on both sides of the cut and changes its picture there shows the last one for some pictures.
- **A model that is hidden until the cut counts,** by [`model.HIDDEN`](#what-casts-a-shadow) or by a scale or an alpha of nought. Prefer `model.HIDDEN`: the model keeps its scale, so it is loaded by the size it will have. One with no `mesh` yet does not count: give it its mesh and hide it.
- **A material's own shader takes longest:** a second or more each on a player's first start, when the graphics driver knows none of them. The first picture waits only for those it shows, and the others follow behind it. A model that is shown before its shader is ready looks plainer until it is, and the log has a line `scene_program_late` for it.
- **At most four count,** in the order of their entities. One whose `fovY` is nought is none, so it can stay where it is between two cuts.
- **Only what the client holds can be loaded.** What the server has not sent yet, or what is still read from the disk, comes later.

## White balance and color

`Grading` works on the scene's light, before it is mapped for display, in this order:

1. `temperature` and `tint` balance the white: above nought warmer and more magenta, below cooler and greener, from about -1 to 1. One of `temperature` is a hundred mireds of daylight, so -1 takes the light of 3,940 K for white and 1 that of 18,600 K, where nought takes 6,504 K. For a light of so many kelvins it is `1.5375 - 10000 / kelvins`: -2.03 for a lamp of 2,800 K. It is held between -2.5 and 1.5, and `tint` between -1.5 and 1.5. At a low sun everything white is orange; a `temperature` below nought takes that back in part, as an eye or a camera does.
2. Each channel times its `slope`, plus its `offset`, to the power of its `power`.
3. `saturation`, where one keeps the color and nought is grey, and `contrast` about middle grey.
4. `table`, a game texture cooked from a `.cube` file, looked up last. Nought is none.

Slopes, powers, saturation and contrast are one where they change nothing. **All of them nought grades nothing**, so a game that wants the white balance alone still gives the ones:

```kest
grades[i] = model.Grading(1.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 1.0, -0.4, 0.0, u64(0))
```

## The sun, the sky and the air

A game declares at most one of each. Without a `Sun` and a `Sky` it is a clear noon. That is where the component is not declared: one that is there and all nought is a sun and a sky without light, and a `SkyLight` with a `share` of nought keeps the sky's light from every surface. The others do nothing at nought. The server sets them where the game replicates the component; where not, each client's own systems do.

| Component | Fields | What it does |
|---|---|---|
| `Sun` | `directionX`, `directionY`, `directionZ`, `illuminance`, `color`, `angle`, `above` | The way its light travels and how much, in lux: about 100,000 at noon. `model.kelvin` gives a color by its temperature. `angle` is how wide its disc is, in radians, 0.0093 for the real one; a wider one has softer shadows. `above` is its light above the air instead, in lux: some 128,000 for the Earth's sun, 0.3 for a full moon, with `color` as it is up there, near white for both. Then the engine works out what a clear air and the ground let through, and `illuminance` counts for nothing: a low sun is red and weak, its disc, its glow and the land alike, none is left once it has set, and the clouds burn red for some minutes more. At nought the light is `illuminance` in `color` wherever it comes from, from below as well, as for a world without air. A sun that is switched off has both at nought. |
| `SunDisc` | `share`, `halo`, `spread` | The sun as the sky shows it, a disc and a glow round it. `share` is how many times as bright the disc is as the `Sun`'s light makes one of its `angle`: one is the true one, at any hour, and a `Bloom` with a `threshold` gives it the glow a lens has. `halo` is a glow of the game's own beside that, in cd/m², a 2.7th as bright every `spread` radians further out; nought is none. It is in the `Sun`'s `color`, and where the `Sun` names `above`, it reddens and sets with the sun. |
| `Stars` | `luminance`, `twinkle`, `count` | Points of light behind the clouds, `count` over the whole sky: about 9,000 as the eye sees them. `luminance` is the brightest one's in cd/m². A bright sky hides them, so they may stay on by day. A million is the most. |
| `Clouds` | `cover`, `streaks`, `size`, `height`, `windX`, `windZ`, `bearing`, `sunlight`, `color` | Two flat layers over the sky, lit by the sun and the sky: heaps over a `cover` of it, each `size` meters across and `height` meters up, and thin `streaks` four times as high, drawn out along `bearing`, in radians from the World's X toward its Z. Set that once: another one lays the streaks anew. They drift with their own wind, the same for every player while it stays. `sunlight` is how many times the sun's light up there (the `Sun`'s `above`) they have: one is what is so, and at nought the sun does not light them. A `size` of nought is no clouds. Under heaps the whole scene has less of the sun, by the share they cover, and of the sky, and gets the heaps' own light: a half cover hardly darkens it, and a closed one leaves a quarter of a clear day's light, no sharp shadows and no sun on the water. No single cloud casts a shadow, and streaks take nothing. A `Mirror` shows clouds and stars; they are in no `ReflectionProbe`. |
| `SunShadows` | `distance`, `first` | How far the sun's shadows reach, and how far the first and sharpest of their maps does: a few meters for a room, ten or twenty for open land. |
| `Sky` | `luminance`, `color`, `ground`, `environment` | The light from all around in cd/m², about 5,000 on a clear day; and a picture of the sky, which is seen, lights and is reflected. |
| `SkyLight` | `share`, `luminance`, `above`, `below` | How much of the sky's light the surfaces take, apart from how the sky looks, and a light from above and below that no picture holds. |
| `ClearSky` | `haze` | A clear sky worked out from where the `Sun` stands and its `above`, in a picture's place: blue by day, gold and red round a low sun, and the last light of a dusk. It is seen, lights, is reflected and colors the air as a picture does. `haze` is how deep the haze is straight up. 0.03 is the air after rain or in the mountains, with a deep blue sky and a dusk that is red down to the horizon; 0.1 a usual clear day over land; 0.3 a hazy summer's, pale all over, with a wide white glow round the sun and a dull band over the horizon at dusk; 2 is the most. The `Sky`'s `luminance` in its `color` is then the light the sky has of its own, as by night, over all of it, and `ground` what lies under the horizon; without a `Sky` it has none of its own. A `Sky` with an `environment` keeps its picture. |
| `SkyChange` | `environment`, `share` | The picture the sky changes to and how far it has gone, for an evening without a step. |
| `Fog` | `visibility`, `depth`, `mist`, `mistDepth`, `height`, `start`, `color`, `glow` | The air: a haze and a mist, each by how many meters one sees through it and by how it thins upward. `glow`, up to 0.95, makes it brighter toward the sun. |
| `Wind` | `velocityX`, `velocityZ`, `gust`, `gustSize` | What bends plants and carries smoke. |
| `WindSource` | `radius`, `length`, `reach`, `along`, `outward`, `around`, `carry`, `settle`, `spread`, `rough` | Air moved at a place, over the wind: a fan, a blast, an eddy, or the wake of what goes by. Any number of entities may have one; put it on a coach or a runner, give it a `carry` and a `rawframe.physics3d.velocity`, and the plants beside it bow as it passes and settle behind it. Physics writes the velocity of a body; a system that moves the entity by its pose writes it too. A client draws the wake only if the game replicates that velocity: the pose alone does not say how fast it goes. In a 2D game its forward is its pose's +x, its speed `rawframe.physics2d.velocity`, and rules and bodies feel it, while nothing 2D is drawn bent by it. Particles feel the World's wind alone. |

A sun that moves, with its `above` named, colors its own light by its height and takes it away as it sets. Two things do not follow by themselves:

- **The sky,** unless the game has a `ClearSky`, which follows the sun from noon to night with nothing else to set. Without one its color, its picture and its `luminance` stay as the game gives them, whatever the sun does: set them for the hour too, and go from picture to picture by a `SkyChange`.
- **The eye.** Five degrees up the sun gives what faces it a seventh of its light at 60 degrees, and level ground a seventieth. An `exposure` set for noon makes that hour dark: set it by the hour, or let an `AutoExposure` find it.

A day from one line for the sun, where `height` is the sun's in radians:

```kest
suns[i] = model.Sun(-math.cos(height), -math.sin(height), 0.0, 0.0, 0xFFFFFFFF, 0.0093, 128000.0)
skies[i] = model.Sky(0.002, 0x8FA8FFFF, 0x7C7C7CFF, u64(0))
clears[i] = model.ClearSky(0.1)
```

The sky is a picture's thing and never the World's: the sun's place is, and each client works out its own sky from it. So a rule of the game goes by the sun's height and not by how light the sky is. A `ClearSky` is the sky as it is seen from the ground, not from space or from a high mountain, and a `haze` that changes is taken over within about a second. A sun that jumps to another hour costs one late frame, some 15 ms of a desktop's processor, so let it jump where the picture cuts; one that moves on costs about a tenth of a millisecond a frame. The first sky is worked out while the game loads.

Rooms have light of their own from a `ReflectionProbe`, a box with a picture of what is seen from its middle, and a `LightVolume`, by which a room is bright at its window and dim at its back. A baked picture holds the room alone: through its windows and doors, what is smooth mirrors the sky of the hour, over the edge of what stands outside (land, stands and models). Lamps are `PointLight` and `SpotLight`, in lumens. A lamp's `radius` is how large what burns is, in meters: 0.1 for a table lamp's shade, and half its `range` at the most. The farther a thing stands from the surface it shades, the softer its shadow's edge, and what is smooth mirrors the lamp as large as it is seen from there. With 0 it is a point: hard shadows, and a dot for a mirror image. Soft shadows need `scene.anti_aliasing` at `taa`; glass, water and a headset's view keep the hard ones. Where a model shows what burns, such as a lit shade, mirrors and probes have that model in their pictures already: `drawn` says how much of the lamp it shows, and as much is left out of the lamp's own mirror image. With 1 only the model is mirrored.

A lamp without `shadows` shines through walls: one in the next room or in the tunnel outside lights what stands in here, and costs as much as if it were seen. Shadows stop it, and a room can stop it for less. A `Walls` with `closed` on the entity of its `ReflectionProbe` lets no lamp through the sides of the box. One in the box lights what is in it, wherever the box rides, and one that stands in no closed box lights what is in none. Use it for a room with walls all round: a coach, a cellar, a house. Leave it off for a yard, or for one of a row of rooms that make up a hall or a tunnel.

- Let the box end within the walls, or up to ten centimeters before their inner face, and never past the outer one: a wall that lies in the box is lit as the room is, on both faces. Where a wall curves in, take the box to its innermost place. What stands half in the box is parted there.
- A wall takes the light of the room's own picture and `LightVolume` on the side that faces into the box alone. An open box fades out a tenth of its size past its sides, whichever way a surface faces, so a thin wall there has some of the room's light on its outside too.
- A lamp in a door or a window lights both sides with a `Crossing` that `crosses` on its entity. So does one outside whose light should fall in through the glass; give that one `shadows`, or it comes through the wall too.
- Where closed boxes lie in one another, as a cupboard in a cellar, a lamp and what it lights belong to the one whose `ReflectionProbe` counts there: the higher `priority`, then the smaller box. A lamp in the cupboard does not light the cellar, nor the other way round, until it crosses.
- A lamp in a closed box that the view sees nothing of costs nothing.
- `rawframe-bake` says of a room it bakes which lamps would light something past its box, through a window or where the box and the wall do not meet (`lamp_strays`). Let that lamp cross, or mend the box.
- Smoke is lit by the lamps of the room it is in, and goes from one side of a wall to the other over forty centimeters.

## What casts a shadow

Every model that is drawn casts shadows, of the sun and of each lamp whose `shadows` is on. A `Casting` on its entity says otherwise, for all of that entity's models:

| `kind` | Drawn | Casts |
|---|---|---|
| `model.CASTS` | yes | yes, as without a `Casting` |
| `model.CASTS_NOTHING` | yes | no |
| `model.CASTS_UNSEEN` | no | yes |
| `model.HIDDEN` | no | no |

- **A lamp in its shade:** a silk shade lets light through, and to a shadow it is a wall. With `model.CASTS_NOTHING` on the shade alone, the lamp's shadows can be on, and the table under it holds the light back while the silk does not.
- **A stand-in:** a finely modelled chair that casts nothing, and a few plain boxes at its place that cast unseen. The shadow is plainer and costs less.
- **Hills in the distance:** a terrain shades far past the sun's shadow maps, by its heights alone. Hills that are drawn as models do not; a coarse terrain at their place that casts unseen does it for them. The shade reaches over the box about all of a view's terrains and no farther, so the valley must lie in it. Where two terrains lie over one another, the finer one's hills count. Keep the coarse one a little under hills that are drawn as models, or they stand in its shadow.
- **Hidden for a while:** the fine inside of a coach that is seen from afar with `model.HIDDEN`, and a plain one drawn in its place. A view named ahead with [`model.Coming`](#a-cut-to-another-place) brings what it would show of the hidden ones too, so they are there once they are shown.
- A system may change the `kind` at any time, as for a car's own body that casts nothing while the eye sits inside.
- The view's `ContactShadows` go by what is drawn. A model that casts nothing is passed over there too, and what stands behind it, which nobody sees, casts nothing in them either.

A lamp's shadows cost mostly what moves near it. What stands still to the lamp is drawn into them once and kept: a room round its lamp, and as well a coach round the lamp that rides in it, however fast it goes. What a material moves, as leaves in the wind, and a posed figure are drawn anew in every picture. So a furnished room may have many lamps that cast, while beside a tree in the wind each costs its full price.
