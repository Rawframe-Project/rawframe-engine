# Visual effects as documents: the emitters an effect plays, how each
# one's particles are born, move, and show, and the parameters a game turns
# as it plays. Read and checked here; `particles` plays them.
rawframe_module(NAME vfx
    SOURCES src/vfx.cpp
    DEPS document result base
)

rawframe_module_tests(NAME vfx SOURCES tests/vfx_test.cpp)
rawframe_module_fuzz(NAME vfx TARGET vfx RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_vfx.cpp)
