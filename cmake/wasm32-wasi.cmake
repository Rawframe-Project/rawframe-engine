# WebAssembly without threads: wasm32-wasi from
# Clang, wasi-libc, and libc++ for wasm32. What builds here builds for a
# browser's main thread too; the browser toolchain itself arrives with the
# web client. Tests run under Node's WASI through tools/wasi_run.mjs.
set(CMAKE_SYSTEM_NAME WASI)
# cmake/Platform/WASI.cmake, since CMake 3.28 has none of its own.
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR})
# Programs are .wasm files. Said by language, which the platform's file,
# read after this one, leaves alone: CMake's own names no suffix.
set(CMAKE_EXECUTABLE_SUFFIX_C ".wasm")
set(CMAKE_EXECUTABLE_SUFFIX_CXX ".wasm")
set(CMAKE_SYSTEM_PROCESSOR wasm32)
set(CMAKE_C_COMPILER clang-20)
set(CMAKE_CXX_COMPILER clang++-20)
set(CMAKE_C_COMPILER_TARGET wasm32-wasi)
set(CMAKE_CXX_COMPILER_TARGET wasm32-wasi)
set(CMAKE_CROSSCOMPILING_EMULATOR node;--no-warnings;${CMAKE_CURRENT_LIST_DIR}/../tools/wasi_run.mjs)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# setjmp.h, which wasi-libc as packaged lacks (cmake/wasi): found
# after every other include directory, by FreeType alone.
set(CMAKE_C_STANDARD_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_LIST_DIR}/wasi)
set(CMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_LIST_DIR}/wasi)
