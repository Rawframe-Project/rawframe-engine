// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Modes of X11 windows, and showing and hiding them.

#include "x11_mode.h"

#include "allocator.h"
#include "core.h"
#include "monotonic.h"
#include "x11_ask.h"
#include "x11_chrome.h"
#include "x11_reply.h"

#include <string.h>

// How long a window manager may take to show a mode, to take a window or to
// let go of it, from when it was sent the request.
#define DEADLINE_NS 500000000u

// WM_HINTS: its flag for the state a window first shows in, the field of
// that state, and ICCCM's states.
enum
{
    hintState = 1 << 1,
    hintInitialState = 2,
    HINTS_FIELDS = 9,
    stateWithdrawn = 0,
    stateNormal = 1,
    stateIconic = 3,
};

// _NET_WM_STATE client message actions.
enum
{
    stateRemove = 0,
    stateAdd = 1,
};

static void PostMode(mwinX11Platform* platform, uint32_t slot, mwinWindowMode mode)
{
    mwinEvent event = {.kind = mwin_eventModeChanged, .timeNs = mwinMonotonicNow()};
    event.data.mode = mode;
    mwinPost(platform->context, slot, &event);
}

static void SetProperty(const mwinX11Platform* platform, xcb_window_t window, xcb_atom_t property,
                        xcb_atom_t type, uint32_t count, const void* data)
{
    platform->api.changeProperty(platform->connection, XCB_PROP_MODE_REPLACE, window, property,
                                 type, 32, count, data);
}

static void ChangeState(const mwinX11Platform* platform, xcb_window_t window, uint32_t action,
                        xcb_atom_t first, xcb_atom_t second)
{
    const uint32_t data[5] = {action, first, second, 1, 0};
    mwinX11SendToRoot(platform, window, platform->atoms[mwin_atomNetWmState], data);
}

// The _NET_WM_STATE atoms of a mode, before a window is mapped.
static uint32_t StateAtoms(const mwinX11Platform* platform, mwinWindowMode mode, bool above,
                           xcb_atom_t atoms[4])
{
    uint32_t count = 0;
    if (mode == mwin_modeBorderlessFullscreen)
    {
        atoms[count++] = platform->atoms[mwin_atomNetWmStateFullscreen];
    }
    if (mode == mwin_modeMaximized)
    {
        atoms[count++] = platform->atoms[mwin_atomNetWmStateMaximizedVert];
        atoms[count++] = platform->atoms[mwin_atomNetWmStateMaximizedHorz];
    }
    if (above)
    {
        atoms[count++] = platform->atoms[mwin_atomNetWmStateAbove];
    }
    return count;
}

// Writes the state a window manager reads as it maps the window: nobody
// but the program keeps the state of a withdrawn window.
void mwinX11SetStates(const mwinX11Platform* platform, const mwinX11Window* window)
{
    xcb_atom_t states[4];
    uint32_t count = StateAtoms(platform, window->hiddenMode, window->above, states);
    SetProperty(platform, window->window, platform->atoms[mwin_atomNetWmState], XCB_ATOM_ATOM,
                count, states);
    uint32_t hints[HINTS_FIELDS] = {hintState};
    hints[hintInitialState] = window->hiddenMode == mwin_modeMinimized ? stateIconic : stateNormal;
    SetProperty(platform, window->window, XCB_ATOM_WM_HINTS, XCB_ATOM_WM_HINTS, HINTS_FIELDS,
                hints);
}

// The check window a window names, 0 for none.
static xcb_window_t CheckWindow(const mwinX11Platform* platform, xcb_window_t window)
{
    const mwinX11Api* api = &platform->api;
    xcb_get_property_reply_t* reply = mwinX11CheckProperty(
        api, api->getPropertyReply(platform->connection,
                                   api->getProperty(platform->connection, 0, window,
                                                    platform->atoms[mwin_atomNetSupportingWmCheck],
                                                    XCB_ATOM_WINDOW, 0, 1),
                                   nullptr));
    xcb_window_t check = 0;
    if (reply != nullptr && mwinX11PropertyBytes(reply) == sizeof(check))
    {
        memcpy(&check, api->getPropertyValue(reply), sizeof(check));
    }
    mwinReleaseSystemMemory(reply);
    return check;
}

void mwinX11FindManager(mwinX11Platform* platform)
{
    xcb_window_t check = CheckWindow(platform, platform->screen->root);
    platform->windowManager = check != 0 && CheckWindow(platform, check) == check;
}

MWIN_NODISCARD static bool IsPopup(const mwinX11Platform* platform, uint32_t slot)
{
    return platform->context->windows[slot].def.kind != mwin_windowNormal;
}

// Whether a window manager is at work on the window, taking it or letting
// go of it: what is asked meanwhile may be lost.
MWIN_NODISCARD static bool IsBetween(const mwinX11Window* window)
{
    return window->managed && (window->withdrawn || window->unsettled);
}

// Whether what is asked now is heard, or waits.
MWIN_NODISCARD static bool IsHeard(const mwinX11Window* window, mwinX11Ask ask)
{
    switch (ask)
    {
    case mwin_x11AskHide:
        // The window manager would map the window after all, as it comes to
        // the request to map it.
        return !window->managed || !window->unsettled;
    case mwin_x11AskShow:
        // The window manager would take away the state written now with the
        // one it lets go of.
        return !window->managed;
    case mwin_x11AskPlace:
    case mwin_x11AskSize:
        // The X server places a window that no window manager holds.
        return !IsBetween(window);
    case mwin_x11AskAbove:
    case mwin_x11AskMode:
        return !window->withdrawn && !window->unsettled;
    case mwin_x11AskFocus:
        // Minimized after it, the window would come back.
        return !window->withdrawn && !window->unsettled && window->askedMode < 0 &&
               window->modeRequest < 0;
    case mwin_x11AskCount:
        break;
    }
    return false;
}

static void Wait(mwinX11Window* window, mwinX11Ask ask)
{
    window->waits |= 1u << ask;
}

// Forgets what waits.
static void Drop(mwinX11Window* window, mwinX11Ask ask)
{
    window->waits &= ~(1u << ask);
}

MWIN_NODISCARD static bool Waits(const mwinX11Window* window, mwinX11Ask ask)
{
    return (window->waits & (1u << ask)) != 0;
}

static void Place(const mwinX11Platform* platform, const mwinX11Window* window)
{
    platform->api.configureWindow(platform->connection, window->window,
                                  XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, window->askedPlace);
}

// Chooses the place that puts a window onto a monitor, by its slot, for the
// window manager to make it fullscreen there: one fullscreen on another
// monitor leaves that state first, as a window manager keeps a fullscreen
// window where it is. False when it is there.
MWIN_NODISCARD static bool ChoosePlaceOn(const mwinX11Platform* platform, mwinX11Window* window,
                                         int32_t monitor)
{
    const mwinContext* context = platform->context;
    if (monitor < 0 || window->monitor == monitor ||
        context->monitors[monitor].status != mwin_slotLive)
    {
        return false;
    }
    if (!window->withdrawn &&
        context->windows[window->slot].state.mode == mwin_modeBorderlessFullscreen)
    {
        ChangeState(platform, window->window, stateRemove,
                    platform->atoms[mwin_atomNetWmStateFullscreen], 0);
    }
    // Centered, so that the window manager finds it on that monitor.
    mwinPixelRect area = context->monitors[monitor].info.bounds;
    int64_t x = (int64_t)area.x + ((int64_t)area.width - (int64_t)window->width) / 2;
    int64_t y = (int64_t)area.y + ((int64_t)area.height - (int64_t)window->height) / 2;
    window->askedPlace[0] = (uint32_t)(int32_t)(x > area.x ? x : area.x);
    window->askedPlace[1] = (uint32_t)(int32_t)(y > area.y ? y : area.y);
    return true;
}

// Reports the window's mode, when it changed.
static void KeepMode(mwinX11Platform* platform, const mwinX11Window* window, mwinWindowMode mode)
{
    if (platform->context->windows[window->slot].state.mode != mode)
    {
        PostMode(platform, window->slot, mode);
    }
}

// Sends the window manager a request for a mode.
static void SendMode(const mwinX11Platform* platform, mwinX11Window* window, mwinWindowMode mode)
{
    const xcb_atom_t* atoms = platform->atoms;
    if (mode == mwin_modeMinimized)
    {
        // ICCCM's IconicState.
        const uint32_t data[5] = {stateIconic, 0, 0, 0, 0};
        mwinX11SendToRoot(platform, window->window, atoms[mwin_atomWmChangeState], data);
        return;
    }
    bool fullscreen = mode == mwin_modeBorderlessFullscreen;
    bool maximized = mode == mwin_modeMaximized;
    if (fullscreen && ChoosePlaceOn(platform, window, window->modeMonitor))
    {
        Place(platform, window);
    }
    ChangeState(platform, window->window, fullscreen ? stateAdd : stateRemove,
                atoms[mwin_atomNetWmStateFullscreen], 0);
    ChangeState(platform, window->window, maximized ? stateAdd : stateRemove,
                atoms[mwin_atomNetWmStateMaximizedVert], atoms[mwin_atomNetWmStateMaximizedHorz]);
}

// Asks the window manager for a mode; _NET_WM_STATE answers.
static void Ask(const mwinX11Platform* platform, mwinX11Window* window, mwinWindowMode mode)
{
    window->askedMode = (int32_t)mode;
    window->modeDeadlineNs = 0;
    window->leaving = false;
    SendMode(platform, window, mode);
}

// Waits for a minimized window that was asked to come back in a mode: the
// window manager takes it anew.
static void AwaitBack(mwinX11Window* window, mwinWindowMode mode)
{
    window->unsettled = true;
    window->held = false;
    window->hiddenMode = mode;
    window->waitDeadlineNs = 0;
}

// Brings a minimized window back to show in a mode, ICCCM's way from
// IconicState; the mode request waits for that.
static void Raise(const mwinX11Platform* platform, mwinX11Window* window, mwinWindowMode mode)
{
    AwaitBack(window, mode);
    Wait(window, mwin_x11AskMode);
    platform->api.mapWindow(platform->connection, window->window);
}

// Whether the window manager may have yet to read a request to minimize the
// window that was answered already.
MWIN_NODISCARD static bool IsMinimizeSent(const mwinX11Window* window)
{
    return mwinMonotonicNow() < window->minimizesUntilNs;
}

// Whether a window that is not said to be minimized may be about to: it is
// unmapped, for that or as it is on another desktop, which some window
// managers unmap it for; or one was asked to minimize it before.
MWIN_NODISCARD static bool MayBeMinimizing(const mwinX11Platform* platform,
                                           const mwinX11Window* window)
{
    const mwinWindowState* state = &platform->context->windows[window->slot].state;
    return state->mode != mwin_modeMinimized && (!state->visible || IsMinimizeSent(window));
}

// Asks for a mode the window has as far as is known: the user may have given
// it another since, and the window manager says nothing to one it has.
static void AskAnew(const mwinX11Platform* platform, mwinX11Window* window, mwinWindowMode mode)
{
    SendMode(platform, window, mode);
    if (mode == mwin_modeMinimized)
    {
        window->minimizesUntilNs = mwinMonotonicNow() + DEADLINE_NS;
        return;
    }
    // Nothing to one that is mapped, and one minimized since comes back.
    platform->api.mapWindow(platform->connection, window->window);
}

// Goes on with the mode asked for last, once the window manager showed the
// one it was asked for or is late with it: done, denied, or asked for now.
static void AskNext(mwinX11Platform* platform, mwinX11Window* window, bool late)
{
    const mwinWindow* core = &platform->context->windows[window->slot];
    mwinWindowMode mode = core->state.mode;
    int32_t asked = window->askedMode;
    // Minimized is so once WM_STATE says it too: before, a window manager is
    // still at it, and would minimize the window whatever it is asked.
    bool shown = (int32_t)mode == asked && (mode != mwin_modeMinimized || window->iconic);
    bool halfway = MayBeMinimizing(platform, window);
    if (window->leaving && mode == mwin_modeMinimized && window->iconic)
    {
        // It was to be minimized before it was asked for: it is to come back.
        asked = -1;
        window->minimizesUntilNs = 0;
    }
    else if (asked >= 0 && !late && (!shown || (window->leaving && halfway)))
    {
        return;
    }
    window->askedMode = -1;
    window->leaving = false;
    if (window->modeRequest < 0)
    {
        return;
    }
    uint32_t request = (uint32_t)window->modeRequest;
    mwinWindowMode wanted = core->requests[request].value.mode.kind;
    bool there = (int32_t)wanted == asked || window->modeMonitor < 0 ||
                 window->modeMonitor == window->monitor;
    bool done = mode == wanted && there;
    bool over = done || (late && (int32_t)wanted == asked);
    if (!over && window->iconic && mode == mwin_modeMinimized)
    {
        Raise(platform, window, wanted);
        return;
    }
    if (!over)
    {
        Ask(platform, window, wanted);
        window->leaving = wanted != mwin_modeMinimized && IsMinimizeSent(window);
        return;
    }
    if (done && (int32_t)wanted != asked)
    {
        if (halfway && !late)
        {
            Ask(platform, window, wanted);
            window->leaving = true;
            return;
        }
        AskAnew(platform, window, wanted);
    }
    window->modeRequest = -1;
    mwinComplete(platform->context, window->slot, request,
                 done ? mwin_outcomeDone : mwin_outcomeDenied);
}

// Whether the window is shown or hidden as asked: a shown one is mapped, or
// kept minimized, and no wait is left.
MWIN_NODISCARD static bool IsAsAsked(const mwinX11Platform* platform, const mwinX11Window* window,
                                     bool visible)
{
    bool mapped = platform->context->windows[window->slot].state.visible;
    if (window->mapping || window->unmapping || window->unsettled)
    {
        return false;
    }
    return visible ? !window->withdrawn && (mapped || window->iconic)
                   : window->withdrawn && !mapped && !Waits(window, mwin_x11AskHide);
}

// Answers the request to show or hide the window once it is so, or denies it
// when the window manager is late with it.
static void AnswerVisible(const mwinX11Platform* platform, mwinX11Window* window, bool late)
{
    if (window->window == 0 || window->visibleRequest < 0)
    {
        return;
    }
    uint32_t request = (uint32_t)window->visibleRequest;
    const mwinWindow* core = &platform->context->windows[window->slot];
    bool done = IsAsAsked(platform, window, core->requests[request].value.visible);
    if (done || late)
    {
        window->visibleRequest = -1;
        mwinComplete(platform->context, window->slot, request,
                     done ? mwin_outcomeDone : mwin_outcomeDenied);
    }
}

int mwinX11RequestVisible(mwinX11Platform* platform, mwinX11Window* window, uint32_t index)
{
    const mwinWindow* core = &platform->context->windows[window->slot];
    bool done = IsAsAsked(platform, window, core->requests[index].value.visible);
    window->visibleRequest = done ? -1 : (int32_t)index;
    window->visibleDeadlineNs = 0;
    return done ? mwin_outcomeDone : -1;
}

// Whether the window is as large as its monitor and has not been so for long:
// it may have a mode nobody has heard of yet, and that is not its own size.
MWIN_NODISCARD static bool FillsMonitor(const mwinX11Platform* platform,
                                        const mwinX11Window* window)
{
    const mwinContext* context = platform->context;
    bool own = window->width == window->ownWidth && window->height == window->ownHeight;
    if (own || window->monitor < 0 || context->monitors[window->monitor].status != mwin_slotLive)
    {
        return false;
    }
    mwinPixelRect bounds = context->monitors[window->monitor].info.bounds;
    return window->width >= (uint32_t)bounds.width && window->height >= (uint32_t)bounds.height &&
           mwinMonotonicNow() - window->seenNs < DEADLINE_NS;
}

void mwinX11KeepOwn(const mwinX11Platform* platform, mwinX11Window* window)
{
    uint64_t now = mwinMonotonicNow();
    bool sameSize = window->width == window->seenWidth && window->height == window->seenHeight;
    bool samePlace = window->x == window->seenX && window->y == window->seenY;
    window->seenNs = sameSize && samePlace ? window->seenNs : now;
    mwinWindowMode mode = platform->context->windows[window->slot].state.mode;
    bool settled = !window->withdrawn && !window->unsettled && window->askedMode < 0;
    if (settled && mode == mwin_modeWindowed && !FillsMonitor(platform, window))
    {
        if (sameSize && !Waits(window, mwin_x11AskSize) && now >= window->sizeUntilNs)
        {
            window->ownWidth = window->width;
            window->ownHeight = window->height;
        }
        if (samePlace && !Waits(window, mwin_x11AskPlace) && now >= window->placeUntilNs)
        {
            window->ownPlace[0] = (uint32_t)window->x;
            window->ownPlace[1] = (uint32_t)window->y;
            window->ownPlaced = true;
        }
    }
    window->seenX = window->x;
    window->seenY = window->y;
    window->seenWidth = window->width;
    window->seenHeight = window->height;
}

bool mwinX11FindPlace(const mwinX11Platform* platform, const mwinX11Window* window,
                      int32_t place[2])
{
    const mwinX11Api* api = &platform->api;
    xcb_translate_coordinates_reply_t* reply = api->translateCoordinatesReply(
        platform->connection,
        api->translateCoordinates(platform->connection, window->window, platform->screen->root, 0,
                                  0),
        nullptr);
    if (reply == nullptr)
    {
        return false;
    }
    place[0] = reply->dst_x;
    place[1] = reply->dst_y;
    mwinReleaseSystemMemory(reply);
    return true;
}

// Notes how a hidden window is as the window manager lets go of it: by a mode
// the user gave it that nobody heard of, or at its frame's corner, where
// metacity leaves one.
static void NoteLeft(const mwinX11Platform* platform, mwinX11Window* window)
{
    window->left = mwinX11FindPlace(platform, window, window->leftPlace);
    window->leftSize[0] = window->width;
    window->leftSize[1] = window->height;
    window->heldStill = false;
}

// Whether a hidden window is to have its own place again as it shows. Not one
// that another program moved, which is neither where the window manager let
// go of it nor where it was asked to be last.
MWIN_NODISCARD static bool TakesOwnPlace(const mwinX11Platform* platform,
                                         const mwinX11Window* window)
{
    int32_t now[2];
    if (!window->ownPlaced || IsPopup(platform, window->slot) ||
        !mwinX11FindPlace(platform, window, now))
    {
        return false;
    }
    bool left = window->left && now[0] == window->leftPlace[0] && now[1] == window->leftPlace[1];
    bool asked =
        now[0] == (int32_t)window->askedPlace[0] && now[1] == (int32_t)window->askedPlace[1];
    if (window->hiddenMode == mwin_modeWindowed || window->hiddenMode == mwin_modeMinimized)
    {
        // Fullscreen may be for the monitor it was placed on since.
        return left || asked || window->heldStill;
    }
    // One that is to fill a monitor fills the one it is on: where it was
    // placed for that, or where it was hidden in such a mode.
    return left && !window->hiddenInMode;
}

// Whether a hidden window is to have its own size again as it shows, by the
// same rule.
MWIN_NODISCARD static bool TakesOwnSize(const mwinX11Platform* platform,
                                        const mwinX11Window* window)
{
    bool left = window->left && window->width == window->leftSize[0] &&
                window->height == window->leftSize[1];
    return !IsPopup(platform, window->slot) && (left || window->heldStill);
}

static void Map(mwinX11Platform* platform, mwinX11Window* window)
{
    if (!IsPopup(platform, window->slot))
    {
        mwinX11SetStates(platform, window);
        window->managed = platform->windowManager;
    }
    if (TakesOwnPlace(platform, window))
    {
        platform->api.configureWindow(platform->connection, window->window,
                                      XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, window->ownPlace);
    }
    if (TakesOwnSize(platform, window))
    {
        // One as large as the screen is maximized by some window managers.
        const uint32_t size[2] = {window->ownWidth, window->ownHeight};
        platform->api.configureWindow(platform->connection, window->window,
                                      XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
    }
    window->withdrawn = false;
    window->unsettled = true;
    window->held = false;
    window->iconic = false;
    window->mapping = true;
    window->waitDeadlineNs = 0;
    window->visibleDeadlineNs = 0;
    platform->api.mapWindow(platform->connection, window->window);
}

static void Unmap(mwinX11Platform* platform, mwinX11Window* window)
{
    window->unsettled = false;
    window->unmapping = window->mapping || platform->context->windows[window->slot].state.visible;
    window->visibleDeadlineNs = 0;
    window->waitDeadlineNs = 0;
    platform->api.unmapWindow(platform->connection, window->window);
    if (IsPopup(platform, window->slot))
    {
        return;
    }
    // A minimized window is unmapped already, so ICCCM has the program tell
    // the window manager itself.
    union
    {
        xcb_unmap_notify_event_t unmap;
        char bytes[32];
    } event = {0};
    event.unmap.response_type = XCB_UNMAP_NOTIFY;
    event.unmap.event = platform->screen->root;
    event.unmap.window = window->window;
    platform->api.sendEvent(
        platform->connection, 0, platform->screen->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT, event.bytes);
}

// The mode _NET_WM_STATE gives a window, or beneath minimized the one it is
// to come back in.
static mwinWindowMode ReadMode(const mwinX11Platform* platform, const mwinX11Window* window,
                               bool beneath)
{
    const mwinX11Api* api = &platform->api;
    const xcb_atom_t* atoms = platform->atoms;
    xcb_get_property_reply_t* reply = mwinX11CheckProperty(
        api,
        api->getPropertyReply(platform->connection,
                              api->getProperty(platform->connection, 0, window->window,
                                               atoms[mwin_atomNetWmState], XCB_ATOM_ATOM, 0, 64),
                              nullptr));
    if (reply == nullptr)
    {
        return mwin_modeWindowed;
    }
    const xcb_atom_t* states = api->getPropertyValue(reply);
    size_t count = mwinX11PropertyBytes(reply) / sizeof(xcb_atom_t);
    bool fullscreen = false;
    bool hidden = false;
    int maximized = 0;
    for (size_t i = 0; i < count; i++)
    {
        fullscreen |= states[i] == atoms[mwin_atomNetWmStateFullscreen];
        hidden |= states[i] == atoms[mwin_atomNetWmStateHidden];
        maximized += states[i] == atoms[mwin_atomNetWmStateMaximizedVert] ||
                     states[i] == atoms[mwin_atomNetWmStateMaximizedHorz];
    }
    mwinReleaseSystemMemory(reply);
    return hidden && !beneath
               ? mwin_modeMinimized
               : (fullscreen ? mwin_modeBorderlessFullscreen
                             : (maximized == 2 ? mwin_modeMaximized : mwin_modeWindowed));
}

// Focus through the window manager, or directly without one or for a popup,
// which the window manager does not see.
static void Focus(const mwinX11Platform* platform, mwinX11Window* window)
{
    if (platform->windowManager && !IsPopup(platform, window->slot))
    {
        if (platform->context->windows[window->slot].state.mode == mwin_modeMinimized)
        {
            // EWMH has it brought back.
            AwaitBack(window, ReadMode(platform, window, true));
        }
        const uint32_t data[5] = {1, XCB_CURRENT_TIME, 0, 0, 0};
        mwinX11SendToRoot(platform, window->window, platform->atoms[mwin_atomNetActiveWindow],
                          data);
        return;
    }
    platform->api.setInputFocus(platform->connection, XCB_INPUT_FOCUS_POINTER_ROOT, window->window,
                                XCB_CURRENT_TIME);
}

static void Send(mwinX11Platform* platform, mwinX11Window* window, mwinX11Ask ask)
{
    switch (ask)
    {
    case mwin_x11AskHide:
        Unmap(platform, window);
        break;
    case mwin_x11AskPlace:
        Place(platform, window);
        window->placeUntilNs = mwinMonotonicNow() + DEADLINE_NS;
        break;
    case mwin_x11AskSize:
        platform->api.configureWindow(platform->connection, window->window,
                                      XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                                      window->askedSize);
        window->sizeUntilNs = mwinMonotonicNow() + DEADLINE_NS;
        break;
    case mwin_x11AskShow:
        Map(platform, window);
        break;
    case mwin_x11AskAbove:
        ChangeState(platform, window->window, window->above ? stateAdd : stateRemove,
                    platform->atoms[mwin_atomNetWmStateAbove], 0);
        break;
    case mwin_x11AskMode:
        AskNext(platform, window, false);
        break;
    case mwin_x11AskFocus:
        Focus(platform, window);
        break;
    case mwin_x11AskCount:
        break;
    }
}

// Sends what is asked now, or has it wait until it is heard.
static void SendOrWait(mwinX11Platform* platform, mwinX11Window* window, mwinX11Ask ask)
{
    if (!IsHeard(window, ask))
    {
        Wait(window, ask);
        return;
    }
    Send(platform, window, ask);
}

void mwinX11PlaceWindow(mwinX11Platform* platform, mwinX11Window* window, int32_t x, int32_t y)
{
    window->askedPlace[0] = window->ownPlace[0] = (uint32_t)x;
    window->askedPlace[1] = window->ownPlace[1] = (uint32_t)y;
    window->ownPlaced = true;
    SendOrWait(platform, window, mwin_x11AskPlace);
}

void mwinX11SizeWindow(mwinX11Platform* platform, mwinX11Window* window, uint32_t width,
                       uint32_t height)
{
    window->askedSize[0] = width;
    window->askedSize[1] = height;
    SendOrWait(platform, window, mwin_x11AskSize);
}

void mwinX11KeepAbove(mwinX11Platform* platform, mwinX11Window* window, bool above)
{
    window->above = above;
    SendOrWait(platform, window, mwin_x11AskAbove);
}

void mwinX11FocusWindow(mwinX11Platform* platform, mwinX11Window* window)
{
    // One asked for before this one, still waiting, would take it back.
    for (uint32_t i = 0; i < platform->context->limits.windows; i++)
    {
        Drop(&platform->windows[i], mwin_x11AskFocus);
    }
    SendOrWait(platform, window, mwin_x11AskFocus);
}

int mwinX11RequestMode(mwinX11Platform* platform, mwinX11Window* window, uint32_t index,
                       mwinWindowMode mode, int32_t monitor)
{
    if (!platform->windowManager)
    {
        return mwin_outcomeUnsupported;
    }
    if (mode == mwin_modeMinimized)
    {
        // Nor has a minimized one, which it would bring back.
        Drop(window, mwin_x11AskFocus);
    }
    if (window->withdrawn)
    {
        // The window manager answers for no hidden window: it shows in the
        // mode the program gave it.
        window->hiddenMode = mode;
        if (ChoosePlaceOn(platform, window, monitor))
        {
            SendOrWait(platform, window, mwin_x11AskPlace);
        }
        KeepMode(platform, window, mode);
        return mwin_outcomeDone;
    }
    window->modeRequest = (int32_t)index;
    window->modeMonitor = monitor;
    if (window->askedMode < 0)
    {
        // Else asked for once the window manager answered the one before.
        SendOrWait(platform, window, mwin_x11AskMode);
    }
    return -1;
}

void mwinX11Show(mwinX11Platform* platform, mwinX11Window* window)
{
    if (window->withdrawn)
    {
        SendOrWait(platform, window, mwin_x11AskShow);
    }
}

void mwinX11Hide(mwinX11Platform* platform, mwinX11Window* window)
{
    const mwinWindow* core = &platform->context->windows[window->slot];
    // A hidden window has no keyboard to come back with.
    Drop(window, mwin_x11AskShow);
    Drop(window, mwin_x11AskFocus);
    if (window->withdrawn)
    {
        return;
    }
    if (!window->unsettled)
    {
        window->hiddenMode =
            window->askedMode >= 0 ? (mwinWindowMode)window->askedMode : core->state.mode;
    }
    // A mode in flight may size it still.
    window->hiddenInMode =
        window->unsettled || window->askedMode >= 0 || core->state.mode != mwin_modeWindowed;
    window->withdrawn = true;
    window->heldStill = window->managed;
    if (!window->managed)
    {
        NoteLeft(platform, window);
    }
    window->askedMode = -1;
    window->leaving = false;
    int32_t request = window->modeRequest;
    if (request >= 0)
    {
        window->modeRequest = -1;
        window->hiddenMode = core->requests[request].value.mode.kind;
        if (ChoosePlaceOn(platform, window, window->modeMonitor))
        {
            SendOrWait(platform, window, mwin_x11AskPlace);
        }
    }
    KeepMode(platform, window, window->hiddenMode);
    if (request >= 0)
    {
        mwinComplete(platform->context, window->slot, (uint32_t)request, mwin_outcomeDone);
    }
    SendOrWait(platform, window, mwin_x11AskHide);
}

void mwinX11OnState(mwinX11Platform* platform, uint32_t slot)
{
    mwinX11Window* window = &platform->windows[slot];
    if (window->withdrawn || window->unsettled)
    {
        // The program's own writing, or a window manager at work on it as it
        // takes the window or lets go.
        return;
    }
    KeepMode(platform, window, ReadMode(platform, window, false));
    if (window->askedMode >= 0)
    {
        // One not asked for yet waits its turn, after a place and a size.
        AskNext(platform, window, false);
    }
}

// Ends a wait, the one way there is: the window manager took the window, let
// go of it, or is late with either, or there is none. What waited goes out
// at the end of the pump.
static void EndWait(mwinX11Platform* platform, mwinX11Window* window, bool late)
{
    if (!window->withdrawn)
    {
        // WM_STATE may say minimized before _NET_WM_STATE does.
        mwinWindowMode kept = platform->context->windows[window->slot].state.mode;
        bool minimized = window->iconic &&
                         (window->hiddenMode == mwin_modeMinimized || kept == mwin_modeMinimized);
        KeepMode(platform, window,
                 minimized ? mwin_modeMinimized : ReadMode(platform, window, false));
        // One that was not brought back in time was not given the mode it was
        // to come back in.
        bool denied = late && window->iconic && window->hiddenMode != mwin_modeMinimized;
        window->askedMode = denied ? (int32_t)window->hiddenMode : -1;
        window->modeDeadlineNs = denied ? window->waitDeadlineNs : 0;
    }
    else if (!Waits(window, mwin_x11AskHide))
    {
        window->managed = false;
    }
    window->unsettled = false;
    window->mapping = false;
    AnswerVisible(platform, window, false);
}

void mwinX11SendWaiting(mwinX11Platform* platform)
{
    for (uint32_t slot = 0; slot < platform->context->limits.windows; slot++)
    {
        mwinX11Window* window = &platform->windows[slot];
        for (int i = 0; i < mwin_x11AskCount; i++)
        {
            // What is sent may begin the next wait, for those after it.
            mwinX11Ask ask = (mwinX11Ask)i;
            if (Waits(window, ask) && IsHeard(window, ask))
            {
                Drop(window, ask);
                Send(platform, window, ask);
            }
        }
        AnswerVisible(platform, window, false);
    }
}

// Goes on once the window manager has the window and has mapped it, or keeps
// it minimized: mapping is the last it does as it takes one, and what it is
// asked before may be lost.
static void Take(mwinX11Platform* platform, mwinX11Window* window)
{
    bool mapped = platform->context->windows[window->slot].state.visible;
    // Of one that is to come back, WM_STATE may say minimized once more before
    // it does.
    bool kept = window->iconic && window->hiddenMode == mwin_modeMinimized;
    if (window->unsettled && (window->held || !window->managed) && (mapped || kept))
    {
        EndWait(platform, window, false);
    }
}

void mwinX11OnMapped(mwinX11Platform* platform, uint32_t slot, bool mapped)
{
    mwinX11Window* window = &platform->windows[slot];
    window->mapping = window->mapping && !mapped;
    window->unmapping = window->unmapping && mapped;
    if (mapped)
    {
        Take(platform, window);
    }
    AnswerVisible(platform, window, false);
}

void mwinX11OnManaged(mwinX11Platform* platform, uint32_t slot)
{
    mwinX11Window* window = &platform->windows[slot];
    const mwinX11Api* api = &platform->api;
    xcb_atom_t atom = platform->atoms[mwin_atomWmState];
    xcb_get_property_reply_t* reply = mwinX11CheckProperty(
        api,
        api->getPropertyReply(
            platform->connection,
            api->getProperty(platform->connection, 0, window->window, atom, atom, 0, 2), nullptr));
    uint32_t state = stateWithdrawn;
    if (reply != nullptr && mwinX11PropertyBytes(reply) >= sizeof(state))
    {
        memcpy(&state, api->getPropertyValue(reply), sizeof(state));
    }
    mwinReleaseSystemMemory(reply);
    window->iconic = state == stateIconic;
    if (state == stateWithdrawn)
    {
        if (window->withdrawn && !Waits(window, mwin_x11AskHide))
        {
            // Late or not.
            NoteLeft(platform, window);
        }
        if (window->withdrawn && window->managed && !window->unsettled)
        {
            EndWait(platform, window, false);
        }
        return;
    }
    window->managed = true;
    window->held = true;
    Take(platform, window);
    if (!window->unsettled && !window->withdrawn && window->askedMode >= 0)
    {
        AskNext(platform, window, false);
    }
}

void mwinX11OnUnframed(mwinX11Platform* platform, uint32_t slot)
{
    mwinX11Window* window = &platform->windows[slot];
    if (window->withdrawn && !window->heldStill)
    {
        // Mutter does it once WM_STATE is gone. What a window that shows
        // already was given comes after it: the window manager carries that
        // out, in order.
        NoteLeft(platform, window);
    }
}

void mwinX11StartDeadlines(mwinX11Platform* platform, uint64_t now)
{
    for (uint32_t i = 0; i < platform->context->limits.windows; i++)
    {
        mwinX11Window* window = &platform->windows[i];
        window->waitDeadlineNs =
            window->waitDeadlineNs == 0 ? now + DEADLINE_NS : window->waitDeadlineNs;
        window->visibleDeadlineNs =
            window->visibleDeadlineNs == 0 ? now + DEADLINE_NS : window->visibleDeadlineNs;
        window->modeDeadlineNs =
            window->modeDeadlineNs == 0 ? now + DEADLINE_NS : window->modeDeadlineNs;
    }
}

// Whether a deadline that was started is over.
MWIN_NODISCARD static bool IsLate(uint64_t deadlineNs, uint64_t now)
{
    return deadlineNs != 0 && now >= deadlineNs;
}

void mwinX11CheckDeadlines(mwinX11Platform* platform, uint64_t now)
{
    for (uint32_t i = 0; i < platform->context->limits.windows; i++)
    {
        mwinX11Window* window = &platform->windows[i];
        if (window->window == 0)
        {
            continue;
        }
        if (IsBetween(window) && IsLate(window->waitDeadlineNs, now))
        {
            // It may have quit, and no later window is to wait for it.
            mwinX11FindManager(platform);
            EndWait(platform, window, true);
        }
        bool waits = Waits(window, mwin_x11AskShow) || Waits(window, mwin_x11AskHide);
        if (!waits && IsLate(window->visibleDeadlineNs, now))
        {
            AnswerVisible(platform, window, true);
        }
        if (window->askedMode >= 0 && IsLate(window->modeDeadlineNs, now))
        {
            AskNext(platform, window, true);
        }
    }
}
