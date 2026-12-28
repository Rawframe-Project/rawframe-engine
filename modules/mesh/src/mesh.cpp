#include "rawframe/mesh/mesh.h"

#include "rawframe/mesh/errors.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <type_traits>

namespace rawframe::mesh {

namespace {

constexpr std::uint8_t kColored = 1;
constexpr std::array<std::uint8_t, kValueSets> kValued = {2, 4};
constexpr std::uint8_t kSkinned = 8;
constexpr std::uint8_t kSecondInfluences = 16;
constexpr std::size_t kHeaderBytes = 8 + (7 * 4);
constexpr std::size_t kPartBytes = 4 + 4 + 8 + (11 * 4) + 4;
constexpr std::size_t kJointBytes = 16 + (16 * 4) + 4 + (6 * 4);
constexpr std::uint32_t kWhole = 65535;

std::unexpected<result::Error> bad(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kMeshDomain, code(MeshError::BadMesh), why);
}

std::unexpected<result::Error> overLimit(std::string_view why) {
    return result::fail(result::ErrorClass::ResourceExhausted, kMeshDomain, code(MeshError::OverLimit), why);
}

/// How much of each a mesh holds.
struct Counts {
    std::size_t vertices = 0;
    std::size_t indices = 0;
    std::size_t coarser = 0;
    std::size_t parts = 0;
    std::size_t pieces = 0;
    std::size_t joints = 0;
};

Counts countsOf(const Mesh& mesh) noexcept {
    return {.vertices = mesh.positions.size(),
            .indices = mesh.indices.size(),
            .coarser = mesh.coarser.size(),
            .parts = mesh.parts.size(),
            .pieces = mesh.pieces.size(),
            .joints = mesh.joints.size()};
}

result::Status withinLimits(const Counts& counts, const MeshLimits& limits) {
    const auto& [vertices, indices, coarser, parts, pieces, joints] = counts;
    if (vertices > limits.maximumVertices) {
        return overLimit("a mesh holds more vertices than its limits allow");
    }
    if (indices > limits.maximumIndices || coarser > limits.maximumIndices - indices) {
        return overLimit("a mesh holds more indices than its limits allow");
    }
    if (parts > limits.maximumParts) {
        return overLimit("a mesh holds more parts than its limits allow");
    }
    if (pieces > limits.maximumPieces) {
        return overLimit("a mesh holds more pieces than its limits allow");
    }
    if (joints > limits.maximumJoints) {
        return overLimit("a skin holds more joints than its limits allow");
    }
    return {};
}

template <std::size_t N> bool finite(const std::array<float, N>& value) noexcept {
    return std::ranges::all_of(value, [](float each) {
        return std::isfinite(each);
    });
}

bool ordered(const Vector3& low, const Vector3& high) noexcept {
    return finite(low) && finite(high) && low[0] <= high[0] && low[1] <= high[1] && low[2] <= high[2];
}

/// Writes the cooked form, every number least byte first.
class Writer {
public:
    explicit Writer(std::size_t bytes) {
        out_.reserve(bytes);
    }

    void put(std::uint32_t value) {
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            out_.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
        }
    }
    void put(std::uint64_t value) {
        put(static_cast<std::uint32_t>(value));
        put(static_cast<std::uint32_t>(value >> 32U));
    }
    void put(float value) {
        put(std::bit_cast<std::uint32_t>(value));
    }
    void put(std::byte value) {
        out_.push_back(value);
    }
    void put(std::uint16_t value) {
        out_.push_back(static_cast<std::byte>(value & 0xFFU));
        out_.push_back(static_cast<std::byte>(value >> 8U));
    }
    template <typename T, std::size_t N> void put(const std::array<T, N>& values) {
        for (const T& kEach : values) {
            put(kEach);
        }
    }
    void put(const Shading& shading) {
        put(shading.normal);
        put(shading.tangent);
        put(shading.uv);
    }
    void put(const Piece& piece) {
        put(piece.firstIndex);
        put(piece.indexCount);
        put(piece.center);
        put(piece.radius);
        put(piece.error);
        put(piece.beneath);
    }
    void put(const Influence& influence) {
        put(influence.joints);
        put(influence.weights);
    }
    /// A stream whole: where the machine keeps its numbers as the file does,
    /// its bytes as they lie.
    template <typename T> void put(const std::vector<T>& stream) {
        if constexpr (std::endian::native == std::endian::little) {
            const auto kBytes = std::as_bytes(std::span{stream});
            out_.insert(out_.end(), kBytes.begin(), kBytes.end());
        } else {
            for (const T& kEach : stream) {
                put(kEach);
            }
        }
    }

    std::vector<std::byte> take() {
        return std::move(out_);
    }

private:
    std::vector<std::byte> out_;
};

/// Reads the cooked form; the caller has checked that the bytes are there.
class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) noexcept : bytes_(bytes) {
    }

    void get(std::uint16_t& value) noexcept {
        value = static_cast<std::uint16_t>(std::to_integer<std::uint32_t>(bytes_[at_]) |
                                           (std::to_integer<std::uint32_t>(bytes_[at_ + 1]) << 8U));
        at_ += 2;
    }
    void get(std::uint32_t& value) noexcept {
        value = 0;
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            value |= std::to_integer<std::uint32_t>(bytes_[at_++]) << shift;
        }
    }
    void get(std::uint64_t& value) noexcept {
        std::uint32_t low = 0;
        std::uint32_t high = 0;
        get(low);
        get(high);
        value = low | (std::uint64_t{high} << 32U);
    }
    void get(float& value) noexcept {
        std::uint32_t bits = 0;
        get(bits);
        value = std::bit_cast<float>(bits);
    }
    template <typename T, std::size_t N> void get(std::array<T, N>& values) noexcept {
        for (T& each : values) {
            get(each);
        }
    }
    void get(Shading& shading) noexcept {
        get(shading.normal);
        get(shading.tangent);
        get(shading.uv);
    }
    void get(Piece& piece) noexcept {
        get(piece.firstIndex);
        get(piece.indexCount);
        get(piece.center);
        get(piece.radius);
        get(piece.error);
        get(piece.beneath);
    }
    void get(Influence& influence) noexcept {
        get(influence.joints);
        get(influence.weights);
    }
    template <typename T> void get(std::vector<T>& stream, std::size_t count) {
        static_assert(std::is_trivially_copyable_v<T>);
        stream.resize(count);
        if constexpr (std::endian::native == std::endian::little) {
            if (count != 0) {
                std::memcpy(stream.data(), bytes_.data() + at_, count * sizeof(T));
            }
            at_ += count * sizeof(T);
        } else {
            for (T& each : stream) {
                get(each);
            }
        }
    }

private:
    std::span<const std::byte> bytes_;
    std::size_t at_ = 0;
};

result::Status validateSkin(const Mesh& mesh) {
    if (mesh.joints.empty() != mesh.influences.empty() ||
        (!mesh.influences.empty() && mesh.influences.size() != mesh.positions.size())) {
        return bad("a mesh has joints and one influence a vertex, or neither");
    }
    for (const Joint& kJoint : mesh.joints) {
        if (!finite(kJoint.inverseBind)) {
            return bad("every value of a mesh is finite");
        }
        if (kJoint.moved.has_value() && !ordered(kJoint.moved->low, kJoint.moved->high)) {
            return bad("a joint's box is finite, and its low corner is the lower");
        }
    }
    for (const Influence& kInfluence : mesh.influences) {
        std::uint32_t sum = 0;
        for (std::size_t each = 0; each < 4; ++each) {
            if (kInfluence.joints[each] >= mesh.joints.size()) {
                return bad("a skin's influence names a joint it does not hold");
            }
            sum += kInfluence.weights[each];
        }
        if (sum != kWhole) {
            return bad("a vertex's weights sum to one whole");
        }
    }
    return {};
}

/// The attributes whose streams are there, as the file names them.
std::uint8_t attributesOf(const Mesh& mesh) noexcept {
    std::uint8_t made = mesh.colors.empty() ? 0 : kColored;
    for (std::size_t set = 0; set < kValueSets; ++set) {
        made |= mesh.values[set].empty() ? 0 : kValued[set];
    }
    return static_cast<std::uint8_t>(made | (mesh.joints.empty() ? 0 : kSkinned));
}

/// How long the cooked form is; within the limits none of it can overflow.
std::size_t lengthOf(std::uint8_t attributes, const Counts& counts) {
    std::size_t perVertex = sizeof(Vector3) + sizeof(Shading);
    perVertex += (attributes & kColored) != 0 ? sizeof(std::uint32_t) : 0;
    for (const std::uint8_t kSet : kValued) {
        perVertex += (attributes & kSet) != 0 ? sizeof(Values) : 0;
    }
    perVertex += (attributes & kSkinned) != 0 ? sizeof(Influence) : 0;
    return kHeaderBytes + (counts.parts * kPartBytes) + (counts.pieces * sizeof(Piece)) +
           (counts.joints * kJointBytes) + (counts.vertices * perVertex) + ((counts.indices + counts.coarser) * 4);
}

/// The indices name vertices there are, and the parts are runs of them.
result::Status
validateTriangles(std::span<const std::uint32_t> indices, std::span<const Part> parts, std::size_t vertices) {
    if (std::ranges::any_of(indices, [vertices](std::uint32_t index) {
            return index >= vertices;
        })) {
        return bad("an index of a mesh names a vertex it does not hold");
    }
    // A file's counts are summed in 64 bits, where the most of them that may
    // be there cannot wrap: a std::size_t has 32 on the web.
    std::uint64_t next = 0;
    for (const Part& kPart : parts) {
        if (kPart.firstIndex != next || kPart.indexCount == 0 || kPart.indexCount % 3 != 0) {
            return bad("a mesh's parts are whole triangles, in order, with no gap");
        }
        next += kPart.indexCount;
        if (next > indices.size()) {
            return bad("a mesh's parts run past its indices");
        }
        if (!finite(kPart.bounds.center) || !(kPart.bounds.radius >= 0) || !std::isfinite(kPart.bounds.radius) ||
            !ordered(kPart.bounds.low, kPart.bounds.high) || !(kPart.uvPerMeter >= 0) ||
            !std::isfinite(kPart.uvPerMeter)) {
            return bad("a part's bounds are finite and not turned inside out");
        }
    }
    if (next != indices.size()) {
        return bad("a mesh's parts cover all of its indices");
    }
    return {};
}

/// The pieces of each part are trees over its triangles, the finest in order
/// with no gap, and those above them cover all the coarser ones.
result::Status validatePieces(const Mesh& mesh) {
    if (std::ranges::any_of(mesh.coarser, [&mesh](std::uint32_t index) {
            return index >= mesh.positions.size();
        })) {
        return bad("an index of a mesh names a vertex it does not hold");
    }
    if (!mesh.pieces.empty() && !mesh.joints.empty()) {
        return bad("a skinned mesh has no pieces: their spheres are where it rests");
    }
    std::size_t first = 0;
    std::uint64_t above = 0;
    for (const Part& kPart : mesh.parts) {
        if (kPart.pieces > mesh.pieces.size() - first || (kPart.pieces == 0) != mesh.pieces.empty()) {
            return bad("a mesh's parts share its pieces, or it has none");
        }
        const std::span<const Piece> kPieces = std::span{mesh.pieces}.subspan(first, kPart.pieces);
        first += kPart.pieces;
        std::uint64_t next = kPart.firstIndex;
        for (std::size_t at = 0; at < kPieces.size(); ++at) {
            const Piece& kPiece = kPieces[at];
            if (kPiece.indexCount == 0 || kPiece.indexCount % 3 != 0 || !finite(kPiece.center) ||
                !(kPiece.radius >= 0) || !std::isfinite(kPiece.radius) || !std::isfinite(kPiece.error)) {
                return bad("a piece has whole triangles, and its sphere and its error are finite");
            }
            if (kPiece.beneath == 0) {
                if (kPiece.firstIndex != next || kPiece.error != 0) {
                    return bad("a part's finest pieces are its triangles, in order, with no gap");
                }
                next += kPiece.indexCount;
                continue;
            }
            const std::size_t kCoarser = mesh.indices.size() + mesh.coarser.size();
            if (kPiece.beneath >= kPieces.size() - at || kPiece.firstIndex < mesh.indices.size() ||
                kPiece.firstIndex > kCoarser || kPiece.indexCount > kCoarser - kPiece.firstIndex) {
                return bad("a piece over others lies before them in its part, its triangles among the coarser");
            }
            above += kPiece.indexCount;
            // Those right beneath it, each with all of its own.
            std::uint64_t under = at + 1;
            std::uint64_t indices = 0;
            float error = 0;
            const std::uint64_t kEnd = under + kPiece.beneath;
            while (under < kEnd) {
                const Piece& kUnder = kPieces[static_cast<std::size_t>(under)];
                indices += kUnder.indexCount;
                error = std::max(error, kUnder.error);
                under += std::uint64_t{kUnder.beneath} + 1;
            }
            if (under != kEnd) {
                return bad("what lies beneath a piece lies there whole");
            }
            if (kPiece.indexCount >= indices || !(kPiece.error > error)) {
                return bad("a piece over others has fewer triangles than they, and a larger error");
            }
        }
        if (!kPieces.empty() && next != std::uint64_t{kPart.firstIndex} + kPart.indexCount) {
            return bad("a part's finest pieces cover all of its triangles");
        }
    }
    if (first != mesh.pieces.size() || above != mesh.coarser.size()) {
        return bad("a mesh's pieces are its parts', and its coarser triangles its pieces'");
    }
    return {};
}

float fractionOf(std::uint32_t bits) noexcept {
    // The lowest of the 65536 stands for minus one too, as a device reads it.
    return std::max(static_cast<float>(static_cast<std::int16_t>(bits & 0xFFFFU)) / 32767.0F, -1.0F);
}

Vector3 directionOf(std::uint32_t packed) noexcept {
    const float kX = fractionOf(packed);
    const float kY = fractionOf(packed >> 16U);
    const float kZ = 1.0F - std::abs(kX) - std::abs(kY);
    // Below, the square's corners fold back over its edges.
    const float kFold = std::max(-kZ, 0.0F);
    const Vector3 kOut = {kX + (kX >= 0 ? -kFold : kFold), kY + (kY >= 0 ? -kFold : kFold), kZ};
    const float kLength = std::sqrt((kOut[0] * kOut[0]) + (kOut[1] * kOut[1]) + (kOut[2] * kOut[2]));
    return {kOut[0] / kLength, kOut[1] / kLength, kOut[2] / kLength};
}

} // namespace

Extent extentOf(const Mesh& mesh) noexcept {
    Extent extent{.vertices = mesh.positions.size(),
                  .indices = mesh.indices.size() + mesh.coarser.size(),
                  .influences = mesh.influences.size(),
                  .painted = mesh.colors.empty() ? 0U : 1U};
    for (const std::vector<Values>& kSet : mesh.values) {
        extent.painted += kSet.empty() ? 0 : 1;
    }
    return extent;
}

Vector3 normalOf(const Shading& shading) noexcept {
    return directionOf(shading.normal);
}

std::array<float, 4> tangentOf(const Shading& shading) noexcept {
    constexpr std::uint32_t kTurned = 1U << 16U;
    const Vector3 kAlong = directionOf(shading.tangent & ~kTurned);
    return {kAlong[0], kAlong[1], kAlong[2], (shading.tangent & kTurned) != 0 ? -1.0F : 1.0F};
}

result::Status validate(const Mesh& mesh, const MeshLimits& limits) {
    const std::size_t kVertices = mesh.positions.size();
    RAWFRAME_TRY(withinLimits(countsOf(mesh), limits));
    if (mesh.indices.empty() || mesh.parts.empty()) {
        return bad("a mesh holds at least one triangle in one part");
    }
    const auto kOneEach = [kVertices](const auto& stream) {
        return stream.empty() || stream.size() == kVertices;
    };
    if (mesh.shading.size() != kVertices || !kOneEach(mesh.colors) || !std::ranges::all_of(mesh.values, kOneEach)) {
        return bad("a mesh's streams have one entry a vertex");
    }
    if (!std::ranges::all_of(mesh.positions, finite<3>) || !std::ranges::all_of(mesh.shading, [](const Shading& each) {
            return finite(each.uv);
        })) {
        return bad("every value of a mesh is finite");
    }
    for (const std::vector<Values>& kSet : mesh.values) {
        for (const Values& kValues : kSet) {
            if (std::ranges::any_of(kValues, [](std::uint16_t half) {
                    return (half & 0x7C00U) == 0x7C00U;
                })) {
                return bad("every value of a mesh is finite");
            }
        }
    }
    RAWFRAME_TRY(validateTriangles(mesh.indices, mesh.parts, kVertices));
    RAWFRAME_TRY(validatePieces(mesh));
    return validateSkin(mesh);
}

result::Result<std::vector<std::byte>> encode(const Mesh& mesh, const MeshLimits& limits) {
    RAWFRAME_TRY(validate(mesh, limits));
    const std::uint8_t kAttributes = attributesOf(mesh);
    const Counts kCounts = countsOf(mesh);
    Writer out{lengthOf(kAttributes, kCounts)};
    for (const char kCharacter : kCookedMeshSignature) {
        out.put(static_cast<std::byte>(kCharacter));
    }
    out.put(std::byte{kCookedMeshVersion});
    out.put(std::byte{kAttributes});
    out.put(std::uint16_t{0});
    out.put(static_cast<std::uint32_t>(kCounts.vertices));
    out.put(static_cast<std::uint32_t>(kCounts.indices));
    out.put(static_cast<std::uint32_t>(kCounts.coarser));
    out.put(static_cast<std::uint32_t>(kCounts.parts));
    out.put(static_cast<std::uint32_t>(kCounts.pieces));
    out.put(static_cast<std::uint32_t>(kCounts.joints));
    out.put(std::uint32_t{0});
    for (const Part& kPart : mesh.parts) {
        out.put(kPart.firstIndex);
        out.put(kPart.indexCount);
        out.put(kPart.material);
        out.put(kPart.bounds.center);
        out.put(kPart.bounds.radius);
        out.put(kPart.bounds.low);
        out.put(kPart.bounds.high);
        out.put(kPart.uvPerMeter);
        out.put(kPart.pieces);
    }
    out.put(mesh.pieces);
    for (const Joint& kJoint : mesh.joints) {
        out.put(kJoint.bone.high);
        out.put(kJoint.bone.low);
        out.put(kJoint.inverseBind);
        const Moved kMoved = kJoint.moved.value_or(Moved{});
        out.put(std::uint32_t{kJoint.moved.has_value() ? 1U : 0U});
        out.put(kMoved.low);
        out.put(kMoved.high);
    }
    out.put(mesh.positions);
    out.put(mesh.shading);
    out.put(mesh.colors);
    for (const std::vector<Values>& kSet : mesh.values) {
        out.put(kSet);
    }
    out.put(mesh.influences);
    out.put(mesh.indices);
    out.put(mesh.coarser);
    return out.take();
}

result::Result<Mesh> decode(std::span<const std::byte> bytes, const MeshLimits& limits) {
    if (bytes.size() < kHeaderBytes ||
        std::memcmp(bytes.data(), kCookedMeshSignature.data(), kCookedMeshSignature.size()) != 0) {
        return bad("not a cooked mesh");
    }
    if (std::to_integer<std::uint8_t>(bytes[4]) != kCookedMeshVersion) {
        return bad("a cooked mesh of a version this engine does not read; cook the content again");
    }
    const std::uint8_t kAttributes = std::to_integer<std::uint8_t>(bytes[5]);
    if ((kAttributes & kSecondInfluences) != 0) {
        return bad("a cooked mesh whose vertices follow more than four bones, which nothing draws yet");
    }
    if ((kAttributes & ~(kColored | kValued[0] | kValued[1] | kSkinned)) != 0 || bytes[6] != std::byte{0} ||
        bytes[7] != std::byte{0}) {
        return bad("a cooked mesh with attributes this engine does not know");
    }
    Reader in{bytes};
    std::array<std::uint32_t, 2> begins{};
    in.get(begins);
    std::array<std::uint32_t, 7> counts{};
    in.get(counts);
    const auto [kVertices, kIndices, kCoarser, kParts, kPieces, kJoints, kMorphs] = counts;
    const Counts kCounts{.vertices = kVertices,
                         .indices = kIndices,
                         .coarser = kCoarser,
                         .parts = kParts,
                         .pieces = kPieces,
                         .joints = kJoints};
    RAWFRAME_TRY(withinLimits(kCounts, limits));
    if (kMorphs != 0) {
        return bad("a cooked mesh with morph targets, which nothing draws yet");
    }
    if ((kJoints != 0) != ((kAttributes & kSkinned) != 0)) {
        return bad("a cooked mesh's skin holds joints");
    }
    if (bytes.size() != lengthOf(kAttributes, kCounts)) {
        return bad("a cooked mesh is not as long as its counts say");
    }
    Mesh mesh;
    mesh.parts.resize(kParts);
    for (Part& part : mesh.parts) {
        in.get(part.firstIndex);
        in.get(part.indexCount);
        in.get(part.material);
        in.get(part.bounds.center);
        in.get(part.bounds.radius);
        in.get(part.bounds.low);
        in.get(part.bounds.high);
        in.get(part.uvPerMeter);
        in.get(part.pieces);
    }
    in.get(mesh.pieces, kPieces);
    mesh.joints.resize(kJoints);
    for (Joint& joint : mesh.joints) {
        in.get(joint.bone.high);
        in.get(joint.bone.low);
        in.get(joint.inverseBind);
        std::uint32_t moves = 0;
        std::array<std::uint32_t, 6> box{};
        in.get(moves);
        in.get(box);
        if (moves > 1 || (moves == 0 && box != std::array<std::uint32_t, 6>{})) {
            return bad("a joint that moves nothing has no box");
        }
        if (moves == 1) {
            joint.moved = std::bit_cast<Moved>(box);
        }
    }
    in.get(mesh.positions, kVertices);
    in.get(mesh.shading, kVertices);
    in.get(mesh.colors, (kAttributes & kColored) != 0 ? kVertices : 0);
    for (std::size_t set = 0; set < kValueSets; ++set) {
        in.get(mesh.values[set], (kAttributes & kValued[set]) != 0 ? kVertices : 0);
    }
    in.get(mesh.influences, kJoints != 0 ? kVertices : 0);
    in.get(mesh.indices, kIndices);
    in.get(mesh.coarser, kCoarser);
    RAWFRAME_TRY(validate(mesh, limits));
    return mesh;
}

} // namespace rawframe::mesh
