# The zero-dependency leaf of the module graph: assertion and fatal
# primitives, the 128-bit value, the byte vocabulary, platform detection,
# SHA-256 for fingerprints, the operating system's secure random source,
# files replaced whole, how authored text spells a number, and the
# exponential, logarithm and trigonometry the simulation computes with.
rawframe_module(NAME base SOURCES src/fatal.cpp src/usage.cpp src/secure_random.cpp src/sha256.cpp src/files.cpp src/file_lock.cpp src/mapped.cpp
    src/number_text.cpp src/elementary.cpp src/processor.cpp
    # sha256.cpp is optimized in every configuration, below.
    AS_IT_IS)
# Windows' secure random numbers.
if(WIN32)
    target_link_libraries(rawframe_base PUBLIC bcrypt)
endif()

# The fatal path ends the process, which is watched from a parent process;
# a WebAssembly module has neither, nor files.
set(rawframe_base_process_tests tests/fatal_test.cpp tests/files_test.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(rawframe_base_process_tests "")
endif()

rawframe_module_tests(NAME base SOURCES
    tests/bits128_test.cpp
    tests/elementary_test.cpp
    tests/half_test.cpp
    tests/number_text_test.cpp
    tests/processor_test.cpp
    tests/usage_test.cpp
    ${rawframe_base_process_tests}
    tests/secure_random_test.cpp
    tests/sha256_test.cpp
)

# The measurement rawframe/base/elementary.h's numbers come from: every sweep
# of tests/elementary_sweeps.h on a million inputs, too long for a test. Run
# it through tools/heavy.sh where the reference is long double (Linux).
if(TARGET rawframe_base_tests)
    add_executable(rawframe_elementary_ulps tests/elementary_ulps.cpp)
    rawframe_windows_program(rawframe_elementary_ulps)
    target_link_libraries(rawframe_elementary_ulps PRIVATE rawframe::base rawframe_policy)
    add_dependencies(rawframe_base_tests rawframe_elementary_ulps)
endif()

# SHA-256 is optimized in every configuration: the cook hashes its own
# executable and every source for its keys, and unoptimized hashing under
# the sanitizers took a recook past the runners_recooked test's window.
# Its known-answer tests hold it to the standard either way.
if(NOT MSVC)
    set_source_files_properties(src/sha256.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()
