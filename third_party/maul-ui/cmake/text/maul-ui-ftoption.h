// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Maul UI's FreeType options: FreeType's defaults, less what the text
// component refuses or does not need. Without zlib, LZW, bzip2 or Brotli,
// compressed fonts (WOFF, WOFF2, gzip) are refused, and without
// environment properties, nothing outside the build changes how glyphs
// render.
#ifndef MAUL_UI_FTOPTION_H
#define MAUL_UI_FTOPTION_H

#include <freetype/config/ftoption.h>

// Options FreeType has on, by the names turned off below: one it renamed
// would stay on without a word.
#if !defined(FT_CONFIG_OPTION_ENVIRONMENT_PROPERTIES) || !defined(FT_CONFIG_OPTION_USE_LZW) ||     \
    !defined(FT_CONFIG_OPTION_USE_ZLIB) || !defined(FT_CONFIG_OPTION_MAC_FONTS) ||                 \
    !defined(FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK) ||                                          \
    !defined(FT_CONFIG_OPTION_INCREMENTAL) || !defined(FT_CONFIG_OPTION_SVG) ||                    \
    !defined(TT_CONFIG_OPTION_BDF) || !defined(TT_CONFIG_OPTION_BYTECODE_INTERPRETER) ||           \
    !defined(FT_CONFIG_OPTION_ADOBE_GLYPH_LIST) || !defined(TT_CONFIG_CMAP_FORMAT_15) ||           \
    !defined(TT_CONFIG_OPTION_VARC)
#error "an option turned off here is not on in FreeType's ftoption.h: renamed, or off by now"
#endif

#undef FT_CONFIG_OPTION_ENVIRONMENT_PROPERTIES
#undef FT_CONFIG_OPTION_USE_LZW
#undef FT_CONFIG_OPTION_USE_ZLIB
#undef FT_CONFIG_OPTION_USE_BZIP2
#undef FT_CONFIG_OPTION_USE_PNG
#undef FT_CONFIG_OPTION_USE_HARFBUZZ
#undef FT_CONFIG_OPTION_USE_BROTLI
#undef FT_CONFIG_OPTION_MAC_FONTS
#undef FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK
#undef FT_CONFIG_OPTION_INCREMENTAL
#undef FT_CONFIG_OPTION_SVG
#undef TT_CONFIG_OPTION_BDF
// The TrueType bytecode interpreter stays: glyphs load with
// FT_LOAD_NO_HINTING, but FreeType still runs a tricky font's bytecode,
// since those fonts assemble their glyphs in it. ftoption.h has already
// derived TT_USE_BYTECODE_INTERPRETER, which builds it, so this undefine
// leaves out only the cvar table's variations of the values bytecode
// reads: no tricky font is a variable font.
#undef TT_CONFIG_OPTION_BYTECODE_INTERPRETER
#ifndef TT_USE_BYTECODE_INTERPRETER
#error "tricky fonts need FreeType's TrueType bytecode interpreter"
#endif
// The Adobe Glyph List only lets FreeType make a Unicode charmap from
// glyph names. The text component maps characters through HarfBuzz and
// reads no FreeType charmap or glyph name, nor a character map of format 15.
#undef FT_CONFIG_OPTION_ADOBE_GLYPH_LIST
#undef TT_CONFIG_CMAP_FORMAT_15
// Variable composite glyphs (VARC): a reader of font data, on by default
// since FreeType 2.15.0. New readers of hostile input come in by a change
// that wants them, not with a pin; the diff of the two versions' own
// ftoption.h shows them (docs/operations/development.md).
#undef TT_CONFIG_OPTION_VARC

#endif // MAUL_UI_FTOPTION_H
