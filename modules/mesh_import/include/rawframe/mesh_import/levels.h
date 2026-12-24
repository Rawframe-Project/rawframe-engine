#pragma once

// The coarser levels of a mesh, made when it is cooked and drawn in its place
// where it is small on the picture. Import tooling only, as the importer is.

#include "rawframe/mesh/mesh.h"

namespace rawframe::mesh_import {

/// Gives `mesh`, a valid one, its levels in place of any it has: over the
/// same vertices, the first at most a thousandth of the mesh's extent off its
/// surface and each after it at most twice as far as the one before could be,
/// so that one serves for each doubling of the distance. A level that would
/// spare less than a quarter of the triangles, or keep none, is left out, and
/// so is one past the limits.
///
/// - Where two parts meet they keep the very same edge, so no light shows
///   through between them.
/// - The normals, the coordinates, the colors and the values a vertex count
///   beside the surface: a triangle is not spared where the picture on it
///   would slip by more than the surface may.
/// - Nothing is left out for being small: each piece that hangs together, a
///   leaf of a crown or a bird of a flock, is simplified by itself and stays.
/// - A level's error is measured: no vertex of the mesh is further from the
///   level's surface. The simplifier's own tells how far the surface left its
///   planes, and a wing that grows shorter leaves none.
/// - A skinned mesh gets none: how it bends is not known here. Nor does one of
///   fewer than 128 triangles, which has nothing to spare.
///
/// The same bits on every platform.
void addLevels(mesh::Mesh& mesh, const mesh::MeshLimits& limits = {});

} // namespace rawframe::mesh_import
