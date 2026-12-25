#include "geometry.h"

#include "rawframe/base/elementary.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace rawframe::physics3d {

namespace {

/// Adds a point of the body's own frame, turned and moved into the World.
void addPoint(StaticGeometry& into, const m3Transform& frame, Turned local) {
    const Turned kWorld = toWorld(frame, local);
    into.vertices.push_back({kWorld.x, kWorld.y, kWorld.z});
}

/// A box of half sides `x`, `y`, and `z`: its eight corners, then its six
/// faces wound outward.
void addBox(StaticGeometry& into, const m3Transform& frame, double x, double y, double z) {
    const auto kFirst = static_cast<std::int32_t>(into.vertices.size());
    for (int corner = 0; corner < 8; ++corner) {
        addPoint(
            into, frame, Turned{(corner & 1) != 0 ? x : -x, (corner & 2) != 0 ? y : -y, (corner & 4) != 0 ? z : -z});
    }
    constexpr std::array<std::int32_t, 36> kFaces = {2, 6, 7, 2, 7, 3, 0, 1, 5, 0, 5, 4, 4, 5, 7, 4, 7, 6,
                                                     0, 2, 3, 0, 3, 1, 1, 3, 7, 1, 7, 5, 0, 4, 6, 0, 6, 2};
    for (const std::int32_t kCorner : kFaces) {
        into.indices.push_back(kFirst + kCorner);
    }
}

/// An upright prism of `sides` round a cylinder of `radius` and half height
/// `half`, as the physics makes it: its rim's points, top then bottom, its
/// caps fanned and its sides, wound outward.
void addPrism(StaticGeometry& into, const m3Transform& frame, double radius, double half, std::int32_t sides) {
    const auto kFirst = static_cast<std::int32_t>(into.vertices.size());
    for (const double kY : {half, -half}) {
        for (std::int32_t side = 0; side < sides; ++side) {
            const double kAngle = 2 * std::numbers::pi * side / sides;
            const base::SineCosine kTurn = base::sinCos(kAngle);
            addPoint(into, frame, Turned{radius * kTurn.cosine, kY, radius * kTurn.sine});
        }
    }
    for (std::int32_t side = 1; side + 1 < sides; ++side) {
        // Seen from above the top runs clockwise in X and Z, which is
        // counterclockwise seen from +Y with Z toward the viewer.
        into.indices.insert(into.indices.end(), {kFirst, kFirst + side + 1, kFirst + side});
        into.indices.insert(into.indices.end(), {kFirst + sides, kFirst + sides + side, kFirst + sides + side + 1});
    }
    for (std::int32_t side = 0; side < sides; ++side) {
        const std::int32_t kNext = (side + 1) % sides;
        into.indices.insert(into.indices.end(), {kFirst + side, kFirst + kNext, kFirst + sides + kNext});
        into.indices.insert(into.indices.end(), {kFirst + side, kFirst + sides + kNext, kFirst + sides + side});
    }
}

/// A stand's trunk with a side in each of eight directions: a post up to its
/// top, closed flat, since nobody stands on one; or a dome in three rings up
/// to its crown, which one may walk over where it is no steeper than ground.
void addPost(StaticGeometry& into, const m3Transform& frame, const PreparedMesh::Post& post) {
    constexpr std::int32_t kSides = 8;
    constexpr double kHalf = std::numbers::sqrt3 / 2;
    struct Ring {
        double y = 0;
        double radius = 0;
    };
    const double kRadius = post.radius;
    const double kTop = post.top.y;
    std::array<Ring, 3> rings = {
        {{kTop, kRadius}, {kTop + (kRadius / 2), kRadius * kHalf}, {kTop + (kRadius * kHalf), kRadius / 2}}};
    const bool kDome = post.low.y == post.top.y;
    if (!kDome) {
        rings = {{{post.low.y, kRadius}, {kTop + kRadius, kRadius}, {}}};
    }
    const std::int32_t kRings = kDome ? 3 : 2;
    const auto kFirst = static_cast<std::int32_t>(into.vertices.size());
    for (std::int32_t ring = 0; ring < kRings; ++ring) {
        const Ring& kRing = rings[static_cast<std::size_t>(ring)];
        for (std::int32_t side = 0; side < kSides; ++side) {
            const base::SineCosine kTurn = base::sinCos(2 * std::numbers::pi * side / kSides);
            addPoint(
                into,
                frame,
                Turned{post.top.x + (kRing.radius * kTurn.cosine), kRing.y, post.top.z + (kRing.radius * kTurn.sine)});
        }
    }
    const std::int32_t kCrown = kFirst + (kRings * kSides);
    addPoint(into, frame, Turned{post.top.x, kTop + kRadius, post.top.z});
    for (std::int32_t side = 0; side < kSides; ++side) {
        const std::int32_t kNext = (side + 1) % kSides;
        for (std::int32_t ring = 0; ring + 1 < kRings; ++ring) {
            const std::int32_t kLow = kFirst + (ring * kSides);
            const std::int32_t kHigh = kLow + kSides;
            into.indices.insert(into.indices.end(), {kHigh + side, kHigh + kNext, kLow + kNext});
            into.indices.insert(into.indices.end(), {kHigh + side, kLow + kNext, kLow + side});
        }
        into.indices.insert(into.indices.end(), {kCrown, kCrown - kSides + kNext, kCrown - kSides + side});
    }
}

/// A ground's height field: its samples, then the triangles of its cells but
/// the holes, as the physics splits them.
void addField(StaticGeometry& into, const m3Transform& frame, const PreparedMesh::Field& field) {
    const auto kFirst = static_cast<std::int32_t>(into.vertices.size());
    const auto kColumns = static_cast<std::uint32_t>(field.columns);
    const auto kRows = static_cast<std::uint32_t>(field.rows);
    for (std::uint32_t row = 0; row < kRows; ++row) {
        for (std::uint32_t column = 0; column < kColumns; ++column) {
            addPoint(into,
                     frame,
                     Turned{double{field.at.x} + (double{field.cell} * column),
                            field.heights[(std::size_t{row} * kColumns) + column],
                            double{field.at.z} + (double{field.cell} * row)});
        }
    }
    for (std::uint32_t row = 0; row + 1 < kRows; ++row) {
        for (std::uint32_t column = 0; column + 1 < kColumns; ++column) {
            if (!field.cells.empty() &&
                field.cells[(std::size_t{row} * (kColumns - 1)) + column] == M3_HEIGHTFIELD_HOLE) {
                continue;
            }
            for (const std::uint32_t kCorner : terrain::cellCorners(column, row, kColumns)) {
                into.indices.push_back(kFirst + static_cast<std::int32_t>((row * kColumns) + column + kCorner));
            }
        }
    }
}

} // namespace

void appendStatic(const std::map<world::EntityHandle, Mapped>& mapped,
                  const std::map<std::uint64_t, PreparedMesh>& meshes,
                  StaticGeometry& into) {
    for (const auto& [kEntity, kMapped] : mapped) {
        const Body3D& kBody = kMapped.made;
        if (kMapped.refused || kBody.motion != static_cast<std::uint8_t>(physics::Motion::Static) || kBody.sensor) {
            continue;
        }
        m3Transform frame = transformOf(kMapped.pose);
        // What stands in a stand is upright however its entity is turned.
        if (kMapped.upright) {
            frame.q = m3Quat{0, 0, 0, 1};
        }
        const auto kFirstVertex = into.vertices.size();
        const auto kFirstIndex = static_cast<std::uint32_t>(into.indices.size());
        const double kWidth = kBody.width;
        const double kHeight = kBody.height;
        const double kDepth = kBody.depth;
        switch (static_cast<Shape>(kBody.shape)) {
        case Shape::Box:
            addBox(into, frame, kWidth, kHeight, kDepth);
            break;
        case Shape::Sphere:
            addBox(into, frame, kWidth, kWidth, kWidth);
            break;
        case Shape::Capsule:
            addBox(into, frame, kWidth, kHeight + kWidth, kWidth);
            break;
        case Shape::Cylinder:
            addPrism(into, frame, kWidth, kHeight, kCylinderSides);
            break;
        case Shape::Mesh:
            if (const auto kMesh = meshes.find(kMapped.mesh); kMesh != meshes.end()) {
                for (const PreparedMesh::Field& kField : kMesh->second.fields) {
                    addField(into, frame, kField);
                }
                for (const PreparedMesh::Piece& kPiece : kMesh->second.pieces) {
                    const auto kBase = static_cast<std::int32_t>(into.vertices.size());
                    for (const m3Vec3& kVertex : kPiece.vertices) {
                        addPoint(into, frame, Turned{kVertex.x, kVertex.y, kVertex.z});
                    }
                    for (const std::uint16_t kIndex : kPiece.indices) {
                        into.indices.push_back(kBase + kIndex);
                    }
                }
                for (const PreparedMesh::Post& kPost : kMesh->second.posts) {
                    addPost(into, frame, kPost);
                }
            }
            break;
        }
        if (into.vertices.size() == kFirstVertex) {
            continue;
        }
        StaticShape shape{.entity = kEntity,
                          .firstIndex = kFirstIndex,
                          .indexCount = static_cast<std::uint32_t>(into.indices.size()) - kFirstIndex,
                          .low = into.vertices[kFirstVertex],
                          .high = into.vertices[kFirstVertex]};
        for (std::size_t at = kFirstVertex; at < into.vertices.size(); ++at) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                shape.low[axis] = std::min(shape.low[axis], into.vertices[at][axis]);
                shape.high[axis] = std::max(shape.high[axis], into.vertices[at][axis]);
            }
        }
        into.shapes.push_back(shape);
    }
}

} // namespace rawframe::physics3d
