// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The UIAccessibility adapter: making it, applying updates, the element
// and container objects it holds by id, and where nodes lie on the screen.
// Objects are made when first asked for; those whose node goes are let go,
// their adapter cleared, so that a client still holding one gets nothing.

#include "access_record.h"
#include "access_text.h"
#include "allocator.h"
#include "fpenv.h"
#include "host_call.h"
#include "invariant.h"
#include "uikit.h"

#include <stdalign.h>

static void Post(UIAccessibilityNotifications notification, id argument)
{
    UIAccessibilityPostNotification(notification, argument);
}

MUI_NODISCARD static bool IsValid(const muiUikitAdapterDef* def)
{
    return muiIsAllocatorValid(&def->allocator) && def->nodes != 0 && def->view != nullptr &&
           def->action != nullptr && def->scale > 0.0f;
}

// Each map is at most half full.
static uint32_t MapSizeOf(uint32_t nodes)
{
    uint32_t size = 2;
    while (size < 2 * nodes)
    {
        size *= 2;
    }
    return size;
}

static size_t SizeOf(uint32_t nodes)
{
    size_t map = MapSizeOf(nodes);
    return sizeof(muiUikitAdapter) + (size_t)nodes * sizeof(uint64_t) +
           2 * map * (sizeof(uint64_t) + sizeof(void*));
}

static void LayMaps(muiUikitAdapter* adapter)
{
    uint32_t map = MapSizeOf(adapter->nodes);
    uint64_t* keys = adapter->scratch + adapter->nodes;
    void** values = (void**)(keys + map);
    muiIdMapInit(&adapter->elementById, keys, values, map);
    uint64_t* more = (uint64_t*)(values + map);
    muiIdMapInit(&adapter->containerById, more, (void**)(more + map), map);
}

static MUI_NOINLINE muiResult CreateUikitAdapterWorker(const muiUikitAdapterDef* def,
                                                       muiUikitAdapter** adapterOut)
{
    if (adapterOut != nullptr)
    {
        *adapterOut = nullptr;
    }
    if (def == nullptr || adapterOut == nullptr || def->cookie != MUI_UIKIT_ADAPTER_DEF_COOKIE)
    {
        return mui_errorInvalid;
    }
    // Another version's def may be of another layout: nothing past the
    // version is read.
    if (def->version != MUI_ABI_VERSION)
    {
        return mui_errorVersion;
    }
    if (!IsValid(def))
    {
        return mui_errorInvalid;
    }
    if (def->nodes > MUI_MAX_ACCESS_NODES)
    {
        return mui_errorLimit;
    }
    size_t size = SizeOf(def->nodes);
    unsigned char* block = muiAllocate(&def->allocator, size, alignof(max_align_t));
    if (block == nullptr)
    {
        return mui_errorCapacity;
    }
    muiUikitAdapter* adapter = (muiUikitAdapter*)block;
    *adapter = (muiUikitAdapter){
        .allocator = def->allocator,
        .blockSize = size,
        .scale = def->scale,
        .action = def->action,
        .user = def->user,
        .nodes = def->nodes,
        .scratch = (uint64_t*)(block + sizeof(muiUikitAdapter)),
        .post = Post,
    };
    LayMaps(adapter);
    muiAccessTreeDef treeDef = muiDefaultAccessTreeDef();
    treeDef.allocator = def->allocator;
    treeDef.nodes = def->nodes;
    muiResult status = muiCreateAccessTree(&treeDef, &adapter->tree);
    if (status != mui_success)
    {
        muiRelease(&def->allocator, block, size, alignof(max_align_t));
        return status;
    }
    adapter->view = [(UIView*)def->view retain];
    *adapterOut = adapter;
    return mui_success;
}

muiResult muiCreateUikitAdapter(const muiUikitAdapterDef* def, muiUikitAdapter** adapterOut)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = CreateUikitAdapterWorker(def, adapterOut);
    muiFloatEnvLeave(floatEnv);
    return result;
}

// Lets an object go: it answers nothing from then on.
static void ForgetElement(MUIAccessibilityElement* element)
{
    element->adapter = nullptr;
    [element release];
}

static void ForgetContainer(MUIAccessibilityContainer* container)
{
    container->adapter = nullptr;
    [container release];
}

static void DestroyUikitAdapter(muiUikitAdapter* adapter)
{
    if (adapter == nullptr)
    {
        return;
    }
    const muiIdMap* elements = &adapter->elementById;
    const muiIdMap* containers = &adapter->containerById;
    for (uint32_t i = 0; i <= elements->mask; i++)
    {
        if (elements->keys[i] != 0)
        {
            ForgetElement((MUIAccessibilityElement*)elements->values[i]);
        }
        if (containers->keys[i] != 0)
        {
            ForgetContainer((MUIAccessibilityContainer*)containers->values[i]);
        }
    }
    [adapter->view release];
    muiDestroyAccessTree(adapter->tree);
    const muiAllocator allocator = adapter->allocator;
    muiRelease(&allocator, adapter, adapter->blockSize, alignof(max_align_t));
}

void muiDestroyUikitAdapter(muiUikitAdapter* adapter)
{
    if (adapter == nullptr)
    {
        DestroyUikitAdapter(adapter);
        return;
    }
    if (!muiEnterMarked(&adapter->busy, &adapter->misuse))
    {
        return;
    }
    DestroyUikitAdapter(adapter);
}

uint64_t muiUikitAdapter_GetMisuse(const muiUikitAdapter* adapter)
{
    return adapter != nullptr ? adapter->misuse : 0;
}

MUIAccessibilityElement* muiUikitElementOf(muiUikitAdapter* adapter, uint64_t id)
{
    if (adapter == nullptr || muiAccessTree_Find(adapter->tree, id) == nullptr)
    {
        return nil;
    }
    MUIAccessibilityElement* element = muiIdMapFind(&adapter->elementById, id);
    if (element == nil)
    {
        // A node being edited has a text element.
        Class kind = muiAccessIsEdited(muiAccessTree_Find(adapter->tree, id))
                         ? [MUIAccessibilityTextElement class]
                         : [MUIAccessibilityElement class];
        element = [[kind alloc] initWithAccessibilityContainer:adapter->view];
        element->adapter = adapter;
        element->nodeId = id;
        bool inserted = muiIdMapInsert(&adapter->elementById, id, element);
        // One element for each node the tree holds, a nonzero id, and
        // room for twice the nodes (MapSizeOf).
        MUI_ASSERT(inserted);
        if (!inserted)
        {
            ForgetElement(element);
            return nil;
        }
    }
    return element;
}

MUIAccessibilityContainer* muiUikitContainerOf(muiUikitAdapter* adapter, uint64_t id)
{
    if (adapter == nullptr || muiAccessTree_Find(adapter->tree, id) == nullptr)
    {
        return nil;
    }
    MUIAccessibilityContainer* container = muiIdMapFind(&adapter->containerById, id);
    if (container == nil)
    {
        container =
            [[MUIAccessibilityContainer alloc] initWithAccessibilityContainer:adapter->view];
        container->adapter = adapter;
        container->nodeId = id;
        bool inserted = muiIdMapInsert(&adapter->containerById, id, container);
        // As for elements: one container for each node the tree holds.
        MUI_ASSERT(inserted);
        if (!inserted)
        {
            ForgetContainer(container);
            return nil;
        }
    }
    return container;
}

uint32_t muiUikitChildrenOf(const muiUikitAdapter* adapter, uint64_t id)
{
    uint32_t count = 0;
    muiResult listed =
        muiAccessTree_GetShownChildren(adapter->tree, id, adapter->scratch, adapter->nodes, &count);
    // Callers ask for a held node's children, and the scratch holds every
    // node.
    MUI_ASSERT(listed == mui_success);
    if (listed != mui_success)
    {
        count = 0;
    }
    return count;
}

MUI_NODISCARD static bool HasChildren(const muiUikitAdapter* adapter, uint64_t id)
{
    uint32_t count = 0;
    muiResult status = muiAccessTree_GetShownChildren(adapter->tree, id, nullptr, 0, &count);
    return (status == mui_success || status == mui_errorCapacity) && count != 0;
}

id muiUikitObjectOf(muiUikitAdapter* adapter, uint64_t node)
{
    return HasChildren(adapter, node) ? (id)muiUikitContainerOf(adapter, node)
                                      : (id)muiUikitElementOf(adapter, node);
}

id muiUikitParentOf(muiUikitAdapter* adapter, uint64_t node)
{
    uint64_t parent = muiAccessTree_GetShownParent(adapter->tree, node);
    return parent != 0 ? (id)muiUikitContainerOf(adapter, parent) : (id)adapter->view;
}

static MUI_NOINLINE void AddedWorker(void* user, const muiAccessTree* tree, uint64_t id)
{
    (void)tree;
    muiUikitTellAdded(user, id);
}

static void Added(void* user, const muiAccessTree* tree, uint64_t id)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    AddedWorker(user, tree, id);
    muiFloatEnvLeave(floatEnv);
}

// A node starting or ending being edited needs the other class of
// element: the one it has goes, and the next is made when asked for;
// the layout is told, with the new one when it is the focus.
static MUI_NOINLINE void UpdatedWorker(void* user, const muiAccessTree* tree,
                                       const muiAccessNode* old)
{
    muiUikitAdapter* adapter = user;
    const muiAccessNode* node = muiAccessTree_Find(tree, old->id);
    MUIAccessibilityElement* element = muiIdMapFind(&adapter->elementById, old->id);
    if (element != nil && muiAccessIsEdited(old) != muiAccessIsEdited(node))
    {
        (void)muiIdMapRemove(&adapter->elementById, old->id);
        ForgetElement(element);
        adapter->reshaped = true;
        adapter->focusMoved = adapter->focusMoved || muiRecordActiveFocus(tree) == old->id;
    }
    muiUikitTellUpdated(adapter, old, node);
}

static void Updated(void* user, const muiAccessTree* tree, const muiAccessNode* old)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    UpdatedWorker(user, tree, old);
    muiFloatEnvLeave(floatEnv);
}

static MUI_NOINLINE void RemovedWorker(void* user, const muiAccessTree* tree,
                                       const muiAccessNode* old)
{
    (void)tree;
    muiUikitAdapter* adapter = user;
    MUIAccessibilityElement* element = muiIdMapRemove(&adapter->elementById, old->id);
    if (element != nil)
    {
        ForgetElement(element);
    }
    MUIAccessibilityContainer* container = muiIdMapRemove(&adapter->containerById, old->id);
    if (container != nil)
    {
        ForgetContainer(container);
    }
}

static void Removed(void* user, const muiAccessTree* tree, const muiAccessNode* old)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    RemovedWorker(user, tree, old);
    muiFloatEnvLeave(floatEnv);
}

static MUI_NOINLINE void ShownChangedWorker(void* user, const muiAccessTree* tree)
{
    (void)tree;
    ((muiUikitAdapter*)user)->reshaped = true;
}

static void ShownChanged(void* user, const muiAccessTree* tree)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    ShownChangedWorker(user, tree);
    muiFloatEnvLeave(floatEnv);
}

static MUI_NOINLINE void FocusMovedWorker(void* user, const muiAccessTree* tree, uint64_t old,
                                          uint64_t focus)
{
    (void)tree;
    (void)old;
    (void)focus;
    ((muiUikitAdapter*)user)->focusMoved = true;
}

static void FocusMoved(void* user, const muiAccessTree* tree, uint64_t old, uint64_t focus)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    FocusMovedWorker(user, tree, old, focus);
    muiFloatEnvLeave(floatEnv);
}

static muiResult UikitAdapterApply(muiUikitAdapter* adapter, const muiAccessUpdate* update)
{
    if (adapter == nullptr)
    {
        return mui_errorInvalid;
    }
    const muiAccessChanges changes = {.user = adapter,
                                      .added = Added,
                                      .updated = Updated,
                                      .removed = Removed,
                                      .focusMoved = FocusMoved,
                                      .shownChanged = ShownChanged};
    uint64_t oldRoot = muiAccessTree_GetRoot(adapter->tree);
    adapter->reshaped = false;
    adapter->focusMoved = false;
    adapter->screen = 0;
    muiResult status = muiAccessTree_Apply(adapter->tree, update, &changes);
    if (status == mui_success)
    {
        // The focus shown moves with the active descendant too.
        uint64_t shown = muiRecordActiveFocus(adapter->tree);
        adapter->focusMoved = adapter->focusMoved || shown != adapter->toldFocus;
        adapter->toldFocus = shown;
    }
    if (status == mui_success)
    {
        muiUikitTellChanges(adapter, oldRoot);
    }
    return status;
}

static MUI_NOINLINE muiResult UikitAdapterApplyWorker(muiUikitAdapter* adapter,
                                                      const muiAccessUpdate* update)
{
    if (adapter == nullptr)
    {
        return UikitAdapterApply(adapter, update);
    }
    if (!muiEnterMarked(&adapter->busy, &adapter->misuse))
    {
        return mui_errorBusy;
    }
    muiResult result = UikitAdapterApply(adapter, update);
    adapter->misuse += result == mui_errorInvalid;
    adapter->busy = false;
    return result;
}

muiResult muiUikitAdapter_Apply(muiUikitAdapter* adapter, const muiAccessUpdate* update)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = UikitAdapterApplyWorker(adapter, update);
    muiFloatEnvLeave(floatEnv);
    return result;
}

const muiAccessTree* muiUikitAdapter_GetTree(const muiUikitAdapter* adapter)
{
    return adapter != nullptr ? adapter->tree : nullptr;
}

static muiResult UikitAdapterSetScale(muiUikitAdapter* adapter, float scale)
{
    if (adapter == nullptr || !(scale > 0.0f))
    {
        return mui_errorInvalid;
    }
    adapter->scale = scale;
    return mui_success;
}

static MUI_NOINLINE muiResult UikitAdapterSetScaleWorker(muiUikitAdapter* adapter, float scale)
{
    if (adapter == nullptr)
    {
        return UikitAdapterSetScale(adapter, scale);
    }
    if (!muiEnterMarked(&adapter->busy, &adapter->misuse))
    {
        return mui_errorBusy;
    }
    muiResult result = UikitAdapterSetScale(adapter, scale);
    adapter->misuse += result == mui_errorInvalid;
    adapter->busy = false;
    return result;
}

muiResult muiUikitAdapter_SetScale(muiUikitAdapter* adapter, float scale)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = UikitAdapterSetScaleWorker(adapter, scale);
    muiFloatEnvLeave(floatEnv);
    return result;
}

static void* UikitAdapterGetRoot(muiUikitAdapter* adapter)
{
    uint64_t root = adapter != nullptr ? muiAccessTree_GetRoot(adapter->tree) : 0;
    return root != 0 ? muiUikitObjectOf(adapter, root) : nullptr;
}

void* muiUikitAdapter_GetRoot(muiUikitAdapter* adapter)
{
    if (adapter == nullptr)
    {
        return UikitAdapterGetRoot(adapter);
    }
    if (!muiEnterMarked(&adapter->busy, &adapter->misuse))
    {
        return nullptr;
    }
    void* result = UikitAdapterGetRoot(adapter);
    adapter->busy = false;
    return result;
}

bool muiUikitAct(const muiUikitAdapter* adapter, muiAccessAction action, uint64_t id, float value)
{
    const muiAccessRequest request = {.action = action, .target = id, .value = value};
    return muiActMarked(&adapter->busy, adapter->action, adapter->user, &request);
}

CGRect muiUikitViewRectOf(const muiUikitAdapter* adapter, uint64_t id)
{
    muiRect box = {0};
    (void)muiAccessTree_GetBounds(adapter->tree, id, &box);
    return muiUikitViewRectOfBox(adapter, box);
}

CGRect muiUikitViewRectOfBox(const muiUikitAdapter* adapter, muiRect box)
{
    CGFloat scale = (CGFloat)adapter->scale;
    return CGRectMake((CGFloat)box.x * scale, (CGFloat)box.y * scale, (CGFloat)box.width * scale,
                      (CGFloat)box.height * scale);
}

CGRect muiUikitScreenRectOf(const muiUikitAdapter* adapter, uint64_t id)
{
    return UIAccessibilityConvertFrameToScreenCoordinates(muiUikitViewRectOf(adapter, id),
                                                          adapter->view);
}

NSString* muiUikitNameOf(const muiUikitAdapter* adapter, uint64_t id)
{
    size_t length = 0;
    char small[256];
    muiResult status = muiAccessTree_GetName(adapter->tree, id, small, sizeof(small), &length);
    if (status == mui_success)
    {
        return [NSString stringWithUTF8String:small];
    }
    if (status != mui_errorCapacity)
    {
        return nil;
    }
    char* name = muiAllocateMarked(&adapter->busy, &adapter->allocator, length + 1, 1);
    NSString* string = nil;
    muiResult named = name != nullptr
                          ? muiAccessTree_GetName(adapter->tree, id, name, length + 1, &length)
                          : mui_errorCapacity;
    // The tree is the one that gave the length: the name fits.
    MUI_ASSERT(name == nullptr || named == mui_success);
    if (named == mui_success)
    {
        string = [NSString stringWithUTF8String:name];
    }
    if (name != nullptr)
    {
        muiReleaseMarked(&adapter->busy, &adapter->allocator, name, length + 1, 1);
    }
    return string;
}
