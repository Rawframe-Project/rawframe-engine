#pragma once

// A view's emitters simulated by Maul VFX: an effect for each set of values
// that decides how particles move, and an instance of it for each emitter,
// which takes how often they are born, how long they live and how fast they
// set off as parameters, new in any frame. What only shows (an emitter's
// sizes, colors, flipbook) is read as a frame is drawn. So only a change of
// the rest needs another instance, beside the one whose particles still fly.
//
// What is in the air stays there until its life ends: a limit holds back
// births, and never takes a particle that was born. Only an emitter that
// goes altogether takes its own along: gone from the World, or past twice the
// number a view draws. One out of the view stands, and seen again it is taken
// through what it missed.

#include "placed.h"
#include "rawframe/base/steps.h"
#include "rawframe/particles/particles.h"

#include <cstdint>
#include <limits>
#include <map>
#include <maul-vfx/instance.h>
#include <maul-vfx/output.h>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace rawframe::particles {

class Particles::Simulation {
public:
    Simulation() = default;
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;
    ~Simulation();

    /// The frame's emitters and their particles added to `drawn` and
    /// `frame.records`, as `Particles::update` says; `clock` is the particle clock at the frame's end, `elapsed`
    /// seconds after the frame before.
    void update(Frame& frame,
                std::vector<Placed>& drawn,
                std::span<const EmitterInstance> emitters,
                const Viewer& viewer,
                const std::map<std::uint64_t, std::uint32_t>& materials,
                const Limits& limits,
                double clock,
                double elapsed);

    /// The next frame's emitters come back from out of the view, all of them.
    void rested() noexcept {
        rested_ = true;
    }

    /// All its particles in the air.
    [[nodiscard]] std::uint32_t flying();

private:
    /// What an effect is compiled from.
    struct Motion {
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
    /// What an instance takes as its parameters: births a second, and the
    /// middle of the seconds they live and of their speed.
    struct Flow {
        float rate = 0;
        float lifetime = 0;
        float speed = 0;

        friend bool operator==(const Flow&, const Flow&) = default;
    };
    /// An effect and how many instances play it: destroyed with the last.
    struct Effect {
        mvfxEffectId id{};
        std::size_t players = 0;
    };
    using Effects = std::map<Motion, Effect>;
    /// An instance an emitter plays. Only its last spawns: one before it
    /// moved its particles by other values, or had no room for a burst, and
    /// lives out its particles' lives.
    struct Stage {
        mvfxInstanceId instance{};
        Effects::iterator effect;
        Flow flow;
        /// The births its rate came to, and those its bursts queued.
        double came = 0;
        std::uint64_t bursted = 0;
        /// The births it had no room for, as a frame last said them.
        std::uint64_t dropped = 0;
    };
    /// Births at one rate, from a time on the particle clock to another
    /// (none while it goes on), whose particles live `longest` at most.
    struct Poured {
        double rate = 0;
        double longest = 0;
        double began = 0;
        double ended = std::numeric_limits<double>::infinity();
    };
    /// A burst in the air, until its last particle may have died.
    struct Burst {
        std::uint32_t count = 0;
        double until = 0;
    };
    /// Where an emitter was, and when on the particle clock.
    struct Point {
        double when = 0;
        std::array<double, 3> at{};
    };
    struct Emitter {
        std::vector<Stage> stages;
        /// What it bore that may still be in the air.
        std::vector<Poured> poured;
        std::vector<Burst> flying;
        std::array<double, 3> position{};
        base::Steps bursts;
        /// How far the next steady birth had come when its last stage stopped,
        /// one when it is due.
        double owed = 0;
        std::uint32_t seed = 0;
        /// The stages it has started.
        std::uint32_t started = 0;
        /// When it last took another motion.
        double changed = -std::numeric_limits<double>::infinity();
        /// Whether a limit holds its births back.
        bool waits = false;
        /// When it left the view, on the particle clock; none while it is kept.
        /// Its particles stand as they were then.
        std::optional<double> left;
        /// Where it went since, `kWayStep` between its points and the last
        /// where it is: from its last jump on, and for as long as any
        /// particle may live.
        std::vector<Point> way;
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
        Flow flow;
        bool jumped = false;
        bool held = false;
        /// Whether it only lets what it has in the air live out its life.
        bool drains = false;
        Emitter* emitter = nullptr;
        /// The most of what is in the air that stays this frame; what it
        /// bursts and what may be born in all; and what is drawn of it.
        std::uint32_t stays = 0;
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
    /// The view's particles given to its emitters, `kept` nearest first: the
    /// rate each has in the long run; and what is born of each this frame,
    /// in the room that what is in the air leaves. One past a limit with
    /// something in the air drains, and one with nothing there goes.
    void share(Frame& frame, std::vector<Kept>& kept, const Limits& limits, double elapsed);
    /// The seconds an emitter has to go through this frame: `elapsed`, or all
    /// since it left the view.
    [[nodiscard]] double passed(const Emitter& emitter, double elapsed) const noexcept;
    /// How long after an emitter left the view all it had in the air is dead.
    [[nodiscard]] static double lasts(const Emitter& emitter) noexcept;
    /// Holds an emitter out of the view for this frame, and notes where it is:
    /// `jumped` there, or gone on its way. The bursts it is told of are missed.
    void stand(const Key& key, const EmitterInstance& instance, bool jumped, const Limits& limits, double elapsed);
    /// Leaves those that come back and would take more to catch up than a frame
    /// may for the next one, `kept` nearest first.
    void bound(std::vector<Kept>& kept, const Limits& limits, double elapsed);
    /// Takes an emitter that comes back through what it missed, along the way
    /// it went, up to the frame's start: all of it while what it left with
    /// lives, and else as long as its particles live.
    void catchUp(const Kept& kept, double elapsed);
    /// The seconds of a step that catches an emitter up through `seconds` with
    /// `particles` at the most: short where it moved, but for as many as take
    /// too long so.
    [[nodiscard]] static double strideOf(const Emitter& emitter, double particles, double seconds) noexcept;
    /// Whether an emitter needs another stage for what it is now, from `when`.
    [[nodiscard]] bool needsStage(const Kept& kept, double when);
    /// Holds the emitters that left the view still, up to as many as a view
    /// plays, those gone the longest let go of first; and lets go of those that
    /// are no more.
    void rest(std::span<const Kept> kept, const Limits& limits);
    void forget(std::map<Key, Emitter>::iterator emitter);
    /// Of the `held` particles an emitter has in the air, the most that are
    /// there still at the frame's end, `elapsed` seconds after its start.
    [[nodiscard]] std::uint32_t staying(Emitter& emitter, std::uint32_t held, double elapsed) const;
    /// The most seconds one of its particles lives.
    [[nodiscard]] static double longestOf(const Motion& motion, const Flow& flow) noexcept;
    /// How long an emitter keeps its motion before it takes another.
    [[nodiscard]] static double between(double longest) noexcept;
    /// Whether a stage plays `motion`, whatever it has room for.
    [[nodiscard]] static bool plays(const Stage& stage, const Motion& motion);
    /// A stage begun for a kept emitter, `at` a place and `when`; the one
    /// before it spawns no more. None begins, and the one before goes on,
    /// while the emitter has as many as it may.
    bool start(const Kept& kept, const std::array<double, 3>& at, double when);
    void stop(Emitter& emitter);
    /// Whether something may be in the air that was born at another rate than
    /// `flow`'s, or to live longer or shorter than `longest`.
    [[nodiscard]] static bool poursOtherwise(const Emitter& emitter, const Flow& flow, double longest);
    /// An emitter bears so many, of so long a life, from `when` on; none at
    /// a rate of nought.
    static void pour(Emitter& emitter, double rate, double longest, double when);
    /// An instance's parameters as `flow` has them from its next step on.
    void set(Stage& stage, const Flow& flow);
    void end(const Stage& stage);
    void prepare(Frame& frame, std::vector<Kept>& kept, const Limits& limits, double elapsed);
    /// Where a kept emitter is `through` of the way it went this frame.
    [[nodiscard]] static std::array<double, 3> along(const Kept& kept, double through);
    /// Every kept emitter moved `through` of the way it went this frame, by
    /// the end of a step of `ticks`.
    void step(std::span<const Kept> kept, double through, std::int64_t ticks);
    /// A kept emitter's burst queued, `through` of the way it went.
    void burst(Frame& frame, const Kept& kept, double through);
    void draw(Frame& frame,
              std::vector<Placed>& drawn,
              std::span<Kept> kept,
              const Viewer& viewer,
              const std::map<std::uint64_t, std::uint32_t>& materials,
              const Limits& limits);
    [[nodiscard]] std::uint32_t alive(const Stage& stage);
    [[nodiscard]] std::uint32_t alive(const Emitter& emitter);

    mvfxContext* context_ = nullptr;
    mvfxLayoutId layout_{};
    std::int64_t ticks_ = 0;
    /// The particle clock at the frame's end.
    double now_ = 0;
    Effects effects_;
    std::map<Key, Emitter> emitters_;
    /// The emitters a frame leaves out as out of its view.
    std::set<Key> away_;
    /// Whether nobody saw the view since the frame before.
    bool rested_ = false;
    std::vector<std::uint32_t> scratch_;
};

} // namespace rawframe::particles
