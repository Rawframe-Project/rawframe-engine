# Audio: the mixer layout, the mixer rendering into
# buffers, and the output rendering it to a device through Maul Audio.
# Client only: the dedicated server links none of it. Maul Audio and
# libopus are linked privately, so no header above this module can include
# them. On the web the page plays a client's sound: its output
# refuses to open, and Maul Audio is linked without its device part.
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(rawframe_audio_output src/output_none.cpp)
else()
    set(rawframe_audio_output src/output.cpp)
endif()
rawframe_module(NAME audio
    SOURCES src/acoustic_scene.cpp src/acoustics.cpp src/analyze.cpp src/background.cpp src/coloring.cpp src/controls.cpp src/decode.cpp src/effects.cpp src/hrtf.cpp src/layout.cpp src/layout_reading.cpp src/mixer.cpp src/music.cpp src/opus.cpp ${rawframe_audio_output} src/readings.cpp src/snapshots.cpp src/sound.cpp src/sounds.cpp src/stream.cpp
    DEPS sound_analysis world document result base
)
target_link_libraries(rawframe_audio PRIVATE rawframe_opus_vendor maul-audio)

# The device's tests need a device, which the web has none of yet.
set(rawframe_audio_output_tests "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(rawframe_audio_output_tests tests/output_test.cpp)
endif()
rawframe_module_tests(NAME audio SOURCES tests/decode_test.cpp tests/effects_test.cpp tests/layout_test.cpp tests/mixer_test.cpp tests/music_test.cpp tests/snapshots_test.cpp
    ${rawframe_audio_output_tests} tests/sound_test.cpp tests/sounds_test.cpp tests/stream_test.cpp)
if(TARGET rawframe_audio_tests)
    target_compile_definitions(rawframe_audio_tests PRIVATE RAWFRAME_AUDIO_DATA="${RAWFRAME_TEST_FILES}/modules/audio/tests/data/"
        RAWFRAME_HRTF_SET="${RAWFRAME_TEST_FILES}/third_party/maul-audio/data/hrtf/sadie2-ku100-48k.maudhrtf")
endif()
rawframe_module_fuzz(NAME audio TARGET decode MAX_LEN 16384 SEEDS tests/seeds/decode SOURCES tests/fuzz_decode.cpp)
rawframe_module_fuzz(NAME audio TARGET declarations RUNS 35000 SEEDS tests/seeds/declarations SOURCES tests/fuzz_declarations.cpp)
if(TARGET rawframe_audio_fuzz_declarations)
    # Sounds are read against the runners game's layout.
    target_compile_definitions(rawframe_audio_fuzz_declarations PRIVATE
        RAWFRAME_RUNNERS_MIXER="${PROJECT_SOURCE_DIR}/games/runners/runners.mixer")
endif()
