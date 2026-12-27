// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The page's side of the web backend, in JavaScript: each function takes
// the context as the key of that context's state on the page.

#ifndef MAUL_WINDOW_SRC_WEB_PAGE_H
#define MAUL_WINDOW_SRC_WEB_PAGE_H

#include "web.h"
#include "web_js.h"

// Whether there is a page (not a worker, not Node).
MWIN_NODISCARD bool mwinWebHasPage(void);

// What the page calls, with 0 when it goes away and 1 when it comes
// back, from inside the browser's event.
typedef void (*mwinWebLifecycle)(mwinContext* context, int running);

// Sets up and takes down the context's state and the page's listeners.
MWIN_WEB_IMPORT(mwinWebAttach) void mwinWebAttach(mwinContext* context, mwinWebLifecycle lifecycle);
MWIN_WEB_IMPORT(mwinWebDetach) void mwinWebDetach(const mwinContext* context);

// Takes the next record the page reported: false when there is none.
MWIN_NODISCARD bool mwinWebNext(const mwinContext* context, mwinWebRecord* out)
    MWIN_WEB_IMPORT(mwinWebNext);

// Finds the canvas a selector names, or makes one of a CSS size, and
// watches it. Writes its selector and its box (CSS width and height,
// pixel width and height); returns the selector's length, or -1 when
// the selector names no canvas or the selector does not fit.
MWIN_WEB_IMPORT(mwinWebOpenCanvas)
int mwinWebOpenCanvas(const mwinContext* context, uint32_t slot, const char* selector,
                      size_t length, float width, float height, bool visible, char* out,
                      uint32_t capacity, float* box);
// Stops watching a canvas, and removes it when the backend made it.
MWIN_WEB_IMPORT(mwinWebCloseCanvas)
void mwinWebCloseCanvas(const mwinContext* context, uint32_t slot);

MWIN_WEB_IMPORT(mwinWebSetTitle)
void mwinWebSetTitle(const mwinContext* context, uint32_t slot, const char* title, size_t length);
MWIN_WEB_IMPORT(mwinWebSetSize)
void mwinWebSetSize(const mwinContext* context, uint32_t slot, float width, float height);
// Gives a canvas's drawing buffer the size the page last reported.
MWIN_WEB_IMPORT(mwinWebFitCanvas)
void mwinWebFitCanvas(const mwinContext* context, uint32_t slot);
MWIN_WEB_IMPORT(mwinWebSetVisible)
void mwinWebSetVisible(const mwinContext* context, uint32_t slot, bool visible);
MWIN_WEB_IMPORT(mwinWebSetOpacity)
void mwinWebSetOpacity(const mwinContext* context, uint32_t slot, float opacity);
// The color behind a canvas (0xRRGGBBAA), or the canvas's own for 0.
MWIN_WEB_IMPORT(mwinWebSetBackground)
void mwinWebSetBackground(const mwinContext* context, uint32_t slot, uint32_t color);
// Focuses a canvas: false when the page did not let it.
MWIN_NODISCARD bool mwinWebFocus(const mwinContext* context, uint32_t slot)
    MWIN_WEB_IMPORT(mwinWebFocus);
// Asks for fullscreen or out of it: 1 when the canvas is so already, 0
// when a record will say, -1 when the browser has no fullscreen.
MWIN_WEB_IMPORT(mwinWebSetFullscreen)
int mwinWebSetFullscreen(const mwinContext* context, uint32_t slot, bool fullscreen);

// devicePixelRatio, and the screen's CSS size and available size.
MWIN_WEB_IMPORT(mwinWebScale) float mwinWebScale(void);
MWIN_WEB_IMPORT(mwinWebScreen) void mwinWebScreen(float* out);

// Looks at devicePixelRatio, reporting a change the browser did not.
MWIN_WEB_IMPORT(mwinWebCheckScale) void mwinWebCheckScale(const mwinContext* context);

// Whether the screen and browser show HDR (dynamic-range: high).
MWIN_NODISCARD bool mwinWebHighDynamicRange(void) MWIN_WEB_IMPORT(mwinWebHighDynamicRange);

// The preferred color scheme (an mwinTheme) and reduced motion.
MWIN_WEB_IMPORT(mwinWebTheme) int mwinWebTheme(void);
MWIN_NODISCARD bool mwinWebReducedMotion(void) MWIN_WEB_IMPORT(mwinWebReducedMotion);
// Whether the device runs on its battery (an mwinTristate), as the
// Battery Status API last told; unknown where it does not.
MWIN_WEB_IMPORT(mwinWebOnBattery) int mwinWebOnBattery(const mwinContext* context);
// navigator.languages with commas, in UTF-8: the leading languages that
// fit with a NUL in capacity. Returns their bytes.
MWIN_WEB_IMPORT(mwinWebLocales) uint32_t mwinWebLocales(char* out, uint32_t capacity);
// The time zone Intl resolves, in UTF-8 with a NUL, where it fits in
// capacity. Returns its bytes, capacity where it does not fit, 0 for none.
MWIN_WEB_IMPORT(mwinWebTimeZone) uint32_t mwinWebTimeZone(char* out, uint32_t capacity);

#endif // MAUL_WINDOW_SRC_WEB_PAGE_H
