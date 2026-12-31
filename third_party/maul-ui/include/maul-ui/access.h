// SPDX-License-Identifier: MIT AND BSD-3-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright 2021 The AccessKit Authors. All rights reserved. (AccessKit)
// Copyright 2018 The Chromium Authors. All rights reserved. (Chromium)
//
// Accessibility: the platform-neutral accessibility tree. Every node of a
// root's tree is a node of it, with a role, text, flags and actions; most
// come from what the library already holds (rectangles, scrolling, focus,
// states, value ranges, virtual lists), the rest from the host. The
// library builds updates in the shape AccessKit uses: the nodes that
// changed, each sent whole, the focus with every update, the root with the
// first. The host hands them to the adapters, which keep their own copies,
// and applies on its thread the requests the adapters queued. Nothing is
// built until the host enables a root, as when Maul Window reports that an
// assistive technology asked for one.
//
// The roles are altered from the list in AccessKit's lib.rs, which derives
// it from Chromium.
// Theirs: the roles and their names. Ours: C, the roles left out, their
// order and numbers, and everything else here.
// Their licenses are in LICENSES/MIT-accesskit.txt and
// LICENSES/BSD-3-Clause-chromium.txt.

#ifndef MAUL_UI_ACCESS_H
#define MAUL_UI_ACCESS_H

#include "maul-ui/base.h"
#include "maul-ui/context.h"
#include "maul-ui/draw.h"
#include "maul-ui/layout.h"
#include "maul-ui/node.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // What a node is to assistive technology: AccessKit's roles less the
    // browser's document internals. Closed, and only ever appended to.
    typedef int32_t muiRole;

    enum
    {
        // A node that only lays out others; adapters leave it out and
        // show its children in its place.
        mui_roleGeneric = 0,
        // Text that names or tells, its text in the value.
        mui_roleLabel = 1,
        mui_roleImage = 2,
        mui_roleLink = 3,
        mui_roleButton = 4,
        mui_roleDefaultButton = 5,
        mui_roleCheckBox = 6,
        mui_roleRadioButton = 7,
        mui_roleRadioGroup = 8,
        mui_roleSwitch = 9,
        mui_roleTextInput = 10,
        mui_roleMultilineTextInput = 11,
        mui_roleSearchInput = 12,
        mui_rolePasswordInput = 13,
        mui_roleNumberInput = 14,
        mui_roleEmailInput = 15,
        mui_rolePhoneNumberInput = 16,
        mui_roleUrlInput = 17,
        mui_roleDateInput = 18,
        mui_roleTimeInput = 19,
        mui_roleDateTimeInput = 20,
        mui_roleComboBox = 21,
        mui_roleEditableComboBox = 22,
        mui_roleListBox = 23,
        mui_roleListBoxOption = 24,
        mui_roleList = 25,
        mui_roleListItem = 26,
        mui_roleTree = 27,
        mui_roleTreeItem = 28,
        mui_roleTreeGrid = 29,
        mui_roleTable = 30,
        mui_roleRow = 31,
        mui_roleCell = 32,
        mui_roleRowHeader = 33,
        mui_roleColumnHeader = 34,
        mui_roleRowGroup = 35,
        mui_roleGrid = 36,
        mui_roleGridCell = 37,
        mui_roleMenu = 38,
        mui_roleMenuBar = 39,
        mui_roleMenuItem = 40,
        mui_roleMenuItemCheckBox = 41,
        mui_roleMenuItemRadio = 42,
        mui_roleTab = 43,
        mui_roleTabList = 44,
        mui_roleTabPanel = 45,
        mui_roleToolbar = 46,
        mui_roleTooltip = 47,
        mui_roleDialog = 48,
        mui_roleAlertDialog = 49,
        mui_roleAlert = 50,
        mui_roleStatus = 51,
        mui_roleLog = 52,
        mui_roleTimer = 53,
        mui_roleProgressIndicator = 54,
        mui_roleMeter = 55,
        mui_roleSlider = 56,
        mui_roleSpinButton = 57,
        mui_roleScrollBar = 58,
        mui_roleScrollView = 59,
        // A separator, which may be dragged.
        mui_roleSplitter = 60,
        mui_roleGroup = 61,
        mui_rolePane = 62,
        mui_roleWindow = 63,
        mui_roleTitleBar = 64,
        mui_roleHeading = 65,
        mui_roleParagraph = 66,
        mui_roleRegion = 67,
        mui_roleNavigation = 68,
        mui_roleMain = 69,
        mui_roleBanner = 70,
        mui_roleComplementary = 71,
        mui_roleContentInfo = 72,
        mui_roleSearch = 73,
        mui_roleForm = 74,
        mui_roleArticle = 75,
        mui_roleDocument = 76,
        mui_roleApplication = 77,
        mui_roleFigure = 78,
        mui_roleCaption = 79,
        mui_roleNote = 80,
        mui_roleDetails = 81,
        mui_roleDisclosureTriangle = 82,
        mui_roleCanvas = 83,
        mui_roleVideo = 84,
        mui_roleAudio = 85,
        mui_roleColorWell = 86,
        mui_roleTerminal = 87,
        mui_roleFeed = 88,
        mui_roleMarquee = 89,
    };

    // The highest role.
    enum
    {
        MUI_ROLE_LAST = mui_roleMarquee
    };

    // A node's texts. Each is UTF-8.
    typedef int32_t muiAccessTextKind;

    enum
    {
        // Its name, when no other node names it.
        mui_accessLabel = 0,
        mui_accessDescription = 1,
        // Its value as text: a text input's text, a label's text, a
        // range's value as the user reads it.
        mui_accessValue = 2,
        mui_accessPlaceholder = 3,
        mui_accessKeyboardShortcut = 4,
        // Read in place of its role's name.
        mui_accessRoleDescription = 5,
        // Read in place of its states.
        mui_accessStateDescription = 6,
    };

    enum
    {
        MUI_ACCESS_TEXTS = 7
    };

    // A node's flags. The host sets the first ten; the library adds the
    // rest when it builds a node.
    typedef uint32_t muiAccessFlags;

    enum
    {
        // Left out with its subtree, as aria-hidden.
        mui_accessHidden = 1u << 0,
        mui_accessReadOnly = 1u << 1,
        mui_accessRequired = 1u << 2,
        mui_accessMultiselectable = 1u << 3,
        mui_accessBusy = 1u << 4,
        // It can be checked: the checked state (maul-ui/style.h) is then
        // reported, as mui_accessChecked, or mixed when this says so.
        mui_accessCheckable = 1u << 5,
        mui_accessMixed = 1u << 6,
        // It can be selected: the selected state is then reported.
        mui_accessSelectable = 1u << 7,
        // It can be expanded, and is: expand and collapse are offered.
        mui_accessExpandable = 1u << 8,
        mui_accessExpanded = 1u << 9,
        // It takes a click (maul-ui/event.h's mui_navigateActivate);
        // buttons, links, checkboxes, radio buttons, switches, menu
        // items, tabs, options, tree items and disclosure triangles do
        // without it.
        mui_accessClickable = 1u << 10,

        // The library's: the checked and selected states on nodes that
        // can have them.
        mui_accessChecked = 1u << 16,
        mui_accessSelected = 1u << 17,
        // It is disabled, or exiting (maul-ui/exit.h), which is hidden.
        mui_accessDisabled = 1u << 18,
        // It roots a modal layer (maul-ui/interaction.h).
        mui_accessModal = 1u << 19,
        // It clips its content, which may lie outside it: a scroll
        // container.
        mui_accessClipsChildren = 1u << 20,
        // It scrolls: the scroll values hold.
        mui_accessScrolls = 1u << 21,
        // It is a range (maul-ui/range.h): the numeric values hold.
        mui_accessNumeric = 1u << 22,
        // It can take the keyboard's focus.
        mui_accessFocusable = 1u << 23,
    };

    enum
    {
        // The flags the host sets.
        MUI_ACCESS_HOST_FLAGS = 0x7FFu
    };

    // What assistive technology asks a node to do: the values of
    // muiAccessAction (maul-ui/context.h).
    enum
    {
        // Routed to the node as a navigation event, mui_navigateActivate.
        mui_actionClick = 0,
        // The keyboard's focus (player slot 0) to it, or away from it.
        mui_actionFocus = 1,
        mui_actionBlur = 2,
        // Posted as mui_notificationAccessAction, count the action.
        mui_actionExpand = 3,
        mui_actionCollapse = 4,
        // A range's value a step on, back, or to a value.
        mui_actionIncrement = 5,
        mui_actionDecrement = 6,
        mui_actionSetValue = 7,
        // Its scroll containers scrolled to show it.
        mui_actionScrollIntoView = 8,
        // A scroll container a page each way, or to an offset.
        mui_actionScrollUp = 9,
        mui_actionScrollDown = 10,
        mui_actionScrollLeft = 11,
        mui_actionScrollRight = 12,
        mui_actionSetScrollOffset = 13,
        // A value text's selection set, or a range of it replaced with
        // text: offered while the host's text function gives a selection,
        // and applied by the host, not muiContext_PerformAccessAction (the text
        // component's muiPerformTextAccessAction, maul-ui/text_editor.h).
        mui_actionSetSelection = 14,
        mui_actionReplaceText = 15,
    };

    // How one node names others.
    typedef int32_t muiAccessRelation;

    enum
    {
        mui_relationLabelledBy = 0,
        mui_relationDescribedBy = 1,
        mui_relationControls = 2,
        mui_relationDetails = 3,
        mui_relationFlowTo = 4,
        // One node each; adapters read the first given.
        mui_relationActiveDescendant = 5,
        mui_relationErrorMessage = 6,
        mui_relationPopupFor = 7,
    };

    enum
    {
        MUI_ACCESS_RELATIONS = 8,
        // The most nodes a relation names.
        MUI_MAX_RELATION_TARGETS = 65535
    };

    // One node a relation names.
    typedef struct muiAccessLink
    {
        uint64_t target;
        muiAccessRelation kind;
    } muiAccessLink;

    // Whether and how a node's changes are announced, as aria-live.
    typedef int32_t muiAccessLive;

    enum
    {
        mui_liveOff = 0,
        mui_livePolite = 1,
        mui_liveAssertive = 2,
    };

    // What a node opens, as aria-haspopup.
    typedef int32_t muiAccessPopup;

    enum
    {
        mui_hasPopupNone = 0,
        mui_hasPopupMenu = 1,
        mui_hasPopupListBox = 2,
        mui_hasPopupTree = 3,
        mui_hasPopupGrid = 4,
        mui_hasPopupDialog = 5,
    };

    // Which way a node's items or values run; none says nothing.
    typedef int32_t muiAccessOrientation;

    enum
    {
        mui_orientationNone = 0,
        mui_orientationHorizontal = 1,
        mui_orientationVertical = 2,
    };

    // How a column header's column is sorted, as aria-sort.
    typedef int32_t muiAccessSort;

    enum
    {
        mui_sortNone = 0,
        mui_sortAscending = 1,
        mui_sortDescending = 2,
        mui_sortOther = 3,
    };

    // Whether a node's value is invalid, as aria-invalid.
    typedef int32_t muiAccessInvalid;

    enum
    {
        mui_invalidNone = 0,
        mui_invalidTrue = 1,
        mui_invalidGrammar = 2,
        mui_invalidSpelling = 3,
    };

    // Which current thing a node is among related ones, as aria-current.
    typedef int32_t muiAccessCurrent;

    enum
    {
        mui_currentNone = 0,
        mui_currentTrue = 1,
        mui_currentPage = 2,
        mui_currentStep = 3,
        mui_currentLocation = 4,
        mui_currentDate = 5,
        mui_currentTime = 6,
    };

    // A node's typed values. Counts, indices and positions start at 1; 0
    // gives none.
    typedef struct muiAccessValues
    {
        // A heading's or a tree item's depth.
        uint32_t level;
        // Its position among its siblings, and their count: the library
        // gives a virtual list's items theirs when the host gives none.
        uint32_t setPosition;
        uint32_t setSize;
        // A table's or a grid's rows and columns, a row's or a cell's
        // place in them, and a cell's spans.
        uint32_t rowCount;
        uint32_t columnCount;
        uint32_t rowIndex;
        uint32_t columnIndex;
        uint32_t rowSpan;
        uint32_t columnSpan;
        muiAccessLive live;
        muiAccessPopup popup;
        // The library gives a range its axis when the host gives none.
        muiAccessOrientation orientation;
        muiAccessSort sort;
        muiAccessInvalid invalid;
        muiAccessCurrent current;
    } muiAccessValues;

    // A word of a value text: its bytes from start up to end, a UAX #29
    // word segment of letters, numbers, kana or ideographs, as ICU's rule
    // status tells them.
    typedef struct muiAccessWord
    {
        size_t start;
        size_t end;
    } muiAccessWord;

    // A grapheme cluster of a value text as shown: its bytes from start up
    // to end, and its left and right edges in the node's own space (where
    // its bounds are, before its transform).
    typedef struct muiAccessCluster
    {
        size_t start;
        size_t end;
        float left;
        float right;
    } muiAccessCluster;

    // A line of a value text as shown: its top and bottom in the node's
    // own space, and its first cluster; its clusters run up to the next
    // line's first. A line too far from what is shown may have its
    // clusters left out (omitted): its characters are then placed only
    // by the line, across the node.
    typedef struct muiAccessLineBox
    {
        float top;
        float bottom;
        uint32_t firstCluster;
        bool omitted;
    } muiAccessLineBox;

    // Where a value text is selected, and where its lines and words are:
    // byte offsets into the text, at the starts of characters; and where
    // it is shown.
    typedef struct muiAccessTextMarks
    {
        // The selection, the caret at its focus, when selected says so:
        // the text is being edited.
        size_t anchor;
        size_t focus;
        bool selected;
        // Where each line starts, ascending from 0, as the text is shown;
        // NULL for none given.
        const size_t* lineStarts;
        uint32_t lineCount;
        // Its words, in order, none overlapping; NULL for none.
        const muiAccessWord* words;
        uint32_t wordCount;
        // Where it is shown, with its lines: a box each line (lineCount of
        // them), and its clusters line after line, each line's left to
        // right; NULL for none given.
        const muiAccessLineBox* lineBoxes;
        const muiAccessCluster* clusters;
        uint32_t clusterCount;
    } muiAccessTextMarks;

    // A node as an update sends it: everything it is, whole.
    typedef struct muiAccessNode
    {
        // Its node's id, generation in the high half and index in the
        // low (muiNode_GetAccessId).
        uint64_t id;
        muiRole role;
        muiAccessFlags flags;
        // A bit per muiAccessAction it takes.
        uint32_t actions;
        // Its border box in its own space, and the transform from that
        // space to its parent's: its place less the parent's scroll.
        muiRect bounds;
        muiDrawTransform transform;
        // With mui_accessNumeric: the value, its limits and step.
        float value;
        float minimum;
        float maximum;
        float step;
        // With mui_accessScrolls: the offset and its largest, the
        // smallest being 0.
        float scrollX;
        float scrollY;
        float scrollXMax;
        float scrollYMax;
        // Its typed values, the host's and the library's.
        muiAccessValues values;
        // Its texts by muiAccessTextKind with their lengths, NULL for
        // none: the host's end in a NUL, the text function's need not.
        const char* text[MUI_ACCESS_TEXTS];
        size_t textLength[MUI_ACCESS_TEXTS];
        // Its value text's selection, lines and words, as the host's text
        // function gives them; none for a value the host set.
        muiAccessTextMarks marks;
        // The nodes it names, in order of kind, then as the host gave
        // them; NULL for none.
        const muiAccessLink* links;
        uint32_t linkCount;
        // Its children, in order: ids from the update's children.
        uint32_t firstChild;
        uint32_t childCount;
    } muiAccessNode;

    // An update: the nodes that changed since the last for the root, or
    // every node in the first. A node leaves the tree when its parent no
    // longer lists it. Valid until the next call that edits the context.
    typedef struct muiAccessUpdate
    {
        const muiAccessNode* const* nodes;
        uint32_t nodeCount;
        const uint64_t* children;
        // The root's id in the first update after enabling, else 0.
        uint64_t root;
        // The node with the keyboard's focus, or the root.
        uint64_t focus;
        // How many ids children holds: muiAccessTree_Apply refuses a node
        // whose children reach past it. muiNode_BuildAccessUpdate sets it,
        // and a host building an update should too. With childCount 0 the
        // children array's length is not stated, so Apply cannot check
        // firstChild and childCount against it, and keeping them in range
        // is the caller's.
        uint32_t childCount;
    } muiAccessUpdate;

    // A request an adapter queued for the host to apply.
    typedef struct muiAccessRequest
    {
        muiAccessAction action;
        uint64_t target;
        // For mui_actionSetValue.
        float value;
        // For mui_actionSetScrollOffset.
        float x;
        float y;
        // For mui_actionSetSelection, the selection, the caret at the
        // focus; for mui_actionReplaceText, the range replaced, either
        // way round, and the UTF-8 text put there, valid while the
        // request is applied. Byte offsets into the value text.
        size_t anchor;
        size_t focus;
        const char* text;
        size_t length;
    } muiAccessRequest;

    // Performs an action a client asked for, by muiContext_PerformAccessAction or
    // its own means; true when it did. Each adapter's def says when it is
    // called. It may call the context, not the adapter's functions that
    // change it.
    typedef bool (*muiAccessActionFunction)(void* user, const muiAccessRequest* request);

    // What host content reads as: its text, and where it is selected and
    // where its lines and words are.
    typedef struct muiAccessContent
    {
        const char* text;
        size_t length;
        muiAccessTextMarks marks;
    } muiAccessContent;

    /// The host's function for what host content reads as: a node's text,
    /// such as a text block's, with its selection, valid until the host
    /// edits it. Given shown, the part of the node not clipped away by
    /// its scrolling ancestors, in its own space, its lines, words and
    /// clusters too, valid as long; clusters may be left out of lines far
    /// from shown, so a long text costs what is near the screen. It runs
    /// inside muiNode_BuildAccessUpdate, as the measure function runs inside
    /// layout, and may read the context, not change it (a function that
    /// would answers mui_errorBusy); shown is given only for a
    /// node the update sends, NULL otherwise. The text must be well-formed
    /// UTF-8 of at most MUI_MAX_TEXT_BYTES; other text is left out, and
    /// marks out of order or past it are.
    typedef bool (*muiAccessTextFunction)(void* user, muiNodeId nodeId, uint64_t hostKey,
                                          const muiRect* shown, muiAccessContent* contentOut);

    /// The accessibility id of a node.
    ///
    /// @param nodeId  The node.
    /// @return Its id.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API uint64_t muiNode_GetAccessId(muiNodeId nodeId);

    /// The node of an accessibility id.
    ///
    /// @param id  The id.
    /// @return Its node.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API muiNodeId muiGetNodeOfAccessId(uint64_t id);

    /// Sets the function host content's text comes from: a node whose
    /// content is the host's (maul-ui/layout.h's mui_contentHost) and
    /// whose value text the host did not set reads as what it returns,
    /// and as a label when the host gave it no role. NULL reads nothing.
    ///
    /// @param context   The context.
    /// @param function  The function, or NULL.
    /// @param user      Passed to it.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL context;
    ///         `mui_errorBusy` while the context is busy.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiContext_SetAccessTextFunction(muiContext* context,
                                                                     muiAccessTextFunction function,
                                                                     void* user);

    /// Tells the accessibility tree what the host's text function gives
    /// for a node changed while its content did not: its selection
    /// moved. muiNode_MarkContentChanged tells it too; the text editor's
    /// functions that take a node (maul-ui/text_editor.h) tell it
    /// themselves.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL context or the null
    ///         id; `mui_errorBusy` while the context is busy; `mui_errorStale`
    ///         for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_MarkAccessChanged(muiContext* context,
                                                              muiNodeId nodeId);

    /// Starts or stops building updates for a root's tree. Started, the
    /// next update is whole; starting a started root makes its next update
    /// whole again, as when an adapter starts over. The first root started
    /// allocates a copy of each node as last sent and the update's
    /// buffers, and the last root stopped frees them.
    ///
    /// @param context  The context.
    /// @param rootId   A node without a parent.
    /// @param enable   Whether to build its updates.
    /// @return `mui_success`; `mui_empty` when stopping a root not started;
    ///         `mui_errorCapacity` when starting one while `limits.accessRoots`
    ///         roots are, or when memory runs out; `mui_errorInvalid` for a
    ///         NULL context, the null id, or starting a node with a parent;
    ///         `mui_errorBusy` while the context is busy; `mui_errorStale` when
    ///         starting a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_EnableAccess(muiContext* context, muiNodeId rootId,
                                                         bool enable);

    /// Returns whether updates are built for a root's tree.
    ///
    /// @param context  The context.
    /// @param rootId   The root.
    /// @return Whether they are; false for a NULL context or a stale id.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_API bool muiNode_IsAccessEnabled(const muiContext* context, muiNodeId rootId);

    /// Builds the update for an enabled root after its layout: the nodes
    /// whose role, texts, flags, actions, bounds, transform, values or
    /// children changed since the last update, each whole.
    ///
    /// @param context    The context.
    /// @param rootId     The root.
    /// @param updateOut  Receives the update. Zeroed on failure but
    ///                   `mui_errorBusy`, which leaves it.
    /// @return `mui_success`; `mui_empty` for a root not enabled;
    ///         `mui_errorInvalid` for a NULL argument or the null id;
    ///         `mui_errorBusy` while the context is busy; `mui_errorStale` for
    ///         a root that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_BuildAccessUpdate(muiContext* context, muiNodeId rootId,
                                                              muiAccessUpdate* updateOut);

    /// Applies a request to a node that takes its action.
    ///
    /// @param context     The context.
    /// @param request     The request.
    /// @param handledOut  Receives whether it did anything: a click a widget
    ///                    handled, a focus or value or offset that moved, a
    ///                    request posted. May be NULL. False on failure but
    ///                    `mui_errorBusy`, which leaves it.
    /// @return `mui_success`; `mui_empty` for a node that does not take the
    ///         action, and for the text actions, which the host applies;
    ///         `mui_errorInvalid` for a NULL context or request or an unknown
    ///         action, counted as misuse; `mui_errorFormat` for a value or
    ///         point that is not finite, counted as none, since a client
    ///         sends it;
    ///         `mui_errorBusy` while the context is busy or its event function
    ///         runs; `mui_errorStale` for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiContext_PerformAccessAction(muiContext* context,
                                                                   const muiAccessRequest* request,
                                                                   bool* handledOut);

    /// Sets a node's role.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @param role     The role, at most MUI_ROLE_LAST.
    /// @return `mui_success`; `mui_errorCapacity` when `limits.accessNodes`
    ///         nodes have accessibility data; `mui_errorInvalid` for a NULL
    ///         context, the null id or an unknown role; `mui_errorBusy` while
    ///         the context is busy; `mui_errorStale` for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_SetAccessRole(muiContext* context, muiNodeId nodeId,
                                                          muiRole role);

    /// Reads a node's role: mui_roleGeneric for one the host gave none.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @param roleOut  Receives the role. 0 on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or
    ///         the null id; `mui_errorStale` for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_GetAccessRole(const muiContext* context,
                                                          muiNodeId nodeId, muiRole* roleOut);

    /// Sets one of a node's texts; a length of 0 clears it. The text is
    /// copied.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @param kind     Which text.
    /// @param text     UTF-8, non-NULL when length is not 0, without NUL.
    /// @param length   Its length in bytes, at most MUI_MAX_TEXT_BYTES.
    /// @return `mui_success`; `mui_errorCapacity` when `limits.accessNodes`
    ///         nodes have accessibility data or memory runs out;
    ///         `mui_errorInvalid` for a NULL context, the null id, an unknown
    ///         kind, or text that is not UTF-8 or holds a NUL; `mui_errorLimit`
    ///         for a length past MUI_MAX_TEXT_BYTES; `mui_errorBusy`
    ///         while the context is busy; `mui_errorStale` for a node that is
    ///         gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_SetAccessText(muiContext* context, muiNodeId nodeId,
                                                          muiAccessTextKind kind, const char* text,
                                                          size_t length);

    /// Reads one of a node's texts.
    ///
    /// @param context    The context.
    /// @param nodeId     The node.
    /// @param kind       Which text.
    /// @param textOut    Receives it, NUL-terminated, valid until it is set
    ///                   again or the node is destroyed. NULL on failure.
    /// @param lengthOut  Receives its length. 0 on failure.
    /// @return `mui_success`; `mui_empty` for none; `mui_errorInvalid` for
    ///         a NULL argument, the null id or an unknown kind;
    ///         `mui_errorStale` for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_GetAccessText(const muiContext* context,
                                                          muiNodeId nodeId, muiAccessTextKind kind,
                                                          const char** textOut, size_t* lengthOut);

    /// Sets a node's flags, those the host sets.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @param flags    Within MUI_ACCESS_HOST_FLAGS.
    /// @return `mui_success`; `mui_errorCapacity` when `limits.accessNodes`
    ///         nodes have accessibility data; `mui_errorInvalid` for a NULL
    ///         context, the null id or a flag outside those; `mui_errorBusy`
    ///         while the context is busy; `mui_errorStale` for a node that is
    ///         gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_SetAccessFlags(muiContext* context, muiNodeId nodeId,
                                                           muiAccessFlags flags);

    /// Reads the flags the host set on a node.
    ///
    /// @param context   The context.
    /// @param nodeId    The node.
    /// @param flagsOut  Receives them; 0 for none and on failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or
    ///         the null id; `mui_errorStale` for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_GetAccessFlags(const muiContext* context,
                                                           muiNodeId nodeId,
                                                           muiAccessFlags* flagsOut);

    /// Names other nodes from a node by one relation, replacing those it
    /// named by it; a count of 0 clears it. The ids are copied; a node
    /// named that is destroyed later stays named, and adapters pass over
    /// ids they do not hold.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @param kind     The relation.
    /// @param targets  The nodes, non-NULL when count is not 0.
    /// @param count    How many, at most MUI_MAX_RELATION_TARGETS.
    /// @return `mui_success`; `mui_errorCapacity` when `limits.accessNodes`
    ///         nodes have accessibility data or memory runs out;
    ///         `mui_errorInvalid` for a NULL context, the null id as the node
    ///         or a target or an unknown kind; `mui_errorLimit` for more than
    ///         MUI_MAX_RELATION_TARGETS targets; `mui_errorBusy` while the
    ///         context is busy; `mui_errorStale` for a node or a target that is
    ///         gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_SetAccessRelation(muiContext* context, muiNodeId nodeId,
                                                              muiAccessRelation kind,
                                                              const muiNodeId* targets,
                                                              uint32_t count);

    /// Reads the nodes a node names by one relation.
    ///
    /// @param context     The context.
    /// @param nodeId      The node.
    /// @param kind        The relation.
    /// @param targetsOut  Receives the nodes; may be NULL when capacity is 0.
    ///                    Zeroed over capacity unless the call answers
    ///                    `mui_success` or `mui_errorBusy`.
    /// @param capacity    Room in targetsOut.
    /// @param countOut    Receives how many it names, whatever the room. 0 on
    ///                    any other failure.
    /// @return `mui_success`; `mui_errorCapacity` when they do not fit;
    ///         `mui_errorInvalid` for a NULL argument, the null id or an
    ///         unknown kind; `mui_errorStale`
    ///         for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult
    muiNode_GetAccessRelation(const muiContext* context, muiNodeId nodeId, muiAccessRelation kind,
                              muiNodeId* targetsOut, uint32_t capacity, uint32_t* countOut);

    /// The default values: none of them.
    ///
    /// @return The values.
    /// @par Thread safety
    /// Safe from any thread.
    MUI_API muiAccessValues muiDefaultAccessValues(void);

    /// Sets a node's typed values.
    ///
    /// @param context  The context.
    /// @param nodeId   The node.
    /// @param values   The values, each enum within its own.
    /// @return `mui_success`; `mui_errorCapacity` when `limits.accessNodes`
    ///         nodes have accessibility data; `mui_errorInvalid` for a NULL
    ///         argument, the null id or an enum outside its values;
    ///         `mui_errorBusy` while the context is busy; `mui_errorStale` for
    ///         a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_SetAccessValues(muiContext* context, muiNodeId nodeId,
                                                            const muiAccessValues* values);

    /// Reads the typed values the host set on a node.
    ///
    /// @param context    The context.
    /// @param nodeId     The node.
    /// @param valuesOut  Receives them; the defaults for none. Zeroed on
    ///                   failure.
    /// @return `mui_success`; `mui_errorInvalid` for a NULL argument or
    ///         the null id; `mui_errorStale` for a node that is gone.
    /// @par Thread safety
    /// Safe from any thread; the context is used by one thread at a time.
    MUI_NODISCARD MUI_API muiResult muiNode_GetAccessValues(const muiContext* context,
                                                            muiNodeId nodeId,
                                                            muiAccessValues* valuesOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_UI_ACCESS_H
