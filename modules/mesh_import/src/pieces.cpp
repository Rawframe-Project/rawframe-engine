#include "rawframe/mesh_import/pieces.h"

#include "meshoptimizer.h"
#include "rawframe/base/half.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numeric>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace rawframe::mesh_import {

namespace {

/// The most triangles a finest piece has. Fewer cost more draws than they spare
/// triangles on the devices of today.
constexpr std::size_t kMost = 2048;
/// The least error that is asked of a piece over others, as a share of its own
/// extent, and how many times it is doubled.
constexpr float kFinest = 1.0F / 1024;
constexpr int kDoublings = 8;
/// The fewest triangles a mesh with pieces has. Fewer cost a device no more
/// than the draw itself, and such a mesh is often a sheet that lies a hair
/// before another mesh, a sign on a wall: moved by less than anyone sees, it
/// would be gone behind it.
constexpr std::size_t kFewest = 128;
/// How often a body is simplified to an error, each time asking for half of
/// the time before, until it is as near as was asked for.
constexpr int kTries = 4;

/// The largest side of a box.
float extentOf(const mesh::Bounds& bounds) noexcept {
    float most = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        most = std::max(most, bounds.high[axis] - bounds.low[axis]);
    }
    return most;
}

float dot(const mesh::Vector3& left, const mesh::Vector3& right) noexcept {
    return (left[0] * right[0]) + (left[1] * right[1]) + (left[2] * right[2]);
}

/// Whether two vertices at one place are painted alike: by the texture's place
/// and the side it is seen from, which a mirrored one turns, their colors and
/// their values, whatever their normals are.
bool paintedAlike(const mesh::Mesh& mesh, std::uint32_t one, std::uint32_t other) noexcept {
    return mesh.shading[one].uv == mesh.shading[other].uv &&
           mesh::tangentOf(mesh.shading[one])[3] == mesh::tangentOf(mesh.shading[other])[3] &&
           (mesh.colors.empty() || mesh.colors[one] == mesh.colors[other]) &&
           std::ranges::all_of(mesh.values, [&](const std::vector<mesh::Values>& set) {
               return set.empty() || set[one] == set[other];
           });
}

/// The vertices at one place that are painted alike, and are one to the
/// simplifier: it may cross the crease between them. Where the paint breaks it
/// may not: a triangle across such a border would show all that lies between
/// its two sides in the texture, which in a palette is any color at all.
class Joined {
public:
    explicit Joined(const mesh::Mesh& mesh)
        : first_(mesh.positions.size()), begins_(mesh.positions.size() + 1, 0), all_(mesh.positions.size()) {
        std::iota(first_.begin(), first_.end(), 0U);
        std::vector<std::uint32_t> order = first_;
        std::ranges::sort(order, [&](std::uint32_t left, std::uint32_t right) {
            return std::tie(mesh.positions[left], mesh.shading[left].uv, left) <
                   std::tie(mesh.positions[right], mesh.shading[right].uv, right);
        });
        for (std::size_t begin = 0, at = 0; at < order.size(); ++at) {
            if (mesh.positions[order[at]] != mesh.positions[order[begin]] ||
                mesh.shading[order[at]].uv != mesh.shading[order[begin]].uv) {
                begin = at;
            }
            for (std::size_t before = begin; before < at; ++before) {
                if (paintedAlike(mesh, order[before], order[at])) {
                    first_[order[at]] = first_[order[before]];
                    break;
                }
            }
        }
        for (const std::uint32_t kFirst : first_) {
            ++begins_[kFirst + 1];
        }
        std::partial_sum(begins_.begin(), begins_.end(), begins_.begin());
        std::vector<std::uint32_t> next(begins_.begin(), begins_.end() - 1);
        for (std::uint32_t vertex = 0; vertex < first_.size(); ++vertex) {
            all_[next[first_[vertex]]++] = vertex;
        }
    }

    /// The one that stands for a vertex.
    [[nodiscard]] std::uint32_t firstOf(std::uint32_t vertex) const noexcept {
        return first_[vertex];
    }

    /// All a first one stands for.
    [[nodiscard]] std::span<const std::uint32_t> of(std::uint32_t first) const noexcept {
        return std::span{all_}.subspan(begins_[first], begins_[first + 1] - begins_[first]);
    }

private:
    std::vector<std::uint32_t> first_;
    std::vector<std::uint32_t> begins_;
    std::vector<std::uint32_t> all_;
};

/// What the vertices have besides their place, a row each, and how much each
/// of its numbers weighs in a part `extent` large, in shares of that extent.
class Attributes {
public:
    Attributes(const mesh::Mesh& mesh, const Joined& joined) : vertices_(mesh.positions.size()) {
        // Joined vertices have the mean of their normals.
        std::vector<mesh::Vector3> normals(vertices_);
        for (std::uint32_t vertex = 0; vertex < vertices_; ++vertex) {
            const mesh::Vector3 kNormal = mesh::normalOf(mesh.shading[vertex]);
            mesh::Vector3& sum = normals[joined.firstOf(vertex)];
            sum = {sum[0] + kNormal[0], sum[1] + kNormal[1], sum[2] + kNormal[2]};
        }
        for (mesh::Vector3& normal : normals) {
            const float kLength = std::sqrt(dot(normal, normal));
            if (kLength > 0) {
                normal = {normal[0] / kLength, normal[1] / kLength, normal[2] / kLength};
            }
        }
        add(3, 1, [&](std::size_t vertex, std::size_t axis) {
            return normals[vertex][axis];
        });
        coordinates_ = weights_.size();
        add(2, 0, [&](std::size_t vertex, std::size_t axis) {
            return mesh.shading[vertex].uv[axis];
        });
        if (!mesh.colors.empty()) {
            add(4, 1, [&](std::size_t vertex, std::size_t channel) {
                return static_cast<float>((mesh.colors[vertex] >> (8 * channel)) & 0xFFU) / 255.0F;
            });
        }
        // What the values mean only their material knows: each counts by the
        // way it covers, from its least to its most.
        for (const std::vector<mesh::Values>& kSet : mesh.values) {
            if (kSet.empty()) {
                continue;
            }
            for (std::size_t each = 0; each < 4; ++each) {
                const auto kValue = [&](std::size_t vertex, std::size_t /*one*/) {
                    return base::floatOf(kSet[vertex][each]);
                };
                float low = kValue(0, 0);
                float high = low;
                for (std::size_t vertex = 1; vertex < vertices_; ++vertex) {
                    low = std::min(low, kValue(vertex, 0));
                    high = std::max(high, kValue(vertex, 0));
                }
                if (high > low) {
                    add(1, 1 / (high - low), kValue);
                }
            }
        }
        rows_.resize(vertices_ * weights_.size());
        for (std::size_t column = 0; column < columns_.size(); ++column) {
            for (std::size_t vertex = 0; vertex < vertices_; ++vertex) {
                rows_[(vertex * columns_.size()) + column] = columns_[column][vertex];
            }
        }
        columns_.clear();
    }

    /// The weights for triangles `extent` wide, whose texture slips as far as
    /// their surface moves for the same error.
    [[nodiscard]] std::vector<float> weightsFor(float uvPerMeter, float extent) const {
        std::vector<float> made = weights_;
        const float kAcross = uvPerMeter * extent;
        if (kAcross > 0) {
            made[coordinates_] = 1 / kAcross;
            made[coordinates_ + 1] = 1 / kAcross;
        }
        return made;
    }

    [[nodiscard]] const std::vector<float>& rows() const noexcept {
        return rows_;
    }

private:
    template <typename Value> void add(std::size_t count, float weight, const Value& value) {
        for (std::size_t at = 0; at < count; ++at) {
            std::vector<float>& column = columns_.emplace_back(vertices_);
            for (std::size_t vertex = 0; vertex < vertices_; ++vertex) {
                column[vertex] = value(vertex, at);
            }
            weights_.push_back(weight);
        }
    }

    std::size_t vertices_ = 0;
    std::size_t coordinates_ = 0;
    std::vector<std::vector<float>> columns_;
    std::vector<float> weights_;
    std::vector<float> rows_;
};

/// A mark for each vertex: held where another part has one at the same place.
std::vector<unsigned char> heldOf(const mesh::Mesh& mesh) {
    struct Use {
        mesh::Vector3 position{};
        std::uint32_t part = 0;
        std::uint32_t vertex = 0;
    };
    std::vector<Use> uses;
    std::vector<unsigned char> held(mesh.positions.size(), 0);
    if (mesh.parts.size() < 2) {
        return held;
    }
    uses.reserve(mesh.indices.size());
    for (std::uint32_t part = 0; part < mesh.parts.size(); ++part) {
        const mesh::Part& kPart = mesh.parts[part];
        for (const std::uint32_t kVertex : std::span{mesh.indices}.subspan(kPart.firstIndex, kPart.indexCount)) {
            uses.push_back({.position = mesh.positions[kVertex], .part = part, .vertex = kVertex});
        }
    }
    std::ranges::sort(uses, [](const Use& left, const Use& right) {
        return std::tie(left.position, left.part, left.vertex) < std::tie(right.position, right.part, right.vertex);
    });
    for (std::size_t first = 0; first < uses.size();) {
        std::size_t last = first;
        while (last + 1 < uses.size() && uses[last + 1].position == uses[first].position) {
            ++last;
        }
        if (uses[first].part != uses[last].part) {
            for (std::size_t at = first; at <= last; ++at) {
                held[uses[at].vertex] = meshopt_SimplifyVertex_Lock;
            }
        }
        first = last + 1;
    }
    return held;
}

using Triangle = std::array<mesh::Vector3, 3>;

mesh::Vector3 less(const mesh::Vector3& left, const mesh::Vector3& right) noexcept {
    return {left[0] - right[0], left[1] - right[1], left[2] - right[2]};
}

/// The square of how far `place` is from an edge.
float awayFromEdge(const mesh::Vector3& place, const mesh::Vector3& from, const mesh::Vector3& to) noexcept {
    const mesh::Vector3 kAlong = less(to, from);
    const mesh::Vector3 kPlace = less(place, from);
    const float kLength = dot(kAlong, kAlong);
    const float kShare = kLength > 0 ? std::clamp(dot(kPlace, kAlong) / kLength, 0.0F, 1.0F) : 0.0F;
    const mesh::Vector3 kLeft = {
        kPlace[0] - (kShare * kAlong[0]), kPlace[1] - (kShare * kAlong[1]), kPlace[2] - (kShare * kAlong[2])};
    return dot(kLeft, kLeft);
}

/// The square of how far `place` is from a triangle.
float awayFrom(const mesh::Vector3& place, const Triangle& triangle) noexcept {
    const mesh::Vector3 kFirst = less(triangle[1], triangle[0]);
    const mesh::Vector3 kSecond = less(triangle[2], triangle[0]);
    const mesh::Vector3 kPlace = less(place, triangle[0]);
    const float kFirsts = dot(kFirst, kFirst);
    const float kBoth = dot(kFirst, kSecond);
    const float kSeconds = dot(kSecond, kSecond);
    const float kWhole = (kFirsts * kSeconds) - (kBoth * kBoth);
    if (kWhole > 0) {
        // Above its inside it is as far as from its plane.
        const float kOne = ((kSeconds * dot(kPlace, kFirst)) - (kBoth * dot(kPlace, kSecond))) / kWhole;
        const float kOther = ((kFirsts * dot(kPlace, kSecond)) - (kBoth * dot(kPlace, kFirst))) / kWhole;
        if (kOne >= 0 && kOther >= 0 && kOne + kOther <= 1) {
            const mesh::Vector3 kLeft = {kPlace[0] - (kOne * kFirst[0]) - (kOther * kSecond[0]),
                                         kPlace[1] - (kOne * kFirst[1]) - (kOther * kSecond[1]),
                                         kPlace[2] - (kOne * kFirst[2]) - (kOther * kSecond[2])};
            return dot(kLeft, kLeft);
        }
    }
    return std::min({awayFromEdge(place, triangle[0], triangle[1]),
                     awayFromEdge(place, triangle[1], triangle[2]),
                     awayFromEdge(place, triangle[2], triangle[0])});
}

/// Triangles in a tree of boxes, to ask how far a place is from the nearest.
class Surface {
public:
    explicit Surface(std::vector<Triangle> triangles) : triangles_(std::move(triangles)) {
        boxes_.reserve(triangles_.size());
        split(0, triangles_.size());
    }

    /// The square of how far `place` is from the surface, or, once it is
    /// known to be no further than `enough`, a square of no more than that.
    [[nodiscard]] float away(const mesh::Vector3& place, float enough) {
        float nearest = std::numeric_limits<float>::infinity();
        waiting_.assign(1, 0);
        while (!waiting_.empty() && nearest > enough) {
            const Box& kBox = boxes_[waiting_.back()];
            waiting_.pop_back();
            if (outside(kBox, place) >= nearest) {
                continue;
            }
            if (kBox.second == 0) {
                for (std::uint32_t at = kBox.first; at < kBox.last; ++at) {
                    nearest = std::min(nearest, awayFrom(place, triangles_[at]));
                }
                continue;
            }
            const auto kNext = static_cast<std::uint32_t>(&kBox - boxes_.data()) + 1;
            const bool kNearer = outside(boxes_[kNext], place) <= outside(boxes_[kBox.second], place);
            waiting_.push_back(kNearer ? kBox.second : kNext);
            waiting_.push_back(kNearer ? kNext : kBox.second);
        }
        return nearest;
    }

private:
    struct Box {
        mesh::Bounds bounds;
        std::uint32_t first = 0;
        std::uint32_t last = 0;
        /// The second of its halves; the first is the box after it. Nought:
        /// it holds triangles.
        std::uint32_t second = 0;
    };

    static float outside(const Box& box, const mesh::Vector3& place) noexcept {
        float sum = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float kPast =
                std::max({box.bounds.low[axis] - place[axis], place[axis] - box.bounds.high[axis], 0.0F});
            sum += kPast * kPast;
        }
        return sum;
    }

    std::uint32_t split(std::size_t first, std::size_t last) {
        const auto kAt = static_cast<std::uint32_t>(boxes_.size());
        Box box{.bounds = {.low = triangles_[first][0], .high = triangles_[first][0]},
                .first = static_cast<std::uint32_t>(first),
                .last = static_cast<std::uint32_t>(last)};
        for (std::size_t at = first; at < last; ++at) {
            for (const mesh::Vector3& kCorner : triangles_[at]) {
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    box.bounds.low[axis] = std::min(box.bounds.low[axis], kCorner[axis]);
                    box.bounds.high[axis] = std::max(box.bounds.high[axis], kCorner[axis]);
                }
            }
        }
        boxes_.push_back(box);
        if (last - first > 4) {
            std::size_t longest = 0;
            for (std::size_t axis = 1; axis < 3; ++axis) {
                if (box.bounds.high[axis] - box.bounds.low[axis] > box.bounds.high[longest] - box.bounds.low[longest]) {
                    longest = axis;
                }
            }
            std::sort(triangles_.begin() + static_cast<std::ptrdiff_t>(first),
                      triangles_.begin() + static_cast<std::ptrdiff_t>(last),
                      [longest](const Triangle& left, const Triangle& right) {
                          const float kLeft = left[0][longest] + left[1][longest] + left[2][longest];
                          const float kRight = right[0][longest] + right[1][longest] + right[2][longest];
                          return std::tie(kLeft, left) < std::tie(kRight, right);
                      });
            const std::size_t kHalf = first + ((last - first) / 2);
            split(first, kHalf);
            boxes_[kAt].second = split(kHalf, last);
        }
        return kAt;
    }

    std::vector<Triangle> triangles_;
    std::vector<Box> boxes_;
    /// The boxes yet to be looked into.
    std::vector<std::uint32_t> waiting_;
};

/// Triangles that hang together, a bird of a flock: their own indices, and
/// those that are left of them.
struct Body {
    std::vector<std::uint32_t> whole;
    std::vector<std::uint32_t> left;
    /// How far those are from the whole.
    float error = 0;
};

/// The bodies of some triangles, in the order their first ones have.
std::vector<Body> bodiesOf(const mesh::Mesh& mesh, std::span<const std::uint32_t> triangles) {
    const std::span<const std::uint32_t> kIndices = triangles;
    // Each corner is one of its place's, however many vertices are there.
    std::vector<std::uint32_t> corners(kIndices.size());
    std::iota(corners.begin(), corners.end(), 0U);
    std::ranges::sort(corners, [&](std::uint32_t left, std::uint32_t right) {
        return std::tie(mesh.positions[kIndices[left]], left) < std::tie(mesh.positions[kIndices[right]], right);
    });
    std::vector<std::uint32_t> of(kIndices.size() / 3);
    std::iota(of.begin(), of.end(), 0U);
    const auto kFirstOf = [&of](std::uint32_t triangle) {
        while (of[triangle] != triangle) {
            of[triangle] = of[of[triangle]];
            triangle = of[triangle];
        }
        return triangle;
    };
    for (std::size_t at = 1; at < corners.size(); ++at) {
        if (mesh.positions[kIndices[corners[at]]] == mesh.positions[kIndices[corners[at - 1]]]) {
            const std::uint32_t kOne = kFirstOf(corners[at] / 3);
            const std::uint32_t kOther = kFirstOf(corners[at - 1] / 3);
            of[std::max(kOne, kOther)] = std::min(kOne, kOther);
        }
    }
    std::vector<Body> bodies;
    std::vector<std::size_t> placed(of.size());
    for (std::uint32_t triangle = 0; triangle < of.size(); ++triangle) {
        const std::uint32_t kFirst = kFirstOf(triangle);
        if (kFirst == triangle) {
            placed[triangle] = bodies.size();
            bodies.emplace_back();
        }
        std::vector<std::uint32_t>& whole = bodies[placed[kFirst]].whole;
        const auto kCorners = kIndices.subspan(std::size_t{triangle} * 3, 3);
        whole.insert(whole.end(), kCorners.begin(), kCorners.end());
    }
    for (Body& body : bodies) {
        body.left = body.whole;
    }
    return bodies;
}

/// How far a body's furthest vertex is from its triangles that are left, or
/// `least` if none is further. The simplifier tells how far the surface moved
/// off its planes: a wing that grows shorter within its own plane is no error
/// to it, and is seen.
float furthestFrom(const mesh::Mesh& mesh,
                   std::span<const std::uint32_t> whole,
                   std::span<const std::uint32_t> left,
                   float least) {
    std::vector<Triangle> triangles(left.size() / 3);
    for (std::size_t at = 0; at < left.size(); ++at) {
        triangles[at / 3][at % 3] = mesh.positions[left[at]];
    }
    Surface surface{std::move(triangles)};
    float furthest = least * least;
    for (const std::uint32_t kVertex : whole) {
        furthest = std::max(furthest, surface.away(mesh.positions[kVertex], furthest));
    }
    return std::max(least, std::sqrt(furthest));
}

/// Gives each corner, of those joined at its place, the vertex whose normal is
/// nearest to its triangle's: at a crease each face has its own side's.
void dividedAgain(const mesh::Mesh& mesh, const Joined& joined, std::vector<std::uint32_t>& indices) {
    for (std::size_t at = 0; at + 2 < indices.size(); at += 3) {
        const std::span kCorners = std::span{indices}.subspan(at, 3);
        const mesh::Vector3& kFrom = mesh.positions[kCorners[0]];
        const mesh::Vector3 kOne = less(mesh.positions[kCorners[1]], kFrom);
        const mesh::Vector3 kOther = less(mesh.positions[kCorners[2]], kFrom);
        const mesh::Vector3 kFacing = {(kOne[1] * kOther[2]) - (kOne[2] * kOther[1]),
                                       (kOne[2] * kOther[0]) - (kOne[0] * kOther[2]),
                                       (kOne[0] * kOther[1]) - (kOne[1] * kOther[0])};
        for (std::uint32_t& corner : kCorners) {
            corner = *std::ranges::max_element(joined.of(corner), {}, [&](std::uint32_t vertex) {
                return dot(mesh::normalOf(mesh.shading[vertex]), kFacing);
            });
        }
    }
}

/// Leaves a body as few triangles as are no further than `most` from the
/// whole of it: simplified to that error, and where it comes out further off or
/// gone, to half of it and so on, and left as it was at last.
void coarsen(Body& body,
             const mesh::Mesh& mesh,
             const Joined& joined,
             const Attributes& attributes,
             std::span<const float> weights,
             std::span<const unsigned char> held,
             float most) {
    std::vector<std::uint32_t> whole(body.whole.size());
    std::ranges::transform(body.whole, whole.begin(), [&](std::uint32_t vertex) {
        return joined.firstOf(vertex);
    });
    std::vector<std::uint32_t> made;
    float asked = most;
    for (int tries = 0; tries < kTries; ++tries, asked /= 2) {
        made.resize(body.whole.size());
        float error = 0;
        made.resize(meshopt_simplifyWithAttributes(made.data(),
                                                   whole.data(),
                                                   whole.size(),
                                                   mesh.positions.front().data(),
                                                   mesh.positions.size(),
                                                   sizeof(mesh::Vector3),
                                                   attributes.rows().data(),
                                                   weights.size() * sizeof(float),
                                                   weights.data(),
                                                   weights.size(),
                                                   held.data(),
                                                   0,
                                                   asked,
                                                   meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute |
                                                       meshopt_SimplifyErrorClamped,
                                                   &error));
        if (made.size() >= body.left.size()) {
            return;
        }
        if (made.empty()) {
            continue;
        }
        error = furthestFrom(mesh, body.whole, made, error);
        if (error <= most) {
            dividedAgain(mesh, joined, made);
            body.left = std::move(made);
            body.error = error;
            return;
        }
    }
}

mesh::Bounds boxOf(const mesh::Mesh& mesh, std::span<const std::uint32_t> indices) {
    mesh::Bounds made{.low = mesh.positions[indices.front()], .high = mesh.positions[indices.front()]};
    for (const std::uint32_t kVertex : indices) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made.low[axis] = std::min(made.low[axis], mesh.positions[kVertex][axis]);
            made.high[axis] = std::max(made.high[axis], mesh.positions[kVertex][axis]);
        }
    }
    return made;
}

/// Cuts a mesh's parts into pieces, one part after another.
class Cutter {
public:
    explicit Cutter(const mesh::Mesh& mesh)
        : mesh_(mesh), joined_(mesh), attributes_(mesh, joined_), held_(heldOf(mesh)), placeOf_(mesh.positions.size()),
          usedBy_(mesh.positions.size(), 0), inside_(mesh.positions.size(), 0) {
        std::iota(placeOf_.begin(), placeOf_.end(), 0U);
        std::vector<std::uint32_t> order = placeOf_;
        std::ranges::sort(order, [&](std::uint32_t left, std::uint32_t right) {
            return std::tie(mesh.positions[left], left) < std::tie(mesh.positions[right], right);
        });
        for (std::size_t at = 1; at < order.size(); ++at) {
            if (mesh.positions[order[at]] == mesh.positions[order[at - 1]]) {
                placeOf_[order[at]] = placeOf_[order[at - 1]];
            }
        }
    }

    /// Adds a part's pieces to `pieces`, its triangles in their order to
    /// `indices`, and those of the coarser pieces to `coarser`, their first
    /// ones counted from there. Without `simplified` it has the finest alone.
    void cut(const mesh::Part& part,
             bool simplified,
             std::vector<mesh::Piece>& pieces,
             std::vector<std::uint32_t>& indices,
             std::vector<std::uint32_t>& coarser) {
        simplified_ = simplified;
        uvPerMeter_ = part.uvPerMeter;
        whole_ = std::span{mesh_.indices}.subspan(part.firstIndex, part.indexCount);
        for (const std::uint32_t kVertex : whole_) {
            ++usedBy_[placeOf_[kVertex]];
        }
        std::vector<std::uint32_t> triangles(whole_.size() / 3);
        std::iota(triangles.begin(), triangles.end(), 0U);
        std::vector<Made> made = split(triangles, indices);
        for (const std::uint32_t kVertex : whole_) {
            usedBy_[placeOf_[kVertex]] = 0;
        }
        // Those as high over the finest lie together: drawn side by side they
        // are one draw.
        std::vector<std::size_t> order(made.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::ranges::stable_sort(order, {}, [&made](std::size_t at) {
            return made[at].high;
        });
        for (const std::size_t kAt : order) {
            Made& each = made[kAt];
            if (each.high > 0) {
                each.piece.firstIndex = static_cast<std::uint32_t>(coarser.size());
                coarser.insert(coarser.end(), each.left.begin(), each.left.end());
            }
        }
        std::ranges::transform(made, std::back_inserter(pieces), &Made::piece);
    }

private:
    struct Made {
        mesh::Piece piece;
        /// How many pieces lie one over another beneath it.
        std::uint32_t high = 0;
        std::vector<std::uint32_t> left;
    };

    [[nodiscard]] std::vector<std::uint32_t> indicesOf(std::span<const std::uint32_t> triangles) const {
        std::vector<std::uint32_t> made;
        made.reserve(triangles.size() * 3);
        for (const std::uint32_t kTriangle : triangles) {
            const auto kCorners = whole_.subspan(std::size_t{kTriangle} * 3, 3);
            made.insert(made.end(), kCorners.begin(), kCorners.end());
        }
        return made;
    }

    /// The pieces of some of the part's triangles, each before those beneath
    /// it, the finest put into `indices` as they come.
    std::vector<Made> split(std::span<std::uint32_t> triangles, std::vector<std::uint32_t>& indices) {
        if (triangles.size() <= kMost) {
            // As the mesh had them, which its maker may have chosen.
            std::ranges::sort(triangles);
            const std::vector<std::uint32_t> kIndices = indicesOf(triangles);
            std::vector<Made> made(1);
            made.front().piece = pieceOf(kIndices, kIndices.size(), 0);
            made.front().piece.firstIndex = static_cast<std::uint32_t>(indices.size());
            indices.insert(indices.end(), kIndices.begin(), kIndices.end());
            return simplified_ && triangles.size() == whole_.size() / 3 ? over(std::move(made), kIndices) : made;
        }
        // Halved where they reach furthest, so that no finest one is small.
        const auto kMiddle = [this](std::uint32_t triangle, std::size_t axis) {
            return mesh_.positions[whole_[std::size_t{triangle} * 3]][axis] +
                   mesh_.positions[whole_[(std::size_t{triangle} * 3) + 1]][axis] +
                   mesh_.positions[whole_[(std::size_t{triangle} * 3) + 2]][axis];
        };
        std::size_t longest = 0;
        float reach = -1;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto kEnds = std::ranges::minmax(triangles, {}, [&](std::uint32_t triangle) {
                return kMiddle(triangle, axis);
            });
            const float kReach = kMiddle(kEnds.max, axis) - kMiddle(kEnds.min, axis);
            if (kReach > reach) {
                longest = axis;
                reach = kReach;
            }
        }
        std::ranges::sort(triangles, [&](std::uint32_t left, std::uint32_t right) {
            return std::pair{kMiddle(left, longest), left} < std::pair{kMiddle(right, longest), right};
        });
        const std::size_t kCount = (triangles.size() + kMost - 1) / kMost;
        const std::size_t kHalf = triangles.size() * ((kCount + 1) / 2) / kCount;
        const std::vector<std::uint32_t> kIndices = indicesOf(triangles);
        std::vector<Made> made = split(triangles.first(kHalf), indices);
        std::ranges::move(split(triangles.subspan(kHalf), indices), std::back_inserter(made));
        return simplified_ ? over(std::move(made), kIndices) : made;
    }

    /// `under`, the pieces of the triangles `whole`, with one over them that
    /// has no more than half as many triangles as those it is right over, or
    /// three quarters at the most error that is asked for; and where they are
    /// all the part has, one over another for as long as each spares a quarter.
    /// As they were where nothing is to be spared.
    std::vector<Made> over(std::vector<Made> under, std::span<const std::uint32_t> whole) {
        const bool kAll = whole.size() == whole_.size();
        std::size_t below = 0;
        float error = 0;
        std::uint32_t high = 0;
        for (std::size_t at = 0; at < under.size(); at += std::size_t{under[at].piece.beneath} + 1) {
            below += under[at].piece.indexCount;
            error = std::max(error, under[at].piece.error);
            high = std::max(high, under[at].high);
        }
        const float kExtent = extentOf(boxOf(mesh_, whole));
        if (!(kExtent > 0) || !std::isfinite(kExtent)) {
            return under;
        }
        const std::vector<std::uint32_t> kEdge = hold(whole);
        const std::vector<float> kWeights = attributes_.weightsFor(uvPerMeter_, kExtent);
        std::vector<Body> bodies = bodiesOf(mesh_, whole);
        float most = kExtent * kFinest;
        for (int doubling = 0; doubling < kDoublings; ++doubling, most *= 2) {
            if (most <= error) {
                continue;
            }
            // Flat ground loses its triangles for next to nothing, and yet an
            // error is above nought.
            float furthest = most / 1024;
            std::size_t left = 0;
            for (Body& body : bodies) {
                coarsen(body, mesh_, joined_, attributes_, kWeights, held_, most);
                furthest = std::max(furthest, body.error);
                left += body.left.size();
            }
            const bool kSpares = left <= below / 4 * 3 && left < below;
            if (!kSpares || (!kAll && left > below / 2 && doubling + 1 < kDoublings)) {
                continue;
            }
            below = left;
            error = std::max(furthest, std::nextafter(error, std::numeric_limits<float>::infinity()));
            Made made{.piece = pieceOf(whole, left, error), .high = ++high, .left = {}};
            made.piece.beneath = static_cast<std::uint32_t>(under.size());
            for (const Body& kBody : bodies) {
                made.left.insert(made.left.end(), kBody.left.begin(), kBody.left.end());
            }
            under.insert(under.begin(), std::move(made));
            if (!kAll) {
                break;
            }
        }
        for (const std::uint32_t kVertex : kEdge) {
            held_[kVertex] = 0;
        }
        return under;
    }

    /// Holds every place of `whole` that a triangle of the part outside it has
    /// too, so that whatever is drawn beside it meets it there; and gives the
    /// vertices that were not held before.
    std::vector<std::uint32_t> hold(std::span<const std::uint32_t> whole) {
        for (const std::uint32_t kVertex : whole) {
            ++inside_[placeOf_[kVertex]];
        }
        std::vector<std::uint32_t> made;
        for (const std::uint32_t kVertex : whole) {
            const std::uint32_t kFirst = joined_.firstOf(kVertex);
            if (inside_[placeOf_[kVertex]] != usedBy_[placeOf_[kVertex]] && held_[kFirst] == 0) {
                held_[kFirst] = meshopt_SimplifyVertex_Lock;
                made.push_back(kFirst);
            }
        }
        for (const std::uint32_t kVertex : whole) {
            inside_[placeOf_[kVertex]] = 0;
        }
        return made;
    }

    /// A piece of `count` indices round the triangles `whole`.
    [[nodiscard]] mesh::Piece pieceOf(std::span<const std::uint32_t> whole, std::size_t count, float error) const {
        const mesh::Bounds kBox = boxOf(mesh_, whole);
        mesh::Piece made{.indexCount = static_cast<std::uint32_t>(count), .error = error};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made.center[axis] = (kBox.low[axis] + kBox.high[axis]) / 2;
        }
        float radius = 0;
        for (const std::uint32_t kVertex : whole) {
            const mesh::Vector3 kAway = less(mesh_.positions[kVertex], made.center);
            radius = std::max(radius, dot(kAway, kAway));
        }
        made.radius = std::sqrt(radius);
        return made;
    }

    const mesh::Mesh& mesh_;
    Joined joined_;
    Attributes attributes_;
    std::vector<unsigned char> held_;
    /// The first vertex at each one's place.
    std::vector<std::uint32_t> placeOf_;
    /// How many corners of the part, and of what is held, are at a place.
    std::vector<std::uint32_t> usedBy_;
    std::vector<std::uint32_t> inside_;
    std::span<const std::uint32_t> whole_;
    float uvPerMeter_ = 0;
    bool simplified_ = true;
};

} // namespace

void addPieces(mesh::Mesh& mesh, bool simplified, const mesh::MeshLimits& limits) {
    mesh.pieces.clear();
    mesh.coarser.clear();
    for (mesh::Part& part : mesh.parts) {
        part.pieces = 0;
    }
    if (!mesh.joints.empty() || mesh.indices.size() < kFewest * 3) {
        return;
    }
    std::vector<mesh::Piece> pieces;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> coarser;
    std::vector<std::uint32_t> counts;
    Cutter cutter{mesh};
    for (const mesh::Part& kPart : mesh.parts) {
        const std::size_t kBefore = pieces.size();
        cutter.cut(kPart, simplified, pieces, indices, coarser);
        counts.push_back(static_cast<std::uint32_t>(pieces.size() - kBefore));
    }
    // Drawn whole where there is no room.
    if (pieces.size() > limits.maximumPieces || indices.size() + coarser.size() > limits.maximumIndices) {
        return;
    }
    for (mesh::Piece& piece : pieces) {
        piece.firstIndex += piece.beneath != 0 ? static_cast<std::uint32_t>(indices.size()) : 0;
    }
    for (std::size_t part = 0; part < mesh.parts.size(); ++part) {
        mesh.parts[part].pieces = counts[part];
    }
    mesh.pieces = std::move(pieces);
    mesh.indices = std::move(indices);
    mesh.coarser = std::move(coarser);
}

} // namespace rawframe::mesh_import
