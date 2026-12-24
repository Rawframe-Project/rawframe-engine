# Light volumes: what each place of a box sees of what is round it, worked out
# from triangles in plain code, so that a cook and a game share it.
rawframe_module(NAME light_volume
    SOURCES src/trace.cpp src/seen.cpp src/volume.cpp src/sharing.cpp src/document.cpp src/packed.cpp
    DEPS result base
)

rawframe_module_tests(NAME light_volume SOURCES tests/light_volume_test.cpp)
rawframe_module_fuzz(NAME light_volume TARGET document RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_document.cpp)
rawframe_module_fuzz(NAME light_volume TARGET packed RUNS 10000 SEEDS tests/packed_seeds SOURCES tests/fuzz_packed.cpp)
