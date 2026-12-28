# The Spatial part for the web without Emscripten, as the engine links it:
# Clang's wasm32-wasi and wasi-libc, without threads.
#
#   cmake -B build -DCMAKE_TOOLCHAIN_FILE=cmake/wasm32-wasi.cmake -DMAUL_AUDIO_DEVICE=OFF [-DCMAKE_C_COMPILER=clang-20]
#
# The Device part's web backend is written for Emscripten (EM_JS) and is
# not built here. Tests run under Node's WASI (test/wasi_run.mjs).
set(CMAKE_SYSTEM_NAME WASI)
set(CMAKE_SYSTEM_PROCESSOR wasm32)
# CMake before 3.31 has no WASI platform: Platform/WASI.cmake beside this.
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR})
if(NOT CMAKE_C_COMPILER)
    set(CMAKE_C_COMPILER clang)
endif()
if(NOT CMAKE_CXX_COMPILER)
    set(CMAKE_CXX_COMPILER clang++)
endif()
set(CMAKE_C_COMPILER_TARGET wasm32-wasi)
set(CMAKE_CXX_COMPILER_TARGET wasm32-wasi)
set(CMAKE_CROSSCOMPILING_EMULATOR node;--no-warnings;${CMAKE_CURRENT_LIST_DIR}/../test/wasi_run.mjs)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# CMake's compiler checks build a static library rather than link a
# program: the library and its tests are C, and C++ only compiles (the
# public headers' C++17 check), so no libc++ for wasm32 is needed.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
