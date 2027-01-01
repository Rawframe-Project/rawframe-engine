// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Input methods, the on-screen keyboard and the window's insets on
// Android (android.h), through the library's Java activity, whose
// native methods the backend registers at its start.
//
// - The activity's view is what input methods type into, whatever the
//   program asked: committed text comes as text, a newline and a tab as
//   the Enter and Tab keys' press and release (a carriage return and
//   line feed as one Enter), as on iOS; a composition
//   is told while the window accepts text, and dropped (the input method
//   started again) when it stops. A deletion outside a composition and
//   the keys an input method sends come as keys.
// - The on-screen keyboard shows while the program asks for it, its
//   purpose setting the input type; nothing is corrected, capitalized or
//   completed. The caret's place is not told to the input method.
// - The window is drawn behind the system's bars: its safe area is the
//   bars' and cutouts' insets, and the part the keyboard covers its
//   input method inset at the bottom, both in logical units, told as
//   they change and when the window is made.

#include "allocator.h"
#include "android.h"
#include "utf8.h"

#include "maul-unicode/encoding.h"

// The running program, while it has a window; else null.
static mwinAndroidPlatform* Accepting(jlong program)
{
    mwinAndroidPlatform* platform = mwinAndroidProgramOf(program);
    return platform != nullptr && platform->slot >= 0 && platform->window.created ? platform
                                                                                  : nullptr;
}

static void PostEvent(mwinAndroidPlatform* platform, mwinEvent* event)
{
    event->timeNs = mwinAndroidNow();
    mwinPost(platform->context, (uint32_t)platform->slot, event);
}

char* mwinAndroidBytesOf(const mwinAndroidPlatform* platform, JNIEnv* env, jstring text,
                         size_t* sizeOut)
{
    const mwinAllocator* allocator = &platform->context->allocator;
    jsize count = (*env)->GetStringLength(env, text);
    const jchar* units = count > 0 ? (*env)->GetStringChars(env, text, nullptr) : nullptr;
    if (units == nullptr)
    {
        return nullptr;
    }
    size_t size = 0;
    (void)muniConvertUtf16ToUtf8(units, (size_t)count, muni_convertReplace, nullptr, 0, &size);
    char* bytes = size > 0 && size <= UINT32_MAX ? mwinAllocate(allocator, size, 1) : nullptr;
    if (bytes != nullptr)
    {
        (void)muniConvertUtf16ToUtf8(units, (size_t)count, muni_convertReplace, bytes, size,
                                     sizeOut);
    }
    (*env)->ReleaseStringChars(env, text, units);
    return bytes;
}

// An input method's text as UTF-8 in the platform's buffer, the offsets
// given in its UTF-16 units turned to bytes: false when it does not fit
// the buffer, and the program is then told to read its text state again,
// as it cannot follow from the records.
MWIN_NODISCARD static bool ImeText(mwinAndroidPlatform* platform, JNIEnv* env, jstring text,
                                   size_t* lengthOut, int32_t* offsets, size_t offsetCount)
{
    size_t capacity = platform->context->limits.textBytesPerWindow;
    jsize count = text != nullptr ? (*env)->GetStringLength(env, text) : 0;
    *lengthOut = 0;
    // Each unit is at least a byte of UTF-8: text past the buffer is not
    // read.
    const jchar* units = count > 0 && (size_t)count <= capacity
                             ? (*env)->GetStringChars(env, text, nullptr)
                             : nullptr;
    bool fits = count == 0 || units != nullptr;
    if (units != nullptr)
    {
        fits = muniConvertUtf16ToUtf8(units, (size_t)count, muni_convertReplace, platform->imeText,
                                      capacity, lengthOut)
                   .status == muni_success;
        (*env)->ReleaseStringChars(env, text, units);
    }
    if (!fits)
    {
        *lengthOut = 0;
        mwinEvent reset = {.kind = mwin_eventInputStateReset};
        PostEvent(platform, &reset);
        return false;
    }
    for (size_t i = 0; i < offsetCount; i++)
    {
        size_t taken = offsets[i] < 0 ? 0 : (size_t)offsets[i];
        offsets[i] = (int32_t)mwinBytesBefore(platform->imeText, *lengthOut, muni_unitUtf16, taken);
    }
    return true;
}

static void Tap(mwinAndroidPlatform* platform, int32_t keyCode)
{
    mwinAndroidKey key = {.keyCode = keyCode, .device = -1, .timeNs = mwinAndroidNow()};
    key.action = AKEY_EVENT_ACTION_DOWN;
    (void)mwinAndroidKeyEvent(platform, &key);
    key.action = AKEY_EVENT_ACTION_UP;
    (void)mwinAndroidKeyEvent(platform, &key);
}

static void PostText(mwinAndroidPlatform* platform, const char* bytes, size_t length)
{
    if (length > 0)
    {
        mwinEvent event = {.kind = mwin_eventTextInput};
        event.data.text = (mwinTextEvent){bytes, (uint32_t)length};
        PostEvent(platform, &event);
    }
}

static void JNICALL Commit(JNIEnv* env, jclass type, jlong program, jstring text)
{
    (void)type;
    mwinAndroidPlatform* platform = Accepting(program);
    size_t size = 0;
    if (platform == nullptr || !ImeText(platform, env, text, &size, nullptr, 0) || size == 0)
    {
        return;
    }
    const char* bytes = platform->imeText;
    size_t start = 0;
    for (size_t i = 0; i < size; i++)
    {
        if (bytes[i] == '\n' || bytes[i] == '\r' || bytes[i] == '\t')
        {
            PostText(platform, bytes + start, i - start);
            // A carriage return and line feed is one Enter.
            if (bytes[i] != '\n' || i == 0 || bytes[i - 1] != '\r')
            {
                Tap(platform, bytes[i] == '\t' ? AKEYCODE_TAB : AKEYCODE_ENTER);
            }
            start = i + 1;
        }
    }
    PostText(platform, bytes + start, size - start);
}

static void EndPreedit(mwinAndroidPlatform* platform)
{
    if (!platform->context->windows[platform->slot].imeComposing)
    {
        return;
    }
    mwinEvent end = {.kind = mwin_eventImePreedit};
    end.data.preedit.caret = -1;
    PostEvent(platform, &end);
}

static void JNICALL Compose(JNIEnv* env, jclass type, jlong program, jstring text, jint start,
                            jint end)
{
    (void)type;
    mwinAndroidPlatform* platform = Accepting(program);
    if (platform == nullptr || !platform->window.textInput)
    {
        return;
    }
    int32_t offsets[2] = {start, end};
    size_t size = 0;
    if (!ImeText(platform, env, text, &size, offsets, 2) || size == 0)
    {
        EndPreedit(platform);
        return;
    }
    mwinPreeditSegment segment = {0, (uint32_t)size, mwin_preeditUnderline};
    mwinEvent event = {.kind = mwin_eventImePreedit};
    event.data.preedit = (mwinPreeditEvent){
        .text = platform->imeText,
        .length = (uint32_t)size,
        .caret = offsets[1],
        .selectionStart = (uint32_t)offsets[0],
        .selectionEnd = (uint32_t)offsets[1],
        .segments = &segment,
        .segmentCount = 1,
    };
    PostEvent(platform, &event);
}

static void JNICALL Key(JNIEnv* env, jclass type, jlong program, jint action, jint code, jint meta,
                        jint device)
{
    (void)env;
    (void)type;
    mwinAndroidPlatform* platform = Accepting(program);
    if (platform != nullptr)
    {
        mwinAndroidKey key = {.action = action,
                              .keyCode = code,
                              .meta = meta,
                              .device = device,
                              .timeNs = mwinAndroidNow()};
        (void)mwinAndroidKeyEvent(platform, &key);
    }
}

MWIN_NODISCARD static bool SameInsets(mwinInsets a, mwinInsets b)
{
    return a.top == b.top && a.right == b.right && a.bottom == b.bottom && a.left == b.left;
}

MWIN_NODISCARD static bool SameRect(mwinRect a, mwinRect b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

void mwinAndroidPostInsets(mwinAndroidPlatform* platform)
{
    mwinAndroidWindow* window = &platform->window;
    if (platform->slot < 0 || !window->created || window->scale <= 0.0f)
    {
        return;
    }
    const mwinAndroidInsets* insets = &platform->insets;
    float scale = window->scale;
    mwinInsets safe = {(float)insets->top / scale, (float)insets->right / scale,
                       (float)insets->bottom / scale, (float)insets->left / scale};
    mwinRect covered = {0};
    if (insets->keyboard > 0 && (uint32_t)insets->keyboard <= window->height)
    {
        covered = (mwinRect){0.0f, (float)(window->height - (uint32_t)insets->keyboard) / scale,
                             (float)window->width / scale, (float)insets->keyboard / scale};
    }
    if (!SameInsets(safe, window->safeArea))
    {
        window->safeArea = safe;
        mwinEvent event = {.kind = mwin_eventSafeAreaChanged};
        event.data.insets = safe;
        PostEvent(platform, &event);
    }
    if (!SameRect(covered, window->covered))
    {
        window->covered = covered;
        mwinEvent event = {.kind = mwin_eventVirtualKeyboardChanged};
        event.data.rect = covered;
        PostEvent(platform, &event);
    }
}

static void JNICALL Insets(JNIEnv* env, jclass type, jlong program, jint left, jint top, jint right,
                           jint bottom, jint keyboard)
{
    (void)env;
    (void)type;
    mwinAndroidPlatform* platform = mwinAndroidProgramOf(program);
    if (platform != nullptr)
    {
        platform->insets = (mwinAndroidInsets){left, top, right, bottom, keyboard};
        mwinAndroidPostInsets(platform);
    }
}

// The user closed the keyboard asked for, which a later activity then does
// not show, or it is there again.
static void JNICALL KeyboardClosed(JNIEnv* env, jclass type, jlong program, jboolean closed)
{
    (void)env;
    (void)type;
    mwinAndroidPlatform* platform = mwinAndroidProgramOf(program);
    if (platform != nullptr)
    {
        platform->window.keyboard = closed == JNI_FALSE;
    }
}

bool mwinAndroidFindText(mwinAndroidPlatform* platform, ANativeActivity* activity)
{
    static const JNINativeMethod methods[] = {
        {"nativeCommit", "(JLjava/lang/String;)V", (void*)Commit},
        {"nativeCompose", "(JLjava/lang/String;II)V", (void*)Compose},
        {"nativeKey", "(JIIII)V", (void*)Key},
        {"nativeInsets", "(JIIIII)V", (void*)Insets},
        {"nativeKeyboardClosed", "(JZ)V", (void*)KeyboardClosed},
    };
    JNIEnv* env = activity->env;
    jclass library = mwinAndroidLoadClass(env, activity, "maul.window.Activity");
    bool found = library != nullptr &&
                 (*env)->RegisterNatives(env, library, methods,
                                         sizeof(methods) / sizeof(methods[0])) == JNI_OK;
    if (found)
    {
        platform->java.showKeyboard = (*env)->GetMethodID(env, library, "showKeyboard", "(ZI)V");
        platform->java.restartInput = (*env)->GetMethodID(env, library, "restartInput", "()V");
        found = platform->java.showKeyboard != nullptr && platform->java.restartInput != nullptr;
    }
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, library);
    return found;
}

mwinOutcome mwinAndroidSetTextInput(mwinAndroidPlatform* platform, bool enabled)
{
    mwinAndroidWindow* window = &platform->window;
    if (!enabled && window->textInput)
    {
        // The composition is dropped, not accepted: the input method
        // starts again with none, and its old connection commits nothing.
        window->textInput = false;
        EndPreedit(platform);
        if (platform->activity != nullptr)
        {
            JNIEnv* env = platform->java.env;
            (*env)->CallVoidMethod(env, platform->activity->clazz, platform->java.restartInput);
            (*env)->ExceptionClear(env);
        }
    }
    window->textInput = enabled;
    return mwin_outcomeDone;
}

mwinOutcome mwinAndroidSetTextCaret(mwinAndroidPlatform* platform, mwinRect caret)
{
    platform->window.caret = caret;
    return mwin_outcomeDone;
}

mwinOutcome mwinAndroidSetKeyboard(mwinAndroidPlatform* platform, bool visible,
                                   mwinInputPurpose purpose)
{
    // Kept first: with no activity the one that joins is asked for it.
    platform->window.keyboard = visible;
    platform->window.purpose = purpose;
    if (platform->activity == nullptr)
    {
        return mwin_outcomeDone;
    }
    JNIEnv* env = platform->java.env;
    (*env)->CallVoidMethod(env, platform->activity->clazz, platform->java.showKeyboard,
                           (jboolean)visible, (jint)purpose);
    bool thrown = (*env)->ExceptionCheck(env);
    (*env)->ExceptionClear(env);
    platform->window.keyboard = visible && !thrown;
    return thrown ? mwin_outcomeFailed : mwin_outcomeDone;
}

void mwinAndroidApplyKeyboard(mwinAndroidPlatform* platform)
{
    // A new activity shows none by itself.
    if (platform->window.keyboard)
    {
        (void)mwinAndroidSetKeyboard(platform, true, platform->window.purpose);
    }
}
