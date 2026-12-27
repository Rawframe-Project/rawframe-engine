// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Players: what
// writes targets. A player plays a sealed clip on targets bound to its
// slots, by Web Animations' procedures on the host's clock; a transition
// is a player too. A player not kept ends by committing its last value
// into its targets' base values and is then freed, its id stale.

#ifndef MAUL_TWEEN_PLAYER_H
#define MAUL_TWEEN_PLAYER_H

#include "maul-tween/base.h"
#include "maul-tween/clip.h"
#include "maul-tween/context.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A player, by a generation-checked id; zero is null.
    typedef struct mtwnPlayerId
    {
        uint32_t index1;
        uint32_t generation;
    } mtwnPlayerId;

    // How a player's value goes onto what lies under it (Web Animations'
    // composite operations; accumulate is addition for every value kind).
    typedef int32_t mtwnComposite;
    enum
    {
        // The player's value, mixed toward by its weight.
        mtwn_compositeReplace = 0,
        // The value under it plus the player's, times its weight.
        mtwn_compositeAdd = 1,
    };

    // A slot of a clip bound to a target, with how it composes there.
    // Start from mtwnMakeBinding.
    typedef struct mtwnBinding
    {
        // A slot of the clip, bound by one binding of the player at most.
        uint32_t slot;
        mtwnComposite composite;
        // A live target of the value kind the slot's tracks hold.
        mtwnTargetId target;
        // In [0, 1]: how far from what lies under it toward the composited
        // value.
        float weight;
    } mtwnBinding;

    /// Makes a binding of a slot to a target: replace, at full weight.
    ///
    /// @param slot    The clip's slot.
    /// @param target  The target.
    /// @return The binding.
    /// @par Thread safety
    /// Safe from any thread.
    static inline mtwnBinding mtwnMakeBinding(uint32_t slot, mtwnTargetId target)
    {
#ifdef __cplusplus
        mtwnBinding binding = {};
#else
    mtwnBinding binding = {0};
#endif
        binding.slot = slot;
        binding.target = target;
        binding.weight = 1.0f;
        return binding;
    }

    // How a player is made. Start from mtwnDefaultClipPlayerDef.
    typedef struct mtwnClipPlayerDef
    {
        // Set by mtwnDefaultClipPlayerDef; checked by mtwnCreateClipPlayer.
        uint32_t cookie;
        // A sealed clip.
        mtwnClipId clip;
        // The number of bindings.
        uint32_t bindingCount;
        // Its slots' targets, copied; each slot at most once and used by the
        // clip's tracks, each target alive and of the slot's kind, each
        // composite known and weight in [0, 1]; a slot left out plays on
        // nothing.
        const mtwnBinding* bindings;
        // Whether it plays at once, starting at the next update.
        bool play;
        // Whether it is kept when it finishes; otherwise it commits what it
        // fills forward as its targets' bases and is freed.
        bool keep;
        // Whether it plays on under reduced motion: a
        // fade, a color, or motion essential to what it shows; the others
        // finish at once if their end is finite.
        bool essential;
        // The playback rate: 0, which holds, or from MTWN_MIN_RATE to
        // MTWN_RATE_LIMIT in size; negative plays backwards.
        double rate;
        // In [0, 1]: scales every binding's weight; mtwnClipPlayer_SetWeight
        // changes it while it plays. A float, as a binding's weight and
        // the values it blends are.
        float weight;
    } mtwnClipPlayerDef;

// The cookie mtwnDefaultClipPlayerDef sets and mtwnCreateClipPlayer checks.
#define MTWN_CLIP_PLAYER_DEF_COOKIE 0x59414C50u

// The largest size of a clip's player's rate, 2^20. A rate change keeps
// the current time as Web Animations does, by the start time, so to
// within an ulp of the host time times the rate: at this limit and 10^7 s
// of host time (116 days), 2 ms. A rate past it is refused as misuse.
#define MTWN_RATE_LIMIT 1048576.0

// The smallest size of a clip's player's rate other than 0, 2^-20, the
// inverse of MTWN_RATE_LIMIT. A smaller rate would overflow the start
// time (MTWN_SEEK_LIMIT); one below it is refused as misuse.
#define MTWN_MIN_RATE 0x1p-20

    /// Makes a player def: no clip, no bindings, playing at once at rate 1
    /// and full weight, freed when it ends.
    ///
    /// @return The def.
    /// @par Thread safety
    /// Safe from any thread.
    static inline mtwnClipPlayerDef mtwnDefaultClipPlayerDef(void)
    {
#ifdef __cplusplus
        mtwnClipPlayerDef def = {};
#else
    mtwnClipPlayerDef def = {0};
#endif
        def.cookie = MTWN_CLIP_PLAYER_DEF_COOKIE;
        def.play = true;
        def.rate = 1.0;
        def.weight = 1.0f;
        return def;
    }

    // A player's play state, Web Animations'.
    typedef int32_t mtwnPlayState;
    enum
    {
        // No current time: it has no effect.
        mtwn_playIdle = 0,
        // Its current time moves with the host's.
        mtwn_playRunning = 1,
        // Its current time is held.
        mtwn_playPaused = 2,
        // At the end of its playback direction.
        mtwn_playFinished = 3,
    };

    // A player as it is, at the last update's time.
    typedef struct mtwnClipPlayerState
    {
        // Seconds into the clip; NaN when idle.
        double currentTime;
        double rate;
        // The clip's duration.
        double duration;
        mtwnPlayState state;
        // Whether it waits for the next update to start.
        bool pending;
        // Whether it runs under reduced motion though not essential: its
        // end is infinite or its rate 0, so it could not finish.
        // The host's to keep, seek or stop.
        bool playsOnReduced;
    } mtwnClipPlayerState;

    /// Makes a player of a sealed clip, which it holds busy until it is
    /// freed; it starts at the next update if the def says play, else idle.
    ///
    /// @param context    The context.
    /// @param def        The def.
    /// @param playerOut  Receives the player's id, or the null id on failure.
    /// @return mtwn_success; mtwn_errorInvalid for a null argument, a def
    ///         without its cookie, a rate NaN, a weight outside [0, 1], a
    ///         binding outside the above; mtwn_errorLimit for a rate above
    ///         MTWN_RATE_LIMIT in size, or other than 0 below
    ///         MTWN_MIN_RATE; mtwn_errorStale for a clip that is not
    ///         alive; mtwn_errorState for one not sealed;
    ///         mtwn_errorCapacity when the context holds its capacity of
    ///         players or of bindings. Whether a slot is bound twice is
    ///         checked last, after the rate's limit and the capacities: a
    ///         def that binds a slot twice gets mtwn_errorLimit or
    ///         mtwn_errorCapacity where either applies. The checks take
    ///         time linear in the bindings and the clip's slots.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnCreateClipPlayer(mtwnContext* context,
                                                            const mtwnClipPlayerDef* def,
                                                            mtwnPlayerId* playerOut);

    /// Plays a clip's player, as Web Animations plays an animation with
    /// auto-rewind: from the start (or the end, backwards) when idle, at
    /// its end or before its start; a paused player resumes. One that needs
    /// a start time takes the next update's.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @return mtwn_success; mtwn_errorInvalid for a null context;
    ///         mtwn_errorStale for an id that names no live player;
    ///         mtwn_errorInvalid for a transition; mtwn_errorState
    ///         backwards from an end that is infinite.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Play(mtwnContext* context,
                                                           mtwnPlayerId player);

    /// Pauses a clip's player at its current time, or at its start (its
    /// end, backwards) when idle.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @return As mtwnClipPlayer_Play.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Pause(mtwnContext* context,
                                                            mtwnPlayerId player);

    /// Reverses a clip's player: negates its rate, keeping its current time,
    /// and plays it with auto-rewind; refused, and nothing changed, when that
    /// would play an infinite clip backwards from its end.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @return As mtwnClipPlayer_Play.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Reverse(mtwnContext* context,
                                                              mtwnPlayerId player);

    /// Finishes a clip's player: its current time goes to the end of its
    /// playback direction, the clip's end forwards, 0 backwards, crossing
    /// what lies before it, its records at once. The next update writes its
    /// targets.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @return As mtwnClipPlayer_Play; mtwn_errorState also for a rate of 0 or
    ///         an infinite clip played forwards.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Finish(mtwnContext* context,
                                                             mtwnPlayerId player);

    /// Cancels a clip's player: it becomes idle, without effect, and is
    /// kept, to be played again; a cancel record says so if it had a time.
    /// The next update takes its values off its targets.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @return As mtwnClipPlayer_Play.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Cancel(mtwnContext* context,
                                                             mtwnPlayerId player);

    /// Seeks a clip's player to a current time, jumping: what lies between
    /// is not crossed, and a seek record says so (mtwnClipPlayer_Sweep crosses
    /// it). Seeks by progress and label jump too. The player is at the time
    /// at once, and the next update, at the same host time or a later one,
    /// writes its targets.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @param seconds  The time into the clip, at most MTWN_SEEK_LIMIT in
    ///                 size.
    /// @return As mtwnClipPlayer_Play; mtwn_errorInvalid also for a NaN time;
    ///         mtwn_errorLimit for one past MTWN_SEEK_LIMIT in size,
    ///         infinity included.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Seek(mtwnContext* context,
                                                           mtwnPlayerId player, double seconds);

    /// Seeks a clip's player to a time crossing everything between, as an
    /// update sweeping there would: its records come at once, at the last
    /// update's time. An idle player, with no time to sweep from, crosses
    /// what lies at the time it reaches, as a first update does and as
    /// mtwnClipPlayer_Finish does. A seek otherwise jumps, leaving a seek
    /// record. The next update writes its targets, as after a seek.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @param seconds  The time into the clip, at most MTWN_SEEK_LIMIT in
    ///                 size.
    /// @return As mtwnClipPlayer_Seek.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_Sweep(mtwnContext* context,
                                                            mtwnPlayerId player, double seconds);

    /// Seeks a clip's player to a share of its clip's duration.
    ///
    /// @param context   The context.
    /// @param player    A clip's player.
    /// @param progress  The share, not NaN; the duration must be finite.
    /// @return As mtwnClipPlayer_Seek, mtwn_errorLimit for a time, the share
    ///         times the duration, past MTWN_SEEK_LIMIT in size;
    ///         mtwn_errorInvalid also for an infinite duration.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_SeekProgress(mtwnContext* context,
                                                                   mtwnPlayerId player,
                                                                   double progress);

    /// Seeks a clip's player to a label of its clip's root.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @param key      The label's key.
    /// @return As mtwnClipPlayer_Play; mtwn_errorInvalid also for no such
    ///         label; mtwn_errorLimit for one past MTWN_SEEK_LIMIT in size.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_SeekLabel(mtwnContext* context,
                                                                mtwnPlayerId player, uint32_t key);

    /// Sets a clip's player's rate, keeping its current time: as Web
    /// Animations' seamless update of the playback rate keeps it, by the
    /// start time, so to within an ulp of the host time times the rate (see
    /// MTWN_RATE_LIMIT). A moving player takes the rate at the next update;
    /// an idle or paused one at once. A finished player runs at the new rate
    /// from the time it holds, its start time set again from it: a positive
    /// rate keeps it finished there, a negative one plays it back from
    /// there at once, as Chrome does. Web Animations' procedures differ
    /// there (docs/internals/timing.md).
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @param rate     0, which holds, or from MTWN_MIN_RATE to
    ///                 MTWN_RATE_LIMIT in size; negative plays backwards.
    ///                 NaN is refused with mtwn_errorInvalid and another
    ///                 with mtwn_errorLimit, as misuse, the player
    ///                 unchanged.
    /// @return As mtwnClipPlayer_Play; mtwn_errorInvalid also for a NaN rate;
    ///         mtwn_errorLimit for a rate other than 0 outside
    ///         [MTWN_MIN_RATE, MTWN_RATE_LIMIT] in size.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_SetRate(mtwnContext* context,
                                                              mtwnPlayerId player, double rate);

    /// Sets a clip's player's weight, which scales its bindings' from the
    /// next update: a layer faded in or out.
    ///
    /// @param context  The context.
    /// @param player   A clip's player.
    /// @param weight   In [0, 1].
    /// @return As mtwnClipPlayer_Play; mtwn_errorInvalid also for a weight
    ///         outside [0, 1].
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_SetWeight(mtwnContext* context,
                                                                mtwnPlayerId player, float weight);

    /// Reads a clip's player's state at the last update's time.
    ///
    /// @param context   The context.
    /// @param player    A clip's player.
    /// @param stateOut  Receives the state, zero on failure but mtwn_errorBusy,
    ///                  which leaves it.
    /// @return mtwn_success; mtwn_errorInvalid for a null context or
    ///         stateOut; mtwn_errorStale for an id that names no live
    ///         player; mtwn_errorInvalid for a transition; mtwn_errorBusy
    ///         when called from the host's code while the update's clip
    ///         players run on its task system, which may be writing what the
    ///         call reads.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnClipPlayer_GetState(const mtwnContext* context,
                                                               mtwnPlayerId player,
                                                               mtwnClipPlayerState* stateOut);

    /// Stops a player without committing: its targets show their base
    /// values again at once.
    ///
    /// @param context  The context.
    /// @param player   The player.
    /// @return mtwn_success; mtwn_errorInvalid for a null context;
    ///         mtwn_errorStale for an id that names no live player, as one
    ///         that ended does: not counted as misuse for an id the context
    ///         handed out, a kept player's too, since a player may free
    ///         itself at an end the update decides, but counted for one
    ///         never handed out, the null id among them.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_NODISCARD MTWN_API mtwnResult mtwnDestroyPlayer(mtwnContext* context, mtwnPlayerId player);

    /// Tells whether an id names a live player: one that has not ended, been
    /// replaced or been destroyed. Not counted as misuse.
    ///
    /// @param context  The context, or NULL.
    /// @param player   The id.
    /// @return Whether the player is alive.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MTWN_API bool mtwnPlayer_IsValid(const mtwnContext* context, mtwnPlayerId player);

#ifdef __cplusplus
}
#endif

#endif
