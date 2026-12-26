// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The message box on Linux, where no library of the desktop's is
// assumed: zenity (GNOME and most others), else kdialog (KDE), run with
// the text as arguments, never through a shell. Exit status 0 is OK or
// Yes, and 1 Cancel or No, which closing a question also gives; 1 for OK
// alone, and kdialog's 2, is the box closed. Where neither is there, the
// library draws one itself on an X server (x11_message_box.c). Where the
// environment names no display, nothing is run: GTK exits 1 when it
// cannot open one, which would read as an answer.

#include "message_box.h"

#ifdef MAUL_WINDOW_X11
#include "x11_message_box.h"
#endif

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

extern char** environ;

// Runs a program found on PATH and waits: its exit status, -1 when it
// is not there, -2 when it failed otherwise.
static int Run(char* const arguments[])
{
    pid_t child = 0;
    int spawned = posix_spawnp(&child, arguments[0], nullptr, nullptr, arguments, environ);
    if (spawned != 0)
    {
        return spawned == ENOENT ? -1 : -2;
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            return -2;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
}

// Text as a NUL-terminated argument after a prefix.
static char* Argument(char* out, size_t capacity, const char* prefix, const char* text,
                      size_t length)
{
    (void)snprintf(out, capacity, "%s%.*s", prefix, (int)length, text);
    return out;
}

static int Zenity(const mwinMessageBoxDef* def)
{
    static char* const kinds[] = {"--info", "--warning", "--error"};
    static char* const accepts[] = {"--ok-label=OK", "--ok-label=OK", "--ok-label=Yes"};
    static char* const refuses[] = {"--cancel-label=Cancel", "--cancel-label=Cancel",
                                    "--cancel-label=No"};
    char title[MWIN_MAX_MESSAGE_TITLE_BYTES + 16];
    char text[MWIN_MAX_MESSAGE_BYTES + 16];
    bool question = def->choice != mwin_choiceOk;
    char* arguments[] = {
        "zenity",
        question ? "--question" : kinds[def->kind],
        Argument(title, sizeof(title), "--title=", def->title, def->titleLength),
        Argument(text, sizeof(text), "--text=", def->message, def->messageLength),
        "--no-markup",
        question ? accepts[def->choice] : nullptr,
        question ? refuses[def->choice] : nullptr,
        nullptr,
    };
    return Run(arguments);
}

static int Kdialog(const mwinMessageBoxDef* def)
{
    static char* const kinds[] = {"--msgbox", "--sorry", "--error"};
    static char* const accepts[] = {"OK", "OK", "Yes"};
    static char* const refuses[] = {"Cancel", "Cancel", "No"};
    char title[MWIN_MAX_MESSAGE_TITLE_BYTES + 1];
    char text[MWIN_MAX_MESSAGE_BYTES + 1];
    bool question = def->choice != mwin_choiceOk;
    char* arguments[] = {
        "kdialog",
        "--title",
        Argument(title, sizeof(title), "", def->title, def->titleLength),
        question ? "--yesno" : kinds[def->kind],
        Argument(text, sizeof(text), "", def->message, def->messageLength),
        question ? "--yes-label" : nullptr,
        accepts[def->choice],
        "--no-label",
        refuses[def->choice],
        nullptr,
    };
    return Run(arguments);
}

// Whether a variable is set to something.
MWIN_NODISCARD static bool IsSet(const char* name)
{
    const char* value = getenv(name);
    return value != nullptr && value[0] != '\0';
}

// The button an exit status of zenity or kdialog answers.
static mwinBoxButton ButtonOf(const mwinMessageBoxDef* def, int status)
{
    bool question = def->choice != mwin_choiceOk;
    return status == 0 ? mwin_boxFirst : status == 1 && question ? mwin_boxSecond : mwin_boxClosed;
}

mwinResult mwinPlatformMessageBox(const mwinMessageBoxDef* def, mwinBoxButton* buttonOut)
{
    // A box shows on the compositor WAYLAND_DISPLAY names or the X server
    // DISPLAY names, as the native backend reads them; without either,
    // zenity would exit 1 unseen, as a box closed or refused does.
    if (!IsSet("WAYLAND_DISPLAY") && !IsSet("DISPLAY"))
    {
        return mwin_errorUnsupported;
    }
    int status = Zenity(def);
    // zenity answers 0 or 1; anything else was an error of its own.
    if (status == 0 || status == 1)
    {
        *buttonOut = ButtonOf(def, status);
        return mwin_success;
    }
    if (status == -1)
    {
        status = Kdialog(def);
        if (status >= 0 && status <= 2)
        {
            *buttonOut = ButtonOf(def, status);
            return mwin_success;
        }
    }
#ifdef MAUL_WINDOW_X11
    if (status == -1)
    {
        return mwinX11MessageBox(def, buttonOut);
    }
#endif
    return status == -1 ? mwin_errorUnsupported : mwin_errorPlatform;
}
