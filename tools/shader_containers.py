"""The shader containers gen_shaders.py writes. A file of their own: a game's
material is built by gen_shaders.py too, and one more container of the engine
builds none of them anew (hosts/cook, shaderTools).
"""

# Materials written for a module's tests: its module and its name,
# built from tests/materials/NAME.slang with each linked container, as
# `--material` builds a game's, into tests/generated/NAME.CONTAINER.
TEST_MATERIALS = (("render_scene_gpu", "checker"), ("render_scene_gpu", "faded"), ("render_scene_gpu", "faded_graph"),
                  ("render_scene_gpu", "rising_graph"), ("render_scene_gpu", "facing_graph"),
                  ("render_scene_gpu", "windy_graph"), ("render_scene_gpu", "satin"),
                  ("render_scene_gpu", "heights_graph"),
                  ("render_scene_gpu", "tinted_graph"), ("render_scene_gpu", "spaced_graph"),
                  ("render_scene_gpu", "coated_graph"), ("render_scene_gpu", "brushed_graph"),
                  ("render_scene_gpu", "glass_graph"), ("render_scene_gpu", "frosted_graph"),
                  ("render_scene_gpu", "leaf_graph"), ("render_scene_gpu", "valued_graph"),
                  ("render_scene_gpu", "water_graph"))
# Each container: its module and its name.
CONTAINERS = (
    ("render", "display"),
    ("render_canvas_gpu", "sprite"),
    ("render_canvas_gpu", "ui"),
    ("render_scene_gpu", "scene"),
    ("render_scene_gpu", "occlusion"),
    ("render_scene_gpu", "reflect"),
    ("render_scene_gpu", "motion"),
    ("render_scene_gpu", "focus"),
    ("render_scene_gpu", "contact"),
    ("render_scene_gpu", "shades"),
    ("render_scene_gpu", "decal"),
    ("render_scene_gpu", "probe"),
    ("render_scene_gpu", "places"),
    ("render_scene_gpu", "skies"),
    ("render_scene_gpu", "clear"),
    ("render_scene_gpu", "land"),
    ("render_scene_gpu", "sight"),
    ("render_scene_gpu", "kept"),
    ("render_scene_gpu", "resolve"),
    ("render_scene_gpu", "reexpose"),
    ("render_scene_gpu", "fxaa"),
    ("render_scene_gpu", "overlay"),
    ("render_scene_gpu", "overlaid"),
    ("render_scene_gpu", "bloom"),
    ("render_scene_gpu", "gather"),
    ("render_scene_gpu", "local"),
    ("render_scene_gpu", "meter"),
    ("render_scene_gpu", "skin"),
    ("render_scene_gpu", "shadow"),
    ("render_scene_gpu", "sky"),
    ("render_scene_gpu", "temporal"),
    ("render_scene_gpu", "colors"),
    ("render_scene_gpu", "tonemap"),
    ("render_scene_gpu", "post"),
    ("cover_gpu", "ask"),
    ("cover_gpu", "choose"),
    ("cover_gpu", "grow"),
    ("particles_gpu", "billows"),
    ("particles_gpu", "particle"),
)
