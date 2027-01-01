# A World heard: `rawframe.sound`'s emitter and listener
# components played through the audio module. Client only: the dedicated
# server carries the components as plain values and links none of this.
rawframe_module(NAME world_audio
    SOURCES src/background.cpp src/headphones.cpp src/hearing.cpp src/sound_loader.cpp src/world_audio.cpp
    DEPS view game_content assets content audio physics2d physics3d world_replication world_kest kest world composition schema execution diagnostics document result base
)

rawframe_module_tests(NAME world_audio SOURCES tests/world_audio_test.cpp)
if(TARGET rawframe_world_audio_tests)
    target_compile_definitions(rawframe_world_audio_tests PRIVATE
        RAWFRAME_AUDIO_DATA="${RAWFRAME_TEST_FILES}/modules/audio/tests/data/"
        RAWFRAME_HRTF_SET="${RAWFRAME_TEST_FILES}/third_party/maul-audio/data/hrtf/sadie2-ku100-48k.maudhrtf")
endif()
