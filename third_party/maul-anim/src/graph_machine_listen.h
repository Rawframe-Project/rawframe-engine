// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a listening state machine records after the clips move:
// its current state's leading clip (the clip node beneath
// it of greatest effective weight, the first of equals), where it was
// and is and the whole loops it wrapped, the loops since the state was
// entered, whether the state finished, and the event names its clips
// listed; a one-shot's leading clip's clip seconds left; the next update
// decides on them.

#ifndef MAUL_ANIM_SRC_GRAPH_MACHINE_LISTEN_H
#define MAUL_ANIM_SRC_GRAPH_MACHINE_LISTEN_H

#include "graph_instance.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"

// Records every listening machine and every one-shot of an instance
// whose clips moved.
void maniGraphListen(maniGraphInstance* instance);

// What every one-shot that plays has left in the clips of instance, which
// went on from another: as it was where its clips are the same.
void maniGraphCarryShots(maniGraphInstance* instance, const maniGraphInstance* from);

#endif // MAUL_ANIM_SRC_GRAPH_MACHINE_LISTEN_H
