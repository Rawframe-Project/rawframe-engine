#!/usr/bin/env python3
"""Two players who stand at one place and look one way, drawn split-screen,
against one player alone: their two pictures are the same, no more is uploaded
for two than for one, and what the log warns of is told for both.

What is kept, counted or told by each view for itself shows here, where a run
with one player shows nothing: a second view that loads the World again, takes
what the first left of a frame's room, or is forgotten. Every other frame of
the two players' run is refused as by a limit of the device, so a texture that
such a frame was to upload, and that is taken for uploaded, shows as well. No
picture is blended with those before it, since they are let go after a refused
one.

The game is Shore, whose water is a mirror, with its views, its water and its clouds
held still and its players side by side. It is cooked (cooked.sh) and drawn (drawn.py), one test,
so that a machine without the shader toolchain or a device skips.

usage: views_seen.py <rawframe-cook> <rawframe-arena> <shore's folder> <a folder of its own> [<shell>]
with the shell that runs cooked.sh where a script does not start by itself
"""
import json
import os
import shutil
import subprocess
import sys

from drawn import FRAMES_MADE, drawn

WIDTH, HEIGHT = 160, 90
# Of 255, on the mean: how far the two of one frame may be apart, nought on a Radeon,
# and one of them from the run with one player, whose last frame is another: nought
# too, as nothing moves.
BESIDE, ALONE = 0.3, 0.3
# What a frame uploads for its views is theirs; what it holds is the device's.
ONCE = ("meshesUploaded", "texturesUploaded")
NONE = ("modelsLeftOut", "particlesLeftOut")
# The parts of the engine whose warnings tell of the picture, and those of them that
# go by the clock, which one run on a loaded machine has and the next has not.
DRAWING = {"render", "scene", "canvas", "ui"}
CLOCK = {"pipeline_slow", "scene_program_late"}
# What the run with refused frames says of them.
REFUSED = {"frame_left_out", "frames_left_out"}
CONFIGURATION = """
host.maximum_iterations = 36000
host.iteration_rate = 120
world.tick_rate = 60
kest.game = {game}/shore.game
content.root = {content}
network.loopback.latency_ms = 10
replication.endpoint = arena
bots.count = {players}
bots.local_players = {players}
bots.endpoint = arena
render.device = any
render.offscreen = true
render.frame_rate = 5
render.tell_frames = 24
render.width = {width}
render.height = {height}
render.capture = {capture}
render.read_every = 4
render.refuse_every = {refuse}
scene.shadow_side = 256
scene.anti_aliasing = off
world.degraded_ms = 600000
world.overload_ms = 0
"""


def still(sources, game):
    """Shore with its views held still and a layout for two, side by side."""
    shutil.rmtree(game, ignore_errors=True)
    shutil.copytree(sources, game)
    for name, changes in (
        ("shore.kest", (("const TURN: f32 = 0.012", "const TURN: f32 = 0.0"),
                        ("const LIFT: f32 = 0.008", "const LIFT: f32 = 0.0"),
                        ("const WIND: f32 = 6.0", "const WIND: f32 = 0.0"))),
        ("stream.rfmaterial", (('"calm_slope": 0.06', '"calm_slope": 0'),
                               ('"ruffled_slope": 0.13', '"ruffled_slope": 0'))),
        ("shore.game", (("physics3d gravity", "layout 2 0 0 0.5 1 0.5 0 0.5 1\nphysics3d gravity"),)),
    ):
        path = os.path.join(game, name)
        with open(path, encoding="utf-8") as given:
            text = given.read()
        for old, new in changes:
            if text.count(old) != 1:
                sys.exit(f"{name} has not one '{old}'")
            text = text.replace(old, new)
        with open(path, "w", encoding="utf-8", newline="\n") as made:
            made.write(text)


def picture(path):
    """The picture's rows from the top, each a list of (blue, green, red)."""
    with open(path, "rb") as given:
        data = given.read()
    width, height = int.from_bytes(data[12:14], "little"), int.from_bytes(data[14:16], "little")
    step = data[16] // 8
    pixels = data[18 + data[0]:]
    return [[pixels[(row * width + column) * step:][:3] for column in range(width)] for row in range(height)]


def apart(one, other):
    """How far two pictures are apart, on the mean over their pixels and colors."""
    far = sum(abs(a - b) for left, right in zip(one, other) for p, q in zip(left, right) for a, b in zip(p, q))
    return far / (len(one) * len(one[0]) * 3)


def told(log):
    """What a run's summaries count, and the codes it warned of its picture with."""
    counted, warned = {}, set()
    for line in log.splitlines():
        if not line.startswith("{"):
            continue
        record = json.loads(line)
        fields = record.get("fields", record)
        if record.get("code") == "scene_drawing_summary":
            counted = fields
        if (record.get("severity") in ("warning", "error") and record.get("domain") in DRAWING
                and record.get("code") not in CLOCK):
            warned.add(record.get("code"))
    return counted, warned


def main():
    cook, arena, sources, folder = sys.argv[1:5]
    shell = sys.argv[5:]
    os.makedirs(folder, exist_ok=True)
    folder = os.path.abspath(folder).replace("\\", "/")
    game, content = f"{folder}/game", f"{folder}/content"
    still(sources, game)
    here = os.path.dirname(os.path.abspath(__file__)).replace("\\", "/")
    cooked = subprocess.run([*shell, f"{here}/cooked.sh", cook, game, content, f"{folder}/cache"], check=False)
    if cooked.returncode == 77:
        return 0
    if cooked.returncode != 0:
        return cooked.returncode
    seen = {}
    for players in (1, 2):
        capture = f"{folder}/{players}.tga"
        if os.path.exists(capture):
            os.remove(capture)
        configuration = f"{folder}/{players}.conf"
        with open(configuration, "w", encoding="utf-8") as made:
            made.write(CONFIGURATION.format(game=game, content=content, capture=capture, players=players,
                                            refuse=2 * (players - 1), width=WIDTH * players, height=HEIGHT))
        status, log = drawn(arena, configuration, FRAMES_MADE, 6)
        if log is None:
            print("skip: no device")
            return 0
        if status != 0 or not os.path.exists(capture):
            print(log)
            print(f"{players} drew nothing")
            return 1
        seen[players] = (picture(capture), *told(log))
    alone, counts, warnings = seen[1]
    both, counts2, warnings2 = seen[2]
    first, second = [row[:WIDTH] for row in both], [row[WIDTH:] for row in both]
    print(f"first against second {apart(first, second):.2f}, against one alone {apart(first, alone):.2f}")
    print("one:", {name: counts.get(name) for name in ONCE + NONE}, sorted(warnings))
    print("two:", {name: counts2.get(name) for name in ONCE + NONE}, sorted(warnings2))
    good = (apart(first, second) < BESIDE and apart(first, alone) < ALONE
            and all(name in counts and counts[name] == counts2.get(name) for name in ONCE)
            and all(counts2.get(name) == 0 for name in NONE) and warnings | REFUSED == warnings2)
    print("two views are as one" if good else "two views are NOT as one")
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
