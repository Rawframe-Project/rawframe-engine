# The WASI platform for cmake/wasm32-wasi.cmake, a static, single-module
# target, for a CMake before 3.31. A later one has its own and reads that in
# place of this, so nothing the build needs is set here alone.
set(CMAKE_STATIC_LIBRARY_PREFIX "lib")
set(CMAKE_STATIC_LIBRARY_SUFFIX ".a")
