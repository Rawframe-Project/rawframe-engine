// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The record of the shown tree, and what changed in it (access_shown.h).
// A node keeps its slot in the tree while the tree holds it, so places
// are found by slot, and the id beside each tells a slot used again.

#include "access_shown.h"

#include "access_tree_store.h"
#include "invariant.h"

#include <string.h>

size_t muiShownSize(uint32_t nodes)
{
    return (size_t)nodes * (2 * sizeof(muiShownPlace) + sizeof(muiShownTally) + sizeof(uint32_t));
}

void muiShownInit(muiShown* shown, void* block, uint32_t nodes)
{
    // The places first, as they need the widest alignment.
    muiShownPlace* places = block;
    muiShownTally* tallies = (muiShownTally*)(places + (size_t)nodes * 2);
    *shown = (muiShown){.old = places,
                        .now = places + nodes,
                        .tallies = tallies,
                        .walk = (uint32_t*)(tallies + nodes),
                        .nodes = nodes};
    memset(block, 0, muiShownSize(nodes));
}

// Finds where every shown node is now, in breadth from the root. How many.
static uint32_t Walk(muiShown* shown, const muiAccessTree* tree, uint64_t* scratch)
{
    memset(shown->now, 0, (size_t)shown->nodes * sizeof(muiShownPlace));
    uint64_t root = muiAccessTree_GetRoot(tree);
    if (root == 0)
    {
        return 0;
    }
    uint32_t count = 0;
    shown->walk[count++] = muiHeldSlotOf(tree, root);
    shown->now[shown->walk[0] - 1] = (muiShownPlace){.id = root};
    for (uint32_t at = 0; at < count; at++)
    {
        uint32_t parent = shown->walk[at];
        uint32_t children = 0;
        // Every node walked is held, and the scratch holds every node.
        muiAssertCall(muiAccessTree_GetShownChildren(tree, shown->now[parent - 1].id, scratch,
                                                     shown->nodes, &children) == mui_success);
        for (uint32_t i = 0; i < children && count < shown->nodes; i++)
        {
            uint32_t slot = muiHeldSlotOf(tree, scratch[i]);
            shown->now[slot - 1] = (muiShownPlace){scratch[i], parent, i};
            shown->walk[count++] = slot;
        }
    }
    return count;
}

static void Keep(muiShown* shown, const muiAccessTree* tree)
{
    muiShownPlace* old = shown->old;
    shown->old = shown->now;
    shown->now = old;
    shown->root = muiAccessTree_GetRoot(tree);
}

void muiShownRemember(muiShown* shown, const muiAccessTree* tree, uint64_t* scratch)
{
    (void)Walk(shown, tree, scratch);
    Keep(shown, tree);
}

// Whether the node in a slot is shown in both places' records.
MUI_NODISCARD static bool Stayed(const muiShown* shown, uint32_t slot)
{
    uint64_t id = shown->now[slot - 1].id;
    return id != 0 && shown->old[slot - 1].id == id;
}

// Counts the children that came to each parent that stayed, and marks
// those whose other children changed their order.
static void CountAdded(muiShown* shown, uint32_t count)
{
    uint32_t lastParent = 0;
    int64_t lastIndex = -1;
    // The root, first in the walk, has no parent.
    for (uint32_t at = 1; at < count; at++)
    {
        uint32_t slot = shown->walk[at];
        uint32_t parent = shown->now[slot - 1].parent;
        if (!Stayed(shown, parent))
        {
            continue;
        }
        if (parent != lastParent)
        {
            lastParent = parent;
            lastIndex = -1;
        }
        const muiShownPlace* old = &shown->old[slot - 1];
        muiShownTally* tally = &shown->tallies[parent - 1];
        if (Stayed(shown, slot) && old->parent == parent)
        {
            tally->reordered = tally->reordered || (int64_t)old->index < lastIndex;
            lastIndex = old->index;
        }
        else
        {
            tally->added++;
            tally->child = slot;
        }
    }
}

// Counts the children that went from each parent that stayed.
static void CountRemoved(muiShown* shown)
{
    for (uint32_t slot = 1; slot <= shown->nodes; slot++)
    {
        const muiShownPlace* old = &shown->old[slot - 1];
        if (old->id == 0 || old->parent == 0 || !Stayed(shown, old->parent) ||
            (Stayed(shown, slot) && shown->now[slot - 1].parent == old->parent))
        {
            continue;
        }
        muiShownTally* tally = &shown->tallies[old->parent - 1];
        tally->removed++;
        tally->child = tally->added == 0 ? slot : tally->child;
    }
}

// What a parent's tally comes to: false for nothing.
MUI_NODISCARD static bool ChangeOf(const muiShownTally* tally, muiShownChange* changeOut)
{
    uint32_t changed = tally->added + tally->removed;
    if (changed == 1 && !tally->reordered)
    {
        *changeOut = tally->added != 0 ? mui_shownAdded : mui_shownRemoved;
    }
    else
    {
        *changeOut = changed == 0 ? mui_shownReordered : mui_shownMany;
    }
    return changed != 0 || tally->reordered;
}

// The turns parents are told in, and a parent's.
enum
{
    TURN_REMOVED = 0,
    TURN_LOST = 1,
    TURN_REST = 2,
    TURNS = 3
};

static int TurnOf(const muiShownTally* tally, muiShownChange change)
{
    return change == mui_shownRemoved ? TURN_REMOVED : tally->removed != 0 ? TURN_LOST : TURN_REST;
}

static void TellTurn(const muiShown* shown, uint32_t count, int turn, muiShownFunction tell,
                     void* user)
{
    for (uint32_t at = 0; at < count; at++)
    {
        uint32_t slot = shown->walk[at];
        const muiShownTally* tally = &shown->tallies[slot - 1];
        muiShownChange change = mui_shownMany;
        if (!ChangeOf(tally, &change) || TurnOf(tally, change) != turn)
        {
            continue;
        }
        const muiShownPlace* places = change == mui_shownRemoved ? shown->old : shown->now;
        bool one = change == mui_shownAdded || change == mui_shownRemoved;
        tell(user, change, shown->now[slot - 1].id, one ? places[tally->child - 1].id : 0);
    }
}

void muiShownCompare(muiShown* shown, const muiAccessTree* tree, uint64_t* scratch,
                     muiShownFunction tell, void* user)
{
    uint32_t count = Walk(shown, tree, scratch);
    uint64_t root = muiAccessTree_GetRoot(tree);
    if (root != shown->root)
    {
        Keep(shown, tree);
        tell(user, mui_shownMany, root, 0);
        return;
    }
    memset(shown->tallies, 0, (size_t)shown->nodes * sizeof(muiShownTally));
    CountAdded(shown, count);
    CountRemoved(shown);
    for (int turn = 0; turn < TURNS; turn++)
    {
        TellTurn(shown, count, turn, tell, user);
    }
    Keep(shown, tree);
}
