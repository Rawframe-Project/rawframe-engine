// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Clips: a skeleton's motion as samples on one uniform grid,
// read in place from a clip file and bound to its skeleton by identity.
// Sampling costs the same at any time, in any order.

#ifndef MAUL_ANIM_CLIP_H
#define MAUL_ANIM_CLIP_H

#include "maul-anim/base.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The most samples a clip holds: past 2^24, binary32 time cannot tell
// samples apart.
#define MANI_MAX_SAMPLES 16777216u

    // What a clip says happens past its end; a graph applies it, sampling
    // clamps.
    typedef int32_t maniLoopPolicy;
    enum
    {
        maniLoopClamp = 0,
        maniLoopRepeat = 1,
    };

    // What an additive clip's differences are from: the
    // skeleton's rest or the source's first sample; none for a clip of
    // poses.
    typedef int32_t maniAdditiveBasis;
    enum
    {
        maniAdditiveNone = 0,
        maniAdditiveRest = 1,
        maniAdditiveFirstFrame = 2,
    };

    // A clip over a file's bytes, which the caller keeps alive and
    // unchanged while the view is used. Its fields are the library's; read
    // a clip through the functions below. A view is immutable and
    // copyable. Its base and size are the bytes the open was given; a view
    // whose base or size the caller changed is outside the contract. Every
    // call checks everything else the view holds, its counts and sections,
    // against those bytes, and refuses a view that does not fit them; the
    // bytes are read only within the extents recorded at open, whatever
    // they become.
    typedef struct maniClip
    {
        const uint8_t* base;
        uint64_t size;
        // Sections 2 to 16 of the file (tracks to root motion): each one's
        // offset from base and size, 0 for one the file leaves out.
        uint64_t offsets[15];
        uint64_t sizes[15];
        uint64_t identity;
        uint64_t skeletonIdentity;
        uint32_t skeletonBoneCount;
        uint32_t sampleCount;
        uint32_t trackCount;
        uint32_t floatsPerSample;
        uint32_t floatTrackCount;
        uint32_t discreteTrackCount;
        uint32_t eventCount;
        uint32_t markerCount;
        uint32_t segmentCount;
        uint32_t compressed;
        uint32_t animatedChannels;
        uint32_t animatedFloats;
        uint32_t constantChannels;
        float sampleRate;
        float duration;
        maniLoopPolicy loop;
        maniAdditiveBasis additive;
        // A compressed clip's animated and constant bone channels by kind:
        // rotation, translation, scale.
        uint32_t animatedKinds[3];
        uint32_t constantKinds[3];
        uint32_t cookie;
    } maniClip;

// What a lookup by name finds for no track.
#define MANI_NO_TRACK 0xFFFFFFFFu

    // An event or a sync marker: its time, payload (0 for a marker) and
    // name, the name's bytes inside the file, UTF-8, not terminated; and
    // how long it lasts in seconds, 0 for one moment and for a marker.
    typedef struct maniClipEvent
    {
        float time;
        int32_t payload;
        uint64_t nameHash;
        const char* name;
        size_t nameLength;
        float duration;
    } maniClipEvent;

    /// Opens a clip file in place: checks the container, the header, every
    /// track and every sample (finite, rotations unit) and the identity.
    ///
    /// @param bytes    The file, 16-byte aligned.
    /// @param size     Its size in bytes; bytes past the file are ignored.
    /// @param clipOut  Receives the view on success.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument or
    /// misaligned bytes; `mani_errorFormat` with the offset of the first
    /// byte found wrong; `mani_errorVersion` for a format version other
    /// than the library's (an older clip is built again from its source)
    /// or a section tag only a later format writes.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniFileResult maniOpenClip(const void* bytes, size_t size,
                                                        maniClip* clipOut);

    /// Returns whether a clip is compressed; a full-precision
    /// clip is the build's output and the reference.
    ///
    /// @param clip  An opened clip.
    /// @return True for a compressed clip; false for a view no open wrote or
    /// whose counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API bool maniClip_IsCompressed(const maniClip* clip);

    /// Returns the clip's duration in seconds, at least 0.
    ///
    /// @param clip  An opened clip.
    /// @return The duration; 0 for a view no open wrote or whose counts do not
    /// fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API float maniClip_GetDuration(const maniClip* clip);

    /// Returns the number of samples per second.
    ///
    /// @param clip  An opened clip.
    /// @return The rate; 0 for a view no open wrote or whose counts do not fit
    /// its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API float maniClip_GetSampleRate(const maniClip* clip);

    /// Returns the number of samples, at least 1: one at each multiple of
    /// the sample period, the last at the duration.
    ///
    /// @param clip  An opened clip.
    /// @return The sample count; 0 for a view no open wrote or whose counts do
    /// not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_GetSampleCount(const maniClip* clip);

    /// Returns the clip's loop policy.
    ///
    /// @param clip  An opened clip.
    /// @return maniLoopClamp or maniLoopRepeat; maniLoopClamp for a view no
    /// open wrote or whose counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API maniLoopPolicy maniClip_GetLoopPolicy(const maniClip* clip);

    /// Returns what an additive clip's differences are from; sampling an
    /// additive clip writes a difference, its channels without
    /// a track the identity.
    ///
    /// @param clip  An opened clip.
    /// @return maniAdditiveNone, maniAdditiveRest or maniAdditiveFirstFrame;
    /// maniAdditiveNone for a view no open wrote or whose counts do not fit its
    /// file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API maniAdditiveBasis maniClip_GetAdditiveBasis(const maniClip* clip);

    /// Returns the clip's identity: a hash of its sections, the same for
    /// the same bytes.
    ///
    /// @param clip  An opened clip.
    /// @return The identity; 0 for a view no open wrote or whose counts do not
    /// fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniClip_GetIdentity(const maniClip* clip);

    /// Returns the identity of the skeleton the clip is bound to.
    ///
    /// @param clip  An opened clip.
    /// @return The skeleton's identity; 0 for a view no open wrote or whose
    /// counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniClip_GetSkeletonIdentity(const maniClip* clip);

    /// Samples the clip at a time into a pose: every bone's local
    /// transform, the clip's channels where it animates them and the
    /// skeleton's rest elsewhere; the model is marked stale. The time is
    /// clamped to [0, duration] (NaN is 0). Between two samples,
    /// translation and scale interpolate linearly and rotations by
    /// normalized linear interpolation.
    ///
    /// @param clip      An opened clip.
    /// @param skeleton  The clip's skeleton.
    /// @param time      The time in seconds.
    /// @param poseOut   A pose of the skeleton.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument, a
    /// skeleton that is not the clip's or the pose's, or a clip view no
    /// open wrote or whose counts do not fit its file. Bytes changed after
    /// the open sample to some pose, read only within the file.
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniClip_Sample(const maniClip* clip,
                                                       const maniSkeleton* skeleton, float time,
                                                       maniPose* poseOut);

    /// Returns the number of float tracks (morph weights, curves).
    ///
    /// @param clip  An opened clip.
    /// @return The count; 0 for a view no open wrote or whose counts do not fit
    /// its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_GetFloatTrackCount(const maniClip* clip);

    /// Returns a float track's name, UTF-8 and not terminated.
    ///
    /// @param clip       An opened clip.
    /// @param track      The track, below the count.
    /// @param lengthOut  Receives the length in bytes, 0 for a track past
    ///                   the count. May be NULL.
    /// @return The name's bytes, or NULL for a track past the count, a view no
    /// open wrote or whose counts do not fit its file, or a name span in the
    /// bytes past the names.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniClip_GetFloatTrackName(const maniClip* clip, uint32_t track,
                                                    size_t* lengthOut);

    /// Samples some bones of the clip at a time, as maniClip_Sample samples
    /// them; every other bone's local is left as it was, and the clip's
    /// other channels are not decoded.
    ///
    /// @param clip      An opened clip.
    /// @param skeleton  The clip's skeleton.
    /// @param time      The time in seconds.
    /// @param bones     The bones, strictly increasing; may be NULL when
    ///                  count is 0.
    /// @param count     How many.
    /// @param pose      A pose of the skeleton.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument, a
    /// skeleton that is not the clip's or the pose's, bones out of range
    /// or not increasing, a difference pose, or a clip view no open wrote
    /// or whose counts do not fit its file (the pose unchanged). Bytes
    /// changed after the open sample to some pose, read only within the
    /// file.
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniClip_SampleBones(const maniClip* clip,
                                                            const maniSkeleton* skeleton,
                                                            float time, const uint32_t* bones,
                                                            uint32_t count, maniPose* pose);

    // A cursor for playing clips forward: caller memory caching
    // the decoded samples a time falls between, so a time moving by
    // less than a sample decodes nothing and one moving by one sample
    // decodes one. While each pose passes two samples or more, as a clip of
    // 120 samples a second played 60 times a second does, a cursor costs
    // what random access costs and saves nothing. Poses and values are the
    // same bits as without it.
    typedef struct maniClipCursor maniClipCursor;

#define MANI_CLIP_CURSOR_ALIGNMENT 8u

    /// Returns the bytes a cursor needs to play a clip: a cursor made for
    /// a clip plays any clip that needs no more. A build with a vector
    /// backend (maniGetSimdBackend) holds the two samples in the pose's
    /// groups of eight bones, so the bytes depend on the backend;
    /// maniClip_GetCursorCompactSize gives the smallest cursor's.
    ///
    /// @param clip  An opened clip.
    /// @return The size in bytes; 0 for a NULL clip or a clip view no open
    /// wrote or whose counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniClip_GetCursorSize(const maniClip* clip);

    /// Returns the bytes of the smallest cursor that plays a clip: its two
    /// decoded samples alone. On a vector backend maniClip_GetCursorSize's
    /// cursor holds the samples in the pose's groups of eight bones
    /// instead, for fewer instructions a pose going forward, at 92 bytes a
    /// bone, where the decoded samples take 32 for an animated rotation
    /// and 24 for an animated translation or scale; a cursor whose memory
    /// holds less than that for the clip it plays walks its samples, with
    /// the same poses. A host that keeps many cursors may choose this
    /// size. On the scalar backend the two sizes are the same.
    ///
    /// @param clip  An opened clip.
    /// @return The size in bytes; 0 for a NULL clip or a clip view no open
    /// wrote or whose counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniClip_GetCursorCompactSize(const maniClip* clip);

    /// Makes a cursor in caller memory, bound to no clip yet.
    ///
    /// @param memory     At least maniClip_GetCursorSize bytes,
    ///                   MANI_CLIP_CURSOR_ALIGNMENT-aligned; the cursor
    ///                   lives in it.
    /// @param size       The memory's size; what it holds beyond the
    ///                   smallest cursor sets the clips it can play.
    /// @param cursorOut  Receives the cursor.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL or misaligned
    /// argument; `mani_errorCapacity` when the memory is too small for
    /// any cursor.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniResult maniInitClipCursor(void* memory, size_t size,
                                                          maniClipCursor** cursorOut);

    /// Samples the clip at a time into a pose, as maniClip_Sample does,
    /// through the cursor: a clip of another identity or at another
    /// address rebinds it, dropping what it held.
    ///
    /// @param cursor    A cursor.
    /// @param clip      An opened clip.
    /// @param skeleton  The clip's skeleton.
    /// @param time      The time in seconds.
    /// @param poseOut   A pose of the skeleton.
    /// @return `mani_success`; `mani_errorInvalid` as maniClip_Sample, or
    /// for a NULL cursor; `mani_errorCapacity` when the cursor is too
    /// small for the clip (the cursor and pose unchanged). Bytes changed
    /// after the open sample as maniClip_Sample says.
    /// @par Thread safety
    /// Safe from any thread; the cursor and pose are used by one thread
    /// at a time.
    MANI_NODISCARD MANI_API maniResult maniClipCursor_Sample(maniClipCursor* cursor,
                                                             const maniClip* clip,
                                                             const maniSkeleton* skeleton,
                                                             float time, maniPose* poseOut);

    /// Samples every float track at a time, as maniClip_SampleFloats does,
    /// through the cursor.
    ///
    /// @param cursor     A cursor.
    /// @param clip       An opened clip.
    /// @param time       The time in seconds.
    /// @param valuesOut  Receives one value per track; may be NULL when
    ///                   capacity is 0.
    /// @param capacity   The array's length.
    /// @param countOut   Receives the track count. May be NULL.
    /// @return As maniClip_SampleFloats; `mani_errorInvalid` also for a NULL
    /// cursor; `mani_errorCapacity` also when the cursor is too small.
    /// @par Thread safety
    /// Safe from any thread; the cursor is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniClipCursor_SampleFloats(maniClipCursor* cursor,
                                                                   const maniClip* clip, float time,
                                                                   float* valuesOut,
                                                                   uint32_t capacity,
                                                                   uint32_t* countOut);

    /// Finds a float track by name.
    ///
    /// @param clip    An opened clip.
    /// @param name    The name's UTF-8 bytes; may be NULL when length is 0.
    /// @param length  The name's length in bytes.
    /// @return The track, or MANI_NO_TRACK, also for a view no open wrote or
    /// whose counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_FindFloatTrack(const maniClip* clip, const char* name,
                                              size_t length);

    /// Samples every float track at a time, clamped as maniClip_Sample
    /// clamps it: a linear track interpolates its two samples, a step
    /// track holds the sample at or before the time.
    ///
    /// @param clip       An opened clip.
    /// @param time       The time in seconds.
    /// @param valuesOut  Receives one value per track, in track order; may
    ///                   be NULL when capacity is 0.
    /// @param capacity   The array's length.
    /// @param countOut   Receives the track count. May be NULL.
    /// @return `mani_success`; `mani_errorCapacity` when the array is
    /// shorter than the track count, with the count written and nothing
    /// else; `mani_errorInvalid` for a NULL clip, a clip view no open wrote
    /// or whose counts do not fit its file, or a NULL array with a positive
    /// capacity. Bytes changed after the open give some values, read only
    /// within the file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniResult maniClip_SampleFloats(const maniClip* clip, float time,
                                                             float* valuesOut, uint32_t capacity,
                                                             uint32_t* countOut);

    /// Returns the number of discrete tracks (whole numbers held between
    /// keys).
    ///
    /// @param clip  An opened clip.
    /// @return The count; 0 for a view no open wrote or whose counts do not fit
    /// its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_GetDiscreteTrackCount(const maniClip* clip);

    /// Returns a discrete track's name, as maniClip_GetFloatTrackName does.
    ///
    /// @param clip       An opened clip.
    /// @param track      The track.
    /// @param lengthOut  Receives the length in bytes. May be NULL.
    /// @return The name's bytes, or NULL for a track past the count, a view no
    /// open wrote or whose counts do not fit its file, or a name span in the
    /// bytes past the names.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniClip_GetDiscreteTrackName(const maniClip* clip, uint32_t track,
                                                       size_t* lengthOut);

    /// Finds a discrete track by name.
    ///
    /// @param clip    An opened clip.
    /// @param name    The name's UTF-8 bytes; may be NULL when length is 0.
    /// @param length  The name's length in bytes.
    /// @return The track, or MANI_NO_TRACK, also for a view no open wrote or
    /// whose counts do not fit its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_FindDiscreteTrack(const maniClip* clip, const char* name,
                                                 size_t length);

    /// Returns a discrete track's value at a time: its last key at or
    /// before the time, or its first key before that (NaN is 0).
    ///
    /// @param clip   An opened clip.
    /// @param track  The track.
    /// @param time   The time in seconds.
    /// @return The value, or 0 for a track past the count, a view no open wrote
    /// or whose counts do not fit its file, or keys in the bytes past the keys.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API int32_t maniClip_GetDiscreteValue(const maniClip* clip, uint32_t track, float time);

    /// Returns the number of events.
    ///
    /// @param clip  An opened clip.
    /// @return The count; 0 for a view no open wrote or whose counts do not fit
    /// its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_GetEventCount(const maniClip* clip);

    /// Returns an event; events are in increasing time.
    ///
    /// @param clip   An opened clip.
    /// @param index  The event.
    /// @return The event, or a zeroed one for an index past the count or a view
    /// no open wrote or whose counts do not fit its file; its name NULL with
    /// length 0 for a name span in the bytes past the names.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API maniClipEvent maniClip_GetEvent(const maniClip* clip, uint32_t index);

    /// Finds the events a playhead passes going from one time to another:
    /// forward (from below to) those with from <= time < to, backward
    /// (from above to) those with to < time <= from; none when the two are
    /// equal or either is NaN. They are consecutive indices.
    ///
    /// @param clip      An opened clip.
    /// @param from      Where the playhead was.
    /// @param to        Where it is.
    /// @param firstOut  Receives the first event's index.
    /// @param countOut  Receives how many.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API void maniClip_GetEventRange(const maniClip* clip, float from, float to,
                                         uint32_t* firstOut, uint32_t* countOut);

    /// Returns the number of sync markers.
    ///
    /// @param clip  An opened clip.
    /// @return The count; 0 for a view no open wrote or whose counts do not fit
    /// its file.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniClip_GetMarkerCount(const maniClip* clip);

    /// Returns a sync marker; markers are in increasing time.
    ///
    /// @param clip   An opened clip.
    /// @param index  The marker.
    /// @return The marker, or a zeroed one for an index past the count or a
    /// view no open wrote or whose counts do not fit its file; its name NULL
    /// with length 0 for a name span in the bytes past the names.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API maniClipEvent maniClip_GetMarker(const maniClip* clip, uint32_t index);

#ifdef __cplusplus
}
#endif

#endif // MAUL_ANIM_CLIP_H
