# Input

A game never reads keys or buttons. It declares actions, and a client turns whatever the player holds into those actions, then into the player's input component. How it works is in [input and platforms](../internals/input-and-platforms.md).

## The action set

A game's `actions` line names an `input.actions` document:

```json
{
  "kind": "input.actions",
  "formatVersion": 1,
  "actions": [
    {
      "actionId": "b5315e7c271553e1",
      "name": "move",
      "valueType": "axis2d",
      "displayName": "Move",
      "bindings": [
        { "device": "keyboard", "quad": { "up": "key_w", "down": "key_s", "left": "key_a", "right": "key_d" } },
        { "device": "gamepad", "control": "stick_left" }
      ]
    }
  ],
  "contexts": [
    { "contextId": "81cf6036baa5fdc0", "name": "moving", "actions": ["move"] }
  ]
}
```

- **Actions** have a durable identity, a name, and one value type: `bool`, `axis1d`, `axis2d`, or `pose` (a tracked controller's grip or aim). Its `displayName` is what an export's `README.txt` lists it by; an action that says nothing to a player, such as one that tells whether a gamepad is in use, has none and is left out there.
- **Bindings** name a device class (`keyboard`, `mouse`, `gamepad`, `touch`, `controller`) and either one control, a `negative` and `positive` pair making an axis, or a `quad` making two axes. Keys are named by their place on the keyboard (`key_w` is where W is on a US layout), so bindings survive other layouts. Axes take deadzones; digital activation takes press and release thresholds; keyboard bindings may need modifiers held.
- **Contexts** group actions, and a player is in every context of the document. An action that no context names is never on, so the cook refuses it. A context of higher priority may claim its controls from those below it. A press belongs to the context that had the control as it began: the B that closes a menu is the game's from its next press, and a key held since before the menu opened is still the game's. An axis that no context had, such as a stick pushed before its context comes, is heard as it stands; one that a menu had waits until it is let go, or the figure would walk off as the menu closes. A button that is held as a text field takes the keyboard waits for a new press after it, where a walk goes on.
- **Haptics** are optional outputs (`haptics`), felt on the player's gamepads.

A touch screen is virtual controls: each half of the screen a floating stick and a button.

A pen needs no binding. On a desktop and in a page it is the mouse: its tip the left button, the button on its barrel the right one, and near the surface it points. On a phone or a tablet its tip is a finger. A pen that the system takes away, for a palm or a gesture, counts as lifted, so what is under it is pressed.

## Reading actions

The game's `sample` function runs on the client each tick and fills the player's input component from committed actions, by their identities:

```kest
import rawframe.input

const MOVE: u64 = 0xb5315e7c271553e1

fn sample(into: [controls.Stick]) {
    into[0].x = input.x(MOVE)
    into[0].z = -input.y(MOVE)
}
```

`rawframe.input` reads a button's state (`on`, `pressed`, `released`), an axis's values (`x`, `y`, `z`), a pose's turn (`turnX` to `turnW`) and whether it is tracked, and what the UI took (`uiPressed`, `uiTyped`, `uiSubmitted`). Pressed and released edges are counted once per tick, so a tap between two ticks is never lost.

## Players and devices

Local players are slots; which slot each device plays is decided as it connects (`input.pairing`). `input.gamepads = false` leaves the machine's gamepads out. A gamepad plays the game its player is at: the one whose window has the focus, or that a headset shows. So a game left open does not follow what is played in another. `input.gamepads_unfocused = true` has it play without, as for two clients on one screen. On the web it plays without a click on the page first. A game with split-screen `layout` lines gives each local player their own view.

## The mouse cursor

A client's present systems say what the cursor does over the window with `rawframe.cursor`: `cursor.mode` shows it, hides it, captures it for mouse look (locked in place and hidden, its motion read as the pointer's deltas) or keeps it inside the window; `cursor.shape` picks one of the system's shapes; `cursor.image` shows one of the game's textures, 8-bit RGBA and at most 128 texels a side, with its hotspot. A cursor's texture is imported with `"exact": true` ([assets.md](assets.md)): the cook compresses any other to BC7, which no window takes as a cursor, and the client then keeps the shape and logs why once. Only the first local player's present systems move it, and in a simulation the calls do nothing. Untrusted code cannot call them.

While the UI holds focus, or a field takes the keyboard, the cursor is shown free and plain whatever was asked, so it never stays captured over a menu; what the game asked comes back when focus goes. In a browser, capture is the page's pointer lock, which the browser grants only in answer to a press: one it refused is asked again at the player's next press.

## Rebinding

A player's rebinding is an `input.overrides` document (`input.overrides`), a delta over the default bindings that never changes the action set; resetting a binding deletes its entry. Some controls are kept by the engine and cannot be bound. While the UI holds focus, the engine's navigation actions (arrow keys and the d-pad, Tab and the shoulders, Enter and the south button, Escape and the east) are the UI's, and no game action sees them.
