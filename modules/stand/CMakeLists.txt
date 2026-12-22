# Stands: plants at given places (trees, bushes, reeds) as no one's entity,
# drawn by a client with a mesh for each distance, as text; their cooked
# form; and which mesh stands for one, in plain code the device's own choice
# is held to.
rawframe_module(NAME stand
    SOURCES src/levels.cpp src/stand.cpp src/packed.cpp
    DEPS result base
)

rawframe_module_tests(NAME stand SOURCES tests/stand_test.cpp tests/packed_test.cpp)
rawframe_module_fuzz(NAME stand TARGET stand RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_stand.cpp)
rawframe_module_fuzz(NAME stand TARGET packed RUNS 10000 SEEDS tests/packed_seeds SOURCES tests/fuzz_packed.cpp)
