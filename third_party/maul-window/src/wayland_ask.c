// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What is asked of a compositor, and when it had read it.

#include "wayland_ask.h"

struct wl_callback* mwinWaylandAwaitRead(mwinWaylandWindow* window,
                                         const struct wl_callback_listener* listener)
{
    const mwinWaylandApi* api = &window->platform->api;
    struct wl_callback* read =
        mwinWlRequest(api, window->platform->display, WL_DISPLAY_SYNC, &wl_callback_interface, 0);
    mwinWlListen(api, read, listener, window);
    return read;
}

void mwinWaylandForgetMinimize(mwinWaylandWindow* window)
{
    if (window->minimizeRead != nullptr)
    {
        window->platform->api.proxyDestroy((struct wl_proxy*)window->minimizeRead);
        window->minimizeRead = nullptr;
    }
}

static void OnMinimizeRead(void* data, struct wl_callback* callback, uint32_t serial)
{
    (void)callback;
    (void)serial;
    mwinWaylandForgetMinimize(data);
}

static const struct wl_callback_listener s_minimizeReadListener = {OnMinimizeRead};

void mwinWaylandMinimize(mwinWaylandWindow* window)
{
    mwinContext* context = window->platform->context;
    (void)mwinWlRequest(&window->platform->api, window->toplevel, XDG_TOPLEVEL_SET_MINIMIZED,
                        nullptr, 0);
    mwinWaylandForgetMinimize(window);
    window->minimizeRead = mwinWaylandAwaitRead(window, &s_minimizeReadListener);
    window->minimized = true;
    if (context->windows[window->slot].state.mode != mwin_modeMinimized)
    {
        mwinEvent event = {0};
        event.kind = mwin_eventModeChanged;
        event.timeNs = mwinMonotonicNow();
        event.data.mode = mwin_modeMinimized;
        mwinPost(context, window->slot, &event);
    }
}
