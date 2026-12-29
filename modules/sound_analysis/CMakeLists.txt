# Sound analysis: a sound's tempo, beats, onsets and loudness curve, made
# when it is cooked and read as data by every process, the server's among
# them, so gameplay keeps to the beat each client hears.
rawframe_module(NAME sound_analysis
    SOURCES src/analysis.cpp
    DEPS result base
)

rawframe_module_tests(NAME sound_analysis SOURCES tests/analysis_test.cpp)
rawframe_module_fuzz(NAME sound_analysis TARGET analysis RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_analysis.cpp)
