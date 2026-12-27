#pragma once

// The pieces of a mesh, cut when it is cooked: what of it is out of sight is
// left out by them, and what is small on the picture is drawn with fewer
// triangles. Import tooling only, as the importer is.

#include "rawframe/mesh/mesh.h"

namespace rawframe::mesh_import {

/// Cuts each part of `mesh`, a valid one, into pieces in place of any it has:
/// halved until none has more than 2048 triangles, and over each two halves a
/// piece with no more than half as many triangles as they have, or three
/// quarters where half would be too far off. Over a whole part they go on for
/// as long as each spares a quarter. With `simplified`
/// false there are the finest alone, which are the mesh's own triangles. The
/// indices of a part change their order; its triangles are the same.
///
/// - Where a piece meets another of its part, or two parts meet, each keeps the
///   very same edge, so no light shows through between them.
/// - The normals, the coordinates, the colors and the values a vertex count
///   beside the surface: a triangle is not spared where the picture on it
///   would slip by more than the surface may.
/// - Nothing is left out for being small: each body that hangs together, a
///   leaf of a crown or a bird of a flock, is simplified by itself and stays.
///   Where none of them has a triangle to spare, no piece is made over them.
/// - A piece's error is measured: no vertex of the mesh there is further from
///   the piece's surface. The simplifier's own tells how far the surface left
///   its planes, and a wing that grows shorter leaves none.
/// - A skinned mesh gets none: how it bends is not known here. Nor does one of
///   fewer than 128 triangles, which has nothing to spare, or one whose pieces
///   would be past the limits.
///
/// The same bits on every platform.
void addPieces(mesh::Mesh& mesh, bool simplified = true, const mesh::MeshLimits& limits = {});

} // namespace rawframe::mesh_import
