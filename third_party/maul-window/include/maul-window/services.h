// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a game or an editor asks of the system around its windows:
// opening a web or mail address in the user's default program, showing
// a file in the file manager, keeping the display awake while a window
// shows, and a message box for an error before any window, or without
// one.
//
// The first three are requests of a window, answered by a completion
// like any other: the platform may ask the user, or answer later. An
// address is only http, https or mailto, and holds no spaces or
// control characters, since a platform may hand it to another program;
// a path is absolute. Both are copied at the call.

#ifndef MAUL_WINDOW_SERVICES_H
#define MAUL_WINDOW_SERVICES_H

#include "maul-window/window.h"

#ifdef __cplusplus
extern "C"
{
#endif

// The most bytes of an address or a path.
#define MWIN_MAX_ADDRESS_BYTES 4096

// The most bytes of a message box's title, and of its message.
#define MWIN_MAX_MESSAGE_TITLE_BYTES 512
#define MWIN_MAX_MESSAGE_BYTES       8192

    /// Asks the system to open a web or mail address in the user's
    /// default program.
    ///
    /// @param context    The context.
    /// @param window     The window asking.
    /// @param url        UTF-8, not NUL-terminated: http://, https:// or
    ///                   mailto: (in any case), then no spaces or control
    ///                   characters.
    /// @param length     Its bytes, at most MWIN_MAX_ADDRESS_BYTES.
    /// @param requestOut Receives the request's id. May be NULL. The null
    ///                   request on failure.
    /// @return `mwin_success`; `mwin_errorCapacity` when the context
    ///         cannot hold the copy or the window has its limit of
    ///         requests in flight; `mwin_errorStale` for a window that no
    ///         longer exists; `mwin_errorLimit` for more than
    ///         MWIN_MAX_ADDRESS_BYTES; `mwin_errorInvalid` for a NULL context
    ///         or an address this does not open.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinWindow_RequestOpenUrl(mwinContext* context,
                                                                 mwinWindowId window,
                                                                 const char* url, size_t length,
                                                                 mwinRequestId* requestOut);

    /// Asks the file manager to show a file, selected where it can.
    ///
    /// @param context    The context.
    /// @param window     The window asking.
    /// @param path       An absolute path in UTF-8, not NUL-terminated,
    ///                   without NULs.
    /// @param length     Its bytes, at most MWIN_MAX_ADDRESS_BYTES.
    /// @param requestOut Receives the request's id. May be NULL. The null
    ///                   request on failure.
    /// @return As mwinWindow_RequestOpenUrl; `mwin_errorInvalid` also for a path
    ///         that is not absolute.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinWindow_RequestRevealFile(mwinContext* context,
                                                                    mwinWindowId window,
                                                                    const char* path, size_t length,
                                                                    mwinRequestId* requestOut);

    /// Asks the system to keep the display awake, with no screensaver or
    /// dimming, while the window shows; or no longer. The window's state
    /// says whether it does (mwinWindowState's awake). It asks the
    /// platform for a state, and switches no part of the library.
    ///
    /// @param context    The context.
    /// @param window     The window.
    /// @param awake      true to keep the display awake.
    /// @param requestOut Receives the request's id. May be NULL. The null
    ///                   request on failure.
    /// @return `mwin_success`; `mwin_errorCapacity` when the window has its
    ///         limit of requests in flight; `mwin_errorStale` for a window
    ///         that no longer exists; `mwin_errorInvalid` for a NULL
    ///         context.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinWindow_RequestKeepAwake(mwinContext* context,
                                                                   mwinWindowId window, bool awake,
                                                                   mwinRequestId* requestOut);

    // How a message box looks.
    typedef int32_t mwinMessageKind;

    enum
    {
        mwin_messageInfo = 0,
        mwin_messageWarning = 1,
        mwin_messageError = 2,
    };

    // Which buttons a message box offers, one choice of them.
    typedef int32_t mwinMessageChoice;

    enum
    {
        mwin_choiceOk = 0,
        mwin_choiceOkCancel = 1,
        mwin_choiceYesNo = 2,
    };

    // The button a message box was answered with, or none.
    typedef int32_t mwinMessageAnswer;

    enum
    {
        // The box was closed without a button.
        mwin_answerClosed = 0,
        mwin_answerOk = 1,
        mwin_answerCancel = 2,
        mwin_answerYes = 3,
        mwin_answerNo = 4,
    };

    // A message box. Build it with mwinDefaultMessageBoxDef.
    typedef struct mwinMessageBoxDef
    {
        uint32_t cookie;
        // MWIN_ABI_VERSION of the headers the program was built with: a
        // message box needs no context, so its def is a root, like the
        // application def. The cookie and this stay the first two fields
        // in every version.
        uint32_t version;
        // UTF-8 without NULs, not NUL-terminated.
        const char* title;
        size_t titleLength;
        const char* message;
        size_t messageLength;
        mwinMessageKind kind;
        mwinMessageChoice choice;
    } mwinMessageBoxDef;

// The cookie of a message box def, which its default sets and
// mwinShowMessageBox checks.
#define MWIN_MESSAGE_BOX_DEF_COOKIE 0x6D776D62u

    /// Returns the default message box def: no title or message, an
    /// error with an OK button, and the ABI version of the headers the
    /// program is built with. Built in the program, so that the version
    /// is the program's.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    static inline mwinMessageBoxDef mwinDefaultMessageBoxDef(void)
    {
#ifdef __cplusplus
        mwinMessageBoxDef def = {};
#else
    mwinMessageBoxDef def = {0};
#endif
        def.cookie = MWIN_MESSAGE_BOX_DEF_COOKIE;
        def.version = MWIN_ABI_VERSION;
        def.kind = mwin_messageError;
        def.choice = mwin_choiceOk;
        return def;
    }

    /// Shows a message box and waits for the user. It needs no context,
    /// so a program can report an error that stops it from starting. On
    /// Linux it runs zenity or kdialog, whichever is there, else draws
    /// one itself on the X server DISPLAY names; where neither
    /// WAYLAND_DISPLAY nor DISPLAY names a display, it runs neither and
    /// fails as unsupported. On iOS it
    /// needs a scene in the foreground, which the application does not
    /// show yet in the program's init: there it fails. Android has none
    /// a program could wait for: it forbids waiting on the main thread.
    ///
    /// @param def          The message box.
    /// @param answerOut    Receives the button the user chose, or
    ///                     `mwin_answerClosed` for a box closed without
    ///                     one: its close button or Escape on X11, an
    ///                     alert the system took away on iOS, OK alone
    ///                     closed under zenity or kdialog. Win32 and
    ///                     macOS give a box no way out but a button. On
    ///                     Win32 Escape answers Cancel, or OK when it is
    ///                     the only button, and does nothing in a Yes and
    ///                     No box; on macOS it answers the second button,
    ///                     Cancel or No. Under zenity,
    ///                     kdialog and on the web a closed question cannot
    ///                     be told from its second button, and answers
    ///                     that button; the web's alert answers OK. May be
    ///                     NULL. Left as it was on failure.
    /// @return `mwin_success`; `mwin_errorVersion` for a def built from
    ///         another release's headers, checked first;
    ///         `mwin_errorUnsupported` where the platform
    ///         has no message box (Android, Linux without zenity,
    ///         kdialog, or an X server, or with no display named, the
    ///         test backend alone);
    ///         `mwin_errorPlatform` when it failed;
    ///         `mwin_errorLimit` for a title past
    ///         MWIN_MAX_MESSAGE_TITLE_BYTES or a message past
    ///         MWIN_MAX_MESSAGE_BYTES; `mwin_errorInvalid` for a NULL or
    ///         invalid def, or text that is not UTF-8 or holds a NUL.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinShowMessageBox(const mwinMessageBoxDef* def,
                                                          mwinMessageAnswer* answerOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_WINDOW_SERVICES_H
