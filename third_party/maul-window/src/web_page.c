// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The page's side of the web backend. The state of a context is an
// object in Module.mwinWeb, a Map keyed by the context's address: its
// canvases, and a queue of records, each an array of the fields of an
// mwinWebRecord.

#include "web_page.h"

#include "web_js.h"

#include <stddef.h>

static_assert(offsetof(mwinWebRecord, x) == 16 && offsetof(mwinWebRecord, timeMs) == 40,
              "the page writes records at these offsets");

EM_JS_DEPS(mwin_web_page, "$UTF8ToString,$stringToUTF8,$lengthBytesUTF8,$getWasmTableEntry");

// A function of this file's own, not JavaScript: the backend's call to it
// is what takes this file, and all the JavaScript in it, into a program
// linked from the static library.
bool mwinWebHasPage(void);

// clang-format off
EM_JS(double, mwinWebNow, (void), {
    return performance.now();
});

EM_JS(bool, mwinWebHasDocument, (void), {
    return typeof document !== 'undefined' && typeof window !== 'undefined';
});

EM_JS(void, mwinWebAttach, (mwinContext* context, mwinWebLifecycle lifecycle), {
    const map = Module.mwinWeb || (Module.mwinWeb = new Map());
    // The one gate a string from the page crosses into wasm: each lone
    // surrogate as U+FFFD, as on every platform. Emscripten's
    // stringToUTF8 writes one as bytes that are not UTF-8, and its
    // lengthBytesUTF8 counts it as four and skips the unit after it.
    Module.mwinWellFormed = text => new TextDecoder().decode(new TextEncoder().encode(text));
    const state = {queue: [], strings: [], canvases: [], listeners: []};
    map.set(context, state);
    const push = (kind, slot, code = 0, x = 0, y = 0, z = 0, w = 0, v = 0, u = 0, extra = 0) =>
        state.queue.push([kind, slot, code, extra, x, y, z, w, v, u, performance.now()]);
    state.push = push;
    const listen = (target, type, handler) => {
        target.addEventListener(type, handler);
        state.listeners.push(() => target.removeEventListener(type, handler));
    };
    // The page going away or coming back: the backend answers at once,
    // before the browser goes on.
    const live = running => getWasmTableEntry(lifecycle)(context, running ? 1 : 0);
    listen(document, 'visibilitychange', () => {
        push(6, -1, document.hidden ? 0 : 1);
        live(!document.hidden);
    });
    listen(window, 'pagehide', () => live(false));
    listen(window, 'pageshow', e => e.persisted && live(true));
    listen(document, 'freeze', () => live(false));
    listen(document, 'resume', () => live(true));
    listen(document, 'fullscreenchange', () => state.canvases.forEach((entry, slot) => {
        const now = entry && document.fullscreenElement === entry.canvas;
        if (entry && now !== entry.fullscreen) {
            entry.fullscreen = now;
            push(4, slot, now ? 1 : 0);
        }
    }));
    listen(window, 'languagechange', () => push(8, -1, 0));
    for (const query of ['(prefers-color-scheme: dark)', '(prefers-reduced-motion: reduce)',
                         '(dynamic-range: high)']) {
        listen(matchMedia(query), 'change', () => push(7, -1, 0));
    }
    // Whether the device runs on its battery, where the browser tells
    // (the Battery Status API, Chromium's): unknown (0) until it answers
    // or where it refuses, else no (1) while it charges or has no battery
    // and yes (2) while it discharges.
    state.onBattery = 0;
    if (navigator.getBattery) {
        navigator.getBattery().then(battery => {
            if (map.get(context) !== state) {
                return;
            }
            const read = () => {
                state.onBattery = battery.charging ? 1 : 2;
                push(7, -1, 0);
            };
            listen(battery, 'chargingchange', read);
            read();
        }, () => {});
    }
    // devicePixelRatio, looked at whenever it may have changed: a media
    // query for the current ratio, a resize of the page (zooming), a
    // canvas's new pixels, whichever the browser reports first, and at
    // each pump for a browser that reports none.
    state.ratio = devicePixelRatio;
    // What no style sizes of a canvas's box follows its drawing buffer, and
    // the buffer the box, without end. So the canvas's natural size and
    // proportions stay those of the buffer the page gave it: by a rule that
    // sizes nothing itself, of no specificity and in a layer before the
    // page's own, whose sizes all win. A browser without
    // contain-intrinsic-size gets a width that they beat too.
    state.hold = entry => {
        const [width, height] = entry.given;
        const rule = body => ':where(' + entry.name + ') { aspect-ratio: auto ' + width + ' / ' +
                             height + '; ' + body + ' }';
        const natural = rule('contain: size; contain-intrinsic-size: ' + width + 'px ' + height +
                             'px;');
        const known = '(contain-intrinsic-size: 1px 1px)';
        const text = '@layer maul-window { @supports ' + known + ' { ' + natural +
                     ' } @supports not ' + known + ' { ' + rule('width: ' + width + 'px;') +
                     ' } }';
        const style = document.createElement('style');
        document.head.prepend(style);
        entry.release = () => style.remove();
        try {
            style.sheet.insertRule(text);
        } catch (error) {
            // The page's policy allows no style element, or the browser knows
            // no layers. One with no sheets of a script's own is left without
            // the rule.
            style.remove();
            if (!document.adoptedStyleSheets) {
                return;
            }
            const sheet = new CSSStyleSheet();
            sheet.replaceSync(text);
            document.adoptedStyleSheets = [sheet, ...document.adoptedStyleSheets];
            entry.release = () => {
                document.adoptedStyleSheets = document.adoptedStyleSheets.filter(s => s !== sheet);
            };
        }
    };
    // Gives a canvas back to the page: its style, and where the box would
    // follow the buffer now, or cannot be seen, the buffer's size.
    state.giveBack = entry => {
        const canvas = entry.canvas;
        canvas.style.cssText = entry.style;
        const [width, height] = [canvas.clientWidth, canvas.clientHeight];
        entry.release();
        if (width === 0 || canvas.clientWidth !== width || canvas.clientHeight !== height) {
            [canvas.width, canvas.height] = entry.given;
        }
    };
    // A canvas's drawing buffer in the pixels of its CSS box; the
    // browser's count of them where it agrees with the ratio (headless
    // Chrome's does not when it emulates one).
    state.fit = (slot, width, height, device) => {
        const entry = state.canvases[slot];
        const trusted = device && Math.abs(device.inlineSize - width * devicePixelRatio) <= 1 &&
                        Math.abs(device.blockSize - height * devicePixelRatio) <= 1;
        const pixelWidth = trusted ? device.inlineSize : Math.round(width * devicePixelRatio);
        const pixelHeight = trusted ? device.blockSize : Math.round(height * devicePixelRatio);
        entry.width = width;
        entry.height = height;
        if (pixelWidth > 0 && pixelHeight > 0) {
            entry.pixels = [pixelWidth, pixelHeight];
            push(1, slot, 0, width, height, pixelWidth, pixelHeight);
        }
        entry.place();
    };
    state.checkScale = () => {
        if (devicePixelRatio !== state.ratio) {
            state.ratio = devicePixelRatio;
            push(2, -1, 0, devicePixelRatio);
            state.canvases.forEach((entry, slot) => entry && state.fit(slot, entry.width, entry.height));
        }
    };
    const watchScale = () => {
        const query = matchMedia('(resolution: ' + devicePixelRatio + 'dppx)');
        const handler = () => {
            state.checkScale();
            watchScale();
        };
        query.addEventListener('change', handler, {once: true});
        state.stopScale = () => query.removeEventListener('change', handler);
    };
    watchScale();
    listen(window, 'resize', state.checkScale);
    listen(window, 'resize', () => state.canvases.forEach(entry => entry && entry.place()));
    // A canvas taken out of the document has no surface until it is back.
    const surfaces = new MutationObserver(() => state.canvases.forEach((entry, slot) => {
        if (entry && entry.canvas.isConnected === entry.lost) {
            entry.lost = !entry.canvas.isConnected;
            push(entry.lost ? 22 : 23, slot);
        }
    }));
    surfaces.observe(document, {childList: true, subtree: true});
    state.listeners.push(() => surfaces.disconnect());
    // Stops watching a canvas; one the backend made goes, one of the
    // page's gets its style back.
    state.close = slot => {
        const entry = state.canvases[slot];
        entry.observer.disconnect();
        entry.listeners.forEach(remove => remove());
        entry.host.remove();
        if (entry.made) {
            entry.canvas.remove();
        } else {
            state.giveBack(entry);
        }
        state.canvases[slot] = null;
    };
});

EM_JS(void, mwinWebDetach, (const mwinContext* context), {
    const state = Module.mwinWeb && Module.mwinWeb.get(context);
    if (!state) {
        return;
    }
    state.canvases.forEach((entry, slot) => entry && state.close(slot));
    state.listeners.forEach(remove => remove());
    state.stopScale();
    Module.mwinWeb.delete(context);
});

// Other scripts can reach the queue: an entry that is not an array of
// numbers is read as one, each field not a number as 0, so every field
// of out is written and nothing throws.
EM_JS(bool, mwinWebNext, (const mwinContext* context, mwinWebRecord* out), {
    const queue = Module.mwinWeb.get(context).queue;
    if (queue.length === 0) {
        return false;
    }
    const record = queue.shift();
    const fields = Array.isArray(record) ? record : [];
    const number = i => typeof fields[i] === 'number' ? fields[i] : 0;
    for (let i = 0; i < 4; i++) {
        HEAP32[(out >> 2) + i] = number(i);
    }
    for (let i = 0; i < 6; i++) {
        HEAPF32[((out + 16) >> 2) + i] = number(4 + i);
    }
    HEAPF64[(out + 40) >> 3] = number(10);
    return true;
});
EM_JS(int, mwinWebOpenCanvas, (const mwinContext* context, uint32_t slot, const char* selector,
                              size_t length, float width, float height, bool visible, char* out,
                              uint32_t capacity, float* box), {
    const state = Module.mwinWeb.get(context);
    const made = length === 0;
    const canvas = made ? document.createElement('canvas')
                        : document.querySelector(UTF8ToString(selector, length));
    if (!(canvas instanceof HTMLCanvasElement)) {
        return -1;
    }
    const entry = {canvas, made, style: canvas.style.cssText,
                   background: canvas.style.backgroundColor, fullscreen: false, lost: false,
                   given: [canvas.width, canvas.height], listeners: []};
    if (!canvas.id) {
        canvas.id = 'mwin-' + context + '-' + slot;
    }
    // No selector names an id with a lone surrogate: CSS reads even an
    // escaped one as U+FFFD.
    if (canvas.id !== Module.mwinWellFormed(canvas.id)) {
        return -1;
    }
    const name = '#' + CSS.escape(canvas.id);
    entry.name = name;
    const suffix = '-accessibility';
    if (lengthBytesUTF8(name + suffix) + 1 > capacity) {
        return -1;
    }
    if (made) {
        canvas.style.cssText = 'display:block;outline:none;width:' + width + 'px;height:' +
                               height + 'px';
        document.body.appendChild(canvas);
    }
    // Keys come to a canvas that can take focus; touches are the
    // program's, not the page's to scroll.
    if (!canvas.hasAttribute('tabindex')) {
        canvas.tabIndex = 0;
    }
    canvas.style.touchAction = 'none';
    if (!made) {
        state.hold(entry);
    }
    // Before it is hidden, which leaves it no box.
    entry.width = canvas.clientWidth || width;
    entry.height = canvas.clientHeight || height;
    if (!visible) {
        canvas.style.display = 'none';
    }
    // The host of the program's accessibility elements (accessibility.h):
    // over the canvas, letting the pointer through to it, gone with it.
    // Its selector is the canvas's and the suffix.
    const host = document.createElement('div');
    host.id = canvas.id + suffix;
    host.style.cssText = 'position:absolute;overflow:hidden;pointer-events:none;margin:0;' +
                         'padding:0;border:0';
    canvas.after(host);
    entry.host = host;
    entry.place = () => {
        host.style.left = canvas.offsetLeft + 'px';
        host.style.top = canvas.offsetTop + 'px';
        host.style.width = canvas.offsetWidth + 'px';
        host.style.height = canvas.offsetHeight + 'px';
        host.style.display = canvas.style.display === 'none' ? 'none' : 'block';
    };
    entry.place();
    // The canvas, its text field (web_text.c) and the elements in its
    // accessibility host, where a screen reader may move the focus, have
    // the focus as one.
    const mine = target => target instanceof Node && (target === canvas ||
                                                      target === entry.textarea ||
                                                      host.contains(target));
    entry.mine = mine;
    entry.focusIn = e => mine(e.relatedTarget) || state.push(3, slot, 1);
    entry.focusOut = e => mine(e.relatedTarget) || state.push(3, slot, 0);
    for (const target of [canvas, host]) {
        target.addEventListener('focusin', entry.focusIn);
        target.addEventListener('focusout', entry.focusOut);
    }
    entry.listeners.push(() => {
        for (const target of [canvas, host]) {
            target.removeEventListener('focusin', entry.focusIn);
            target.removeEventListener('focusout', entry.focusOut);
        }
    });
    canvas.width = Math.max(1, Math.round(entry.width * devicePixelRatio));
    canvas.height = Math.max(1, Math.round(entry.height * devicePixelRatio));
    HEAPF32.set([entry.width, entry.height, canvas.width, canvas.height], box >> 2);
    // The drawing buffer follows the box.
    entry.observer = new ResizeObserver(entries => {
        const found = entries[entries.length - 1];
        const css = found.contentBoxSize[0];
        const device = found.devicePixelContentBoxSize && found.devicePixelContentBoxSize[0];
        // A new box may come before the new ratio: again a frame later.
        state.checkScale();
        requestAnimationFrame(state.checkScale);
        state.fit(slot, css.inlineSize, css.blockSize, device);
    });
    try {
        entry.observer.observe(canvas, {box: 'device-pixel-content-box'});
    } catch (error) {
        entry.observer.observe(canvas);
    }
    state.canvases[slot] = entry;
    return stringToUTF8(name, out, capacity);
});

EM_JS(void, mwinWebCloseCanvas, (const mwinContext* context, uint32_t slot), {
    Module.mwinWeb.get(context).close(slot);
});

EM_JS(void, mwinWebSetTitle, (const mwinContext* context, uint32_t slot, const char* title,
                              size_t length), {
    const text = UTF8ToString(title, length);
    document.title = text;
    Module.mwinWeb.get(context).canvases[slot].canvas.setAttribute('aria-label', text);
});

EM_JS(void, mwinWebSetSize, (const mwinContext* context, uint32_t slot, float width,
                             float height), {
    const canvas = Module.mwinWeb.get(context).canvases[slot].canvas;
    canvas.style.width = width + 'px';
    canvas.style.height = height + 'px';
});

// A new size empties the drawing buffer, so the canvas keeps its picture
// until the program is about to draw the next.
EM_JS(void, mwinWebFitCanvas, (const mwinContext* context, uint32_t slot), {
    const state = Module.mwinWeb.get(context);
    const entry = state.canvases[slot];
    if (!entry || !entry.pixels) {
        return;
    }
    const [width, height] = entry.pixels;
    entry.pixels = null;
    if (entry.canvas.width !== width || entry.canvas.height !== height) {
        entry.canvas.width = width;
        entry.canvas.height = height;
    }
});

EM_JS(void, mwinWebSetVisible, (const mwinContext* context, uint32_t slot, bool visible), {
    const entry = Module.mwinWeb.get(context).canvases[slot];
    entry.canvas.style.display = visible ? 'block' : 'none';
    entry.place();
});

EM_JS(void, mwinWebSetOpacity, (const mwinContext* context, uint32_t slot, float opacity), {
    Module.mwinWeb.get(context).canvases[slot].canvas.style.opacity = opacity;
});

// Unsigned: a color of 0x80000000 and more comes as a negative number.
EM_JS(void, mwinWebSetBackground, (const mwinContext* context, uint32_t slot, uint32_t color), {
    const entry = Module.mwinWeb.get(context).canvases[slot];
    entry.canvas.style.backgroundColor =
        color === 0 ? entry.background : '#' + (color >>> 0).toString(16).padStart(8, '0');
});

// The focus within the window stays where it is: in the text field, or
// on the element a screen reader is at.
EM_JS(bool, mwinWebFocus, (const mwinContext* context, uint32_t slot), {
    const entry = Module.mwinWeb.get(context).canvases[slot];
    if (!entry.mine(document.activeElement)) {
        entry.canvas.focus();
    }
    return entry.mine(document.activeElement);
});

EM_JS(int, mwinWebSetFullscreen, (const mwinContext* context, uint32_t slot, bool fullscreen), {
    const state = Module.mwinWeb.get(context);
    const canvas = state.canvases[slot].canvas;
    if ((document.fullscreenElement === canvas) === !!fullscreen) {
        return 1;
    }
    if (!canvas.requestFullscreen) {
        return -1;
    }
    // Without a user's gesture the browser refuses.
    const asked = fullscreen ? canvas.requestFullscreen() : document.exitFullscreen();
    asked.catch(() => state.push(5, slot));
    return 0;
});

// Anything but a number, which another script can make it, is 1.
EM_JS(float, mwinWebScale, (void), {
    return typeof devicePixelRatio === 'number' ? devicePixelRatio : 1;
});

EM_JS(void, mwinWebCheckScale, (const mwinContext* context), {
    Module.mwinWeb.get(context).checkScale();
});

EM_JS(void, mwinWebScreen, (float* out), {
    HEAPF32.set([screen.width, screen.height, screen.availWidth, screen.availHeight], out >> 2);
});

EM_JS(bool, mwinWebHighDynamicRange, (void), {
    return matchMedia('(dynamic-range: high)').matches;
});

EM_JS(int, mwinWebTheme, (void), {
    return matchMedia('(prefers-color-scheme: dark)').matches ? 2 : 1;
});

EM_JS(bool, mwinWebReducedMotion, (void), {
    return matchMedia('(prefers-reduced-motion: reduce)').matches;
});

// Anything but a number is unknown, 0; the backend checks the number.
EM_JS(int, mwinWebOnBattery, (const mwinContext* context), {
    const said = Module.mwinWeb.get(context).onBattery;
    return typeof said === 'number' ? said : 0;
});

EM_JS(uint32_t, mwinWebLocales, (char* out, uint32_t capacity), {
    let list = "";
    let bytes = 0;
    for (const given of navigator.languages || [navigator.language]) {
        const tag = Module.mwinWellFormed(String(given));
        const more = lengthBytesUTF8(tag) + (list.length > 0 ? 1 : 0);
        if (bytes + more >= capacity) {
            break;
        }
        list = list.length > 0 ? list + ',' + tag : tag;
        bytes += more;
    }
    stringToUTF8(list, out, capacity);
    return bytes;
});

// What a page's script can change of Intl throws or gives anything:
// none for all but a string.
EM_JS(uint32_t, mwinWebTimeZone, (char* out, uint32_t capacity), {
    let zone = "";
    try {
        const given = new Intl.DateTimeFormat().resolvedOptions().timeZone;
        zone = typeof given === 'string' ? Module.mwinWellFormed(given) : "";
    } catch (e) {
        zone = "";
    }
    const bytes = lengthBytesUTF8(zone);
    if (bytes >= capacity) {
        return capacity;
    }
    stringToUTF8(zone, out, capacity);
    return bytes;
});
// clang-format on

bool mwinWebHasPage(void)
{
    return mwinWebHasDocument();
}
