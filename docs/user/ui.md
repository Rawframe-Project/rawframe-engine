# UI

A game's UI is made of components: each `rawframe.ui.Node` on an entity a client mirrors is a node of that player's UI. Present systems write nodes as they write any presentation; the UI document arranges them; style classes give them their looks. How it works is in [UI internals](../internals/ui.md).

## Setting it up

```
component 043c72ce-e948-490a-80d6-e3a22fbdb695 tycoon.purse rawframe.ui.Node
component 9547d96d-27fb-4ec0-950c-a990145d2d97 tycoon.sign rawframe.ui.Node
presentation tycoon.purse tycoon.sign on player
present tycoon.purse purse read tycoon.owner write tycoon.purse
text tycoon.strings
font 8e12f827f47f7d51 Inter-Regular.ttf
styles tycoon.styles
ui tycoon.ui
label f1182d0420cc09a0 tycoon.strings hud.coins coins goal
```

- The **UI document** (`ui` line, `ui.document`) nests nodes inside others, says what each starts as, and which words it shows.
- **The size it is designed for:** `ui tycoon.ui designed 1920 1080` draws the whole UI larger or smaller with the player's view, words and edges sharp at each size: twice as large in one of 3840 by 2160, and two thirds in one of 1280 by 720. It takes the largest size at which the UI still fits both ways, so a wider view shows more room and nothing is cut off. `least 0.6` behind it keeps the UI from being drawn smaller than that, where words could not be read; in a view smaller still, what does not fit runs over its edge. Views count in logical pixels, so a system set to draw everything twice as large is not counted twice. Players who share a window have one size, that of the smallest view. Without `designed` a pixel of a node is always one of the window's logical ones.
- **A node at a point of the view:** `ui.fromView(x, y)` gives the offsets for an `absolute` node in no other, from a point of the player's view in the window's logical pixels, as the doors of `rawframe.view` give it, counted from the view's top left. The pointer is counted from the window's: take the left and top of `view.scenePlace()` off it first, which are not nought for a second player on one screen or between the bars of an [`aspect`](game-description.md). Never write such a point into a node as it is: a node's pixels are others where the UI is drawn larger or smaller, or where a notch covers an edge.
- **A name over a head,** an arrow to a goal or a ring round a target is such a node. A system of a `frame` line asks in every picture where the World's point shows. A present system runs once a game tick, so on a fast screen its node would stand still for some pictures while the head and the camera go on:

```kest
let shown = view.worldToPoint(heads[i].x, heads[i].y, heads[i].z)
let spot = ui.fromView(shown.x, shown.y)
names[i].xOffset = spot.x
names[i].yOffset = spot.y
names[i].transparency = 0.0
if shown.failure != 0 {
    names[i].transparency = 1.0
}
```

  The camera is the one of the picture before, so the node trails a fast turn by one picture. After a cut to another camera it stands for one picture where the old one had it: hide it in that picture. Each local player's systems ask their own view. There is no answer (`view.NO_VIEW`, `view.BEHIND_NEAR`) before the first picture and for what lies behind the camera: ask `failure`, as the point is then 0, 0. A simulation system always gets `view.NO_VIEW`, on a client too, since it must decide the same on a server. In a headset the answer is the game's camera's and not that of the player's eyes: put such words into the World there.

- **Style classes** (`styles` line, `ui.styles`) each give a look for a node's base and its hovered, pressed, focused and disabled states, only the parts given, with timed or spring transitions. A node names its class by `style` and keeps from it every part of its look it leaves at zero.
- **Words** come from string tables by key (`label` lines), with up to two arguments a node's `textValue` and `textSecond` give, so every word can be translated ([localization](localization.md)).

Nodes are laid out by flex rules with Scale+Offset sizes, kept within their least and most sizes (`minWidthScale`, `maxHeightOffset` and the like) and to an `aspect` where given, their children broken into lines with `flexWrap` (`one_line`, `lines`, `lines_reverse`), placed by `alignLines` and `lineGap` apart, and drawn with fills, borders, images, nine slices, shadows and gradients, faded as a group by a node's `transparency` (a class's `opacity`, which its transitions move) that multiplies down its subtree, over the scene and the canvas, in each local player's own view.

## Safe area

On a phone, a notch, rounded corners and the home indicator cover part of the screen. The UI is laid out inside what they leave clear. A node of the UI document may name edges in its `safeArea` (`["bottom", "left", "right"]`, in the order top, right, bottom, left): its padding on those edges is at least what is covered there, and a root naming any is laid out in the whole view, so a bar's or background's box reaches the screen's edge while its content stays clear. Present systems read what is covered of the player's view, in logical pixels on each side, with `ui.safeArea()`, to keep what matters of the scene in sight; it is zero in simulations and where nothing is covered.

## While the game loads

From the first frame of its window until the first whole picture, a player sees a plain dark ground instead of a half-made scene, and past half a second a thin bar with how far the loading is. Whole means that the World the player joined has come, every pipeline the picture needs is compiled, and every mesh and texture in view is there. The bar then goes the rest of its way, in 0.4 seconds at the most, and the screen fades in a quarter of a second. With several players on one screen it waits for the view of each.

It covers joining a server too, until the server refuses, the connection is lost, or nothing comes for five seconds. From then on the game's own UI can say what it knows of the connection.

While the screen is up, neither the game nor its UI gets the player's keys, presses or pointer: nobody can press what cannot be seen. They begin as it fades, a stick or a trigger held by then included. Input that a tool or an editor sends into a preview is refused with the error `loading` meanwhile.

- **The World a player joins** is every entity the server has told them of by the first state it sends, each there once its own first values are shown. What is made or comes near later is not waited for. Nor is what a server tells of later since it tells of at most `replication.mappings_per_publish` (4,096) at once.
- **It is waited for ten seconds at the most**, by the player's own clock, from the first of it that came; the rest arrives as they play. A World that takes longer needs an [interest](multiplayer.md), or more `replication.join_bytes_per_second`.
- The bar never goes back. When more turns out to be needed, it goes slower.
- A picture that lacks something for good, such as a mesh that cannot be read, is shown once nothing more has come for five seconds. A pipeline that is still being compiled counts as something coming, however long it takes; one that takes longer than a minute is named in the log (`pipeline_slow`), so a driver that never ends one is not taken for a server that does not answer. A render texture is not waited for: it fills in as it is drawn.
- A game may show [a picture of its own](#a-loading-picture-of-the-games-own) in place of the ground and the bar.
- `render.loading_screen = false` leaves the screen out. A run with `render.capture` never has it, nor has a headset, nor a preview while an editor looks into it.

### A game that begins with its player

The server runs from the moment it starts, so a race or a ride that does not wait has begun before anybody sees it. `view.loading()` of `rawframe.view` is true until the screen begins to fade. The game asks it in its sample function and sends in its input that it is ready:

```kest
into[0].ready = !view.loading()
```

```kest
// In a system of the server, before the first round.
if !begun {
    if anyReady() || waited >= LONGEST {
        begun = true
    } else if Ask.count() > 0 {
        waited = waited + 1
    }
}
```

- **Send that it is ready, and not that it loads.** The server takes a player's input for noughts until the first of it is heard, and again when none comes for four ticks, as from a client that stalls while it loads. Nought then has to mean "not yet".
- **Keep it.** Once somebody was ready the round has begun, whatever is heard after that.
- **Bound the wait, in ticks of the server.** A pipeline that takes minutes, a window that is minimized, or a changed client can keep a player from ever being ready. Take some times the longest first start you have seen on the slowest machine you mean to serve, such as a minute and a half for one of 20 seconds, and less where others wait for that player.

A bot, a client without a loading screen, and one in a headset are ready at once.

### A loading picture of the game's own

A `loading <file>` line in the [game description](game-description.md) names a `ui.loading` document: a ground, and up to sixteen layers over it, the later over the earlier. It is part of the cooked game (`kest.game_resource`). A game that runs from its own files (`kest.game`) shows the engine's ground and bar.

```json
{
  "kind": "ui.loading",
  "formatVersion": 1,
  "ground": "#1b1420ff",
  "layers": [
    {
      "name": "evening",
      "image": "5f0c6a1b2d3e4f50",
      "fit": "cover"
    },
    {
      "name": "line",
      "on": "evening",
      "color": "#ffc45cff",
      "y": "73.5%",
      "width": {
        "from": "5%",
        "to": "95%"
      },
      "height": "3"
    }
  ]
}
```

- **A layer** is a `color` (`#rrggbbaa`), or an `image` that a `texture` line names, multiplied by the color where it has both. `x` and `y` are its top left corner. Without lengths it fills what it lies on. What lies past the view is cut.
- **A length** is a share of what the layer lies on, pixels of a view 1080 high, or both: `"50%"`, `"40"`, `"50%-20"`.
- **`from` and `to`** are for a loading that has begun and one that is done. In between, the layer is where the loading's share puts it, so the line above grows. An image with an `x` of its own that moves runs at its head. It never goes back.
- **`on`** puts a layer on an earlier one in place of the view: its shares are of that layer, and it moves with it.
- **`fit`** keeps an image's shape. `cover` fills the layer and cuts what is past it, the same on both sides; `contain` shows the whole image in the middle. Layers on an image that covers have their shares of the whole image, with what is cut, so the line above stays at the same place of the picture on a screen of any shape. On an upright phone a wide picture is cut left and right, and with it both ends of such a line: a game made for one gives the layers that follow the loading the shares of the view.
- **`ground`** is also the color an exported game's window opens in (`window.background`, [exporting.md](exporting.md)), so the loading does not begin with a black flash.
- **`fade`,** beside `ground`, is how many seconds the whole of it takes to give way to the game: 0.25 where it is left out, 0 for at once, 10 at the most. It begins once the layers are where `to` puts them, which they reach within 0.4 seconds of the first whole picture. A player's presses reach the game from where it begins to give way.
- **`sway`** moves a layer up and down by so many pixels, once in `every` seconds (2 where it is left out), so that something moves while one thing takes long.
- **It has no words,** since the game's fonts and the player's language come later than the picture does. Words that are the same in every language can be a part of an image.
- **It is read before anything else of the game,** and shown from then on, so keep its images small. The cook refuses one that is missing, has a side of more than 4096 pixels, or takes more than 96 MiB of memory together with the others.
- **Only a cooked game has one.** A game played from its source files shows the bar.

## Presses and text

- A node whose `hit` is `HIT_SELF` takes the mouse or touch presses that land on it; no game action sees them. The sample function reads which node was pressed with `input.uiPressed()`, and present systems read the node under the mouse with `ui.hovered()`, to light it.
- A node whose `edit` is `EDIT_LINE`, `EDIT_MESSAGE` or `EDIT_LINES` is a text field: pressed, it takes the keyboard, with a caret, selection, word and line editing and the platform's input methods. Enter gives a line's text to the sample function (`input.uiSubmitted()`, `input.uiTyped()`), which may send it to the server as a command. Tab moves to the next field. Its `editInput` says what it takes and chooses a phone's on-screen keyboard: `INPUT_TEXT` anything, `INPUT_DIGITS` 0 to 9, `INPUT_NUMBER` digits with one minus first and one decimal point (both on a number keyboard), `INPUT_LETTERS` letters in any script, and `INPUT_EMAIL`, `INPUT_PASSWORD` and `INPUT_URL` anything, on their keyboards (a password field is not read aloud). `editLimit` caps its bytes. While the on-screen keyboard is up, the field is scrolled clear of it by the nearest node around it that scrolls vertically, so put a form that phones type into in one. A field reached by Tab has its text selected whole; a press places the caret.
- The UI document can make a node show the text of a `rawframe.ui.Typed` component in place of its label while it holds any. That component may replicate, so the server can show every player what one typed.
- A UI needs no `actions` line, and no `input` either: it takes its presses, its text and its focus by itself, and its sliders and checks work. What a press means is the game's to say: a game that is a menu and nothing else names a `sample` function, which reads what was pressed and sends the server a command.
- Nodes may be activation, modal or overlay layers.

## Without a pointer

`input.uiNavigate()` puts focus on the first node that takes presses or text, ringed. The engine's navigation actions then move focus, activate and leave: the arrow keys and the d-pad, Tab and the shoulders, Enter, Space and the south button, Escape and the east. While the UI holds focus, those controls are its alone. In a game without `actions` no control is the game's, so the first of those keys or buttons enters the UI by itself, without `input.uiNavigate()`.

## Accessibility

Screen readers read the UI through the platform's own accessibility API (AT-SPI, UI Automation, the AX API, UIAccessibility, Android's framework, ARIA in the browser): each node with its role, name and state, the focus, and a text field's text. Give every node that takes presses a label, as it is what a screen reader says. From the loading's first picture until it gives way to the game they say how far it is, under the window's title (`window.title`), and nothing of the UI behind it. `ui.accessibility = false` turns it off.
