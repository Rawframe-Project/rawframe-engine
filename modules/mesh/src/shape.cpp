#include "rawframe/mesh/shape.h"

#include "rawframe/base/color.h"
#include "rawframe/base/half.h"
#include "rawframe/mesh/errors.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace rawframe::mesh {

namespace {

using Vector = std::array<double, 3>;

std::unexpected<result::Error> bad(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kMeshDomain, code(MeshError::BadMesh), why);
}

Vector wide(const Vector3& value) noexcept {
    return {value[0], value[1], value[2]};
}

Vector minus(const Vector& left, const Vector& right) noexcept {
    return {left[0] - right[0], left[1] - right[1], left[2] - right[2]};
}

double dot(const Vector& left, const Vector& right) noexcept {
    return (left[0] * right[0]) + (left[1] * right[1]) + (left[2] * right[2]);
}

Vector cross(const Vector& left, const Vector& right) noexcept {
    return {(left[1] * right[2]) - (left[2] * right[1]),
            (left[2] * right[0]) - (left[0] * right[2]),
            (left[0] * right[1]) - (left[1] * right[0])};
}

/// The two edges of a triangle from its first corner.
std::array<Vector, 2> edgesOf(const Shape& shape, std::size_t first) noexcept {
    const Vector kA = wide(shape.positions[shape.indices[first]]);
    return {minus(wide(shape.positions[shape.indices[first + 1]]), kA),
            minus(wide(shape.positions[shape.indices[first + 2]]), kA)};
}

/// The normals, of unit length: the shape's own, or its faces' sums.
std::vector<Vector> normalsOf(const Shape& shape) {
    std::vector<Vector> normals(shape.positions.size(), Vector{0, 0, 0});
    if (!shape.normals.empty()) {
        std::ranges::transform(shape.normals, normals.begin(), wide);
    } else {
        for (std::size_t first = 0; first < shape.indices.size(); first += 3) {
            const auto [kAb, kAc] = edgesOf(shape, first);
            // As long as the face is large.
            const Vector kFace = cross(kAb, kAc);
            for (std::size_t corner = 0; corner < 3; ++corner) {
                Vector& normal = normals[shape.indices[first + corner]];
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    normal[axis] += kFace[axis];
                }
            }
        }
    }
    for (Vector& normal : normals) {
        const double kLength = std::sqrt(dot(normal, normal));
        normal = kLength > 0 ? Vector{normal[0] / kLength, normal[1] / kLength, normal[2] / kLength} : Vector{0, 1, 0};
    }
    return normals;
}

/// Each vertex's direction of rising u and of falling v (up the image,
/// glTF's normal-map green), summed over its faces.
struct Along {
    std::vector<Vector> u;
    std::vector<Vector> v;
};

Along alongOf(const Shape& shape) {
    Along along{.u = std::vector<Vector>(shape.positions.size(), Vector{0, 0, 0}),
                .v = std::vector<Vector>(shape.positions.size(), Vector{0, 0, 0})};
    if (shape.uvs.empty()) {
        return along;
    }
    for (std::size_t first = 0; first < shape.indices.size(); first += 3) {
        const std::array<std::uint32_t, 3> kCorners = {
            shape.indices[first], shape.indices[first + 1], shape.indices[first + 2]};
        const auto [kE1, kE2] = edgesOf(shape, first);
        const auto kUv = [&](std::size_t corner, std::size_t axis) {
            return double{shape.uvs[kCorners[corner]][axis]} - shape.uvs[kCorners[0]][axis];
        };
        const double kArea = (kUv(1, 0) * kUv(2, 1)) - (kUv(2, 0) * kUv(1, 1));
        if (kArea == 0 || !std::isfinite(kArea)) {
            continue;
        }
        const double kR = 1 / kArea;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const double kU = ((kE1[axis] * kUv(2, 1)) - (kE2[axis] * kUv(1, 1))) * kR;
            const double kV = ((kE2[axis] * kUv(1, 0)) - (kE1[axis] * kUv(2, 0))) * kR;
            for (const std::uint32_t kCorner : kCorners) {
                along.u[kCorner][axis] += kU;
                along.v[kCorner][axis] -= kV;
            }
        }
    }
    return along;
}

/// A direction on the octahedron unfolded to a square, each side in 32767ths,
/// x in the low half.
std::uint32_t packed(const Vector& direction) noexcept {
    const double kSum = std::abs(direction[0]) + std::abs(direction[1]) + std::abs(direction[2]);
    double x = direction[0] / kSum;
    double y = direction[1] / kSum;
    if (direction[2] < 0) {
        const double kX = (1 - std::abs(y)) * (x >= 0 ? 1 : -1);
        const double kY = (1 - std::abs(x)) * (y >= 0 ? 1 : -1);
        x = kX;
        y = kY;
    }
    const auto kSide = [](double value) {
        return static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor((value * 32767) + 0.5))) & 0xFFFFU;
    };
    return kSide(x) | (kSide(y) << 16U);
}

std::vector<Shading> shadingOf(const Shape& shape) {
    const std::vector<Vector> kNormals = normalsOf(shape);
    const Along kAlong = alongOf(shape);
    std::vector<Shading> made(shape.positions.size());
    for (std::size_t at = 0; at < made.size(); ++at) {
        const Vector& kNormal = kNormals[at];
        const double kUp = dot(kNormal, kAlong.u[at]);
        Vector across = minus(kAlong.u[at], {kNormal[0] * kUp, kNormal[1] * kUp, kNormal[2] * kUp});
        if (!(dot(across, across) >= 1e-20) || !std::isfinite(dot(across, across))) {
            across = cross(std::abs(kNormal[1]) < 0.9 ? Vector{0, 1, 0} : Vector{1, 0, 0}, kNormal);
        }
        constexpr std::uint32_t kTurned = 1U << 16U;
        const bool kTurns = dot(cross(kNormal, across), kAlong.v[at]) < 0;
        made[at] = {.normal = packed(kNormal),
                    .tangent = (packed(across) & ~kTurned) | (kTurns ? kTurned : 0),
                    .uv = shape.uvs.empty() ? Vector2{} : shape.uvs[at]};
    }
    return made;
}

/// A float that is not below `value`: the bounds hold what they are of.
float atLeast(double value) noexcept {
    const auto kNear = static_cast<float>(value);
    return double{kNear} < value ? std::nextafter(kNear, std::numeric_limits<float>::infinity()) : kNear;
}

Bounds boundsOf(const Shape& shape, std::span<const std::uint32_t> indices) noexcept {
    Bounds made{.low = shape.positions[indices[0]], .high = shape.positions[indices[0]]};
    for (const std::uint32_t kIndex : indices) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made.low[axis] = std::min(made.low[axis], shape.positions[kIndex][axis]);
            made.high[axis] = std::max(made.high[axis], shape.positions[kIndex][axis]);
        }
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made.center[axis] = static_cast<float>((double{made.low[axis]} + made.high[axis]) / 2);
    }
    double most = 0;
    for (const std::uint32_t kIndex : indices) {
        const Vector kAway = minus(wide(shape.positions[kIndex]), wide(made.center));
        most = std::max(most, dot(kAway, kAway));
    }
    made.radius = atLeast(std::sqrt(most));
    return made;
}

/// The square root of the texture's area over the surface's.
float uvPerMeterOf(const Shape& shape, const ShapePart& part) noexcept {
    if (shape.uvs.empty()) {
        return 0;
    }
    double surface = 0;
    double texture = 0;
    for (std::size_t first = part.firstIndex; first < std::size_t{part.firstIndex} + part.indexCount; first += 3) {
        const auto [kAb, kAc] = edgesOf(shape, first);
        const Vector kFace = cross(kAb, kAc);
        surface += std::sqrt(dot(kFace, kFace));
        const Vector2& kA = shape.uvs[shape.indices[first]];
        const Vector2& kB = shape.uvs[shape.indices[first + 1]];
        const Vector2& kC = shape.uvs[shape.indices[first + 2]];
        texture += std::abs(((double{kB[0]} - kA[0]) * (double{kC[1]} - kA[1])) -
                            ((double{kC[0]} - kA[0]) * (double{kB[1]} - kA[1])));
    }
    const double kRatio = surface > 0 ? std::sqrt(texture / surface) : 0;
    return kRatio < std::numeric_limits<float>::max() ? static_cast<float>(kRatio) : 0;
}

std::uint32_t packedColor(const std::array<float, 4>& color) noexcept {
    const double kAlpha = std::clamp(color[3], 0.0F, 1.0F);
    std::uint32_t made = static_cast<std::uint32_t>((kAlpha * 255) + 0.5) << 24U;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        made |= std::uint32_t{base::encodedOf(color[channel])} << (8 * channel);
    }
    return made;
}

/// Weights in 65535ths that sum to one whole: each rounded down, and what is
/// left goes to those that lost most, the first of equals first.
std::array<std::uint16_t, 4> wholeWeights(const std::array<float, 4>& weights) noexcept {
    const double kSum = double{weights[0]} + weights[1] + weights[2] + weights[3];
    std::array<double, 4> lost{};
    std::array<std::uint16_t, 4> made{};
    std::uint32_t left = 65535;
    for (std::size_t each = 0; each < 4; ++each) {
        const double kExact = weights[each] / kSum * 65535;
        made[each] = static_cast<std::uint16_t>(kExact);
        lost[each] = kExact - made[each];
        left -= made[each];
    }
    for (; left > 0; --left) {
        const auto kMost = static_cast<std::size_t>(std::ranges::max_element(lost) - lost.begin());
        ++made[kMost];
        lost[kMost] = -1;
    }
    return made;
}

result::Status skinInto(const Shape& shape, Mesh& mesh) {
    const ShapeSkin& kSkin = shape.skin;
    const std::size_t kEach = kSkin.joints.empty() ? 0 : shape.positions.size();
    if (kSkin.influences.size() != kEach || kSkin.weights.size() != kEach) {
        return bad("a skin's influences and weights are one per vertex, and none without joints");
    }
    mesh.joints = kSkin.joints;
    for (Joint& joint : mesh.joints) {
        joint.moved.reset();
    }
    mesh.influences.resize(kEach);
    for (std::size_t vertex = 0; vertex < kEach; ++vertex) {
        const std::array<float, 4>& kWeights = kSkin.weights[vertex];
        if (!std::ranges::all_of(kWeights, [](float weight) {
                return weight >= 0 && std::isfinite(weight);
            })) {
            return bad("a skin's weights are finite and not negative");
        }
        if (std::abs(double{kWeights[0]} + kWeights[1] + kWeights[2] + kWeights[3] - 1) > 1.0e-3) {
            return bad("a vertex's weights sum to one");
        }
        mesh.influences[vertex] = {.joints = kSkin.influences[vertex], .weights = wholeWeights(kWeights)};
        for (std::size_t each = 0; each < 4; ++each) {
            const std::uint16_t kJoint = kSkin.influences[vertex][each];
            if (kJoint >= mesh.joints.size()) {
                return bad("a skin's influence names a joint it does not hold");
            }
            if (mesh.influences[vertex].weights[each] == 0) {
                continue;
            }
            Joint& joint = mesh.joints[kJoint];
            const std::array<float, 16>& kBind = joint.inverseBind;
            const Vector3& kAt = shape.positions[vertex];
            Vector3 placed{};
            for (std::size_t row = 0; row < 3; ++row) {
                placed[row] = static_cast<float>((double{kBind[row]} * kAt[0]) + (double{kBind[4 + row]} * kAt[1]) +
                                                 (double{kBind[8 + row]} * kAt[2]) + kBind[12 + row]);
            }
            Moved& moved = joint.moved.has_value() ? *joint.moved : joint.moved.emplace(placed, placed);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                moved.low[axis] = std::min(moved.low[axis], placed[axis]);
                moved.high[axis] = std::max(moved.high[axis], placed[axis]);
            }
        }
    }
    return {};
}

/// What has to hold before anything is worked out from the shape: its
/// indices and parts name what is there, and its numbers are finite.
result::Status sound(const Shape& shape) {
    const auto kNoneOrEach = [&shape](const auto& attribute) {
        return attribute.empty() || attribute.size() == shape.positions.size();
    };
    if (!kNoneOrEach(shape.normals) || !kNoneOrEach(shape.uvs) || !kNoneOrEach(shape.colors) ||
        !std::ranges::all_of(shape.values, kNoneOrEach)) {
        return bad("a mesh's attributes are none or one per vertex");
    }
    const auto kFinite = [](const auto& attribute) {
        return std::ranges::all_of(attribute, [](const auto& value) {
            return std::ranges::all_of(value, [](float each) {
                return std::isfinite(each);
            });
        });
    };
    if (!kFinite(shape.positions) || !kFinite(shape.normals) || !kFinite(shape.uvs) || !kFinite(shape.colors) ||
        !std::ranges::all_of(shape.values, kFinite)) {
        return bad("every value of a mesh is finite");
    }
    if (shape.indices.size() % 3 != 0 || std::ranges::any_of(shape.indices, [&shape](std::uint32_t index) {
            return index >= shape.positions.size();
        })) {
        return bad("an index of a mesh names a vertex it does not hold");
    }
    std::size_t next = 0;
    for (const ShapePart& kPart : shape.parts) {
        if (kPart.firstIndex != next || kPart.indexCount == 0 || kPart.indexCount % 3 != 0 ||
            kPart.indexCount > shape.indices.size() - next) {
            return bad("a mesh's parts are whole triangles, in order, with no gap");
        }
        next += kPart.indexCount;
    }
    return {};
}

} // namespace

result::Result<Mesh> cooked(const Shape& shape, const MeshLimits& limits) {
    RAWFRAME_TRY(sound(shape));
    Mesh made{.positions = shape.positions, .shading = shadingOf(shape), .indices = shape.indices};
    made.colors.resize(shape.colors.size());
    std::ranges::transform(shape.colors, made.colors.begin(), packedColor);
    for (std::size_t set = 0; set < kValueSets; ++set) {
        made.values[set].resize(shape.values[set].size());
        std::ranges::transform(shape.values[set], made.values[set].begin(), [](const std::array<float, 4>& values) {
            return Values{
                base::halfOf(values[0]), base::halfOf(values[1]), base::halfOf(values[2]), base::halfOf(values[3])};
        });
    }
    for (const ShapePart& kPart : shape.parts) {
        made.parts.push_back(
            {.firstIndex = kPart.firstIndex,
             .indexCount = kPart.indexCount,
             .material = kPart.material,
             .bounds = boundsOf(shape, std::span{shape.indices}.subspan(kPart.firstIndex, kPart.indexCount)),
             .uvPerMeter = uvPerMeterOf(shape, kPart)});
    }
    RAWFRAME_TRY(skinInto(shape, made));
    // The limits last: nothing above costs more than the shape already did.
    RAWFRAME_TRY(validate(made, limits));
    return made;
}

} // namespace rawframe::mesh
