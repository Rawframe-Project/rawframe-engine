cmake_minimum_required(VERSION 3.25)

# The library's identity. The family's CMake modules and tools read these.
set(MAUL_LIBRARY maul-anim)
set(MAUL_API_PREFIX mani)
set(MAUL_MACRO_PREFIX MANI)
set(MAUL_TITLE "Maul Anim")
set(MAUL_PREFIX MAUL_ANIM)

include(cmake/ReadVersion.cmake)
maul_read_version(${CMAKE_CURRENT_SOURCE_DIR}/include/maul-anim/base.h MANI MAUL_VERSION)
project(maul-anim
    VERSION ${MAUL_VERSION}
    DESCRIPTION "Skeletal animation: sampling, blending, graphs, IK and compression"
    LANGUAGES C)

option(MAUL_ANIM_BUILD_TESTS "Build the test suites" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_ANIM_BUILD_BENCH "Build the benchmarks" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_ANIM_BUILD_SHARED "Build a shared library instead of a static one" OFF)
option(MAUL_ANIM_INSTALL "Generate install rules" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_ANIM_WERROR "Treat compiler warnings as errors" OFF)
option(MAUL_ANIM_SANITIZE "Instrument with AddressSanitizer and UBSan" OFF)
option(MAUL_ANIM_TSAN "Instrument with ThreadSanitizer" OFF)
option(MAUL_ANIM_COVERAGE "Instrument for gcov coverage" OFF)
option(MAUL_ANIM_FUZZ "Build the libFuzzer targets (Clang)" OFF)
option(MAUL_ANIM_OFFLINE "Build the offline side: builders, compression, import" ON)
option(MAUL_ANIM_TEST_PACKAGE "Test the installed package by building test/consumer against it" OFF)
option(MAUL_ANIM_DIFFERENTIAL
       "Build the ufbx, ACL and ozz differentials (fetch ufbx, ACL, RTM and ozz-animation)" OFF)

# Every executable (tests, benchmarks, tools) lands in the top of the
# build tree, so scripts and CI find them in one place.
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
endif()

include(GNUInstallDirs)
include(cmake/CompilerFlags.cmake)
include(cmake/Library.cmake)
include(cmake/Testing.cmake)

# x86-64 builds use AVX2 and FMA unless the portable scalar backend is
# chosen; arm64 uses NEON through src/simd.h. Every backend gives the
# same bits.
set(MAUL_ANIM_SIMD "auto" CACHE STRING "SIMD backend: auto or scalar")
set_property(CACHE MAUL_ANIM_SIMD PROPERTY STRINGS auto scalar)
set(MAUL_ANIM_SIMD_BACKEND scalar)
if(MAUL_ANIM_SIMD STREQUAL "scalar")
    list(APPEND MAUL_EXTRA_DEFINITIONS MAUL_ANIM_SIMD_FORCE_SCALAR=1)
elseif(NOT MAUL_ANIM_SIMD STREQUAL "auto")
    message(FATAL_ERROR "MAUL_ANIM_SIMD is auto or scalar, not ${MAUL_ANIM_SIMD}")
elseif(EMSCRIPTEN)
    # The fixed 128-bit instructions alone: the relaxed ones' results differ
    # between machines.
    set(MAUL_ARCH_FLAGS -msimd128)
    list(APPEND MAUL_EXTRA_DEFINITIONS MAUL_ANIM_BUILT_FOR_SIMD128=1)
    set(MAUL_ANIM_SIMD_BACKEND simd128)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(MSVC)
        set(MAUL_ARCH_FLAGS /arch:AVX2)
    else()
        set(MAUL_ARCH_FLAGS -mavx2 -mfma)
    endif()
    list(APPEND MAUL_EXTRA_DEFINITIONS MAUL_ANIM_BUILT_FOR_AVX2=1)
    set(MAUL_ANIM_SIMD_BACKEND avx2)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
    set(MAUL_ANIM_SIMD_BACKEND neon)
endif()
# Said at configure and carried by the installed package files, so a
# packager sees an AVX2 build is not portable.
if(MAUL_ANIM_SIMD_BACKEND STREQUAL "avx2")
    message(STATUS "maul-anim: SIMD backend avx2, for CPUs with AVX2 and FMA; "
                   "a program calls maniCheckCpu first (-DMAUL_ANIM_SIMD=scalar runs anywhere)")
else()
    message(STATUS "maul-anim: SIMD backend ${MAUL_ANIM_SIMD_BACKEND}")
endif()

if(MAUL_ANIM_BUILD_SHARED)
    set(MAUL_LIBRARY_KIND SHARED)
else()
    set(MAUL_LIBRARY_KIND STATIC)
endif()
add_library(maul-anim ${MAUL_LIBRARY_KIND}
    src/base.c
    src/clip.c
    src/root_motion.c
    src/clip_codec.c
    src/additive.c
    src/blend.c
    src/clip_compressed.c
    src/clip_expand.c
    src/clip_compressed_open.c
    src/clip_cursor.c
    src/clip_tracks.c
    src/container.c
    src/decompose.c
    src/elementary_float.c
    src/fpenv.c
    src/graph.c
    src/graph_inspect.c
    src/graph_subset.c
    src/graph_curves.c
    src/graph_bind.c
    src/graph_instance.c
    src/graph_nodes.c
    src/graph_machine_file.c
    src/graph_machine.c
    src/graph_machine_step.c
    src/graph_machine_listen.c
    src/graph_shot.c
    src/graph_shot_step.c
    src/carry_blend.c
    src/graph_dead_blend.c
    src/graph_inertia.c
    src/graph_inertia_apply.c
    src/graph_emit.c
    src/graph_continue.c
    src/graph_gaps.c
    src/graph_lasting.c
    src/graph_match.c
    src/graph_values.c
    src/graph_match_step.c
    src/graph_learned.c
    src/graph_learned_step.c
    src/graph_spring.c
    src/graph_turn.c
    src/graph_modify.c
    src/graph_lock.c
    src/graph_chain.c
    src/graph_body.c
    src/graph_space.c
    src/graph_clip_step.c
    src/graph_update.c
    src/graph_evaluate.c
    src/graph_evaluate_ik.c
    src/hash.c
    src/influences.c
    src/mask.c
    src/match.c
    src/match_search.c
    src/match_move.c
    src/trajectory.c
    src/learned.c
    src/ragdoll.c
    src/retarget.c
    src/retarget_pose.c
    src/retarget_motion.c
    src/mirror.c
    src/mirror_pose.c
    src/ragdoll_pose.c
    src/ik.c
    src/ik_frame.c
    src/ik_aim.c
    src/ik_aim_batch.c
    src/ik_batch.c
    src/ik_soa.c
    src/ik_limit.c
    src/ik_chain.c
    src/ik_ccd.c
    src/ik_fabrik.c
    src/ik_feet.c
    src/modify.c
    src/body_ik.c
    src/body_xpbd.c
    src/body_sdls.c
    src/jacobi_svd.c
    src/ragdoll_getup.c
    src/spring.c
    src/spring_state.c
    src/spring_rate.c
    src/spring_step.c
    src/spring_apply.c
    src/spring_shape.c
    src/learned_eval.c
    src/pose.c
    src/scalar.c
    src/skeleton.c
    src/skin.c
    src/skinning.c
    src/morph.c
    src/morph_apply.c
    src/text.c
    src/vecmath.c)
# The offline side (builders, compression, import) is part of the one
# library, compiled when MAUL_ANIM_OFFLINE is on; tools/modules.txt keeps
# the runtime from using it.
if(MAUL_ANIM_OFFLINE)
    target_sources(maul-anim PRIVATE src/allocator.c src/builder.c src/host_code.c src/clip_build.c src/quat64.c src/root_motion_build.c
                                     src/clip_build_named.c src/clip_compress.c src/clip_grid_error.c src/clip_measure.c src/clip_plan.c src/clip_search.c src/clip_shell.c src/clip_shell_lanes.c src/decimal.c src/decimal_format.c src/inflate.c
                                     src/arena.c src/gltf.c src/gltf_animation.c src/basis.c src/gltf_basis.c
                                     src/gltf_clip.c src/gltf_mesh.c
                                     src/gltf_buffer.c src/gltf_layout.c src/gltf_meshopt.c
                                     src/gltf_compression.c src/gltf_draco.c src/gltf_draco_read.c
                                     src/gltf_draco_corner.c src/gltf_draco_edgebreaker.c src/gltf_draco_predict.c
                                     src/gltf_draco_transform.c src/gltf_draco_traverse.c src/gltf_draco_import.c
                                     src/gltf_names.c src/hierarchy.c src/names.c src/gltf_node.c src/gltf_property.c
                                     src/gltf_rest.c src/gltf_skeleton.c src/gltf_spring.c src/gltf_ragdoll.c src/gltf_ragdoll_joint.c src/json.c src/skeleton_build.c
                                     src/fbx.c src/fbx_anim.c src/fbx_ascii.c src/fbx_binary.c src/fbx_blend.c src/fbx_clip.c src/fbx_clip_state.c src/fbx_curve.c src/fbx_helpers.c src/fbx_influences.c src/fbx_morph.c src/fbx_keys.c src/fbx_legacy.c src/fbx_model.c src/fbx_object.c src/fbx_options.c src/fbx_sample.c src/fbx_skeleton.c src/fbx_skin.c src/fbx_take.c src/fbx_tracks.c src/fbx_transform.c src/fbx_units.c src/fbx_value.c src/fbx_work.c src/fbx_world.c src/sort.c
                                     src/skin_build.c src/influences_build.c src/centers_build.c
                                     src/morph_build.c src/graph_check.c src/graph_body_check.c src/graph_space_check.c src/graph_machine_check.c src/graph_match_check.c src/graph_learned_check.c src/exact.c src/triangulate.c src/graph_build.c src/graph_build_ik.c src/graph_mirror.c src/graph_inline.c src/graph_json.c src/graph_json_write.c src/graph_json_read.c src/graph_json_graph.c src/graph_json_machine.c src/graph_json_search.c src/graph_json_space.c src/graph_json_ik.c src/graph_json_modify.c src/graph_json_body.c
                                     src/match_sample.c src/match_build.c src/match_tree.c src/learned_build.c src/spring_build.c src/spring_frame.c src/ragdoll_build.c src/retarget_build.c src/retarget_roles.c src/clip_bake.c src/retarget_bake.c src/mirror_build.c src/mirror_bake.c src/map_json.c src/retarget_json.c src/mirror_json.c
                                     src/train_random.c src/train_net.c src/train_adam.c src/train_tasks.c
                                     src/train_data.c src/train_decompress.c src/train_decompress_loss.c src/train_kinematics.c
                                     src/train_solo.c src/train_stepper.c src/train_projector.c
                                     src/learned_train.c src/learned_train_run.c src/learned_checkpoint.c src/learned_restore.c)
endif()
maul_configure_library(maul-anim)
# The CPU check must run on CPUs the backend does not support, so it is
# compiled without the architecture flags and linked into the library.
# The public header comes first, so its export marks reach the
# definitions in the family's cpu.c.
add_library(maul-anim_cpu OBJECT src/cpu.c)
set(maul_saved_arch_flags "${MAUL_ARCH_FLAGS}")
set(MAUL_ARCH_FLAGS "")
maul_apply_flags(maul-anim_cpu)
set(MAUL_ARCH_FLAGS "${maul_saved_arch_flags}")
target_include_directories(maul-anim_cpu PRIVATE ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(maul-anim_cpu PRIVATE /FImaul-anim/base.h)
else()
    target_compile_options(maul-anim_cpu PRIVATE -include maul-anim/base.h)
endif()
set_target_properties(maul-anim_cpu PROPERTIES C_VISIBILITY_PRESET hidden POSITION_INDEPENDENT_CODE ON)
if(MAUL_ANIM_BUILD_SHARED)
    target_compile_definitions(maul-anim_cpu PRIVATE MAUL_ANIM_SHARED maul_anim_EXPORTS)
endif()
target_sources(maul-anim PRIVATE $<TARGET_OBJECTS:maul-anim_cpu>)
# The exactly rounded functions the sources may call
# (tools/libm-allowed.txt) come from libm.
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(maul-anim PUBLIC m)
endif()

if(MAUL_ANIM_BUILD_TESTS)
    enable_testing()
    # maul_add_dense(<name> <argument>): test_<name> run with the argument
    # as <name>_<argument>, a suite's full random sweeps labeled dense, which
    # `ctest -LE dense` leaves out.
    function(maul_add_dense name argument)
        if(TARGET test_${name})
            add_test(NAME ${name}_${argument} COMMAND test_${name} ${argument})
            set_tests_properties(${name}_${argument} PROPERTIES LABELS "${name};dense")
        endif()
    endfunction()
    maul_add_test(base)
    maul_add_test(container WHITEBOX)
    maul_add_test(decompose WHITEBOX)
    maul_add_test(hash)
    maul_add_test(math_float WHITEBOX)
    maul_add_test(fpenv WHITEBOX)
    maul_add_test(scalar WHITEBOX)
    maul_add_test(simd4 WHITEBOX)
    maul_add_test(simd8 WHITEBOX)
    maul_add_test(ik_lanes WHITEBOX)
    maul_add_test(text WHITEBOX)
    maul_add_test(vecmath WHITEBOX)
    if(MAUL_ANIM_OFFLINE)
        maul_add_test(inflate WHITEBOX)
        maul_add_test(skeleton WHITEBOX)
        maul_add_test(pose WHITEBOX)
        maul_add_test(skin WHITEBOX)
        maul_add_test(influences WHITEBOX)
        maul_add_test(skinning WHITEBOX)
        maul_add_test(morph WHITEBOX)
        maul_add_test(clip WHITEBOX)
        maul_add_test(clip_compress WHITEBOX)
        maul_add_dense(clip_compress dense)
        maul_add_test(root_motion WHITEBOX)
        maul_add_test(graph WHITEBOX)
        # The largest deltas under a marker group of the largest time
        # factor: run alone, so its own short timeout bounds it.
        if(TARGET test_graph)
            add_test(NAME graph_large_steps COMMAND test_graph large-steps)
            set_tests_properties(graph_large_steps PROPERTIES LABELS graph TIMEOUT 10)
        endif()
        maul_add_test(graph_json)
        maul_add_test(graph_nested)
        maul_add_test(reentry)
        maul_add_test(graph_update WHITEBOX)
        maul_add_test(graph_build WHITEBOX)
        maul_add_test(graph_space WHITEBOX)
        maul_add_test(graph_triangles WHITEBOX)
        maul_add_test(exact WHITEBOX)
        maul_add_dense(exact dense)
        maul_add_test(graph_machine WHITEBOX)
        maul_add_test(graph_listen WHITEBOX)
        maul_add_test(graph_continue WHITEBOX)
        maul_add_test(graph_gaps WHITEBOX)
        maul_add_test(graph_lasting WHITEBOX)
        maul_add_test(graph_target WHITEBOX)
        maul_add_test(graph_shot WHITEBOX)
        maul_add_test(graph_inertia WHITEBOX)
        maul_add_test(carry_blend WHITEBOX)
        maul_add_test(graph_dead_blend WHITEBOX)
        maul_add_test(graph_pose WHITEBOX)
        maul_add_test(graph_pose_node WHITEBOX)
        maul_add_test(graph_changed WHITEBOX)
        maul_add_test(match WHITEBOX)
        # The name totals' test holds about 200 MB, past Emscripten's
        # fixed default memory.
        if(EMSCRIPTEN)
            target_link_options(test_match PRIVATE -sALLOW_MEMORY_GROWTH=1)
        endif()
        maul_add_test(fpenv_api WHITEBOX)
        maul_add_test(match_search WHITEBOX)
        # An entry whose changed bytes name 2^32 - 1 frames: run alone, so
        # its own short timeout bounds the searches.
        if(TARGET test_match_search)
            add_test(NAME match_search_changed_entry COMMAND test_match_search changed-entry)
            set_tests_properties(match_search_changed_entry PROPERTIES LABELS match_search TIMEOUT 10)
        endif()
        maul_add_test(graph_match WHITEBOX)
        maul_add_test(graph_match_file WHITEBOX)
        maul_add_test(graph_models WHITEBOX)
        maul_add_test(graph_springs WHITEBOX)
        maul_add_test(graph_spring_node WHITEBOX)
        maul_add_test(graph_turn WHITEBOX)
        maul_add_test(graph_learned WHITEBOX)
        maul_add_test(graph_learned_file WHITEBOX)
        maul_add_test(spring WHITEBOX)
        maul_add_test(spring_motion WHITEBOX)
        maul_add_test(spring_rates WHITEBOX)
        maul_add_test(spring_state WHITEBOX)
        maul_add_test(spring_force WHITEBOX)
        maul_add_test(ragdoll WHITEBOX)
        maul_add_test(ragdoll_pose WHITEBOX)
        maul_add_test(ik_two_bone)
        maul_add_test(ik_aim)
        maul_add_test(ik_aim_batch)
        maul_add_test(ik_batch)
        maul_add_test(ik_ccd)
        maul_add_test(ik_limit WHITEBOX)
        maul_add_test(ik_fabrik)
        maul_add_test(ik_feet)
        maul_add_test(modify)
        maul_add_test(body_xpbd)
        maul_add_test(body_prepare)
        maul_add_test(body_sdls)
        maul_add_test(jacobi_svd WHITEBOX)
        maul_add_test(graph_chain_node WHITEBOX)
        maul_add_test(graph_body_node WHITEBOX)
        maul_add_test(retarget_map WHITEBOX)
        maul_add_test(retarget_pose WHITEBOX)
        maul_add_test(retarget_clip)
        maul_add_test(retarget_roles)
        maul_add_test(graph_retarget WHITEBOX)
        maul_add_test(graph_mirror WHITEBOX)
        maul_add_test(graph_laws)
        # The longest suite starts first. It has one thread, in which
        # ThreadSanitizer finds nothing, so there it tries fewer cases.
        set_tests_properties(graph_laws PROPERTIES COST 100)
        if(MAUL_ANIM_TSAN)
            target_compile_definitions(test_graph_laws PRIVATE GRAPH_LAWS_CASES=1000)
        endif()
        maul_add_test(graph_inspect)
        maul_add_test(guide)
        maul_add_test(graph_subset WHITEBOX)
        maul_add_test(graph_curves)
        maul_add_test(match_mirror WHITEBOX)
        maul_add_test(mirror_map WHITEBOX)
        maul_add_test(mirror_pose)
        maul_add_test(mirror_clip)
        maul_add_test(retarget_json)
        maul_add_test(mirror_json)
        maul_add_test(graph_ik_node WHITEBOX)
        maul_add_test(graph_feet WHITEBOX)
        maul_add_test(graph_modify WHITEBOX)
        maul_add_test(graph_foot_lock WHITEBOX)
        maul_add_test(ragdoll_getup WHITEBOX)
        maul_add_test(trajectory WHITEBOX)
        maul_add_test(learned WHITEBOX)
        maul_add_test(train WHITEBOX)
        maul_add_test(train_decompress WHITEBOX)
        maul_add_test(train_stages WHITEBOX)
        maul_add_test(learned_train WHITEBOX)
        maul_add_test(blend WHITEBOX)
        maul_add_test(blend_lanes WHITEBOX)
        maul_add_test(json WHITEBOX)
        maul_add_test(gltf WHITEBOX)
        maul_add_test(gltf_skeleton WHITEBOX)
        maul_add_test(gltf_clip WHITEBOX)
        maul_add_test(gltf_rate)
        maul_add_test(gltf_spring WHITEBOX)
        maul_add_test(gltf_ragdoll)
        maul_add_test(gltf_spring_extensions WHITEBOX)
        maul_add_test(arena WHITEBOX)
        maul_add_test(fbx WHITEBOX)
        maul_add_test(fbx_object WHITEBOX)
        maul_add_test(fbx_transform WHITEBOX)
        maul_add_test(fbx_model WHITEBOX)
        maul_add_test(fbx_work WHITEBOX)
        maul_add_test(fbx_world WHITEBOX)
        maul_add_test(fbx_units WHITEBOX)
        maul_add_test(fbx_skeleton WHITEBOX)
        maul_add_test(fbx_skin WHITEBOX)
        maul_add_test(fbx_curve WHITEBOX)
        maul_add_test(fbx_anim WHITEBOX)
        maul_add_test(fbx_clip WHITEBOX)
        maul_add_test(fbx_blend WHITEBOX)
        maul_add_test(fbx_keys WHITEBOX)
        maul_add_test(fbx_take WHITEBOX)
        maul_add_test(fbx_legacy WHITEBOX)
        maul_add_test(basis WHITEBOX)
        maul_add_test(hierarchy WHITEBOX)
        # Khronos sample models in test/data/gltf; FBX scenes in
        # test/data/fbx against ufbx's values.
        maul_add_test(gltf_fixtures WHITEBOX)
        maul_add_test(gltf_meshopt WHITEBOX)
        maul_add_test(gltf_compression WHITEBOX)
        maul_add_test(gltf_draco WHITEBOX)
        maul_add_test(gltf_draco_predict WHITEBOX)
        maul_add_test(gltf_draco_traverse WHITEBOX)
        maul_add_test(gltf_draco_skin)
        maul_add_test(gltf_mesh WHITEBOX)
        maul_add_test(fbx_influences)
        maul_add_test(fbx_morph)
        maul_add_test(fbx_fixtures)
        maul_add_test(guide_import)
        foreach(fixtures IN ITEMS test_gltf_fixtures test_gltf_compression test_gltf_draco test_gltf_draco_skin test_gltf_mesh
                                  test_fbx_fixtures
                                  test_guide_import)
            if(TARGET ${fixtures})
                target_compile_definitions(${fixtures} PRIVATE MANI_TEST_DATA="${PROJECT_SOURCE_DIR}/test/data")
                if(EMSCRIPTEN)
                    target_link_options(${fixtures} PRIVATE -sNODERAWFS=1)
                endif()
                if(WIN32)
                    target_compile_definitions(${fixtures} PRIVATE _CRT_SECURE_NO_WARNINGS)
                endif()
            endif()
        endforeach()
        # An import past a memory limit: with its address space limited,
        # malloc must refuse a small file's gigabytes, as Linux's
        # overcommit would otherwise grant them, and the import fail with
        # Capacity. At 512 MB the first of the file's 268 MB arrays is
        # granted and a later one refused, so the refusal comes in the
        # middle of the import; the test's time grows with the memory
        # granted before it (2.4 s at 4 GB). The sanitizers reserve too
        # much address space to run under a limit.
        if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND NOT MAUL_ANIM_SANITIZE AND NOT MAUL_ANIM_TSAN)
            add_test(NAME guide_import_memory_limit
                     COMMAND sh -c "ulimit -v 524288 && exec \"$0\" --default-huge"
                             $<TARGET_FILE:test_guide_import>)
            set_tests_properties(guide_import_memory_limit PROPERTIES LABELS guide_import)
        endif()
    endif()
    maul_add_header_tests()
    maul_add_exports_test()
    # Installs the build into the binary tree and builds and runs
    # test/consumer against it, as a consumer of the package would.
    if(MAUL_ANIM_TEST_PACKAGE AND MAUL_ANIM_INSTALL)
        set(config_args)
        if(CMAKE_CONFIGURATION_TYPES)
            set(config_args -DCONFIG=$<CONFIG>)
        endif()
        if(CMAKE_GENERATOR_TOOLSET)
            list(APPEND config_args -DTOOLSET=${CMAKE_GENERATOR_TOOLSET})
        endif()
        add_test(NAME package
                 COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${PROJECT_BINARY_DIR}
                         -DSOURCE_DIR=${PROJECT_SOURCE_DIR} "-DGENERATOR=${CMAKE_GENERATOR}"
                         -DC_COMPILER=${CMAKE_C_COMPILER} -DBACKEND=${MAUL_ANIM_SIMD_BACKEND}
                         ${config_args} -P ${PROJECT_SOURCE_DIR}/cmake/PackageTest.cmake)
        set_tests_properties(package PROPERTIES LABELS package)
    endif()
endif()

# The fuzz targets: test/fuzz_<area>.c, run as fuzz_<area> <corpus dir>,
# over the bytes programs hand the library; test_skeleton --seed <file>
# writes fuzz_skeleton's first seed.
if(MAUL_ANIM_FUZZ)
    # The library is instrumented too: its coverage guides libFuzzer, and
    # the sanitizers watch its code. Undefined behaviour stops the run.
    target_compile_options(maul-anim PRIVATE -fsanitize=fuzzer-no-link,address,undefined
                                             -fno-sanitize-recover=all)
    target_link_options(maul-anim PUBLIC -fsanitize=address,undefined)
    foreach(area skeleton skin influences morph clip graph graph_state graph_play graph_laws graph_json match learned checkpoint spring ragdoll retarget mirror map_json json gltf meshopt draco fbx)
        add_executable(fuzz_${area} test/fuzz_${area}.c)
        target_link_libraries(fuzz_${area} PRIVATE maul-anim)
        # Internal readers (JSON) are fuzzed through their own headers.
        target_include_directories(fuzz_${area} PRIVATE ${PROJECT_SOURCE_DIR}/src)
        maul_apply_flags(fuzz_${area})
        target_compile_options(fuzz_${area} PRIVATE -fsanitize=fuzzer,address,undefined
                                                      -fno-sanitize-recover=all)
        target_link_options(fuzz_${area} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()
endif()

# The ufbx differential: ufbx at its pinned commit, with its
# corpus, fetched for the tool alone and never linked into the library.
if(MAUL_ANIM_DIFFERENTIAL)
    if(NOT MAUL_ANIM_OFFLINE)
        message(FATAL_ERROR "MAUL_ANIM_DIFFERENTIAL needs MAUL_ANIM_OFFLINE")
    endif()
    include(FetchContent)
    FetchContent_Declare(ufbx GIT_REPOSITORY https://github.com/ufbx/ufbx.git
                              GIT_TAG 5955c5c0b042ac2dc6f32955ab206aaec0620cfc)
    FetchContent_MakeAvailable(ufbx)
    add_executable(fbx_differential tools/fbx_differential.c tools/fbx_differential_mesh.c
        tools/fbx_differential_open.c ${ufbx_SOURCE_DIR}/ufbx.c)
    target_include_directories(fbx_differential SYSTEM PRIVATE ${ufbx_SOURCE_DIR})
    # The opening times read bench_clock.h's clock, which a strict C build
    # declares only when asked for POSIX.
    target_include_directories(fbx_differential PRIVATE ${PROJECT_SOURCE_DIR}/bench)
    if(NOT WIN32 AND NOT APPLE)
        set_source_files_properties(tools/fbx_differential_open.c PROPERTIES
            COMPILE_DEFINITIONS _POSIX_C_SOURCE=200809L)
    endif()
    target_link_libraries(fbx_differential PRIVATE maul-anim)
    maul_apply_flags(fbx_differential)
    if(NOT MSVC)
        target_link_libraries(fbx_differential PRIVATE m)
    endif()
    # ufbx is someone else's code: built as it is, without our warnings.
    set_source_files_properties(${ufbx_SOURCE_DIR}/ufbx.c PROPERTIES COMPILE_OPTIONS -w)
    set(MAUL_ANIM_UFBX_DATA ${ufbx_SOURCE_DIR}/data CACHE INTERNAL "ufbx's corpus")
    # The cgltf differential: the time of opening glTF files against
    # cgltf at its pinned commit (v1.15), on the fixtures and the Khronos
    # sample BrainStem (CC BY 4.0), fetched for the tool alone.
    FetchContent_Declare(cgltf GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
                               GIT_TAG 360db1a95480fe102ae9c69b27c5d101167ff5ba)
    FetchContent_Declare(brainstem
        URL https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/BrainStem/glTF-Binary/BrainStem.glb
        URL_HASH SHA256=ddda3a53b5c9771f992463034a430340ba2bac571e5869c723f7cba4976e9174
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_MakeAvailable(cgltf brainstem)
    add_executable(gltf_differential tools/gltf_differential.c tools/gltf_differential_cgltf.c)
    target_include_directories(gltf_differential SYSTEM PRIVATE ${cgltf_SOURCE_DIR})
    target_include_directories(gltf_differential PRIVATE ${PROJECT_SOURCE_DIR}/bench)
    target_link_libraries(gltf_differential PRIVATE maul-anim)
    maul_apply_flags(gltf_differential)
    # cgltf is someone else's code: built as it is, without our warnings.
    set_source_files_properties(tools/gltf_differential_cgltf.c PROPERTIES COMPILE_OPTIONS -w)
    if(NOT WIN32 AND NOT APPLE)
        set_source_files_properties(tools/gltf_differential.c PROPERTIES
            COMPILE_DEFINITIONS _POSIX_C_SOURCE=200809L)
    endif()
    set(MAUL_ANIM_BRAINSTEM ${brainstem_SOURCE_DIR}/BrainStem.glb CACHE INTERNAL "BrainStem.glb")
    # The ACL differential, the one C++ program: ACL and RTM are header
    # only, read at pinned commits; their own
    # projects are not built (SOURCE_SUBDIR names none).
    enable_language(CXX)
    FetchContent_Declare(acl GIT_REPOSITORY https://github.com/nfrechette/acl.git
                             GIT_TAG 3ee568542eca4428e1041908b4a644b98e7885bd
                             GIT_SUBMODULES "" SOURCE_SUBDIR not-built)
    FetchContent_Declare(rtm GIT_REPOSITORY https://github.com/nfrechette/rtm.git
                             GIT_TAG dd384b40c4a8f15ceff4f743c4f3ae7ce4730981
                             GIT_SUBMODULES "" SOURCE_SUBDIR not-built)
    FetchContent_MakeAvailable(acl rtm)
    add_executable(acl_differential tools/acl_differential.cc)
    set_target_properties(acl_differential PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
                                                      CXX_EXTENSIONS OFF)
    target_include_directories(acl_differential SYSTEM PRIVATE ${acl_SOURCE_DIR}/includes
                                                               ${rtm_SOURCE_DIR}/includes)
    target_include_directories(acl_differential PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(acl_differential PRIVATE maul-anim)
    maul_apply_flags(acl_differential)
    # The ozz differential: the few ozz-animation sources blending and
    # building a skeleton need, compiled as they are; its own project
    # (CMake 3.30, samples, tools) is not built.
    FetchContent_Declare(ozz GIT_REPOSITORY https://github.com/guillaumeblanc/ozz-animation.git
                             GIT_TAG 744eb9d99f606eda849acb0b1204f7a3dc20bca1
                             GIT_SUBMODULES "" SOURCE_SUBDIR not-built)
    FetchContent_MakeAvailable(ozz)
    set(MAUL_OZZ_SOURCES
        src/base/memory/allocator.cc src/base/platform.cc src/base/log.cc src/base/io/archive.cc
        src/base/io/stream.cc src/base/containers/string_archive.cc
        src/base/maths/simd_math_archive.cc src/base/maths/soa_math_archive.cc
        src/base/maths/math_archive.cc src/base/maths/simd_math.cc
        src/animation/runtime/skeleton.cc src/animation/runtime/blending_job.cc
        src/animation/runtime/local_to_model_job.cc
        src/animation/offline/raw_skeleton.cc src/animation/offline/skeleton_builder.cc)
    list(TRANSFORM MAUL_OZZ_SOURCES PREPEND ${ozz_SOURCE_DIR}/)
    add_executable(ozz_differential tools/ozz_differential.cc ${MAUL_OZZ_SOURCES})
    set_target_properties(ozz_differential PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
                                                      CXX_EXTENSIONS OFF)
    target_include_directories(ozz_differential SYSTEM PRIVATE ${ozz_SOURCE_DIR}/include
                                                               ${ozz_SOURCE_DIR}/src)
    target_link_libraries(ozz_differential PRIVATE maul-anim)
    maul_apply_flags(ozz_differential)
    set_source_files_properties(${MAUL_OZZ_SOURCES} PROPERTIES COMPILE_OPTIONS -w)
    # The IK differential: ozz's two IK jobs and its math.
    set(MAUL_OZZ_IK_SOURCES src/animation/runtime/ik_two_bone_job.cc
                              src/animation/runtime/ik_aim_job.cc src/base/maths/simd_math.cc)
    list(TRANSFORM MAUL_OZZ_IK_SOURCES PREPEND ${ozz_SOURCE_DIR}/)
    add_executable(ik_differential tools/ik_differential.cc ${MAUL_OZZ_IK_SOURCES})
    set_target_properties(ik_differential PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
                                                     CXX_EXTENSIONS OFF)
    target_include_directories(ik_differential SYSTEM PRIVATE ${ozz_SOURCE_DIR}/include
                                                              ${ozz_SOURCE_DIR}/src)
    target_link_libraries(ik_differential PRIVATE maul-anim)
    maul_apply_flags(ik_differential)
    set_source_files_properties(${MAUL_OZZ_IK_SOURCES} PROPERTIES COMPILE_OPTIONS -w)
    # The mesh codecs' differential: Google's Draco and meshoptimizer,
    # each built by its own project, meshoptimizer's decoders scalar as
    # the library's are.
    FetchContent_Declare(draco GIT_REPOSITORY https://github.com/google/draco.git
                               GIT_TAG d429de84b52a860705507da0884764c5d8321423
                               GIT_SUBMODULES "")
    FetchContent_Declare(meshoptimizer GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
                                       GIT_TAG f0a684f11ead064e176775c9b796f82a55910e92)
    # Built for the library's instruction set and with its math flags, so
    # neither side has more to compile with: no contraction (with it,
    # Draco's normals differ in their last bits on Arm), no errno.
    set(MAUL_CXX_FLAGS_BEFORE "${CMAKE_CXX_FLAGS}")
    if(NOT MSVC)
        list(JOIN MAUL_ARCH_FLAGS " " MAUL_REFERENCE_FLAGS)
        string(APPEND CMAKE_CXX_FLAGS
            " -ffp-contract=off -fno-math-errno ${MAUL_REFERENCE_FLAGS}")
    endif()
    FetchContent_MakeAvailable(draco meshoptimizer)
    set(CMAKE_CXX_FLAGS "${MAUL_CXX_FLAGS_BEFORE}")
    target_compile_definitions(meshoptimizer PRIVATE MESHOPTIMIZER_NO_SIMD)
    add_executable(mesh_codec_differential tools/mesh_codec_differential.cc)
    set_target_properties(mesh_codec_differential PROPERTIES CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_include_directories(mesh_codec_differential SYSTEM PRIVATE ${draco_SOURCE_DIR}/src
        ${draco_BINARY_DIR} ${PROJECT_BINARY_DIR} ${meshoptimizer_SOURCE_DIR}/src)
    target_include_directories(mesh_codec_differential PRIVATE ${PROJECT_SOURCE_DIR}/src
                                                               ${PROJECT_SOURCE_DIR}/bench)
    if(NOT WIN32 AND NOT APPLE)
        target_compile_definitions(mesh_codec_differential PRIVATE _POSIX_C_SOURCE=200809L)
    endif()
    target_link_libraries(mesh_codec_differential PRIVATE maul-anim draco::draco meshoptimizer)
    maul_apply_flags(mesh_codec_differential)
    # The Godot differential of retargeting: rigs and poses
    # for Godot's RetargetModifier3D, its results checked.
    add_executable(retarget_godot tools/retarget_godot.c)
    target_link_libraries(retarget_godot PRIVATE maul-anim)
    maul_apply_flags(retarget_godot)
    # The Godot differential of the chain solvers, against Godot's CCDIK3D
    # and FABRIK3D.
    add_executable(chain_godot tools/chain_godot.c)
    target_include_directories(chain_godot PRIVATE ${PROJECT_SOURCE_DIR}/bench)
    if(NOT WIN32 AND NOT APPLE)
        target_compile_definitions(chain_godot PRIVATE _POSIX_C_SOURCE=200809L)
    endif()
    target_link_libraries(chain_godot PRIVATE maul-anim)
    maul_apply_flags(chain_godot)
endif()

# The benchmarks build their scenes with the builders.
if(MAUL_ANIM_BUILD_BENCH AND MAUL_ANIM_OFFLINE AND EXISTS ${PROJECT_SOURCE_DIR}/bench/bench_main.c)
    add_subdirectory(bench)
endif()

if(MAUL_ANIM_INSTALL)
    # Without the offline side, its headers are not installed.
    if(NOT MAUL_ANIM_OFFLINE)
        file(GLOB MAUL_PUBLIC_HEADERS RELATIVE ${PROJECT_SOURCE_DIR}/include/maul-anim
            ${PROJECT_SOURCE_DIR}/include/maul-anim/*.h)
        list(REMOVE_ITEM MAUL_PUBLIC_HEADERS build.h import.h)
    endif()
    # The backend in the package files: the CMake package sets
    # maul-anim_SIMD_BACKEND, and pkg-config's description names it.
    set(MAUL_PACKAGE_DEPENDENCIES "set(maul-anim_SIMD_BACKEND \"${MAUL_ANIM_SIMD_BACKEND}\")")
    if(MAUL_ANIM_SIMD_BACKEND STREQUAL "avx2")
        set(PROJECT_DESCRIPTION
            "${PROJECT_DESCRIPTION}; built for AVX2 and FMA, checked by maniCheckCpu")
    else()
        set(PROJECT_DESCRIPTION "${PROJECT_DESCRIPTION}; SIMD backend ${MAUL_ANIM_SIMD_BACKEND}")
    endif()
    include(cmake/Install.cmake)
endif()
