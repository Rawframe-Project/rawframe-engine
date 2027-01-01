// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Modes of Win32 windows, and showing and hiding them.

#include "win32_mode.h"

#include "core.h"

static const mwinWindow* CoreOf(const mwinWin32Window* window)
{
    return &window->platform->context->windows[window->slot];
}

static void PostMode(const mwinWin32Window* window, mwinWindowMode mode)
{
    mwinEvent event = {.kind = mwin_eventModeChanged, .timeNs = mwinWin32Now()};
    event.data.mode = mode;
    mwinPost(window->platform->context, window->slot, &event);
}

static DWORD CurrentStyle(const mwinWin32Window* window)
{
    return (DWORD)GetWindowLongPtrW(window->hwnd, GWL_STYLE);
}

DWORD mwinWin32StyleOf(mwinWindowStyle style)
{
    DWORD resizable = (style & mwin_styleResizable) != 0 ? WS_THICKFRAME | WS_MAXIMIZEBOX : 0;
    if ((style & mwin_styleCustomChrome) != 0)
    {
        return WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | resizable;
    }
    return (style & mwin_styleDecorated) != 0 ? WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | resizable
                                              : WS_POPUP | resizable;
}

// Shows a window: a tooltip without taking the keyboard.
static void Show(const mwinWin32Window* window, int show)
{
    bool tooltip = CoreOf(window)->def.kind == mwin_windowTooltip;
    ShowWindow(window->hwnd, tooltip ? SW_SHOWNA : show);
    if (IsWindowVisible(window->hwnd) && !CoreOf(window)->state.visible)
    {
        // Windows sends no WM_SHOWWINDOW to a window it shows maximized or
        // minimized.
        mwinEvent event = {.kind = mwin_eventShown, .timeNs = mwinWin32Now()};
        mwinPost(window->platform->context, window->slot, &event);
    }
}

// The bounds of the monitor a window is to cover: the one it covers already,
// which another that changed may have moved from under it, and the nearest
// one when that is gone.
static RECT MonitorBounds(mwinWin32Window* window)
{
    MONITORINFO info = {.cbSize = sizeof(info)};
    if (window->fullscreenMonitor == nullptr || !GetMonitorInfoW(window->fullscreenMonitor, &info))
    {
        window->fullscreenMonitor = MonitorFromWindow(window->hwnd, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(window->fullscreenMonitor, &info);
    }
    return info.rcMonitor;
}

void mwinWin32CoverMonitor(mwinWin32Window* window)
{
    RECT rect = {0};
    if (!window->fullscreen || IsIconic(window->hwnd) || !GetWindowRect(window->hwnd, &rect))
    {
        return;
    }
    RECT bounds = MonitorBounds(window);
    if (!IsRectEmpty(&bounds) && !EqualRect(&rect, &bounds))
    {
        SetWindowPos(window->hwnd, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                     bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    }
}

// A popup covering a monitor, by its slot, or the window's own for -1;
// the windowed placement is kept from the first time. A fullscreen
// window asked for another monitor moves to it.
static void EnterFullscreen(mwinWin32Window* window, int32_t monitor)
{
    if (window->fullscreen && monitor < 0)
    {
        mwinWin32CoverMonitor(window);
        return;
    }
    if (!window->fullscreen)
    {
        window->restore.length = sizeof(window->restore);
        GetWindowPlacement(window->hwnd, &window->restore);
    }
    RECT bounds = {0};
    window->fullscreenMonitor = nullptr;
    if (monitor >= 0)
    {
        mwinPixelRect area = window->platform->context->monitors[monitor].info.bounds;
        bounds = (RECT){area.x, area.y, area.x + (LONG)area.width, area.y + (LONG)area.height};
    }
    else
    {
        bounds = MonitorBounds(window);
    }
    bool entering = !window->fullscreen;
    window->fullscreen = true;
    DWORD visible = CurrentStyle(window) & WS_VISIBLE;
    SetWindowLongPtrW(window->hwnd, GWL_STYLE, (LONG_PTR)(WS_POPUP | visible));
    SetWindowPos(window->hwnd, HWND_TOP, bounds.left, bounds.top, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    if (entering)
    {
        PostMode(window, mwin_modeBorderlessFullscreen);
    }
}

static void LeaveFullscreen(mwinWin32Window* window)
{
    if (!window->fullscreen)
    {
        return;
    }
    window->fullscreen = false;
    DWORD visible = CurrentStyle(window) & WS_VISIBLE;
    if (visible == 0)
    {
        // The placement would show it.
        window->restore.showCmd = SW_HIDE;
    }
    SetWindowLongPtrW(window->hwnd, GWL_STYLE,
                      (LONG_PTR)(mwinWin32StyleOf(CoreOf(window)->state.style) | visible));
    SetWindowPlacement(window->hwnd, &window->restore);
    SetWindowPos(window->hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
    PostMode(window, mwin_modeWindowed);
}

// Brings back windowed a minimized window that was maximized before, which
// SW_RESTORE would make that again. SW_SHOWNORMAL does not, as a hidden one
// shows.
static void ForgetMaximized(const mwinWin32Window* window)
{
    WINDOWPLACEMENT placement = {.length = sizeof(placement)};
    if (IsIconic(window->hwnd) && GetWindowPlacement(window->hwnd, &placement) &&
        (placement.flags & WPF_RESTORETOMAXIMIZED) != 0)
    {
        placement.flags &= ~(UINT)WPF_RESTORETOMAXIMIZED;
        placement.showCmd = SW_RESTORE;
        SetWindowPlacement(window->hwnd, &placement);
    }
}

// Gives a hidden window a mode without showing it, as every way Windows
// has to maximize, minimize or restore a window would: it waits as a normal
// or a fullscreen window, and is maximized or minimized as it shows. One
// hidden while minimized stays so, and is brought back as it shows.
static void SetHiddenMode(mwinWin32Window* window, mwinWindowMode mode, int32_t monitor)
{
    bool iconic = IsIconic(window->hwnd) != 0;
    window->hiddenAsked = false;
    if (mode == mwin_modeMinimized && iconic)
    {
        // It shows as it is, and comes back in the mode it had.
        if (CoreOf(window)->state.mode != mode)
        {
            PostMode(window, mode);
        }
        return;
    }
    if (IsZoomed(window->hwnd))
    {
        WINDOWPLACEMENT placement = {.length = sizeof(placement)};
        GetWindowPlacement(window->hwnd, &placement);
        placement.showCmd = SW_HIDE;
        SetWindowLongPtrW(window->hwnd, GWL_STYLE,
                          (LONG_PTR)(CurrentStyle(window) & ~(DWORD)WS_MAXIMIZE));
        SetWindowPlacement(window->hwnd, &placement);
    }
    if (mode == mwin_modeBorderlessFullscreen && !iconic)
    {
        EnterFullscreen(window, monitor);
        return;
    }
    if (mode != mwin_modeBorderlessFullscreen)
    {
        LeaveFullscreen(window);
    }
    window->hiddenAsked = true;
    window->hiddenMode = mode;
    window->hiddenMonitor = monitor;
    if (CoreOf(window)->state.mode != mode)
    {
        PostMode(window, mode);
    }
}

mwinOutcome mwinWin32SetMode(mwinWin32Window* window, mwinWindowMode mode, int32_t monitor)
{
    if ((CurrentStyle(window) & WS_VISIBLE) == 0)
    {
        SetHiddenMode(window, mode, monitor);
        return mwin_outcomeDone;
    }
    window->hiddenAsked = false;
    if (mode == mwin_modeBorderlessFullscreen)
    {
        if (IsZoomed(window->hwnd) || IsIconic(window->hwnd))
        {
            ShowWindow(window->hwnd, SW_RESTORE);
        }
        EnterFullscreen(window, monitor);
        return mwin_outcomeDone;
    }
    if (mode == mwin_modeMinimized && IsIconic(window->hwnd))
    {
        // Leaving fullscreen would bring it back first.
        return mwin_outcomeDone;
    }
    LeaveFullscreen(window);
    if (mode == mwin_modeWindowed)
    {
        ForgetMaximized(window);
    }
    static const int shows[] = {SW_RESTORE, SW_RESTORE, SW_MINIMIZE, SW_MAXIMIZE};
    ShowWindow(window->hwnd, shows[mode]);
    return mwin_outcomeDone;
}

void mwinWin32ShowFirst(mwinWin32Window* window)
{
    const mwinWindow* core = CoreOf(window);
    mwinWindowMode mode = core->def.mode;
    if (mode == mwin_modeBorderlessFullscreen)
    {
        EnterFullscreen(window, -1);
    }
    if (core->def.visible)
    {
        static const int shows[] = {SW_SHOWNORMAL, SW_SHOWNORMAL, SW_SHOWMINIMIZED,
                                    SW_SHOWMAXIMIZED};
        Show(window, shows[mode]);
    }
    else if (mode == mwin_modeMaximized || mode == mwin_modeMinimized)
    {
        window->hiddenAsked = true;
        window->hiddenMode = mode;
        PostMode(window, mode);
    }
}

void mwinWin32SetVisible(mwinWin32Window* window, bool visible)
{
    window->ownerHides = false;
    if (!visible)
    {
        ShowWindow(window->hwnd, SW_HIDE);
        return;
    }
    if (!window->hiddenAsked)
    {
        Show(window, SW_SHOW);
        return;
    }
    window->hiddenAsked = false;
    static const int shows[] = {SW_SHOWNORMAL, SW_SHOWNORMAL, SW_SHOWMINIMIZED, SW_SHOWMAXIMIZED};
    Show(window, shows[window->hiddenMode]);
    if (window->hiddenMode == mwin_modeBorderlessFullscreen)
    {
        // The monitor may have gone since.
        int32_t monitor = window->hiddenMonitor;
        const mwinContext* context = window->platform->context;
        bool live = monitor >= 0 && context->monitors[monitor].status == mwin_slotLive;
        EnterFullscreen(window, live ? monitor : -1);
    }
}

bool mwinWin32FollowOwner(mwinWin32Window* window, LPARAM why)
{
    if (why == SW_PARENTCLOSING)
    {
        // Hidden by DefWindowProc, or Windows would not say when the owner
        // is back.
        window->ownerHides = window->ownerHides || IsWindowVisible(window->hwnd);
        DefWindowProcW(window->hwnd, WM_SHOWWINDOW, FALSE, why);
        return true;
    }
    if (why != SW_PARENTOPENING)
    {
        return false;
    }
    // Not left to Windows, which shows the window again even when the
    // program hid it meanwhile, and always windowed.
    if (window->ownerHides && window->hiddenAsked)
    {
        mwinWin32SetVisible(window, true);
    }
    else if (window->ownerHides)
    {
        // The owner keeps the keyboard.
        window->ownerHides = false;
        Show(window, SW_SHOWNA);
    }
    return true;
}
