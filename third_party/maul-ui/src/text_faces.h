// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The font each byte of a text block is drawn in, as shaping takes it
// (src/text_shape.c).

#ifndef MAUL_UI_SRC_TEXT_FACES_H
#define MAUL_UI_SRC_TEXT_FACES_H

#include "text_block.h"
#include "text_runs.h"

#include <stdbool.h>
#include <stdint.h>

// Writes the place in the chain of the font of each byte of a paragraph
// from first up to last, the font before its first cluster none; faces
// are kept unless the chain has one font and the block one style.
MUI_NODISCARD bool muiChooseFaces(const muiTextBlock* block, const muiRunChains* chains,
                                  uint32_t first, uint32_t last);

#endif // MAUL_UI_SRC_TEXT_FACES_H
