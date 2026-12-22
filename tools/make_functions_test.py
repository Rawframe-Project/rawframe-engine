#!/usr/bin/env python3
"""What the material functions promise, worked out from the documents
make_functions.py writes: a function's graph evaluated at a point, its texture
an image given as code.

usage: tools/make_functions_test.py [-q]
"""
import json
import math
import unittest

import make_functions


def evaluate(text, texture, **given):
    """The outputs of the function `text`, its `texture_2d` read as
    `texture(u, v)`, for the inputs `given` and the rest at their defaults."""
    document = json.loads(text)
    nodes, made = document["graph"], {}

    def each(function, *values):
        if all(isinstance(value, (int, float)) for value in values):
            return function(*values)
        size = max(len(value) for value in values if not isinstance(value, (int, float)))
        spread = [[value] * size if isinstance(value, (int, float)) else value for value in values]
        return [function(*parts) for parts in zip(*spread)]

    def split(names):
        return lambda i: dict(zip(names, i["in"]))

    def length(value):
        return math.sqrt(sum(part * part for part in value))

    kinds = {
        "add": lambda i: each(lambda a, b: a + b, i["a"], i["b"]),
        "subtract": lambda i: each(lambda a, b: a - b, i["a"], i["b"]),
        "multiply": lambda i: each(lambda a, b: a * b, i["a"], i["b"]),
        "divide": lambda i: each(lambda a, b: a / b, i["a"], i["b"]),
        "power": lambda i: each(lambda a, b: a**b, i["a"], i["b"]),
        "max": lambda i: each(max, i["a"], i["b"]),
        "min": lambda i: each(min, i["a"], i["b"]),
        "mix": lambda i: each(lambda a, b, t: a + (b - a) * t, i["a"], i["b"], i["t"]),
        "clamp": lambda i: each(lambda x, low, high: min(max(x, low), high), i["in"], i["low"], i["high"]),
        "dot": lambda i: sum(a * b for a, b in zip(i["a"], i["b"])),
        "abs": lambda i: each(abs, i["in"]),
        "sqrt": lambda i: each(math.sqrt, i["in"]),
        "fract": lambda i: each(lambda x: x - math.floor(x), i["in"]),
        "one_minus": lambda i: each(lambda x: 1 - x, i["in"]),
        "length": lambda i: length(i["in"]),
        "normalize": lambda i: [part / length(i["in"]) for part in i["in"]],
        "combine2": lambda i: [i["x"], i["y"]],
        "combine3": lambda i: [i["x"], i["y"], i["z"]],
        "separate2": split("xy"),
        "separate3": split("rgb"),
        "sample_texture_2d": lambda i: {"color": texture(*i["uv"])},
    }

    def value(node):
        if node not in made:
            record = nodes[node]
            kind = record["type"].removeprefix("rawframe/").removesuffix("@1")
            if kind == "parameter":
                name = record["params"]["name"]
                made[node] = given.get(name, document["interface"]["inputs"][name].get("default"))
            elif kind == "parameter_texture_2d":
                made[node] = None
            else:
                inputs = {}
                for name, source in record["inputs"].items():
                    if isinstance(source, dict):
                        whole = value(source["node"])
                        source = whole[source["output"]] if isinstance(whole, dict) else whole
                    inputs[name] = source
                made[node] = inputs["in"] if kind == "output" else kinds[kind](inputs)
        return made[node]

    return {record["params"]["name"]: value(node) for node, record in nodes.items()
            if record["type"] == "rawframe/output@1"}


class WaterRipples(unittest.TestCase):
    def test_a_round_bump_is_lit_as_one_and_roughness_stays_a_share(self):
        """One hump a tile, its normal map as glTF writes one: on it every
        way leans away from the top."""
        function = make_functions.water_ripples()

        def hump(u, v):
            # Green is up the image, against v.
            lean = [4 * (u % 1 - 0.5), -4 * (v % 1 - 0.5), 1]
            size = math.sqrt(sum(part * part for part in lean))
            return [part / size * 0.5 + 0.5 for part in lean]

        # Round any place on humps the normals turn once round with the way
        # to them; round one on saddles they turn against it.
        for middle in ((0.4, 0.7), (1.3, -2.1), (40.2, 7.1)):
            here = evaluate(function, hump, position=[middle[0], 0, middle[1]])["normal"]
            turned, last = 0.0, None
            for step in range(33):
                angle = step * math.tau / 32
                x, z = middle[0] + 1e-3 * math.cos(angle), middle[1] + 1e-3 * math.sin(angle)
                normal = evaluate(function, hump, position=[x, 0, z])["normal"]
                way = math.atan2(normal[2] - here[2], normal[0] - here[0])
                if last is not None:
                    turned += (way - last + math.pi) % math.tau - math.pi
                last = way
            self.assertAlmostEqual(turned, math.tau, places=3)
        for given in ({"ruffled_share": 8}, {"calm_slope": -3, "ruffled_share": -1}, {"ruffled_slope": 1e9, "size": 0}):
            roughness = evaluate(function, lambda u, v: [0.5, 0.5, 0.6], position=[1, 0, 2], **given)["roughness"]
            self.assertTrue(0 <= roughness <= 1, given)


if __name__ == "__main__":
    unittest.main()
