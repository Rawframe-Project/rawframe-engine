// SPDX-License-Identifier: MIT AND BSD-3-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright 2021 The AccessKit Authors. All rights reserved. (AccessKit's node.rs)
// Copyright 2023 The AccessKit Authors. All rights reserved. (AccessKit's filters.rs)
// Copyright 2021 The Chromium Authors. All rights reserved. (Chromium)
//
// The accessibility tree's consumer: the tree as platforms see it.
// Filtering leaves out hidden subtrees and children clipped wholly out of
// view, and flattens generic nodes into their children; names come from
// labels, the nodes that label, or contents; bounds are carried into the
// root's placement through every transform.
//
// Filtering and names are altered from filters.rs and node.rs in
// AccessKit's consumer, the second derived from Chromium.
// Theirs: which nodes are left out, alone or with their subtree, in what
// order that is asked, and that the first past each clipped edge stays; a
// name from the label, else the labelling nodes' joined by spaces, else
// the labels and images inside.
// Ours: C, labelled generic nodes shown, what holds the focus kept, ARIA's
// roles named by content and what they read of it, and the rest of the file.
// Their licenses are in LICENSES/MIT-accesskit.txt and
// LICENSES/BSD-3-Clause-chromium.txt.

#include "access_record.h"
#include "access_text.h"
#include "access_tree_store.h"
#include "allocator.h"
#include "fpenv.h"
#include "host_call.h"
#include "invariant.h"
#include "outputs.h"

#include "maul-ui/access_tree.h"

#include <math.h>
#include <stdalign.h>
#include <string.h>

// How filtering treats a node: shown; left out with its subtree; or left
// out alone, its children shown in its place.
typedef enum Status
{
    Status_shown,
    Status_hidden,
    Status_flattened,
} Status;

// The slot of a child a held node lists: every child an update lists is
// known and listed once (CheckLists), and a node leaves only when no node
// lists it, so a listed child is held.
static uint32_t ChildSlot(const muiAccessTree* tree, uint64_t id)
{
    uint32_t slot = muiHeldSlotOf(tree, id);
    MUI_ASSERT(slot != 0);
    return slot;
}

// The box around a rectangle carried through a transform.
static muiRect BoxOf(const muiDrawTransform* t, muiRect rect)
{
    const float xs[4] = {rect.x, rect.x + rect.width, rect.x, rect.x + rect.width};
    const float ys[4] = {rect.y, rect.y, rect.y + rect.height, rect.y + rect.height};
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    for (int i = 0; i < 4; i++)
    {
        float x = t->a * xs[i] + t->c * ys[i] + t->e;
        float y = t->b * xs[i] + t->d * ys[i] + t->f;
        left = i == 0 || x < left ? x : left;
        right = i == 0 || x > right ? x : right;
        top = i == 0 || y < top ? y : top;
        bottom = i == 0 || y > bottom ? y : bottom;
    }
    return (muiRect){left, top, right - left, bottom - top};
}

// Whether a parent's child, by place, lies wholly outside the parent.
MUI_NODISCARD static bool IsOutside(const muiAccessTree* tree, const muiHeldNode* parent,
                                    uint32_t index)
{
    uint32_t slot = ChildSlot(tree, parent->children[index]);
    const muiAccessNode* child = &tree->held[slot - 1].node;
    const muiRect box = BoxOf(&child->transform, child->bounds);
    const muiRect clip = parent->node.bounds;
    return box.x + box.width <= clip.x || box.x >= clip.x + clip.width ||
           box.y + box.height <= clip.y || box.y >= clip.y + clip.height;
}

// Whether a child is clipped out of view: outside a parent that clips,
// and so are its neighbours, so the first child past each edge stays to
// be scrolled to.
MUI_NODISCARD static bool IsClippedOut(const muiAccessTree* tree, uint32_t parentSlot,
                                       uint32_t index)
{
    const muiHeldNode* parent = &tree->held[parentSlot - 1];
    if ((parent->node.flags & mui_accessClipsChildren) == 0 || !IsOutside(tree, parent, index))
    {
        return false;
    }
    bool before = index > 0 && !IsOutside(tree, parent, index - 1);
    bool after = index + 1 < parent->node.childCount && !IsOutside(tree, parent, index + 1);
    return !before && !after;
}

// Whether a node is the focus or above it.
MUI_NODISCARD static bool HoldsFocus(const muiAccessTree* tree, uint32_t slot)
{
    uint32_t steps = 0;
    for (uint32_t at = muiHeldSlotOf(tree, tree->focus); at != 0 && steps <= tree->count;
         at = tree->held[at - 1].parent, steps++)
    {
        if (at == slot)
        {
            return true;
        }
    }
    return false;
}

// How filtering treats the child at index of the node at parentSlot.
static Status StatusOf(const muiAccessTree* tree, uint32_t parentSlot, uint32_t index)
{
    uint32_t slot = ChildSlot(tree, tree->held[parentSlot - 1].children[index]);
    const muiAccessNode* node = &tree->held[slot - 1].node;
    bool focus = node->id == tree->focus;
    if ((!focus && (node->flags & mui_accessHidden) != 0) ||
        (IsClippedOut(tree, parentSlot, index) && !HoldsFocus(tree, slot)))
    {
        return Status_hidden;
    }
    // The core makes every node generic until the host gives a role, so
    // a generic node with a label stays to be heard.
    bool flattened =
        !focus && node->role == mui_roleGeneric && node->text[mui_accessLabel] == nullptr;
    return flattened ? Status_flattened : Status_shown;
}

MUI_NODISCARD static bool BoxDiffers(const muiAccessNode* old, const muiAccessNode* now)
{
    const muiRect* a = &old->bounds;
    const muiRect* b = &now->bounds;
    const muiDrawTransform* s = &old->transform;
    const muiDrawTransform* t = &now->transform;
    return a->x != b->x || a->y != b->y || a->width != b->width || a->height != b->height ||
           s->a != t->a || s->b != t->b || s->c != t->c || s->d != t->d || s->e != t->e ||
           s->f != t->f;
}

bool muiViewDiffers(const muiAccessTree* tree, const muiHeldNode* old, const muiHeldNode* now)
{
    const muiAccessNode* a = &old->node;
    const muiAccessNode* b = &now->node;
    const uint32_t shaping = mui_accessHidden | mui_accessClipsChildren;
    uint32_t count = a->childCount;
    if (count != b->childCount ||
        (count != 0 && memcmp(old->children, now->children, count * sizeof(uint64_t)) != 0) ||
        ((a->flags ^ b->flags) & shaping) != 0 ||
        (a->role == mui_roleGeneric) != (b->role == mui_roleGeneric) ||
        (a->text[mui_accessLabel] == nullptr) != (b->text[mui_accessLabel] == nullptr))
    {
        return true;
    }
    // A box counts where it or its parent clips (IsClippedOut).
    if (!BoxDiffers(a, b))
    {
        return false;
    }
    const muiHeldNode* parent = now->parent != 0 ? &tree->held[now->parent - 1] : nullptr;
    return (b->flags & mui_accessClipsChildren) != 0 ||
           (parent != nullptr && (parent->node.flags & mui_accessClipsChildren) != 0);
}

static uint32_t IndexIn(const muiAccessTree* tree, uint32_t parentSlot, uint64_t id)
{
    const muiHeldNode* parent = &tree->held[parentSlot - 1];
    uint32_t index = 0;
    while (index < parent->node.childCount && parent->children[index] != id)
    {
        index++;
    }
    return index;
}

bool muiShownForFocus(const muiAccessTree* tree, uint64_t id)
{
    uint32_t slot = muiHeldSlotOf(tree, id);
    // The root is shown whatever it is (Trace).
    if (slot == 0 || id == tree->root)
    {
        return false;
    }
    // As StatusOf reads it without the focus: hidden or flattened itself,
    // or it or a node above it clipped out (HoldsFocus).
    const muiAccessNode* node = &tree->held[slot - 1].node;
    if ((node->flags & mui_accessHidden) != 0 ||
        (node->role == mui_roleGeneric && node->text[mui_accessLabel] == nullptr))
    {
        return true;
    }
    uint32_t steps = 0;
    for (uint32_t at = slot; tree->held[at - 1].parent != 0 && steps <= tree->count; steps++)
    {
        uint32_t parent = tree->held[at - 1].parent;
        if (IsClippedOut(tree, parent, IndexIn(tree, parent, tree->held[at - 1].node.id)))
        {
            return true;
        }
        at = parent;
    }
    return false;
}

// Walks from the root down to a node: whether it is shown, and its
// nearest ancestor shown.
MUI_NODISCARD static bool Trace(const muiAccessTree* tree, uint32_t slot, uint32_t* shownParentOut)
{
    uint32_t depth = 0;
    for (uint32_t at = slot; at != 0 && depth < tree->capacity; at = tree->held[at - 1].parent)
    {
        tree->stack[depth++] = at;
    }
    // Every node held is under the root, so the walk ends there.
    *shownParentOut = 0;
    uint32_t shown = tree->stack[depth - 1];
    for (uint32_t k = depth - 1; k > 0; k--)
    {
        uint32_t parent = tree->stack[k];
        uint32_t child = tree->stack[k - 1];
        Status status =
            StatusOf(tree, parent, IndexIn(tree, parent, tree->held[child - 1].node.id));
        if (status == Status_hidden || k == 1)
        {
            *shownParentOut = shown;
            return status == Status_shown;
        }
        shown = status == Status_shown ? child : shown;
    }
    return true;
}

MUI_NODISCARD static MUI_NOINLINE bool AccessTreeIsShownWorker(const muiAccessTree* tree,
                                                               uint64_t id)
{
    uint32_t slot = tree != nullptr ? muiHeldSlotOf(tree, id) : 0;
    uint32_t parent = 0;
    return slot != 0 && Trace(tree, slot, &parent);
}

bool muiAccessTree_IsShown(const muiAccessTree* tree, uint64_t id)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    bool result = AccessTreeIsShownWorker(tree, id);
    muiFloatEnvLeave(floatEnv);
    return result;
}

static MUI_NOINLINE uint64_t AccessTreeGetShownParentWorker(const muiAccessTree* tree, uint64_t id)
{
    uint32_t slot = tree != nullptr ? muiHeldSlotOf(tree, id) : 0;
    uint32_t parent = 0;
    if (slot != 0)
    {
        (void)Trace(tree, slot, &parent);
    }
    return parent != 0 ? tree->held[parent - 1].node.id : 0;
}

uint64_t muiAccessTree_GetShownParent(const muiAccessTree* tree, uint64_t id)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    uint64_t result = AccessTreeGetShownParentWorker(tree, id);
    muiFloatEnvLeave(floatEnv);
    return result;
}

static muiResult AccessTreeGetShownChildren(const muiAccessTree* tree, uint64_t id,
                                            uint64_t* childrenOut, uint32_t capacity,
                                            uint32_t* countOut)
{
    if (countOut != nullptr)
    {
        *countOut = 0;
    }
    if (tree == nullptr || countOut == nullptr || (childrenOut == nullptr && capacity != 0))
    {
        return mui_errorInvalid;
    }
    uint32_t slot = muiHeldSlotOf(tree, id);
    if (slot == 0)
    {
        return mui_empty;
    }
    // Depth first through flattened nodes: each holds its place in its
    // children, so the order is the children's.
    uint32_t count = 0;
    uint32_t top = 1;
    tree->stack[0] = slot;
    tree->walk[0] = 0;
    while (top != 0)
    {
        uint32_t at = tree->stack[top - 1];
        uint32_t index = tree->walk[top - 1];
        const muiHeldNode* held = &tree->held[at - 1];
        if (index == held->node.childCount)
        {
            top--;
            continue;
        }
        tree->walk[top - 1] = index + 1;
        Status status = StatusOf(tree, at, index);
        if (status == Status_shown)
        {
            if (count < capacity)
            {
                childrenOut[count] = held->children[index];
            }
            count++;
        }
        else if (status == Status_flattened && top < tree->capacity)
        {
            tree->stack[top] = ChildSlot(tree, held->children[index]);
            tree->walk[top] = 0;
            top++;
        }
    }
    *countOut = count;
    return count <= capacity ? mui_success : mui_errorCapacity;
}

static MUI_NOINLINE muiResult AccessTreeGetShownChildrenWorker(const muiAccessTree* tree,
                                                               uint64_t id, uint64_t* childrenOut,
                                                               uint32_t capacity,
                                                               uint32_t* countOut)
{
    muiResult result = AccessTreeGetShownChildren(tree, id, childrenOut, capacity, countOut);
    muiZeroOutputs(result, childrenOut, capacity, sizeof *childrenOut);
    return result;
}

muiResult muiAccessTree_GetShownChildren(const muiAccessTree* tree, uint64_t id,
                                         uint64_t* childrenOut, uint32_t capacity,
                                         uint32_t* countOut)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = AccessTreeGetShownChildrenWorker(tree, id, childrenOut, capacity, countOut);
    muiFloatEnvLeave(floatEnv);
    return result;
}

// A held node's transforms composed, its own innermost: from its own
// space to where the root is placed.
static muiDrawTransform TransformOf(const muiAccessTree* tree, uint32_t slot)
{
    muiDrawTransform m = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    uint32_t steps = 0;
    for (uint32_t at = slot; at != 0 && steps <= tree->count;
         at = tree->held[at - 1].parent, steps++)
    {
        const muiDrawTransform* t = &tree->held[at - 1].node.transform;
        m = (muiDrawTransform){
            t->a * m.a + t->c * m.b, t->b * m.a + t->d * m.b,        t->a * m.c + t->c * m.d,
            t->b * m.c + t->d * m.d, t->a * m.e + t->c * m.f + t->e, t->b * m.e + t->d * m.f + t->f,
        };
    }
    return m;
}

static MUI_NOINLINE muiResult AccessTreeGetBoundsWorker(const muiAccessTree* tree, uint64_t id,
                                                        muiRect* boundsOut)
{
    if (boundsOut != nullptr)
    {
        memset(boundsOut, 0, sizeof *boundsOut);
    }
    if (tree == nullptr || boundsOut == nullptr)
    {
        return mui_errorInvalid;
    }
    uint32_t slot = muiHeldSlotOf(tree, id);
    if (slot == 0)
    {
        return mui_empty;
    }
    muiDrawTransform m = TransformOf(tree, slot);
    *boundsOut = BoxOf(&m, tree->held[slot - 1].node.bounds);
    return mui_success;
}

muiResult muiAccessTree_GetBounds(const muiAccessTree* tree, uint64_t id, muiRect* boundsOut)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = AccessTreeGetBoundsWorker(tree, id, boundsOut);
    muiFloatEnvLeave(floatEnv);
    return result;
}

static muiResult AccessTreeGetTextRects(const muiAccessTree* tree, uint64_t id, size_t start,
                                        size_t end, muiRect* rectsOut, uint32_t capacity,
                                        uint32_t* countOut)
{
    if (countOut != nullptr)
    {
        *countOut = 0;
    }
    if (tree == nullptr || countOut == nullptr || (rectsOut == nullptr && capacity != 0))
    {
        return mui_errorInvalid;
    }
    uint32_t slot = muiHeldSlotOf(tree, id);
    const muiAccessTextMarks* marks = slot != 0 ? &tree->held[slot - 1].node.marks : nullptr;
    if (marks == nullptr || marks->lineBoxes == nullptr)
    {
        return mui_empty;
    }
    uint32_t count = muiAccessRangeRects(marks, tree->held[slot - 1].node.bounds, start, end,
                                         rectsOut, capacity);
    muiDrawTransform m = TransformOf(tree, slot);
    for (uint32_t i = 0; i < count && i < capacity; i++)
    {
        rectsOut[i] = BoxOf(&m, rectsOut[i]);
    }
    *countOut = count;
    return count <= capacity ? mui_success : mui_errorCapacity;
}

static MUI_NOINLINE muiResult AccessTreeGetTextRectsWorker(const muiAccessTree* tree, uint64_t id,
                                                           size_t start, size_t end,
                                                           muiRect* rectsOut, uint32_t capacity,
                                                           uint32_t* countOut)
{
    muiResult result = AccessTreeGetTextRects(tree, id, start, end, rectsOut, capacity, countOut);
    muiZeroOutputs(result, rectsOut, capacity, sizeof *rectsOut);
    return result;
}

muiResult muiAccessTree_GetTextRects(const muiAccessTree* tree, uint64_t id, size_t start,
                                     size_t end, muiRect* rectsOut, uint32_t capacity,
                                     uint32_t* countOut)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result =
        AccessTreeGetTextRectsWorker(tree, id, start, end, rectsOut, capacity, countOut);
    muiFloatEnvLeave(floatEnv);
    return result;
}

// The line a cluster lies on: the last whose first cluster is not after
// it.
static uint32_t LineOfCluster(const muiAccessTextMarks* marks, uint32_t cluster)
{
    uint32_t low = 0;
    uint32_t high = marks->lineCount;
    while (high - low > 1)
    {
        uint32_t middle = low + (high - low) / 2;
        if (marks->lineBoxes[middle].firstCluster <= cluster)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

// For each byte of a span, the cluster holding it, plus 1; 0 for none.
static void MapClusters(const muiAccessTextMarks* marks, uint32_t from, uint32_t to, uint32_t* map)
{
    memset(map, 0, (size_t)(to - from) * sizeof(uint32_t));
    for (uint32_t i = 0; i < marks->clusterCount; i++)
    {
        const muiAccessCluster* cluster = &marks->clusters[i];
        uint32_t start = cluster->start > from ? (uint32_t)cluster->start : from;
        uint32_t end = cluster->end < to ? (uint32_t)cluster->end : to;
        for (uint32_t b = start; b < end; b++)
        {
            map[b - from] = i + 1;
        }
    }
}

// A character's rectangle where the root is placed, a line high; none
// when no cluster holds it.
static muiRect CharacterRect(const muiAccessTextMarks* marks, const muiDrawTransform* m,
                             uint32_t cluster)
{
    if (cluster == 0)
    {
        return (muiRect){0.0f, 0.0f, -1.0f, -1.0f};
    }
    const muiAccessCluster* c = &marks->clusters[cluster - 1];
    const muiAccessLineBox* line = &marks->lineBoxes[LineOfCluster(marks, cluster - 1)];
    return BoxOf(m, (muiRect){c->left, line->top, c->right - c->left, line->bottom - line->top});
}

bool muiAccessUnitRects(const muiAccessTree* tree, uint64_t id, uint32_t first, uint32_t count,
                        const muiAllocator* allocator, const bool* busy, muiRect* rectsOut)
{
    uint32_t slot = muiHeldSlotOf(tree, id);
    const muiAccessNode* node = slot != 0 ? &tree->held[slot - 1].node : nullptr;
    if (node == nullptr || node->marks.lineBoxes == nullptr)
    {
        return false;
    }
    const muiAccessTextMarks* marks = &node->marks;
    muiAccessText text = muiAccessValueOf(node);
    uint32_t last = count > UINT32_MAX - first ? UINT32_MAX : first + count;
    uint32_t from = muiAccessByteOfUtf16(&text, first);
    uint32_t to = muiAccessByteOfUtf16(&text, last);
    // A last unit inside a surrogate pair takes the pair.
    if (to < text.length && muiAccessUtf16Before(text.bytes, to) < last)
    {
        to = muiAccessBoundaryAfter(&text, mui_unitCharacter, to);
    }
    size_t size = (size_t)(to - from + 1) * sizeof(uint32_t);
    uint32_t* map = muiAllocateMarked(busy, allocator, size, alignof(uint32_t));
    if (map == nullptr)
    {
        return false;
    }
    MapClusters(marks, from, to, map);
    muiDrawTransform m = TransformOf(tree, slot);
    for (uint32_t i = 0; i < count; i++)
    {
        rectsOut[i] = (muiRect){0.0f, 0.0f, -1.0f, -1.0f};
    }
    uint32_t unit = muiAccessUtf16Before(text.bytes, from);
    for (uint32_t at = from; at < to;)
    {
        uint32_t next = muiAccessBoundaryAfter(&text, mui_unitCharacter, at);
        muiRect rect = CharacterRect(marks, &m, map[at - from]);
        // Four bytes are two units, a surrogate pair.
        for (uint32_t k = next - at == 4 ? 2 : 1; k > 0; k--, unit++)
        {
            if (unit >= first && unit - first < count)
            {
                rectsOut[unit - first] = rect;
            }
        }
        at = next;
    }
    muiReleaseMarked(busy, allocator, map, size, alignof(uint32_t));
    return true;
}

static MUI_NOINLINE muiResult AccessTreeGetTextOffsetAtWorker(const muiAccessTree* tree,
                                                              uint64_t id, float x, float y,
                                                              size_t* offsetOut)
{
    if (offsetOut != nullptr)
    {
        *offsetOut = 0;
    }
    if (tree == nullptr || offsetOut == nullptr || !isfinite(x) || !isfinite(y))
    {
        return mui_errorInvalid;
    }
    uint32_t slot = muiHeldSlotOf(tree, id);
    const muiAccessTextMarks* marks = slot != 0 ? &tree->held[slot - 1].node.marks : nullptr;
    muiDrawTransform m = slot != 0 ? TransformOf(tree, slot) : (muiDrawTransform){0};
    // The point taken back into the node's own space.
    float det = m.a * m.d - m.b * m.c;
    if (marks == nullptr || marks->lineBoxes == nullptr || det == 0.0f || !isfinite(det))
    {
        return mui_empty;
    }
    float dx = x - m.e;
    float dy = y - m.f;
    *offsetOut = muiAccessOffsetAt(marks, (m.d * dx - m.c * dy) / det, (m.a * dy - m.b * dx) / det);
    return mui_success;
}

muiResult muiAccessTree_GetTextOffsetAt(const muiAccessTree* tree, uint64_t id, float x, float y,
                                        size_t* offsetOut)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = AccessTreeGetTextOffsetAtWorker(tree, id, x, y, offsetOut);
    muiFloatEnvLeave(floatEnv);
    return result;
}

// A name as it is joined: parts with spaces between, past the room
// counted but not written.
typedef struct Name
{
    char* buffer;
    size_t capacity;
    size_t length;
} Name;

static void Join(Name* name, const char* text, size_t length)
{
    if (text == nullptr || length == 0)
    {
        return;
    }
    for (size_t i = name->length != 0 ? 0 : 1; i <= length; i++)
    {
        char byte = i == 0 ? ' ' : text[i - 1];
        if (name->length + 1 < name->capacity)
        {
            name->buffer[name->length] = byte;
        }
        name->length++;
    }
}

// The text a node gives a name it is part of: its label, or a label
// node's value.
static void JoinTextOf(Name* name, const muiAccessNode* node)
{
    if (node->text[mui_accessLabel] != nullptr)
    {
        Join(name, node->text[mui_accessLabel], node->textLength[mui_accessLabel]);
    }
    else if (node->role == mui_roleLabel)
    {
        Join(name, node->text[mui_accessValue], node->textLength[mui_accessValue]);
    }
}

static void JoinLabellers(Name* name, const muiAccessTree* tree, const muiAccessNode* node)
{
    for (uint32_t i = 0; i < node->linkCount; i++)
    {
        uint32_t slot = node->links[i].kind == mui_relationLabelledBy
                            ? muiHeldSlotOf(tree, node->links[i].target)
                            : 0;
        if (slot != 0)
        {
            JoinTextOf(name, &tree->held[slot - 1].node);
        }
    }
}

// The texts of the labels and images inside a node, in tree order, of
// what has a label of its own, which stands for all of it, and of what
// is named by its content; hidden subtrees give none.
static void JoinContents(Name* name, const muiAccessTree* tree, uint32_t slot)
{
    uint32_t count = 0;
    const muiHeldNode* top = &tree->held[slot - 1];
    for (uint32_t k = top->node.childCount; k > 0; k--)
    {
        // A node lists distinct held nodes, at most as many as the tree
        // holds.
        MUI_ASSERT(count < tree->capacity);
        tree->stack[count++] = ChildSlot(tree, top->children[k - 1]);
    }
    while (count != 0)
    {
        const muiHeldNode* held = &tree->held[tree->stack[--count] - 1];
        const muiAccessNode* node = &held->node;
        if ((node->flags & mui_accessHidden) != 0)
        {
            continue;
        }
        if (node->role == mui_roleLabel || node->role == mui_roleImage ||
            node->text[mui_accessLabel] != nullptr)
        {
            JoinTextOf(name, node);
            continue;
        }
        // One named by its content gives its own text, then its inside's.
        if (muiRecordIsNamedByContents(node->role))
        {
            Join(name, node->text[mui_accessValue], node->textLength[mui_accessValue]);
        }
        for (uint32_t k = node->childCount; k > 0 && count < tree->capacity; k--)
        {
            tree->stack[count++] = ChildSlot(tree, held->children[k - 1]);
        }
    }
}

static muiResult AccessTreeGetName(const muiAccessTree* tree, uint64_t id, char* bufferOut,
                                   size_t capacity, size_t* lengthOut)
{
    if (lengthOut != nullptr)
    {
        *lengthOut = 0;
    }
    if (tree == nullptr || lengthOut == nullptr || (bufferOut == nullptr && capacity != 0))
    {
        return mui_errorInvalid;
    }
    Name name = {bufferOut, capacity, 0};
    uint32_t slot = muiHeldSlotOf(tree, id);
    if (slot != 0)
    {
        const muiAccessNode* node = &tree->held[slot - 1].node;
        JoinTextOf(&name, node);
        if (name.length == 0)
        {
            JoinLabellers(&name, tree, node);
        }
        // Named by contents: its own content's text (host content read
        // into its value), then what is inside it.
        if (name.length == 0 && muiRecordIsNamedByContents(node->role))
        {
            Join(&name, node->text[mui_accessValue], node->textLength[mui_accessValue]);
            JoinContents(&name, tree, slot);
        }
    }
    // A name that does not fit is not cut: muiAccessTree_GetName zeroes
    // the buffer.
    if (name.length < capacity)
    {
        bufferOut[name.length] = '\0';
    }
    *lengthOut = name.length;
    return name.length == 0 ? mui_empty : name.length < capacity ? mui_success : mui_errorCapacity;
}

muiResult muiAccessTree_GetName(const muiAccessTree* tree, uint64_t id, char* bufferOut,
                                size_t capacity, size_t* lengthOut)
{
    muiResult result = AccessTreeGetName(tree, id, bufferOut, capacity, lengthOut);
    muiZeroOutputs(result, bufferOut, capacity, 1);
    return result;
}
