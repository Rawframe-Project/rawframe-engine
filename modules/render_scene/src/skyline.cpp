#include "skyline.h"

#include "probes.h"
#include "rawframe/stand/packed.h"
#include "rawframe/terrain/ground.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

namespace {

constexpr float kWays = kSkylineWays;
constexpr float kWaysARadian = kWays / (2 * std::numbers::pi_v<float>);
/// What stands farther off than this is no longer seen, fading from where it
/// begins to.
constexpr float kReach = 2000;
constexpr float kFades = 1500;
/// A thing that looks smaller than this, its radius over its distance, raises
/// nothing, and a room so small asks for nothing: some two degrees across.
constexpr float kSmallest = 0.015F;
/// How far past its box a room with a picture still takes what stands there for
/// its own.
constexpr float kRoomTakes = 1.25F;
/// And from how far off, in its half sides too, a thing is all outside.
constexpr float kRoomLeaves = 2;
/// Within this many meters each plant of a stand counts by itself, past it a
/// chunk of them as one; between the two both do.
constexpr float kPlants = 60;
constexpr float kChunks = 90;
constexpr float kNoPlants = 120;
/// How far off the land is asked, each time so much farther.
constexpr float kLandFrom = 6;
constexpr float kLandOn = 1.45F;

float faded(float value, float from, float to) noexcept {
    const float kAlong = std::clamp((value - from) / (to - from), 0.0F, 1.0F);
    return 1 - (kAlong * kAlong * (3 - (2 * kAlong)));
}

float dot(const Vector& a, const Vector& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

} // namespace

Skyline::Skyline(std::vector<float>& rises, const std::array<double, 3>& eye, std::span<const ProbeInstance> probes)
    : rises_(&rises), eye_(eye) {
    rises.clear();
    for (const ProbeInstance& kEach : probes) {
        if (kEach.probe.environment == 0 || !(kEach.probe.halfX > 0) || !(kEach.probe.halfY > 0) ||
            !(kEach.probe.halfZ > 0)) {
            continue;
        }
        Room room{.half = {kEach.probe.halfX, kEach.probe.halfY, kEach.probe.halfZ}};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            room.center[axis] = static_cast<float>(kEach.position[axis] - eye[axis]);
        }
        // One that is small from here shows nothing past its windows.
        const float kLarge = std::sqrt(dot(room.half, room.half));
        if (!(kLarge > kSmallest * std::sqrt(dot(room.center, room.center)))) {
            continue;
        }
        room.axes = axesOf(SceneProbe{.turn = unitOf(kEach.rotation)});
        rooms_.push_back(room);
    }
    if (!rooms_.empty()) {
        rises.assign(kSkylineWays, kNothingStands);
    }
}

void Skyline::raise(float x, float top, float z, float wide, float share) noexcept {
    const float kAway = std::sqrt((x * x) + (z * z));
    if (!(top > 0) || !(kAway > wide) || !(share > 0) || kAway >= kReach) {
        return;
    }
    const float kRise = top / kAway * share * faded(kAway, kFades, kReach);
    const float kMiddle = std::atan2(x, z) * kWaysARadian;
    const float kSide = std::atan2(wide, kAway) * kWaysARadian;
    // A thing narrower than a way hides a part of it only.
    const float kFills = std::min(2 * kSide, 1.0F);
    const auto kFirst = static_cast<int>(std::floor(kMiddle - kSide - 1));
    const auto kLast = static_cast<int>(std::ceil(kMiddle + kSide + 1));
    for (int way = kFirst; way <= kLast; ++way) {
        const float kCovers = std::clamp(1 + kSide - std::abs(static_cast<float>(way) - kMiddle), 0.0F, 1.0F);
        constexpr auto kCount = static_cast<int>(kSkylineWays);
        float& rise = (*rises_)[static_cast<std::size_t>(((way % kCount) + kCount) % kCount)];
        rise = std::max(rise, kRise * kFills * kCovers);
    }
}

void Skyline::stand(const Vector& center, float radius, const std::array<Vector, 3>& half, float fills) noexcept {
    const float kHigh = std::abs(half[0][1]) + std::abs(half[1][1]) + std::abs(half[2][1]);
    const float kFar = std::sqrt((center[0] * center[0]) + (center[2] * center[2]));
    if (rooms_.empty() || !(center[1] + kHigh > 0) || !(radius > kSmallest * kFar)) {
        return;
    }
    // What a room is in or has in it is the room's; as the two part it comes in.
    float share = 1;
    for (const Room& kRoom : rooms_) {
        const Vector kTo{center[0] - kRoom.center[0], center[1] - kRoom.center[1], center[2] - kRoom.center[2]};
        float apart = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const Vector& kAlong = kRoom.axes[axis];
            const float kReaches =
                std::abs(dot(half[0], kAlong)) + std::abs(dot(half[1], kAlong)) + std::abs(dot(half[2], kAlong));
            const float kGap = (std::abs(dot(kTo, kAlong)) - kReaches) / kRoom.half[axis];
            apart = std::max(apart, 1 - faded(kGap, kRoomTakes, kRoomLeaves));
        }
        share = std::min(share, apart);
    }
    if (!(share > 0)) {
        return;
    }
    // The two axes that lie most level carry it along the ground; a long wall
    // goes past the eye, so it stands in pieces no wider than it is near.
    std::array<Vector, 3> axes = half;
    std::ranges::sort(axes, {}, [](const Vector& each) {
        return std::abs(each[1]) / std::max(std::sqrt(dot(each, each)), 1e-6F);
    });
    const auto kLong = [](const Vector& each) {
        return std::sqrt((each[0] * each[0]) + (each[2] * each[2]));
    };
    const float kNear = std::max(kFar - radius, 2.0F);
    const auto kPieces = [&](const Vector& each) {
        return static_cast<int>(std::clamp(std::ceil(4 * kLong(each) / kNear), 1.0F, 16.0F));
    };
    const int kAcross = kPieces(axes[0]);
    const int kDown = kPieces(axes[1]);
    // What hangs over the eye hides no more than its own height, and what is seen
    // through, as wires are, no more than it fills.
    const float kTall = std::min(center[1] + kHigh, 2 * kHigh) * fills;
    const float kWide =
        std::max(kLong(axes[0]) / static_cast<float>(kAcross), kLong(axes[1]) / static_cast<float>(kDown));
    // As the thing grows out of what is too small to see.
    const float kSeen = share * (1 - faded(radius, kSmallest * kFar, 2 * kSmallest * kFar));
    for (int across = 0; across < kAcross; ++across) {
        const float kU = ((2 * static_cast<float>(across)) + 1) / static_cast<float>(kAcross) - 1;
        for (int down = 0; down < kDown; ++down) {
            const float kV = ((2 * static_cast<float>(down)) + 1) / static_cast<float>(kDown) - 1;
            raise(center[0] + (kU * axes[0][0]) + (kV * axes[1][0]),
                  kTall,
                  center[2] + (kU * axes[0][2]) + (kV * axes[1][2]),
                  kWide,
                  kSeen);
        }
    }
}

void Skyline::land(std::span<const SceneGround> grounds) noexcept {
    // Each with where it begins and ends from the eye, a cell wider: most of
    // them have nothing under a point, and that is told without asking.
    struct Lies {
        const SceneGround* ground = nullptr;
        std::array<double, 2> from{};
        std::array<double, 2> to{};
    };
    std::vector<Lies> lies;
    for (const SceneGround& kGround : grounds) {
        if (rooms_.empty() || kGround.ground == nullptr) {
            continue;
        }
        const terrain::Terrain& kTerrain = kGround.ground->terrain;
        const std::array<double, 2> kAt = {kGround.position[0] - eye_[0], kGround.position[2] - eye_[2]};
        lies.push_back({.ground = &kGround,
                        .from = {kAt[0] - kTerrain.cell, kAt[1] - kTerrain.cell},
                        .to = {kAt[0] + (kTerrain.columns * kTerrain.cell), kAt[1] + (kTerrain.rows * kTerrain.cell)}});
    }
    if (lies.empty()) {
        return;
    }
    for (std::size_t way = 0; way < kSkylineWays; ++way) {
        (*rises_)[way] = std::max((*rises_)[way], 0.0F);
        const float kAngle = static_cast<float>(way) / kWaysARadian;
        const float kX = std::sin(kAngle);
        const float kZ = std::cos(kAngle);
        for (float away = kLandFrom; away < kReach; away *= kLandOn) {
            const auto kPointX = static_cast<double>(kX * away);
            const auto kPointZ = static_cast<double>(kZ * away);
            for (const Lies& kLies : lies) {
                if (kPointX < kLies.from[0] || kPointX > kLies.to[0] || kPointZ < kLies.from[1] ||
                    kPointZ > kLies.to[1]) {
                    continue;
                }
                const SceneGround& kGround = *kLies.ground;
                const std::optional<double> kHeight = terrain::heightAt(kGround.ground->terrain,
                                                                        eye_[0] + kPointX - kGround.position[0],
                                                                        eye_[2] + kPointZ - kGround.position[2]);
                if (kHeight.has_value()) {
                    const auto kTop = static_cast<float>(*kHeight + kGround.position[1] - eye_[1]);
                    (*rises_)[way] = std::max((*rises_)[way], kTop / away * faded(away, kFades, kReach));
                }
            }
        }
    }
}

void Skyline::wood(std::span<const SceneStand> stands) noexcept {
    if (rooms_.empty()) {
        return;
    }
    for (const SceneStand& kStand : stands) {
        Vector at{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at[axis] = static_cast<float>(kStand.position[axis] - eye_[axis]);
        }
        for (std::size_t each = 0; each < kStand.stand->chunks.size(); ++each) {
            const stand::Chunk& kChunk = kStand.stand->chunks[each];
            const float kX = at[0] + ((kChunk.least[0] + kChunk.most[0]) / 2);
            const float kZ = at[2] + ((kChunk.least[2] + kChunk.most[2]) / 2);
            const float kAway = std::sqrt((kX * kX) + (kZ * kZ));
            if (kAway >= kReach) {
                continue;
            }
            const float kWide = std::max(kChunk.most[0] - kChunk.least[0], kChunk.most[2] - kChunk.least[2]) / 2;
            raise(kX, at[1] + kChunk.most[1], kZ, kWide, 1 - faded(kAway, kPlants, kChunks));
            const float kEach = faded(kAway, kChunks, kNoPlants);
            const std::size_t kFirst = each * stand::kChunkPlants;
            const std::size_t kEnd = std::min(kFirst + stand::kChunkPlants, kStand.stand->plants.size());
            for (std::size_t plant = kFirst; kEach > 0 && plant < kEnd; ++plant) {
                const stand::Standing kIs = stand::standingOf(kChunk, kStand.stand->plants[plant]);
                const stand::PackedKind& kKind = kStand.stand->kinds[kIs.kind];
                raise(at[0] + kIs.at[0],
                      at[1] + kIs.at[1] + (kKind.height * kIs.high),
                      at[2] + kIs.at[2],
                      kKind.reach * kIs.wide / 2,
                      kEach);
            }
        }
    }
}

} // namespace rawframe::render_scene
