// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Cursors over X11 windows.

#include "x11_cursor.h"

#include "allocator.h"
#include "cursor.h"
#include "x11_reply.h"

// Each shape's names in cursor themes: the CSS name, then the X11 name,
// which the core cursor font also has.
static const struct
{
    const char* name;
    const char* legacy;
} s_shapes[] = {
    {"default", "left_ptr"},
    {"text", "xterm"},
    {"pointer", "hand2"},
    {"crosshair", "crosshair"},
    {"move", "fleur"},
    {"ew-resize", "sb_h_double_arrow"},
    {"ns-resize", "sb_v_double_arrow"},
    {"nesw-resize", "fd_double_arrow"},
    {"nwse-resize", "bd_double_arrow"},
    {"not-allowed", "crossed_circle"},
    {"wait", "watch"},
    {"progress", "left_ptr_watch"},
};

void mwinX11StartCursors(mwinX11Platform* platform)
{
    const mwinX11Api* api = &platform->api;
    mwinX11Cursors* cursors = &platform->cursors;
    // An empty cursor: one pixel of a one-bit pixmap, masked out.
    xcb_pixmap_t pixmap = api->generateId(platform->connection);
    api->createPixmap(platform->connection, 1, pixmap, platform->screen->root, 1, 1);
    cursors->blank = api->generateId(platform->connection);
    api->createCursor(platform->connection, cursors->blank, pixmap, pixmap, 0, 0, 0, 0, 0, 0, 0, 0);
    api->freePixmap(platform->connection, pixmap);
    if (api->cursorLibrary != nullptr &&
        api->cursorContextNew(platform->connection, platform->screen, &cursors->context) < 0)
    {
        cursors->context = nullptr;
    }
}

void mwinX11StopCursors(mwinX11Platform* platform)
{
    const mwinX11Api* api = &platform->api;
    mwinX11Cursors* cursors = &platform->cursors;
    for (size_t i = 0; i < sizeof(cursors->shapes) / sizeof(cursors->shapes[0]); i++)
    {
        if (cursors->shapes[i] != XCB_CURSOR_NONE)
        {
            api->freeCursor(platform->connection, cursors->shapes[i]);
        }
    }
    if (cursors->blank != XCB_CURSOR_NONE)
    {
        api->freeCursor(platform->connection, cursors->blank);
    }
    if (cursors->context != nullptr)
    {
        api->cursorContextFree(cursors->context);
    }
    *cursors = (mwinX11Cursors){0};
}

MWIN_NODISCARD static bool IsHidden(mwinCursorMode mode)
{
    return mode == mwin_cursorHidden || mode == mwin_cursorConfinedHidden ||
           mode == mwin_cursorCaptured;
}

// The cursor of a shape, loaded once; none (the root window's) for the
// default shape or one the theme lacks.
static xcb_cursor_t ShapeCursor(mwinX11Platform* platform, mwinCursorShape shape)
{
    mwinX11Cursors* cursors = &platform->cursors;
    const mwinX11Api* api = &platform->api;
    if (shape == mwin_shapeDefault || cursors->context == nullptr)
    {
        return XCB_CURSOR_NONE;
    }
    if (cursors->shapes[shape] == XCB_CURSOR_NONE)
    {
        cursors->shapes[shape] = api->cursorLoad(cursors->context, s_shapes[shape].name);
    }
    if (cursors->shapes[shape] == XCB_CURSOR_NONE)
    {
        cursors->shapes[shape] = api->cursorLoad(cursors->context, s_shapes[shape].legacy);
    }
    return cursors->shapes[shape];
}

// Whether a picture format is 32-bit ARGB, 8 bits a channel.
MWIN_NODISCARD static bool IsArgb(const xcb_render_pictforminfo_t* info)
{
    const xcb_render_directformat_t* direct = &info->direct;
    return info->type == XCB_RENDER_PICT_TYPE_DIRECT && info->depth == 32 &&
           direct->alpha_shift == 24 && direct->alpha_mask == 0xFF && direct->red_shift == 16 &&
           direct->red_mask == 0xFF && direct->green_shift == 8 && direct->green_mask == 0xFF &&
           direct->blue_shift == 0 && direct->blue_mask == 0xFF;
}

// RENDER's ARGB format, looked up once; 0 without RENDER or the format.
static xcb_render_pictformat_t ArgbFormat(mwinX11Platform* platform)
{
    mwinX11Cursors* cursors = &platform->cursors;
    const mwinX11Api* api = &platform->api;
    if (cursors->formatSought || api->renderLibrary == nullptr)
    {
        return cursors->format;
    }
    cursors->formatSought = true;
    const xcb_query_extension_reply_t* extension =
        api->getExtensionData(platform->connection, api->renderId);
    if (extension == nullptr || extension->present == 0)
    {
        return 0;
    }
    xcb_render_query_pict_formats_reply_t* reply = mwinX11CheckFormats(
        api, api->renderQueryFormatsReply(platform->connection,
                                          api->renderQueryFormats(platform->connection), nullptr));
    if (reply != nullptr)
    {
        const xcb_render_pictforminfo_t* formats = api->renderFormats(reply);
        int count = api->renderFormatsLength(reply);
        for (int i = 0; i < count && cursors->format == 0; i++)
        {
            cursors->format = IsArgb(&formats[i]) ? formats[i].id : 0;
        }
        mwinReleaseSystemMemory(reply);
    }
    return cursors->format;
}

static uint8_t Premultiply(uint8_t channel, uint8_t alpha)
{
    return (uint8_t)(((uint32_t)channel * alpha + 127) / 255);
}

// The X server's cursor of an image: its pixels premultiplied, in the
// server's byte order, on a 32-bit pixmap made a picture.
static xcb_cursor_t MakeCursor(mwinX11Platform* platform, const mwinCursor* cursor, uint32_t image)
{
    const mwinX11Api* api = &platform->api;
    xcb_connection_t* connection = platform->connection;
    const mwinIconCopyImage* source = &cursor->images->images[image];
    uint32_t size = source->width * source->height * 4;
    uint8_t* pixels = mwinAllocate(&platform->context->allocator, size, 4);
    if (pixels == nullptr)
    {
        return XCB_CURSOR_NONE;
    }
    bool mostFirst = api->getSetup(connection)->image_byte_order == XCB_IMAGE_ORDER_MSB_FIRST;
    for (uint32_t i = 0; i < size; i += 4)
    {
        const uint8_t* rgba = &source->pixels[i];
        uint8_t argb[4] = {rgba[3], Premultiply(rgba[0], rgba[3]), Premultiply(rgba[1], rgba[3]),
                           Premultiply(rgba[2], rgba[3])};
        for (uint32_t c = 0; c < 4; c++)
        {
            pixels[i + (mostFirst ? c : 3 - c)] = argb[c];
        }
    }
    uint16_t width = (uint16_t)source->width;
    uint16_t height = (uint16_t)source->height;
    xcb_pixmap_t pixmap = api->generateId(connection);
    api->createPixmap(connection, 32, pixmap, platform->screen->root, width, height);
    xcb_gcontext_t gc = api->generateId(connection);
    api->createGc(connection, gc, pixmap, 0, nullptr);
    // At most 128 by 128 pixels: 64 KiB, under the core request limit.
    api->putImage(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, pixmap, gc, width, height, 0, 0, 0, 32,
                  size, pixels);
    api->freeGc(connection, gc);
    mwinRelease(&platform->context->allocator, pixels, size, 4);
    xcb_render_picture_t picture = api->generateId(connection);
    api->renderCreatePicture(connection, picture, pixmap, platform->cursors.format, 0, nullptr);
    uint32_t x = 0;
    uint32_t y = 0;
    mwinCursorHotspotOf(cursor, image, &x, &y);
    xcb_cursor_t made = api->generateId(connection);
    api->renderCreateCursor(connection, made, picture, (uint16_t)x, (uint16_t)y);
    api->renderFreePicture(connection, picture);
    api->freePixmap(connection, pixmap);
    return made;
}

// The cursor made from images the window shows, made for the scale the
// first time; none when the window shows a shape.
static xcb_cursor_t ImageCursor(mwinX11Platform* platform, const mwinX11Window* window)
{
    mwinCursor* cursor = mwinFindCursor(platform->context, window->cursorImage);
    if (cursor == nullptr)
    {
        return XCB_CURSOR_NONE;
    }
    uint32_t image = mwinCursorImageFor(cursor, platform->scale);
    if (cursor->nativeId[image] == XCB_CURSOR_NONE)
    {
        cursor->nativeId[image] = MakeCursor(platform, cursor, image);
    }
    return cursor->nativeId[image];
}

// Sets the cursor the window's mode, shape or image call for.
static void Apply(mwinX11Platform* platform, const mwinX11Window* window)
{
    xcb_cursor_t image = ImageCursor(platform, window);
    xcb_cursor_t cursor = IsHidden(window->cursorMode) ? platform->cursors.blank
                          : image != XCB_CURSOR_NONE   ? image
                                                       : ShapeCursor(platform, window->cursorShape);
    platform->api.changeWindowAttributes(platform->connection, window->window, XCB_CW_CURSOR,
                                         &cursor);
}

// Grabs the pointer into the window, or lets it go.
static void Confine(mwinX11Platform* platform, mwinX11Window* window, bool confined)
{
    const mwinX11Api* api = &platform->api;
    if (!confined)
    {
        if (window->confined)
        {
            api->ungrabPointer(platform->connection, XCB_CURRENT_TIME);
        }
        window->confined = false;
        return;
    }
    const uint16_t events = XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
                            XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_ENTER_WINDOW |
                            XCB_EVENT_MASK_LEAVE_WINDOW;
    xcb_grab_pointer_reply_t* reply = api->grabPointerReply(
        platform->connection,
        api->grabPointer(platform->connection, 1, window->window, events, XCB_GRAB_MODE_ASYNC,
                         XCB_GRAB_MODE_ASYNC, window->window, XCB_CURSOR_NONE, XCB_CURRENT_TIME),
        nullptr);
    // A window that is not viewable cannot hold the grab; its next focus
    // tries again.
    window->confined = reply != nullptr && reply->status == XCB_GRAB_STATUS_SUCCESS;
    mwinReleaseSystemMemory(reply);
}

MWIN_NODISCARD static bool IsConfined(mwinCursorMode mode)
{
    return mode == mwin_cursorConfined || mode == mwin_cursorConfinedHidden ||
           mode == mwin_cursorCaptured;
}

void mwinX11FollowRawMotion(mwinX11Platform* platform)
{
    bool wanted = false;
    for (uint32_t i = 0; i < platform->context->limits.windows; i++)
    {
        const mwinX11Window* window = &platform->windows[i];
        wanted = wanted ||
                 (window->window != XCB_WINDOW_NONE && window->cursorMode == mwin_cursorCaptured);
    }
    if (platform->xinputOpcode == 0 || wanted == platform->rawMotion)
    {
        return;
    }
    platform->rawMotion = wanted;
    const struct
    {
        xcb_input_event_mask_t head;
        uint32_t mask;
    } select = {{XCB_INPUT_DEVICE_ALL_MASTER, 1}, wanted ? XCB_INPUT_XI_EVENT_MASK_RAW_MOTION : 0u};
    platform->api.xiSelectEvents(platform->connection, platform->screen->root, 1, &select.head);
}

mwinOutcome mwinX11SetCursorMode(mwinX11Platform* platform, uint32_t slot, mwinCursorMode mode)
{
    if (mode == mwin_cursorCaptured && platform->xinputOpcode == 0)
    {
        return mwin_outcomeUnsupported;
    }
    mwinX11Window* window = &platform->windows[slot];
    window->cursorMode = mode;
    mwinX11FollowRawMotion(platform);
    Apply(platform, window);
    bool focused = platform->context->windows[slot].state.focused;
    Confine(platform, window, IsConfined(mode) && focused);
    if (mode == mwin_cursorCaptured && focused)
    {
        // Kept in the middle, the pointer never meets an edge.
        platform->api.warpPointer(platform->connection, XCB_NONE, window->window, 0, 0, 0, 0,
                                  (int16_t)(window->width / 2), (int16_t)(window->height / 2));
    }
    return mwin_outcomeDone;
}

mwinOutcome mwinX11SetCursorShape(mwinX11Platform* platform, uint32_t slot, mwinCursorShape shape)
{
    if (shape != mwin_shapeDefault && platform->cursors.context == nullptr)
    {
        return mwin_outcomeUnsupported;
    }
    mwinX11Window* window = &platform->windows[slot];
    window->cursorShape = shape;
    window->cursorImage = (mwinCursorId){0};
    Apply(platform, window);
    return mwin_outcomeDone;
}

mwinOutcome mwinX11SetCursorImage(mwinX11Platform* platform, uint32_t slot, mwinCursorId cursor)
{
    if (ArgbFormat(platform) == 0)
    {
        return mwin_outcomeUnsupported;
    }
    mwinX11Window* window = &platform->windows[slot];
    window->cursorImage = cursor;
    Apply(platform, window);
    return mwin_outcomeDone;
}

void mwinX11ReleaseCursor(mwinContext* context, uint32_t slot)
{
    // Its windows show the default shape from here.
    mwinX11Platform* platform = context->backendData;
    for (uint32_t i = 0; i < context->limits.windows; i++)
    {
        mwinX11Window* window = &platform->windows[i];
        if (window->window != XCB_WINDOW_NONE && window->cursorImage.index1 == slot + 1)
        {
            window->cursorShape = mwin_shapeDefault;
            window->cursorImage = (mwinCursorId){0};
            Apply(platform, window);
        }
    }
    mwinCursor* cursor = &context->cursors[slot];
    for (uint32_t i = 0; i < MWIN_MAX_CURSOR_IMAGES; i++)
    {
        if (cursor->nativeId[i] != XCB_CURSOR_NONE)
        {
            platform->api.freeCursor(platform->connection, cursor->nativeId[i]);
            cursor->nativeId[i] = XCB_CURSOR_NONE;
        }
    }
}

void mwinX11CursorFocus(mwinX11Platform* platform, uint32_t slot, bool focused)
{
    mwinX11Window* window = &platform->windows[slot];
    if (IsConfined(window->cursorMode))
    {
        Confine(platform, window, focused);
    }
}
