// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Win32 touch and pen.

#include "win32_pointer.h"

// Windows' pressure runs from 0 to 1024, and a pen's tilt from -90 to 90
// degrees; a driver's values past them are held to them.
#define PRESSURE_RANGE 1024.0f
#define MOST_TILT      90

static float PressureOf(UINT32 pressure)
{
    return pressure < (UINT32)PRESSURE_RANGE ? (float)pressure / PRESSURE_RANGE : 1.0f;
}

static float TiltOf(INT32 tilt)
{
    return (float)(tilt < -MOST_TILT ? -MOST_TILT : tilt > MOST_TILT ? MOST_TILT : tilt);
}

static void Post(mwinWin32Window* window, const mwinEvent* event)
{
    mwinPost(window->platform->context, window->slot, event);
}

// When a pointer's input happened: the performance counter's value
// Windows took with it, or, where it gave none, the message's time.
static uint64_t TimeOf(mwinWin32Window* window, const POINTER_INFO* info)
{
    return mwinWin32InputTime(window->platform, info->PerformanceCount != 0
                                                    ? mwinWin32CounterNs(info->PerformanceCount)
                                                    : mwinWin32MessageTime());
}

// A place on the screen in the window's logical units.
static mwinPosition PositionOf(const mwinWin32Window* window, POINT point)
{
    ScreenToClient(window->hwnd, &point);
    float scale = mwinWin32Scale(window->dpi);
    return (mwinPosition){(float)point.x / scale, (float)point.y / scale};
}

// The slot of a touch followed on the window, or -1. Id 0 finds a
// vacant slot.
static int TouchSlot(const mwinWin32Window* window, UINT32 id)
{
    for (int i = 0; i < MWIN_WIN32_TOUCHES; i++)
    {
        if (window->touches[i] == id)
        {
            return i;
        }
    }
    return -1;
}

static void PostTouch(mwinWin32Window* window, mwinEventKind type, UINT32 id, mwinPosition position,
                      float pressure, uint64_t timeNs)
{
    mwinEvent event = {0};
    event.kind = type;
    event.timeNs = timeNs;
    event.data.touch = (mwinTouchEvent){id, position, pressure};
    Post(window, &event);
}

static void OnTouch(mwinWin32Window* window, UINT message, UINT32 id)
{
    POINTER_TOUCH_INFO info;
    if (!GetPointerTouchInfo(id, &info))
    {
        return;
    }
    // Windows' ids start at 1; a touch past the ones followed is left
    // out, all its life.
    int slot = TouchSlot(window, message == WM_POINTERDOWN ? 0 : id);
    if (id == 0 || slot < 0)
    {
        return;
    }
    POINTER_FLAGS flags = info.pointerInfo.pointerFlags;
    mwinEventKind type = mwin_eventTouchMoved;
    if (message == WM_POINTERDOWN)
    {
        type = mwin_eventTouchDown;
        window->touches[slot] = id;
    }
    else if (message == WM_POINTERUP)
    {
        type = (flags & POINTER_FLAG_CANCELED) != 0 ? mwin_eventTouchCancelled : mwin_eventTouchUp;
        window->touches[slot] = 0;
    }
    float pressure =
        (info.touchMask & TOUCH_MASK_PRESSURE) != 0 ? PressureOf(info.pressure) : -1.0f;
    PostTouch(window, type, id, PositionOf(window, info.pointerInfo.ptPixelLocation), pressure,
              TimeOf(window, &info.pointerInfo));
}

static mwinPenFlags PenFlagsOf(const POINTER_PEN_INFO* info)
{
    mwinPenFlags flags = 0;
    flags |= (info->penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) != 0 ? mwin_penEraser : 0;
    flags |= (info->pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT) != 0 ? mwin_penContact : 0;
    flags |= (info->penFlags & PEN_FLAG_BARREL) != 0 ? mwin_penBarrel : 0;
    return flags;
}

static void PostPen(mwinWin32Window* window, mwinEventKind type, const mwinPenEvent* pen,
                    uint64_t timeNs)
{
    mwinEvent event = {0};
    event.kind = type;
    event.timeNs = timeNs;
    event.data.pen = *pen;
    Post(window, &event);
}

// Whether a place on the screen is in the window's client area.
MWIN_NODISCARD static bool InClient(const mwinWin32Window* window, POINT point)
{
    RECT client;
    return ScreenToClient(window->hwnd, &point) && GetClientRect(window->hwnd, &client) &&
           PtInRect(&client, point);
}

// A pen: its barrel button's changes, then where it is, down or up as
// its contact changes. One lifted past the client area has left it, and
// lets go of its barrel button there.
static void OnPen(mwinWin32Window* window, UINT32 id)
{
    POINTER_PEN_INFO info;
    if (!GetPointerPenInfo(id, &info))
    {
        return;
    }
    uint64_t timeNs = TimeOf(window, &info.pointerInfo);
    mwinPenFlags flags = PenFlagsOf(&info);
    bool contact = (flags & mwin_penContact) != 0;
    if (!contact && !InClient(window, info.pointerInfo.ptPixelLocation))
    {
        flags &= (mwinPenFlags)~mwin_penBarrel;
    }
    mwinPenEvent pen = {0};
    pen.position = PositionOf(window, info.pointerInfo.ptPixelLocation);
    // Without a measure, the pen presses fully or not at all.
    pen.pressure = (info.penMask & PEN_MASK_PRESSURE) != 0 ? PressureOf(info.pressure)
                                                           : (contact ? 1.0f : 0.0f);
    pen.tiltX = (info.penMask & PEN_MASK_TILT_X) != 0 ? TiltOf(info.tiltX) : 0.0f;
    pen.tiltY = (info.penMask & PEN_MASK_TILT_Y) != 0 ? TiltOf(info.tiltY) : 0.0f;
    pen.flags = flags;
    if (((flags ^ window->penFlags) & mwin_penBarrel) != 0)
    {
        pen.button = mwin_penButtonBarrel;
        PostPen(window,
                (flags & mwin_penBarrel) != 0 ? mwin_eventPenButtonDown : mwin_eventPenButtonUp,
                &pen, timeNs);
        pen.button = mwin_penButtonNone;
    }
    bool touched = ((flags ^ window->penFlags) & mwin_penContact) != 0;
    window->penFlags = flags;
    window->penPosition = pen.position;
    mwinEventKind type = !touched  ? mwin_eventPenMoved
                         : contact ? mwin_eventPenDown
                                   : mwin_eventPenUp;
    PostPen(window, type, &pen, timeNs);
}

// Lets go of the pen's barrel button, where the pen was last.
static void ReleaseBarrel(mwinWin32Window* window, uint64_t timeNs)
{
    if ((window->penFlags & mwin_penBarrel) == 0)
    {
        return;
    }
    window->penFlags &= (mwinPenFlags)~mwin_penBarrel;
    mwinPenEvent pen = {
        .position = window->penPosition, .flags = window->penFlags, .button = mwin_penButtonBarrel};
    PostPen(window, mwin_eventPenButtonUp, &pen, timeNs);
}

// Windows took a touch or a pen still down: it will not come up here. A
// pen is captured only while it is down, so the end of its capture says
// nothing of one that hovers. Windows may send the message rather than
// post it, so its time is the one it is handled at.
static void OnCaptureLost(mwinWin32Window* window, POINTER_INPUT_TYPE type, UINT32 id)
{
    uint64_t timeNs = mwinWin32InputTime(window->platform, mwinWin32Now());
    int slot = type == PT_TOUCH && id != 0 ? TouchSlot(window, id) : -1;
    if (slot >= 0)
    {
        window->touches[slot] = 0;
        PostTouch(window, mwin_eventTouchCancelled, id, (mwinPosition){0.0f, 0.0f}, -1.0f, timeNs);
    }
    if (type == PT_PEN && (window->penFlags & mwin_penContact) != 0)
    {
        ReleaseBarrel(window, timeNs);
        window->penFlags &= (mwinPenFlags)~mwin_penContact;
        mwinPenEvent pen = {.position = window->penPosition, .flags = window->penFlags};
        PostPen(window, mwin_eventPenUp, &pen, timeNs);
    }
}

// A pen that hovers past the client area, out of range or onto the
// frame: the release of its barrel button would not be told here. One
// that is down is captured, and its messages go on.
static void OnPenLeft(mwinWin32Window* window)
{
    if ((window->penFlags & mwin_penContact) == 0)
    {
        ReleaseBarrel(window, mwinWin32InputTime(window->platform, mwinWin32MessageTime()));
    }
}

bool mwinWin32HandlePointer(mwinWin32Window* window, UINT message, WPARAM wParam)
{
    if (message != WM_POINTERDOWN && message != WM_POINTERUPDATE && message != WM_POINTERUP &&
        message != WM_POINTERCAPTURECHANGED && message != WM_POINTERLEAVE &&
        message != WM_NCPOINTERUPDATE)
    {
        return false;
    }
    UINT32 id = GET_POINTERID_WPARAM(wParam);
    POINTER_INPUT_TYPE type = PT_POINTER;
    if (!GetPointerType(id, &type) || (type != PT_TOUCH && type != PT_PEN))
    {
        return false;
    }
    if (message == WM_POINTERLEAVE || message == WM_NCPOINTERUPDATE)
    {
        if (type == PT_PEN)
        {
            OnPenLeft(window);
        }
        // The frame's own handling of the pointer goes on.
        return false;
    }
    if (message == WM_POINTERCAPTURECHANGED)
    {
        OnCaptureLost(window, type, id);
        return true;
    }
    if (type == PT_TOUCH)
    {
        OnTouch(window, message, id);
    }
    else
    {
        OnPen(window, id);
    }
    return true;
}
