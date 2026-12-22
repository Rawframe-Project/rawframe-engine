#include "rawframe/mesh/mesh.h"

#include "rawframe/mesh/errors.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace rawframe::mesh {

namespace {

constexpr std::uint8_t kColored = 1;
constexpr std::array<std::uint8_t, kValueSets> kValued = {2, 4};
constexpr std::uint8_t kSkinned = 8;
constexpr std::uint8_t kSecondInfluences = 16;
constexpr std::size_t kHeaderBytes = 8 + (6 * 4);
constexpr std::size_t kLevelBytes = 3 * 4;
constexpr std::size_t kPartBytes = 4 + 4 + 8 + (11 * 4);
constexpr std::size_t kJointBytes = 16 + (16 * 4) + 4 + (6 * 4);
constexpr std::uint32_t kWhole = 65535;

std::unexpected<result::Error> bad(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kMeshDomain, code(MeshError::BadMesh), why);
}

std::unexpected<result::Error> overLimit(std::string_view why) {
    return result::fail(result::ErrorClass::ResourceExhausted, kMeshDomain, code(MeshError::OverLimit), why);
}

result::Status withinLimits(
    std::size_t vertices, std::size_t indices, std::size_t parts, std::size_t joints, const MeshLimits& limits) {
    if (vertices > limits.maximumVertices) {
        return overLimit("a mesh holds more vertices than its limits allow");
    }
    if (indices > limits.maximumIndices) {
        return overLimit("a mesh holds more indices than its limits allow");
    }
    if (parts > limits.maximumParts) {
        return overLimit("a mesh holds more parts than its limits allow");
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
std::size_t
lengthOf(std::uint8_t attributes, std::size_t vertices, std::size_t indices, std::size_t parts, std::size_t joints) {
    std::size_t perVertex = sizeof(Vector3) + sizeof(Shading);
    perVertex += (attributes & kColored) != 0 ? sizeof(std::uint32_t) : 0;
    for (const std::uint8_t kSet : kValued) {
        perVertex += (attributes & kSet) != 0 ? sizeof(Values) : 0;
    }
    perVertex += (attributes & kSkinned) != 0 ? sizeof(Influence) : 0;
    return kHeaderBytes + kLevelBytes + (parts * kPartBytes) + (joints * kJointBytes) + (vertices * perVertex) +
           (indices * 4);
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
    RAWFRAME_TRY(withinLimits(kVertices, mesh.indices.size(), mesh.parts.size(), mesh.joints.size(), limits));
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
    if (std::ranges::any_of(mesh.indices, [kVertices](std::uint32_t index) {
            return index >= kVertices;
        })) {
        return bad("an index of a mesh names a vertex it does not hold");
    }
    std::size_t next = 0;
    for (const Part& kPart : mesh.parts) {
        if (kPart.firstIndex != next || kPart.indexCount == 0 || kPart.indexCount % 3 != 0) {
            return bad("a mesh's parts are whole triangles, in order, with no gap");
        }
        next += kPart.indexCount;
        if (next > mesh.indices.size()) {
            return bad("a mesh's parts run past its indices");
        }
        if (!finite(kPart.bounds.center) || !(kPart.bounds.radius >= 0) || !std::isfinite(kPart.bounds.radius) ||
            !ordered(kPart.bounds.low, kPart.bounds.high) || !(kPart.uvPerMeter >= 0) ||
            !std::isfinite(kPart.uvPerMeter)) {
            return bad("a part's bounds are finite and not turned inside out");
        }
    }
    if (next != mesh.indices.size()) {
        return bad("a mesh's parts cover all of its indices");
    }
    return validateSkin(mesh);
}

result::Result<std::vector<std::byte>> encode(const Mesh& mesh, const MeshLimits& limits) {
    RAWFRAME_TRY(validate(mesh, limits));
    const std::uint8_t kAttributes = attributesOf(mesh);
    Writer out{
        lengthOf(kAttributes, mesh.positions.size(), mesh.indices.size(), mesh.parts.size(), mesh.joints.size())};
    for (const char kCharacter : kCookedMeshSignature) {
        out.put(static_cast<std::byte>(kCharacter));
    }
    out.put(std::byte{kCookedMeshVersion});
    out.put(std::byte{kAttributes});
    out.put(std::uint16_t{0});
    const auto kParts = static_cast<std::uint32_t>(mesh.parts.size());
    out.put(static_cast<std::uint32_t>(mesh.positions.size()));
    out.put(static_cast<std::uint32_t>(mesh.indices.size()));
    out.put(std::uint32_t{1});
    out.put(kParts);
    out.put(static_cast<std::uint32_t>(mesh.joints.size()));
    out.put(std::uint32_t{0});
    // The one level.
    out.put(std::uint32_t{0});
    out.put(kParts);
    out.put(0.0F);
    for (const Part& kPart : mesh.parts) {
        out.put(kPart.firstIndex);
        out.put(kPart.indexCount);
        out.put(kPart.material);
        out.put(kPart.bounds.center);
        out.put(kPart.bounds.radius);
        out.put(kPart.bounds.low);
        out.put(kPart.bounds.high);
        out.put(kPart.uvPerMeter);
    }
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
    std::array<std::uint32_t, 6> counts{};
    in.get(counts);
    const auto [kVertices, kIndices, kLevels, kParts, kJoints, kMorphs] = counts;
    RAWFRAME_TRY(withinLimits(kVertices, kIndices, kParts, kJoints, limits));
    if (kLevels != 1 || kMorphs != 0) {
        return bad("a cooked mesh with levels or morph targets, which nothing draws yet");
    }
    if ((kJoints != 0) != ((kAttributes & kSkinned) != 0)) {
        return bad("a cooked mesh's skin holds joints");
    }
    if (bytes.size() != lengthOf(kAttributes, kVertices, kIndices, kParts, kJoints)) {
        return bad("a cooked mesh is not as long as its counts say");
    }
    std::array<std::uint32_t, 3> level{};
    in.get(level);
    if (level != std::array<std::uint32_t, 3>{0, kParts, 0}) {
        return bad("a cooked mesh's one level is every part, with no error");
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
    }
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
    RAWFRAME_TRY(validate(mesh, limits));
    return mesh;
}

} // namespace rawframe::mesh
