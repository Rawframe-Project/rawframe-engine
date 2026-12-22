// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The base of the Maul VFX API: the library version, the export and
// attribute macros, and the result codes every fallible function
// returns.

#ifndef MAUL_VFX_BASE_H
#define MAUL_VFX_BASE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The library version. CMake reads it from here, and release-please
// moves it between the markers.
// x-release-please-start-major
#define MVFX_VERSION_MAJOR 0
// x-release-please-end
// x-release-please-start-minor
#define MVFX_VERSION_MINOR 17
// x-release-please-end
// x-release-please-start-patch
#define MVFX_VERSION_PATCH 0
// x-release-please-end

// The binary interface the headers describe, which the root def carries: the
// whole version before 1.0, where any release may break it, and the major and
// minor version from 1.0 on. The top bit is always set, so a zeroed value, or a
// small one written by hand, never matches.
#define MVFX_ABI_VERSION                                                                           \
    (UINT32_C(0x80000000) | ((uint32_t)MVFX_VERSION_MAJOR << 16) |                                 \
     (MVFX_VERSION_MAJOR == 0                                                                      \
          ? (((uint32_t)MVFX_VERSION_MINOR << 8) | (uint32_t)MVFX_VERSION_PATCH)                   \
          : (uint32_t)MVFX_VERSION_MINOR))
#if MVFX_VERSION_MAJOR > 0x7FFF || MVFX_VERSION_MINOR > 0xFFFF
#error "MVFX_VERSION_MAJOR or MVFX_VERSION_MINOR does not fit MVFX_ABI_VERSION"
#endif
#if MVFX_VERSION_MAJOR == 0 && (MVFX_VERSION_MINOR > 0xFF || MVFX_VERSION_PATCH > 0xFF)
#error "before 1.0, MVFX_VERSION_MINOR and MVFX_VERSION_PATCH must fit 8 bits each"
#endif

// MVFX_API marks the public functions: dllexport or dllimport in a
// shared Windows build (maul_vfx_EXPORTS is defined while building
// the library), default visibility in a shared build elsewhere.
#if defined(MAUL_VFX_SHARED) && defined(_WIN32)
#if defined(maul_vfx_EXPORTS)
#define MVFX_API __declspec(dllexport) extern
#else
#define MVFX_API __declspec(dllimport) extern
#endif
#elif defined(MAUL_VFX_SHARED) && (defined(__GNUC__) || defined(__clang__))
#define MVFX_API __attribute__((visibility("default"))) extern
#else
#define MVFX_API extern
#endif

// MVFX_NODISCARD marks a function whose result must be read: every
// function that returns a status. The attribute is standard in C23 and
// C++17 and left out for older dialects. MSVC keeps __cplusplus at
// 199711L unless /Zc:__cplusplus is given, so _MSVC_LANG is read too. In
// C, any dialect after C17 whose compiler has the attribute takes it:
// GCC 14 reports 202000L in its C23 mode.
#if (defined(__cplusplus) && __cplusplus >= 201703L) ||                                            \
    (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L)
#define MVFX_NODISCARD [[nodiscard]]
#elif !defined(__cplusplus) && defined(__STDC_VERSION__) && __STDC_VERSION__ > 201710L &&          \
    defined(__has_c_attribute)
#if __has_c_attribute(nodiscard)
#define MVFX_NODISCARD [[nodiscard]]
#else
#define MVFX_NODISCARD
#endif
#else
#define MVFX_NODISCARD
#endif

    // The status a fallible function returns. Zero is success, positive
    // values are outcomes that are not errors, negative values are errors.
    // The errors the Maul family shares have the same name, meaning and
    // value in every library; a library's own count down from -32. The
    // type has a fixed width so that result structs have one layout in C
    // and C++.
    typedef int32_t mvfxResult;
    enum
    {
        // The call did what was asked.
        mvfx_success = 0,
        // An argument is invalid: a null pointer where one is required, a
        // value out of the range its parameter documents, a def not made
        // by its default function.
        mvfx_errorInvalid = -1,
        // The room for the result is too small: a caller buffer, a table
        // a context's def sized, the allocator. More room would succeed.
        mvfx_errorCapacity = -2,
        // An id names an object that has been destroyed since it was
        // handed out.
        mvfx_errorStale = -3,
        // The object was created without what the call needs, which no
        // later call can add: a planned instance's fields, an effect the
        // GPU part does not run.
        mvfx_errorUnsupported = -4,
        // A driver refused the call: the GPU part's device refused to make
        // a shader, a pipeline or a buffer, for a reason Maul RHI shares
        // no other status for.
        mvfx_errorPlatform = -5,
        // The call is not allowed in the object's current state, which
        // another call changes.
        mvfx_errorState = -6,
        // A def was built against headers of another release, or a file
        // is of another format version.
        mvfx_errorVersion = -7,
        // Stored bytes are malformed: every check a reader makes on an
        // effect file's bytes fails with this, or mvfx_errorVersion.
        mvfx_errorFormat = -8,
        // An argument passes a fixed bound of the library, published as a
        // named constant (MVFX_MAX_*, MVFX_GPU_*). More room would not
        // help.
        mvfx_errorLimit = -9,
        // The object is in use by work under way and the same call
        // succeeds once it ends: a call from host code the object is
        // running (the allocator, the task hooks, host modules), or one
        // that would change an object another still uses. Refused from
        // host code, a call writes none of its outputs, whatever their
        // documented value on failure, since any may be one the call in
        // progress fills; a creation still gives the null id.
        mvfx_errorBusy = -10,
        // An object or a name the call needs is not in the table it was
        // given.
        mvfx_errorMissing = -32,
    };

    // The allocator an owner object takes in its def and keeps for its
    // lifetime. Alignment is a power of two. A zeroed allocator means the C
    // library's allocation functions. Its functions call none of the
    // owner's functions that take it mutable: such a call is refused with
    // mvfx_errorBusy and counted as misuse.
    typedef struct mvfxAllocator
    {
        void* (*alloc)(size_t size, size_t alignment, void* context);
        void (*free)(void* memory, size_t size, size_t alignment, void* context);
        void* context;
    } mvfxAllocator;

    // A version: major, minor and patch.
    typedef struct mvfxVersion
    {
        uint16_t major;
        uint16_t minor;
        uint16_t patch;
    } mvfxVersion;

    /// Returns the version of the library that was linked, which may differ
    /// from the MVFX_VERSION macros a program was compiled with.
    ///
    /// @return The library version.
    /// @par Thread safety
    /// Safe from any thread.
    MVFX_API mvfxVersion mvfxGetVersion(void);

    // The seed of a hash that starts from nothing.
#define MVFX_HASH_INIT 0xCBF29CE484222325ull

    /// Hashes bytes into a 64-bit value, the hash the determinism checks
    /// and effect identities are built on: eight bytes a round, read in the
    /// host's byte order, xored in, multiplied by an odd constant and
    /// folded, the leftover bytes one at a time. Its constants are frozen.
    ///
    /// @param seed       MVFX_HASH_INIT, or a hash to continue.
    /// @param data       The bytes. May be NULL when byteCount is 0.
    /// @param byteCount  The number of bytes, at least 0.
    /// @return The hash.
    /// @par Thread safety
    /// Safe from any thread.
    MVFX_API uint64_t mvfxHash64(uint64_t seed, const void* data, int64_t byteCount);

    /// Returns the name of a result code, for diagnostics.
    ///
    /// @param result  Any value; an unknown one is named as such.
    /// @return A static, NUL-terminated string such as "mvfx_errorCapacity".
    /// @par Thread safety
    /// Safe from any thread.
    MVFX_API const char* mvfxGetResultName(mvfxResult result);

#ifdef __cplusplus
}
#endif

#endif
