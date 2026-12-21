# Lanes

How the work on the engine is split between the people and agents working on it at once, so that two of them rarely change the same code.

## Contents

- [The lanes](#the-lanes)
- [Where lanes meet](#where-lanes-meet)

## The lanes

Each open issue carries the label of one lane, by the code it changes most:

| Label | Owns |
|---|---|
| `lane: world` | The World and its scheduler, Kest in the engine and its library (`world`, `world_kest`, `kest`, `kest_library`, `schema`), and the game description. |
| `lane: motion` | Animation, sequences, audio, input and haptics. |
| `lane: content` | Import, cook, packages, export, scenes, blockout and splines, authoring, and Studio. |
| `lane: ui` | UI, canvas, text, localization in the client, the panels a running game shows, and the client's settings and windows. |
| `lane: render` | 3D rendering, materials, particles, cameras, and drawing for headsets. |
| `lane: physics` | Physics, navigation, terrain's collision, and tiles. |
| `lane: net` | Networking, replication, admission, saves and services, and the repository's checks, tools and releases. |

`gh issue list --label "lane: world"` lists a lane's own. A new issue gets a label when it is filed, and an issue in two lanes gets the one whose module holds most of the change.

## Where lanes meet

- **Kest doors.** A lane adds the doors of its own modules, in a source file of their own. A change to how doors are bound, to the reader of the game description or to the scheduler goes through the world lane, whose `world_kest` and `kest_library` every lane touches.
- **Formats.** One change to the wire, a checkpoint, a save, a Build or a cooked format is open at a time: each is a new generation with new golden values, and two at once would each make the other's stale. Ask the net lane before starting one; it knows whether another is open.
- **Another lane's module.** A small fix there is made with the change that needs it, and its pull request names the lane. Anything larger is an issue under that lane's label.
- **The module graph.** A new dependency in `tools/modules.txt` that crosses lanes is agreed with the lane it points into.
- **Rebasing.** Whoever lands second rebases.
