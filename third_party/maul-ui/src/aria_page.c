// SPDX-License-Identifier: MIT AND BSD-3-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright 2013 The Flutter Authors. All rights reserved. (Flutter)
//
// The ARIA adapter's calls into the page, through Emscripten's EM_JS, or
// imports without Emscripten. Each adapter's elements are kept in
// Module.muiAria under a handle: the host element, the adapter's container
// in it, the enabling button, and the elements by slot. The container is
// invisible as Flutter makes its semantics (filter: opacity(0%),
// transparent text): visibility or display would hide it from screen
// readers too.
//
// The container's look and muiAriaJsAnnounce's live region are altered from
// Flutter's semantics.dart and accessibility.dart.
// Theirs: the filter that hides the container; the region filled in the
// next turn of the event loop and emptied after 300 ms.
// Ours: ariaNotify, the region emptied before it is filled, and the rest
// of the file.
// Their license is in LICENSES/BSD-3-Clause-flutter.txt.

#include "allocator.h"
#include "aria.h"
#include "host_call.h"
#include "web_js.h"

// The enabling button was pressed.
MUI_WEB_EXPORT(muiAriaEnableFromPage) void muiAriaEnableFromPage(muiAriaAdapter* adapter)
{
    muiAriaEnablePressed(adapter);
}

// An element was clicked, focused, or its range set.
MUI_WEB_EXPORT(muiAriaEventFromPage)
void muiAriaEventFromPage(muiAriaAdapter* adapter, int kind, uint32_t slot, double value)
{
    muiAriaPerform(adapter, (muiAriaEvent)kind, slot, value);
}

MUI_WEB_EXPORT(muiAriaTextRoomFromPage)
char* muiAriaTextRoomFromPage(muiAriaAdapter* adapter, uint32_t length)
{
    return length < UINT32_MAX
               ? muiAllocateMarked(&adapter->busy, &adapter->allocator, (size_t)length + 1, 1)
               : nullptr;
}

// A client typed into a field, or selected in it; the text, if any, from
// muiAriaTextRoomFromPage.
MUI_WEB_EXPORT(muiAriaTextFromPage)
void muiAriaTextFromPage(muiAriaAdapter* adapter, uint32_t slot, uint32_t start, uint32_t end,
                         char* text, uint32_t length)
{
    muiAriaPerformText(adapter, slot, start, end, text, length);
    if (text != nullptr)
    {
        muiReleaseMarked(&adapter->busy, &adapter->allocator, text, (size_t)length + 1, 1);
    }
}

// clang-format off
EM_JS(int, muiAriaJsOpenPage, (const char* host, int deferred, const char* label, void* adapter), {
    const element = typeof document === "undefined" ? null
                                                    : document.querySelector(UTF8ToString(host));
    if (!element) {
        return -1;
    }
    const pages = Module.muiAria || (Module.muiAria = []);
    let handle = pages.indexOf(null);
    if (handle < 0) {
        handle = pages.length;
    }
    const root = document.createElement("div");
    root.style.cssText = "position:absolute;left:0;top:0;width:0;height:0;overflow:visible;" +
                         "margin:0;padding:0;border:0;filter:opacity(0%);" +
                         "color:rgba(0,0,0,0);pointer-events:none";
    element.appendChild(root);
    // Announcements where the browser has no ariaNotify, as invisible.
    const region = politeness => {
        const live = document.createElement("div");
        live.id = "mui" + handle + "-" + politeness;
        live.setAttribute("aria-live", politeness);
        live.style.cssText = root.style.cssText;
        element.appendChild(live);
        return live;
    };
    const page = {host: element, root, elements: [], button: null, requested: null,
                  before: null, lost: false, holder: null,
                  polite: region("polite"), assertive: region("assertive")};
    // The node an event is for: the nearest element of the adapter's.
    const slotOf = target => {
        let at = target;
        while (at && at !== root && at.muiSlot === undefined) {
            at = at.parentElement;
        }
        return at && at.muiSlot !== undefined ? at.muiSlot : -1;
    };
    const send = (kind, target, value) => {
        const slot = slotOf(target);
        if (slot >= 0) {
            _muiAriaEventFromPage(adapter, kind, slot, value);
        }
    };
    root.addEventListener("click", e => send(0, e.target, 0));
    // A text to the program, as UTF-8 in room it gives.
    const sendText = (slot, start, end, data) => {
        const bytes = new TextEncoder().encode(data);
        const room = _muiAriaTextRoomFromPage(adapter, bytes.length);
        if (room) {
            HEAPU8.set(bytes, room);
            _muiAriaTextFromPage(adapter, slot, start, end, room, bytes.length);
        }
    };
    // A field's selection as a client left it, sent when it differs from
    // the one last written or sent; none while a composition runs, its
    // text not the program's yet.
    page.selected = () => {
        const field = document.activeElement;
        if (!field || !field.muiField || !root.contains(field) || page.composing) {
            return;
        }
        const backward = field.selectionDirection === "backward";
        const anchor = backward ? field.selectionEnd : field.selectionStart;
        const focus = backward ? field.selectionStart : field.selectionEnd;
        if (anchor !== field.muiAnchor || focus !== field.muiFocus) {
            field.muiAnchor = anchor;
            field.muiFocus = focus;
            _muiAriaTextFromPage(adapter, field.muiSlot, anchor, focus, 0, 0);
        }
    };
    document.addEventListener("selectionchange", page.selected);
    root.addEventListener("focusin", e => {
        page.remember(e);
        // A field takes the program's selection before the client reads it.
        if (e.target.muiField) {
            page.select(e.target);
        }
        // A focus the adapter gave is no client's asking.
        if (page.requested === e.target) {
            page.requested = null;
            return;
        }
        send(1, e.target, 0);
    });
    root.addEventListener("input", e => {
        if (e.target.type === "range") {
            send(2, e.target, parseFloat(e.target.value));
        }
    });
    // A field's text is the program's: what a client types is asked of
    // it as a replacement of the selection, and every other edit is left
    // to the program's keys. A composition shows in the field as it runs
    // and is asked for whole at its end. A paste is the program's own
    // Ctrl+V.
    root.addEventListener("beforeinput", e => {
        const field = e.target;
        if (!field.muiField || e.inputType === "insertCompositionText") {
            return;
        }
        e.preventDefault();
        if ((e.inputType === "insertText" || e.inputType === "insertReplacementText") &&
            !page.composing) {
            const data = e.data !== null ? e.data
                       : e.dataTransfer ? e.dataTransfer.getData("text/plain") : "";
            sendText(field.muiSlot, field.selectionStart, field.selectionEnd, data);
        }
    });
    root.addEventListener("compositionstart", e => {
        page.composing = [e.target.selectionStart, e.target.selectionEnd];
    });
    root.addEventListener("compositionend", e => {
        const range = page.composing;
        page.composing = null;
        if (e.target.muiField && range && e.data) {
            sendText(e.target.muiSlot, range[0], range[1], e.data);
        }
    });
    // Tab moves the program's focus, which the elements follow; they are
    // out of the page's tab order, so the browser's own move would take
    // the focus out of them, to the canvas or the page's end. In a field
    // the program moves the caret too, and writes it.
    const moves = ["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "Home", "End",
                   "PageUp", "PageDown"];
    root.addEventListener("keydown", e => {
        if (e.key === "Tab" || (e.target.muiField && moves.includes(e.key))) {
            e.preventDefault();
        }
    });
    // Writes a field's selection, kept for when it has the focus.
    page.select = field => {
        const backward = field.muiFocus < field.muiAnchor;
        const start = backward ? field.muiFocus : field.muiAnchor;
        const end = backward ? field.muiAnchor : field.muiFocus;
        const direction = backward ? "backward" : "forward";
        if (document.activeElement === field &&
            (field.selectionStart !== start || field.selectionEnd !== end ||
             (start !== end && field.selectionDirection !== direction))) {
            field.setSelectionRange(start, end, direction);
        }
    };
    // The program scrolls its own content: a scroll of the host, as a
    // screen reader brings an element into view, is put back.
    page.unscroll = () => {
        element.scrollTop = 0;
        element.scrollLeft = 0;
    };
    element.addEventListener("scroll", page.unscroll);
    // Who had the focus before the adapter's elements, for giveBack.
    page.remember = e => {
        const from = e.relatedTarget;
        if (from && from !== page.button && !root.contains(from)) {
            page.before = from;
        }
    };
    // Whether nothing has the DOM focus: a listener of the page's may have
    // moved it as an element lost it, and then it is the page's.
    page.unfocused = () => {
        const active = document.activeElement;
        return !active || active === document.body || active === document.documentElement;
    };
    // Gives a lost DOM focus to the canvas the host was put after, as Maul
    // Window puts it, else back to who had it before the elements: the
    // first that takes it, as one hidden or with no tabindex does not. The
    // canvas holds it in the elements' place then: the program's next
    // focus takes it back into them (muiAriaJsFocus), as a screen reader
    // hears nothing of the canvas.
    page.giveBack = () => {
        const beside = element.previousElementSibling;
        const canvas = beside && beside.tagName === "CANVAS" ? beside : null;
        for (const back of [canvas, page.before]) {
            if (back && page.unfocused()) {
                back.focus({preventScroll: true});
            }
        }
        if (canvas && document.activeElement === canvas) {
            page.canvas = canvas;
            page.hold(canvas);
        }
    };
    // Holding goes on while another window has the focus, when the canvas
    // stays the active element, and in what a screen reader skips: Maul
    // Window's hidden text field, which takes the focus from the canvas
    // when a text field has the program's, and gives it back. Any other
    // move is the user's or the page's, and ends it.
    page.hold = holder => {
        if (page.holder) {
            page.holder.removeEventListener("blur", page.moved);
        }
        page.holder = holder;
        if (holder) {
            holder.addEventListener("blur", page.moved);
        }
    };
    page.moved = e => {
        const to = e.relatedTarget;
        if (document.activeElement !== page.holder) {
            const on = to && (to === page.canvas || to.closest('[aria-hidden="true"]'));
            page.hold(on ? to : null);
        }
    };
    if (deferred) {
        // Visually hidden, read and pressed by screen readers.
        const button = document.createElement("button");
        button.textContent = UTF8ToString(label);
        button.style.cssText = "position:absolute;left:0;top:0;width:1px;height:1px;" +
                               "overflow:hidden;clip-path:inset(50%);white-space:nowrap;" +
                               "margin:0;padding:0;border:0";
        button.addEventListener("click", () => _muiAriaEnableFromPage(adapter));
        button.addEventListener("focusin", page.remember);
        element.appendChild(button);
        page.button = button;
    }
    pages[handle] = page;
    return handle;
});

EM_JS(void, muiAriaJsClosePage, (int handle), {
    const page = Module.muiAria[handle];
    page.host.removeEventListener("scroll", page.unscroll);
    document.removeEventListener("selectionchange", page.selected);
    page.polite.remove();
    page.assertive.remove();
    const active = document.activeElement;
    const focused = active !== null && (active === page.button || page.root.contains(active));
    page.root.remove();
    if (page.button) {
        page.button.remove();
    }
    if (focused) {
        page.giveBack();
    }
    page.hold(null);
    Module.muiAria[handle] = null;
});

// Whether the button had the focus, which the program's focus then takes.
EM_JS(int, muiAriaJsDropButton, (int handle), {
    const page = Module.muiAria[handle];
    const focused = page.button !== null && document.activeElement === page.button;
    if (page.button) {
        page.button.remove();
        page.button = null;
    }
    return focused && page.unfocused() ? 1 : 0;
});

// Moves the DOM focus to an element: only from within the adapter's
// elements, from what holds it in their place, or when asked, as the
// canvas keeps it for the keys otherwise. Whether the element has it:
// one that takes no focus, as the root's where nothing is focused, does
// not.
EM_JS(int, muiAriaJsFocus, (int handle, uint32_t slot, int always), {
    const page = Module.muiAria[handle];
    const element = page.elements[slot];
    const active = document.activeElement;
    if (element && active !== element &&
        (always || page.root.contains(active) || (active && active === page.holder))) {
        page.requested = element;
        element.focus({preventScroll: true});
        if (document.activeElement !== element) {
            page.requested = null;
        }
    }
    return element && document.activeElement === element ? 1 : 0;
});

// Says a text, through ariaNotify where the browser has it, else a live
// region: emptied first so that the same text is said again, and emptied
// after 300 ms, as Flutter does, so that it is not read again as the
// page's content.
EM_JS(void, muiAriaJsAnnounce, (int handle, const char* text, int assertive), {
    const page = Module.muiAria[handle];
    const said = UTF8ToString(text);
    if (typeof page.root.ariaNotify === "function") {
        page.root.ariaNotify(said, {priority: assertive ? "high" : "normal"});
        return;
    }
    const region = assertive ? page.assertive : page.polite;
    region.textContent = "";
    setTimeout(() => { region.textContent = said; }, 0);
    setTimeout(() => {
        if (region.textContent === said) {
            region.textContent = "";
        }
    }, 300);
});

// An element of a kind (muiAriaKind): a div, a range input, an input of a
// type, or a textarea. A field's text is the program's, so the browser
// fills and corrects none of it.
EM_JS(void, muiAriaJsMake, (int handle, uint32_t slot, int kind, const char* type, const char* id), {
    const element = document.createElement(kind === 0 ? "div" : kind === 3 ? "textarea" : "input");
    if (kind === 1) {
        element.type = "range";
    } else if (kind >= 2) {
        if (kind === 2) {
            element.type = UTF8ToString(type);
        }
        element.autocomplete = "off";
        element.spellcheck = false;
        element.setAttribute("autocapitalize", "off");
        element.setAttribute("autocorrect", "off");
        element.muiField = true;
        element.muiAnchor = 0;
        element.muiFocus = 0;
    }
    element.id = UTF8ToString(id);
    element.muiSlot = slot;
    element.style.cssText = "position:absolute;margin:0;padding:0;border:0;" +
                            "box-sizing:border-box;overflow:visible";
    Module.muiAria[handle].elements[slot] = element;
});

// An element that leaves the page, or its place in it, with the DOM focus
// in it loses that to the page's body, where the program hears no key:
// noted, for muiAriaJsTakeLost.
EM_JS(void, muiAriaJsRemove, (int handle, uint32_t slot), {
    const page = Module.muiAria[handle];
    const element = page.elements[slot];
    page.lost = page.lost || element.contains(document.activeElement);
    element.remove();
    page.elements[slot] = undefined;
});

// Whether the elements lost the DOM focus since the last call, and nothing
// of the page's has taken it.
EM_JS(int, muiAriaJsTakeLost, (int handle), {
    const page = Module.muiAria[handle];
    const lost = page.lost;
    page.lost = false;
    return lost && page.unfocused() ? 1 : 0;
});

EM_JS(void, muiAriaJsReturnFocus, (int handle), {
    Module.muiAria[handle].giveBack();
});

// Puts an element at an index among its parent's: where it is, or before
// the one there. Placed in rising index after the leaving ones are
// gone, each parent's elements end in order.
EM_JS(void, muiAriaJsPlace, (int handle, uint32_t slot, int parent, uint32_t index), {
    const page = Module.muiAria[handle];
    const element = page.elements[slot];
    const into = parent < 0 ? page.root : page.elements[parent];
    const there = into.children[index] || null;
    if (there !== element) {
        page.lost = page.lost || element.contains(document.activeElement);
        into.insertBefore(element, there);
    }
});

EM_JS(void, muiAriaJsBox, (int handle, uint32_t slot, double x, double y, double width, double height), {
    const style = Module.muiAria[handle].elements[slot].style;
    style.left = x + "px";
    style.top = y + "px";
    style.width = width + "px";
    style.height = height + "px";
});

// An attribute, or none for a NULL value. An input's or textarea's value
// is its property, as the attribute only gives its first value; set only
// when it changed, as setting it moves a field's caret.
EM_JS(void, muiAriaJsAttribute, (int handle, uint32_t slot, const char* name, const char* value), {
    const element = Module.muiAria[handle].elements[slot];
    const key = UTF8ToString(name);
    if (key === "value" && (element.tagName === "INPUT" || element.tagName === "TEXTAREA")) {
        const text = value ? UTF8ToString(value) : "";
        if (element.value !== text) {
            element.value = text;
        }
    } else if (value) {
        element.setAttribute(key, UTF8ToString(value));
    } else {
        element.removeAttribute(key);
    }
});

EM_JS(void, muiAriaJsSelect, (int handle, uint32_t slot, uint32_t start, uint32_t end, int backward), {
    const page = Module.muiAria[handle];
    const field = page.elements[slot];
    field.muiAnchor = backward ? end : start;
    field.muiFocus = backward ? start : end;
    page.select(field);
});

EM_JS(void, muiAriaJsText, (int handle, uint32_t slot, const char* text), {
    Module.muiAria[handle].elements[slot].textContent = text ? UTF8ToString(text) : "";
});
// clang-format on

int muiAriaPageOpen(const char* host, bool deferred, const char* label, muiAriaAdapter* adapter)
{
    return muiAriaJsOpenPage(host, deferred ? 1 : 0, label, adapter);
}

void muiAriaPageClose(int page)
{
    muiAriaJsClosePage(page);
}

bool muiAriaPageDropButton(int page)
{
    return muiAriaJsDropButton(page) != 0;
}

bool muiAriaPageFocus(int page, uint32_t slot, bool always)
{
    return muiAriaJsFocus(page, slot, always ? 1 : 0) != 0;
}

void muiAriaPageAnnounce(int page, const char* text, bool assertive)
{
    muiAriaJsAnnounce(page, text, assertive ? 1 : 0);
}

void muiAriaPageMake(int page, uint32_t slot, muiAriaKind kind, const char* inputType,
                     const char* id)
{
    muiAriaJsMake(page, slot, (int)kind, inputType, id);
}

void muiAriaPageSelect(int page, uint32_t slot, uint32_t start, uint32_t end, bool backward)
{
    muiAriaJsSelect(page, slot, start, end, backward ? 1 : 0);
}

void muiAriaPageRemove(int page, uint32_t slot)
{
    muiAriaJsRemove(page, slot);
}

bool muiAriaPageTakeLost(int page)
{
    return muiAriaJsTakeLost(page) != 0;
}

void muiAriaPageReturnFocus(int page)
{
    muiAriaJsReturnFocus(page);
}

void muiAriaPagePlace(int page, uint32_t slot, uint32_t parent, uint32_t index)
{
    muiAriaJsPlace(page, slot, parent == ARIA_NO_SLOT ? -1 : (int)parent, index);
}

void muiAriaPageBox(int page, uint32_t slot, float x, float y, float width, float height)
{
    muiAriaJsBox(page, slot, (double)x, (double)y, (double)width, (double)height);
}

void muiAriaPageAttribute(int page, uint32_t slot, const char* name, const char* value)
{
    muiAriaJsAttribute(page, slot, name, value);
}

void muiAriaPageText(int page, uint32_t slot, const char* text)
{
    muiAriaJsText(page, slot, text);
}
