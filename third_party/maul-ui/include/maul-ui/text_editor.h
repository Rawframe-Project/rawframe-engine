// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Text editing: a block opted into editing keeps a selection, an undo
// history and its field's rules, and takes typing, pastes, deletions, undo
// and redo; moves, presses and drags place the selection through a node's
// laid-out text. muiNode_HandleEditEvent maps a platform's keys, typed text and
// the pointer onto these; the clipboard and focus stay the host's. An
// editing block's text scrolls in its node's content box to keep the caret
// in view, back as far as the text allows; muiPaintText draws it scrolled
// (a node that clips keeps it inside), and the editing primitives
// (maul-ui/text_edit.h) take and give points as drawn.

#ifndef MAUL_UI_TEXT_EDITOR_H
#define MAUL_UI_TEXT_EDITOR_H

#include "maul-ui/base.h"
#include "maul-ui/event.h"
#include "maul-ui/node.h"
#include "maul-ui/text_block.h"
#include "maul-ui/text_edit.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A field's rules, as bits.
    typedef uint32_t muiTextEditFlags;

    enum
    {
        // Lines break: Enter's line break goes in. Without it, each line
        // break typed or pasted becomes a space, keeping words apart.
        mui_editMultiline = 1,
        // Selection, moves and copying work; edits do nothing.
        mui_editReadOnly = 2,
        // Shown, hit and read by accessibility as a bullet (U+2022) per
        // character; copying gives nothing, moves and double clicks take
        // the text as one word, and input methods' compositions are
        // refused, as platforms turn them off in a password field. A
        // text whose bullets would pass MUI_MAX_TEXT_BYTES is not laid
        // out or read, as when memory runs out.
        mui_editPassword = 4,
    };

    // What a field's text may be, checked as it is typed or pasted.
    typedef int32_t muiTextFilter;

    enum
    {
        mui_filterNone = 0,
        // A sign at the start, then digits.
        mui_filterInteger = 1,
        // A sign at the start, then digits with at most one point.
        mui_filterDecimal = 2,
    };

    // What a field takes, which picks an on-screen keyboard's layout.
    typedef int32_t muiInputPurpose;

    enum
    {
        mui_purposeText = 0,
        mui_purposeNumber = 1,
        mui_purposeEmail = 2,
        mui_purposePassword = 3,
        mui_purposeUrl = 4,
    };

    // A field's editing rules, for muiTextBlock_SetEditing. Build them with
    // muiDefaultTextEditRules.
    typedef struct muiTextEditRules
    {
        muiTextEditFlags flags;
        muiTextFilter filter;
        // What the field takes, for an on-screen keyboard: a password's
        // and a number filter's own purposes come first
        // (muiTextBlock_GetInputPurpose).
        muiInputPurpose purpose;
        // The most grapheme clusters the text may hold, typing and pastes
        // cut to fit; 0 for no limit.
        uint32_t maxLength;
        // The most edits undo keeps, the oldest dropped first; 0 keeps
        // none.
        uint32_t undoLimit;
    } muiTextEditRules;

    // Whose shortcuts keys follow: Control and Home and End, or Command
    // and Option.
    typedef int32_t muiKeymap;

    enum
    {
        mui_keymapPc = 0,
        mui_keymapMac = 1,
    };

    // Writes copied or cut text to the host's clipboard. It runs inside
    // muiNode_HandleEditEvent, while the service is busy (maul-ui/text.h).
    typedef void (*muiClipboardWriteFunction)(void* user, const char* text, size_t length);

    // How muiNode_HandleEditEvent reads input: the keymap, and the clipboard
    // writer, NULL to copy nothing.
    typedef struct muiTextEditInput
    {
        muiKeymap keymap;
        muiClipboardWriteFunction writeClipboard;
        void* user;
    } muiTextEditInput;

    // What an event did: whether the editor took it, whether the text
    // changed, whether it asks for a paste, which the host answers with
    // muiTextBlock_Paste once its clipboard is read, and whether the
    // selection moved, which the host tells the accessibility tree
    // (muiNode_MarkAccessChanged) when the text did not change.
    typedef struct muiTextEditOutcome
    {
        bool handled;
        bool changed;
        bool paste;
        bool selected;
    } muiTextEditOutcome;

    // A selection: from the anchor to the caret, empty where they meet.
    typedef struct muiTextSelection
    {
        size_t anchor;
        muiTextPosition caret;
    } muiTextSelection;

    /// Returns a single-line field's rules: no filter, plain text, no
    /// limit, and 100 edits to undo.
    ///
    /// @return The rules.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API muiTextEditRules muiDefaultTextEditRules(void);

    /// Opts a block into editing with a field's rules, or sets an editing
    /// block's rules anew. Either way the history empties and the caret
    /// goes to the text's end. Changing the text otherwise
    /// (muiTextBlock_SetText, muiTextBlock_Replace, a composition) empties
    /// the history too, the selection kept within the text. An empty
    /// block is as tall as a line once it is edited, and rules that turn
    /// mui_editPassword on or off change what the block shows: mark
    /// the content of the nodes showing it changed
    /// (muiNode_MarkContentChanged), as after a change of its text, and
    /// the next layout and draw list show the bullets or the text.
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @param rules    The rules.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument, the null
    ///         id, or a flag, filter or purpose out of range; `mui_errorStale`
    ///         for a block that is gone; `mui_errorBusy` while the service is
    ///         busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_SetEditing(muiTextService* service,
                                                            muiTextBlockId blockId,
                                                            const muiTextEditRules* rules);

    /// Opts a block out of editing: its selection and history go, and
    /// the memory its history held is freed. A password then shows its
    /// text, and an empty block has no height: mark the content of the
    /// nodes showing it changed (muiNode_MarkContentChanged).
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @return `mui_success`, whether or not it was editing;
    ///         `mui_errorInvalid` for a NULL service or the null id;
    ///         `mui_errorStale` for a block that is gone; `mui_errorBusy` while
    ///         the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_ClearEditing(muiTextService* service,
                                                              muiTextBlockId blockId);

    /// Reads an editing block's selection.
    ///
    /// @param service       The service.
    /// @param blockId       The block.
    /// @param selectionOut  Receives the selection. Zeroed on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or the
    ///         null id; `mui_errorState` for a block not editing;
    ///         `mui_errorStale` for a block that is gone.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_GetSelection(const muiTextService* service,
                                                              muiTextBlockId blockId,
                                                              muiTextSelection* selectionOut);

    /// Sets an editing block's selection, which ends a run of typing
    /// undone together.
    ///
    /// @param service    The service.
    /// @param blockId    The block.
    /// @param selection  The selection: offsets within the text, at the
    ///                   starts of characters.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL service, the null
    ///         id or an offset out of place; `mui_errorState` for a block not
    ///         editing; `mui_errorStale` for a block that is gone; `mui_errorBusy`
    ///         while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Select(muiTextService* service,
                                                        muiTextBlockId blockId,
                                                        muiTextSelection selection);

    /// Types text over an editing block's selection, under its rules, the
    /// caret after it. Typing undoes word by word: a run of it continuing
    /// where the last ended is one edit until a word starts after white
    /// space.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param text        UTF-8 text; may be NULL when length is 0.
    /// @param length      Its length in bytes.
    /// @param changedOut  Receives whether the text changed; may be NULL. False
    ///                    on failure but `mui_errorBusy`, which leaves it.
    /// @return `mui_success`, changed or not (read-only, filtered out, at the
    ///         limit); `mui_errorInvalid` for a NULL service or text, the null
    ///         id; `mui_errorState` for a block not editing; `mui_errorLimit`
    ///         for a text that
    ///         would take the block past MUI_MAX_TEXT_BYTES;
    ///         `mui_errorStale` for a block that is gone; `mui_errorCapacity`
    ///         when memory runs out, which changes nothing; `mui_errorBusy`
    ///         while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Type(muiTextService* service,
                                                      muiTextBlockId blockId, const char* text,
                                                      size_t length, bool* changedOut);

    /// Pastes text over an editing block's selection, as muiTextBlock_Type
    /// but undone alone.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param text        UTF-8 text; may be NULL when length is 0.
    /// @param length      Its length in bytes.
    /// @param changedOut  Receives whether the text changed; may be NULL. False
    ///                    on failure but `mui_errorBusy`, which leaves it.
    /// @return As muiTextBlock_Type; `mui_errorBusy` while the service is
    ///         busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Paste(muiTextService* service,
                                                       muiTextBlockId blockId, const char* text,
                                                       size_t length, bool* changedOut);

    /// Deletes an editing block's selection, or with none, what the
    /// deletion removes beside the caret (muiTextBlock_FindDeletion). A
    /// run of deletions one way, each where the last left the caret, is
    /// undone together.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param deletion    Which way.
    /// @param changedOut  Receives whether the text changed; may be NULL. False
    ///                    on failure but `mui_errorBusy`, which leaves it.
    /// @return As muiTextBlock_Type; `mui_errorInvalid` for a deletion out of
    ///         range; `mui_errorBusy` while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Erase(muiTextService* service,
                                                       muiTextBlockId blockId,
                                                       muiTextDeletion deletion, bool* changedOut);

    /// Deletes an editing block's selection, or with none, the text from
    /// the caret to an offset: a word or a line, found with muiNode_MoveTextPosition.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param offset      The other end, at the start of a character;
    ///                    past the text is its end.
    /// @param changedOut  Receives whether the text changed; may be NULL. False
    ///                    on failure but `mui_errorBusy`, which leaves it.
    /// @return As muiTextBlock_Type; `mui_errorInvalid` for an offset inside a
    ///         character; `mui_errorBusy` while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_EraseTo(muiTextService* service,
                                                         muiTextBlockId blockId, size_t offset,
                                                         bool* changedOut);

    /// Reads the selected text of an editing block, for the host's
    /// clipboard: a cut is this, then muiTextBlock_Erase. A password's
    /// is empty.
    ///
    /// @param service    The service.
    /// @param blockId    The block.
    /// @param textOut    Receives the text, valid until the block changes. NULL
    ///                   on failure.
    /// @param lengthOut  Receives its length in bytes. 0 on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or the
    ///         null id; `mui_errorState` for a block not editing;
    ///         `mui_errorStale` for a block that is gone.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_GetSelectedText(const muiTextService* service,
                                                                 muiTextBlockId blockId,
                                                                 const char** textOut,
                                                                 size_t* lengthOut);

    /// Undoes an editing block's last edit, the selection back as it was
    /// before it; nothing on a read-only block or during a composition.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param changedOut  Receives whether the text changed; may be NULL. False
    ///                    on failure but `mui_errorBusy`, which leaves it.
    /// @return As muiTextBlock_Type; `mui_errorBusy` while the service is
    ///         busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Undo(muiTextService* service,
                                                      muiTextBlockId blockId, bool* changedOut);

    /// Redoes an editing block's last undone edit, the selection as it was
    /// after it; as muiTextBlock_Undo otherwise. An edit made after an
    /// undo drops what was undone.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param changedOut  Receives whether the text changed; may be NULL. False
    ///                    on failure but `mui_errorBusy`, which leaves it.
    /// @return As muiTextBlock_Type; `mui_errorBusy` while the service is
    ///         busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Redo(muiTextService* service,
                                                      muiTextBlockId blockId, bool* changedOut);

    /// Reads what an editing block's field takes, for an on-screen
    /// keyboard: a password's purpose for a password, a number's for a
    /// number filter, else the one its rules give.
    ///
    /// @param service     The service.
    /// @param blockId     The block.
    /// @param purposeOut  Receives the purpose. 0 on failure.
    /// @return As muiTextBlock_GetSelection.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_GetInputPurpose(const muiTextService* service,
                                                                 muiTextBlockId blockId,
                                                                 muiInputPurpose* purposeOut);

    /// Reads whether an editing block has an edit to undo and one to redo.
    ///
    /// @param service  The service.
    /// @param blockId  The block.
    /// @param undoOut  Receives whether muiTextBlock_Undo would undo one. False
    ///                 on failure.
    /// @param redoOut  Receives whether muiTextBlock_Redo would redo one. False
    ///                 on failure.
    /// @return As muiTextBlock_GetSelection.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_GetUndoState(const muiTextService* service,
                                                              muiTextBlockId blockId, bool* undoOut,
                                                              bool* redoOut);

    /// Shows an input method's composition in an editing block at its
    /// caret, replacing the one shown; one starting over a selection
    /// deletes it first, as an edit undo takes back. Empty text takes the
    /// composition out, the caret where it began: what the method commits
    /// comes after as typing (muiTextBlock_Type), which also takes out a
    /// composition still shown. Undo waits until it ends.
    ///
    /// @param service       The service.
    /// @param blockId       The block.
    /// @param text          The composition's UTF-8 text; may be NULL when
    ///                      length is 0.
    /// @param length        Its length in bytes.
    /// @param caret         Where the caret is in it, at a character's
    ///                      start or its end.
    /// @param segments      Its styled parts (muiTextBlock_SetComposition);
    ///                      may be NULL when segmentCount is 0.
    /// @param segmentCount  How many.
    /// @param changedOut    Receives whether the text changed; may be NULL.
    ///                      False on failure but `mui_errorBusy`, which leaves
    ///                      it.
    /// @return As muiTextBlock_Type; `mui_errorInvalid` for a caret out of
    ///         place or segments out of the text; `mui_errorBusy` while the
    ///         service is busy.
    /// @par Thread safety
    /// Safe from any thread; the service is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiTextBlock_Compose(muiTextService* service,
                                                         muiTextBlockId blockId, const char* text,
                                                         size_t length, size_t caret,
                                                         const muiCompositionSegment* segments,
                                                         uint32_t segmentCount, bool* changedOut);

    /// Takes an event for a node's editing block, as its listener would:
    /// typed text is typed; keys move, select, delete, undo and copy by
    /// the keymap's shortcuts; a press of the first button places the
    /// selection by its click count, and a drag's records extend it (the
    /// node takes drags, maul-ui/interaction.h).
    ///
    /// The shortcuts, with Shift extending each move: arrows by cluster
    /// and line, up and down on a single line to its ends; words with
    /// Control (PC) or Option (Mac); line ends with Home and End (PC) or
    /// Command and the arrows (Mac), the text's ends with Control and
    /// Home and End (PC) or Command and up and down (Mac); Backspace and
    /// Delete by cluster, a word with Control (PC) or Option (Mac), back
    /// to the line's start with Command (Mac); Enter's line break on many
    /// lines; select all, copy, cut, paste, undo and redo with Control or
    /// Command and A, C, X, V, Z and Shift and Z, also Y (PC), Control and
    /// Insert and Shift and Insert (PC). Letters are read from the key's
    /// meaning under the layout, the rest from the physical key.
    ///
    /// @param host        The text host.
    /// @param nodeId      A node whose host key is an editing block's.
    /// @param event       The event; for a text event, non-NULL text when its
    ///                    length is not 0.
    /// @param input       The keymap and the clipboard writer.
    /// @param outcomeOut  Receives what the event did; unchanged on failure.
    /// @return As muiNode_MoveEditCaret; `mui_errorInvalid` also for a text
    ///         event with NULL text and a length; `mui_errorBusy` while the
    ///         service is busy.
    /// @par Thread safety
    /// Safe from any thread; the host's context and service are used by
    /// one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_HandleEditEvent(const muiTextHost* host,
                                                            muiNodeId nodeId, const muiEvent* event,
                                                            const muiTextEditInput* input,
                                                            muiTextEditOutcome* outcomeOut);

    /// Moves the caret of a node's editing block through its laid-out
    /// text (muiNode_MoveTextPosition), extending the selection or collapsing it there;
    /// lines up and down keep the x the first of them started from.
    ///
    /// @param host      The text host.
    /// @param nodeId    A node whose host key is an editing block's.
    /// @param movement  The movement.
    /// @param extend    Whether the anchor stays.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument, a
    ///         movement out of range; `mui_errorState` for a block not
    ///         editing; `mui_errorStale` for a node, block or font that is
    ///         gone; `mui_errorCapacity` when memory runs out; `mui_errorBusy`
    ///         while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the host's context and service are used by
    /// one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_MoveEditCaret(const muiTextHost* host, muiNodeId nodeId,
                                                          muiTextMovement movement, bool extend);

    /// Places the caret of a node's editing block where a press is: one
    /// click at the point, two selecting the word there, three the
    /// paragraph; with extend, the selection grows to it from the anchor.
    /// Drags then extend by the same unit.
    ///
    /// @param host        The text host.
    /// @param nodeId      A node whose host key is an editing block's.
    /// @param x           The point, in the node's border box, as pointer
    ///                    records give it.
    /// @param y           The point's y.
    /// @param clickCount  The press's place in a quick series: 1, 2, 3; a
    ///                    fourth goes round to 1, as on every platform.
    /// @param extend      Whether the anchor stays.
    /// @return As muiNode_MoveEditCaret; `mui_errorInvalid` for a point not finite or
    ///         a click count of 0; `mui_errorBusy` while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the host's context and service are used by
    /// one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_HandleEditPress(const muiTextHost* host,
                                                            muiNodeId nodeId, float x, float y,
                                                            uint32_t clickCount, bool extend);

    /// Extends the selection of a node's editing block to where a drag
    /// is, by the unit its press selected, keeping what the press
    /// selected.
    ///
    /// @param host    The text host.
    /// @param nodeId  A node whose host key is an editing block's.
    /// @param x       The point, in the node's border box.
    /// @param y       The point's y.
    /// @return As muiNode_HandleEditPress; `mui_errorBusy` while the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the host's context and service are used by
    /// one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_HandleEditDrag(const muiTextHost* host,
                                                           muiNodeId nodeId, float x, float y);

    /// Applies what assistive technology asks of a node's editing block:
    /// its selection set (mui_actionSetSelection) or a range of its text
    /// replaced (mui_actionReplaceText, maul-ui/access.h), in offsets of
    /// the text as accessibility reads it (a password's mask), at the
    /// starts of characters. Text replaced goes in as a paste does, under
    /// the block's rules, the caret after it; a read-only block keeps its
    /// text. The host tells the accessibility tree what changed, as after
    /// muiNode_HandleEditEvent.
    ///
    /// @param host        The text host.
    /// @param request     The request; its target a node whose host key is
    ///                    a block's.
    /// @param outcomeOut  Receives whether the request was taken, the text
    ///                    changed and the selection moved, whatever the
    ///                    result.
    /// @return `mui_success`; `mui_empty` for another action;
    ///         `mui_errorInvalid` for a NULL argument or a NULL text with a
    ///         length, counted as misuse; `mui_errorFormat` for a block not
    ///         editing or an offset past the text or inside a character,
    ///         counted as none, since the offsets are a client's and the text
    ///         may have changed since its adapter's update; `mui_errorStale`
    ///         for a node or block that is gone;
    ///         `mui_errorCapacity` when memory runs out; `mui_errorBusy` while
    ///         the service is busy.
    /// @par Thread safety
    /// Safe from any thread; the host's context and service are used by
    /// one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiPerformTextAccessAction(const muiTextHost* host,
                                                               const muiAccessRequest* request,
                                                               muiTextEditOutcome* outcomeOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_UI_TEXT_EDITOR_H
