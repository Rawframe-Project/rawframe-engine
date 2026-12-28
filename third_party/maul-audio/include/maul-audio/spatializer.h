// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Spatial part's root. A spatializer has two sides. The simulation
// side, called from the host's own threads or tasks, makes sources, sets
// their poses and runs steps that work out what the direct path does to
// each source. The rendering side, on the audio thread, latches the
// newest step and reads each source's result without allocating, locking
// or waiting; a step is published whole, never torn. The host passes the
// results to the direct effect and to the binaural effect or a panner.
//
// The simulation side's calls that compute or check floats (creating a
// spatializer or a source, setting poses and materials, steps, probe
// sets and bakes, loading a bake) and every task they hand the task
// hooks run in round to nearest with subnormals kept, and leave
// the thread's floating-point mode as they found it: a host's
// flush-to-zero, denormals-are-zero or rounding mode changes no result.
// The ray queries are called in the library's mode too, not the
// thread's; the allocator and the task hooks' enqueueTask and finishTask
// run in the thread's own. The rendering side never changes the mode.
//
// Positions are in metres in the host's world, right-handed with +y up;
// an orientation turns the frame of the listener or a source (+x right,
// +y up, -z ahead) into the world's.

#ifndef MAUL_AUDIO_SPATIALIZER_H
#define MAUL_AUDIO_SPATIALIZER_H

#include "maul-audio/base.h"
#include "maul-audio/direct.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The bounds of a spatializer def's counts; a def past one is refused
// with maud_errorLimit.
#define MAUD_MAX_SOURCES           65536u
#define MAUD_MAX_OCCLUSION_SAMPLES 1024u
#define MAUD_MAX_SURFACES          16u
#define MAUD_MAX_MATERIALS         65536u
#define MAUD_MIN_REVERB_RAYS       64u
#define MAUD_MAX_REVERB_RAYS       16384u
#define MAUD_MAX_REFLECTION_ORDER  3u
#define MAUD_MAX_PROBE_SETS        64u
#define MAUD_MAX_PROBES            65536u
#define MAUD_MAX_PROBE_PAIRS       16777216u
#define MAUD_MAX_PATHS             4096u
// The most columns a probe set's generation walks: 4096 by 4096.
#define MAUD_MAX_PROBE_COLUMNS 16777216u

    // A spatializer.
    typedef struct maudSpatializer maudSpatializer;

    // A source of a spatializer; 0 is no source.
    typedef struct maudSourceId
    {
        uint32_t index1;
        uint32_t generation;
    } maudSourceId;

    // A probe set of a spatializer; 0 is no set.
    typedef struct maudProbeSetId
    {
        uint32_t index1;
        uint32_t generation;
    } maudProbeSetId;

    // Where something is and which way it faces.
    typedef struct maudPose
    {
        maudVector3 position;
        // Turns the thing's frame into the world's; any nonzero length is
        // normalized.
        maudQuaternion orientation;
    } maudPose;

    // How a source's occlusion is found.
    typedef int32_t maudOcclusionMethod;
    enum
    {
        // Not at all: the path is clear.
        maud_occlusionNone = 0,
        // By one ray from the listener to the source: 0 or 1.
        maud_occlusionRay = 1,
        // By points in a sphere around the source: of the points the
        // source sees, the share the listener does not.
        maud_occlusionVolumetric = 2,
    };

    // A ray the spatializer asks about: from origin along a unit
    // direction, between minDistance and maxDistance.
    typedef struct maudRay
    {
        maudVector3 origin;
        maudVector3 direction;
        float minDistance;
        float maxDistance;
    } maudRay;

    // Answers whether each of count rays hits anything within its
    // distances, writing 1 or 0 to occludedOut[i]. A ray's answer must
    // depend only on the ray and the host's geometry. Called from inside
    // a step, on its thread or on the host's tasks, never on the audio
    // thread, with at most 64 rays at a time.
    typedef void maudAnyHitFunction(const maudRay* rays, uint32_t count, uint8_t* occludedOut,
                                    void* context);

    // A surface's acoustic properties per band, each 0 to 1.
    typedef struct maudAcousticMaterial
    {
        // The share of energy a reflection off the surface absorbs.
        float absorption[MAUD_BANDS];
        // The share of a reflection scattered rather than mirrored.
        float scattering;
        // The share of amplitude a crossing of the surface lets through. A
        // closed wall has two surfaces, and its material each one's share.
        float transmission[MAUD_BANDS];
    } maudAcousticMaterial;

    // What a closest-hit query found on a ray: the distance to the
    // nearest hit within the ray's distances (any value outside them,
    // INFINITY for instance, for none), the surface's normal (of any
    // finite nonzero length) and its material's index in the
    // spatializer's table.
    typedef struct maudRayHit
    {
        float distance;
        maudVector3 normal;
        uint32_t material;
    } maudRayHit;

    // Finds each of count rays' nearest hit, writing hitsOut[i]; as
    // maudAnyHitFunction, an answer depends only on the ray and the geometry.
    typedef void maudClosestHitFunction(const maudRay* rays, uint32_t count, maudRayHit* hitsOut,
                                        void* context);

    // The task hooks: enqueueTask has the host run task over [0,
    // itemCount) in ranges of at least minRange items, each exactly once,
    // on any threads in any order, and returns a handle that finishTask
    // waits on. Results do not depend on the split, nor on the threads'
    // floating-point modes.
    typedef void maudTaskFunction(uint32_t start, uint32_t end, void* taskContext);
    typedef void* maudEnqueueTaskFunction(maudTaskFunction* task, uint32_t itemCount,
                                          uint32_t minRange, void* taskContext, void* userContext);
    typedef void maudFinishTaskFunction(void* userTask, void* userContext);

    // The ray hooks, the task hooks and the spatializer's allocator run
    // while the spatializer works. Of the spatializer they may call only
    // its rendering side (maudSpatializer_LatchResults, maudSource_GetDirectResult,
    // maudSpatializer_GetReverbResult, maudSpatializer_RenderReflections), which is built to run
    // during a step, and maudSpatializer_GetMisuse. Any other call that
    // changes it is refused with maud_errorBusy and counted as misuse,
    // from whichever thread the host runs them on.

    // How to create a spatializer. Build it with
    // maudDefaultSpatializerDef.
    typedef struct maudSpatializerDef
    {
        uint32_t cookie;
        // MAUD_ABI_VERSION of the headers the program was built with; the
        // cookie and this stay the first two fields in every version.
        uint32_t version;
        // The most sources at once, 1 to MAUD_MAX_SOURCES.
        uint32_t sourceCapacity;
        // The most occlusion points a volumetric source may have, 1 to
        // MAUD_MAX_OCCLUSION_SAMPLES.
        uint32_t maxOcclusionSamples;
        // The host's any-hit query; NULL leaves every path clear.
        maudAnyHitFunction* anyHit;
        // The host's closest-hit query; NULL lets every occluded path
        // pass nothing.
        maudClosestHitFunction* closestHit;
        void* rayContext;
        // The most surfaces a transmission path counts, 1 to
        // MAUD_MAX_SURFACES.
        uint32_t maxSurfaces;
        // The material table's capacity, 1 to MAUD_MAX_MATERIALS.
        uint32_t materialCapacity;
        // The rays a reverberation estimate traces, MAUD_MIN_REVERB_RAYS
        // to MAUD_MAX_REVERB_RAYS, or 0 for no estimates. Diffuse rooms are within 2 % at 1024; a
        // smooth room with one absorbent surface needs about 8000.
        uint32_t reverbRays;
        // The air's amplitude exponent per metre and band, for the
        // estimate (as the direct effect's def).
        float airAbsorption[MAUD_BANDS];
        // Geometric reflections: the bed's order (0 for none, else 1 to
        // MAUD_MAX_REFLECTION_ORDER; they need reverbRays), the response's length in seconds
        // (0.05 to 4) and the rate rendering runs at (44,100 to
        // 384,000 Hz). Memory grows with all three: four responses of
        // (order + 1)^2 channels.
        uint32_t reflectionOrder;
        float reflectionDuration;
        uint32_t reflectionRate;
        // Probe sets for pathing: how many at once (0 to
        // MAUD_MAX_PROBE_SETS), the most probes one holds (1 to
        // MAUD_MAX_PROBES) and the most probe pairs within range one tests
        // (1 to MAUD_MAX_PROBE_PAIRS). A set takes its memory when
        // made: 12 bytes a probe and 16 a link, with 9 bytes a pair and
        // 5 a column while it is built.
        uint32_t probeSetCapacity;
        uint32_t maxProbes;
        uint32_t maxProbePairs;
        // The most occluded sources a direct step looks for paths for,
        // in slot order (0 to MAUD_MAX_PATHS; 0 for no pathing): 780 bytes
        // each.
        uint32_t maxPaths;
        // The task hooks; both NULL runs queries on the step's thread.
        maudEnqueueTaskFunction* enqueueTask;
        maudFinishTaskFunction* finishTask;
        void* userTaskContext;
        maudAllocator allocator;
    } maudSpatializerDef;

    // How to create a source. Build it with maudDefaultSourceDef.
    typedef struct maudSourceDef
    {
        uint32_t cookie;
        // The source's directivity.
        maudDirectivityPattern directivity;
        // How its occlusion is found.
        maudOcclusionMethod occlusion;
        // For volumetric occlusion: the sphere's radius in metres, above
        // 0, and its points, 1 to the spatializer's maxOcclusionSamples.
        float occlusionRadius;
        uint32_t occlusionSamples;
        // Whether an occluded path's transmission is walked through the
        // closest-hit query: one walk by a single ray's occlusion, up to 8
        // by a volumetric source's, each a ray per surface it crosses and
        // one more, up to maxSurfaces rays.
        bool enableTransmission;
        // Whether an occluded source looks for a path around what hides
        // it, over the probe set in use (maudSpatializer_SetPathingProbeSet).
        bool enablePathing;
    } maudSourceDef;

    // How to create a probe set: probes at the host's points or, without
    // them, generated; two probes within range are linked when one ray
    // connects them. Build it with maudDefaultProbeSetDef.
    typedef struct maudProbeSetDef
    {
        uint32_t cookie;
        // The host's probes (finite), or NULL to generate them; with
        // points the box is not used.
        const maudVector3* points;
        uint32_t pointCount;
        // Generation: columns on a grid of this spacing (0.25 to 100 m)
        // over the box's x and z, centred, each walked down from the
        // box's top by the closest-hit query; a probe goes at height
        // (0.1 to 10 m) above each horizontal surface (its normal within
        // 45 degrees of vertical) with that height free above it, at
        // most 8 a column, and at most MAUD_MAX_PROBE_COLUMNS columns.
        // y is up. A slab thicker than the height may hold a probe inside
        // it; give such scenes points.
        maudVector3 boxMin;
        maudVector3 boxMax;
        float spacing;
        float height;
        // The longest link, 0.1 to 1,000 m.
        float range;
    } maudProbeSetDef;

    // What a probe set holds.
    typedef struct maudProbeSetInfo
    {
        uint32_t probeCount;
        uint32_t linkCount;
        // Whether it holds a bake.
        bool baked;
    } maudProbeSetInfo;

    // What a step found for a source.
    typedef struct maudDirectResult
    {
        // From the listener to the source, in metres; one past the largest
        // float reads as the largest float.
        float distance;
        // The direction from the listener to the source in the listener's
        // frame, unit length (straight ahead when the two coincide).
        maudVector3 direction;
        // The source's directivity towards the listener, per band.
        float directivity[MAUD_BANDS];
        // How much of the source the path's obstacles hide, 0 to 1.
        float occlusion;
        // What passes through them, per band: the product of the crossed
        // surfaces' transmission; for a volumetric source, the mean of it
        // over up to 8 of the points hidden from the listener, so that the
        // hidden share passes by what hides it. 1 for a clear path; 0 for
        // an occluded one without a walk.
        float transmission[MAUD_BANDS];
        // The surfaces the walk crossed, the most of a volumetric source's
        // walks; the spatializer's maxSurfaces when the limit stopped it,
        // more surfaces perhaps uncounted.
        uint32_t surfaceCount;
        // Whether a path around the obstacles was found. Then distance is
        // the path's length; direction and directivity blend the path's
        // with the straight line's by the energy each brings; and
        // transmission per band is the energy sum of what diffracts
        // around the path's corners and what passes through, at most 1.
        // The host's attenuation and air absorption, taken from
        // distance, then cover the longer way.
        bool pathed;
    } maudDirectResult;

    // A reverberation estimate as a step published it.
    typedef struct maudReverbResult
    {
        // The time to decay by 60 dB per band, 0.1 to 20 s, for
        // maudReverbParams; 0.1 s before the first estimate.
        float reverbTime[MAUD_BANDS];
        // The estimates made before the step; 0 for none.
        uint32_t estimateCount;
        // For maudReverbParams: the send's level per band (dB) and delay
        // (s) that give the reverb the traced energy. Without reflections
        // it matches at 100 ms with no delay; with them, the tail begins
        // where the reflections' response ends, at its level (the
        // reverb's first 23 ms are silent, so the delay is the duration
        // less 23 ms). 0 dB and no delay before an estimate, -96 dB with
        // nothing to reflect.
        float level[MAUD_BANDS];
        float delay;
        // Where a band decays in two slopes, as a room fed through a door
        // by a livelier one does, the slower slope: its time (0.1 to 20 s;
        // 0 where the band has one slope) and its level for the same send
        // (dB, -96 where there is none); reverbTime and level are then the
        // faster slope's. maudReverbParams' tailTime and tailLevel take
        // them, for a reverb made with a tail.
        float tailTime[MAUD_BANDS];
        float tailLevel[MAUD_BANDS];
    } maudReverbResult;

// The cookie of a spatializer def, which its default sets and
// maudCreateSpatializer checks.
#define MAUD_SPATIALIZER_DEF_COOKIE 0x6D617370u

    /// Returns the default spatializer def: 256 sources, up to 64
    /// occlusion points each, transmission paths of up to 4 surfaces, 64
    /// materials, reverberation estimates of 2048 rays through air at
    /// 20 degrees and 50 % humidity, no geometric reflections (when
    /// asked for: 1 s at 48 kHz), no ray queries, no task hooks.
    ///
    /// The default is built in the program from the headers it includes,
    /// so the version it stamps is the program's.
    ///
    /// @return The def, with a valid cookie and version.
    /// @par Thread safety
    /// Safe from any thread.
    static inline maudSpatializerDef maudDefaultSpatializerDef(void)
    {
#ifdef __cplusplus
        maudSpatializerDef def = {};
#else
    maudSpatializerDef def = {0};
#endif
        def.cookie = MAUD_SPATIALIZER_DEF_COOKIE;
        def.version = MAUD_ABI_VERSION;
        def.sourceCapacity = 256;
        def.maxOcclusionSamples = 64;
        def.maxSurfaces = 4;
        def.materialCapacity = 64;
        def.reverbRays = 2048;
        def.reflectionDuration = 1.0f;
        def.reflectionRate = 48000;
        def.maxProbes = 4096;
        def.maxProbePairs = 1048576;
        def.maxPaths = 32;
        (void)maudGetAirAbsorption(20.0f, 50.0f, def.airAbsorption);
        return def;
    }

    /// Returns the default source def: omnidirectional, occlusion by one
    /// ray (for volumetric occlusion a sphere of 1 m with 32 points),
    /// transmission walked.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_API maudSourceDef maudDefaultSourceDef(void);

    /// Creates a spatializer, allocating everything it will use.
    ///
    /// @param def             The def, from maudDefaultSpatializerDef.
    /// @param spatializerOut  Receives the spatializer; NULL on failure.
    /// @return `maud_success`; `maud_errorVersion` for a def stamped with
    ///         another binary interface than the library's, checked
    ///         before anything else of it; `maud_errorLimit` for a count
    ///         past its MAUD_MAX_* bound or a ray count below
    ///         MAUD_MIN_REVERB_RAYS; `maud_errorInvalid` for a NULL pointer, a
    ///         def without its cookie, a capacity or limit of 0, an air
    ///         absorption below 0 or not finite, a reflection duration or
    ///         rate out of range (or reflections without reverberation
    ///         rays), or one task hook without the other; `maud_errorCapacity` when the
    ///         allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudCreateSpatializer(const maudSpatializerDef* def,
                                                             maudSpatializer** spatializerOut);

    /// Destroys a spatializer and its sources. NULL is ignored. Neither
    /// side may be in use. Called from host code the spatializer is
    /// running (its hooks or allocator), it does nothing and counts as
    /// misuse.
    ///
    /// @param spatializer  The spatializer.
    /// @par Thread safety
    /// Safe from any thread; the spatializer is used by one thread at a
    /// time.
    MAUD_API void maudDestroySpatializer(maudSpatializer* spatializer);

    /// Returns how many calls the spatializer refused as misuse: invalid
    /// arguments to the functions that change it (a bake file not well
    /// formed is not misuse), and calls refused because host code the
    /// spatializer was running made them. Stale ids are not misuse.
    ///
    /// @param spatializer  The spatializer.
    /// @return The count since the spatializer was created; 0 for a NULL
    ///         spatializer.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_API uint64_t maudSpatializer_GetMisuse(const maudSpatializer* spatializer);

    /// Creates a source, at the world's origin facing -z until its pose
    /// is set. It appears in results from the next step on.
    ///
    /// @param spatializer  The spatializer.
    /// @param def          The def, from maudDefaultSourceDef.
    /// @param sourceOut    Receives the source; 0 on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer, a def
    ///         without its cookie, an invalid directivity pattern, an unknown
    ///         occlusion method, or a volumetric radius or point count out of
    ///         range; `maud_errorCapacity` when the spatializer has its
    ///         capacity of sources; `maud_errorBusy` when host code the
    ///         spatializer is running (its hooks or allocator) makes the call,
    ///         which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudCreateSource(maudSpatializer* spatializer,
                                                        const maudSourceDef* def,
                                                        maudSourceId* sourceOut);

    /// Destroys a source. Results from steps before this still hold it;
    /// later steps do not.
    ///
    /// @param spatializer  The spatializer.
    /// @param source       The source.
    /// @return `maud_success`, `maud_errorInvalid` for a NULL spatializer or a
    ///         0 or unknown id, or `maud_errorStale` for a destroyed source's
    ///         id; `maud_errorBusy` when host code the spatializer is running
    ///         (its hooks or allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudDestroySource(maudSpatializer* spatializer,
                                                         maudSourceId source);

    /// Sets a source's pose for the steps that follow.
    ///
    /// @param spatializer  The spatializer.
    /// @param source       The source.
    /// @param pose         The pose.
    /// @return `maud_success`, `maud_errorInvalid` for a NULL pointer, a 0 or
    ///         unknown id, a value that is not finite or a zero orientation, or
    ///         `maud_errorStale` for a destroyed source's id; `maud_errorBusy`
    ///         when host code the spatializer is running (its hooks or
    ///         allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudSource_SetPose(maudSpatializer* spatializer,
                                                          maudSourceId source,
                                                          const maudPose* pose);

    /// Runs a direct step for a listener and publishes its results. Its
    /// occlusion rays go to the any-hit query, and then the transmission
    /// walks of the sources it found occluded to the closest-hit query, a
    /// surface at a time, in a fixed order and in batches of at most 64,
    /// through the task hooks if set; no result depends on how the tasks
    /// split the work.
    ///
    /// @param spatializer  The spatializer.
    /// @param listener     The listener's pose.
    /// @return `maud_success`, or `maud_errorInvalid` for a NULL pointer, a
    ///         value that is not finite or a zero orientation;
    ///         `maud_errorBusy` when host code the spatializer is running (its
    ///         hooks or allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpatializer_SimulateDirect(maudSpatializer* spatializer,
                                                                      const maudPose* listener);

    /// Replaces the material table that hits' indices name. A hit on a
    /// material outside it lets nothing through.
    ///
    /// @param spatializer  The spatializer.
    /// @param materials    count materials; NULL if count is 0.
    /// @param count        Up to the def's materialCapacity.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer or a
    ///         value outside 0 to 1; `maud_errorCapacity` for more than the
    ///         capacity; `maud_errorBusy` when host code the spatializer is
    ///         running (its hooks or allocator) makes the call, which counts as
    ///         misuse. Nothing changes on failure.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpatializer_SetMaterials(
        maudSpatializer* spatializer, const maudAcousticMaterial* materials, uint32_t count);

    /// Estimates the reverberation times at the listener's position from
    /// the scene: rays from the listener in batches of 64, each hit lit
    /// back toward it through the any-hit query, energy per band in 10 ms
    /// bins, a fit of the decay from -5 to -25 dB. The batches go through
    /// the task hooks if set. The estimate is the same bits on every
    /// platform, however the tasks split the batches and whatever the
    /// threads' floating-point modes. Without a closest-hit query there is nothing to
    /// reflect and the times are 0.1 s. The next direct step publishes
    /// the times with its results. If the def asks for reflections, the
    /// same rays' energy, on spherical harmonics of its arrival
    /// direction, becomes a response (noise shaped per 10 ms and per
    /// band) published at once for maudSpatializer_RenderReflections.
    ///
    /// @param spatializer  The spatializer.
    /// @param listener     The listener's pose.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer, a value
    ///         that is not finite or a zero orientation;
    ///         `maud_errorUnsupported` when the def asked for no estimates;
    ///         `maud_errorBusy` when host code
    ///         the spatializer is running (its hooks or allocator) makes the
    ///         call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpatializer_SimulateReverb(maudSpatializer* spatializer,
                                                                      const maudPose* listener);

    /// Latches the newest published step for the rendering side; until
    /// the next latch, results come from it.
    ///
    /// @param spatializer  The spatializer.
    /// @return The step's number (the first step is 1), or 0 if none has
    ///         been published or spatializer is NULL.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The rendering side is
    /// used by one thread at a time.
    MAUD_API uint64_t maudSpatializer_LatchResults(maudSpatializer* spatializer);

    /// Reads a source's result from the latched step.
    ///
    /// @param spatializer  The spatializer.
    /// @param source       The source.
    /// @param resultOut    Receives the result; all zero on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer or a
    ///         0 or unknown id; `maud_errorState` before the first latched
    ///         step; `maud_errorStale` when the latched step does not hold
    ///         the source (made after it, or destroyed before it).
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The rendering side is
    /// used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSource_GetDirectResult(
        const maudSpatializer* spatializer, maudSourceId source, maudDirectResult* resultOut);

    /// Renders geometric reflections: convolves the host's mono send with
    /// the newest response published and adds the result into a bed of
    /// the def's order (ACN, SN3D) in the listener's frame. The response is
    /// advanced by the convolution's 128-frame block, so the output does
    /// not lag. A long response is convolved in two stages, 128-frame
    /// blocks for its start and longer ones (2,048 frames for a second at
    /// 48 kHz) for the rest; a new response takes over at the next of
    /// those longer blocks and is heard whole within three of them (128 ms
    /// for a second at 48 kHz), its start crossfaded over 128 frames and
    /// the rest over a block.
    ///
    /// The send's samples must be finite: one that is not (NaN or infinite)
    /// spoils the bed for about the response's length after it
    /// (reflectionDuration).
    ///
    /// @param spatializer  The spatializer.
    /// @param orientation  The listener's orientation at the call's end, a
    ///                     quaternion of any nonzero length; the bed turns
    ///                     linearly from the last call's.
    /// @param send         frameCount samples.
    /// @param bed          (order + 1)^2 channels of frameCount samples, added
    ///                     to; send may be one of them, each of its frames
    ///                     read before it is added to.
    /// @param frameCount   The frames; 0 does nothing.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer or
    ///         an orientation of zero length or not finite, as the
    ///         thread's floating-point mode reads it (denormals-are-zero
    ///         reads subnormal components as 0);
    ///         `maud_errorUnsupported` when the def asked for no reflections.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The rendering side is
    /// used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpatializer_RenderReflections(
        maudSpatializer* spatializer, const maudQuaternion* orientation, const float* send,
        float* const* bed, uint32_t frameCount);

    /// Reads the reverberation estimate the latched step published.
    ///
    /// @param spatializer  The spatializer.
    /// @param resultOut    Receives the result; all zero on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer;
    ///         `maud_errorState` before the first latched step.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The rendering side is
    /// used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpatializer_GetReverbResult(
        const maudSpatializer* spatializer, maudReverbResult* resultOut);

    /// Returns the default probe set def: no points and an empty box (set
    /// one or the other), 2 m spacing, 1.5 m height, a 5 m range.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_API maudProbeSetDef maudDefaultProbeSetDef(void);

    /// Creates a probe set: the def's points, or probes generated over
    /// its box; then the links, a ray for each pair within range (every
    /// pair is linked without an any-hit query). The rays go through the
    /// task hooks; the same scene and def give the same set however they
    /// run.
    ///
    /// @param spatializer  The spatializer.
    /// @param def          The def, from maudDefaultProbeSetDef.
    /// @param setOut       Receives the set; 0 on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer, a def
    ///         without its cookie, a value out of range or not finite, or
    ///         neither points nor a box (one with height);
    ///         `maud_errorUnsupported` to generate on a spatializer without a
    ///         closest-hit query; `maud_errorLimit` for a
    ///         box of more than MAUD_MAX_PROBE_COLUMNS (16,777,216) columns;
    ///         `maud_errorCapacity` when the spatializer has its capacity of
    ///         sets, past maxProbes or maxProbePairs, or when memory runs out;
    ///         `maud_errorBusy` when host code the spatializer is running (its
    ///         hooks or allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudCreateProbeSet(maudSpatializer* spatializer,
                                                          const maudProbeSetDef* def,
                                                          maudProbeSetId* setOut);

    /// Destroys a probe set. Its id is stale before its memory goes back to
    /// the allocator, so the allocator's free finds the set gone if it
    /// reads it back.
    ///
    /// @param spatializer  The spatializer.
    /// @param set          The set.
    /// @return `maud_success`, `maud_errorInvalid` for a NULL spatializer or a
    ///         0 or unknown id, or `maud_errorStale` for a destroyed set's id;
    ///         `maud_errorBusy` when host code the spatializer is running (its
    ///         hooks or allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudDestroyProbeSet(maudSpatializer* spatializer,
                                                           maudProbeSetId set);

    /// Reads what a probe set holds and, if pointsOut is not NULL, copies
    /// its probes from first on into pointsOut, count of them.
    ///
    /// @param spatializer  The spatializer.
    /// @param set          The set.
    /// @param first        The first probe to copy.
    /// @param infoOut      Receives the counts; all zero on failure.
    /// @param pointsOut    Receives them, or NULL; count zero points on
    ///                     failure.
    /// @param count        The probes to copy.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL spatializer
    ///         or info, a 0 or unknown id, or probes past the set's;
    ///         `maud_errorStale` for a destroyed set's id.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudProbeSet_GetInfo(const maudSpatializer* spatializer,
                                                            maudProbeSetId set, uint32_t first,
                                                            maudProbeSetInfo* infoOut,
                                                            maudVector3* pointsOut, uint32_t count);

    /// Sets the probe set occluded sources look for paths over, from the
    /// next direct step on; 0 for none. Destroying the set ends its use.
    ///
    /// @param spatializer  The spatializer.
    /// @param set          The set, or 0.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL spatializer or an
    ///         unknown id; `maud_errorStale` for a destroyed set's id;
    ///         `maud_errorBusy` when host code the spatializer is running (its
    ///         hooks or allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult
    maudSpatializer_SetPathingProbeSet(maudSpatializer* spatializer, maudProbeSetId set);

    /// Bakes a probe set: a reverberation estimate at every probe, as
    /// maudSpatializer_SimulateReverb makes one there, with the energy field when the
    /// spatializer renders reflections; it replaces an earlier bake. The
    /// rays go through the task hooks, and the bake's values are the same
    /// bits on every platform, however the tasks run and whatever the
    /// threads' floating-point modes. Its memory: 24
    /// bytes a probe, and with reflections 12 times the bed's channels
    /// times the response's 10 ms bins in bytes more. A re-bake builds the
    /// new bake beside the earlier one, which the set keeps until the new
    /// one is whole, so both are held for that time.
    ///
    /// @param spatializer  The spatializer.
    /// @param set          The set.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL spatializer or a
    ///         0 or unknown id; `maud_errorStale` for a destroyed set's id;
    ///         `maud_errorUnsupported` on a spatializer without reverberation
    ///         rays or a closest-hit query; `maud_errorCapacity` when memory
    ///         runs out (an earlier
    ///         bake is then gone); `maud_errorBusy` when host code the
    ///         spatializer is running (its hooks or allocator) makes the call,
    ///         which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudProbeSet_Bake(maudSpatializer* spatializer,
                                                         maudProbeSetId set);

    /// Sets the baked probe set reverberation estimates come from, from
    /// the next maudSpatializer_SimulateReverb on; 0 for none. An estimate then blends
    /// the 4 nearest probes the listener sees within the set's range
    /// (Shepard's weights, cut off at the fifth nearest, so moving is
    /// smooth) and traces nothing; with no probe in sight it traces.
    /// Destroying the set ends its use.
    ///
    /// @param spatializer  The spatializer.
    /// @param set          The set, or 0.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL spatializer or an
    ///         unknown id; `maud_errorStale` for a destroyed set's id;
    ///         `maud_errorState` for a set without a bake; `maud_errorBusy`
    ///         when host code the spatializer is running (its hooks or
    ///         allocator) makes the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult
    maudSpatializer_SetReverbProbeSet(maudSpatializer* spatializer, maudProbeSetId set);

    /// Saves a probe set as a `.maudbake` file (docs/internals/file-formats.md):
    /// its probes, links and bake. A set saves to the same bytes on every
    /// platform.
    ///
    /// @param spatializer  The spatializer.
    /// @param set          The set.
    /// @param bytesOut     Receives the file, or NULL to ask its size. On
    ///                     any failure its capacity bytes are zeros.
    /// @param capacity     The bytes bytesOut holds.
    /// @param sizeOut      Receives the file's size, also when capacity is
    ///                     short of it; 0 on other failures.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL spatializer
    ///         or size, or a 0 or unknown id; `maud_errorStale` for a
    ///         destroyed set's id; `maud_errorCapacity` when capacity is
    ///         short of the size, a part of the file would pass the 4 GiB
    ///         a field holds (the energy fields of about 55,800 probes at
    ///         order 3 and 401 bins), or the size does not fit in size_t.
    ///         On failure bytesOut, unless NULL, is zeroed over capacity
    ///         bytes, so it never holds an earlier save.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudProbeSet_Save(const maudSpatializer* spatializer,
                                                         maudProbeSetId set, void* bytesOut,
                                                         size_t capacity, size_t* sizeOut);

    /// Loads a probe set from a `.maudbake` file, treated as hostile:
    /// every count is checked against the spatializer's limits before
    /// anything is allocated, and every value against its range. A file
    /// with a bake loads only if its fields match the spatializer's
    /// reflections (none, or the same order and length).
    ///
    /// @param spatializer  The spatializer.
    /// @param bytes        The file.
    /// @param size         Its size in bytes.
    /// @param setOut       Receives the set; 0 on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer;
    ///         `maud_errorFormat` for a file not well formed;
    ///         `maud_errorVersion` for another format
    ///         version or a field only a later version writes;
    ///         `maud_errorUnsupported` for energy fields that do not match;
    ///         `maud_errorCapacity` past maxProbes or
    ///         maxProbePairs, with the spatializer's sets all taken or none
    ///         asked for, or when memory runs out; `maud_errorBusy` when host
    ///         code the spatializer is running (its hooks or allocator) makes
    ///         the call, which counts as misuse.
    /// @par Thread safety
    /// Safe from any thread; the simulation side is used by one thread at
    /// a time.
    MAUD_NODISCARD MAUD_API maudResult maudLoadProbeSet(maudSpatializer* spatializer,
                                                        const void* bytes, size_t size,
                                                        maudProbeSetId* setOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_SPATIALIZER_H
