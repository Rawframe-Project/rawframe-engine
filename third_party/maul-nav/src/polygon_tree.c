// SPDX-License-Identifier: MIT AND Zlib
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2009-2010 Mikko Mononen (Detour)
//
// A tree of a tile's polygon bounds, as Detour's bounding volume tree:
// split at the median on the longest axis, stored in preorder with the
// size of each subtree. Detour stores it in the tile; here it is made
// from the polygons when the tile is staged, since nothing derivable is
// stored.
//
// Altered from Detour's DetourNavMeshBuilder.cpp.
// Theirs: the tree itself: the split at the median of the longest axis,
// and the order in which it is stored.
// Ours: C, polygons sorted by their centers with ties by index, by a radix
// sort, and exact bounds.
// Their license is in LICENSES/Zlib-recastnavigation.txt.

#include "polygon_tree.h"

#include "invariant.h"
#include "sort.h"

#include <stddef.h>
#include <stdint.h>

// A range this short is sorted by insertion, which a radix sort's eight
// passes over 256 counts would cost more than.
#define SHORT_RANGE 32

typedef struct Builder
{
    mnavTreeNode* nodes;
    int32_t next;
    // Each polygon's leaf, by polygon index.
    const mnavTreeNode* leaves;
    // The polygons of the ranges being split, each in its low 16 bits.
    uint64_t* keys;
    uint64_t* scratch;
} Builder;

static mnavTreeNode LeafOf(const mnavPolyMesh* mesh, const mnavDetailMesh* detail, int32_t p)
{
    const mnavPolygon* polygon = &mesh->polygons[p];
    const mnavDetailPart* part = &detail->parts[p];
    MNAV_ASSERT(polygon->count >= 3 && part->vertexCount >= polygon->count);
    mnavTreeNode leaf = {{UINT16_MAX, UINT16_MAX, UINT16_MAX}, {0, 0, 0}, p};
    for (int32_t k = 0; k < polygon->count; ++k)
    {
        const mnavMeshVertex* v = &mesh->vertices[polygon->vertices[k]];
        leaf.low[0] = v->x < leaf.low[0] ? v->x : leaf.low[0];
        leaf.high[0] = v->x > leaf.high[0] ? v->x : leaf.high[0];
        leaf.low[2] = v->z < leaf.low[2] ? v->z : leaf.low[2];
        leaf.high[2] = v->z > leaf.high[2] ? v->z : leaf.high[2];
    }
    for (int32_t v = 0; v < part->vertexCount; ++v)
    {
        // A decoded tile's heights are 16-bit.
        int32_t y = detail->vertices[part->firstVertex + v].y;
        MNAV_ASSERT(y >= 0 && y <= UINT16_MAX);
        leaf.low[1] = (uint16_t)(y < leaf.low[1] ? y : leaf.low[1]);
        leaf.high[1] = (uint16_t)(y > leaf.high[1] ? y : leaf.high[1]);
    }
    return leaf;
}

static void SortShort(uint64_t* keys, int32_t count)
{
    for (int32_t i = 1; i < count; ++i)
    {
        uint64_t key = keys[i];
        int32_t j = i;
        for (; j > 0 && keys[j - 1] > key; --j)
        {
            keys[j] = keys[j - 1];
        }
        keys[j] = key;
    }
}

// Builds the subtree over count polygons from keys[first].
static void Build(Builder* b, int32_t first, int32_t count)
{
    mnavTreeNode* node = &b->nodes[b->next];
    int32_t at = b->next;
    b->next += 1;
    if (count == 1)
    {
        *node = b->leaves[b->keys[first] & 0xFFFFu];
        return;
    }
    mnavTreeNode bounds = {{UINT16_MAX, UINT16_MAX, UINT16_MAX}, {0, 0, 0}, 0};
    for (int32_t i = first; i < first + count; ++i)
    {
        const mnavTreeNode* leaf = &b->leaves[b->keys[i] & 0xFFFFu];
        for (int32_t a = 0; a < 3; ++a)
        {
            bounds.low[a] = leaf->low[a] < bounds.low[a] ? leaf->low[a] : bounds.low[a];
            bounds.high[a] = leaf->high[a] > bounds.high[a] ? leaf->high[a] : bounds.high[a];
        }
    }
    // The longest axis, x before y before z on ties.
    int32_t axis = 0;
    for (int32_t a = 1; a < 3; ++a)
    {
        int32_t span = bounds.high[a] - bounds.low[a];
        axis = span > bounds.high[axis] - bounds.low[axis] ? a : axis;
    }
    for (int32_t i = first; i < first + count; ++i)
    {
        uint64_t p = b->keys[i] & 0xFFFFu;
        const mnavTreeNode* leaf = &b->leaves[p];
        uint64_t center = (uint64_t)leaf->low[axis] + leaf->high[axis];
        b->keys[i] = center << 16 | p;
    }
    if (count <= SHORT_RANGE)
    {
        SortShort(&b->keys[first], count);
    }
    else
    {
        // The keys are distinct, since each holds its polygon, so all
        // are kept.
        (void)mnavSortUnique(&b->keys[first], b->scratch, (size_t)count);
    }
    int32_t left = count / 2;
    Build(b, first, left);
    Build(b, first + left, count - left);
    bounds.index = -(b->next - at);
    *node = bounds;
}

mnavResult mnavBuildPolygonTree(mnavMemory* memory, const mnavPolyMesh* mesh,
                                const mnavDetailMesh* detail, mnavPolygonTree* treeOut)
{
    *treeOut = (mnavPolygonTree){0};
    int32_t n = mesh->polygonCount;
    if (n == 0)
    {
        return mnav_success;
    }
    MNAV_ASSERT(n <= UINT16_MAX && detail->partCount == n);
    size_t count = (size_t)n * 2 - 1;
    mnavTreeNode* nodes = nullptr;
    mnavTreeNode* leaves = nullptr;
    uint64_t* keys = nullptr;
    mnavResult result =
        mnavAllocate(memory, count, sizeof(mnavTreeNode), alignof(mnavTreeNode), (void**)&nodes);
    if (result == mnav_success)
    {
        result = mnavAllocate(memory, (size_t)n, sizeof(mnavTreeNode), alignof(mnavTreeNode),
                              (void**)&leaves);
    }
    if (result == mnav_success)
    {
        // The keys and the radix sort's scratch, n of each.
        result =
            mnavAllocate(memory, (size_t)n * 2, sizeof(uint64_t), alignof(uint64_t), (void**)&keys);
    }
    if (result == mnav_success)
    {
        for (int32_t p = 0; p < n; ++p)
        {
            leaves[p] = LeafOf(mesh, detail, p);
            keys[p] = (uint64_t)p;
        }
        Builder b = {nodes, 0, leaves, keys, keys + n};
        Build(&b, 0, n);
        MNAV_ASSERT(b.next == (int32_t)count);
        *treeOut = (mnavPolygonTree){nodes, (int32_t)count};
        nodes = nullptr;
    }
    mnavRelease(memory, keys, (size_t)n * 2, sizeof(uint64_t), alignof(uint64_t));
    mnavRelease(memory, leaves, (size_t)n, sizeof(mnavTreeNode), alignof(mnavTreeNode));
    mnavRelease(memory, nodes, count, sizeof(mnavTreeNode), alignof(mnavTreeNode));
    return result;
}

void mnavReleasePolygonTree(mnavMemory* memory, mnavPolygonTree* tree)
{
    mnavRelease(memory, tree->nodes, (size_t)tree->nodeCount, sizeof(mnavTreeNode),
                alignof(mnavTreeNode));
    *tree = (mnavPolygonTree){0};
}
