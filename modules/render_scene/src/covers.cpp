#include "covers.h"

#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/errors.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rawframe::render_scene {

namespace {

/// How far a path may lie from the pieces that stand for it, in meters: finer
/// than plants show.
constexpr double kStraight = 0.05;

/// How many of a path's points one piece may stand for, so that a long
/// straight one is not gone over again for each of them.
constexpr std::size_t kTogether = 64;

/// How far `at` is from the piece from `from` to `to`.
double apart(const std::array<double, 2>& at, const std::array<double, 2>& from, const std::array<double, 2>& to) {
    const std::array<double, 2> kAlong = {to[0] - from[0], to[1] - from[1]};
    const double kSquare = (kAlong[0] * kAlong[0]) + (kAlong[1] * kAlong[1]);
    const double kPart =
        kSquare > 0
            ? std::clamp((((at[0] - from[0]) * kAlong[0]) + ((at[1] - from[1]) * kAlong[1])) / kSquare, 0.0, 1.0)
            : 0;
    return std::hypot(at[0] - (from[0] + (kAlong[0] * kPart)), at[1] - (from[1] + (kAlong[1] * kPart)));
}

} // namespace

std::vector<std::array<double, 2>> straightened(const std::vector<spline::Point>& path) {
    std::vector<std::array<double, 2>> made;
    if (path.empty()) {
        return made;
    }
    const auto kFlat = [&path](std::size_t at) {
        return std::array<double, 2>{path[at][0], path[at][2]};
    };
    std::size_t from = 0;
    made.push_back(kFlat(0));
    for (std::size_t to = 2; to < path.size(); ++to) {
        bool straight = to - from <= kTogether;
        for (std::size_t at = from + 1; straight && at < to; ++at) {
            straight = apart(kFlat(at), kFlat(from), kFlat(to)) <= kStraight;
        }
        if (!straight) {
            from = to - 1;
            made.push_back(kFlat(from));
        }
    }
    if (path.size() > 1) {
        made.push_back(kFlat(path.size() - 1));
    }
    return made;
}

result::Result<CoverFeed> CoverFeed::create(const schema::SchemaRegistry& registry, const SceneSettings& settings) {
    CoverFeed made;
    for (const SceneCoverDocument& kDocument : settings.coverDocuments) {
        for (const cover::Kind& kKind : kDocument.cover->kinds) {
            for (const cover::Draw& kDraw : kKind.draws) {
                const auto kMaterial = std::ranges::find(settings.materials, kDraw.material, &SceneMaterial::id);
                if (kMaterial != settings.materials.end() && blends(kMaterial->blob)) {
                    return std::unexpected<result::Error>{
                        result::fail(result::ErrorClass::InvalidArgument,
                                     kRenderSceneDomain,
                                     code(RenderSceneError::BadCover),
                                     "a cover's clumps are drawn solid or cut out, never blended")
                            .error()
                            .withContext("name", kKind.name)};
                }
            }
        }
        made.documents_.insert_or_assign(kDocument.id, kDocument.cover);
    }
    if (settings.covers.empty()) {
        return made;
    }
    const auto kFind = [&registry](schema::ComponentTypeId id,
                                   std::size_t size) -> result::Result<schema::ComponentRuntimeId> {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kComponent, registry.find(id));
        if (registry.descriptor(kComponent).size != size) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kRenderSceneDomain,
                                code(RenderSceneError::BadComponents),
                                "a component of a cover is not its module's size");
        }
        return kComponent;
    };
    for (const schema::ComponentTypeId kId : settings.covers) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kCover, kFind(kId, sizeof(Cover)));
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{kCover, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerms, registry));
        made.covers_.push_back(std::move(query));
    }
    const auto kPose = registry.find(physics3d::Pose3D::kComponentTypeId);
    if (!kPose.has_value()) {
        return made;
    }
    for (const schema::ComponentTypeId kId : settings.splinePoints) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kPoint, kFind(kId, sizeof(SplinePoint)));
        const std::array<world::ColumnTerm, 2> kTerms = {world::ColumnTerm{kPoint, world::Access::Read},
                                                         world::ColumnTerm{*kPose, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerms, registry));
        made.points_.push_back(std::move(query));
    }
    for (const auto& [kName, kId] : settings.splines) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kSpline, kFind(kId, sizeof(bool)));
        made.splines_.emplace_back(kName, kSpline);
    }
    return made;
}

void CoverFeed::extract(world::World& world) {
    shown_.clear();
    for (world::ColumnQuery& query : covers_) {
        query.forEachChunk(world, [this](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                Cover cover;
                std::memcpy(&cover, chunk.columns[0] + (row * sizeof(Cover)), sizeof(Cover));
                shown_.push_back(cover);
            }
        });
    }
    named_.clear();
    if (shown_.empty()) {
        return;
    }
    std::map<world::EntityHandle, std::vector<Bend>> found;
    for (world::ColumnQuery& query : points_) {
        query.forEachChunk(world, [&found](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                SplinePoint point;
                physics3d::Pose3D pose;
                std::memcpy(&point, chunk.columns[0] + (row * sizeof(SplinePoint)), sizeof(SplinePoint));
                std::memcpy(&pose, chunk.columns[1] + (row * sizeof(physics3d::Pose3D)), sizeof(pose));
                if (std::isfinite(pose.x) && std::isfinite(pose.y) && std::isfinite(pose.z)) {
                    found[point.spline].push_back(
                        {.index = point.index, .entity = chunk.entities[row], .at = {pose.x, pose.y, pose.z}});
                }
            }
        });
    }
    std::erase_if(paths_, [&found](const auto& path) {
        return !found.contains(path.first);
    });
    for (auto& [kSpline, points] : found) {
        for (std::size_t at = 0; at < splines_.size(); ++at) {
            if (world.getErased(kSpline, splines_[at].second) != nullptr) {
                named_[kSpline].push_back(at);
            }
        }
        std::ranges::sort(points, {}, [](const Bend& bend) {
            return std::pair{bend.index, bend.entity};
        });
        Path& path = paths_[kSpline];
        if (path.points == points) {
            continue;
        }
        path.points = std::move(points);
        path.lines.clear();
        // A client may have only the points near it: those next to one
        // another make a line, and nothing joins the rest. Nor is a closed
        // spline's last point joined to its first, since nothing here says
        // whether these are all it has.
        for (std::size_t from = 0; from < path.points.size();) {
            std::size_t to = from + 1;
            while (to < path.points.size() && path.points[to].index <= path.points[to - 1].index + 1) {
                ++to;
            }
            spline::Spline made;
            for (std::size_t at = from; at < to; ++at) {
                made.points.push_back(path.points[at].at);
            }
            const spline::Walk kWalk = spline::walk(made);
            path.lines.push_back(straightened(kWalk.points.empty() ? made.points : kWalk.points));
            from = to;
        }
    }
}

void CoverFeed::into(const std::map<std::uint64_t, std::uint32_t>& materials,
                     const SceneLimits& limits,
                     SceneFrame& frame) const {
    // By the documents' identities, so every client shows the same ones.
    std::map<std::uint64_t, float> shown;
    for (const Cover& kShown : shown_) {
        const float kDensity = std::isfinite(kShown.thinned) ? 1 - std::clamp(kShown.thinned, 0.0F, 1.0F) : 0;
        if (kDensity <= 0 || kShown.cover == 0) {
            continue;
        }
        if (!documents_.contains(kShown.cover)) {
            ++frame.unknownCovers;
            continue;
        }
        float& density = shown[kShown.cover];
        density = std::max(density, kDensity);
    }
    // A piece of a line that reaches where its cover grows.
    struct Piece {
        double away = 0;
        const std::vector<std::array<double, 2>>* line = nullptr;
        std::size_t from = 0;
        double meters = 0;
        std::size_t order = 0;
        std::size_t cover = 0;
    };
    std::vector<Piece> pieces;
    const std::array<double, 2> kEye = {frame.eye[0], frame.eye[2]};
    for (const auto& [kIdentity, kDensity] : shown) {
        if (frame.covers.size() == limits.maximumCovers) {
            ++frame.coversOverLimit;
            continue;
        }
        SceneCover& made = frame.covers.emplace_back();
        made.cover = documents_.at(kIdentity);
        made.density = kDensity;
        const double kGrows = made.cover->rings.empty() ? 0 : made.cover->rings.back().to;
        for (const cover::Clear& kClear : made.cover->clears) {
            for (const auto& [kSpline, kNames] : named_) {
                if (std::ranges::none_of(kNames, [&](std::size_t at) {
                        return splines_[at].first == kClear.spline;
                    })) {
                    continue;
                }
                for (const std::vector<std::array<double, 2>>& kLine : paths_.at(kSpline).lines) {
                    for (std::size_t from = 0; from == 0 || from + 1 < kLine.size(); ++from) {
                        const double kAway =
                            apart(kEye, kLine[from], kLine[std::min(from + 1, kLine.size() - 1)]) - kClear.meters;
                        if (kAway <= kGrows) {
                            pieces.push_back({.away = kAway,
                                              .line = &kLine,
                                              .from = from,
                                              .meters = kClear.meters,
                                              .order = pieces.size(),
                                              .cover = frame.covers.size() - 1});
                        }
                    }
                }
            }
        }
        for (const cover::Kind& kKind : made.cover->kinds) {
            for (const cover::Draw& kDraw : kKind.draws) {
                if (const auto kPlace = materials.find(kDraw.material); kPlace != materials.end()) {
                    made.materials.insert(*kPlace);
                } else {
                    ++frame.unknownMaterials;
                }
            }
        }
    }
    if (pieces.size() > limits.maximumClearedPieces) {
        frame.clearedOverLimit = pieces.size() - limits.maximumClearedPieces;
        std::ranges::sort(pieces, {}, [](const Piece& piece) {
            return std::pair{piece.away, piece.order};
        });
        pieces.resize(limits.maximumClearedPieces);
        std::ranges::sort(pieces, {}, &Piece::order);
    }
    // Those that follow one another are one line again.
    const Piece* before = nullptr;
    for (const Piece& kPiece : pieces) {
        std::vector<cover::Cleared>& clears = frame.covers[kPiece.cover].clears;
        if (before == nullptr || before->order + 1 != kPiece.order || before->line != kPiece.line ||
            before->cover != kPiece.cover || before->from + 1 != kPiece.from) {
            clears.push_back({.points = {(*kPiece.line)[kPiece.from]}, .meters = kPiece.meters});
        }
        if (kPiece.from + 1 < kPiece.line->size()) {
            clears.back().points.push_back((*kPiece.line)[kPiece.from + 1]);
        }
        before = &kPiece;
    }
}

} // namespace rawframe::render_scene
