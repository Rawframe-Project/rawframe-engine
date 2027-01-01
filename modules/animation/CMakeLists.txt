# Animation: skeletons, clips, and graphs as canonical
# text documents, and their deterministic evaluation into poses and events. No
# renderer in it, so a server evaluates what gameplay declares relevant.
rawframe_module(NAME animation
    SOURCES src/blend_space.cpp src/clip.cpp src/evaluate.cpp src/gaits.cpp src/mask.cpp src/graph.cpp src/instance.cpp src/modifiers.cpp src/one_shot.cpp src/packed.cpp src/phase_sync.cpp src/pose.cpp src/resources.cpp src/root_motion.cpp src/rotation.cpp src/sample.cpp src/skeleton.cpp src/springs.cpp src/stages.cpp
            src/state_machine.cpp src/text.cpp src/variant.cpp
    DEPS graph document result base
)
# Maul Anim plays the clips and poses the skeletons. Linked privately, so no header above
# this module can include it: a pose goes out as `animation::Pose`.
target_link_libraries(rawframe_animation PRIVATE maul-anim)

rawframe_module_tests(NAME animation SOURCES tests/additive_test.cpp tests/blend_space_test.cpp tests/clip_test.cpp tests/graph_test.cpp tests/instance_test.cpp tests/mask_test.cpp tests/modifier_test.cpp tests/one_shot_test.cpp tests/packed_test.cpp tests/phase_sync_test.cpp tests/pose_test.cpp tests/property_test.cpp tests/quality_test.cpp tests/root_motion_test.cpp tests/sample_test.cpp tests/skeleton_test.cpp tests/springs_test.cpp tests/state_machine_test.cpp tests/variant_test.cpp)
if(TARGET rawframe_animation_tests)
    target_compile_definitions(rawframe_animation_tests PRIVATE RAWFRAME_PLAZA="${RAWFRAME_TEST_FILES}/games/plaza/")
    # Its hash, to seal a cooked clip anew (tests/sealed.h).
    target_link_libraries(rawframe_animation_tests PRIVATE maul-anim)
endif()
rawframe_module_fuzz(NAME animation TARGET documents RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_documents.cpp)
rawframe_module_fuzz(NAME animation TARGET packed RUNS 10000 MAX_LEN 8192 SEEDS tests/seeds_packed SOURCES tests/fuzz_packed.cpp)
if(TARGET rawframe_animation_fuzz_packed)
    target_link_libraries(rawframe_animation_fuzz_packed PRIVATE maul-anim)
endif()
