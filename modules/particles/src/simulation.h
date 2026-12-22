#pragma once

// A view's emitters simulated by Maul VFX: an effect for each set of values
// that decides how particles are born and move, and the instances of it
// each emitter plays. What only shows (an emitter's sizes, colors, flipbook)
// is read as a frame is drawn, so changing it needs no new effect.

#include "rawframe/particles/particles.h"

#include <cstdint>
#include <map>
#include <maul-vfx/instance.h>
#include <maul-vfx/output.h>
#include <span>
#include <vector>

namespace rawframe::particles {

class Particles::Simulation {
public:
    Simulation() = default;
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;
    ~Simulation();

    /// The frame's emitters and their particles, as `Particles::update`
    /// says; `clock` is the particle clock at the frame's end, `elapsed`
    /// seconds after the frame before.
    void update(Frame& frame,
                std::span<const EmitterInstance> emitters,
                const Viewer& viewer,
                const std::map<std::uint64_t, std::uint32_t>& materials,
                const Limits& limits,
                double clock,
                double elapsed);

private:
    /// What an effect is compiled from.
    struct Motion {
        float rate = 0;
        float lifetime = 0;
        float speed = 0;
        float spread = 0;
        float radius = 0;
        std::array<float, 3> acceleration{};
        float drag = 0;
        float variation = 0;
        float inherit = 0;
        std::uint32_t capacity = 0;
        bool bursts = false;
        bool sorted = false;

        friend auto operator<=>(const Motion&, const Motion&) = default;
    };
    /// An effect and how many instances play it: destroyed with the last.
    struct Effect {
        mvfxEffectId id{};
        std::size_t players = 0;
    };
    using Effects = std::map<Motion, Effect>;
    /// An instance an emitter plays. Only its last spawns: one before it
    /// played other values, or had no room for a burst, and lives out its
    /// particles' lives.
    struct Stage {
        mvfxInstanceId instance{};
        Effects::iterator effect;
    };
    struct Emitter {
        std::vector<Stage> stages;
        std::array<double, 3> position{};
        std::uint32_t bursts = 0;
        /// How far the next steady birth has come, nought to one.
        double owed = 0;
        std::uint32_t seed = 0;
        /// The stages it has started and the numbers its bursts have drawn.
        std::uint32_t started = 0;
        std::uint32_t drawn = 0;
    };
    /// An emitter's identity across frames: its entity and which of the
    /// game's components of its kind it is.
    using Key = std::pair<world::EntityHandle, std::uint32_t>;
    /// An emitter kept for the view: what it is, how far it is, its values
    /// held to the limit points, and whether it jumped since the frame
    /// before.
    struct Kept {
        const EmitterInstance* instance = nullptr;
        float distance = 0;
        Motion motion;
        bool jumped = false;
        bool held = false;
        Emitter* emitter = nullptr;
        /// The most it may hold alive, of its own limit and the view's;
        /// what it bursts and what may be born in all this frame; and what
        /// is drawn of it.
        std::uint32_t room = 0;
        std::uint32_t burst = 0;
        std::uint32_t births = 0;
        std::uint32_t count = 0;
    };

    bool open(const Limits& limits);
    [[nodiscard]] std::vector<Kept> keep(Frame& frame,
                                         std::span<const EmitterInstance> emitters,
                                         const Viewer& viewer,
                                         const Limits& limits,
                                         double elapsed);
    [[nodiscard]] bool showsParticles(const Emitter& emitter, float widest, const Viewer& viewer);
    /// The view's particles given to its emitters, `kept` nearest first:
    /// what each may hold, its rate and its bursts held to that; one with
    /// nothing left for it goes.
    void share(Frame& frame, std::vector<Kept>& kept, const Limits& limits, double elapsed);
    /// Whether a stage plays `motion`, whatever it has room for.
    [[nodiscard]] static bool plays(const Stage& stage, const Motion& motion);
    /// A stage begun for a kept emitter, `at` a place; the one before it
    /// spawns no more.
    bool start(const Kept& kept, const std::array<double, 3>& at);
    void end(const Stage& stage);
    /// An emitter's oldest stages ended until it holds `room` at most.
    void trim(Emitter& emitter, std::uint32_t room);
    void prepare(Frame& frame, std::vector<Kept>& kept);
    /// Where a kept emitter is `through` of the way it went this frame.
    [[nodiscard]] static std::array<double, 3> along(const Kept& kept, double through);
    /// Every kept emitter moved `through` of the way it went this frame, by
    /// the end of a step of `ticks`.
    void step(std::span<const Kept> kept, double through, std::int64_t ticks);
    /// A kept emitter's burst queued, `through` of the way it went.
    void burst(Frame& frame, const Kept& kept, double through);
    void draw(Frame& frame,
              std::span<Kept> kept,
              const Viewer& viewer,
              const std::map<std::uint64_t, std::uint32_t>& materials,
              const Limits& limits);
    [[nodiscard]] std::uint32_t alive(const Stage& stage);
    [[nodiscard]] std::uint32_t alive(const Emitter& emitter);

    mvfxContext* context_ = nullptr;
    mvfxLayoutId layout_{};
    std::int64_t ticks_ = 0;
    Effects effects_;
    std::map<Key, Emitter> emitters_;
    std::vector<std::uint32_t> scratch_;
};

} // namespace rawframe::particles
