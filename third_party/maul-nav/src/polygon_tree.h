// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A tree of a tile's polygon bounds, made when the tile is staged, so
// that a box finds the polygons it meets without visiting the others.

#ifndef MAUL_NAV_SRC_POLYGON_TREE_H
#define MAUL_NAV_SRC_POLYGON_TREE_H

#include "allocator.h"
#include "detail.h"
#include "polymesh.h"

#include "maul-nav/base.h"

#include <stdint.h>

// A node: the bounds of the polygons under it, x and z in the tile's
// cells (its mesh vertices'), y in offset cell heights (its detail
// vertices'), all inclusive. index is the polygon of a leaf, or minus
// the count of nodes in the subtree of a node with children, itself
// included, so that a walk skips it whole.
typedef struct mnavTreeNode
{
    uint16_t low[3];
    uint16_t high[3];
    int32_t index;
} mnavTreeNode;

// The nodes in preorder, the root first: 2n - 1 of them for n polygons,
// none for none. A leaf's bounds are its polygon's exactly.
typedef struct mnavPolygonTree
{
    mnavTreeNode* nodes;
    int32_t nodeCount;
} mnavPolygonTree;

// Builds the tree over a decoded tile's polygons: each node with children
// splits its polygons at the median of their bounds' centers on its
// longest axis, ties by polygon index. Returns mnav_errorCapacity when the
// memory runs out, leaving the tree empty.
MNAV_NODISCARD mnavResult mnavBuildPolygonTree(mnavMemory* memory, const mnavPolyMesh* mesh,
                                               const mnavDetailMesh* detail,
                                               mnavPolygonTree* treeOut);

void mnavReleasePolygonTree(mnavMemory* memory, mnavPolygonTree* tree);

#endif // MAUL_NAV_SRC_POLYGON_TREE_H
