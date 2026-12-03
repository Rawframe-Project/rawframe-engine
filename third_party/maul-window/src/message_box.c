// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The message box: its def, checked before the platform shows it.

#include "message_box.h"

#include "utf8.h"

#if !defined(MAUL_WINDOW_WIN32) && !defined(MAUL_WINDOW_WEB) && !defined(MAUL_WINDOW_WAYLAND) &&   \
    !defined(MAUL_WINDOW_X11) && !defined(MAUL_WINDOW_MACOS) && !defined(MAUL_WINDOW_IOS)
// A build with no platform of its own (the test backend alone).
mwinResult mwinPlatformMessageBox(const mwinMessageBoxDef* def, mwinBoxButton* buttonOut)
{
    (void)def;
    (void)buttonOut;
    return mwin_errorUnsupported;
}
#endif

// The answer a button of a choice gives; a second button the choice has
// not reads as closed.
static mwinMessageAnswer AnswerOf(mwinMessageChoice choice, mwinBoxButton button)
{
    switch (button)
    {
    case mwin_boxFirst:
        return choice == mwin_choiceYesNo ? mwin_answerYes : mwin_answerOk;
    case mwin_boxSecond:
        return choice == mwin_choiceYesNo      ? mwin_answerNo
               : choice == mwin_choiceOkCancel ? mwin_answerCancel
                                               : mwin_answerClosed;
    default:
        return mwin_answerClosed;
    }
}

mwinResult mwinShowMessageBox(const mwinMessageBoxDef* def, mwinMessageAnswer* answerOut)
{
    // The cookie and the version come first in every version's layout.
    if (def != nullptr && def->cookie == MWIN_MESSAGE_BOX_DEF_COOKIE &&
        def->version != MWIN_ABI_VERSION)
    {
        return mwin_errorVersion;
    }
    if (def == nullptr || def->cookie != MWIN_MESSAGE_BOX_DEF_COOKIE ||
        (uint32_t)def->kind > mwin_messageError || (uint32_t)def->choice > mwin_choiceYesNo)
    {
        return mwin_errorInvalid;
    }
    mwinResult checked = mwinCheckText(def->title, def->titleLength, MWIN_MAX_MESSAGE_TITLE_BYTES,
                                       mwin_errorLimit, false);
    if (checked == mwin_success)
    {
        checked = mwinCheckText(def->message, def->messageLength, MWIN_MAX_MESSAGE_BYTES,
                                mwin_errorLimit, false);
    }
    if (checked != mwin_success)
    {
        return checked;
    }
    mwinBoxButton button = mwin_boxClosed;
    mwinResult status = mwinPlatformMessageBox(def, &button);
    if (status == mwin_success && answerOut != nullptr)
    {
        *answerOut = AnswerOf(def->choice, button);
    }
    return status;
}
