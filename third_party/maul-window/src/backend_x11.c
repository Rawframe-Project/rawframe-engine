// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The X11 backend: the connection, the atoms, the scale and the pump. A
// context opens XCB for itself and connects to the display DISPLAY
// names. The scale comes from Xft.dpi in the root window's resources, as
// desktops set it; RandR 1.5 lists the monitors and tells of their
// changes. The pump never waits: it sends what the program asked for and
// handles every event that has arrived.

#include "allocator.h"
#include "backend.h"
#include "core.h"
#include "key_reach.h"
#include "x11.h"
#include "x11_api.h"
#include "x11_clipboard.h"
#include "x11_cursor.h"
#include "x11_drop.h"
#include "x11_input.h"
#include "x11_output.h"
#include "x11_reply.h"
#include "x11_resources.h"
#include "x11_window.h"

#include <string.h>

static const char* const s_atomNames[MWIN_X11_ATOMS] = {
    "WM_PROTOCOLS",
    "WM_DELETE_WINDOW",
    "WM_STATE",
    "WM_CHANGE_STATE",
    "_NET_WM_PING",
    "_NET_WM_NAME",
    "_NET_WM_PID",
    "UTF8_STRING",
    "_NET_WM_STATE",
    "_NET_WM_STATE_FULLSCREEN",
    "_NET_WM_STATE_MAXIMIZED_VERT",
    "_NET_WM_STATE_MAXIMIZED_HORZ",
    "_NET_WM_STATE_ABOVE",
    "_NET_WM_STATE_HIDDEN",
    "_NET_WM_WINDOW_OPACITY",
    "_NET_WM_ICON",
    "_NET_ACTIVE_WINDOW",
    "_NET_SUPPORTING_WM_CHECK",
    "_MOTIF_WM_HINTS",
    "CLIPBOARD",
    "TARGETS",
    "TIMESTAMP",
    "INCR",
    "text/plain;charset=utf-8",
    "_MAUL_SELECTION",
    "_MAUL_SELECTION_0",
    "_MAUL_SELECTION_1",
    "_MAUL_SELECTION_2",
    "_MAUL_SELECTION_3",
    "XdndAware",
    "XdndEnter",
    "XdndPosition",
    "XdndStatus",
    "XdndLeave",
    "XdndDrop",
    "XdndFinished",
    "XdndSelection",
    "XdndTypeList",
    "XdndActionCopy",
    "text/uri-list",
    "_NET_WM_WINDOW_TYPE",
    "_NET_WM_WINDOW_TYPE_DIALOG",
    "_NET_WM_WINDOW_TYPE_POPUP_MENU",
    "_NET_WM_WINDOW_TYPE_TOOLTIP",
    "_NET_WM_MOVERESIZE",
    "EDID",
    "vrr_capable",
    "Abs Pressure",
    "Abs Tilt X",
    "Abs Tilt Y",
    "Abs MT Pressure",
    "STYLUS",
    "ERASER",
    "TABLET",
};

static mwinX11Platform* PlatformOf(const mwinContext* context)
{
    return (mwinX11Platform*)context->backendData;
}

// Where the platform block's parts lie, laid out with checked
// arithmetic: the platform, its windows and its outputs, and the room
// of the services' languages, of the input method's text and of the
// text a key types.
typedef struct PlatformParts
{
    mwinLayout layout;
    size_t windows;
    size_t outputs;
    size_t languages;
    size_t ime;
    size_t keyText;
} PlatformParts;

static PlatformParts PartsOf(const mwinLimits* limits)
{
    PlatformParts parts = {0};
    mwinLayout* layout = &parts.layout;
    (void)mwinLayoutAdd(layout, 1, sizeof(mwinX11Platform), alignof(mwinX11Platform));
    parts.windows =
        mwinLayoutAdd(layout, limits->windows, sizeof(mwinX11Window), alignof(mwinX11Window));
    parts.outputs =
        mwinLayoutAdd(layout, limits->monitors, sizeof(mwinX11Output), alignof(mwinX11Output));
    parts.languages = mwinLayoutAdd(layout, MWIN_LINUX_LANGUAGE_PARTS, limits->localeBytes, 1);
    parts.ime = mwinLayoutAdd(layout, MWIN_LINUX_IME_PARTS, limits->textBytesPerWindow, 1);
    parts.keyText = mwinLayoutAdd(layout, (size_t)limits->textBytesPerWindow + 1, 1, 1);
    return parts;
}

static size_t PlatformBytes(const mwinContext* context)
{
    return PartsOf(&context->limits).layout.size;
}

// Interns every atom, the requests sent together before any reply.
MWIN_NODISCARD static bool InternAtoms(mwinX11Platform* platform)
{
    const mwinX11Api* api = &platform->api;
    xcb_intern_atom_cookie_t cookies[MWIN_X11_ATOMS];
    for (int i = 0; i < MWIN_X11_ATOMS; i++)
    {
        cookies[i] = api->internAtom(platform->connection, 0, (uint16_t)strlen(s_atomNames[i]),
                                     s_atomNames[i]);
    }
    bool interned = true;
    for (int i = 0; i < MWIN_X11_ATOMS; i++)
    {
        xcb_intern_atom_reply_t* reply =
            api->internAtomReply(platform->connection, cookies[i], nullptr);
        interned = interned && reply != nullptr;
        platform->atoms[i] = reply != nullptr ? reply->atom : XCB_ATOM_NONE;
        mwinReleaseSystemMemory(reply);
    }
    return interned;
}

// A property of a window, or NULL; the caller releases it.
static xcb_get_property_reply_t* WindowProperty(const mwinX11Platform* platform,
                                                xcb_window_t window, xcb_atom_t property,
                                                xcb_atom_t type, uint32_t longs)
{
    const mwinX11Api* api = &platform->api;
    return mwinX11CheckProperty(
        api,
        api->getPropertyReply(
            platform->connection,
            api->getProperty(platform->connection, 0, window, property, type, 0, longs), nullptr));
}

// The scale desktops set through Xft.dpi, 1 where it is not set.
static float ReadScale(const mwinX11Platform* platform)
{
    xcb_get_property_reply_t* reply = WindowProperty(
        platform, platform->screen->root, XCB_ATOM_RESOURCE_MANAGER, XCB_ATOM_STRING, 16384);
    float scale = 1.0f;
    if (reply != nullptr)
    {
        scale = mwinX11ScaleOfResources(platform->api.getPropertyValue(reply),
                                        mwinX11PropertyBytes(reply));
        mwinReleaseSystemMemory(reply);
    }
    return scale;
}

// The check window a window names, 0 for none.
static xcb_window_t CheckWindow(const mwinX11Platform* platform, xcb_window_t window)
{
    xcb_get_property_reply_t* reply = WindowProperty(
        platform, window, platform->atoms[mwin_atomNetSupportingWmCheck], XCB_ATOM_WINDOW, 1);
    xcb_window_t check = 0;
    if (reply != nullptr && mwinX11PropertyBytes(reply) == sizeof(check))
    {
        memcpy(&check, platform->api.getPropertyValue(reply), sizeof(check));
    }
    mwinReleaseSystemMemory(reply);
    return check;
}

// Whether an EWMH window manager runs: the root names its check window,
// which names itself. A window manager that quit leaves the root's
// property behind, naming a window gone.
MWIN_NODISCARD static bool HasWindowManager(const mwinX11Platform* platform)
{
    xcb_window_t check = CheckWindow(platform, platform->screen->root);
    return check != 0 && CheckWindow(platform, check) == check;
}

// Asks for RandR 1.5 and its screen change events.
static void StartRandr(mwinX11Platform* platform)
{
    const mwinX11Api* api = &platform->api;
    if (api->randrLibrary == nullptr)
    {
        return;
    }
    const xcb_query_extension_reply_t* extension =
        api->getExtensionData(platform->connection, api->randrId);
    if (extension == nullptr || !extension->present)
    {
        return;
    }
    xcb_randr_query_version_reply_t* version = api->randrQueryVersionReply(
        platform->connection, api->randrQueryVersion(platform->connection, 1, 5), nullptr);
    bool recent = version != nullptr && (version->major_version > 1 || version->minor_version >= 5);
    mwinReleaseSystemMemory(version);
    if (!recent)
    {
        return;
    }
    platform->randrEvent = extension->first_event;
    api->randrSelectInput(platform->connection, platform->screen->root,
                          XCB_RANDR_NOTIFY_MASK_SCREEN_CHANGE | XCB_RANDR_NOTIFY_MASK_CRTC_CHANGE |
                              XCB_RANDR_NOTIFY_MASK_OUTPUT_CHANGE |
                              XCB_RANDR_NOTIFY_MASK_OUTPUT_PROPERTY);
    // A monitor set or deleted (xrandr --setmonitor, a desktop splitting
    // a wide display) changes no output: the server tells it only as the
    // root window's ConfigureNotify.
    uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    api->changeWindowAttributes(platform->connection, platform->screen->root, XCB_CW_EVENT_MASK,
                                &mask);
}

// Connects to the display and learns what the backend needs of it.
static mwinResult Connect(mwinX11Platform* platform)
{
    mwinResult status = mwinLoadX11(&platform->api);
    if (status != mwin_success)
    {
        return status;
    }
    const mwinX11Api* api = &platform->api;
    int screenNumber = 0;
    platform->connection = api->connect(nullptr, &screenNumber);
    if (api->connectionHasError(platform->connection) != 0)
    {
        return mwin_errorPlatform;
    }
    // libxcb gives the setup const, and libxcb-cursor takes the screen
    // without; neither writes it.
    platform->screen =
        (xcb_screen_t*)mwinX11ScreenOf(api, api->getSetup(platform->connection), screenNumber);
    if (platform->screen == nullptr || !InternAtoms(platform))
    {
        return mwin_errorPlatform;
    }
    platform->windowManager = HasWindowManager(platform);
    platform->scale = ReadScale(platform);
    StartRandr(platform);
    mwinX11RefreshMonitors(platform);
    mwinX11StartKeyboard(platform);
    mwinX11StartRawMotion(platform);
    mwinX11StartCursors(platform);
    return mwin_success;
}

static void Stop(mwinContext* context)
{
    mwinX11Platform* platform = PlatformOf(context);
    const mwinX11Api* api = &platform->api;
    if (platform->connection != nullptr)
    {
        for (uint32_t i = 0; i < context->limits.windows; i++)
        {
            if (platform->windows[i].window != 0)
            {
                api->destroyWindow(platform->connection, platform->windows[i].window);
            }
        }
        mwinX11StopCursors(platform);
        mwinX11StopClipboard(platform);
        (void)api->flush(platform->connection);
        // A failed connection is freed the same way.
        api->disconnect(platform->connection);
    }
    mwinX11StopKeyboard(platform);
    mwinImeStop(&platform->ime);
    mwinLinuxServicesStop(&platform->services);
#ifdef MAUL_WINDOW_GAMEPAD
    mwinLinuxPadsStop(&platform->pads);
#endif
    mwinUnloadX11(&platform->api);
    context->backendData = nullptr;
    mwinRelease(&context->allocator, platform, PlatformBytes(context), alignof(max_align_t));
}

static mwinResult Start(mwinContext* context)
{
    PlatformParts parts = PartsOf(&context->limits);
    unsigned char* block =
        parts.layout.overflow
            ? nullptr
            : mwinAllocate(&context->allocator, parts.layout.size, alignof(max_align_t));
    if (block == nullptr)
    {
        return mwin_errorCapacity;
    }
    memset(block, 0, parts.layout.size);
    mwinX11Platform* platform = (mwinX11Platform*)block;
    platform->windows = (mwinX11Window*)(block + parts.windows);
    platform->outputs = (mwinX11Output*)(block + parts.outputs);
    for (uint32_t i = 0; i < context->limits.monitors; i++)
    {
        platform->outputs[i].monitor = -1;
    }
    platform->context = context;
    platform->scale = 1.0f;
    platform->pointer.focus = -1;
    platform->keyboard.focus = -1;
    platform->keyText = (char*)(block + parts.keyText);
    platform->drag.slot = -1;
    mwinLinuxServicesStart(&platform->services, context, (char*)(block + parts.languages));
    mwinImeStart(&platform->ime, context, &platform->services.bus, (char*)(block + parts.ime));
    context->backendData = platform;
    mwinResult status = Connect(platform);
#ifdef MAUL_WINDOW_GAMEPAD
    if (status == mwin_success && !mwinLinuxPadsStart(&platform->pads, context))
    {
        status = mwin_errorCapacity;
    }
#endif
    if (status != mwin_success)
    {
        Stop(context);
    }
    return status;
}

static void Dispatch(mwinX11Platform* platform, const xcb_generic_event_t* event)
{
    uint8_t type = event->response_type & 0x7F;
    if (type == XCB_CONFIGURE_NOTIFY &&
        ((const xcb_configure_notify_event_t*)event)->window == platform->screen->root)
    {
        mwinX11RefreshMonitors(platform);
        return;
    }
    // Generic events, every XInput event among them, are the input's alone:
    // a pointer's every motion goes straight to it.
    if (type == XCB_GE_GENERIC)
    {
        (void)mwinX11HandleInputEvent(platform, event);
        return;
    }
    if (mwinX11HandleClipboardEvent(platform, event) || mwinX11HandleDropEvent(platform, event) ||
        mwinX11HandleWindowEvent(platform, event) || mwinX11HandleInputEvent(platform, event))
    {
        return;
    }
    if (platform->randrEvent != 0 &&
        (type == platform->randrEvent + XCB_RANDR_SCREEN_CHANGE_NOTIFY ||
         type == platform->randrEvent + XCB_RANDR_NOTIFY))
    {
        mwinX11RefreshMonitors(platform);
    }
}

// Sends what waits, then handles every event that has arrived.
static void Pump(mwinContext* context)
{
    mwinX11Platform* platform = PlatformOf(context);
    const mwinX11Api* api = &platform->api;
    (void)api->flush(platform->connection);
    // The events' stamps are taken against one reading of the clock, and
    // the deadlines checked against one more, rather than a reading for
    // each event and each check.
    platform->clockNs = 0;
    for (xcb_generic_event_t* event = api->pollForEvent(platform->connection); event != nullptr;
         event = api->pollForEvent(platform->connection))
    {
        Dispatch(platform, event);
        mwinReleaseSystemMemory(event);
    }
    uint64_t now = mwinMonotonicNow();
    mwinX11CheckDeadlines(platform, now);
    mwinX11CheckClipboard(platform, now);
    mwinX11CheckDrop(platform, now);
    mwinLinuxServicesPump(&platform->services, now, mwinWantsAwake(context));
    mwinImePump(&platform->ime, now);
#ifdef MAUL_WINDOW_GAMEPAD
    mwinLinuxPadsPump(&platform->pads);
#endif
    if (api->connectionHasError(platform->connection) != 0)
    {
        platform->failed = true;
        context->stopping = true;
    }
}

static mwinResult Run(mwinContext* context)
{
    mwinResult status = mwinRunLoop(context, Pump);
    return PlatformOf(context)->failed ? mwin_errorPlatform : status;
}

static uint64_t Now(const mwinContext* context)
{
    (void)context;
    return mwinMonotonicNow();
}

static mwinKey MapKeyCode(const mwinContext* context, mwinKeyCode code)
{
    return mwinX11MapKeyCode(PlatformOf(context), code);
}

static mwinResult KeyboardLayout(const mwinContext* context, char* buffer, size_t capacity,
                                 size_t* lengthOut)
{
    return mwinX11KeyboardLayout(PlatformOf(context), buffer, capacity, lengthOut);
}

static void NativeHandles(const mwinContext* context, uint32_t slot, mwinNativeHandles* out)
{
    const mwinX11Platform* platform = PlatformOf(context);
    out->platform = mwin_platformX11;
    out->handles.x11.connection = platform->connection;
    out->handles.x11.window = platform->windows[slot].window;
}

static mwinResult Rumble(mwinContext* context, uint32_t slot, float low, float high,
                         uint32_t durationMs)
{
#ifdef MAUL_WINDOW_GAMEPAD
    return mwinLinuxPadsRumble(&PlatformOf(context)->pads, slot, low, high, durationMs);
#else
    (void)context;
    (void)slot;
    (void)low;
    (void)high;
    (void)durationMs;
    return mwin_errorUnsupported;
#endif
}

const mwinBackendOps mwinX11Backend = {
    Start,
    Stop,
    Run,
    mwinX11CreateWindow,
    mwinX11DestroyWindow,
    mwinX11Submit,
    Now,
    MapKeyCode,
    KeyboardLayout,
    NativeHandles,
    Rumble,
    mwinX11ReleaseCursor,
    nullptr,
#ifdef MAUL_WINDOW_GAMEPAD
    mwinLinuxPadsSetMotion,
#else
    nullptr,
#endif
    mwinLinuxKeyReach,
};
