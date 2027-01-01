#pragma once

// What of Maul Anim the module uses: a skeleton built for it, its poses, and what is
// built from clips. Everything of the library goes through here.

#include "rawframe/animation/pose.h"
#include "rawframe/base/assert.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-anim/blend.h>
#include <maul-anim/build.h>
#include <maul-anim/clip.h>
#include <maul-anim/pose.h>
#include <maul-anim/skeleton.h>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::animation {

/// Memory as the library asks for it: a file's alignment is the strictest.
class Bytes {
public:
    explicit Bytes(std::size_t size) : words_((size + sizeof(Word) - 1) / sizeof(Word)), size_(size) {
    }
    [[nodiscard]] void* data() noexcept {
        return words_.data();
    }
    [[nodiscard]] const void* data() const noexcept {
        return words_.data();
    }
    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }

private:
    struct alignas(64) Word {
        std::array<std::byte, 64> bytes;
    };
    std::vector<Word> words_;
    std::size_t size_;
};

struct Destroyed {
    void operator()(maniBuilder* builder) const noexcept {
        maniDestroyBuilder(builder);
    }
};
using Builder = std::unique_ptr<maniBuilder, Destroyed>;

/// None where there is no memory for one.
[[nodiscard]] Builder builderOf();
/// The file `builder` built last.
[[nodiscard]] std::optional<Bytes> built(const Builder& builder);

[[nodiscard]] maniTransform asTheirs(const Transform& from) noexcept;
[[nodiscard]] Transform asOurs(const maniTransform& from) noexcept;

struct PoseSkeleton {
    Bytes file{0};
    maniSkeleton skeleton{};
    /// Each bone of the skeleton by its place in the library's order, which is depth first.
    std::vector<std::uint32_t> places;
};

/// A weight as the library takes it, from nought to one; nought for what is no number.
[[nodiscard]] inline float weightOf(double weight) noexcept {
    return weight > 0 ? static_cast<float>(std::min(weight, 1.0)) : 0.0F;
}

/// A call of the library that only a mistake in the engine can fail: what a game or a
/// server sends is looked at before it comes here.
inline void must(maniResult result) noexcept {
    RAWFRAME_CHECK(result == mani_success, "a call as the library asks for it");
}

/// A pose's inside, for the module's own.
struct Posing {
    [[nodiscard]] static Pose of(std::shared_ptr<const PoseSkeleton> rig) {
        return Pose{std::move(rig)};
    }
    [[nodiscard]] static maniPose* theirs(Pose& pose) noexcept {
        return pose.pose_.get();
    }
    [[nodiscard]] static const maniPose* theirs(const Pose& pose) noexcept {
        return pose.pose_.get();
    }
    [[nodiscard]] static const std::shared_ptr<const PoseSkeleton>& rig(const Pose& pose) noexcept {
        return pose.rig_;
    }
    /// Makes `pose` one of the skeleton `like` is of, its bones anywhere.
    static void as(Pose& pose, const Pose& like) {
        if (pose.rig_ != like.rig_) {
            pose = Pose{like.rig_};
        }
    }
    /// `share` of the way from `from` to `to`, of one kind and one skeleton, into a third.
    static void blend(const Pose& from, const Pose& to, double share, Pose& into);
};

} // namespace rawframe::animation
