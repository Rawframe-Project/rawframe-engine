# Build policy shared by every module: language, warnings, determinism,
# configurations, sanitizers, and the module helper.

# The three configurations. Each fixes the assertion level that
# rawframe/base/assert.h reads: full in debug and development, contract-only in
# shipping, where RAWFRAME_ASSERT is removed and RAWFRAME_CHECK stays.
set(RAWFRAME_CONFIGURATION "development" CACHE STRING "debug, development, or shipping")
set_property(CACHE RAWFRAME_CONFIGURATION PROPERTY STRINGS debug development shipping)
if(RAWFRAME_CONFIGURATION STREQUAL "shipping")
    set(RAWFRAME_ASSERTION_LEVEL 1)
    set(RAWFRAME_SHIPPING 1)
elseif(RAWFRAME_CONFIGURATION STREQUAL "debug" OR RAWFRAME_CONFIGURATION STREQUAL "development")
    set(RAWFRAME_ASSERTION_LEVEL 2)
    set(RAWFRAME_SHIPPING 0)
else()
    message(FATAL_ERROR "RAWFRAME_CONFIGURATION must be debug, development, or shipping, not '${RAWFRAME_CONFIGURATION}'")
endif()

# CMake gives an optimized build with debug information /Ob1 where the compiler
# takes MSVC's command line: only what is marked `inline` is inlined. GCC and
# Clang inline as in a release build there, so Windows does too. Kest's machine
# alone runs at less than half its speed without. Vendored code gets it as well,
# since every directory is added after this one place.
if(MSVC)
    foreach(language IN ITEMS C CXX)
        string(REPLACE "/Ob1" "/Ob2" CMAKE_${language}_FLAGS_RELWITHDEBINFO "${CMAKE_${language}_FLAGS_RELWITHDEBINFO}")
    endforeach()
endif()

# The C math library, a library of its own on POSIX and part of the C
# runtime on Windows.
if(WIN32)
    set(RAWFRAME_MATH_LIBRARY "")
else()
    set(RAWFRAME_MATH_LIBRARY m)
endif()

# What runs a test written as a shell script: the script itself where the
# system reads its first line, Git's bash on Windows.
if(WIN32)
    find_program(RAWFRAME_BASH NAMES bash REQUIRED)
    set(RAWFRAME_SHELL "${RAWFRAME_BASH}")
else()
    set(RAWFRAME_SHELL "")
endif()

set(RAWFRAME_SANITIZE "" CACHE STRING "Sanitizers: empty, `address` (with undefined behaviour), or `thread`")

# The allowed dependency table. One line per module: `name: dep dep ...`.
file(STRINGS "${PROJECT_SOURCE_DIR}/tools/modules.txt" rawframe_module_lines REGEX "^[a-z0-9_]+:")
foreach(line IN LISTS rawframe_module_lines)
    string(REGEX MATCH "^([a-z0-9_]+):(.*)$" _ "${line}")
    string(STRIP "${CMAKE_MATCH_2}" deps)
    separate_arguments(deps)
    set(RAWFRAME_ALLOWED_DEPS_${CMAKE_MATCH_1} "${deps}")
    set(RAWFRAME_KNOWN_MODULE_${CMAKE_MATCH_1} TRUE)
endforeach()

# Source locations, in diagnostics and in vendored code's own reports, name
# paths in the repository and never the folders of the machine that built it: a
# program is given to players. tools/build_paths.py looks for what is left.
if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    cmake_path(NATIVE_PATH PROJECT_SOURCE_DIR rawframe_native_root)
    add_compile_options("/clang:-fmacro-prefix-map=${PROJECT_SOURCE_DIR}/="
                        "/clang:-fmacro-prefix-map=${rawframe_native_root}\\=")
elseif(NOT MSVC)
    add_compile_options("-fmacro-prefix-map=${PROJECT_SOURCE_DIR}/=")
endif()
# CI keeps what it compiled between runs, and nearly all of an object is what a
# debugger reads of its variables and types. It sets RAWFRAME_LINE_TABLES and
# gets the files and lines of the code alone, which the sanitizers' reports
# name. Trees without debug information get none by it.
if(NOT MSVC AND "$ENV{RAWFRAME_LINE_TABLES}")
    add_compile_options("$<$<CONFIG:Debug,RelWithDebInfo>:-g1>")
endif()
if(MSVC)
    # A program names its symbols' file: by its name alone, beside it.
    add_link_options("/PDBALTPATH:%_PDB%")
endif()

add_library(rawframe_policy INTERFACE)
# What the address sanitizer tree compiles every module with, beside the
# warnings: the sanitizers, their optimization and the fuzz coverage.
set(RAWFRAME_SANITIZER_OPTIONS "")
target_compile_features(rawframe_policy INTERFACE cxx_std_23)
target_compile_definitions(rawframe_policy INTERFACE
    RAWFRAME_ASSERTIONS=${RAWFRAME_ASSERTION_LEVEL}
    # 1 in shipping, where development-only surfaces refuse to compile.
    RAWFRAME_SHIPPING=${RAWFRAME_SHIPPING}
    RAWFRAME_CONFIGURATION_NAME="${RAWFRAME_CONFIGURATION}")
# On Windows: windows.h without its min and max macros, which break
# std::min and std::max, and without the rarely used half of its headers; the
# standard C library's functions without MSVC's deprecation of them in favour
# of its own _s variants; and MSVC's library without its vectorized find,
# which asserts on 16-byte values such as Bits128 when Clang compiles it.
if(WIN32)
    target_compile_definitions(rawframe_policy INTERFACE
        NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _USE_STD_VECTOR_ALGORITHMS=0)
endif()

if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # clang-cl: MSVC's library and linker, Clang's warnings as on
    # Linux, and contraction turned off the way Clang spells it.
    target_compile_options(rawframe_policy INTERFACE
        /W4 /WX /Zc:__cplusplus /utf-8
        /GR-            # no RTTI
        /EHs-c-         # no exceptions
        -Wpedantic -Wshadow -Wno-missing-field-initializers
        # Precise floating point is its default; /fp:precise would be
        # overridden by the contraction option.
        /clang:-ffp-contract=off  # deterministic simulation
    )
    target_compile_definitions(rawframe_policy INTERFACE _HAS_EXCEPTIONS=0)
    # Clang's own runtime routines, such as 128-bit division, which MSVC's
    # libraries do not carry.
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" /clang:--rtlib=compiler-rt /clang:-print-libgcc-file-name
        OUTPUT_VARIABLE rawframe_clang_builtins OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT EXISTS "${rawframe_clang_builtins}")
        # Installers that keep the older layout, one directory per system.
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /clang:-print-resource-dir
                        OUTPUT_VARIABLE rawframe_clang_resources OUTPUT_STRIP_TRAILING_WHITESPACE)
        file(TO_CMAKE_PATH "${rawframe_clang_resources}" rawframe_clang_resources)
        set(rawframe_clang_builtins "${rawframe_clang_resources}/lib/windows/clang_rt.builtins-x86_64.lib")
    endif()
    if(NOT EXISTS "${rawframe_clang_builtins}")
        message(FATAL_ERROR "clang-cl names no builtins library ('${rawframe_clang_builtins}')")
    endif()
    target_link_libraries(rawframe_policy INTERFACE "${rawframe_clang_builtins}")
elseif(MSVC)
    target_compile_options(rawframe_policy INTERFACE
        /W4 /WX /permissive- /Zc:__cplusplus /utf-8
        /GR-            # no RTTI
        /EHs-c-         # no exceptions
        /fp:precise /fp:contract-  # no floating-point contraction: deterministic simulation
    )
    target_compile_definitions(rawframe_policy INTERFACE _HAS_EXCEPTIONS=0)
else()
    target_compile_options(rawframe_policy INTERFACE
        -Wall -Wextra -Wpedantic -Wshadow -Werror
        # Omitting a member that has a default from an initializer, designated or
        # not, is the intended idiom for records and settings.
        -Wno-missing-field-initializers
        -fno-exceptions -fno-rtti
        -ffp-contract=off  # no fused multiply-add behind our back: deterministic simulation
    )
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # GCC 14's optimizer warns of these inside the standard library (an
        # optional in a variant, a vector grown after reserve) where nothing
        # is wrong; -Wuninitialized, which is certain, stays, and Clang and
        # the sanitizers check the rest.
        target_compile_options(rawframe_policy INTERFACE -Wno-maybe-uninitialized -Wno-free-nonheap-object)
    endif()
    if(RAWFRAME_SANITIZE STREQUAL "address")
        set(RAWFRAME_SANITIZER_OPTIONS -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
        # The debug configuration and its assertions, optimized as far as
        # AddressSanitizer itself advises (-O1): unoptimized, the tree's
        # tests took forty times their development time, the check's long
        # pole.
        list(APPEND RAWFRAME_SANITIZER_OPTIONS -O1)
        # Coverage for the fuzz targets' guidance inside every module they
        # reach, not only their own files.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            list(APPEND RAWFRAME_SANITIZER_OPTIONS -fsanitize=fuzzer-no-link)
        endif()
        target_compile_options(rawframe_policy INTERFACE ${RAWFRAME_SANITIZER_OPTIONS})
        target_link_options(rawframe_policy INTERFACE -fsanitize=address,undefined)
    elseif(RAWFRAME_SANITIZE STREQUAL "thread")
        target_compile_options(rawframe_policy INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
        target_link_options(rawframe_policy INTERFACE -fsanitize=thread)
    elseif(RAWFRAME_SANITIZE)
        # Any false value (empty, OFF) means no sanitizer.
        message(FATAL_ERROR "RAWFRAME_SANITIZE must be empty, address, or thread")
    endif()
endif()

# Gives a target options spelled as GCC and Clang spell them, the way its
# compiler reads them: as they are, or through /clang: under clang-cl, whose
# own -Wall means every warning. MSVC's own compiler reads neither
# and gets none.
#
#   rawframe_gnu_options(target PRIVATE -ffp-contract=off -Wall)
if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    set(RAWFRAME_GNU_OPTIONS FALSE)
else()
    set(RAWFRAME_GNU_OPTIONS TRUE)
endif()
function(rawframe_gnu_options target scope)
    if(NOT RAWFRAME_GNU_OPTIONS)
        return()
    endif()
    if(MSVC)
        list(TRANSFORM ARGN PREPEND "/clang:")
    endif()
    target_compile_options(${target} ${scope} ${ARGN})
endfunction()

# The standard library's headers, parsed once in place of once for each source,
# which is a third of the work of building the modules. The parsed file lies
# outside the tree and is named by what goes into it, so every tree of a machine
# that compiles alike reads the same one, and ccache gives one tree what another
# compiled. Clang alone: GCC's trees read each source as it is, and fail where
# one does not include what it uses.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    set(rawframe_precompile_default ON)
else()
    set(rawframe_precompile_default OFF)
endif()
option(RAWFRAME_PRECOMPILE "Read the standard library's headers from a file parsed once" ${rawframe_precompile_default})
set(RAWFRAME_PRECOMPILED "")
if(RAWFRAME_PRECOMPILE)
    # ccache keeps nothing that reads a parsed file unless told that the macros
    # of one may go unlooked at: they are in the files its name is made from.
    if(CMAKE_CXX_COMPILER_LAUNCHER STREQUAL "ccache")
        set(CMAKE_CXX_COMPILER_LAUNCHER ccache sloppiness=pch_defines,time_macros)
    endif()
    # What the parsed file must agree on with each source that reads it.
    string(TOUPPER "${CMAKE_BUILD_TYPE}" rawframe_config)
    separate_arguments(rawframe_precompile_flags UNIX_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${rawframe_config}}")
    get_target_property(rawframe_policy_flags rawframe_policy INTERFACE_COMPILE_OPTIONS)
    list(APPEND rawframe_precompile_flags -std=c++23 ${rawframe_policy_flags})
    if("$ENV{RAWFRAME_LINE_TABLES}" AND rawframe_config MATCHES "^(DEBUG|RELWITHDEBINFO)$")
        list(APPEND rawframe_precompile_flags -g1)
    endif()
    # Each file it is made of, to the byte. Clang does not look whether a system
    # header is still the one it parsed, so a tree configures itself again where
    # one has changed, and then reads another parsed file.
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" ${rawframe_precompile_flags} -M -x c++-header
                "${PROJECT_SOURCE_DIR}/cmake/precompiled.h"
        OUTPUT_VARIABLE rawframe_precompile_read COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX REPLACE "^[^:]*:" "" rawframe_precompile_read "${rawframe_precompile_read}")
    string(REPLACE "\\\n" " " rawframe_precompile_read "${rawframe_precompile_read}")
    separate_arguments(rawframe_precompile_read UNIX_COMMAND "${rawframe_precompile_read}")
    # Their folders too, and the two above each: a package gives a header the
    # time it was packed, which is often before the last configure, but the
    # folder it is put in the time it is put there. A newer library beside the
    # one that was read shows two above.
    set(rawframe_precompile_text "")
    set(rawframe_precompile_folders "")
    foreach(each IN LISTS rawframe_precompile_read)
        file(SHA256 "${each}" digest)
        cmake_path(NORMAL_PATH each OUTPUT_VARIABLE folder)
        cmake_path(IS_PREFIX PROJECT_SOURCE_DIR "${folder}" ours)
        if(NOT ours)
            foreach(above RANGE 2)
                cmake_path(GET folder PARENT_PATH folder)
                # The root says nothing of a header, and Ninja 1.11 takes it
                # for a file that is never there, and configures for ever.
                cmake_path(HAS_RELATIVE_PART folder below)
                if(NOT below)
                    break()
                endif()
                list(APPEND rawframe_precompile_folders "${folder}")
            endforeach()
        endif()
        # Ours lies in another folder in each tree, and is copied beside it.
        string(REPLACE "${PROJECT_SOURCE_DIR}/" "" each "${each}")
        string(APPEND rawframe_precompile_text "${each} ${digest}\n")
    endforeach()
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" --version OUTPUT_VARIABLE rawframe_precompile_compiler)
    list(REMOVE_DUPLICATES rawframe_precompile_folders)
    set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 ${rawframe_precompile_read} ${rawframe_precompile_folders})
    string(SHA256 rawframe_precompile_key
           "${rawframe_precompile_compiler}${rawframe_precompile_flags}${rawframe_precompile_text}")
    string(SUBSTRING "${rawframe_precompile_key}" 0 16 rawframe_precompile_key)
    # Beside what third_party/quic.cmake keeps for every tree.
    if(DEFINED ENV{RAWFRAME_DEPENDENCY_CACHE})
        set(rawframe_precompile_directory "$ENV{RAWFRAME_DEPENDENCY_CACHE}")
    elseif(DEFINED ENV{XDG_CACHE_HOME})
        set(rawframe_precompile_directory "$ENV{XDG_CACHE_HOME}/rawframe")
    else()
        set(rawframe_precompile_directory "$ENV{HOME}/.cache/rawframe")
    endif()
    string(APPEND rawframe_precompile_directory "/precompiled/${rawframe_precompile_key}")
    set(RAWFRAME_PRECOMPILED "${rawframe_precompile_directory}/standard.pch")
    if(NOT EXISTS "${RAWFRAME_PRECOMPILED}")
        message(STATUS "Parsing the standard library's headers into ${RAWFRAME_PRECOMPILED}")
        file(MAKE_DIRECTORY "${rawframe_precompile_directory}")
        file(COPY_FILE "${PROJECT_SOURCE_DIR}/cmake/precompiled.h" "${rawframe_precompile_directory}/standard.h"
             ONLY_IF_DIFFERENT)
        # Written beside its place and moved there, for another tree may be
        # configured at the same time. Its own time stays out of it, so that it
        # is the same file wherever it is made.
        string(RANDOM LENGTH 8 rawframe_precompile_beside)
        execute_process(
            COMMAND "${CMAKE_CXX_COMPILER}" ${rawframe_precompile_flags} -Xclang -fno-pch-timestamp
                    -fpch-instantiate-templates -x c++-header standard.h -o "standard.${rawframe_precompile_beside}"
            WORKING_DIRECTORY "${rawframe_precompile_directory}" COMMAND_ERROR_IS_FATAL ANY)
        file(RENAME "${rawframe_precompile_directory}/standard.${rawframe_precompile_beside}" "${RAWFRAME_PRECOMPILED}")
    endif()
    # Whoever empties the folder has it made again by the next build.
    set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RAWFRAME_PRECOMPILED}")
endif()
function(rawframe_precompile target)
    if(RAWFRAME_PRECOMPILED)
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-Xclang -include-pch -Xclang ${RAWFRAME_PRECOMPILED}>")
    endif()
endfunction()

# Declares one module. Checks its dependencies against tools/modules.txt so a
# boundary cannot be crossed by editing a CMakeLists.txt alone.
#
# AS_IT_IS where a source has options of its own that the parsed standard
# library (rawframe_precompile) does not agree with.
#
#   rawframe_module(NAME base SOURCES src/a.cpp DEPS other)
function(rawframe_module)
    cmake_parse_arguments(arg "AS_IT_IS" "NAME" "SOURCES;DEPS" ${ARGN})
    if(NOT RAWFRAME_KNOWN_MODULE_${arg_NAME})
        message(FATAL_ERROR "module '${arg_NAME}' is not listed in tools/modules.txt")
    endif()
    foreach(dep IN LISTS arg_DEPS)
        if(NOT dep IN_LIST RAWFRAME_ALLOWED_DEPS_${arg_NAME})
            message(FATAL_ERROR "module '${arg_NAME}' may not depend on '${dep}' (tools/modules.txt)")
        endif()
    endforeach()

    set(target rawframe_${arg_NAME})
    add_library(${target} STATIC ${arg_SOURCES})
    add_library(rawframe::${arg_NAME} ALIAS ${target})
    target_include_directories(${target} PUBLIC include)
    target_link_libraries(${target} PUBLIC rawframe_policy)
    foreach(dep IN LISTS arg_DEPS)
        target_link_libraries(${target} PUBLIC rawframe::${dep})
    endforeach()
    if(NOT arg_AS_IT_IS)
        rawframe_precompile(${target})
    endif()
endfunction()

# Gives a Windows program UTF-8 as its code page: its arguments, its
# environment, and every narrow path it opens are UTF-8, as they are on every
# other system and as process::Child already reads them, so a game kept under
# a folder named in Turkish or Japanese is found. Windows 10 1903 and later;
# an older Windows keeps the system's code page.
#
#   rawframe_windows_program(rawframe_host_cook_tool)
function(rawframe_windows_program target)
    if(WIN32)
        target_sources(${target} PRIVATE ${PROJECT_SOURCE_DIR}/cmake/windows/utf8.manifest)
    endif()
endfunction()

# Declares a host: a process entry under hosts/<name>, checked against
# tools/modules.txt like a module. Nothing may depend on a host. LIBRARY makes
# it a shared library a platform loads and starts (Android's activity)
# in place of an executable.
#
#   rawframe_host(NAME dedicated_server OUTPUT rawframe-server SOURCES src/main.cpp DEPS host)
function(rawframe_host)
    cmake_parse_arguments(arg "LIBRARY" "NAME;OUTPUT" "SOURCES;DEPS" ${ARGN})
    if(NOT RAWFRAME_KNOWN_MODULE_${arg_NAME})
        message(FATAL_ERROR "host '${arg_NAME}' is not listed in tools/modules.txt")
    endif()
    foreach(dep IN LISTS arg_DEPS)
        if(NOT dep IN_LIST RAWFRAME_ALLOWED_DEPS_${arg_NAME})
            message(FATAL_ERROR "host '${arg_NAME}' may not depend on '${dep}' (tools/modules.txt)")
        endif()
    endforeach()
    set(target rawframe_host_${arg_NAME})
    if(arg_LIBRARY)
        add_library(${target} SHARED ${arg_SOURCES})
    else()
        add_executable(${target} ${arg_SOURCES})
        rawframe_windows_program(${target})
    endif()
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${arg_OUTPUT})
    target_link_libraries(${target} PRIVATE rawframe_policy)
    foreach(dep IN LISTS arg_DEPS)
        target_link_libraries(${target} PRIVATE rawframe::${dep})
    endforeach()
    rawframe_precompile(${target})
    set_property(GLOBAL APPEND PROPERTY RAWFRAME_PROGRAMS ${target})
endfunction()

# Declares a module's test executable and registers it with CTest.
#
# With PARTS its cases are dealt to so many tests, NAME, NAME_2 and on: they run
# beside each other, and on two machines where a tier shares its tests between
# two. For a program that alone takes longer than all others together.
#
#   rawframe_module_tests(NAME base SOURCES tests/a_test.cpp)
function(rawframe_module_tests)
    cmake_parse_arguments(arg "" "NAME;PARTS" "SOURCES" ${ARGN})
    if(NOT RAWFRAME_BUILD_TESTS)
        return()
    endif()
    set(target rawframe_${arg_NAME}_tests)
    add_executable(${target} ${arg_SOURCES})
    rawframe_windows_program(${target})
    target_link_libraries(${target} PRIVATE rawframe::${arg_NAME} rawframe::test)
    rawframe_precompile(${target})
    set(tests ${arg_NAME})
    if(arg_PARTS)
        add_test(NAME ${arg_NAME} COMMAND ${target} --part 1/${arg_PARTS})
        foreach(part RANGE 2 ${arg_PARTS})
            add_test(NAME ${arg_NAME}_${part} COMMAND ${target} --part ${part}/${arg_PARTS})
            list(APPEND tests ${arg_NAME}_${part})
        endforeach()
    else()
        add_test(NAME ${arg_NAME} COMMAND ${target})
    endif()
    # A thread build's suppressions are every test's (tools/thread.tsan,
    # the root CMakeLists.txt).
    if(RAWFRAME_SANITIZE MATCHES "address")
        # Other libraries' leaks: ALSA's configuration, an OpenXR
        # runtime's bindings.
        set_tests_properties(${tests} PROPERTIES ENVIRONMENT
                             "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tools/libraries.lsan")
    endif()
    # On the web, Maul RHI's page side for Node's run of a test that holds
    # the device (tools/wasi_run.mjs).
    if(TARGET maul-rhi)
        get_target_property(rawframe_rhi_glue maul-rhi MAUL_RHI_WEB_GLUE)
        if(rawframe_rhi_glue)
            set_tests_properties(${tests} PROPERTIES ENVIRONMENT "RAWFRAME_MAUL_RHI_GLUE=${rawframe_rhi_glue}")
        endif()
    endif()
endfunction()

# Where a test reads the engine's files and finds the programs it starts: the
# source and build trees, or, for a tree whose tests run on another machine,
# where tools/android_tests.sh puts them there.
set(RAWFRAME_TEST_FILES "${PROJECT_SOURCE_DIR}" CACHE PATH "The source tree's files, as a test reads them")
set(RAWFRAME_TEST_PROGRAMS "" CACHE PATH "The directory of the programs a test starts; empty for the build tree")

# Names the path a test starts TARGET's program at.
#
#   rawframe_test_program(child rawframe_process_child)
function(rawframe_test_program out target)
    if(RAWFRAME_TEST_PROGRAMS)
        set(${out} "${RAWFRAME_TEST_PROGRAMS}/$<TARGET_FILE_NAME:${target}>" PARENT_SCOPE)
    else()
        set(${out} "$<TARGET_FILE:${target}>" PARENT_SCOPE)
    endif()
endfunction()

# Compiles vendored targets that parse outside input with the sanitizers
# and fuzz coverage the modules have in the address sanitizer tree, and
# none of the modules' warnings: the tests and fuzz targets that feed them
# hostile bytes see their faults and search inside them too. Nothing
# elsewhere.
#
#   rawframe_sanitize_vendored(rawframe_cgltf)
#
# Two checks stay off for them. UndefinedBehaviorSanitizer's vptr check
# needs every class's type information. The modules build without RTTI
# (which turns the check off for them), so a class a module derives from a
# vendored base and hands to it carries none, and the check reports every
# call through it as on an object of the wrong type. Its function check
# (Clang's alone, so only where the compiler takes it) reports a call
# through a pointer of another function type, which Wuffs's interfaces
# make by design: each decoder's methods are called through one table of
# generic pointers.
include(CheckCCompilerFlag)
check_c_compiler_flag(-fno-sanitize=function RAWFRAME_HAS_SANITIZE_FUNCTION)
function(rawframe_sanitize_vendored)
    foreach(target IN LISTS ARGN)
        target_compile_options(${target} PRIVATE ${RAWFRAME_SANITIZER_OPTIONS})
        if(RAWFRAME_SANITIZER_OPTIONS)
            target_compile_options(${target} PRIVATE -fno-sanitize=vptr)
            if(RAWFRAME_HAS_SANITIZE_FUNCTION)
                target_compile_options(${target} PRIVATE -fno-sanitize=function)
            endif()
        endif()
    endforeach()
endfunction()

# Declares a coverage-guided fuzz target for one module's hostile input:
# libFuzzer's, built in the address sanitizer tree with Clang, the
# one tree where the fuzzer and the sanitizers it needs both are. The check
# runs it for a fixed number of inputs from a fixed seed, so a run is the
# same run each time; a longer search runs nightly.
#
#   rawframe_module_fuzz(NAME network TARGET wire SOURCES tests/fuzz_wire.cpp)
#
# RUNS (the check's inputs) and MAX_LEN (the longest input) default to
# RAWFRAME_FUZZ_RUNS and 4096; a slow target runs fewer. SEEDS names
# directories of valid inputs the search starts from, so it begins past the
# document syntax a blind search spends its runs on; libFuzzer reads them
# and never writes to them.
function(rawframe_module_fuzz)
    cmake_parse_arguments(arg "" "NAME;TARGET;RUNS;MAX_LEN" "SOURCES;SEEDS" ${ARGN})
    if(NOT arg_RUNS)
        set(arg_RUNS ${RAWFRAME_FUZZ_RUNS})
    endif()
    if(NOT arg_MAX_LEN)
        set(arg_MAX_LEN 4096)
    endif()
    if(NOT RAWFRAME_BUILD_TESTS OR NOT RAWFRAME_SANITIZE STREQUAL "address" OR MSVC
       OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        return()
    endif()
    set(target rawframe_${arg_NAME}_fuzz_${arg_TARGET})
    add_executable(${target} ${arg_SOURCES})
    target_link_libraries(${target} PRIVATE rawframe::${arg_NAME})
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer)
    set_property(GLOBAL APPEND PROPERTY RAWFRAME_FUZZ_TARGETS ${target})
    set(seeds "")
    foreach(directory IN LISTS arg_SEEDS)
        file(GLOB found LIST_DIRECTORIES false CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${directory}/*")
        list(SORT found)
        list(APPEND seeds ${found})
    endforeach()
    set(seed_inputs "")
    if(seeds)
        list(JOIN seeds "," joined)
        set(seed_inputs "-seed_inputs=${joined}")
    endif()
    add_test(NAME ${arg_NAME}_fuzz_${arg_TARGET}
             COMMAND ${target} -seed=1 -runs=${arg_RUNS} -max_len=${arg_MAX_LEN} ${seed_inputs})
endfunction()
set(RAWFRAME_FUZZ_RUNS 50000 CACHE STRING "Inputs each fuzz target tries in the check")

# Embeds a module's shader containers: of each NAME, the container
# tools/gen_shaders.py wrote for the build's driver,
# src/generated/NAME<RAWFRAME_SHADER_SUFFIX>.mrsc, becomes the array
# k<Name>Container in generated/NAME_container.h under the module's build
# directory, written again only when the container changes.
#
#   rawframe_shader_containers(TARGET rawframe_render NAMES display)
# A file's bytes in the program: `HEADER`, under the target's
# generated directory, holds `SYMBOL`, an array of them, remade when the
# file changes.
#
#   rawframe_embedded_file(TARGET <target> FILE <file> HEADER <header.h> SYMBOL <kName>)
function(rawframe_embedded_file)
    cmake_parse_arguments(arg "" "TARGET;FILE;HEADER;SYMBOL" "" ${ARGN})
    set(made "${CMAKE_CURRENT_BINARY_DIR}/generated/${arg_HEADER}")
    add_custom_command(
        OUTPUT "${made}"
        COMMAND "${CMAKE_COMMAND}" "-DFILE=${arg_FILE}" "-DOUTPUT=${made}" "-DSYMBOL=${arg_SYMBOL}"
            -P "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
        DEPENDS "${arg_FILE}" "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
        COMMENT "Embedding ${arg_HEADER}"
        VERBATIM)
    target_sources(${arg_TARGET} PRIVATE "${made}")
    target_include_directories(${arg_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endfunction()

function(rawframe_shader_containers)
    cmake_parse_arguments(arg "" "TARGET" "NAMES" ${ARGN})
    foreach(name IN LISTS arg_NAMES)
        string(SUBSTRING "${name}" 0 1 first)
        string(TOUPPER "${first}" first)
        string(SUBSTRING "${name}" 1 -1 rest)
        set(container "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/${name}${RAWFRAME_SHADER_SUFFIX}.mrsc")
        if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
            # Whoever opens a page downloads what is in it, so the SPIR-V that
            # no browser reads stays out.
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
            set(whole "${container}")
            set(container "${CMAKE_CURRENT_BINARY_DIR}/generated/${name}.mrsc")
            add_custom_command(
                OUTPUT "${container}"
                COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/tools/web_container.py" "${whole}" "${container}"
                DEPENDS "${whole}" "${PROJECT_SOURCE_DIR}/tools/web_container.py"
                COMMENT "Shortening ${name}.mrsc for a page"
                VERBATIM)
        endif()
        rawframe_embedded_file(TARGET ${arg_TARGET} FILE "${container}"
                               HEADER "${name}_container.h" SYMBOL "k${first}${rest}Container")
    endforeach()
endfunction()

# Gives the cook a digest for each of its importers, of all that decides what
# it makes of a source (cmake/importer_digests.cmake says what), in the header
# generated/importer_digests.h of the target's own build directory.
#
# They are worked out before anything they are of is compiled.
#
#   rawframe_importer_digests(TARGET rawframe_cook)
function(rawframe_importer_digests)
    cmake_parse_arguments(arg "" "TARGET" "" ${ARGN})
    set(graph "${CMAKE_CURRENT_BINARY_DIR}/importer_graph.txt")
    set(made "${CMAKE_CURRENT_BINARY_DIR}/generated/importer_digests.h")
    set(digest "${CMAKE_COMMAND}" "-DROOT=${PROJECT_SOURCE_DIR}" "-DBUILD=${PROJECT_BINARY_DIR}" "-DGRAPH=${graph}")
    set(script "${PROJECT_SOURCE_DIR}/cmake/importer_digests.cmake")
    add_custom_command(
        OUTPUT "${made}"
        COMMAND ${digest} "-DOUTPUT=${made}" "-DDEPFILE=${made}.d" -P "${script}"
        DEPENDS "${graph}" "${graph}.C" "${graph}.CXX" "${script}"
        DEPFILE "${made}.d"
        COMMENT "Digesting what each importer is made of"
        VERBATIM)
    add_custom_target(${arg_TARGET}_importer_digests DEPENDS "${made}")
    target_sources(${arg_TARGET} PRIVATE "${made}")
    target_include_directories(${arg_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    # Once every target it links is declared.
    cmake_language(EVAL CODE
        "cmake_language(DEFER DIRECTORY [[${PROJECT_SOURCE_DIR}]] CALL rawframe_write_importer_graph [[${arg_TARGET}]] [[${graph}]])")
    set_property(GLOBAL PROPERTY RAWFRAME_IMPORTER_CHECK ${digest} "-DAGAINST=${made}" -P "${script}")
endfunction()

# Works the importers' digests out once more before a program that cooks is
# linked, and stops the build where they are others: a source saved while the
# build ran, so the program would hold other code than its digests say, and
# hand what that cooks to every tree that shares its cache.
#
#   rawframe_checks_importer_digests(TARGET rawframe_host_cook_tool)
function(rawframe_checks_importer_digests)
    cmake_parse_arguments(arg "" "TARGET" "" ${ARGN})
    get_property(check GLOBAL PROPERTY RAWFRAME_IMPORTER_CHECK)
    add_custom_command(TARGET ${arg_TARGET} PRE_LINK COMMAND ${check} VERBATIM)
endfunction()

# The targets `target` links, theirs too: the folders each has its files in
# and what it links, a line each, and what the build made of its lists: the
# sources it compiles, and what single ones are compiled with. So the digests
# hold all that was read while configuring, and not only the files it was read
# from, which may have changed since. Into `graph`; and beside it, for each
# language, what each target is compiled with.
function(rawframe_write_importer_graph target graph)
    set(told "build ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}\n")
    string(APPEND told "build ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR} ${CMAKE_CXX_COMPILER_TARGET}\n")
    string(APPEND told "build $<CONFIG> ${CMAKE_CXX_FLAGS} | ${CMAKE_C_FLAGS}")
    foreach(each IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        string(APPEND told " $<$<CONFIG:${each}>:${CMAKE_CXX_FLAGS_${each}} | ${CMAKE_C_FLAGS_${each}}>")
    endforeach()
    string(APPEND told "\n")
    # Built elsewhere: what starts threads, and what signs and verifies.
    # Neither has a say in what an importer writes.
    set(decides_nothing "Threads::Threads" "openssl::crypto")
    set(options "")
    set(todo "${target}")
    set(seen "")
    while(todo)
        list(POP_FRONT todo each)
        get_target_property(aliased "${each}" ALIASED_TARGET)
        if(aliased)
            set(each "${aliased}")
        endif()
        get_target_property(imported "${each}" IMPORTED)
        if(each IN_LIST seen OR imported)
            continue()
        endif()
        list(APPEND seen "${each}")
        get_target_property(type "${each}" TYPE)
        set(links "")
        set(folders "")
        set(compiled "")
        get_target_property(directory "${each}" SOURCE_DIR)
        set(places "${directory}/.")
        foreach(property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES SOURCES INTERFACE_INCLUDE_DIRECTORIES)
            get_target_property(value "${each}" ${property})
            if(NOT value)
                continue()
            endif()
            foreach(item IN LISTS value)
                # What an expression such as $<LINK_ONLY:...> holds.
                while(item MATCHES "^\\$<[A-Z_]+:(.*)>$")
                    set(item "${CMAKE_MATCH_1}")
                endwhile()
                if(property MATCHES "LINK_LIBRARIES")
                    if(TARGET "${item}")
                        get_target_property(aliased "${item}" ALIASED_TARGET)
                        if(aliased)
                            set(item "${aliased}")
                        endif()
                        get_target_property(imported "${item}" IMPORTED)
                        if(NOT imported)
                            list(APPEND links "${item}")
                        elseif(NOT item IN_LIST decides_nothing)
                            message(FATAL_ERROR "rawframe_importer_digests: ${each} links ${item}, "
                                                "which no digest of an importer would tell of")
                        endif()
                    endif()
                else()
                    cmake_path(ABSOLUTE_PATH item BASE_DIRECTORY "${directory}" NORMALIZE)
                    list(APPEND places "${item}")
                    if(property STREQUAL "SOURCES")
                        string(APPEND compiled " ${item}")
                        foreach(asked IN ITEMS COMPILE_OPTIONS COMPILE_FLAGS COMPILE_DEFINITIONS LANGUAGE)
                            get_source_file_property(alone "${item}" DIRECTORY "${directory}" ${asked})
                            if(alone)
                                string(APPEND compiled " (${alone})")
                            endif()
                        endforeach()
                    endif()
                endif()
            endforeach()
        endforeach()
        # The module or the library a file lies in: two names deep. What the
        # build generates is made from files there.
        foreach(place IN LISTS places)
            cmake_path(RELATIVE_PATH place BASE_DIRECTORY "${PROJECT_SOURCE_DIR}")
            if(place MATCHES "^((modules|third_party)/[^/]+)(/|$)" AND IS_DIRECTORY "${PROJECT_SOURCE_DIR}/${CMAKE_MATCH_1}")
                list(APPEND folders "${CMAKE_MATCH_1}")
            endif()
        endforeach()
        list(REMOVE_DUPLICATES folders)
        list(REMOVE_DUPLICATES links)
        if(NOT folders AND NOT each STREQUAL "rawframe_policy")
            message(FATAL_ERROR "rawframe_importer_digests: ${each} has its files outside modules/ and third_party/")
        endif()
        # Compiled only once the digests of its files are taken.
        if(NOT type STREQUAL "INTERFACE_LIBRARY" AND NOT each STREQUAL "${target}")
            add_dependencies(${each} ${target}_importer_digests)
        endif()
        list(APPEND todo ${links})
        list(JOIN folders "," folders)
        list(JOIN links "," links)
        string(REPLACE ";" "," compiled "${compiled}")
        string(APPEND told "target ${each} ${folders} ${links}\nsources ${each}${compiled}\n")
        if(NOT type STREQUAL "INTERFACE_LIBRARY" AND NOT type STREQUAL "UTILITY")
            # Where the parsed standard library lies says nothing of what is
            # made with it, and is another folder on each machine.
            string(APPEND options "options ${each} $<JOIN:$<FILTER:$<TARGET_PROPERTY:${each},COMPILE_OPTIONS>,EXCLUDE,-include-pch>, > "
                                  "$<JOIN:$<TARGET_PROPERTY:${each},COMPILE_DEFINITIONS>, >\n")
        endif()
    endwhile()
    file(GENERATE OUTPUT "${graph}" CONTENT "${told}")
    file(GENERATE OUTPUT "${graph}.$<COMPILE_LANGUAGE>" CONTENT "${options}")
endfunction()
