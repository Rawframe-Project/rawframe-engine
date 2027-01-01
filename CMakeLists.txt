cmake_minimum_required(VERSION 3.28)

project(rawframe VERSION 0.15.0 LANGUAGES C CXX) # x-release-please-version

# Strict C++23: no GNU extensions, and no C++20 module scanning (Rawframe uses
# headers, and scanning needs a clang-scan-deps that not every toolchain ships).
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(cmake/rawframe.cmake)
include(cmake/licenses.cmake)

# What this tree's programs are the version of, for who packs them beside others
# (tools/package_studio.sh).
file(WRITE "${PROJECT_BINARY_DIR}/version.txt" "${PROJECT_VERSION}\n")

option(RAWFRAME_BUILD_TESTS "Build the tests" ON)

enable_testing()

if(RAWFRAME_BUILD_TESTS)
    add_subdirectory(tests/harness)
endif()

# The web build (cmake/wasm32-wasi.cmake) is the modules tools/web_modules.txt
# lists, the third-party code they need, and the web client host, which is
# listed there too.
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    # A 1 MiB stack: wasm-ld's default of 64 KiB is overflowed by Maul3D's
    # queries, which need between 128 and 256 KiB. It lies first in memory,
    # so one that overflows leaves the memory and traps; lld puts the data
    # there of itself, and it would be written over with nothing said.
    # A link option, not CMAKE_EXE_LINKER_FLAGS_INIT, which seeds only a new
    # cache and so never reached a build directory configured before it.
    add_link_options("-Wl,-z,stack-size=1048576" "-Wl,--stack-first")
    file(STRINGS "${PROJECT_SOURCE_DIR}/tools/web_modules.txt" rawframe_web_lines REGEX "^[a-z]")
    string(JOIN " " rawframe_web_modules ${rawframe_web_lines})
    separate_arguments(rawframe_web_modules)
    # Third-party code a web module needs, built the same way.
    if("kest" IN_LIST rawframe_web_modules)
        add_subdirectory(third_party/kest)
    endif()
    if("physics2d" IN_LIST rawframe_web_modules)
        add_subdirectory(third_party/maul2d)
    endif()
    if("physics3d" IN_LIST rawframe_web_modules)
        add_subdirectory(third_party/maul3d)
    endif()
    if("navigation" IN_LIST rawframe_web_modules)
        include(third_party/maul_nav.cmake)
    endif()
    if("content" IN_LIST rawframe_web_modules)
        add_subdirectory(third_party/zstd)
    endif()
    if("audio" IN_LIST rawframe_web_modules)
        add_subdirectory(third_party/opus)
        include(third_party/maul_audio.cmake)
    endif()
    if("particles" IN_LIST rawframe_web_modules)
        include(third_party/maul_vfx.cmake)
    endif()
    if("signature" IN_LIST rawframe_web_modules)
        include(third_party/openssl_wasm.cmake)
    endif()
    # Maul UI before Maul Window: both bring Maul Unicode, and Maul UI's
    # needs its HarfBuzz functions (third_party/maul_ui.cmake).
    if("ui" IN_LIST rawframe_web_modules)
        include(third_party/maul_ui.cmake)
    endif()
    if("window" IN_LIST rawframe_web_modules)
        include(third_party/maul_window.cmake)
    endif()
    if("render" IN_LIST rawframe_web_modules)
        include(third_party/maul_rhi.cmake)
    endif()
    foreach(module IN LISTS rawframe_web_modules)
        if(module STREQUAL "web_client")
            add_subdirectory(hosts/web_client)
        else()
            add_subdirectory(modules/${module})
        endif()
    endforeach()
    rawframe_write_licenses()
    return()
endif()

# Every module is listed here and in tools/modules.txt. A module is never
# discovered from the directory tree. network_web and the web_client host
# are the web's alone, built above.
add_subdirectory(third_party/astcenc)
add_subdirectory(third_party/bc7enc)
add_subdirectory(third_party/cgltf)
add_subdirectory(third_party/etcpak)
add_subdirectory(third_party/meshoptimizer)
add_subdirectory(third_party/kest)
add_subdirectory(third_party/maul2d)
add_subdirectory(third_party/maul3d)
add_subdirectory(third_party/miniaudio)
add_subdirectory(third_party/openxr)
add_subdirectory(third_party/opus)
add_subdirectory(third_party/ots)
add_subdirectory(third_party/wuffs)
add_subdirectory(third_party/zstd)
# The parsers of outside input among them, sanitized as the modules are.
rawframe_sanitize_vendored(rawframe_cgltf rawframe_opus_vendor rawframe_ots rawframe_wuffs rawframe_zstd_common
                           rawframe_zstd_decompress)
include(third_party/quic.cmake)
# Maul UI before Maul Window: both bring Maul Unicode, and Maul UI's needs
# its HarfBuzz functions (third_party/maul_ui.cmake).
include(third_party/maul_ui.cmake)
include(third_party/maul_window.cmake)
include(third_party/maul_rhi.cmake)
include(third_party/maul_nav.cmake)
include(third_party/maul_audio.cmake)
include(third_party/maul_vfx.cmake)
add_subdirectory(modules/base)
add_subdirectory(modules/result)
add_subdirectory(modules/diagnostics)
add_subdirectory(modules/execution)
add_subdirectory(modules/composition)
add_subdirectory(modules/document)
add_subdirectory(modules/graph)
add_subdirectory(modules/material)
add_subdirectory(modules/signature)
add_subdirectory(modules/sound_analysis)
add_subdirectory(modules/content)
add_subdirectory(modules/assets)
add_subdirectory(modules/game_content)
add_subdirectory(modules/audio)
add_subdirectory(modules/audio_import)
add_subdirectory(modules/animation)
add_subdirectory(modules/animation_import)
add_subdirectory(modules/localization)
add_subdirectory(modules/mesh)
add_subdirectory(modules/texture)
add_subdirectory(modules/texture_import)
add_subdirectory(modules/font_import)
add_subdirectory(modules/mesh_import)
add_subdirectory(modules/blockout)
add_subdirectory(modules/terrain)
add_subdirectory(modules/tilemap)
add_subdirectory(modules/scatter)
add_subdirectory(modules/cover)
add_subdirectory(modules/stand)
add_subdirectory(modules/light_volume)
add_subdirectory(modules/spline)
add_subdirectory(modules/wind)
add_subdirectory(modules/sequence)
add_subdirectory(modules/vfx)
add_subdirectory(modules/cook)
add_subdirectory(modules/build)
add_subdirectory(modules/release)
add_subdirectory(modules/install)
add_subdirectory(modules/process)
add_subdirectory(modules/input)
add_subdirectory(modules/window)
add_subdirectory(modules/render)
add_subdirectory(modules/xr)
add_subdirectory(modules/input_window)
add_subdirectory(modules/schema)
add_subdirectory(modules/world)
add_subdirectory(modules/world_snapshot)
add_subdirectory(modules/world_save)
add_subdirectory(modules/kest)
add_subdirectory(modules/kest_library)
add_subdirectory(modules/scene)
add_subdirectory(modules/authoring)
add_subdirectory(modules/authoring_session)
add_subdirectory(modules/studio)
add_subdirectory(modules/world_runtime)
add_subdirectory(modules/network)
add_subdirectory(modules/network_loopback)
add_subdirectory(modules/network_quic)
add_subdirectory(modules/physics)
add_subdirectory(modules/physics2d)
add_subdirectory(modules/physics3d)
add_subdirectory(modules/navigation)
add_subdirectory(modules/world_animation)
add_subdirectory(modules/world_replication)
add_subdirectory(modules/world_tooling)
add_subdirectory(modules/world_kest)
add_subdirectory(modules/input_kest)
add_subdirectory(modules/world_audio)
add_subdirectory(modules/game_textures)
add_subdirectory(modules/view)
add_subdirectory(modules/ui)
add_subdirectory(modules/world_ui)
add_subdirectory(modules/particles)
add_subdirectory(modules/particles_gpu)
add_subdirectory(modules/cover_gpu)
add_subdirectory(modules/render_canvas)
add_subdirectory(modules/render_canvas_gpu)
add_subdirectory(modules/render_scene)
add_subdirectory(modules/render_scene_gpu)
add_subdirectory(modules/scene_bake)
add_subdirectory(modules/world_localization)
add_subdirectory(modules/host)
add_subdirectory(modules/window_host)

add_subdirectory(hosts/dedicated_server)
add_subdirectory(hosts/arena)
add_subdirectory(hosts/bake)
add_subdirectory(hosts/thumbnail)
add_subdirectory(hosts/bots)
add_subdirectory(hosts/client)
add_subdirectory(hosts/android_client)
add_subdirectory(hosts/ios_client)
add_subdirectory(hosts/import)
add_subdirectory(hosts/cook)
add_subdirectory(hosts/build)
add_subdirectory(hosts/export)
add_subdirectory(hosts/scene_tool)
add_subdirectory(hosts/author)
add_subdirectory(hosts/debug)
add_subdirectory(hosts/studio)
add_subdirectory(hosts/animation_tool)
# The launcher family: what fetches, installs,
# and updates games, outside every engine closure. Nothing in modules/ or
# hosts/ depends on it.
add_subdirectory(launcher/http)
add_subdirectory(launcher/install)
add_subdirectory(launcher/play)
rawframe_write_licenses()

# Scenarios: several modules and hosts together, the way a game uses them.
if(RAWFRAME_BUILD_TESTS)
    add_subdirectory(tests/scenarios)
endif()

# Every test, and every process it starts, carries its name in
# RAWFRAME_TEST_NAME, so tools/reap.py kills what a test left running only
# once that test has ended. RAWFRAME_STRICT_PARTS has what a test exports, and
# Studio, end where a part of the picture fails, as a player's does not
# (render/parts.h). Every test of a thread build also reads
# ThreadSanitizer's suppressions for the libraries built without it
# (tools/thread.tsan), and every test of an address build LeakSanitizer's for
# what other libraries leave (tools/libraries.lsan), before what it asks itself.
if(RAWFRAME_BUILD_TESTS)
    function(rawframe_mark_tests directory)
        get_property(tests DIRECTORY ${directory} PROPERTY TESTS)
        foreach(each IN LISTS tests)
            set_property(TEST ${each} DIRECTORY ${directory} APPEND PROPERTY ENVIRONMENT_MODIFICATION
                         "RAWFRAME_TEST_NAME=set:${each}" "RAWFRAME_STRICT_PARTS=set:1")
            if(RAWFRAME_SANITIZE STREQUAL "thread")
                set_property(TEST ${each} DIRECTORY ${directory} APPEND PROPERTY ENVIRONMENT_MODIFICATION
                             "TSAN_OPTIONS=set:suppressions=${PROJECT_SOURCE_DIR}/tools/thread.tsan")
            elseif(RAWFRAME_SANITIZE MATCHES "address")
                set_property(TEST ${each} DIRECTORY ${directory} APPEND PROPERTY ENVIRONMENT_MODIFICATION
                             "LSAN_OPTIONS=string_prepend:suppressions=${PROJECT_SOURCE_DIR}/tools/libraries.lsan:")
            endif()
        endforeach()
        get_property(below DIRECTORY ${directory} PROPERTY SUBDIRECTORIES)
        foreach(each IN LISTS below)
            rawframe_mark_tests(${each})
        endforeach()
    endfunction()
    rawframe_mark_tests(${PROJECT_SOURCE_DIR})
endif()
