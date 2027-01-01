// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Raw Input registrations, taken and given back.

#include "win32_raw_input.h"

// The process's registration for the kind of device another names.
MWIN_NODISCARD static bool Find(const RAWINPUTDEVICE* kind, RAWINPUTDEVICE* foundOut)
{
    RAWINPUTDEVICE devices[MWIN_WIN32_RAW_INPUTS];
    UINT room = MWIN_WIN32_RAW_INPUTS;
    UINT count = GetRegisteredRawInputDevices(devices, &room, sizeof(devices[0]));
    for (UINT i = 0; count != (UINT)-1 && i < count; i++)
    {
        if (devices[i].usUsagePage == kind->usUsagePage && devices[i].usUsage == kind->usUsage)
        {
            *foundOut = devices[i];
            return true;
        }
    }
    return false;
}

bool mwinWin32TakeRawInput(mwinWin32RawInput* taken, RAWINPUTDEVICE device)
{
    if (!taken->held)
    {
        *taken = (mwinWin32RawInput){.ours = device};
        taken->replaced = Find(&device, &taken->before);
        taken->held = RegisterRawInputDevices(&device, 1, sizeof(device)) != 0;
    }
    return taken->held;
}

// Registers what was there before: false when there was nothing, or its
// window is gone. Windows lists every flag but the one that asks to hear of
// devices coming and going, so a registration with a window gets that one
// too: hearing of devices it did not ask about does a program no harm,
// and missing them would. Windows tells of the devices there anew, so the
// program also learns what changed meanwhile.
MWIN_NODISCARD static bool Restore(const mwinWin32RawInput* taken)
{
    RAWINPUTDEVICE before = taken->before;
    if (!taken->replaced)
    {
        return false;
    }
    if (before.hwndTarget != nullptr)
    {
        before.dwFlags |= RIDEV_DEVNOTIFY;
    }
    return RegisterRawInputDevices(&before, 1, sizeof(before)) != 0 ||
           RegisterRawInputDevices(&taken->before, 1, sizeof(taken->before)) != 0;
}

void mwinWin32GiveRawInputBack(mwinWin32RawInput* taken)
{
    RAWINPUTDEVICE now;
    DWORD listed = taken->ours.dwFlags & ~(DWORD)RIDEV_DEVNOTIFY;
    bool ours = taken->held && Find(&taken->ours, &now) &&
                now.hwndTarget == taken->ours.hwndTarget && now.dwFlags == listed;
    taken->held = false;
    if (ours && !Restore(taken))
    {
        RAWINPUTDEVICE gone = {taken->ours.usUsagePage, taken->ours.usUsage, RIDEV_REMOVE, nullptr};
        (void)RegisterRawInputDevices(&gone, 1, sizeof(gone));
    }
}
