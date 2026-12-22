// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The public node functions: argument checks and refusals around the
// node store.

#include "maul-ui/node.h"

#include "context.h"
#include "focus.h"
#include "fpenv.h"
#include "inherit.h"
#include "layout_node.h"
#include "pointer.h"
#include "property.h"
#include "style_store.h"
#include "tree.h"

#include "maul-ui/layout.h"
#include "maul-ui/text_style.h"
#include "maul-ui/visual.h"

#include <string.h>

#define NODE_DEF_COOKIE 0x6D756E64u // "mund"

MUI_NODISCARD static bool IsNull(muiNodeId nodeId)
{
    return nodeId.index1 == 0;
}

// The slot of a live node for a query, or 0.
static uint32_t ResolveQuery(const muiContext* context, muiNodeId nodeId)
{
    return context != nullptr ? muiTreeResolve(&context->tree, nodeId) : 0;
}

muiNodeDef muiDefaultNodeDef(void)
{
    return (muiNodeDef){.cookie = NODE_DEF_COOKIE};
}

static muiResult CreateNode(muiContext* context, const muiNodeDef* def, muiNodeId* nodeOut)
{
    if (context == nullptr)
    {
        return mui_errorInvalid;
    }
    if (def == nullptr || nodeOut == nullptr || def->cookie != NODE_DEF_COOKIE)
    {
        return muiRefuse(context);
    }
    uint32_t slot = muiTreeCreate(&context->tree, def->hostKey);
    if (slot == 0)
    {
        return mui_errorCapacity;
    }
    // The defaults are copied in place from the library's own: a public
    // default function returns a copy, which would be copied again.
    muiLayoutNode* layout = &context->layout[slot - 1];
    memset(layout, 0, sizeof *layout);
    layout->style = *muiLayoutDefaults();
    context->style.nodes[slot - 1] = (muiNodeStyle){0};
    context->visual[slot - 1] = *muiVisualDefaults();
    context->text[slot - 1] = *muiTextDefaults();
    context->textRecords[slot - 1] = muiRootTextRecord();
    // muiDefaultInteractionStyle's, written in place.
    context->interaction[slot - 1] = (muiInteractionStyle){.hitMode = mui_hitAuto};
    context->scrolls[slot - 1] = (muiScrollState){0};
    context->lists.items[slot - 1] = 0;
    // Never painted: what the slot's last node painted would make a box
    // in the same place read as unmoved, and the box would not be sent to
    // assistive technology (MarkMoved in solve.c).
    context->draw.states[slot - 1] = (muiPaintState){0};
    *nodeOut = muiTreeIdOf(&context->tree, slot);
    return mui_success;
}

muiResult muiCreateNode(muiContext* context, const muiNodeDef* def, muiNodeId* nodeOut)
{
    if (nodeOut != nullptr)
    {
        memset(nodeOut, 0, sizeof *nodeOut);
    }
    muiResult status = muiEnter(context);
    if (status == mui_success)
    {
        status = CreateNode(context, def, nodeOut);
        muiLeave(context);
    }
    return status;
}

static muiResult DestroyNode(muiContext* context, muiNodeId nodeId)
{
    if (context == nullptr)
    {
        return mui_errorInvalid;
    }
    muiResult status = mui_success;
    uint32_t slot = muiResolveEdit(context, nodeId, &status);
    if (slot != 0)
    {
        // A focus inside goes back to what opened a layer destroyed.
        muiNodeId returns[MUI_MAX_PLAYERS];
        muiFocusReturns(context, slot, returns);
        muiPointersTaken taken = muiPointersOff(context, slot);
        muiTreeDestroy(&context->tree, slot);
        muiPointersOn(context, taken);
        muiNoteDestroyed(context);
        muiFocusGiveBack(context, returns);
    }
    return status;
}

static MUI_NOINLINE muiResult DestroyNodeWorker(muiContext* context, muiNodeId nodeId)
{
    muiResult status = muiEnter(context);
    if (status == mui_success)
    {
        status = DestroyNode(context, nodeId);
        muiLeave(context);
    }
    return status;
}

muiResult muiDestroyNode(muiContext* context, muiNodeId nodeId)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = DestroyNodeWorker(context, nodeId);
    muiFloatEnvLeave(floatEnv);
    return result;
}

bool muiNode_IsValid(const muiContext* context, muiNodeId nodeId)
{
    return ResolveQuery(context, nodeId) != 0;
}

static muiResult NodeInsertChild(muiContext* context, muiNodeId parentId, muiNodeId childId,
                                 muiNodeId beforeId)
{
    if (context == nullptr)
    {
        return mui_errorInvalid;
    }
    muiResult status = mui_success;
    uint32_t parent = muiResolveEdit(context, parentId, &status);
    if (parent == 0)
    {
        return status;
    }
    uint32_t child = muiResolveEdit(context, childId, &status);
    if (child == 0)
    {
        return status;
    }
    uint32_t before = 0;
    if (!IsNull(beforeId))
    {
        before = muiTreeResolve(&context->tree, beforeId);
        if (before == 0)
        {
            return mui_errorStale;
        }
    }
    muiTree* tree = &context->tree;
    if (muiTreeAt(tree, child)->links.parent != 0 || muiTreeIsAncestor(tree, child, parent) ||
        (before != 0 && muiTreeAt(tree, before)->links.parent != parent))
    {
        return muiRefuse(context);
    }
    muiPointersTaken taken = muiPointersOff(context, child);
    muiTreeInsert(tree, parent, child, before);
    muiPointersOn(context, taken);
    context->style.nodes[child - 1].edited = true;
    return mui_success;
}

static MUI_NOINLINE muiResult NodeInsertChildWorker(muiContext* context, muiNodeId parentId,
                                                    muiNodeId childId, muiNodeId beforeId)
{
    muiResult status = muiEnter(context);
    if (status == mui_success)
    {
        status = NodeInsertChild(context, parentId, childId, beforeId);
        muiLeave(context);
    }
    return status;
}

muiResult muiNode_InsertChild(muiContext* context, muiNodeId parentId, muiNodeId childId,
                              muiNodeId beforeId)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = NodeInsertChildWorker(context, parentId, childId, beforeId);
    muiFloatEnvLeave(floatEnv);
    return result;
}

static muiResult NodeDetach(muiContext* context, muiNodeId nodeId)
{
    if (context == nullptr)
    {
        return mui_errorInvalid;
    }
    muiResult status = mui_success;
    uint32_t slot = muiResolveEdit(context, nodeId, &status);
    if (slot != 0)
    {
        muiPointersTaken taken = muiPointersOff(context, slot);
        muiTreeDetach(&context->tree, slot);
        muiPointersOn(context, taken);
    }
    return status;
}

static MUI_NOINLINE muiResult NodeDetachWorker(muiContext* context, muiNodeId nodeId)
{
    muiResult status = muiEnter(context);
    if (status == mui_success)
    {
        status = NodeDetach(context, nodeId);
        muiLeave(context);
    }
    return status;
}

muiResult muiNode_Detach(muiContext* context, muiNodeId nodeId)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = NodeDetachWorker(context, nodeId);
    muiFloatEnvLeave(floatEnv);
    return result;
}

// The links of a live node, or NULL.
static const muiTreeLinks* LinksOf(const muiContext* context, muiNodeId nodeId)
{
    uint32_t slot = ResolveQuery(context, nodeId);
    return slot != 0 ? &muiTreeAt(&context->tree, slot)->links : nullptr;
}

muiNodeId muiNode_GetParent(const muiContext* context, muiNodeId nodeId)
{
    const muiTreeLinks* links = LinksOf(context, nodeId);
    return links != nullptr ? muiTreeIdOf(&context->tree, links->parent) : (muiNodeId){0, 0};
}

muiNodeId muiNode_GetFirstChild(const muiContext* context, muiNodeId nodeId)
{
    const muiTreeLinks* links = LinksOf(context, nodeId);
    return links != nullptr ? muiTreeIdOf(&context->tree, links->firstChild) : (muiNodeId){0, 0};
}

muiNodeId muiNode_GetLastChild(const muiContext* context, muiNodeId nodeId)
{
    const muiTreeLinks* links = LinksOf(context, nodeId);
    return links != nullptr ? muiTreeIdOf(&context->tree, links->lastChild) : (muiNodeId){0, 0};
}

muiNodeId muiNode_GetNextSibling(const muiContext* context, muiNodeId nodeId)
{
    const muiTreeLinks* links = LinksOf(context, nodeId);
    return links != nullptr ? muiTreeIdOf(&context->tree, links->next) : (muiNodeId){0, 0};
}

muiNodeId muiNode_GetPreviousSibling(const muiContext* context, muiNodeId nodeId)
{
    const muiTreeLinks* links = LinksOf(context, nodeId);
    return links != nullptr ? muiTreeIdOf(&context->tree, links->previous) : (muiNodeId){0, 0};
}

uint32_t muiNode_GetChildCount(const muiContext* context, muiNodeId nodeId)
{
    const muiTreeLinks* links = LinksOf(context, nodeId);
    return links != nullptr ? links->childCount : 0;
}

uint64_t muiNode_GetHostKey(const muiContext* context, muiNodeId nodeId)
{
    uint32_t slot = ResolveQuery(context, nodeId);
    return slot != 0 ? muiTreeAt(&context->tree, slot)->hostKey : 0;
}
