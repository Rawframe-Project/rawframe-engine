// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What an update changed in the tree as platforms see it: an adapter
// remembers which nodes are shown and where, and is told, one change per
// parent, where children came, went or changed places since.

#ifndef MAUL_UI_SRC_ACCESS_SHOWN_H
#define MAUL_UI_SRC_ACCESS_SHOWN_H

#include "maul-ui/access_tree.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum muiShownChange
{
    // One child came, or one went, and the others kept their order.
    mui_shownAdded,
    mui_shownRemoved,
    // The same children in another order.
    mui_shownReordered,
    // Anything more; and at the root, another root.
    mui_shownMany,
} muiShownChange;

// Where a node was shown, by its slot in the tree: its id, 0 for a slot
// not shown; its parent's slot, 0 for the root; its place there.
typedef struct muiShownPlace
{
    uint64_t id;
    uint32_t parent;
    uint32_t index;
} muiShownPlace;

// What became of one parent's children.
typedef struct muiShownTally
{
    uint32_t added;
    uint32_t removed;
    // The slot of one that came, else of one that went.
    uint32_t child;
    bool reordered;
} muiShownTally;

typedef struct muiShown
{
    // Slot i is at i - 1. The places remembered, and those being found.
    muiShownPlace* old;
    muiShownPlace* now;
    muiShownTally* tallies;
    // The slots shown now, parents first.
    uint32_t* walk;
    uint32_t nodes;
    uint64_t root;
} muiShown;

// The bytes a record of a tree of so many nodes needs, aligned as
// max_align_t; and the record, empty, in them.
size_t muiShownSize(uint32_t nodes);
void muiShownInit(muiShown* shown, void* block, uint32_t nodes);

// Remembers what the tree shows, forgetting what was remembered. The
// scratch has room for every node's id.
void muiShownRemember(muiShown* shown, const muiAccessTree* tree, uint64_t* scratch);

// Tells of each parent, shown before and now, whose shown children are
// not those remembered; then remembers what is shown. The child is the one
// that came or went, else 0. Nothing is told under a node that itself came
// or went. Parents that lost children come first, those that lost one and
// no more before the others, so a child that moved is told gone before it
// is told where it is, and a client that keeps nodes by id keeps it.
typedef void (*muiShownFunction)(void* user, muiShownChange change, uint64_t parent,
                                 uint64_t child);
void muiShownCompare(muiShown* shown, const muiAccessTree* tree, uint64_t* scratch,
                     muiShownFunction tell, void* user);

#endif // MAUL_UI_SRC_ACCESS_SHOWN_H
