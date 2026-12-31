// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Comparing two records of a node, for the adapters that tell what an
// update changed.

#ifndef MAUL_UI_SRC_ACCESS_RECORD_H
#define MAUL_UI_SRC_ACCESS_RECORD_H

#include "maul-ui/access.h"
#include "maul-ui/access_tree.h"

#include <stdbool.h>

// Whether two records' texts of a kind differ. The texts end in a NUL.
MUI_NODISCARD bool muiRecordTextDiffers(const muiAccessNode* old, const muiAccessNode* now,
                                        muiAccessTextKind kind);

// Whether a role takes its name from what is inside it: ARIA 1.2's roles
// supporting name from content (accname 1.2, step 2F). A list item's
// name is its author's alone.
MUI_NODISCARD bool muiRecordIsNamedByContents(muiRole role);

// Whether a node's value text is its name, or the start of it: a button's
// own text, say, with no label, or one that says the same, and no node
// that labels it. Given as a value too, it would be said twice. Text being
// edited is a value, whatever the role.
MUI_NODISCARD bool muiRecordValueIsName(const muiAccessNode* node);

// The value text to give a platform: NULL for none, or where it is the
// name. A label's stays: each adapter gives static text its own way.
const char* muiRecordValueTextOf(const muiAccessNode* node);

// Whether the value text to give differs between two records.
MUI_NODISCARD bool muiRecordValueDiffers(const muiAccessNode* old, const muiAccessNode* now);

// The text a record names its node by: its label, or the value of a label
// node or of one its value names, while that is edited too.
muiAccessTextKind muiRecordNameKindOf(const muiAccessNode* node);

// Whether the record's own name changed: its text, or which text it is.
MUI_NODISCARD bool muiRecordNameDiffers(const muiAccessNode* old, const muiAccessNode* now);

// The focus a platform is shown: the tree's focus, or the active
// descendant it names (mui_relationActiveDescendant) when the tree holds
// it, as browsers show aria-activedescendant; 0 for none.
uint64_t muiRecordActiveFocus(const muiAccessTree* tree);

#endif // MAUL_UI_SRC_ACCESS_RECORD_H
