// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Comparing two records of a node.

#include "access_record.h"

#include <string.h>

bool muiRecordTextDiffers(const muiAccessNode* old, const muiAccessNode* now,
                          muiAccessTextKind kind)
{
    const char* a = old->text[kind] != nullptr ? old->text[kind] : "";
    const char* b = now->text[kind] != nullptr ? now->text[kind] : "";
    return strcmp(a, b) != 0;
}

bool muiRecordIsNamedByContents(muiRole role)
{
    switch (role)
    {
    case mui_roleButton:
    case mui_roleDefaultButton:
    case mui_roleCheckBox:
    case mui_roleRadioButton:
    case mui_roleSwitch:
    case mui_roleLink:
    case mui_roleMenuItem:
    case mui_roleMenuItemCheckBox:
    case mui_roleMenuItemRadio:
    case mui_roleTab:
    case mui_roleCell:
    case mui_roleGridCell:
    case mui_roleRowHeader:
    case mui_roleColumnHeader:
    case mui_roleRow:
    case mui_roleListBoxOption:
    case mui_roleTreeItem:
    case mui_roleTooltip:
    case mui_roleHeading:
        return true;
    default:
        return false;
    }
}

MUI_NODISCARD static bool HasLabeller(const muiAccessNode* node)
{
    for (uint32_t i = 0; i < node->linkCount; i++)
    {
        if (node->links[i].kind == mui_relationLabelledBy)
        {
            return true;
        }
    }
    return false;
}

// Whether a node with no label takes its name from its value text.
MUI_NODISCARD static bool IsNamedByValue(const muiAccessNode* node)
{
    return node->text[mui_accessLabel] == nullptr && node->text[mui_accessValue] != nullptr &&
           (node->flags & mui_accessNumeric) == 0 && muiRecordIsNamedByContents(node->role) &&
           !HasLabeller(node);
}

bool muiRecordValueIsName(const muiAccessNode* node)
{
    const char* value = node->text[mui_accessValue];
    const char* label = node->text[mui_accessLabel];
    if (value == nullptr || node->marks.selected || (node->flags & mui_accessNumeric) != 0 ||
        !muiRecordIsNamedByContents(node->role))
    {
        return false;
    }
    return label != nullptr ? strcmp(label, value) == 0 : IsNamedByValue(node);
}

const char* muiRecordValueTextOf(const muiAccessNode* node)
{
    return muiRecordValueIsName(node) ? nullptr : node->text[mui_accessValue];
}

bool muiRecordValueDiffers(const muiAccessNode* old, const muiAccessNode* now)
{
    const char* a = muiRecordValueTextOf(old);
    const char* b = muiRecordValueTextOf(now);
    return strcmp(a != nullptr ? a : "", b != nullptr ? b : "") != 0;
}

muiAccessTextKind muiRecordNameKindOf(const muiAccessNode* node)
{
    bool own = node->role == mui_roleLabel || IsNamedByValue(node);
    return node->text[mui_accessLabel] == nullptr && own ? mui_accessValue : mui_accessLabel;
}

bool muiRecordNameDiffers(const muiAccessNode* old, const muiAccessNode* now)
{
    muiAccessTextKind kind = muiRecordNameKindOf(now);
    if (muiRecordNameKindOf(old) == kind && IsNamedByValue(now))
    {
        // Typed into, it tells of its value; the name when that ends.
        if (now->marks.selected || old->marks.selected)
        {
            return !now->marks.selected;
        }
    }
    return muiRecordNameKindOf(old) != kind || muiRecordTextDiffers(old, now, kind);
}

uint64_t muiRecordActiveFocus(const muiAccessTree* tree)
{
    uint64_t focus = muiAccessTree_GetFocus(tree);
    const muiAccessNode* node = muiAccessTree_Find(tree, focus);
    for (uint32_t i = 0; node != nullptr && i < node->linkCount; i++)
    {
        const muiAccessLink* link = &node->links[i];
        if (link->kind == mui_relationActiveDescendant &&
            muiAccessTree_Find(tree, link->target) != nullptr)
        {
            return link->target;
        }
    }
    return focus;
}
