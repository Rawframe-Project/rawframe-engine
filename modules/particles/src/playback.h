#pragma once

// The visual effects a view's entities play, simulated by Maul VFX: an
// effect of it for each document, and an instance for each time an entity
// started one. An instance goes once its last particle has died, and what
// an effect left in the air stays while its entity moves on.

#include "placed.h"
#include "rawframe/particles/particles.h"

#include <map>
#include <maul-vfx/instance.h>
#include <maul-vfx/output.h>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::particles {

class Particles::Playback {
public:
    explicit Playback(Documents documents) noexcept;
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;
    ~Playback();

    /// The frame's effects stepped to `clock`, the particle clock at its
    /// end, and their particles added to `frame.records` and `drawn`, the
    /// nearest effects first. An effect has its emitters' capacities of the
    /// view's particles to itself, beside the `flying` others there are.
    /// What is in the air stays: a nearer effect that needs a farther one's
    /// room stops it, and starts once what it left has died. What the
    /// effects leave of the view's particles is the answer.
    std::uint32_t update(Frame& frame,
                         std::vector<Placed>& drawn,
                         std::span<const VfxInstance> effects,
                         const Viewer& viewer,
                         const std::map<std::uint64_t, std::uint32_t>& materials,
                         const Limits& limits,
                         std::uint32_t flying,
                         double clock,
                         double elapsed);

private:
    using Document = std::shared_ptr<const vfx::Vfx>;
    /// A document made into an effect, or refused, and how many instances
    /// play it.
    struct Effect {
        mvfxEffectId id{};
        bool made = false;
        std::uint32_t capacity = 0;
        std::size_t players = 0;
    };
    using EffectKey = std::pair<Document, bool>;
    using Effects = std::map<EffectKey, Effect>;
    struct Stage {
        mvfxInstanceId instance{};
        Effects::iterator effect;
    };
    /// An entity's effect: its instances, only the last still emitting and
    /// that while `playing`.
    struct Player {
        std::vector<Stage> stages;
        std::array<double, 3> position{};
        std::array<float, 4> rotation{0, 0, 0, 1};
        std::uint32_t restarts = 0;
        std::uint32_t started = 0;
        /// Whether its last instance still emits.
        bool playing = false;
        /// The document it played through, which does not play again until
        /// the entity starts it over or stops it.
        Document spent;
        /// What all it plays may hold.
        [[nodiscard]] std::uint32_t holds() const;
    };
    using Key = std::pair<world::EntityHandle, std::uint32_t>;
    struct Kept {
        const VfxInstance* instance = nullptr;
        /// Where it is and how it is turned; the last it was where its pose
        /// is not sound.
        std::array<double, 3> position{};
        std::array<float, 4> rotation{0, 0, 0, 1};
        /// How far it counts as, nearer than it is while it plays.
        float distance = 0;
        Player* player = nullptr;
        bool jumped = false;
        /// What it names; whether it is to play that now; and whether it is
        /// among those the view has room for in the long run.
        Document document;
        std::uint32_t capacity = 0;
        bool wanted = false;
        bool planned = false;
    };

    bool open(const Limits& limits);
    [[nodiscard]] Document documentOf(std::uint64_t id) const;
    /// The effect of a document, made the first time; none where it is
    /// refused.
    Effects::iterator effectOf(const Document& document, bool sorted);
    /// The values an entity gives the first parameters of what it plays.
    void giveParameters(mvfxInstanceId playing, const VfxInstance& instance, const vfx::Vfx& effect);
    void end(const Stage& stage);
    void end(Player& player);
    void start(Player& player, const VfxInstance& instance, const Document& document, bool sorted);
    /// The effects that can play, nearest first, those the view has room for
    /// in the long run said so.
    [[nodiscard]] std::vector<Kept>
    choose(Frame& frame, std::span<const VfxInstance> effects, const Viewer& viewer, const Limits& limits);
    /// The effects that play or have something in the air, their players
    /// brought to what their entities say, in `room`, which is what is left
    /// of the view's particles after them.
    [[nodiscard]] std::vector<Kept> keep(Frame& frame,
                                         std::span<const VfxInstance> effects,
                                         const Viewer& viewer,
                                         const Limits& limits,
                                         double elapsed,
                                         std::uint32_t& room);
    void step(std::span<const Kept> kept, const Viewer& viewer, double through, std::int64_t ticks);
    void draw(Frame& frame,
              std::vector<Placed>& drawn,
              std::span<const Kept> kept,
              const Viewer& viewer,
              const std::map<std::uint64_t, std::uint32_t>& materials);

    Documents documents_;
    mvfxContext* context_ = nullptr;
    mvfxLayoutId layout_{};
    std::int64_t ticks_ = 0;
    Effects effects_;
    std::map<Key, Player> players_;
    std::vector<std::uint32_t> scratch_;
};

} // namespace rawframe::particles
