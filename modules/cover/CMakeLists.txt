# Cover documents: what grows on a ground as no one's entity (grass, crops,
# flowers), drawn by a client around its camera, as text; and where its
# clumps stand, in plain code the device's own placement is held to.
rawframe_module(NAME cover
    SOURCES src/cover.cpp src/placement.cpp
    DEPS result base
)

rawframe_module_tests(NAME cover SOURCES tests/cover_test.cpp tests/placement_test.cpp)
rawframe_module_fuzz(NAME cover TARGET cover RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_cover.cpp)
