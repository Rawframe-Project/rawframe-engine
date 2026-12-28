// SPDX-License-Identifier: MIT AND BSD-3-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright 2014 The Chromium Authors
//
// Android's pointers as the contract's records (android_motion.h).
//
// Theirs: the steps from a pen's tilt and orientation to its tilts toward
// x and y, from Chromium's ui/events/android/motion_event_android.cc.
// Ours: all the rest, the values' repair before those steps included.
// Their license is in LICENSES/BSD-3-Clause-chromium.txt.

#include "android_motion.h"

#include <math.h>
#include <string.h>

#define DEGREES_PER_RADIAN 57.29577951308232f

// A stylus lying flat: Android's tilt runs from 0, upright, to this.
#define FLAT_RADIANS 1.5707963267948966f

static void Post(mwinContext* context, uint32_t slot, const mwinAndroidMotion* motion,
                 mwinEvent* event)
{
    event->timeNs = motion->timeNs;
    mwinPost(context, slot, event);
}

// A value from 0 to 1; one that is not a number is 0.
static float Unit(float value)
{
    return !(value > 0.0f) ? 0.0f : value > 1.0f ? 1.0f : value;
}

// A value that is not finite, as 0.
static float Finite(float value)
{
    return isfinite(value) ? value : 0.0f;
}

// A sample as the contract can hold it: the system's values come from
// another process and an input device, so positions, scrolling and
// orientations that are not finite are 0, and a tilt is kept from
// upright to flat (pressures are kept from 0 to 1 where they are posted).
static void Repair(mwinAndroidMotion* motion)
{
    motion->scroll.x = Finite(motion->scroll.x);
    motion->scroll.y = Finite(motion->scroll.y);
    for (uint32_t i = 0; i < motion->count; i++)
    {
        mwinAndroidPointer* pointer = &motion->pointers[i];
        pointer->position.x = Finite(pointer->position.x);
        pointer->position.y = Finite(pointer->position.y);
        pointer->orientation = Finite(pointer->orientation);
        pointer->tilt = !(pointer->tilt > 0.0f)        ? 0.0f
                        : pointer->tilt > FLAT_RADIANS ? FLAT_RADIANS
                                                       : pointer->tilt;
    }
}

// The touch of an Android pointer id, or null.
static mwinAndroidTouch* TouchOf(mwinAndroidPointers* pointers, int32_t id)
{
    for (size_t i = 0; i < MWIN_ANDROID_POINTERS; i++)
    {
        if (pointers->touches[i].down && pointers->touches[i].pointer == id)
        {
            return &pointers->touches[i];
        }
    }
    return nullptr;
}

static void PostTouch(mwinContext* context, uint32_t slot, const mwinAndroidMotion* motion,
                      mwinEventKind type, const mwinAndroidTouch* touch, float pressure)
{
    mwinEvent event = {.kind = type};
    event.data.touch = (mwinTouchEvent){touch->id, touch->position, pressure};
    Post(context, slot, motion, &event);
}

static void TouchDown(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                      const mwinAndroidMotion* motion, const mwinAndroidPointer* pointer)
{
    for (size_t i = 0; i < MWIN_ANDROID_POINTERS; i++)
    {
        mwinAndroidTouch* touch = &pointers->touches[i];
        if (!touch->down)
        {
            pointers->nextTouch += 1;
            *touch = (mwinAndroidTouch){true, pointer->id, pointers->nextTouch, pointer->position};
            PostTouch(context, slot, motion, mwin_eventTouchDown, touch, Unit(pointer->pressure));
            return;
        }
    }
}

static void TouchUp(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                    const mwinAndroidMotion* motion, const mwinAndroidPointer* pointer)
{
    mwinAndroidTouch* touch = TouchOf(pointers, pointer->id);
    if (touch != nullptr)
    {
        touch->position = pointer->position;
        PostTouch(context, slot, motion, mwin_eventTouchUp, touch, Unit(pointer->pressure));
        touch->down = false;
    }
}

// A finger moved, where it moved.
static void TouchMoved(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                       const mwinAndroidMotion* motion, const mwinAndroidPointer* pointer)
{
    mwinAndroidTouch* touch = TouchOf(pointers, pointer->id);
    if (touch != nullptr &&
        (touch->position.x != pointer->position.x || touch->position.y != pointer->position.y))
    {
        touch->position = pointer->position;
        PostTouch(context, slot, motion, mwin_eventTouchMoved, touch, Unit(pointer->pressure));
    }
}

static void CancelTouches(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                          const mwinAndroidMotion* motion)
{
    for (size_t i = 0; i < MWIN_ANDROID_POINTERS; i++)
    {
        mwinAndroidTouch* touch = &pointers->touches[i];
        if (touch->down)
        {
            PostTouch(context, slot, motion, mwin_eventTouchCancelled, touch, -1.0f);
            touch->down = false;
        }
    }
}

static void PostPen(mwinContext* context, uint32_t slot, const mwinAndroidPointers* pointers,
                    const mwinAndroidMotion* motion, const mwinAndroidPointer* pointer,
                    mwinEventKind type, mwinPenButton button)
{
    // Chromium's steps from Android's tilt and orientation to tilts toward
    // x and y.
    float across = sinf(pointer->tilt);
    // Lying flat, the cosine's rounding may fall below 0, past 90 degrees.
    float up = fmaxf(cosf(pointer->tilt), 0.0f);
    mwinPenFlags flags = (mwinPenFlags)((pointer->tool == mwin_androidEraser ? mwin_penEraser : 0) |
                                        (pointers->penContact ? mwin_penContact : 0) |
                                        (pointers->penBarrel ? mwin_penBarrel : 0));
    mwinEvent event = {.kind = type};
    event.data.pen = (mwinPenEvent){
        .position = pointer->position,
        .pressure = pointers->penContact ? Unit(pointer->pressure) : 0.0f,
        .tiltX = atan2f(sinf(-pointer->orientation) * across, up) * DEGREES_PER_RADIAN,
        .tiltY = atan2f(cosf(-pointer->orientation) * across, up) * DEGREES_PER_RADIAN,
        .flags = flags,
        .button = button,
    };
    Post(context, slot, motion, &event);
}

static void Pen(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                const mwinAndroidMotion* motion, const mwinAndroidPointer* pointer)
{
    bool barrel = (motion->buttons & mwin_androidStylusPrimary) != 0;
    if (barrel != pointers->penBarrel)
    {
        pointers->penBarrel = barrel;
        PostPen(context, slot, pointers, motion, pointer,
                barrel ? mwin_eventPenButtonDown : mwin_eventPenButtonUp, mwin_penButtonBarrel);
    }
    switch (motion->action)
    {
    case mwin_androidDown:
    case mwin_androidPointerDown:
        pointers->penContact = true;
        PostPen(context, slot, pointers, motion, pointer, mwin_eventPenDown, mwin_penButtonNone);
        break;
    case mwin_androidUp:
    case mwin_androidPointerUp:
    case mwin_androidCancel:
        if (pointers->penContact)
        {
            pointers->penContact = false;
            PostPen(context, slot, pointers, motion, pointer, mwin_eventPenUp, mwin_penButtonNone);
        }
        break;
    case mwin_androidMove:
    case mwin_androidHoverEnter:
    case mwin_androidHoverMove:
        PostPen(context, slot, pointers, motion, pointer, mwin_eventPenMoved, mwin_penButtonNone);
        break;
    default:
        break;
    }
}

// A touch screen's sample: each pointer by its tool, the one an action
// is about for a press or a release, every one for a move.
static void Screen(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                   const mwinAndroidMotion* motion)
{
    if (motion->action == mwin_androidCancel)
    {
        CancelTouches(context, slot, pointers, motion);
    }
    bool every = motion->action == mwin_androidMove || motion->action == mwin_androidCancel;
    for (uint32_t i = 0; i < motion->count; i++)
    {
        const mwinAndroidPointer* pointer = &motion->pointers[i];
        bool pen = pointer->tool == mwin_androidStylus || pointer->tool == mwin_androidEraser;
        if (!every && i != motion->index)
        {
            continue;
        }
        if (pen)
        {
            Pen(context, slot, pointers, motion, pointer);
            continue;
        }
        switch (motion->action)
        {
        case mwin_androidDown:
        case mwin_androidPointerDown:
            TouchDown(context, slot, pointers, motion, pointer);
            break;
        case mwin_androidUp:
        case mwin_androidPointerUp:
            TouchUp(context, slot, pointers, motion, pointer);
            break;
        case mwin_androidMove:
            TouchMoved(context, slot, pointers, motion, pointer);
            break;
        default:
            break;
        }
    }
}

// The contract's button of one of Android's, or 0.
static mwinMouseButton ButtonOf(uint32_t button)
{
    switch (button)
    {
    case mwin_androidPrimary:
        return mwin_mouseButtonLeft;
    case mwin_androidSecondary:
        return mwin_mouseButtonRight;
    case mwin_androidTertiary:
        return mwin_mouseButtonMiddle;
    case mwin_androidBack:
        return mwin_mouseButtonBack;
    case mwin_androidForward:
        return mwin_mouseButtonForward;
    default:
        return 0;
    }
}

static void PostCursor(mwinContext* context, uint32_t slot, const mwinAndroidPointers* pointers,
                       const mwinAndroidMotion* motion, mwinEventKind type, mwinMouseButton button,
                       uint8_t clicks)
{
    mwinEvent event = {.kind = type};
    event.data.pointer = (mwinPointerEvent){motion->pointers[0].position, motion->modifiers,
                                            pointers->buttons, button, clicks};
    Post(context, slot, motion, &event);
}

static void Press(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                  const mwinAndroidMotion* motion, mwinMouseButton button)
{
    if (button == 0 || (pointers->buttons & mwinMouseBit(button)) != 0)
    {
        return;
    }
    pointers->buttons |= mwinMouseBit(button);
    uint8_t clicks =
        mwinCountClickWithin(&pointers->clickCounter, button, motion->pointers[0].position,
                             motion->timeNs, pointers->doubleClickNs, MWIN_DOUBLE_CLICK_DISTANCE);
    PostCursor(context, slot, pointers, motion, mwin_eventButtonDown, button, clicks);
}

static void Release(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                    const mwinAndroidMotion* motion, mwinMouseButton button)
{
    if (button == 0 || (pointers->buttons & mwinMouseBit(button)) == 0)
    {
        return;
    }
    pointers->buttons &= ~mwinMouseBit(button);
    PostCursor(context, slot, pointers, motion, mwin_eventButtonUp, button, 0);
}

static void ReleaseAll(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                       const mwinAndroidMotion* motion)
{
    for (uint32_t button = mwin_mouseButtonLeft; button <= mwin_mouseButtonForward; button++)
    {
        Release(context, slot, pointers, motion, (mwinMouseButton)button);
    }
}

// The buttons whose state changed since the last press or release.
static void Buttons(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                    const mwinAndroidMotion* motion)
{
    uint32_t pressed = motion->buttons & ~pointers->androidButtons;
    uint32_t released = pointers->androidButtons & ~motion->buttons;
    pointers->androidButtons = motion->buttons;
    for (uint32_t button = mwin_androidPrimary; button <= mwin_androidForward; button <<= 1)
    {
        if ((released & button) != 0)
        {
            Release(context, slot, pointers, motion, ButtonOf(button));
        }
        if ((pressed & button) != 0)
        {
            Press(context, slot, pointers, motion, ButtonOf(button));
        }
    }
}

static void Cursor(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                   const mwinAndroidMotion* motion)
{
    if (motion->count == 0)
    {
        return;
    }
    bool entered = false;
    if (!pointers->cursorInside && motion->action != mwin_androidHoverExit)
    {
        pointers->cursorInside = true;
        entered = true;
        PostCursor(context, slot, pointers, motion, mwin_eventCursorEntered, 0, 0);
    }
    switch (motion->action)
    {
    case mwin_androidMove:
    case mwin_androidHoverMove:
        PostCursor(context, slot, pointers, motion, mwin_eventCursorMoved, 0, 0);
        break;
    case mwin_androidHoverEnter:
        // Android 11 can end a mouse's hover between two of its moves and
        // send the second as an enter; the cursor never left, so it moved.
        if (!entered)
        {
            PostCursor(context, slot, pointers, motion, mwin_eventCursorMoved, 0, 0);
        }
        break;
    case mwin_androidButtonPress:
    case mwin_androidButtonRelease:
        Buttons(context, slot, pointers, motion);
        break;
    case mwin_androidDown:
        if (motion->buttons == 0)
        {
            Press(context, slot, pointers, motion, mwin_mouseButtonLeft);
        }
        break;
    case mwin_androidUp:
    case mwin_androidCancel:
        pointers->androidButtons = 0;
        ReleaseAll(context, slot, pointers, motion);
        break;
    case mwin_androidScroll:
    {
        mwinEvent event = {.kind = mwin_eventWheel};
        event.data.wheel = motion->scroll;
        Post(context, slot, motion, &event);
        break;
    }
    default:
        break;
    }
}

void mwinAndroidMotionSample(mwinContext* context, uint32_t slot, mwinAndroidPointers* pointers,
                             const mwinAndroidMotion* sample)
{
    mwinAndroidMotion repaired = *sample;
    Repair(&repaired);
    const mwinAndroidMotion* motion = &repaired;
    const mwinAndroidPointer* first = motion->count > 0 ? &motion->pointers[0] : nullptr;
    bool pen = first != nullptr &&
               (first->tool == mwin_androidStylus || first->tool == mwin_androidEraser);
    if (motion->mouse && !pen)
    {
        Cursor(context, slot, pointers, motion);
    }
    else
    {
        Screen(context, slot, pointers, motion);
    }
}

void mwinAndroidForgetPointers(mwinAndroidPointers* pointers)
{
    memset(pointers->touches, 0, sizeof(pointers->touches));
    pointers->penContact = false;
    pointers->penBarrel = false;
    pointers->cursorInside = false;
    pointers->buttons = 0;
    pointers->androidButtons = 0;
}
