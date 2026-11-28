# MsQuic with OpenSSL, vendored at the revisions recorded in
# third_party/README.md. This file is ours; third_party/msquic and
# third_party/openssl are upstream's own, pruned and otherwise unchanged.
#
# OpenSSL takes longer to build than the engine, and the result is the same
# for every build tree, so tools/build_quic.sh builds both once per machine
# into a cache directory named by the revisions, the build script, and the
# compiler. Configure builds it when it is missing; a lock keeps six presets
# configuring at once from building it six times.
#
# Defines msquic::msquic, a static library with OpenSSL inside it, whose
# include directories hold both libraries' headers.

set(RAWFRAME_MSQUIC_REVISION "a01333cf7c2659cce0ff03ef3f21e1ff15bb5b83")
set(RAWFRAME_OPENSSL_REVISION "453eaaa9e6bb1304730abacfbb73d51868cb6ab9")

# One compiler for the dependency whatever the preset uses: it is C behind a
# C interface, and its warnings are chosen for Clang. On Windows it is MSVC,
# the compiler both upstreams build with there (D237).
if(WIN32)
    find_program(RAWFRAME_QUIC_C_COMPILER NAMES cl REQUIRED)
    set(RAWFRAME_QUIC_CXX_COMPILER "${RAWFRAME_QUIC_C_COMPILER}")
    set(rawframe_quic_shell "${RAWFRAME_BASH}")
    set(rawframe_msquic_library "msquic.lib")
    set(rawframe_crypto_library "libcrypto.lib")
    set(rawframe_ssl_library "libssl.lib")
else()
    find_program(RAWFRAME_QUIC_C_COMPILER NAMES clang-20 clang cc REQUIRED)
    find_program(RAWFRAME_QUIC_CXX_COMPILER NAMES clang++-20 clang++ c++ REQUIRED)
    set(rawframe_quic_shell "")
    set(rawframe_msquic_library "libmsquic.a")
    set(rawframe_crypto_library "libcrypto.a")
    set(rawframe_ssl_library "libssl.a")
endif()

if(DEFINED ENV{RAWFRAME_DEPENDENCY_CACHE})
    set(rawframe_quic_cache "$ENV{RAWFRAME_DEPENDENCY_CACHE}")
elseif(DEFINED ENV{XDG_CACHE_HOME})
    set(rawframe_quic_cache "$ENV{XDG_CACHE_HOME}/rawframe")
elseif(WIN32)
    file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/rawframe" rawframe_quic_cache)
else()
    set(rawframe_quic_cache "$ENV{HOME}/.cache/rawframe")
endif()
# Android builds both with the build's own NDK, for its API level, as the
# NDK's toolchain file names them (D549).
set(rawframe_quic_android "")
if(ANDROID)
    set(rawframe_quic_android "${ANDROID_NDK}" "${ANDROID_PLATFORM_LEVEL}")
endif()
# The iOS simulator, at the toolchain's deployment target (D584).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(rawframe_quic_android ios-simulator "${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
file(SHA256 "${PROJECT_SOURCE_DIR}/tools/build_quic.sh" rawframe_quic_script_hash)
string(SHA256 rawframe_quic_key
    "${RAWFRAME_MSQUIC_REVISION} ${RAWFRAME_OPENSSL_REVISION} ${rawframe_quic_script_hash} ${RAWFRAME_QUIC_C_COMPILER} ${rawframe_quic_android}")
string(SUBSTRING "${rawframe_quic_key}" 0 16 rawframe_quic_key)
set(RAWFRAME_QUIC_PREFIX "${rawframe_quic_cache}/quic-${rawframe_quic_key}")

file(MAKE_DIRECTORY "${rawframe_quic_cache}")
file(LOCK "${RAWFRAME_QUIC_PREFIX}.lock" GUARD PROCESS TIMEOUT 1200)
if(NOT EXISTS "${RAWFRAME_QUIC_PREFIX}/complete")
    set(rawframe_quic_environment "")
    if(WIN32)
        # OpenSSL's Configure needs a Windows Perl with its core modules: Git's
        # perl lacks Locale::Maketext::Simple and fails deep in OpenSSL's log.
        # Find one before the long build starts, and say so when there is none.
        if(DEFINED ENV{RAWFRAME_PERL} AND NOT "$ENV{RAWFRAME_PERL}" STREQUAL "")
            set(rawframe_perl_default "$ENV{RAWFRAME_PERL}")
        else()
            find_program(rawframe_perl_default NAMES perl PATHS "C:/Strawberry/perl/bin" NO_DEFAULT_PATH)
            if(NOT rawframe_perl_default)
                find_program(rawframe_perl_default NAMES perl)
            endif()
        endif()
        set(RAWFRAME_PERL "${rawframe_perl_default}"
            CACHE FILEPATH "The Perl OpenSSL's Configure runs with on Windows")
        set(rawframe_perl_result 1)
        if(RAWFRAME_PERL)
            execute_process(COMMAND "${RAWFRAME_PERL}" -MLocale::Maketext::Simple -e 1
                            RESULT_VARIABLE rawframe_perl_result OUTPUT_QUIET ERROR_QUIET)
        endif()
        if(NOT rawframe_perl_result EQUAL 0)
            message(FATAL_ERROR
                "OpenSSL's Configure needs a Windows Perl with Locale::Maketext::Simple (Strawberry Perl has it; "
                "Git's perl does not). Found `${RAWFRAME_PERL}`. Set the environment variable RAWFRAME_PERL, or "
                "-DRAWFRAME_PERL=, to its perl.exe, for example C:/Strawberry/perl/bin/perl.exe.")
        endif()
        set(rawframe_quic_environment "${CMAKE_COMMAND}" -E env "RAWFRAME_PERL=${RAWFRAME_PERL}")
    endif()
    message(STATUS "Building MsQuic and OpenSSL into ${RAWFRAME_QUIC_PREFIX}")
    execute_process(
        COMMAND ${rawframe_quic_environment} ${rawframe_quic_shell} "${PROJECT_SOURCE_DIR}/tools/build_quic.sh"
                "${RAWFRAME_QUIC_PREFIX}"
                "${RAWFRAME_QUIC_C_COMPILER}" "${RAWFRAME_QUIC_CXX_COMPILER}" ${rawframe_quic_android}
        RESULT_VARIABLE rawframe_quic_result)
    if(NOT rawframe_quic_result EQUAL 0)
        message(FATAL_ERROR "tools/build_quic.sh failed")
    endif()
endif()
file(LOCK "${RAWFRAME_QUIC_PREFIX}.lock" RELEASE)

find_package(Threads REQUIRED)
add_library(msquic::msquic STATIC IMPORTED GLOBAL)
set_target_properties(msquic::msquic PROPERTIES
    IMPORTED_LOCATION "${RAWFRAME_QUIC_PREFIX}/lib/${rawframe_msquic_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/msquic/src/inc;${RAWFRAME_QUIC_PREFIX}/include"
    INTERFACE_LINK_LIBRARIES "Threads::Threads;${CMAKE_DL_LIBS}")
# On macOS MsQuic checks certificates through the system's trust store
# (D236).
if(APPLE)
    set_property(TARGET msquic::msquic APPEND PROPERTY INTERFACE_LINK_LIBRARIES
                 "-framework Security" "-framework CoreFoundation")
endif()
# On Windows, the system libraries its platform layer and OpenSSL call.
if(WIN32)
    set_property(TARGET msquic::msquic APPEND PROPERTY INTERFACE_LINK_LIBRARIES
                 ws2_32 iphlpapi ntdll ncrypt bcrypt crypt32 secur32 wbemuuid winmm advapi32 user32)
endif()

# OpenSSL's libcrypto alone, from the same build, for Ed25519 signatures
# (SPEC-0019: engine-side verification through OpenSSL's EVP one-shot
# interface). libmsquic.a carries the same objects, and a binary may link
# both: the linker takes each symbol once.
add_library(openssl::crypto STATIC IMPORTED GLOBAL)
set_target_properties(openssl::crypto PROPERTIES
    IMPORTED_LOCATION "${RAWFRAME_QUIC_PREFIX}/lib/${rawframe_crypto_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${RAWFRAME_QUIC_PREFIX}/include"
    INTERFACE_LINK_LIBRARIES "Threads::Threads;${CMAKE_DL_LIBS}")
if(WIN32)
    set_property(TARGET openssl::crypto APPEND PROPERTY INTERFACE_LINK_LIBRARIES ws2_32 crypt32 advapi32 user32)
endif()

# OpenSSL's libssl, from the same build, for the launcher's HTTPS client
# (D414) alone: no engine module or host links it (ADR-0074).
add_library(openssl::ssl STATIC IMPORTED GLOBAL)
set_target_properties(openssl::ssl PROPERTIES
    IMPORTED_LOCATION "${RAWFRAME_QUIC_PREFIX}/lib/${rawframe_ssl_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${RAWFRAME_QUIC_PREFIX}/include"
    INTERFACE_LINK_LIBRARIES "openssl::crypto")
