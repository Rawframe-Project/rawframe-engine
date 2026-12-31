cmake_minimum_required(VERSION 3.25)

# The library's identity. The family's CMake modules and tools read these.
set(MAUL_LIBRARY maul-vfx)
set(MAUL_API_PREFIX mvfx)
set(MAUL_MACRO_PREFIX MVFX)
set(MAUL_TITLE "Maul VFX")
set(MAUL_PREFIX MAUL_VFX)

include(cmake/ReadVersion.cmake)
maul_read_version(${CMAKE_CURRENT_SOURCE_DIR}/include/maul-vfx/base.h MVFX MAUL_VERSION)
project(maul-vfx
    VERSION ${MAUL_VERSION}
    DESCRIPTION "Particles, ribbons, trails and beams simulated deterministically for any renderer"
    LANGUAGES C)

option(MAUL_VFX_BUILD_TESTS "Build the test suites" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_VFX_BUILD_BENCH "Build the benchmarks" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_VFX_BUILD_SAMPLES "Build the samples" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_VFX_BUILD_SHARED "Build a shared library instead of a static one" OFF)
option(MAUL_VFX_INSTALL "Generate install rules" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_VFX_WERROR "Treat compiler warnings as errors" OFF)
option(MAUL_VFX_SANITIZE "Instrument with AddressSanitizer and UBSan" OFF)
option(MAUL_VFX_TSAN "Instrument with ThreadSanitizer" OFF)
option(MAUL_VFX_COVERAGE "Instrument for gcov coverage" OFF)
option(MAUL_VFX_FUZZ "Build the libFuzzer targets (Clang)" OFF)
option(MAUL_VFX_RHI "Build maul-vfx-rhi, the GPU part on Maul RHI" OFF)
option(MAUL_VFX_DIFFERENTIAL "Build the speed differential against Effekseer (fetches Effekseer)" OFF)

# Every executable (tests, benchmarks, tools) lands in the top of the
# build tree, so scripts and CI find them in one place.
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
endif()

include(GNUInstallDirs)
include(cmake/CompilerFlags.cmake)

# No function of the library may take a stack frame over 64 KB, in any
# build: a host's thread may have Windows' 1 MB, and an unoptimized build
# keeps every temporary on the stack, a compound literal of a large struct
# among them. With MAUL_VFX_WERROR it is an error; CI's unoptimized build
# of both parts (the checks job) is where it shows.
function(mvfx_limit_frames target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /clang:-Wframe-larger-than=65536)
    else()
        target_compile_options(${target} PRIVATE -Wframe-larger-than=65536)
    endif()
endfunction()
include(cmake/Library.cmake)
include(cmake/Testing.cmake)

if(MAUL_VFX_BUILD_SHARED)
    set(MAUL_LIBRARY_KIND SHARED)
else()
    set(MAUL_LIBRARY_KIND STATIC)
endif()
add_library(maul-vfx ${MAUL_LIBRARY_KIND}
    src/allocator.c
    src/aero.c
    src/appearance.c
    src/attach.c
    src/beam.c
    src/bounds.c
    src/bounce.c
    src/collide.c
    src/base.c
    src/birth.c
    src/context.c
    src/convex.c
    src/curve.c
    src/curve_integral.c
    src/death_heap.c
    src/depth.c
    src/direction.c
    src/drag.c
    src/effect.c
    src/effect_check.c
    src/effect_gas.c
    src/effect_parts.c
    src/effect_api.c
    src/elementary.c
    src/expand.c
    src/force.c
    src/grid.c
    src/grid_api.c
    src/integrate.c
    src/kill.c
    src/layout.c
    src/layout_api.c
    src/life.c
    src/liquid.c
    src/liquid_kernel.c
    src/emitter_step.c
    src/planner.c
    src/plan_resolved.c
    src/emitter_view.c
    src/event.c
    src/neighbor.c
    src/contact.c
    src/plexus.c
    src/unit.c
    src/steer.c
    src/event_spawn.c
    src/fpenv.c
    src/gas.c
    src/gas_api.c
    src/gas_plan.c
    src/gas_view.c
    src/gas_forces.c
    src/gas_lattice.c
    src/gas_liquid.c
    src/box.c
    src/rate_check.c
    src/read_format.c
    src/cover.c
    src/cover_step.c
    src/cover_read.c
    src/water.c
    src/water_api.c
    src/water_step.c
    src/way.c
    src/water_shallow.c
    src/water_ground.c
    src/water_couple.c
    src/water_plan.c
    src/file.c
    src/file_codec.c
    src/file_fields.c
    src/field_path.c
    src/gas_surface.c
    src/marching_table.c
    src/surface_mesh.c
    src/gas_pressure.c
    src/gas_read.c
    src/gas_solid.c
    src/gas_splat.c
    src/gas_step.c
    src/gradient.c
    src/hash.c
    src/host_module.c
    src/hull.c
    src/instance.c
    src/instance_api.c
    src/instance_inputs.c
    src/instance_stop.c
    src/mesh.c
    src/mesh_api.c
    src/noise.c
    src/output.c
    src/over_life.c
    src/ribbon.c
    src/rigid.c
    src/rigid_body.c
    src/rigid_box.c
    src/rigid_colour.c
    src/rigid_contact.c
    src/rigid_flow.c
    src/rigid_pair.c
    src/rigid_polytope.c
    src/rigid_shape.c
    src/rigid_sleep.c
    src/rigid_wake.c
    src/scene_query.c
    src/self.c
    src/shape.c
    src/slots.c
    src/sort.c
    src/space.c
    src/spawn.c
    src/step.c
    src/tasks.c
    src/tube.c
    src/value.c
    src/velocity.c
    src/velocity_modules.c
    src/view.c)
maul_configure_library(maul-vfx)
mvfx_limit_frames(maul-vfx)
# sqrt, floor, ceil and the other exactly rounded functions the library
# takes from libm (tools/libm-allowed.txt); the tests' oracles use more
# of it.
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(maul-vfx PUBLIC m)
endif()

if(MAUL_VFX_RHI)
    include(cmake/Rhi.cmake)
endif()

if(MAUL_VFX_BUILD_TESTS)
    # The tests' hooks (src/test_hooks.h) in a library of their own, never
    # installed, so the library's archive never holds them; the suites
    # that use them link it. A shared library hides the functions they
    # reach, and the white-box suites are skipped there.
    if(NOT MAUL_VFX_BUILD_SHARED)
        add_library(maul-vfx-test-hooks STATIC src/test_hooks.c)
        target_link_libraries(maul-vfx-test-hooks PUBLIC maul-vfx)
        target_include_directories(maul-vfx-test-hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
        maul_apply_flags(maul-vfx-test-hooks)
    endif()
    enable_testing()
    maul_add_test(aero)
    maul_add_test(attach WHITEBOX)
    maul_add_test(base)
    maul_add_test(beam)
    maul_add_test(guide)
    maul_add_test(chain)
    maul_add_test(self)
    maul_add_test(sheet)
    maul_add_test(bounds)
    maul_add_test(collide)
    maul_add_test(bounce)
    maul_add_test(collide_grid)
    maul_add_test(contact)
    maul_add_test(context)
    maul_add_test(const_calls)
    maul_add_test(curve)
    maul_add_test(curve_integral)
    maul_add_test(depth)
    maul_add_test(effect)
    maul_add_test(refusal)
    maul_add_test(force)
    maul_add_test(gas WHITEBOX)
    maul_add_test(gas_pressure WHITEBOX)
    maul_add_test(gas_forces WHITEBOX)
    maul_add_test(gas_solid WHITEBOX)
    maul_add_test(gas_push)
    maul_add_test(gas_couple WHITEBOX)
    maul_add_test(gas_liquid WHITEBOX)
    maul_add_test(gas_surface)
    maul_add_test(surface_mesh WHITEBOX)
    maul_add_test(gas_read WHITEBOX)
    maul_add_test(cover WHITEBOX)
    maul_add_test(water)
    maul_add_test(water_shallow WHITEBOX)
    maul_add_test(water_couple WHITEBOX)
    maul_add_test(liquid)
    maul_add_test(liquid_flow)
    maul_add_test(elementary WHITEBOX)
    maul_add_test(elementary_bits)
    maul_add_test(emitter_step WHITEBOX)
    maul_add_test(plan WHITEBOX)
    maul_add_test(plan_gas)
    maul_add_test(plan_liquid)
    maul_add_test(plan_water)
    maul_add_test(event)
    maul_add_test(event_spawn)
    maul_add_test(expand)
    maul_add_test(expand_ribbon)
    maul_add_test(elementary_sweep WHITEBOX MANUAL)
    # How even the hash's words are, run by hand (docs/operations/development.md).
    add_executable(hash_evenness tools/hash_evenness.c)
    target_include_directories(hash_evenness PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(hash_evenness PRIVATE maul-vfx)
    maul_apply_flags(hash_evenness)
    maul_add_test(golden WHITEBOX)
    maul_add_test(file)
    maul_add_test(file_padding)
    maul_add_test(file_defaults WHITEBOX)
    maul_add_test(grid)
    maul_add_test(half)
    maul_add_test(host)
    maul_add_test(host_module)
    maul_add_test(integrate)
    maul_add_test(kill)
    maul_add_test(lights)
    maul_add_test(limits)
    maul_add_test(instance)
    maul_add_test(mesh)
    maul_add_test(negatives)
    maul_add_test(not_misuse)
    maul_add_test(noise)
    maul_add_test(output)
    maul_add_test(over_life)
    maul_add_test(motion)
    maul_add_test(half_sweep MANUAL)
    maul_add_test(neighbor)
    maul_add_test(offscreen)
    maul_add_test(pair_force)
    maul_add_test(plexus)
    maul_add_test(quality)
    maul_add_test(random)
    maul_add_test(ribbon)
    maul_add_test(ribbon_shape)
    maul_add_test(scene_query)
    maul_add_test(shape)
    maul_add_test(sort)
    maul_add_test(spawn)
    maul_add_test(drive)
    maul_add_test(step)
    maul_add_test(tear WHITEBOX)
    maul_add_test(rigid)
    maul_add_test(rigid_crowd)
    maul_add_test(rigid_pair WHITEBOX)
    maul_add_test(hull)
    maul_add_test(convex)
    maul_add_test(rigid_hull)
    maul_add_test(rigid_sleep)
    maul_add_test(steering)
    maul_add_test(trail)
    maul_add_test(tube)
    maul_add_test(value)
    maul_add_test(velocity_modules)
    maul_add_test(tasks)
    maul_add_test(fpenv WHITEBOX)
    maul_add_test(float_mode)
    maul_add_test(host_calls)
    maul_add_test(hosts)
    maul_add_exports_test()
    # The web build has no threads; the twins need four.
    if(NOT EMSCRIPTEN)
        maul_add_test(twins WHITEBOX POSIX)
    endif()
    # The suites that use the tests' hooks.
    if(NOT MAUL_VFX_BUILD_SHARED)
        foreach(suite attach gas gas_couple gas_forces gas_liquid gas_pressure gas_read gas_solid
                emitter_step golden plan rigid_pair surface_mesh tear water_couple water_shallow)
            target_link_libraries(test_${suite} PRIVATE maul-vfx-test-hooks)
        endforeach()
        # Where the twins are built at all: not on the web or Windows.
        if(TARGET test_twins)
            target_link_libraries(test_twins PRIVATE maul-vfx-test-hooks)
        endif()
    endif()
    if(MAUL_VFX_RHI)
        # The GPU part's kernels on a real device; skipped (77) without an
        # adapter unless MVFX_RHI_REQUIRED is set.
        # The test-only kernels' containers, written as the part's are.
        mvfx_kernel_containers(mvfx-test-kernels test/kernels)
        maul_add_test(rhi_kernels WHITEBOX)
        target_link_libraries(test_rhi_kernels PRIVATE maul-vfx-rhi)
        target_include_directories(test_rhi_kernels PRIVATE ${PROJECT_SOURCE_DIR}/rhi/src
            "${MVFX_KERNEL_HEADERS}")
        add_dependencies(test_rhi_kernels mvfx-test-kernels)
        # The suites that drive a device carry integration, and nightly: they
        # compile and run many kernels on lavapipe, which takes over an hour,
        # so they run in the nightly extended check. Any message of the
        # Vulkan validation layer fails them.
        # hygiene: a device test skips without an adapter, unless a cell requires one
        set_tests_properties(rhi_kernels PROPERTIES SKIP_RETURN_CODE 77
                             FAIL_REGULAR_EXPRESSION "Validation Error|VUID-|SYNC-HAZARD")
        set_property(TEST rhi_kernels APPEND PROPERTY LABELS integration nightly)
        # A value of MVFX_RHI_REQUIRED that names no driver fails the device
        # suites before any adapter search (test/rhi_driver.h), so this needs
        # no device: exit status 1 and the refusal's message as its whole
        # output, both required.
        add_test(NAME rhi_required_unknown
                 COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:test_rhi_kernels>
                         "-DEXPECT=FAIL: MVFX_RHI_REQUIRED is .vulcan., which names no driver: set it to vulkan, d3d12 or metal, or leave it unset"
                         -P ${PROJECT_SOURCE_DIR}/cmake/ExpectRefusal.cmake)
        set_tests_properties(rhi_required_unknown PROPERTIES
                             ENVIRONMENT "MVFX_RHI_REQUIRED=vulcan" LABELS rhi_kernels)
        # Planned instances on the device beside the CPU path, through the
        # tests' shared harness: their particles, and their records.
        foreach(suite rhi_sim rhi_records rhi_events rhi_spawn rhi_shapes rhi_ribbons
                rhi_ribbon_points rhi_beams rhi_lights rhi_sprites rhi_neighbors rhi_steering
                rhi_contacts rhi_plexus rhi_units rhi_rigid rhi_pairs rhi_gas rhi_liquid
                rhi_water rhi_surface_gas rhi_shared rhi_covers)
            maul_add_test(${suite} WHITEBOX)
            target_sources(test_${suite} PRIVATE ${PROJECT_SOURCE_DIR}/test/rhi_harness.c
                ${PROJECT_SOURCE_DIR}/test/rhi_apart.c ${PROJECT_SOURCE_DIR}/test/rhi_waters.c
                ${PROJECT_SOURCE_DIR}/test/rhi_surfaces.c ${PROJECT_SOURCE_DIR}/test/rhi_samples.c)
            # The hooks lock-step the CPU twin with the GPU (test_hooks.h).
            target_link_libraries(test_${suite} PRIVATE maul-vfx-rhi maul-vfx-test-hooks)
            target_include_directories(test_${suite} PRIVATE "${MVFX_KERNEL_HEADERS}")
            add_dependencies(test_${suite} mvfx-test-kernels)
            # Each compares a step at a time on lavapipe, and compiles every
            # kernel it dispatches first: on a cold shader cache, as CI's
            # runs start, rhi_sim takes 335 to 825 seconds on its runners,
            # and a slow runner half as fast again passed 900. They get 1800
            # in place of a run's default.
            # hygiene: a device test skips without an adapter, unless a cell requires one
            set_tests_properties(${suite} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800
                                 FAIL_REGULAR_EXPRESSION "Validation Error|VUID-|SYNC-HAZARD")
            set_property(TEST ${suite} APPEND PROPERTY LABELS integration nightly)
        endforeach()
        # On D3D12 with the Agility SDK (the windows-rhi-d3d12 preset),
        # rhi_kernels runs under the debug layer and GPU-based validation and
        # fails on any error it reports. That is Maul RHI's own
        # test/d3d12_debug.c from the tree fetched at the pinned tag, which
        # also exports the Agility SDK the test loads from D3D12/ beside it.
        # It is a test file of Maul RHI, not its interface: a pin that moves
        # or renames it fails here. The suites that build a simulation do not
        # run there: WARP, the runners' D3D12 adapter, faults compiling the
        # simulation's kernels (the preset says where that is tracked).
        set(MAUL_VFX_D3D12_AGILITY "" CACHE PATH
            "The Agility SDK's bin/x64 folder: rhi_kernels runs on it under the debug layer")
        if(MAUL_VFX_D3D12_AGILITY)
            set(mvfx_d3d12_debug "${maul-rhi_SOURCE_DIR}/test/d3d12_debug.c")
            if(NOT WIN32 OR NOT MAUL_RHI_D3D12_DRIVER OR NOT EXISTS "${mvfx_d3d12_debug}")
                message(FATAL_ERROR "MAUL_VFX_D3D12_AGILITY needs a Windows build on a fetched "
                                    "Maul RHI ${MAUL_VFX_RHI_VERSION} with its D3D12 driver and "
                                    "test/d3d12_debug.c")
            endif()
            file(GLOB mvfx_agility "${MAUL_VFX_D3D12_AGILITY}/*.dll")
            if(NOT mvfx_agility)
                message(FATAL_ERROR "MAUL_VFX_D3D12_AGILITY holds no DLL: ${MAUL_VFX_D3D12_AGILITY}")
            endif()
            target_sources(test_rhi_kernels PRIVATE "${mvfx_d3d12_debug}")
            target_include_directories(test_rhi_kernels PRIVATE "${maul-rhi_SOURCE_DIR}/test")
            target_include_directories(test_rhi_kernels SYSTEM PRIVATE
                "${maul-rhi_SOURCE_DIR}/directx")
            target_compile_definitions(test_rhi_kernels PRIVATE MVFX_RHI_D3D12_DEBUG)
            target_link_libraries(test_rhi_kernels PRIVATE d3d12 dxgi)
            add_custom_target(maul_vfx_agility ALL
                COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:test_rhi_kernels>/D3D12
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${mvfx_agility}
                        $<TARGET_FILE_DIR:test_rhi_kernels>/D3D12
                VERBATIM)
        endif()
        # A mesh's region and the element its thresholds choose, beside the
        # CPU path's sampler; no device needed.
        maul_add_test(rhi_mesh_image WHITEBOX)
        target_link_libraries(test_rhi_mesh_image PRIVATE maul-vfx-rhi)
        target_include_directories(test_rhi_mesh_image PRIVATE ${PROJECT_SOURCE_DIR}/rhi/src)
        maul_add_test(rhi_object)
        target_link_libraries(test_rhi_object PRIVATE maul-vfx-rhi)
        # The bytes a step uploads, on the test driver's frame log.
        maul_add_test(rhi_uploads)
        target_link_libraries(test_rhi_uploads PRIVATE maul-vfx-rhi)
        # Host code calling back into a simulation, refused.
        maul_add_test(rhi_host_calls)
        target_link_libraries(test_rhi_host_calls PRIVATE maul-vfx-rhi)
        # The calls that take a context, given a NULL one.
        maul_add_test(rhi_not_misuse)
        target_link_libraries(test_rhi_not_misuse PRIVATE maul-vfx-rhi)
        # The guide's GPU part blocks on a device.
        maul_add_test(guide_rhi)
        target_link_libraries(test_guide_rhi PRIVATE maul-vfx-rhi)
        # hygiene: a device test skips without an adapter, unless a cell requires one
        set_tests_properties(guide_rhi PROPERTIES SKIP_RETURN_CODE 77
                             FAIL_REGULAR_EXPRESSION "Validation Error|VUID-|SYNC-HAZARD")
        set_property(TEST guide_rhi APPEND PROPERTY LABELS integration nightly)
    endif()
    maul_add_header_tests()
    # The library keeps within WebAssembly's default 64 KiB stack: on the
    # web its tests run with that stack, every frame checked against it,
    # so a change that overflows it fails them.
    if(EMSCRIPTEN)
        get_property(targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
        foreach(target IN LISTS targets)
            if(target MATCHES "^test_")
                target_link_options(${target} PRIVATE -sSTACK_SIZE=65536
                                    -sSTACK_OVERFLOW_CHECK=2)
            endif()
        endforeach()
    endif()
endif()

# The fuzz targets: test/fuzz_<area>.c, run as fuzz_<area> <corpus dir>,
# over the bytes programs load and hand the library. test/corpus holds a
# minimized seed corpus for each (fuzz_<area>.tar.gz); test_golden --seeds
# <dir> writes the golden scene's effects as the targets' first seeds.
if(MAUL_VFX_FUZZ)
    # The library is instrumented too: its coverage guides libFuzzer, and
    # the sanitizers watch its code, not only the targets'. Undefined
    # behaviour stops the run, as a failed check does.
    target_compile_options(maul-vfx PRIVATE -fsanitize=fuzzer-no-link,address,undefined
                                            -fno-sanitize-recover=all)
    target_link_options(maul-vfx PUBLIC -fsanitize=address,undefined)
    foreach(area file step)
        add_executable(fuzz_${area} test/fuzz_${area}.c)
        target_link_libraries(fuzz_${area} PRIVATE maul-vfx)
        # The targets reach the library's own functions.
        target_include_directories(fuzz_${area} PRIVATE ${PROJECT_SOURCE_DIR}/src)
        maul_apply_flags(fuzz_${area})
        target_compile_options(fuzz_${area} PRIVATE -fsanitize=fuzzer,address,undefined
                                                     -fno-sanitize-recover=all)
        target_link_options(fuzz_${area} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()
endif()

# The Effekseer differential: Effekseer's CPU runtime (its core, without
# a renderer) at a pinned commit, fetched for the tool alone and never
# linked into the library. Its sources are compiled as they are, without
# our warnings; its own project (its tools, editors and renderers) is not
# built.
if(MAUL_VFX_DIFFERENTIAL)
    enable_language(CXX)
    include(FetchContent)
    FetchContent_Declare(effekseer
        URL https://github.com/effekseer/Effekseer/archive/b5700082b49bc5f919610880dafddc90211a9a4e.tar.gz
        URL_HASH SHA256=fe3d4883389eebf96698f35b303b1672210a9a74cf22b594d81a37fb01aa6a58
        SOURCE_SUBDIR not-built)
    FetchContent_MakeAvailable(effekseer)
    find_package(Threads REQUIRED)
    set(MVFX_EFFEKSEER_SOURCES
        Color CoordinateSystem CurveLoader DefaultEffectLoader DefaultFile Effect EffectNode
        EffectNodeModel EffectNodeRibbon EffectNodeRing EffectNodeRoot EffectNodeSprite
        EffectNodeTrack FCurves Instance InstanceChunk InstanceContainer InstanceGlobal
        InstanceGroup InternalScript Manager Matrix43 Matrix44 Random RectF RenderingTransform
        Resource ResourceManager Setting Vector2D Vector3D WorkerThread
        Material/Effekseer.MaterialFile Material/Effekseer.CompiledMaterial
        Material/Effekseer.MaterialCompiler IO/Effekseer.EfkEfcFactory
        Parameter/Effekseer.Collisions Parameter/Effekseer.Easing Parameter/Effekseer.Parameters
        Parameter/Effekseer.KillRules Parameter/Effekseer.GpuParticlesParameter
        Parameter/Effekseer.Rotation Parameter/Effekseer.Trigger
        Utils/Effekseer.CustomAllocator SIMD/Mat43f SIMD/Mat44f SIMD/Utils
        Noise/Effekseer.CurlNoise ForceField/Effekseer.ForceFields
        Model/Effekseer.ProceduralModelGenerator Model/Effekseer.Model Model/Effekseer.ModelLoader
        Model/Effekseer.SplineGenerator Model/Effekseer.PointCacheGenerator
        VectorField/Effekseer.VectorField VectorField/Effekseer.VectorFieldLoader)
    set(MVFX_EFFEKSEER_DIR ${effekseer_SOURCE_DIR}/Dev/Cpp/Effekseer)
    list(TRANSFORM MVFX_EFFEKSEER_SOURCES REPLACE "^([A-Za-z0-9]+)$" "Effekseer.\\1")
    list(TRANSFORM MVFX_EFFEKSEER_SOURCES PREPEND ${MVFX_EFFEKSEER_DIR}/Effekseer/)
    list(TRANSFORM MVFX_EFFEKSEER_SOURCES APPEND .cpp)
    add_executable(effekseer_differential tools/effekseer_differential.cc
                                          tools/effekseer_differential_maul.c
                                          ${MVFX_EFFEKSEER_SOURCES})
    set_target_properties(effekseer_differential PROPERTIES CXX_STANDARD 17
                                                            CXX_STANDARD_REQUIRED ON
                                                            CXX_EXTENSIONS OFF)
    target_include_directories(effekseer_differential SYSTEM PRIVATE ${MVFX_EFFEKSEER_DIR})
    target_include_directories(effekseer_differential PRIVATE ${PROJECT_SOURCE_DIR}/bench)
    target_compile_definitions(effekseer_differential PRIVATE
        MVFX_EFFEKSEER_EFFECT="${effekseer_SOURCE_DIR}/Examples/Resources/square_r.efkefc")
    target_link_libraries(effekseer_differential PRIVATE maul-vfx Threads::Threads)
    maul_apply_flags(effekseer_differential)
    set_source_files_properties(${MVFX_EFFEKSEER_SOURCES} PROPERTIES COMPILE_OPTIONS -w)
    # The GPU differential, on Windows: the GPU part against Effekseer's
    # GPU particles through its Direct3D 11 renderer, built from the same
    # archive with its compiled shaders.
    if(TARGET maul-vfx-rhi AND WIN32)
        set(MVFX_EFFEKSEER_DX11 ${effekseer_SOURCE_DIR}/Dev/Cpp)
        file(GLOB MVFX_EFFEKSEER_RENDERER_SOURCES
            ${MVFX_EFFEKSEER_DX11}/EffekseerRendererCommon/EffekseerRendererCommon/*.cpp
            ${MVFX_EFFEKSEER_DX11}/EffekseerRendererDX11/EffekseerRendererDX11/*.cpp)
        list(APPEND MVFX_EFFEKSEER_RENDERER_SOURCES
            ${MVFX_EFFEKSEER_DX11}/EffekseerMaterialCompiler/DirectX11/EffekseerMaterialCompilerDX11.cpp
            ${MVFX_EFFEKSEER_DX11}/EffekseerMaterialCompiler/HLSLGenerator/ShaderGenerator.cpp
            ${MVFX_EFFEKSEER_DX11}/EffekseerMaterialCompiler/Common/ShaderGeneratorCommon.cpp)
        add_executable(gpu_differential tools/gpu_differential.cc tools/gpu_differential_maul.c
                                        tools/gpu_differential_effekseer.cc
                                        ${MVFX_EFFEKSEER_SOURCES} ${MVFX_EFFEKSEER_RENDERER_SOURCES})
        set_target_properties(gpu_differential PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
                                                          CXX_EXTENSIONS OFF)
        target_include_directories(gpu_differential PRIVATE ${PROJECT_SOURCE_DIR}/bench)
        target_include_directories(gpu_differential SYSTEM PRIVATE
            ${MVFX_EFFEKSEER_DIR} ${MVFX_EFFEKSEER_DX11}/EffekseerRendererCommon
            ${MVFX_EFFEKSEER_DX11}/EffekseerRendererDX11)
        target_compile_definitions(gpu_differential PRIVATE
            MVFX_EFFEKSEER_GPU_EFFECT="${effekseer_SOURCE_DIR}/Examples/Resources/GpuParticles_sprite_simple.efkefc")
        target_link_libraries(gpu_differential PRIVATE maul-vfx-rhi d3d11 dxgi d3dcompiler)
        maul_apply_flags(gpu_differential)
        set_source_files_properties(${MVFX_EFFEKSEER_RENDERER_SOURCES} PROPERTIES COMPILE_OPTIONS -w)
    endif()
endif()

if(MAUL_VFX_BUILD_SAMPLES)
    add_subdirectory(samples)
endif()

if(MAUL_VFX_BUILD_BENCH AND EXISTS ${PROJECT_SOURCE_DIR}/bench/bench_main.c)
    add_subdirectory(bench)
endif()

if(MAUL_VFX_INSTALL)
    include(cmake/Install.cmake)
endif()
