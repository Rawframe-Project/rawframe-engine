#!/usr/bin/env python3
"""Works out how much of the sun's light a high streak of ice cloud sends to the eye.

What `clouds.slang` lights its streaks by: beside a white wall that faces the sun, a
quarter of the phase of light turned once, and 0.05 for what is turned more often. The
script follows light from the eye backward through one bank of ice at a time, soft edged
and 1.5 km thick, turned by Henyey and Greenstein's phase with a mean cosine of 0.8 (the
value of Baran et al., "A scattering phase function for ice cloud", 2001) and none lost,
and prints what it found beside that rule. Needs numpy; runs for some ten seconds:

    python3 tools/walk_ice_light.py
"""

import numpy as np

AHEAD = 0.8
THICK = 1.5  # Kilometers, as those of the banks below.
WALKS = 20000
BANKS = [(8.0, 1.0), (20.0, 3.0)]  # How long and how wide.
DEPTHS = [0.3, 1.0, 2.5]  # The optical depth straight up through a bank's middle.
# The sun's height, the eye's and how far it looks to the side of the sun, in degrees.
LOOKS = [(-1.4, 20, 30), (-1.4, 40, 30), (-1.4, 30, 90), (-1.4, 30, 170),
         (50, 40, 30), (50, 40, 120)]


def phase(cosine):
    """How much light goes on at that angle, beside all ways alike."""
    return (1 - AHEAD**2) / (1 + AHEAD**2 - 2 * AHEAD * cosine) ** 1.5


def way(up, side):
    up, side = np.radians(up), np.radians(side)
    return np.array([np.cos(up) * np.cos(side), np.cos(up) * np.sin(side), np.sin(up)])


def thickness(places, bank, depth):
    long, wide = bank
    within = (places[:, 2] > 0) & (places[:, 2] < THICK)
    return np.where(within, np.exp(-2 * (places[:, 0] / long) ** 2 - 2 * (places[:, 1] / wide) ** 2), 0) * depth / THICK


def arriving(places, toward, bank, depth, chance, steps=60):
    """The share of the sun's light that comes to `places` through the bank."""
    rise = THICK - places[:, 2] if toward[2] > 0 else places[:, 2]
    far = np.minimum(rise / max(abs(toward[2]), 1e-3), 120)
    taken = np.zeros(len(places))
    for step in range(steps):
        along = (step + chance.random(len(places))) / steps * far
        taken += thickness(places + toward * along[:, None], bank, depth) * far / steps
    return np.exp(-taken)


def turned(ways, chance):
    count = len(ways)
    cosine = (1 + AHEAD**2 - ((1 - AHEAD**2) / (1 - AHEAD + 2 * AHEAD * chance.random(count))) ** 2) / (2 * AHEAD)
    sine = np.sqrt(np.maximum(1 - cosine**2, 0))
    round_ = 2 * np.pi * chance.random(count)
    aside = np.cross(np.where(np.abs(ways[:, 2:]) < 0.9, [0.0, 0, 1], [1.0, 0, 0]), ways)
    aside /= np.linalg.norm(aside, axis=1)[:, None]
    over = np.cross(ways, aside)
    return aside * (sine * np.cos(round_))[:, None] + over * (sine * np.sin(round_))[:, None] + ways * cosine[:, None]


def beside_a_wall(sun, look, bank, depth, chance):
    """What a way through the bank's middle brings, where it met ice at all."""
    places = np.tile(-look * (THICK / 2 / look[2]) + [0, 0, THICK / 2 + 1e-6], (WALKS, 1))
    ways = np.tile(look, (WALKS, 1))
    light, met = 0.0, 0
    for turn in range(40):
        going = np.arange(len(places))
        stays = np.ones(len(places), bool)
        while len(going):
            places[going] += ways[going] * (-np.log(1 - chance.random(len(going))) * THICK / depth)[:, None]
            out = (places[going, 2] <= 0) | (places[going, 2] >= THICK) | (np.abs(places[going, :2]).max(1) > 60)
            stays[going[out]] = False
            going = going[~out]
            going = going[chance.random(len(going)) >= thickness(places[going], bank, depth) * THICK / depth]
        places, ways = places[stays], ways[stays]
        if not len(places):
            break
        met = met or len(places)
        light += (phase(ways @ sun) / 4 * arriving(places, sun, bank, depth, chance)).sum()
        ways = turned(ways, chance)
    return light / max(met, 1)


def main():
    chance = np.random.default_rng(5)
    print("sun  look side bank      turned | depths " + " ".join(f"{depth:5}" for depth in DEPTHS) + " |  rule")
    for height, up, side in LOOKS:
        for bank in BANKS:
            for turn in (0, 90):
                sun, look = way(height, -turn), way(up, side - turn)
                found = [beside_a_wall(sun, look, bank, depth, chance) for depth in DEPTHS]
                rule = phase(sun @ look) / 4 + 0.05
                print(f"{height:4} {up:4} {side:4} {bank[0]:4} x {bank[1]:3} {turn:4}  |        "
                      + " ".join(f"{one:5.2f}" for one in found) + f" | {rule:5.2f}")


if __name__ == "__main__":
    main()
