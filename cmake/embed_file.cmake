# Writes a file as a C++ header, an array of its bytes: run by the build for
# rawframe_embedded_file (cmake/rawframe.cmake).
#
#   cmake -DFILE=<file> -DOUTPUT=<header.h> -DSYMBOL=<kName> -P embed_file.cmake
cmake_minimum_required(VERSION 3.28)

file(READ "${FILE}" hex HEX)
string(LENGTH "${hex}" digits)
math(EXPR size "${digits} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
get_filename_component(name "${FILE}" NAME)
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT
"#pragma once

// ${name}, embedded by rawframe_embedded_file.

#include <array>
#include <cstdint>

alignas(8) inline constexpr std::array<std::uint8_t, ${size}> ${SYMBOL} = {${bytes}};
" @ONLY)
