// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The event stream: each window's records wait in one ring per class,
// and the stream hands out the oldest record of all rings by a sequence
// number the context counts.
//
// A state notification replaces one of its class still waiting for the
// same window (the newer one moves to the end, so order stays true),
// which bounds the waiting notifications of a window by the number of
// classes plus its requests in flight; the context refuses limits below
// that bound. Discrete input never merges: when its ring is full, or
// its text does not fit, the record is lost and the window gets
// mwin_eventInputStateReset. Motion, raw deltas and the wheel merge into
// the newest waiting record of their kind when their ring is full.

#include "core.h"
#include "preedit_fit.h"
#include "text.h"

#include "maul-unicode/encoding.h"

#include <string.h>

// The class of a notification that a newer one of the same class
// replaces, or 0 for records that never coalesce.
static int CoalesceClass(mwinEventKind type)
{
    switch (type)
    {
    case mwin_eventResized:
        return 1;
    case mwin_eventPixelSizeChanged:
        return 2;
    case mwin_eventScaleChanged:
        return 3;
    case mwin_eventMoved:
        return 4;
    case mwin_eventModeChanged:
        return 5;
    case mwin_eventFocusGained:
    case mwin_eventFocusLost:
        return 6;
    case mwin_eventOccluded:
    case mwin_eventRevealed:
        return 7;
    case mwin_eventShown:
    case mwin_eventHidden:
        return 8;
    case mwin_eventCloseRequested:
        return 9;
    case mwin_eventInputStateReset:
        return 10;
    case mwin_eventSuspending:
    case mwin_eventSuspended:
    case mwin_eventResuming:
    case mwin_eventResumed:
        return 11;
    case mwin_eventSurfaceLost:
    case mwin_eventSurfaceRestored:
        return 12;
    case mwin_eventMonitorChanged:
        return 13;
    case mwin_eventDisplayChanged:
        return 14;
    case mwin_eventSafeAreaChanged:
        return 15;
    case mwin_eventVirtualKeyboardChanged:
        return 16;
    case mwin_eventThemeChanged:
        return 17;
    case mwin_eventPowerChanged:
        return 18;
    case mwin_eventLocaleChanged:
        return 19;
    case mwin_eventKeyboardLayoutChanged:
        return 20;
    case mwin_eventImePreedit:
        return 21;
    case mwin_eventGamepadChanged:
        return 22;
    case mwin_eventTimeZoneChanged:
        return 23;
    default:
        return 0;
    }
}

// The classes a record may take, beyond a window's own: the critical
// ring comes before everything.
enum
{
    ClassCritical = MWIN_CLASSES,
};

static int ClassOf(mwinEventKind type)
{
    switch (type)
    {
    case mwin_eventSuspending:
    case mwin_eventSuspended:
    case mwin_eventResuming:
    case mwin_eventResumed:
    case mwin_eventSurfaceLost:
    case mwin_eventSurfaceRestored:
        return ClassCritical;
    case mwin_eventCursorMoved:
    case mwin_eventTouchMoved:
    case mwin_eventPenMoved:
    case mwin_eventDragMoved:
        return mwin_classMotion;
    case mwin_eventDragEntered:
    case mwin_eventDragLeft:
    case mwin_eventDropped:
        return mwin_classDiscrete;
    case mwin_eventRawPointerDelta:
        return mwin_classRaw;
    case mwin_eventWheel:
        return mwin_classWheel;
    default:
        return (type >= mwin_eventKeyDown && type <= mwin_eventPenButtonUp) ||
                       type == mwin_eventImePreedit
                   ? mwin_classDiscrete
                   : mwin_classNotification;
    }
}

static uint32_t At(const mwinRing* ring, uint32_t index)
{
    MWIN_ASSERT(ring->head < ring->capacity && ring->count <= ring->capacity &&
                index < ring->capacity);
    return (ring->head + index) % ring->capacity;
}

// Removes the record at position index, keeping the others in order.
static void RemoveAt(mwinRing* ring, uint32_t index)
{
    MWIN_ASSERT(index < ring->count);
    for (uint32_t i = index; i + 1 < ring->count; i++)
    {
        ring->events[At(ring, i)] = ring->events[At(ring, i + 1)];
        ring->sequences[At(ring, i)] = ring->sequences[At(ring, i + 1)];
    }
    ring->count -= 1;
}

MWIN_NODISCARD static bool SameWindow(mwinWindowId a, mwinWindowId b)
{
    return a.index1 == b.index1 && a.generation == b.generation;
}

MWIN_NODISCARD static bool SameGamepad(mwinGamepadId a, mwinGamepadId b)
{
    return a.index1 == b.index1 && a.generation == b.generation;
}

// Whether a waiting notification is about the same thing as a new one of
// its class: the same window, for a monitor's change the same monitor,
// and for a gamepad's change or reset the same gamepad.
MWIN_NODISCARD static bool SameSubject(const mwinEvent* a, const mwinEvent* b)
{
    bool gamepad = a->kind == mwin_eventGamepadChanged ||
                   (a->kind == mwin_eventInputStateReset && a->window.index1 == 0);
    return SameWindow(a->window, b->window) &&
           (a->kind != mwin_eventMonitorChanged ||
            (a->data.monitor.index1 == b->data.monitor.index1 &&
             a->data.monitor.generation == b->data.monitor.generation)) &&
           (!gamepad || SameGamepad(a->data.gamepad, b->data.gamepad));
}

// Appends a record; false when the ring is full.
MWIN_NODISCARD static bool Append(mwinContext* context, mwinRing* ring, const mwinEvent* event)
{
    int coalesce = CoalesceClass(event->kind);
    for (uint32_t i = 0; coalesce != 0 && i < ring->count; i++)
    {
        const mwinEvent* waiting = &ring->events[At(ring, i)];
        if (CoalesceClass(waiting->kind) == coalesce && SameSubject(waiting, event))
        {
            RemoveAt(ring, i);
            break;
        }
    }
    if (ring->count == ring->capacity)
    {
        return false;
    }
    // The stream hands out records by their sequence, so it only grows.
    MWIN_ASSERT(ring->count == 0 || ring->sequences[At(ring, ring->count - 1)] < context->sequence);
    uint32_t slot = At(ring, ring->count);
    ring->events[slot] = *event;
    ring->events[slot].sampleCount = 1;
    ring->sequences[slot] = context->sequence++;
    ring->count += 1;
    return true;
}

// The window state a notification reports.
static void Apply(mwinWindowState* state, const mwinEvent* event)
{
    switch (event->kind)
    {
    case mwin_eventWindowCreated:
        state->created = true;
        state->surfaceGeneration += 1;
        break;
    case mwin_eventResized:
        state->size = event->data.size;
        break;
    case mwin_eventPixelSizeChanged:
        state->pixelSize = event->data.pixelSize;
        break;
    case mwin_eventScaleChanged:
        state->scale = event->data.scale.scale;
        break;
    case mwin_eventMoved:
        state->position = event->data.position;
        break;
    case mwin_eventModeChanged:
        state->mode = event->data.mode;
        break;
    case mwin_eventFocusGained:
    case mwin_eventFocusLost:
        state->focused = event->kind == mwin_eventFocusGained;
        break;
    case mwin_eventOccluded:
    case mwin_eventRevealed:
        state->occluded = event->kind == mwin_eventOccluded;
        break;
    case mwin_eventShown:
    case mwin_eventHidden:
        state->visible = event->kind == mwin_eventShown;
        break;
    case mwin_eventSurfaceLost:
        state->surfaceLost = true;
        break;
    case mwin_eventSurfaceRestored:
        state->surfaceLost = false;
        state->surfaceGeneration += 1;
        break;
    case mwin_eventDisplayChanged:
        state->monitor = event->data.monitor;
        break;
    case mwin_eventSafeAreaChanged:
        state->safeArea = event->data.insets;
        break;
    case mwin_eventVirtualKeyboardChanged:
        state->virtualKeyboard = event->data.rect;
        break;
    case mwin_eventImePreedit:
        state->composing = event->data.preedit.length > 0;
        break;
    default:
        break;
    }
}

// Whether two input records are of one kind, so one can absorb the other.
MWIN_NODISCARD static bool SameKind(const mwinEvent* a, const mwinEvent* b)
{
    const mwinGamepadAxisEvent* axis = &a->data.gamepadAxis;
    return a->kind == b->kind &&
           (a->kind != mwin_eventTouchMoved || a->data.touch.id == b->data.touch.id) &&
           (a->kind != mwin_eventGamepadAxisMoved ||
            (SameGamepad(axis->gamepad, b->data.gamepadAxis.gamepad) &&
             axis->axis == b->data.gamepadAxis.axis && axis->raw == b->data.gamepadAxis.raw));
}

// Merges a record into the newest waiting one of its kind: the newer
// position wins, deltas and wheel turns add up. False when there is none.
MWIN_NODISCARD static bool Merge(mwinRing* ring, const mwinEvent* event)
{
    for (uint32_t i = ring->count; i > 0; i--)
    {
        mwinEvent* waiting = &ring->events[At(ring, i - 1)];
        if (!SameKind(waiting, event))
        {
            continue;
        }
        uint16_t samples = waiting->sampleCount;
        mwinEvent merged = *event;
        if (event->kind == mwin_eventRawPointerDelta)
        {
            merged.data.delta.x += waiting->data.delta.x;
            merged.data.delta.y += waiting->data.delta.y;
        }
        else if (event->kind == mwin_eventWheel)
        {
            merged.data.wheel.x += waiting->data.wheel.x;
            merged.data.wheel.y += waiting->data.wheel.y;
        }
        *waiting = merged;
        waiting->sampleCount = samples < UINT16_MAX ? (uint16_t)(samples + 1) : samples;
        return true;
    }
    return false;
}

// Posts a window's reset, which also ends its composition: the record
// lost may have been a composition, and the program drops the one it
// shows.
static void PostReset(mwinContext* context, uint32_t slot, uint64_t timeNs)
{
    context->windows[slot].state.composing = false;
    mwinEvent reset = {0};
    reset.kind = mwin_eventInputStateReset;
    reset.window = mwinWindowIdOf(context, slot);
    reset.timeNs = timeNs;
    // A reset replaces one still waiting, so it always has room.
    [[maybe_unused]] bool added =
        Append(context, &context->windows[slot].rings[mwin_classNotification], &reset);
    MWIN_ASSERT(added);
}

// Whether a composition's segments can be read: at most
// MWIN_MAX_PREEDIT_SEGMENTS, and somewhere when there are any. Its
// offsets are fitted to its text afterwards (preedit_fit.h).
MWIN_NODISCARD static bool AreSegmentsReadable(const mwinPreeditEvent* preedit)
{
    return preedit->segmentCount <= MWIN_MAX_PREEDIT_SEGMENTS &&
           (preedit->segments != nullptr || preedit->segmentCount == 0);
}

// Moves a record's text, and a composition's segments before it, into
// the window's storage, without the control characters an input method
// or a browser may hand; false when the record is lost, or is text with
// nothing left. The text is validated here once more, though
// backends repair what they receive.
MWIN_NODISCARD static bool TakeText(mwinContext* context, uint32_t slot, mwinEvent* record)
{
    const char* text = record->data.text.text;
    size_t length = record->data.text.length;
    bool preedit = record->kind == mwin_eventImePreedit;
    uint32_t segments = preedit ? record->data.preedit.segmentCount : 0;
    if ((text == nullptr && length != 0) || muniValidateUtf8(text, length).status != muni_success ||
        (preedit && !AreSegmentsReadable(&record->data.preedit)))
    {
        return false;
    }
    size_t kept = mwinKeptTextBytes(text, length);
    if (!preedit && kept == 0)
    {
        return false;
    }
    size_t segmentBytes = segments * sizeof(mwinPreeditSegment);
    if (kept + segmentBytes == 0)
    {
        record->data.text.text = "";
        record->data.text.length = 0;
        if (preedit)
        {
            mwinFitPreedit(&record->data.preedit, nullptr);
        }
        return true;
    }
    // Text past what a ring's sizes can name finds no room, as text past
    // the ring's own room does.
    unsigned char* block =
        kept <= UINT32_MAX - segmentBytes
            ? mwinReserveText(&context->windows[slot].text, (uint32_t)(segmentBytes + kept),
                              alignof(mwinPreeditSegment))
            : nullptr;
    if (block == nullptr)
    {
        PostReset(context, slot, record->timeNs);
        return false;
    }
    if (segments > 0)
    {
        memcpy(block, record->data.preedit.segments, segmentBytes);
        record->data.preedit.segments = (const mwinPreeditSegment*)block;
    }
    mwinCopyKeptText((char*)block + segmentBytes, text, length,
                     preedit ? &record->data.preedit : nullptr, (mwinPreeditSegment*)block);
    record->data.text.text = (const char*)block + segmentBytes;
    record->data.text.length = kept;
    if (preedit)
    {
        mwinFitPreedit(&record->data.preedit, (mwinPreeditSegment*)block);
    }
    return true;
}

// Whether a key record goes, because a composition consumes its key: a
// character key that goes down while one runs, and its release.
MWIN_NODISCARD static bool Consumed(mwinWindow* window, const mwinEvent* record)
{
    if ((record->kind != mwin_eventKeyDown && record->kind != mwin_eventKeyUp) ||
        (uint32_t)record->data.key.code >= 8 * sizeof(window->consumedKeys))
    {
        return false;
    }
    uint8_t bit = (uint8_t)(1u << (record->data.key.code & 7u));
    uint8_t* held = &window->consumedKeys[record->data.key.code >> 3];
    if (record->kind == mwin_eventKeyUp)
    {
        bool consumed = (*held & bit) != 0;
        *held = (uint8_t)(*held & ~bit);
        return consumed;
    }
    mwinKey key = record->data.key.key;
    if (window->imeComposing && key != 0 && key < MWIN_KEY_NAMED)
    {
        *held = (uint8_t)(*held | bit);
        return true;
    }
    return false;
}

// Posts a piece of a text record, if it holds any bytes.
static void PostPiece(mwinContext* context, uint32_t slot, const mwinEvent* record, size_t start,
                      size_t end)
{
    if (end > start)
    {
        mwinEvent piece = *record;
        piece.data.text = (mwinTextEvent){record->data.text.text + start, end - start};
        mwinPost(context, slot, &piece);
    }
}

// Posts a named key's press and release.
static void PostTap(mwinContext* context, uint32_t slot, uint64_t timeNs, mwinKeyCode code)
{
    mwinEvent key = {.kind = mwin_eventKeyDown, .timeNs = timeNs};
    key.data.key = (mwinKeyEvent){code, 0, MWIN_KEY_NAMED | code, false};
    mwinPost(context, slot, &key);
    key.kind = mwin_eventKeyUp;
    mwinPost(context, slot, &key);
}

// Posts committed text that holds a tab, a line feed or a carriage
// return as the text around them and the Tab or Enter key's press and
// release (a carriage return and line feed one Enter), as an input
// method that commits them means them; false when it holds none, or is
// not well formed, for TakeText to refuse. Keys never type them: the
// backends drop control characters from what a key types.
MWIN_NODISCARD static bool PostTyped(mwinContext* context, uint32_t slot, const mwinEvent* record)
{
    const char* text = record->data.text.text;
    size_t length = record->data.text.length;
    if (record->kind != mwin_eventTextInput || text == nullptr ||
        (memchr(text, '\t', length) == nullptr && memchr(text, '\n', length) == nullptr &&
         memchr(text, '\r', length) == nullptr) ||
        muniValidateUtf8(text, length).status != muni_success)
    {
        return false;
    }
    size_t start = 0;
    for (size_t i = 0; i < length; i++)
    {
        if (text[i] != '\t' && text[i] != '\n' && text[i] != '\r')
        {
            continue;
        }
        PostPiece(context, slot, record, start, i);
        if (text[i] != '\n' || i == 0 || text[i - 1] != '\r')
        {
            PostTap(context, slot, record->timeNs, text[i] == '\t' ? mwin_codeTab : mwin_codeEnter);
        }
        start = i + 1;
    }
    PostPiece(context, slot, record, start, length);
    return true;
}

void mwinPost(mwinContext* context, uint32_t slot, const mwinEvent* event)
{
    MWIN_ASSERT(slot < context->limits.windows);
    mwinWindow* window = &context->windows[slot];
    if (window->status != mwin_slotLive || PostTyped(context, slot, event))
    {
        return;
    }
    mwinEvent record = *event;
    record.window = mwinWindowIdOf(context, slot);
    if (record.kind == mwin_eventImePreedit || record.kind == mwin_eventFocusLost)
    {
        // The input method goes on composing whether or not the program
        // gets its composition.
        window->imeComposing =
            record.kind == mwin_eventImePreedit && record.data.preedit.length > 0;
    }
    bool text = record.kind == mwin_eventTextInput || record.kind == mwin_eventImePreedit;
    if ((text && !TakeText(context, slot, &record)) || Consumed(window, &record))
    {
        return;
    }
    Apply(&window->state, &record);
    int kind = ClassOf(record.kind);
    mwinRing* ring = kind == ClassCritical ? &context->critical : &window->rings[kind];
    bool added = Append(context, ring, &record) ||
                 ((kind == mwin_classMotion || kind == mwin_classRaw || kind == mwin_classWheel) &&
                  Merge(ring, &record));
    if (!added || record.kind == mwin_eventFocusLost)
    {
        PostReset(context, slot, record.timeNs);
    }
}

void mwinPostGlobal(mwinContext* context, const mwinEvent* event)
{
    mwinEvent record = *event;
    record.window = (mwinWindowId){0};
    bool critical = ClassOf(record.kind) == ClassCritical;
    // Coalescing keeps both rings within their bound.
    (void)Append(context, critical ? &context->critical : &context->global, &record);
    for (uint32_t i = 0; record.kind == mwin_eventSuspending && i < context->limits.windows; i++)
    {
        if (context->windows[i].status == mwin_slotLive)
        {
            PostReset(context, i, record.timeNs);
        }
    }
}

void mwinPostGamepadRecord(mwinContext* context, const mwinEvent* event)
{
    bool axis = event->kind == mwin_eventGamepadAxisMoved;
    mwinRing* ring = &context->gamepadRings[axis ? mwin_padRingAxes : mwin_padRingButtons];
    if (Append(context, ring, event) || (axis && Merge(ring, event)))
    {
        return;
    }
    // The program cannot follow the gamepad from its records: it reads
    // the state again.
    mwinEvent reset = {.kind = mwin_eventInputStateReset, .timeNs = event->timeNs};
    reset.data.gamepad = axis ? event->data.gamepadAxis.gamepad : event->data.gamepadButton.gamepad;
    (void)Append(context, &context->global, &reset);
}

// Frees everything a slot's rings hold but its completions, and queues
// its destroyed record.
void mwinPostDestroyed(mwinContext* context, uint32_t slot, uint64_t timeNs)
{
    mwinWindow* window = &context->windows[slot];
    mwinWindowId id = mwinWindowIdOf(context, slot);
    for (uint32_t i = context->critical.count; i > 0; i--)
    {
        if (SameWindow(context->critical.events[At(&context->critical, i - 1)].window, id))
        {
            RemoveAt(&context->critical, i - 1);
        }
    }
    for (int kind = mwin_classDiscrete; kind < MWIN_CLASSES; kind++)
    {
        window->rings[kind].count = 0;
    }
    mwinDropText(&window->text);
    memset(window->consumedKeys, 0, sizeof(window->consumedKeys));
    window->imeComposing = false;
    // Completions stay: every request is answered, even a cancelled one.
    mwinRing* ring = &window->rings[mwin_classNotification];
    for (uint32_t i = ring->count; i > 0; i--)
    {
        if (ring->events[At(ring, i - 1)].kind != mwin_eventRequestCompleted)
        {
            RemoveAt(ring, i - 1);
        }
    }
    mwinEvent event = {0};
    event.kind = mwin_eventWindowDestroyed;
    event.window = mwinWindowIdOf(context, slot);
    event.timeNs = timeNs;
    // Only completions are left, at most one per request slot, and the
    // ring holds more than the request slots.
    [[maybe_unused]] bool added = Append(context, ring, &event);
    MWIN_ASSERT(added);
}

void mwinBeginPump(mwinContext* context)
{
    for (uint32_t i = 0; i < context->limits.windows; i++)
    {
        mwinReclaimText(&context->windows[i].text);
    }
}

// The ring holding the next record of the stream, or NULL: the critical
// ring's first, else the oldest of all others. windowOut receives the
// window whose ring it is, or NULL.
static mwinRing* FindOldest(mwinContext* context, mwinWindow** windowOut)
{
    *windowOut = nullptr;
    if (context->critical.count > 0)
    {
        return &context->critical;
    }
    mwinRing* oldest = context->global.count > 0 ? &context->global : nullptr;
    uint64_t oldestSequence = oldest != nullptr ? oldest->sequences[oldest->head] : UINT64_MAX;
    for (int kind = mwin_padRingButtons; kind <= mwin_padRingAxes; kind++)
    {
        mwinRing* ring = &context->gamepadRings[kind];
        if (ring->count > 0 && ring->sequences[ring->head] < oldestSequence)
        {
            oldest = ring;
            oldestSequence = ring->sequences[ring->head];
        }
    }
    for (uint32_t i = 0; i < context->limits.windows; i++)
    {
        for (int kind = 0; kind < MWIN_CLASSES; kind++)
        {
            mwinRing* ring = &context->windows[i].rings[kind];
            if (ring->count > 0 && ring->sequences[ring->head] < oldestSequence)
            {
                *windowOut = &context->windows[i];
                oldest = ring;
                oldestSequence = ring->sequences[ring->head];
            }
        }
    }
    return oldest;
}

mwinResult mwinContext_NextEvent(mwinContext* context, mwinEvent* eventOut)
{
    if (mwinIsBusy(context))
    {
        return mwinBusy(context);
    }
    mwinClearOut(eventOut, sizeof *eventOut);
    if (context == nullptr || eventOut == nullptr)
    {
        return mwinMisuse(context);
    }
    mwinWindow* window = nullptr;
    mwinRing* oldest = FindOldest(context, &window);
    if (oldest == nullptr)
    {
        return mwin_empty;
    }
    *eventOut = oldest->events[oldest->head];
    oldest->head = (oldest->head + 1) % oldest->capacity;
    oldest->count -= 1;
    if (window != nullptr &&
        (eventOut->kind == mwin_eventTextInput || eventOut->kind == mwin_eventImePreedit))
    {
        // A composition's segments come before its text.
        const mwinPreeditEvent* preedit = &eventOut->data.preedit;
        bool segments = eventOut->kind == mwin_eventImePreedit && preedit->segmentCount > 0;
        const void* start = segments ? (const void*)preedit->segments : preedit->text;
        if (preedit->length > 0 || segments)
        {
            mwinDrainText(&window->text, start, preedit->text + preedit->length);
        }
    }
    if (window != nullptr && window->status == mwin_slotDestroyed &&
        eventOut->kind == mwin_eventWindowDestroyed)
    {
        // Its completions came before it, so every request slot is free.
        for (uint32_t i = 0; i < context->limits.requestsPerWindow; i++)
        {
            MWIN_ASSERT(window->requests[i].status == mwin_requestFree);
        }
        window->status = mwin_slotFree;
    }
    if (eventOut->kind == mwin_eventRequestCompleted)
    {
        mwinReleaseRequest(context, eventOut->data.completion.request);
    }
    if (eventOut->kind == mwin_eventMonitorRemoved)
    {
        mwinReleaseMonitor(context, eventOut->data.monitor);
    }
    if (eventOut->kind == mwin_eventGamepadRemoved)
    {
        mwinReleaseGamepad(context, eventOut->data.gamepad);
    }
    return mwin_success;
}
