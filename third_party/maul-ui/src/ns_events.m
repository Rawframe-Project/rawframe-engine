// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright 2022 The AccessKit Authors. All rights reserved. (AccessKit)
//
// The NSAccessibility adapter's notifications, as AccessKit posts them: a
// title or a value changed on the node's object, the focused element
// changed on the one focused, an element destroyed when its node goes, the
// layout changed when the shown tree may have, an announcement on the
// window for a live node's new name, with a high priority when it is
// assertive, and the selected text changed when an edited text's selection
// or caret moves.
//
// Altered from the macOS adapter's event.rs in AccessKit.
// Theirs: which notification tells which change, on which object, and an
// announcement's priority.
// Ours: C and Objective-C, what counts as a change, static text's name as
// its value, the order, and the layout's notification.
// Their license is in LICENSES/MIT-accesskit.txt.

#include "access_record.h"
#include "ns.h"

MUI_NODISCARD static bool ValueChanged(const muiAccessNode* old, const muiAccessNode* node)
{
    const uint32_t state = mui_accessChecked | mui_accessMixed;
    bool numeric = (node->flags & mui_accessNumeric) != 0;
    return ((old->flags ^ node->flags) & state) != 0 || (numeric && old->value != node->value) ||
           muiRecordValueDiffers(old, node);
}

// Says a live node's name on the window.
static void Announce(const muiNsAdapter* adapter, const muiAccessNode* node)
{
    NSWindow* window = [adapter->view window];
    NSString* name = muiNsNameOf(adapter, node->id);
    if (window == nil || name == nil)
    {
        return;
    }
    NSAccessibilityPriorityLevel priority = node->values.live == mui_liveAssertive
                                                ? NSAccessibilityPriorityHigh
                                                : NSAccessibilityPriorityMedium;
    NSDictionary* info = @{
        NSAccessibilityAnnouncementKey : name,
        NSAccessibilityPriorityKey : [NSNumber numberWithInteger:priority],
    };
    adapter->post(window, NSAccessibilityAnnouncementRequestedNotification, info);
}

// Whether an edited text's selection or caret moved.
MUI_NODISCARD static bool SelectionMoved(const muiAccessNode* old, const muiAccessNode* node)
{
    return old->marks.selected != node->marks.selected ||
           (node->marks.selected &&
            (old->marks.anchor != node->marks.anchor || old->marks.focus != node->marks.focus));
}

void muiNsTellUpdated(muiNsAdapter* adapter, const muiAccessNode* old, const muiAccessNode* node)
{
    bool named = muiRecordNameDiffers(old, node);
    bool valued = ValueChanged(old, node);
    bool selected = SelectionMoved(old, node);
    MUIAccessibilityNode* object =
        named || valued || selected ? muiNsObjectOf(adapter, node->id) : nil;
    if (object == nil)
    {
        return;
    }
    // Static text's name is its value.
    bool text = [muiNsRoleOf(node) isEqualToString:NSAccessibilityStaticTextRole];
    if (named)
    {
        adapter->post(object,
                      text ? NSAccessibilityValueChangedNotification
                           : NSAccessibilityTitleChangedNotification,
                      nil);
    }
    if (valued && !(named && text))
    {
        adapter->post(object, NSAccessibilityValueChangedNotification, nil);
    }
    if (named && node->values.live != mui_liveOff)
    {
        Announce(adapter, node);
    }
    // After the value, so the selection is read in the new text.
    if (selected)
    {
        adapter->post(object, NSAccessibilitySelectedTextChangedNotification, nil);
    }
}

void muiNsTellDestroyed(const muiNsAdapter* adapter, MUIAccessibilityNode* object)
{
    adapter->post(object, NSAccessibilityUIElementDestroyedNotification, nil);
}

void muiNsTellLayout(muiNsAdapter* adapter)
{
    MUIAccessibilityNode* root = muiNsObjectOf(adapter, muiAccessTree_GetRoot(adapter->tree));
    if (root != nil)
    {
        adapter->post(root, NSAccessibilityLayoutChangedNotification, nil);
    }
}

void muiNsTellFocus(muiNsAdapter* adapter)
{
    MUIAccessibilityNode* focus = muiNsObjectOf(adapter, muiRecordActiveFocus(adapter->tree));
    if (focus != nil)
    {
        adapter->post(focus, NSAccessibilityFocusedUIElementChangedNotification, nil);
    }
}
