// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The offline backend's scripted devices: a host adds and removes
// devices and sets defaults, and the context reacts as it would to the
// platform, so device changes can be tested without hardware.

#ifndef MAUL_AUDIO_OFFLINE_H
#define MAUL_AUDIO_OFFLINE_H

#include "maul-audio/device.h"

#ifdef __cplusplus
extern "C"
{
#endif

    // An offline device. Build it with maudDefaultOfflineDeviceDef. It runs
    // at any rate from 8,000 to 384,000 without conversion.
    typedef struct maudOfflineDeviceDef
    {
        uint32_t cookie;
        maudDirection direction;
        maudChannelLayout layout;
        // Its native rate.
        uint32_t sampleRate;
        // What it leads to.
        maudDeviceForm form;
        // Its display name and key, UTF-8, with their lengths in bytes.
        const char* name;
        size_t nameLength;
        const char* key;
        size_t keyLength;
    } maudOfflineDeviceDef;

    /// Returns the default offline device def: an output, stereo, at
    /// 48,000, of unknown form, with an empty name and key.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_API maudOfflineDeviceDef maudDefaultOfflineDeviceDef(void);

    /// Adds a device to an offline context. If its direction had no device
    /// it becomes the default for both roles, and streams waiting for one
    /// move to it.
    ///
    /// @param context      An offline context.
    /// @param def          The def, from maudDefaultOfflineDeviceDef.
    /// @param deviceOut    Receives the device's id; the null id on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer where one
    ///         is required, a def without its cookie, or a value out of range;
    ///         `maud_errorCapacity` past the device limit or the name and key
    ///         limit; `maud_errorUnsupported` on a context that is not offline;
    ///         `maud_errorBusy` on a thread rendering one of the context's
    ///         streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudCreateOfflineDevice(maudContext* context,
                                                               const maudOfflineDeviceDef* def,
                                                               maudDeviceId* deviceOut);

    /// Removes a device from an offline context, as an unplug would. A
    /// default it was passes to the first remaining device of its direction.
    /// Streams on it move or are suspended.
    ///
    /// @param context  An offline context.
    /// @param device   The device.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context; `maud_errorUnsupported` on a context that is not
    ///         offline; `maud_errorBusy` on a thread rendering one of the
    ///         context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudDestroyOfflineDevice(maudContext* context,
                                                                maudDeviceId device);

    /// Makes a device the default of its direction for a role. Streams that
    /// follow that default move to it.
    ///
    /// @param context  An offline context.
    /// @param device   The device.
    /// @param role     The role.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context or an unknown role; `maud_errorUnsupported` on a
    ///         context that is not offline; `maud_errorBusy` on a thread
    ///         rendering one of the context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudOfflineDevice_SetDefault(maudContext* context,
                                                                    maudDeviceId device,
                                                                    maudDeviceRole role);

    /// Makes a device refuse streams as a platform does, until refusal is
    /// `maud_success` again: `maud_errorPlatform` as for a device another
    /// program holds or an audio service restarting, `maud_errorUnsupported`
    /// as for a device that refuses the stream's format. While it is set,
    /// creating a stream on the device, or on a default that is the device,
    /// returns the refusal and makes nothing. A stream already on it, or
    /// one that moves onto it as a default moves, is suspended with
    /// maud_suspendPlatform; it resumes when the refusal is cleared or it
    /// moves to another device. Where a native backend tries such a stream
    /// again on waits that grow to a few seconds, the offline backend
    /// resumes it as the refusal is cleared. The refusal ends with the
    /// device.
    ///
    /// @param context  An offline context.
    /// @param device   The device.
    /// @param refusal  `maud_errorPlatform`, `maud_errorUnsupported`, or
    ///                 `maud_success` to take streams again.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context or any other refusal; `maud_errorUnsupported` on
    ///         a context that is not offline; `maud_errorBusy` on a thread
    ///         rendering one of the context's streams or running its
    ///         allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudOfflineDevice_SetRefusal(maudContext* context,
                                                                    maudDeviceId device,
                                                                    maudResult refusal);

    /// Changes what a device leads to, as plugging headphones into its jack
    /// does: a change posts maud_notifyRouteChanged.
    ///
    /// @param context  An offline context.
    /// @param device   The device.
    /// @param form     Its new form.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context or an unknown form; `maud_errorUnsupported` on a
    ///         context that is not offline; `maud_errorBusy` on a thread
    ///         rendering one of the context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudOfflineDevice_SetForm(maudContext* context,
                                                                 maudDeviceId device,
                                                                 maudDeviceForm form);

    /// Changes a device's native layout and rate, as a user picking another
    /// format in the system's settings does: a change posts
    /// maud_notifyDeviceFormatChanged, and streams on the device that
    /// follow its rate take the new one.
    ///
    /// @param context     An offline context.
    /// @param device      The device.
    /// @param layout      Its new layout.
    /// @param sampleRate  Its new native rate, 8,000 to 384,000.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context, an unknown layout or a rate out of range;
    ///         `maud_errorUnsupported` on a context that is not offline;
    ///         `maud_errorBusy` on a thread rendering one of the context's
    ///         streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudOfflineDevice_SetFormat(maudContext* context,
                                                                   maudDeviceId device,
                                                                   maudChannelLayout layout,
                                                                   uint32_t sampleRate);

    /// Changes what a platform spatializer does on an output device, as a
    /// user turning one on does: a change posts
    /// maud_notifySpatializerChanged. Offline outputs start with none.
    ///
    /// @param context       An offline context.
    /// @param device        An output device.
    /// @param spatializer   Its new state.
    /// @param headTracking  Whether it can follow the listener's head.
    /// @param objectCount   The positioned objects it takes; 0 unless on.
    /// @return `maud_success`; `maud_errorStale`; `maud_errorInvalid` for a
    ///         NULL context, an unknown state, objects while not on, or an
    ///         input device; `maud_errorUnsupported` on a context that is not
    ///         offline; `maud_errorBusy` on a thread rendering one of the
    ///         context's streams or running its allocator.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudOfflineDevice_SetSpatializer(
        maudContext* context, maudDeviceId device, maudPlatformSpatializer spatializer,
        bool headTracking, uint32_t objectCount);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_OFFLINE_H
