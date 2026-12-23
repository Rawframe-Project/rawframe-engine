#pragma once

// Finding what a ray meets among triangles, in plain code on one thread, the
// same bits on every platform: what a cook works out light by, and what a
// game could for a place it built while it was played.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::light_volume {

using Vector3 = std::array<float, 3>;

/// A triangle, counter-clockwise from its front.
struct Face {
    std::array<Vector3, 3> corners{};

    friend bool operator==(const Face&, const Face&) noexcept = default;
};

/// What a ray meets first.
struct Meeting {
    /// How far along the ray, in lengths of its direction.
    float along = 0;
    /// The face it meets, by its place in what the tracer was made of.
    std::uint32_t face = 0;
    /// Whether from its back.
    bool back = false;
};

/// Faces, sorted so that a ray looks at few of them.
class Tracer {
public:
    /// Copies `faces`; one with a corner that is no finite number is never
    /// met.
    explicit Tracer(std::span<const Face> faces);

    /// The first face met from `from` along `way`, nearer than `most` lengths
    /// of it; none where nothing is. Two faces that share an edge leave no
    /// gap at it. Of two met at one distance, the one that came first in the
    /// span.
    [[nodiscard]] std::optional<Meeting> met(const Vector3& from, const Vector3& way, float most) const noexcept;

private:
    /// A box and what is in it: two boxes, the first of them the next in the
    /// list, or up to four faces.
    struct Box {
        Vector3 low{};
        Vector3 high{};
        /// The second box's place, or the first face's.
        std::uint32_t second = 0;
        /// How many faces, nought for a box of boxes.
        std::uint32_t count = 0;
    };

    void fill(std::uint32_t box, std::uint32_t first, std::uint32_t count);

    std::vector<Face> faces_;
    /// Each face's place in the span it came from.
    std::vector<std::uint32_t> places_;
    std::vector<Box> boxes_;
};

} // namespace rawframe::light_volume
