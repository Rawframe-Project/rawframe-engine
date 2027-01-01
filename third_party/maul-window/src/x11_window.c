// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// X11 windows.

#include "x11_window.h"

#include "allocator.h"
#include "x11_chrome.h"
#include "x11_clipboard.h"
#include "x11_cursor.h"
#include "x11_drop.h"
#include "x11_icon.h"
#include "x11_input.h"
#include "x11_mode.h"
#include "x11_output.h"
#include "x11_reply.h"

#include <math.h>
#include <string.h>

// WM_NORMAL_HINTS: its flags and the places of its fields.
enum
{
    hintUserPosition = 1 << 0,
    hintMinimumSize = 1 << 4,
    hintMaximumSize = 1 << 5,
    hintAspect = 1 << 7,
    HINT_FIELDS = 18,
};

static mwinX11Platform* PlatformOf(const mwinContext* context)
{
    return (mwinX11Platform*)context->backendData;
}

static uint32_t ToPixels(const mwinX11Platform* platform, float logical)
{
    long pixels = lroundf(logical * platform->scale);
    return pixels > 0 ? (uint32_t)pixels : 1u;
}

static void Post(mwinX11Platform* platform, uint32_t slot, mwinEvent event)
{
    event.timeNs = mwinMonotonicNow();
    mwinPost(platform->context, slot, &event);
}

static void PostType(mwinX11Platform* platform, uint32_t slot, mwinEventKind type)
{
    Post(platform, slot, (mwinEvent){.kind = type});
}

static void PostSize(mwinX11Platform* platform, const mwinX11Window* window)
{
    float scale = platform->scale;
    mwinEvent event = {.kind = mwin_eventResized};
    event.data.size = (mwinSize){(float)window->width / scale, (float)window->height / scale};
    Post(platform, window->slot, event);
    event.kind = mwin_eventPixelSizeChanged;
    event.data.pixelSize = (mwinPixelSize){window->width, window->height};
    Post(platform, window->slot, event);
}

// Reports the monitor under the window's center when it changed.
static void PostMonitor(mwinX11Platform* platform, mwinX11Window* window)
{
    int32_t monitor = mwinX11MonitorAt(platform, window->x + (int32_t)window->width / 2,
                                       window->y + (int32_t)window->height / 2);
    if (monitor < 0 || monitor == window->monitor)
    {
        return;
    }
    window->monitor = monitor;
    mwinEvent event = {.kind = mwin_eventDisplayChanged};
    event.data.monitor = mwinMonitorIdOf(platform->context, (uint32_t)monitor);
    Post(platform, window->slot, event);
}

static void SetProperty(const mwinX11Platform* platform, xcb_window_t window, xcb_atom_t property,
                        xcb_atom_t type, uint8_t format, uint32_t count, const void* data)
{
    platform->api.changeProperty(platform->connection, XCB_PROP_MODE_REPLACE, window, property,
                                 type, format, count, data);
}

static void SetTitle(const mwinX11Platform* platform, xcb_window_t window, const char* title,
                     size_t length)
{
    xcb_atom_t utf8 = platform->atoms[mwin_atomUtf8String];
    SetProperty(platform, window, platform->atoms[mwin_atomNetWmName], utf8, 8, (uint32_t)length,
                title);
    SetProperty(platform, window, XCB_ATOM_WM_NAME, utf8, 8, (uint32_t)length, title);
}

// Writes the size bounds and aspect ratio a window manager keeps to; a
// window that does not resize is bounded to its size.
static void SetNormalHints(const mwinX11Platform* platform, const mwinX11Window* window,
                           mwinWindowStyle style)
{
    uint32_t hints[HINT_FIELDS] = {0};
    bool fixed = (style & mwin_styleResizable) == 0 && !window->unbounded;
    uint32_t minimumWidth = fixed ? window->fixedWidth : window->minimumWidth;
    uint32_t minimumHeight = fixed ? window->fixedHeight : window->minimumHeight;
    uint32_t maximumWidth = fixed ? window->fixedWidth : window->maximumWidth;
    uint32_t maximumHeight = fixed ? window->fixedHeight : window->maximumHeight;
    if (window->placed)
    {
        // The window's own place holds; the fields for it are obsolete.
        hints[0] |= hintUserPosition;
    }
    if (window->unbounded)
    {
        minimumWidth = minimumHeight = maximumWidth = maximumHeight = 0;
    }
    if (minimumWidth > 0 || minimumHeight > 0)
    {
        hints[0] |= hintMinimumSize;
        hints[5] = minimumWidth;
        hints[6] = minimumHeight;
    }
    if (maximumWidth > 0 || maximumHeight > 0)
    {
        hints[0] |= hintMaximumSize;
        hints[7] = maximumWidth > 0 ? maximumWidth : INT16_MAX;
        hints[8] = maximumHeight > 0 ? maximumHeight : INT16_MAX;
    }
    if (window->aspectWidth > 0 && !window->unbounded)
    {
        hints[0] |= hintAspect;
        hints[11] = hints[13] = window->aspectWidth;
        hints[12] = hints[14] = window->aspectHeight;
    }
    SetProperty(platform, window->window, XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32,
                HINT_FIELDS, hints);
}

// Asks the window manager for decorations or none.
// The window manager decorates a decorated window, and none of custom
// chrome, whose frame the program draws.
MWIN_NODISCARD static bool IsDecorated(mwinWindowStyle style)
{
    return (style & mwin_styleDecorated) != 0 && (style & mwin_styleCustomChrome) == 0;
}

static void SetDecorated(const mwinX11Platform* platform, xcb_window_t window, bool decorated)
{
    // flags (decorations), functions, decorations, input mode, status.
    uint32_t hints[5] = {1u << 1, 0, decorated ? 1u : 0u, 0, 0};
    xcb_atom_t atom = platform->atoms[mwin_atomMotifWmHints];
    SetProperty(platform, window, atom, atom, 32, 5, hints);
}

MWIN_NODISCARD static bool IsPopup(const mwinX11Platform* platform, uint32_t slot)
{
    return platform->context->windows[slot].def.kind != mwin_windowNormal;
}

// The window's owner, or nullptr: live while the window is.
static const mwinX11Window* OwnerOf(const mwinX11Platform* platform, uint32_t slot)
{
    mwinWindowId owner = platform->context->windows[slot].def.owner;
    return owner.index1 != 0 ? &platform->windows[owner.index1 - 1] : nullptr;
}

// An owned window is transient for its owner's, a dialog of it or a
// popup of its kind.
static void SetOwnership(const mwinX11Platform* platform, const mwinWindow* core,
                         const mwinX11Window* window)
{
    const mwinX11Window* owner = OwnerOf(platform, window->slot);
    if (owner == nullptr)
    {
        return;
    }
    SetProperty(platform, window->window, XCB_ATOM_WM_TRANSIENT_FOR, XCB_ATOM_WINDOW, 32, 1,
                &owner->window);
    static const int types[] = {mwin_atomNetWmWindowTypeDialog, mwin_atomNetWmWindowTypePopupMenu,
                                mwin_atomNetWmWindowTypeTooltip};
    xcb_atom_t type = platform->atoms[types[core->def.kind]];
    SetProperty(platform, window->window, platform->atoms[mwin_atomNetWmWindowType], XCB_ATOM_ATOM,
                32, 1, &type);
}

// Sets what a window manager reads before it maps a window.
static void SetInitialProperties(const mwinX11Platform* platform, const mwinWindow* core,
                                 const mwinX11Window* window)
{
    xcb_atom_t protocols[2] = {platform->atoms[mwin_atomWmDeleteWindow],
                               platform->atoms[mwin_atomNetWmPing]};
    SetProperty(platform, window->window, platform->atoms[mwin_atomWmProtocols], XCB_ATOM_ATOM, 32,
                2, protocols);
    // Drags come by XDND 5 (x11_drop.c).
    uint32_t xdnd = 5;
    SetProperty(platform, window->window, platform->atoms[mwin_atomXdndAware], XCB_ATOM_ATOM, 32, 1,
                &xdnd);
    SetTitle(platform, window->window, core->title, core->titleLength);
    SetOwnership(platform, core, window);
    SetNormalHints(platform, window, core->def.style);
    if (!IsDecorated(core->def.style))
    {
        SetDecorated(platform, window->window, false);
    }
    mwinX11SetStates(platform, window);
}

// The pixel of a background, or black, which the X server paints where the
// window holds no picture. It is the default colormap's nearest, and black
// where that has no room left.
static uint32_t Background(const mwinX11Platform* platform, uint32_t color)
{
    if (color == 0)
    {
        return platform->screen->black_pixel;
    }
    const mwinX11Api* api = &platform->api;
    // Eight bits as sixteen: 0xFF is 0xFFFF.
    xcb_alloc_color_reply_t* reply = api->allocColorReply(
        platform->connection,
        api->allocColor(platform->connection, platform->screen->default_colormap,
                        (uint16_t)((color >> 24) * 257u),
                        (uint16_t)(((color >> 16) & 0xFFu) * 257u),
                        (uint16_t)(((color >> 8) & 0xFFu) * 257u)),
        nullptr);
    const uint32_t pixel = reply != nullptr ? reply->pixel : platform->screen->black_pixel;
    mwinReleaseSystemMemory(reply);
    return pixel;
}

// What a new window is, as it is made: the X server made it at once.
static void Establish(mwinX11Platform* platform, mwinX11Window* window)
{
    mwinContext* context = platform->context;
    PostType(platform, window->slot, mwin_eventWindowCreated);
    PostMonitor(platform, window);
    mwinEvent scale = {.kind = mwin_eventScaleChanged};
    scale.data.scale = (mwinScaleChange){platform->scale, context->windows[window->slot].def.size};
    Post(platform, window->slot, scale);
    PostSize(platform, window);
    // The window manager tells of another mode when it applies one, and
    // has no say while the window is hidden.
    mwinEvent mode = {.kind = mwin_eventModeChanged};
    mode.data.mode =
        context->windows[window->slot].def.visible ? mwin_modeWindowed : window->hiddenMode;
    Post(platform, window->slot, mode);
    if (IsPopup(platform, window->slot))
    {
        // A popup is where it was put against its owner.
        mwinEvent moved = {.kind = mwin_eventMoved};
        moved.data.position = context->windows[window->slot].def.position;
        Post(platform, window->slot, moved);
    }
}

// Places a popup against its owner's corner, in pixels, without the
// window manager: it is override-redirect.
static void PlacePopup(mwinX11Platform* platform, mwinX11Window* window, mwinPosition position)
{
    const mwinX11Window* owner = OwnerOf(platform, window->slot);
    window->offsetX = (int32_t)lroundf(position.x * platform->scale);
    window->offsetY = (int32_t)lroundf(position.y * platform->scale);
    window->x = owner->x + window->offsetX;
    window->y = owner->y + window->offsetY;
}

void mwinX11CreateWindow(mwinContext* context, uint32_t slot)
{
    mwinX11Platform* platform = PlatformOf(context);
    const mwinX11Api* api = &platform->api;
    const mwinWindow* core = &context->windows[slot];
    mwinX11Window* window = &platform->windows[slot];
    *window = (mwinX11Window){.platform = platform,
                              .slot = slot,
                              .monitor = -1,
                              .modeRequest = -1,
                              .visibleRequest = -1,
                              .askedMode = -1};
    window->width = ToPixels(platform, core->def.size.width);
    window->height = ToPixels(platform, core->def.size.height);
    window->fixedWidth = window->width;
    window->fixedHeight = window->height;
    window->ownWidth = window->width;
    window->ownHeight = window->height;
    window->withdrawn = true;
    window->hiddenMode = core->def.mode;
    window->above = (core->def.style & mwin_styleAlwaysOnTop) != 0;
    window->unbounded = core->def.mode == mwin_modeBorderlessFullscreen;
    window->window = api->generateId(platform->connection);
    bool popup = IsPopup(platform, slot);
    if (popup)
    {
        PlacePopup(platform, window, core->def.position);
    }
    // A new size keeps the picture and shows the background where it adds:
    // the X server would otherwise drop all of the content.
    const uint32_t values[] = {
        Background(platform, core->def.background), 0, XCB_GRAVITY_NORTH_WEST, popup,
        XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE |
            XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE |
            XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
            XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_ENTER_WINDOW |
            XCB_EVENT_MASK_LEAVE_WINDOW | XCB_EVENT_MASK_VISIBILITY_CHANGE};
    xcb_generic_error_t* error = api->requestCheck(
        platform->connection,
        api->createWindowChecked(platform->connection, XCB_COPY_FROM_PARENT, window->window,
                                 platform->screen->root, (int16_t)window->x, (int16_t)window->y,
                                 (uint16_t)window->width, (uint16_t)window->height, 0,
                                 XCB_WINDOW_CLASS_INPUT_OUTPUT, platform->screen->root_visual,
                                 XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_BIT_GRAVITY |
                                     XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK,
                                 values));
    int32_t request =
        mwinFindActiveRequest(core, context->limits.requestsPerWindow, mwin_requestCreate);
    if (error != nullptr)
    {
        mwinReleaseSystemMemory(error);
        window->window = 0;
        mwinComplete(context, slot, (uint32_t)request, mwin_outcomeFailed);
        return;
    }
    SetInitialProperties(platform, core, window);
    mwinX11SelectPointer(platform, window->window);
    Establish(platform, window);
    mwinComplete(context, slot, (uint32_t)request, mwin_outcomeDone);
    if (core->def.visible)
    {
        mwinX11Show(platform, window);
    }
}

void mwinX11DestroyWindow(mwinContext* context, uint32_t slot)
{
    mwinX11Platform* platform = PlatformOf(context);
    mwinX11Window* window = &platform->windows[slot];
    mwinX11CursorFocus(platform, slot, false);
    mwinX11ForgetPointer(platform, slot);
    mwinX11ForgetDrag(platform, slot);
    if (window->window != 0)
    {
        platform->api.destroyWindow(platform->connection, window->window);
    }
    *window =
        (mwinX11Window){.monitor = -1, .modeRequest = -1, .visibleRequest = -1, .askedMode = -1};
    mwinX11FollowRawMotion(platform);
    if (platform->keyboard.focus == (int32_t)slot)
    {
        platform->keyboard.focus = -1;
        mwinX11FollowIme(platform);
    }
}

static void SetOpacity(const mwinX11Platform* platform, const mwinX11Window* window, float opacity)
{
    xcb_atom_t atom = platform->atoms[mwin_atomNetWmWindowOpacity];
    if (opacity >= 1.0f)
    {
        platform->api.deleteProperty(platform->connection, window->window, atom);
        return;
    }
    uint32_t value = (uint32_t)((double)opacity * 4294967295.0);
    SetProperty(platform, window->window, atom, XCB_ATOM_CARDINAL, 32, 1, &value);
}

static void SetStyle(mwinX11Platform* platform, mwinX11Window* window, mwinWindowStyle style)
{
    SetDecorated(platform, window->window, IsDecorated(style));
    const mwinWindowState* state = &platform->context->windows[window->slot].state;
    if ((state->style & mwin_styleResizable) != 0 && state->mode == mwin_modeWindowed)
    {
        // One that stops resizing keeps the size it has.
        window->fixedWidth = window->width;
        window->fixedHeight = window->height;
    }
    SetNormalHints(platform, window, style);
    mwinX11KeepAbove(platform, window, (style & mwin_styleAlwaysOnTop) != 0);
}

// Tells the window manager that the window has a place of its own, the
// first time it has one.
static void SetPlaced(const mwinX11Platform* platform, mwinX11Window* window, bool placed)
{
    if (placed && !window->placed)
    {
        window->placed = true;
        SetNormalHints(platform, window, platform->context->windows[window->slot].state.style);
    }
}

// Carries out the requests that change the window's geometry.
static int CarryOutGeometry(mwinX11Platform* platform, mwinX11Window* window,
                            const mwinRequest* request)
{
    if (request->kind == mwin_requestSize)
    {
        const uint32_t size[2] = {ToPixels(platform, request->value.size.width),
                                  ToPixels(platform, request->value.size.height)};
        window->fixedWidth = window->ownWidth = size[0];
        window->fixedHeight = window->ownHeight = size[1];
        // The bounds of a window that does not resize are its size.
        SetNormalHints(platform, window, platform->context->windows[window->slot].state.style);
        mwinX11SizeWindow(platform, window, size[0], size[1]);
        return mwin_outcomeDone;
    }
    if (request->kind == mwin_requestPosition && IsPopup(platform, window->slot))
    {
        PlacePopup(platform, window, request->value.position);
        mwinX11PlaceWindow(platform, window, window->x, window->y);
        // Its own configure event then finds it where it was put.
        mwinEvent moved = {.kind = mwin_eventMoved};
        moved.data.position = request->value.position;
        Post(platform, window->slot, moved);
        return mwin_outcomeDone;
    }
    if (request->kind == mwin_requestPosition)
    {
        mwinX11PlaceWindow(platform, window,
                           (int32_t)lroundf(request->value.position.x * platform->scale),
                           (int32_t)lroundf(request->value.position.y * platform->scale));
        SetPlaced(platform, window, true);
        return mwin_outcomeDone;
    }
    if (request->kind == mwin_requestSizeLimits)
    {
        mwinSize minimum = request->value.limits.minimum;
        mwinSize maximum = request->value.limits.maximum;
        window->minimumWidth = minimum.width > 0.0f ? ToPixels(platform, minimum.width) : 0;
        window->minimumHeight = minimum.height > 0.0f ? ToPixels(platform, minimum.height) : 0;
        window->maximumWidth = maximum.width > 0.0f ? ToPixels(platform, maximum.width) : 0;
        window->maximumHeight = maximum.height > 0.0f ? ToPixels(platform, maximum.height) : 0;
    }
    else
    {
        window->aspectWidth = request->value.aspect.width;
        window->aspectHeight = request->value.aspect.height;
    }
    SetNormalHints(platform, window, platform->context->windows[window->slot].state.style);
    return mwin_outcomeDone;
}

// Carries out the requests that change how the window looks.
static int CarryOutLook(mwinX11Platform* platform, mwinX11Window* window,
                        const mwinRequest* request)
{
    if (request->kind == mwin_requestStyle)
    {
        SetStyle(platform, window, request->value.code);
    }
    else if (request->kind == mwin_requestOpacity)
    {
        SetOpacity(platform, window, request->value.opacity);
    }
    else
    {
        // Painted where the X server next fills: what shows now may be the
        // program's picture.
        const uint32_t pixel = Background(platform, request->value.background);
        platform->api.changeWindowAttributes(platform->connection, window->window,
                                             XCB_CW_BACK_PIXEL, &pixel);
    }
    return mwin_outcomeDone;
}

// Lifts the window's size bounds, or sets them again: a window manager keeps
// a fullscreen window to them too, or refuses to make it fullscreen.
static void LiftBounds(const mwinX11Platform* platform, mwinX11Window* window, bool lift)
{
    if (window->unbounded != lift)
    {
        window->unbounded = lift;
        SetNormalHints(platform, window, platform->context->windows[window->slot].state.style);
    }
}

// Keeps the size of a window that is windowed: a window manager may size one
// before it says that it is not any more, so a size counts that stays.
static void KeepOwnSize(mwinX11Window* window, mwinWindowMode mode)
{
    bool settled = !window->withdrawn && !window->unsettled && window->askedMode < 0;
    if (settled && mode == mwin_modeWindowed && window->width == window->seenWidth &&
        window->height == window->seenHeight)
    {
        window->ownWidth = window->width;
        window->ownHeight = window->height;
    }
    window->seenWidth = window->width;
    window->seenHeight = window->height;
}

void mwinX11KeepBounds(mwinX11Platform* platform)
{
    for (uint32_t i = 0; i < platform->context->limits.windows; i++)
    {
        mwinX11Window* window = &platform->windows[i];
        const mwinWindow* core = &platform->context->windows[i];
        if (window->window == 0)
        {
            continue;
        }
        bool asked =
            window->askedMode == (int32_t)mwin_modeBorderlessFullscreen ||
            (window->modeRequest >= 0 &&
             core->requests[window->modeRequest].value.mode.kind == mwin_modeBorderlessFullscreen);
        bool waits = (window->withdrawn || window->unsettled) &&
                     window->hiddenMode == mwin_modeBorderlessFullscreen;
        LiftBounds(platform, window,
                   asked || waits || core->state.mode == mwin_modeBorderlessFullscreen);
        KeepOwnSize(window, core->state.mode);
    }
}

// Carries out a mode request, which places the window when it is for another
// monitor.
static int SetMode(mwinX11Platform* platform, mwinX11Window* window, uint32_t index)
{
    const mwinRequest* request = &platform->context->windows[window->slot].requests[index];
    int32_t monitor = mwinFullscreenMonitor(platform->context, request);
    SetPlaced(platform, window, monitor >= 0 && monitor != window->monitor);
    if (request->value.mode.kind == mwin_modeBorderlessFullscreen)
    {
        LiftBounds(platform, window, true);
    }
    return mwinX11RequestMode(platform, window, index, request->value.mode.kind, monitor);
}

// Shows or hides the window, which shows again where it was hidden.
static void SetVisible(mwinX11Platform* platform, mwinX11Window* window, bool visible)
{
    if (visible)
    {
        mwinX11Show(platform, window);
        return;
    }
    const mwinWindowState* state = &platform->context->windows[window->slot].state;
    // A mode in flight may have moved it already; minimizing moves nothing.
    bool moves = window->askedMode >= 0 && window->askedMode != (int32_t)mwin_modeMinimized;
    mwinWindowMode mode = moves ? (mwinWindowMode)window->askedMode : state->mode;
    bool full = mode == mwin_modeMaximized || mode == mwin_modeBorderlessFullscreen;
    if (state->visible && full && window->placed)
    {
        // The screen's corner is no place of its own.
        window->placed = false;
        SetNormalHints(platform, window, state->style);
    }
    SetPlaced(platform, window, state->visible && !full && state->mode == mwin_modeWindowed);
    mwinX11Hide(platform, window);
}

// Carries out a request: its outcome, or -1 for one the window manager
// answers later.
static int CarryOut(mwinX11Platform* platform, mwinX11Window* window, mwinWindow* core,
                    uint32_t index)
{
    const mwinRequest* request = &core->requests[index];
    switch (request->kind)
    {
    case mwin_requestTitle:
        SetTitle(platform, window->window, core->pendingTitle, core->pendingTitleLength);
        memmove(core->title, core->pendingTitle, core->pendingTitleLength);
        core->titleLength = core->pendingTitleLength;
        return mwin_outcomeDone;
    case mwin_requestSize:
    case mwin_requestPosition:
    case mwin_requestSizeLimits:
    case mwin_requestAspectRatio:
        return CarryOutGeometry(platform, window, request);
    case mwin_requestMode:
        return SetMode(platform, window, index);
    case mwin_requestVisible:
        SetVisible(platform, window, request->value.visible);
        return mwinX11RequestVisible(platform, window, index);
    case mwin_requestFocus:
        if (core->def.kind == mwin_windowTooltip)
        {
            return mwin_outcomeDenied;
        }
        mwinX11FocusWindow(platform, window);
        return mwin_outcomeDone;
    case mwin_requestStyle:
    case mwin_requestOpacity:
    case mwin_requestBackground:
        return CarryOutLook(platform, window, request);
    case mwin_requestCursorMode:
        return mwinX11SetCursorMode(platform, window->slot, request->value.code);
    case mwin_requestCursorShape:
        return mwinX11SetCursorShape(platform, window->slot, request->value.code);
    case mwin_requestCursorImage:
        return mwinX11SetCursorImage(platform, window->slot, request->value.cursor);
    case mwin_requestTextInput:
        // Keys type text whether asked or not; an input method takes
        // them while it is asked.
        window->textInput = request->value.textInput;
        mwinX11FollowIme(platform);
        return mwin_outcomeDone;
    case mwin_requestTextInputCaret:
        window->caret = request->value.caret;
        mwinX11FollowIme(platform);
        return mwin_outcomeDone;
    case mwin_requestClipboardWrite:
    case mwin_requestClipboardWriteData:
    case mwin_requestPrimaryWrite:
        return mwinX11WriteSelection(platform, request->kind);
    case mwin_requestClipboardRead:
    case mwin_requestClipboardReadData:
    case mwin_requestPrimaryRead:
        return mwinX11ReadSelection(platform, request);
    case mwin_requestOpenUrl:
        return mwinLinuxOpenUrl(&platform->services, window->slot, index);
    case mwin_requestRevealFile:
        return mwinLinuxRevealFile(&platform->services, window->slot, index);
    case mwin_requestKeepAwake:
        // The pump keeps the display awake from the windows' state.
        return mwinLinuxCanKeepAwake(&platform->services);
    case mwin_requestIcon:
        return mwinX11SetIcon(platform, window->window, request);
    case mwin_requestHitRegions:
        // Presses read them (x11_chrome.c).
        return mwin_outcomeDone;
    case mwin_requestFileDialog:
    {
        char parent[24];
        (void)snprintf(parent, sizeof(parent), "x11:%x", window->window);
        return mwinDialogsOpen(&platform->services.dialogs, window->slot, index, parent);
    }
    default:
        return mwin_outcomeUnsupported;
    }
}

void mwinX11Submit(mwinContext* context, uint32_t slot, uint32_t request)
{
    mwinX11Platform* platform = PlatformOf(context);
    int outcome = CarryOut(platform, &platform->windows[slot], &context->windows[slot], request);
    if (outcome >= 0)
    {
        mwinComplete(context, slot, request, (mwinOutcome)outcome);
    }
}

// The window's place on the desktop: a synthetic event from the window
// manager has it, and the X server is asked otherwise.
static void Locate(const mwinX11Platform* platform, mwinX11Window* window,
                   const xcb_configure_notify_event_t* event)
{
    const mwinX11Api* api = &platform->api;
    if ((event->response_type & 0x80) != 0)
    {
        window->x = event->x;
        window->y = event->y;
        return;
    }
    xcb_translate_coordinates_reply_t* reply = api->translateCoordinatesReply(
        platform->connection,
        api->translateCoordinates(platform->connection, window->window, platform->screen->root, 0,
                                  0),
        nullptr);
    if (reply != nullptr)
    {
        window->x = reply->dst_x;
        window->y = reply->dst_y;
        mwinReleaseSystemMemory(reply);
    }
}

// The popups of a window that moved keep their places against it.
static void MovePopups(mwinX11Platform* platform, const mwinX11Window* window)
{
    const mwinContext* context = platform->context;
    mwinWindowId id = mwinWindowIdOf(context, window->slot);
    for (uint32_t slot = 0; slot < context->limits.windows; slot++)
    {
        mwinX11Window* popup = &platform->windows[slot];
        mwinWindowId owner = context->windows[slot].def.owner;
        if (popup->window != 0 && IsPopup(platform, slot) && owner.index1 == id.index1 &&
            owner.generation == id.generation)
        {
            mwinX11PlaceWindow(platform, popup, window->x + popup->offsetX,
                               window->y + popup->offsetY);
        }
    }
}

// A popup's place against its owner, reported when it changed.
static void PostOffset(mwinX11Platform* platform, mwinX11Window* window)
{
    const mwinX11Window* owner = OwnerOf(platform, window->slot);
    int32_t x = window->x - owner->x;
    int32_t y = window->y - owner->y;
    if (x == window->offsetX && y == window->offsetY)
    {
        return;
    }
    window->offsetX = x;
    window->offsetY = y;
    mwinEvent moved = {.kind = mwin_eventMoved};
    moved.data.position = (mwinPosition){(float)x / platform->scale, (float)y / platform->scale};
    Post(platform, window->slot, moved);
}

static void OnConfigure(mwinX11Platform* platform, const xcb_configure_notify_event_t* event)
{
    int32_t slot = mwinX11SlotOf(platform, event->window);
    if (slot < 0)
    {
        return;
    }
    mwinX11Window* window = &platform->windows[slot];
    int32_t x = window->x;
    int32_t y = window->y;
    Locate(platform, window, event);
    if (event->width != window->width || event->height != window->height)
    {
        window->width = event->width;
        window->height = event->height;
        PostSize(platform, window);
    }
    if ((window->x != x || window->y != y) && IsPopup(platform, window->slot))
    {
        PostOffset(platform, window);
    }
    else if (window->x != x || window->y != y)
    {
        MovePopups(platform, window);
        mwinEvent moved = {.kind = mwin_eventMoved};
        moved.data.position =
            (mwinPosition){(float)window->x / platform->scale, (float)window->y / platform->scale};
        Post(platform, window->slot, moved);
    }
    PostMonitor(platform, window);
}

static void OnClientMessage(mwinX11Platform* platform, const xcb_client_message_event_t* event)
{
    int32_t slot = mwinX11SlotOf(platform, event->window);
    if (slot < 0 || event->type != platform->atoms[mwin_atomWmProtocols])
    {
        return;
    }
    xcb_atom_t protocol = event->data.data32[0];
    if (protocol == platform->atoms[mwin_atomWmDeleteWindow])
    {
        PostType(platform, (uint32_t)slot, mwin_eventCloseRequested);
    }
    else if (protocol == platform->atoms[mwin_atomNetWmPing])
    {
        // The answer goes back to the root window.
        xcb_client_message_event_t pong = *event;
        pong.response_type = XCB_CLIENT_MESSAGE;
        pong.window = platform->screen->root;
        platform->api.sendEvent(platform->connection, 0, platform->screen->root,
                                XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
                                    XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
                                (const char*)&pong);
    }
}

// Focus that moves inside the window or with a grab is not the window's.
static void OnFocus(mwinX11Platform* platform, const xcb_focus_in_event_t* event, bool gained)
{
    int32_t slot = mwinX11SlotOf(platform, event->event);
    if (slot < 0 || event->mode == XCB_NOTIFY_MODE_GRAB || event->mode == XCB_NOTIFY_MODE_UNGRAB ||
        event->detail == XCB_NOTIFY_DETAIL_POINTER)
    {
        return;
    }
    if (!gained)
    {
        mwinX11ForgetKeys(platform);
    }
    platform->keyboard.focus = gained                             ? slot
                               : platform->keyboard.focus == slot ? -1
                                                                  : platform->keyboard.focus;
    mwinX11FollowIme(platform);
    PostType(platform, (uint32_t)slot, gained ? mwin_eventFocusGained : mwin_eventFocusLost);
    mwinX11CursorFocus(platform, (uint32_t)slot, gained);
    if (!gained && platform->context->windows[slot].def.kind == mwin_windowMenu)
    {
        // A menu is dismissed when the keyboard goes elsewhere.
        PostType(platform, (uint32_t)slot, mwin_eventCloseRequested);
    }
}

// A menu takes the keyboard once it is mapped; the window manager does
// not give it.
static void OnMap(mwinX11Platform* platform, uint32_t slot, bool shown)
{
    PostType(platform, slot, shown ? mwin_eventShown : mwin_eventHidden);
    mwinX11OnMapped(platform, slot, shown);
    if (shown && platform->context->windows[slot].def.kind == mwin_windowMenu)
    {
        platform->api.setInputFocus(platform->connection, XCB_INPUT_FOCUS_PARENT,
                                    platform->windows[slot].window, XCB_CURRENT_TIME);
    }
}

// Reports the window covered by others or seen again, as the X server
// computes it: wholly covered is occluded, any part in sight revealed. A
// compositing window manager draws windows off screen, and the X server
// then reports none of them covered.
static void OnVisibility(mwinX11Platform* platform, const xcb_visibility_notify_event_t* event)
{
    int32_t slot = mwinX11SlotOf(platform, event->window);
    if (slot < 0)
    {
        return;
    }
    mwinX11Window* window = &platform->windows[slot];
    bool obscured = event->state == XCB_VISIBILITY_FULLY_OBSCURED;
    if (obscured != window->obscured)
    {
        window->obscured = obscured;
        PostType(platform, (uint32_t)slot, obscured ? mwin_eventOccluded : mwin_eventRevealed);
    }
}

bool mwinX11HandleWindowEvent(mwinX11Platform* platform, const xcb_generic_event_t* event)
{
    switch (event->response_type & 0x7F)
    {
    case XCB_CONFIGURE_NOTIFY:
        OnConfigure(platform, (const xcb_configure_notify_event_t*)event);
        return true;
    case XCB_MAP_NOTIFY:
    case XCB_UNMAP_NOTIFY:
    {
        const xcb_map_notify_event_t* map = (const xcb_map_notify_event_t*)event;
        int32_t slot = mwinX11SlotOf(platform, map->window);
        if (slot >= 0)
        {
            OnMap(platform, (uint32_t)slot, (event->response_type & 0x7F) == XCB_MAP_NOTIFY);
        }
        return true;
    }
    case XCB_VISIBILITY_NOTIFY:
        OnVisibility(platform, (const xcb_visibility_notify_event_t*)event);
        return true;
    case XCB_FOCUS_IN:
    case XCB_FOCUS_OUT:
        OnFocus(platform, (const xcb_focus_in_event_t*)event,
                (event->response_type & 0x7F) == XCB_FOCUS_IN);
        return true;
    case XCB_CLIENT_MESSAGE:
        OnClientMessage(platform, (const xcb_client_message_event_t*)event);
        return true;
    case XCB_PROPERTY_NOTIFY:
    {
        const xcb_property_notify_event_t* property = (const xcb_property_notify_event_t*)event;
        int32_t slot = mwinX11SlotOf(platform, property->window);
        if (slot >= 0 && property->atom == platform->atoms[mwin_atomNetWmState])
        {
            mwinX11OnState(platform, (uint32_t)slot);
        }
        if (slot >= 0 && property->atom == platform->atoms[mwin_atomWmState])
        {
            mwinX11OnManaged(platform, (uint32_t)slot);
        }
        return true;
    }
    default:
        return false;
    }
}
