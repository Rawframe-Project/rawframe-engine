# Terrain documents: a ground's heights on a grid, its layers' weights and
# its holes as text, and the brushes that raise, smooth, and paint it; and
# the ground a cook makes of one, which the runtime reads and makes a mesh
# of.
rawframe_module(NAME terrain
    SOURCES src/chunks.cpp src/ground.cpp src/pictures.cpp src/terrain.cpp
    DEPS texture mesh result base
)

rawframe_module_tests(NAME terrain SOURCES tests/chunks_test.cpp tests/ground_test.cpp tests/pictures_test.cpp tests/terrain_test.cpp)
rawframe_module_fuzz(NAME terrain TARGET terrain RUNS 10000 SEEDS tests/seeds/documents SOURCES tests/fuzz_terrain.cpp)
rawframe_module_fuzz(NAME terrain TARGET ground RUNS 10000 SEEDS tests/seeds/ground SOURCES tests/fuzz_ground.cpp)
