// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Streams: one direction of audio between a host and a device, in
// interleaved 32-bit float frames, handed to the host's real-time
// callback one fixed period at a time.

#ifndef MAUL_AUDIO_STREAM_H
#define MAUL_AUDIO_STREAM_H

#include "maul-audio/device.h"

#ifdef __cplusplus
extern "C"
{
#endif

    // Names a stream of a context: a 1-based slot, 0 for the null id, and
    // a generation that tells a live stream from earlier occupants of its
    // slot.
    typedef struct maudStreamId
    {
        uint32_t index1;
        uint32_t generation;
    } maudStreamId;

    // Which thread runs the stream's period loop.
    typedef int32_t maudStreamMode;

    enum
    {
        // The platform's audio thread, or one the library starts where the
        // platform has none. On the web it is the page's main thread: the
        // library renders ahead there, from the browser's event loop, and
        // plays from a queue on the audio thread, a SharedArrayBuffer ring
        // on a cross-origin isolated page and posted chunks elsewhere
        // (docs/internals/web.md gives the latency of each).
        maud_modeCallback = 0,
        // The host's own thread, through the library; the only mode of the
        // offline backend, and refused where the platform owns the audio
        // thread (PipeWire).
        maud_modePull = 1,
    };

    // How a stream's rate is chosen.
    typedef int32_t maudRatePolicy;

    enum
    {
        // The device's own rate. The def's sampleRate must be 0. A stream
        // moved to a device at another rate takes it
        // (maud_notifyStreamFormatChanged), except a duplex stream, whose
        // halves keep the one rate they opened at: the half on the new
        // device is converted by the platform, and its policy reads
        // maud_ratePlatformConverted from then on.
        maud_rateNative = 0,
        // The def's sampleRate, which the device must run at without
        // conversion, or the stream is refused. On PipeWire that is the
        // graph's rate, which every device runs at.
        maud_rateRequired = 1,
        // The def's sampleRate, converted by the platform's own converter.
        // Refused where the platform has none.
        maud_ratePlatformConverted = 2,
    };

    // One object of an object stream (maul-audio/objects.h).
    typedef struct maudStreamObject maudStreamObject;

    // One period of a stream, as its callback sees it.
    typedef struct maudStreamBlock
    {
        // Output and duplex streams: frameCount interleaved frames to fill,
        // cleared to silence before the call. NULL for input streams.
        float* output;
        // Input and duplex streams: frameCount interleaved frames captured,
        // a duplex stream's in step with its output. NULL for output
        // streams.
        const float* input;
        uint32_t frameCount;
        uint32_t sampleRate;
        maudChannelLayout layout;
        // The stream frame index of the block's first frame. An input's
        // blocks follow on one another, except where its platform stream
        // is connected again, after a move or a server's restart: the
        // frames it had gathered toward a block there are dropped, so that
        // no block joins two devices' sound, and the next block's position
        // is past them.
        uint64_t position;
        // Object streams: the def's objectCount objects to fill and place
        // (maul-audio/objects.h), and how many active ones the platform
        // takes this period; the bed is output. NULL and 0 otherwise.
        maudStreamObject* objects;
        uint32_t objectCount;
        uint32_t availableObjectCount;
    } maudStreamBlock;

    // The host's real-time callback. It must not allocate, lock or wait.
    // Of the stream's context it may call only maudStream_GetFormat,
    // maudStream_GetPosition, maudStream_GetClock, maudContext_GetMisuse and
    // maudGetHostNanoseconds, and render or feed another offline stream
    // (maudStream_Render, maudStream_Feed, maudStream_RenderObjects). Any other
    // call that changes the context is refused with maud_errorBusy and
    // counted as misuse, rendering its own stream again included.
    typedef void maudStreamFunction(const maudStreamBlock* block, void* user);

    // Parts of the platform's voice processing, as flags: asked for by an
    // input or duplex stream, and reported as active.
    typedef uint32_t maudVoiceProcessing;

    enum
    {
        maud_voiceNone = 0,
        // Removes what the speakers play from what the microphone hears.
        maud_voiceEchoCancellation = 1,
        maud_voiceNoiseSuppression = 2,
        // Levels the microphone's signal.
        maud_voiceGainControl = 4,
    };

    // Whether a stream shares its device with other streams and
    // applications.
    typedef int32_t maudShareMode;

    enum
    {
        // Through the platform's mixer, with others: the default.
        maud_shareShared = 0,
        // The device for this stream alone: WASAPI's exclusive mode,
        // CoreAudio's hog mode, an ALSA hardware PCM.
        maud_shareExclusive = 1,
    };

    // What the platform does with an output stream marked as already
    // spatialized (contentSpatialized).
    typedef int32_t maudSpatialMark;

    enum
    {
        // The stream is not marked.
        maud_markNone = 0,
        // The platform does not say whether it spatializes the stream.
        maud_markUnknown = 1,
        // The platform leaves the stream unprocessed: it took the mark, or
        // never spatializes such a stream.
        maud_markHonored = 2,
        // The platform may spatialize the stream anyway.
        maud_markIgnored = 3,
    };

    // How a stream is made. Build it with maudDefaultStreamDef.
    typedef struct maudStreamDef
    {
        uint32_t cookie;
        maudDirection direction;
        maudStreamMode mode;
        maudRatePolicy ratePolicy;
        maudChannelLayout layout;
        // Frames per second for maud_rateRequired and
        // maud_ratePlatformConverted, from 8,000 to 384,000; 0 for
        // maud_rateNative.
        uint32_t sampleRate;
        // Frames per callback; 0 asks for the backend's default, 10 ms on
        // the offline backend.
        uint32_t periodFrames;
        // The device, or the null id to follow the default device of the
        // stream's direction and role. For a duplex stream, the output;
        // for a loopback stream, the output whose sound it captures (the
        // null id follows the role's default output).
        maudDeviceId device;
        // A duplex stream's input device, or the null id to follow the
        // default input of its role. Unused by other streams.
        maudDeviceId inputDevice;
        // The platform voice processing an input or duplex stream asks for;
        // maud_voiceNone, the default, asks the platform to leave the
        // signal alone where it can. Output streams take maud_voiceNone.
        maudVoiceProcessing voice;
        // maud_shareExclusive asks for the device for this stream alone,
        // never falling back to shared: it needs a device (not the null
        // id), and is refused with maud_errorUnsupported where the
        // backend or device cannot give it (PipeWire, PulseAudio, the web,
        // the offline backend, ALSA's default PCM, duplex streams) and
        // with maud_errorPlatform while another application holds the
        // device. An exclusive stream plays the device's own rate:
        // maud_ratePlatformConverted is refused.
        maudShareMode share;
        // The role whose default a stream on the null device follows.
        maudDeviceRole role;
        // Whether an output or duplex stream's content is already
        // spatialized (a binaural or transaural mix), so that no platform
        // spatializer processes it again; the status says what the
        // platform did with the mark. Input streams take false.
        bool contentSpatialized;
        // A loopback stream's request to leave the host process's own
        // output out of what it captures, so that an echo canceller's
        // reference holds only the other sounds the device plays. Refused
        // with maud_errorUnsupported by every backend for now: PipeWire,
        // PulseAudio and the web have no way, and WASAPI's process
        // loopback is not yet offered. Other streams take false.
        bool loopbackExcludesSelf;
        // An output stream's positioned objects, up to
        // MAUD_MAX_STREAM_OBJECTS: an object stream (maul-audio/objects.h),
        // whose layout is its bed's. Shared only; refused with
        // maud_errorUnsupported where the backend has no object renderer.
        // 0 for an ordinary stream.
        uint32_t objectCount;
        maudStreamFunction* callback;
        void* user;
    } maudStreamDef;

    // What a stream runs at.
    typedef struct maudStreamFormat
    {
        uint32_t sampleRate;
        uint32_t periodFrames;
        maudChannelLayout layout;
        // The policy in effect.
        maudRatePolicy ratePolicy;
    } maudStreamFormat;

    // Why a stream cannot run.
    typedef int32_t maudSuspendReason;

    enum
    {
        // It is not suspended.
        maud_suspendNone = 0,
        // Its device disappeared, and it was opened on that device. On
        // the web, also when the browser refuses to play on it (the
        // device left since it was listed, or the page may not choose
        // outputs).
        maud_suspendDeviceLost = 1,
        // It follows the default device, and its direction has no device.
        maud_suspendNoDevice = 2,
        // The platform holds audio until the user acts: on the web, until
        // a user gesture's handler calls maudContext_Unlock; on iOS, while
        // an interruption (a call, an alarm) lasts, and after one that
        // ended without the hint to resume, until maudContext_Unlock or a
        // focus request.
        maud_suspendPolicy = 3,
        // The platform has not granted access to its device: on the web,
        // until the user allows the microphone. A refusal leaves it here.
        // When the browser ends a capture's track (its microphone went,
        // or its permission was withdrawn), the capture is opened again,
        // on the default if its device went, and waits here meanwhile; a
        // capture on the default is opened again the same way when the
        // system's default microphone moves, as an open track stays on
        // its device. A loopback stream whose sharing the user stopped stays here: only
        // a new stream made in a gesture's handler can ask again.
        maud_suspendPermission = 4,
        // The host suspended the context (maudContext_SetSuspended): its
        // application is in the background, hidden, or asleep.
        maud_suspendHost = 5,
        // The platform failed to open it on its device: the device
        // refused its format, or the audio service is restarting. The
        // library tries again after a wait that grows to a few seconds,
        // and resumes it once it opens.
        maud_suspendPlatform = 6,
    };

    // Where a stream stands.
    // How a duplex stream keeps its input in step with its output.
    typedef int32_t maudDriftPolicy;

    enum
    {
        // One direction, or both on one clock: nothing drifts. The ring
        // stays, absorbing the order of the halves' callbacks; the
        // platform absorbs any difference between the devices (PipeWire's
        // graph, the web's AudioContext, one CoreAudio device).
        maud_driftNone = 0,
        // Two clocks: the input waits in a ring held near two periods.
        // When it runs short the missing frames are silence; past four
        // periods the oldest beyond two are dropped. Each is counted.
        maud_driftSlip = 1,
    };

    typedef struct maudStreamStatus
    {
        // Whether the host started it.
        bool started;
        // Why it cannot run, or maud_suspendNone. A started stream that is
        // suspended renders nothing until it resumes.
        maudSuspendReason suspension;
        // The device it is on; the null id while it has none. For a duplex
        // stream, the output's.
        maudDeviceId device;
        // How a duplex stream's input follows its output.
        maudDriftPolicy drift;
        // Input frames a duplex stream has slipped: dropped, or played as
        // silence, under maud_driftSlip.
        uint64_t slippedFrameCount;
        // Whether the platform has said which voice processing runs on an
        // input or duplex stream; false while it has not, or where it
        // never says. Platforms may ignore a request.
        bool voiceReported;
        // The parts it said are active, once reported.
        maudVoiceProcessing voiceActive;
        // Times the platform revealed that an output played without the
        // stream's frames (underrunCount) or that an input lost frames before
        // the stream got them (overrunCount). A duplex stream's are its
        // output's and its input's; its slips are counted apart. On ALSA
        // through a sound server, an output whose sink stops taking frames
        // mid-stream and resumes later also counts an underrun: the server
        // reports it as it reports a starved stream.
        uint64_t underrunCount;
        uint64_t overrunCount;
        // Whether the stream keeps other streams and applications off its
        // device: an exclusive stream, or an ALSA hardware PCM, which does
        // so even when opened shared.
        bool exclusive;
        // For a stream marked contentSpatialized, what the platform does
        // with the mark; maud_markNone for an unmarked stream.
        maudSpatialMark spatialMark;
    } maudStreamStatus;

    /// Returns the default stream def: an output stream in callback mode,
    /// stereo, at the device's native rate, with the backend's default
    /// period, following the general role's default device, and no
    /// callback.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_API maudStreamDef maudDefaultStreamDef(void);

    /// Creates a stream, stopped, and allocates everything it will use.
    ///
    /// @param context      The context.
    /// @param def          The def, from maudDefaultStreamDef, with a
    ///                     callback.
    /// @param streamOut    Receives the stream's id; the null id on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL argument, a def
    ///         without its cookie or callback, or a value out of range;
    ///         `maud_errorLimit` for an objectCount past
    ///         MAUD_MAX_STREAM_OBJECTS; `maud_errorUnsupported` for what the backend cannot do (the
    ///         offline backend has only pull mode and no converter; ALSA,
    ///         Core Audio, iOS and AAudio have no loopback, and no platform
    ///         an exclusive one);
    ///         `maud_errorCapacity` past the stream or period limit or when the
    ///         allocator fails; `maud_errorBusy` on a thread rendering one of
    ///         the context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudCreateStream(maudContext* context,
                                                        const maudStreamDef* def,
                                                        maudStreamId* streamOut);

    /// Destroys a stream. Its id becomes stale, before the stream's memory
    /// goes back to the allocator, so the allocator's free finds the stream
    /// gone if it reads it back. On a platform backend its callback has
    /// returned for the last time when this returns.
    ///
    /// @param context  The context.
    /// @param stream   The stream.
    /// @return `maud_success`; `maud_errorStale` for an id that names no
    ///         stream; `maud_errorInvalid` for a NULL context;
    ///         `maud_errorBusy` on a thread rendering one of the context's
    ///         streams or running its allocator, or, on the offline backend,
    ///         while another thread renders the stream.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudDestroyStream(maudContext* context, maudStreamId stream);

    /// Starts a stream. Starting a started stream does nothing.
    ///
    /// @param context  The context.
    /// @param stream   The stream.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context; `maud_errorBusy` on a thread rendering one of the
    ///         context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudStream_Start(maudContext* context, maudStreamId stream);

    /// Stops a stream. Stopping a stopped stream does nothing.
    ///
    /// @param context  The context.
    /// @param stream   The stream.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context; `maud_errorBusy` on a thread rendering one of the
    ///         context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudStream_Stop(maudContext* context, maudStreamId stream);

    /// Reports what a stream runs at.
    ///
    /// @param context    The context.
    /// @param stream     The stream.
    /// @param formatOut  Receives the format; all zero on failure.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL pointer.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudStream_GetFormat(const maudContext* context,
                                                            maudStreamId stream,
                                                            maudStreamFormat* formatOut);

    /// Reports whether a stream is started, suspended, and on which device.
    ///
    /// @param context    The context.
    /// @param stream     The stream.
    /// @param statusOut  Receives the status; all zero on failure.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL pointer.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudStream_GetStatus(const maudContext* context,
                                                            maudStreamId stream,
                                                            maudStreamStatus* statusOut);

    /// Reports how many frames a stream has moved to or from its device.
    ///
    /// @param context      The context.
    /// @param stream       The stream.
    /// @param positionOut  Receives the frame count; 0 on failure.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL pointer.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudStream_GetPosition(const maudContext* context,
                                                              maudStreamId stream,
                                                              uint64_t* positionOut);

    // Where a stream's frames meet the host clock, as the platform last
    // reported it.
    typedef struct maudStreamClock
    {
        // A frame of the stream, counted from 0 as maudStream_GetPosition
        // counts.
        uint64_t position;
        // When that frame is heard (output) or was captured (input), in
        // nanoseconds of maudGetHostNanoseconds' clock; 0 before the
        // stream's first callback, and always on the offline backend,
        // whose clock is the caller's. A loopback's frame is heard when
        // its device plays it: the time the device's output streams give
        // the same sound.
        int64_t hostNanoseconds;
        // How far that time is from the callback that produced or
        // received the frame: the buffers ahead of the device and the
        // platform's pipeline to it, with what the route adds. Negative
        // for a loopback whose platform hands it the mix before the
        // device plays it, as Windows does by about 10 ms.
        int64_t latencyNanoseconds;
    } maudStreamClock;

    /// Reports where a stream's frames meet the host clock. The platform
    /// stamps it at each callback, so it follows route changes; a frame's
    /// time follows from it at the stream's rate.
    ///
    /// @param context   The context.
    /// @param stream    The stream.
    /// @param clockOut  Receives the clock; all zero on failure.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL pointer.
    /// @par Thread safety
    /// Safe from any thread. It never makes the rendering thread wait.
    MAUD_NODISCARD MAUD_API maudResult maudStream_GetClock(const maudContext* context,
                                                           maudStreamId stream,
                                                           maudStreamClock* clockOut);

    /// Returns the host clock streams are stamped with: CLOCK_MONOTONIC on
    /// Linux and other POSIX systems, the performance counter on Windows,
    /// the HAL's host time on macOS, `performance.now()` on the web.
    ///
    /// @return Nanoseconds since an unspecified start.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait.
    MAUD_API int64_t maudGetHostNanoseconds(void);

    /// Renders the next frames of an offline output stream into a caller
    /// buffer, calling the stream's callback once per period as needed, on
    /// the calling thread. The stream's clock advances by frameCount. A
    /// rate change from a move to another device applies from the first
    /// block this call produces.
    ///
    /// @param context     The context.
    /// @param stream      A started, running output stream of an offline
    ///                    context.
    /// @param framesOut   Room for frameCount interleaved frames. May be NULL
    ///                    when frameCount is 0. Silence on failure, except
    ///                    as the family conventions' rule on outputs
    ///                    allows (docs/internals/maul-conventions.md): left
    ///                    as it was when maud_errorBusy refuses a call back
    ///                    in, from the stream's own callback while this
    ///                    thread renders it or from the context's
    ///                    allocator, since the outer call may be filling
    ///                    these frames; and with a NULL context or a stale
    ///                    id, when no stream gives their size.
    /// @param frameCount  The number of frames.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL pointer where frames are due, an input stream or a total
    ///         that does not fit in memory; `maud_errorUnsupported` on a
    ///         context that is not offline; `maud_errorState` for a stopped
    ///         or suspended stream; `maud_errorBusy` for one already rendering,
    ///         or on a thread running the context's allocator.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. A stream renders on one
    /// thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudStream_Render(maudContext* context, maudStreamId stream,
                                                         float* framesOut, uint32_t frameCount);

    /// Feeds the next frames to an offline input stream from a caller
    /// buffer, calling the stream's callback once per completed period, on
    /// the calling thread. The stream's clock advances by frameCount. A
    /// loopback stream is fed the same way, with what its device played.
    ///
    /// @param context     The context.
    /// @param stream      A started, running input or loopback stream of
    ///                    an offline context.
    /// @param frames      frameCount interleaved frames. May be NULL when
    ///                    frameCount is 0.
    /// @param frameCount  The number of frames.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL pointer where frames are due, an output stream or a total
    ///         that does not fit in memory; `maud_errorUnsupported` on a
    ///         context that is not offline; `maud_errorState` for a stopped
    ///         or suspended stream; `maud_errorBusy` for one already rendering,
    ///         or on a thread running the context's allocator.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. A stream renders on one
    /// thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudStream_Feed(maudContext* context, maudStreamId stream,
                                                       const float* frames, uint32_t frameCount);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_STREAM_H
