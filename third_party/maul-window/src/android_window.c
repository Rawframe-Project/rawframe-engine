// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Android window (android.h): a program has one, the activity's,
// which the system sizes and shows with the activity. It is created at
// the activity's first native window, which its create request waits
// for; each later native window is a new surface generation, each one
// going a lost surface. Its size in pixels is the native window's, its
// scale the configuration's density over 160. Text input and the
// on-screen keyboard are android_text.c's, the clipboard, addresses and
// keeping awake android_services.c's, file dialogs android_dialog.c's. A second window, sizing,
// placing, restyling, hiding it or setting its mode are unsupported.

#include "android.h"

static void PostType(mwinAndroidPlatform* platform, mwinEventKind type)
{
    mwinEvent event = {.kind = type, .timeNs = mwinAndroidNow()};
    mwinPost(platform->context, (uint32_t)platform->slot, &event);
}

void mwinAndroidReadSize(mwinAndroidPlatform* platform)
{
    mwinAndroidWindow* window = &platform->window;
    if (platform->slot < 0 || !window->created || platform->nativeWindow == nullptr)
    {
        return;
    }
    int32_t width = ANativeWindow_getWidth(platform->nativeWindow);
    int32_t height = ANativeWindow_getHeight(platform->nativeWindow);
    float scale = mwinAndroidScale(platform);
    if (width <= 0 || height <= 0)
    {
        return;
    }
    mwinSize size = {(float)width / scale, (float)height / scale};
    mwinEvent event = {.timeNs = mwinAndroidNow()};
    uint32_t slot = (uint32_t)platform->slot;
    if (scale != window->scale)
    {
        window->scale = scale;
        event.kind = mwin_eventScaleChanged;
        event.data.scale = (mwinScaleChange){scale, size};
        mwinPost(platform->context, slot, &event);
    }
    if ((uint32_t)width != window->width || (uint32_t)height != window->height)
    {
        window->width = (uint32_t)width;
        window->height = (uint32_t)height;
        event.kind = mwin_eventResized;
        event.data.size = size;
        mwinPost(platform->context, slot, &event);
        event.kind = mwin_eventPixelSizeChanged;
        event.data.pixelSize = (mwinPixelSize){(uint32_t)width, (uint32_t)height};
        mwinPost(platform->context, slot, &event);
        // The keyboard's part depends on the size.
        mwinAndroidPostInsets(platform);
    }
}

void mwinAndroidPostFocus(mwinAndroidPlatform* platform)
{
    mwinAndroidWindow* window = &platform->window;
    if (platform->slot < 0 || !window->created || window->focused == platform->focused)
    {
        return;
    }
    window->focused = platform->focused;
    PostType(platform, window->focused ? mwin_eventFocusGained : mwin_eventFocusLost);
}

void mwinAndroidPostOcclusion(mwinAndroidPlatform* platform)
{
    mwinAndroidWindow* window = &platform->window;
    bool occluded = !platform->started;
    if (platform->slot < 0 || !window->created || window->occluded == occluded)
    {
        return;
    }
    window->occluded = occluded;
    PostType(platform, occluded ? mwin_eventOccluded : mwin_eventRevealed);
}

void mwinAndroidSurfaceCame(mwinAndroidPlatform* platform)
{
    mwinAndroidWindow* window = &platform->window;
    if (platform->slot < 0)
    {
        return;
    }
    if (window->created)
    {
        if (window->lost)
        {
            window->lost = false;
            PostType(platform, mwin_eventSurfaceRestored);
            mwinAndroidReadSize(platform);
        }
        return;
    }
    // The first surface makes the window, shown with its activity.
    mwinContext* context = platform->context;
    uint32_t slot = (uint32_t)platform->slot;
    window->created = true;
    PostType(platform, mwin_eventWindowCreated);
    mwinAndroidPostDisplay(platform);
    mwinAndroidReadSize(platform);
    mwinAndroidPostInsets(platform);
    PostType(platform, mwin_eventShown);
    mwinAndroidPostFocus(platform);
    // Made while the activity is stopped, its surface not gone yet.
    mwinAndroidPostOcclusion(platform);
    int32_t request = mwinFindActiveRequest(&context->windows[slot],
                                            context->limits.requestsPerWindow, mwin_requestCreate);
    if (request >= 0)
    {
        mwinComplete(context, slot, (uint32_t)request, mwin_outcomeDone);
    }
}

void mwinAndroidSurfaceWent(mwinAndroidPlatform* platform)
{
    mwinAndroidWindow* window = &platform->window;
    if (platform->slot < 0 || !window->created || window->lost)
    {
        return;
    }
    window->lost = true;
    PostType(platform, mwin_eventSurfaceLost);
}

void mwinAndroidCreateWindow(mwinContext* context, uint32_t slot)
{
    mwinAndroidPlatform* platform = mwinAndroidPlatformOf(context);
    if (platform->slot >= 0)
    {
        int32_t request = mwinFindActiveRequest(
            &context->windows[slot], context->limits.requestsPerWindow, mwin_requestCreate);
        mwinComplete(context, slot, (uint32_t)request, mwin_outcomeUnsupported);
        return;
    }
    platform->slot = (int32_t)slot;
    platform->window = (mwinAndroidWindow){0};
    if (platform->nativeWindow != nullptr)
    {
        mwinAndroidSurfaceCame(platform);
    }
}

void mwinAndroidDestroyWindow(mwinContext* context, uint32_t slot)
{
    mwinAndroidPlatform* platform = mwinAndroidPlatformOf(context);
    if (platform->slot == (int32_t)slot)
    {
        platform->slot = -1;
        platform->window = (mwinAndroidWindow){0};
        mwinAndroidForgetAccessibility(platform);
        // A drop or a dialog still copying goes with the window, however
        // slowly its provider sends.
        mwinAndroidStopDrops(platform);
        mwinAndroidEndDialogCopy(platform);
    }
}

static void ApplyAwake(mwinAndroidPlatform* platform)
{
    // Only given: a flag a new activity has is the program's own.
    if (platform->context->windows[platform->slot].state.awake)
    {
        mwinAndroidApplyAwake(platform, true);
    }
}

// Every kind of request carried out here, and what gives an activity that
// joins the program what the one before it was asked for. The text input's
// state is not among them: a composition ends as the old window loses the
// focus. A kind that is not in the list is unsupported, so that none can be
// added and forgotten here.
typedef struct Carried
{
    mwinRequestKind kind;
    void (*give)(mwinAndroidPlatform* platform);
} Carried;

static const Carried s_carried[] = {
    // The activity's, which goes with it.
    {mwin_requestKeepAwake, ApplyAwake},
    {mwin_requestCursorShape, mwinAndroidApplyCursor},
    {mwin_requestVirtualKeyboard, mwinAndroidApplyKeyboard},
    // Given with the shape.
    {mwin_requestCursorImage, nullptr},
    // The library's, which outlives the activity. The accessibility's view
    // is found once the activity has one, as it starts.
    {mwin_requestVisible, nullptr},
    {mwin_requestTextInput, nullptr},
    {mwin_requestTextInputCaret, nullptr},
    {mwin_requestDeviceMotion, nullptr},
    {mwin_requestAccessibilityRoot, nullptr},
    // Over once answered. A dialog's result comes to the activity that joined.
    {mwin_requestFileDialog, nullptr},
    {mwin_requestClipboardWrite, nullptr},
    {mwin_requestClipboardRead, nullptr},
    {mwin_requestOpenUrl, nullptr},
};

#define CARRIED (sizeof(s_carried) / sizeof(s_carried[0]))

MWIN_NODISCARD static bool IsListed(mwinRequestKind kind)
{
    bool listed = false;
    for (size_t i = 0; i < CARRIED; i++)
    {
        listed = listed || s_carried[i].kind == kind;
    }
    return listed;
}

void mwinAndroidGiveWindow(mwinAndroidPlatform* platform)
{
    for (size_t i = 0; i < CARRIED && platform->slot >= 0; i++)
    {
        if (s_carried[i].give != nullptr)
        {
            s_carried[i].give(platform);
        }
    }
}

// A request carried out: its outcome, or -1 when it is answered later.
static int CarryOut(mwinAndroidPlatform* platform, uint32_t slot, uint32_t index)
{
    const mwinRequest* request = &platform->context->windows[slot].requests[index];
    if (!IsListed(request->kind))
    {
        return mwin_outcomeUnsupported;
    }
    switch (request->kind)
    {
    case mwin_requestVisible:
        // The window shows with its activity: asking it to show is done.
        return request->value.visible ? mwin_outcomeDone : mwin_outcomeUnsupported;
    case mwin_requestTextInput:
        return mwinAndroidSetTextInput(platform, request->value.textInput);
    case mwin_requestTextInputCaret:
        return mwinAndroidSetTextCaret(platform, request->value.caret);
    case mwin_requestFileDialog:
        return mwinAndroidAskDialog(platform, slot, index);
    case mwin_requestClipboardWrite:
        return mwinAndroidWriteClipboard(platform);
    case mwin_requestClipboardRead:
        return mwinAndroidReadClipboard(platform);
    case mwin_requestOpenUrl:
        return mwinAndroidOpenUrl(platform, request);
    case mwin_requestKeepAwake:
        mwinAndroidApplyAwake(platform, request->value.awake);
        return mwin_outcomeDone;
    case mwin_requestDeviceMotion:
        // The pump starts and stops the sensors from the windows' state.
        return mwinAndroidSetDeviceMotion(platform, request->value.deviceMotion);
    case mwin_requestVirtualKeyboard:
        // The purpose in the low bits, the high bit set to show.
        return mwinAndroidSetKeyboard(platform, (request->value.code & 0x80u) != 0,
                                      (mwinInputPurpose)(request->value.code & 0x7Fu));
    case mwin_requestAccessibilityRoot:
        return mwinAndroidSetAccessibilityRoot(platform, request->value.root);
    case mwin_requestCursorShape:
        return mwinAndroidSetCursorShape(platform, request->value.code);
    case mwin_requestCursorImage:
        return mwinAndroidSetCursorImage(platform, request->value.cursor);
    default:
        return mwin_outcomeUnsupported;
    }
}

void mwinAndroidSubmit(mwinContext* context, uint32_t slot, uint32_t request)
{
    int outcome = CarryOut(mwinAndroidPlatformOf(context), slot, request);
    if (outcome >= 0)
    {
        mwinComplete(context, slot, request, (mwinOutcome)outcome);
    }
}
