// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The PipeWire backend's connection and devices. The context owns a
// pw_loop as PipeWire's main loop and iterates it on the host's thread:
// without blocking when the host drains notifications, and up to a
// deadline for the round trips of creation. Registry events become
// device table changes; the default metadata names the defaults.

#include "allocator.h"
#include "backend.h"
#include "context.h"
#include "device.h"
#include "follow.h"
#include "form.h"
#include "layout.h"
#include "pipewire_card.h"
#include "pipewire_core.h"
#include "pipewire_parse.h"
#include "pipewire_stream.h"

#include <errno.h>
#include <pipewire/extensions/metadata.h>
#include <spa/param/audio/raw.h>
#include <spa/param/format.h>
#include <spa/param/param.h>
#include <spa/pod/iter.h>
#include <spa/utils/json.h>
#include <spa/utils/string.h>
#include <string.h>
#include <time.h>

static uint32_t PropertyNumber(const struct spa_dict* props, const char* key)
{
    const char* text = spa_dict_lookup(props, key);
    uint32_t value = 0;
    return text != nullptr && spa_atou32(text, &value, 10) ? value : 0;
}

static maudPipewireNode* FindNode(maudPipewire* pipewire, uint32_t globalId)
{
    for (uint32_t i = 0; i < pipewire->nodeCapacity; ++i)
    {
        if (pipewire->nodes[i].used && pipewire->nodes[i].globalId == globalId)
        {
            return &pipewire->nodes[i];
        }
    }
    return nullptr;
}

// Points both roles' defaults at the devices the metadata names, where
// those exist.
static void ResolveDefaults(maudPipewire* pipewire)
{
    for (uint32_t i = 0; i < pipewire->nodeCapacity; ++i)
    {
        const maudPipewireNode* node = &pipewire->nodes[i];
        const maudDeviceSlot* slot =
            node->used ? maudFindDevice(pipewire->context, node->device) : nullptr;
        if (slot == nullptr)
        {
            continue;
        }
        const char* wanted = pipewire->defaultNames[slot->info.direction];
        if (strlen(wanted) == slot->key.length &&
            memcmp(wanted, slot->key.bytes, slot->key.length) == 0)
        {
            maudSetDefaultDevice(pipewire->context, maud_roleGeneral, node->device);
            maudSetDefaultDevice(pipewire->context, maud_roleCommunications, node->device);
        }
    }
}

// Reads a rate or a channel count from a format param property: a
// plain value, or a choice whose default is the first value and whose
// other values bound it.
static void OnNodeParam(void* data, int seq, uint32_t id, uint32_t index, uint32_t next,
                        const struct spa_pod* param)
{
    (void)seq;
    (void)index;
    (void)next;
    maudPipewireNode* node = data;
    maudDeviceSlot* slot = maudFindDevice(node->owner->context, node->device);
    if (id != SPA_PARAM_EnumFormat || param == nullptr || slot == nullptr)
    {
        return;
    }
    const struct spa_pod_prop* channels =
        spa_pod_find_prop(param, nullptr, SPA_FORMAT_AUDIO_channels);
    if (channels != nullptr)
    {
        maudDeviceInfo info = slot->info;
        info.nativeLayout = maudLayoutWithChannels(maudPipewireChoiceDefault(&channels->value));
        (void)maudSetDeviceFormat(node->owner->context, slot, &info);
    }
}

// Adds a node's device once its info brings its full properties, its
// form factor among them, and subscribes to its formats.
static void AddDeviceOf(maudPipewireNode* node, const struct spa_dict* props)
{
    maudPipewire* pipewire = node->owner;
    const char* key = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char* name = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
    if (key == nullptr)
    {
        return;
    }
    name = name != nullptr ? name : key;
    uint32_t rate = pipewire->clock.graphRate;
    // Its card's route, when it is on one, says more than its form factor.
    node->factorForm =
        maudFormOfName(spa_dict_lookup(props, PW_KEY_DEVICE_FORM_FACTOR), node->direction);
    node->hasCard = maudPipewireNodeCard(props, &node->cardId, &node->profileDevice);
    maudDeviceSpec spec = {
        .info = {.direction = node->direction,
                 .nativeLayout =
                     maudLayoutWithChannels(PropertyNumber(props, PW_KEY_AUDIO_CHANNELS)),
                 .nativeSampleRate = rate,
                 .minSampleRate = rate,
                 .maxSampleRate = rate,
                 .form = maudPipewireNodeForm(pipewire, node)},
        .name = name,
        .nameLength = maudCutUtf8(name, pipewire->context->def.limits.deviceTextBytes),
        .key = key,
        .keyLength = strlen(key),
    };
    maudDeviceSlot* kept = nullptr;
    for (uint32_t i = 0; i < pipewire->nodeCapacity && kept == nullptr; ++i)
    {
        maudPipewireNode* away = &pipewire->nodes[i];
        kept = away->away && away->direction == node->direction
                   ? maudFindDevice(pipewire->context, away->device)
                   : nullptr;
        if (kept != nullptr && (strlen(key) != kept->key.length ||
                                memcmp(key, kept->key.bytes, kept->key.length) != 0))
        {
            kept = nullptr;
        }
        else if (kept != nullptr)
        {
            // A device kept from a lost connection, listed again by name.
            node->device = away->device;
            *away = (maudPipewireNode){0};
            (void)maudSetDeviceFormat(pipewire->context, kept, &spec.info);
            maudSetDeviceForm(pipewire->context, kept, spec.info.form);
        }
    }
    if (kept == nullptr && maudAddDevice(pipewire->context, &spec, &node->device) != maud_success)
    {
        node->device = (maudDeviceId){0, 0};
        return;
    }
    uint32_t ids[] = {SPA_PARAM_EnumFormat};
    pw_node_subscribe_params((struct pw_node*)node->proxy, ids, 1);
    ResolveDefaults(pipewire);
}

// The node's properties, which its registry global does not carry in
// full: the first add its device; a later form factor is a route change.
static void OnNodeInfo(void* data, const struct pw_node_info* info)
{
    maudPipewireNode* node = data;
    if (info->props == nullptr || (info->change_mask & PW_NODE_CHANGE_MASK_PROPS) == 0)
    {
        return;
    }
    if (node->device.index1 == 0)
    {
        AddDeviceOf(node, info->props);
        return;
    }
    maudDeviceSlot* slot = maudFindDevice(node->owner->context, node->device);
    if (slot != nullptr)
    {
        node->factorForm = maudFormOfName(spa_dict_lookup(info->props, PW_KEY_DEVICE_FORM_FACTOR),
                                          node->direction);
        maudSetDeviceForm(node->owner->context, slot, maudPipewireNodeForm(node->owner, node));
    }
}

static const struct pw_node_events s_nodeEvents = {
    .version = PW_VERSION_NODE_EVENTS,
    .info = OnNodeInfo,
    .param = OnNodeParam,
};

// Binds a sink or source node; its device is added when its info
// arrives.
static void AddNode(maudPipewire* pipewire, uint32_t globalId, maudDirection direction)
{
    maudPipewireNode* node = nullptr;
    for (uint32_t i = 0; i < pipewire->nodeCapacity && node == nullptr; ++i)
    {
        node = pipewire->nodes[i].used ? nullptr : &pipewire->nodes[i];
    }
    if (node == nullptr)
    {
        return;
    }
    *node = (maudPipewireNode){
        .owner = pipewire, .globalId = globalId, .direction = direction, .used = true};
    node->proxy = pw_registry_bind(pipewire->connection.registry, globalId, PW_TYPE_INTERFACE_Node,
                                   PW_VERSION_NODE, 0);
    if (node->proxy == nullptr)
    {
        *node = (maudPipewireNode){0};
        return;
    }
    pw_node_add_listener((struct pw_node*)node->proxy, &node->listener, &s_nodeEvents, node);
}

static void RemoveNode(maudPipewire* pipewire, maudPipewireNode* node)
{
    if (node->proxy != nullptr)
    {
        spa_hook_remove(&node->listener);
        pipewire->api.proxyDestroy(node->proxy);
    }
    maudDeviceSlot* slot = maudFindDevice(pipewire->context, node->device);
    if (slot != nullptr)
    {
        maudRemoveDevice(pipewire->context, slot);
    }
    *node = (maudPipewireNode){0};
}

// Reads one property of the default metadata into names, one per
// direction. Whether it named a default.
MAUD_NODISCARD static bool ReadDefault(const maudPipewire* pipewire, char* const names[2],
                                       uint32_t subject, const char* key, const char* value)
{
    if (subject != PW_ID_CORE || key == nullptr)
    {
        return false;
    }
    if (spa_streq(key, "default.audio.sink"))
    {
        maudPipewireParseDefaultName(value, names[maud_directionOutput], pipewire->nameBytes);
        return true;
    }
    if (spa_streq(key, "default.audio.source"))
    {
        maudPipewireParseDefaultName(value, names[maud_directionInput], pipewire->nameBytes);
        return true;
    }
    return false;
}

static int OnMetadataProperty(void* data, uint32_t subject, const char* key, const char* type,
                              const char* value)
{
    (void)type;
    maudPipewire* pipewire = data;
    if (ReadDefault(pipewire, pipewire->defaultNames, subject, key, value))
    {
        ResolveDefaults(pipewire);
    }
    return 0;
}

static const struct pw_metadata_events s_metadataEvents = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = OnMetadataProperty,
};

// A fresh binding's properties, its replay of every one first: kept
// apart until the binding replaces the old one.
static int OnFreshProperty(void* data, uint32_t subject, const char* key, const char* type,
                           const char* value)
{
    (void)type;
    maudPipewire* pipewire = data;
    (void)ReadDefault(pipewire, pipewire->freshNames, subject, key, value);
    return 0;
}

static const struct pw_metadata_events s_freshEvents = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = OnFreshProperty,
};

// Gives every device the graph's rate and lets native streams follow
// it when it changed.
static void UpdateGraphRate(maudPipewire* pipewire)
{
    maudPipewireClock* clock = &pipewire->clock;
    uint32_t rate =
        maudPipewireGraphRate(clock->forceRate, clock->clockRate, MAUD_PIPEWIRE_FALLBACK_RATE);
    if (rate == clock->graphRate)
    {
        return;
    }
    clock->graphRate = rate;
    for (uint32_t i = 0; i < pipewire->nodeCapacity; ++i)
    {
        maudDeviceSlot* slot = pipewire->nodes[i].used
                                   ? maudFindDevice(pipewire->context, pipewire->nodes[i].device)
                                   : nullptr;
        if (slot != nullptr)
        {
            maudDeviceInfo info = slot->info;
            info.nativeSampleRate = rate;
            info.minSampleRate = rate;
            info.maxSampleRate = rate;
            (void)maudSetDeviceFormat(pipewire->context, slot, &info);
        }
    }
    maudRefreshNativeRates(pipewire->context);
}

static int OnSettingsProperty(void* data, uint32_t subject, const char* key, const char* type,
                              const char* value)
{
    (void)type;
    maudPipewire* pipewire = data;
    uint32_t number = 0;
    if (subject != PW_ID_CORE || key == nullptr ||
        (value != nullptr && !spa_atou32(value, &number, 10)))
    {
        return 0;
    }
    // A rate no stream runs at is taken as none set.
    number = maudDeviceRate(number);
    if (spa_streq(key, "clock.rate"))
    {
        pipewire->clock.clockRate = number;
    }
    else if (spa_streq(key, "clock.force-rate"))
    {
        pipewire->clock.forceRate = number;
    }
    else
    {
        return 0;
    }
    UpdateGraphRate(pipewire);
    return 0;
}

static const struct pw_metadata_events s_settingsEvents = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = OnSettingsProperty,
};

// Asks the round trip whose answer says the metadata just bound was
// answered by its owner (maudPipewireConnection's boundSync).
static void AskBound(maudPipewireConnection* connection)
{
    connection->boundSync = pw_core_sync(connection->core, PW_ID_CORE, 0);
    connection->boundUnanswered = true;
    connection->lost = connection->lost || connection->boundSync < 0;
}

static void BindSettings(maudPipewire* pipewire, uint32_t globalId)
{
    maudPipewireClock* clock = &pipewire->clock;
    clock->metadata = pw_registry_bind(pipewire->connection.registry, globalId,
                                       PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0);
    if (clock->metadata != nullptr)
    {
        clock->global = globalId;
        pw_metadata_add_listener((struct pw_metadata*)clock->metadata, &clock->listener,
                                 &s_settingsEvents, pipewire);
        AskBound(&pipewire->connection);
    }
}

static void BindDefaults(maudPipewire* pipewire, uint32_t globalId)
{
    maudPipewireDefaults* defaults = &pipewire->defaults;
    defaults->metadata = pw_registry_bind(pipewire->connection.registry, globalId,
                                          PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0);
    if (defaults->metadata != nullptr)
    {
        defaults->global = globalId;
        pw_metadata_add_listener((struct pw_metadata*)defaults->metadata, &defaults->listener,
                                 &s_metadataEvents, pipewire);
        AskBound(&pipewire->connection);
    }
    // A new binding reads every default: none is due until the devices
    // change again.
    defaults->changedAt = 0;
    defaults->firstChangeAt = 0;
}

void maudPipewireDevicesChanged(maudPipewire* pipewire)
{
    maudPipewireDefaults* defaults = &pipewire->defaults;
    if (defaults->metadata == nullptr)
    {
        return;
    }
    defaults->changedAt = maudPipewireNow();
    if (defaults->firstChangeAt == 0)
    {
        defaults->firstChangeAt = defaults->changedAt;
    }
}

static void DropFresh(maudPipewire* pipewire)
{
    maudPipewireDefaults* defaults = &pipewire->defaults;
    if (defaults->fresh != nullptr)
    {
        spa_hook_remove(&defaults->freshListener);
        pipewire->api.proxyDestroy(defaults->fresh);
        defaults->fresh = nullptr;
    }
}

// Binds the default metadata again, and asks for the round trip whose
// answer comes after the binding's replay of every property.
static void BindFresh(maudPipewire* pipewire)
{
    maudPipewireDefaults* defaults = &pipewire->defaults;
    defaults->changedAt = 0;
    defaults->firstChangeAt = 0;
    defaults->fresh = pw_registry_bind(pipewire->connection.registry, defaults->global,
                                       PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0);
    if (defaults->fresh == nullptr)
    {
        return;
    }
    memset(pipewire->freshNames[0], 0, 2 * pipewire->nameBytes);
    pw_metadata_add_listener((struct pw_metadata*)defaults->fresh, &defaults->freshListener,
                             &s_freshEvents, pipewire);
    AskBound(&pipewire->connection);
}

// The fresh binding has read every property: it replaces the old one,
// and its defaults are the defaults.
static void TakeFresh(maudPipewire* pipewire)
{
    maudPipewireDefaults* defaults = &pipewire->defaults;
    spa_hook_remove(&defaults->listener);
    pipewire->api.proxyDestroy(defaults->metadata);
    spa_hook_remove(&defaults->freshListener);
    defaults->metadata = defaults->fresh;
    defaults->fresh = nullptr;
    pw_metadata_add_listener((struct pw_metadata*)defaults->metadata, &defaults->listener,
                             &s_metadataEvents, pipewire);
    memcpy(pipewire->defaultNames[0], pipewire->freshNames[0], 2 * pipewire->nameBytes);
    ResolveDefaults(pipewire);
}

// Binds the default metadata again once the devices changed and then
// stayed unchanged long enough (or changed on for too long), and takes
// the fresh binding once it has read every default.
static void FollowDefaults(maudPipewire* pipewire)
{
    maudPipewireDefaults* defaults = &pipewire->defaults;
    if (defaults->fresh != nullptr)
    {
        if (!pipewire->connection.boundUnanswered)
        {
            TakeFresh(pipewire);
        }
        return;
    }
    int64_t now = maudPipewireNow();
    if (defaults->metadata != nullptr && defaults->changedAt != 0 &&
        (now >= defaults->changedAt + MAUD_PIPEWIRE_QUIET_NS ||
         now >= defaults->firstChangeAt + MAUD_PIPEWIRE_STALE_NS))
    {
        BindFresh(pipewire);
    }
}

// Lets go of a metadata whose global went, as the default metadata does
// when the session manager that owns it restarts, so that the next one
// of its name is bound. The defaults it named stay until the new one's
// properties arrive.
MAUD_NODISCARD static bool UnbindRemovedMetadata(maudPipewire* pipewire, uint32_t id)
{
    struct pw_proxy** metadata = nullptr;
    struct spa_hook* listener = nullptr;
    if (pipewire->defaults.metadata != nullptr && pipewire->defaults.global == id)
    {
        DropFresh(pipewire);
        pipewire->defaults.changedAt = 0;
        pipewire->defaults.firstChangeAt = 0;
        metadata = &pipewire->defaults.metadata;
        listener = &pipewire->defaults.listener;
    }
    else if (pipewire->clock.metadata != nullptr && pipewire->clock.global == id)
    {
        metadata = &pipewire->clock.metadata;
        listener = &pipewire->clock.listener;
    }
    else
    {
        return false;
    }
    spa_hook_remove(listener);
    pipewire->api.proxyDestroy(*metadata);
    *metadata = nullptr;
    return true;
}

static void OnGlobal(void* data, uint32_t id, uint32_t permissions, const char* type,
                     uint32_t version, const struct spa_dict* props)
{
    (void)permissions;
    (void)version;
    maudPipewire* pipewire = data;
    if (props == nullptr)
    {
        return;
    }
    if (spa_streq(type, PW_TYPE_INTERFACE_Node))
    {
        const char* mediaClass = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
        if (spa_streq(mediaClass, "Audio/Sink"))
        {
            AddNode(pipewire, id, maud_directionOutput);
            maudPipewireDevicesChanged(pipewire);
        }
        else if (mediaClass != nullptr && spa_strstartswith(mediaClass, "Audio/Source"))
        {
            AddNode(pipewire, id, maud_directionInput);
            maudPipewireDevicesChanged(pipewire);
        }
    }
    else if (spa_streq(type, PW_TYPE_INTERFACE_Device) &&
             spa_streq(spa_dict_lookup(props, PW_KEY_MEDIA_CLASS), "Audio/Device"))
    {
        maudPipewireAddCard(pipewire, id);
        maudPipewireDevicesChanged(pipewire);
    }
    else if (spa_streq(type, PW_TYPE_INTERFACE_Metadata))
    {
        const char* name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
        if (pipewire->defaults.metadata == nullptr && spa_streq(name, "default"))
        {
            BindDefaults(pipewire, id);
        }
        else if (pipewire->clock.metadata == nullptr && spa_streq(name, "settings"))
        {
            BindSettings(pipewire, id);
        }
    }
}

static void OnGlobalRemove(void* data, uint32_t id)
{
    maudPipewire* pipewire = data;
    if (UnbindRemovedMetadata(pipewire, id))
    {
        return;
    }
    maudPipewireNode* node = FindNode(pipewire, id);
    if (node != nullptr)
    {
        RemoveNode(pipewire, node);
        maudPipewireDevicesChanged(pipewire);
    }
    else if (maudPipewireRemoveCard(pipewire, id))
    {
        maudPipewireDevicesChanged(pipewire);
    }
}

static const struct pw_registry_events s_registryEvents = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = OnGlobal,
    .global_remove = OnGlobalRemove,
};

// Destroys what belongs to the core, which goes with it: the metadata,
// the registry and the core itself. The nodes' proxies are destroyed
// before.
static void DropCore(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    DropFresh(pipewire);
    if (pipewire->defaults.metadata != nullptr)
    {
        spa_hook_remove(&pipewire->defaults.listener);
        pipewire->api.proxyDestroy(pipewire->defaults.metadata);
    }
    if (pipewire->clock.metadata != nullptr)
    {
        spa_hook_remove(&pipewire->clock.listener);
        pipewire->api.proxyDestroy(pipewire->clock.metadata);
    }
    pipewire->defaults = (maudPipewireDefaults){0};
    pipewire->defaultNames[0][0] = '\0';
    pipewire->defaultNames[1][0] = '\0';
    pipewire->clock.metadata = nullptr;
    connection->boundUnanswered = false;
    if (connection->registry != nullptr)
    {
        spa_hook_remove(&connection->registryListener);
        pipewire->api.proxyDestroy((struct pw_proxy*)connection->registry);
        connection->registry = nullptr;
    }
    if (connection->core != nullptr)
    {
        spa_hook_remove(&connection->coreListener);
        pipewire->api.coreDisconnect(connection->core);
        connection->core = nullptr;
    }
}

// The daemon went away, with every stream's pw_stream. Its devices are
// kept, away, for a new core to list again (a restart keeps their
// names). Runs after the loop iteration that reported it.
static void LoseConnection(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    maudPipewireDropStreams(pipewire->context);
    for (uint32_t i = 0; i < pipewire->nodeCapacity; ++i)
    {
        maudPipewireNode* node = &pipewire->nodes[i];
        if (!node->used)
        {
            continue;
        }
        maudDeviceId device = node->device;
        maudDirection direction = node->direction;
        bool kept = maudFindDevice(pipewire->context, device) != nullptr;
        if (node->proxy != nullptr)
        {
            spa_hook_remove(&node->listener);
            pipewire->api.proxyDestroy(node->proxy);
        }
        *node = (maudPipewireNode){
            .device = device, .direction = direction, .used = kept, .away = kept};
    }
    maudPipewireDropCards(pipewire);
    DropCore(pipewire);
    int64_t now = maudPipewireNow();
    connection->nextAttempt = now + MAUD_PIPEWIRE_RETRY_NS;
    connection->awayUntil =
        connection->awayUntil != 0 ? connection->awayUntil : now + MAUD_PIPEWIRE_AWAY_NS;
    connection->listing = 0;
}

// Removes the devices still away: the new core listed everything
// without them, or none came back in time.
static void DropAway(maudPipewire* pipewire)
{
    for (uint32_t i = 0; i < pipewire->nodeCapacity; ++i)
    {
        if (pipewire->nodes[i].away)
        {
            RemoveNode(pipewire, &pipewire->nodes[i]);
        }
    }
    pipewire->connection.awayUntil = 0;
}

// Asks the round trip that sets synced. One that cannot be asked, here or
// in AskBound, took every queued message with it: the connection is lost.
static void AskSync(maudPipewireConnection* connection)
{
    connection->synced = false;
    connection->pendingSync = pw_core_sync(connection->core, PW_ID_CORE, 0);
    connection->lost = connection->lost || connection->pendingSync < 0;
}

static void OnCoreDone(void* data, uint32_t id, int seq)
{
    maudPipewire* pipewire = data;
    if (id == PW_ID_CORE && seq == pipewire->connection.pendingSync)
    {
        pipewire->connection.synced = true;
    }
    if (id == PW_ID_CORE && seq == pipewire->connection.boundSync)
    {
        pipewire->connection.boundUnanswered = false;
    }
}

static void OnCoreError(void* data, uint32_t id, int seq, int res, const char* message)
{
    (void)seq;
    (void)message;
    maudPipewire* pipewire = data;
    // Nothing of the core may be destroyed inside its own event; the
    // pump does it once the iteration returns.
    if (id == PW_ID_CORE && res == -EPIPE)
    {
        pipewire->connection.lost = true;
    }
}

static const struct pw_core_events s_coreEvents = {
    .version = PW_VERSION_CORE_EVENTS,
    .done = OnCoreDone,
    .error = OnCoreError,
};

int64_t maudPipewireNow(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000ll + now.tv_nsec;
}

bool maudPipewireRoundtrip(maudPipewire* pipewire, int64_t deadline)
{
    maudPipewireConnection* connection = &pipewire->connection;
    AskSync(connection);
    pw_loop_enter(connection->loop);
    while (!connection->synced && !connection->lost)
    {
        int64_t remaining = deadline - maudPipewireNow();
        if (remaining <= 0)
        {
            break;
        }
        pw_loop_iterate(connection->loop, (int)(remaining / 1000000 + 1));
    }
    pw_loop_leave(connection->loop);
    return connection->synced && !connection->lost;
}

// Releases the connection's parts in the reverse order of creation, once
// the metadata bound last was answered (AskBound) or the deadline passed.
static void Disconnect(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    if (connection->core != nullptr && !connection->lost && connection->boundUnanswered)
    {
        (void)maudPipewireRoundtrip(pipewire, maudPipewireNow() + MAUD_PIPEWIRE_DEADLINE_NS);
    }
    for (uint32_t i = 0; i < pipewire->nodeCapacity; ++i)
    {
        maudPipewireNode* node = &pipewire->nodes[i];
        if (node->used && node->proxy != nullptr)
        {
            spa_hook_remove(&node->listener);
            pipewire->api.proxyDestroy(node->proxy);
        }
    }
    maudPipewireDropCards(pipewire);
    DropCore(pipewire);
    if (connection->context != nullptr)
    {
        pipewire->api.contextDestroy(connection->context);
    }
    if (connection->loop != nullptr)
    {
        pipewire->api.loopDestroy(connection->loop);
    }
}

static void Release(maudContext* context, maudPipewire* pipewire)
{
    bool initialized = pipewire->api.library != nullptr;
    Disconnect(pipewire);
    if (initialized)
    {
        pipewire->api.deinit();
    }
    maudUnloadPipewire(&pipewire->api);
    maudContextRelease(context, pipewire, pipewire->bytes, alignof(maudPipewire));
    context->native = nullptr;
}

// Connects a core to the daemon and asks for the registry. False when
// the daemon does not answer.
MAUD_NODISCARD static bool ConnectCore(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    connection->core = pipewire->api.contextConnect(connection->context, nullptr, 0);
    if (connection->core == nullptr)
    {
        return false;
    }
    pw_core_add_listener(connection->core, &connection->coreListener, &s_coreEvents, pipewire);
    connection->registry = pw_core_get_registry(connection->core, PW_VERSION_REGISTRY, 0);
    if (connection->registry == nullptr)
    {
        return false;
    }
    pw_registry_add_listener(connection->registry, &connection->registryListener, &s_registryEvents,
                             pipewire);
    return true;
}

// Sets up the loop and the context, which starts libpipewire's data
// thread, and connects the first core.
MAUD_NODISCARD static bool Connect(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    pipewire->api.init(nullptr, nullptr);
    connection->loop = pipewire->api.loopNew(nullptr);
    connection->context = connection->loop != nullptr
                              ? pipewire->api.contextNew(connection->loop, nullptr, 0)
                              : nullptr;
    return connection->context != nullptr && ConnectCore(pipewire);
}

static maudResult OpenContext(maudContext* context)
{
    uint32_t capacity = context->def.limits.devices;
    uint32_t streams = context->def.limits.streams;
    maudLayout layout = {0};
    (void)maudLayoutAdd(&layout, 1, sizeof(maudPipewire), alignof(maudPipewire));
    size_t nodes =
        maudLayoutAdd(&layout, capacity, sizeof(maudPipewireNode), alignof(maudPipewireNode));
    size_t cards =
        maudLayoutAdd(&layout, capacity, sizeof(maudPipewireCard), alignof(maudPipewireCard));
    size_t entries =
        maudLayoutAdd(&layout, streams, sizeof(maudPipewireStream), alignof(maudPipewireStream));
    size_t nameBytes = maudPipewireDefaultNameBytes(context->def.limits.deviceTextBytes);
    size_t names = maudLayoutAdd(&layout, 4, nameBytes, 1);
    unsigned char* block = layout.overflow
                               ? nullptr
                               : maudContextAllocate(context, layout.size, alignof(maudPipewire));
    if (block == nullptr)
    {
        return maud_errorCapacity;
    }
    maudLayoutPoison(&layout, block);
    maudPipewire* pipewire = (maudPipewire*)block;
    *pipewire = (maudPipewire){
        .context = context,
        .nodes = (maudPipewireNode*)(block + nodes),
        .cards = (maudPipewireCard*)(block + cards),
        .streams = (maudPipewireStream*)(block + entries),
        .defaultNames = {(char*)block + names, (char*)block + names + nameBytes},
        .freshNames = {(char*)block + names + 2 * nameBytes, (char*)block + names + 3 * nameBytes},
        .nameBytes = nameBytes,
        .clock = {.graphRate = MAUD_PIPEWIRE_FALLBACK_RATE},
        .nodeCapacity = capacity,
        .cardCapacity = capacity,
        .bytes = layout.size,
    };
    memset(pipewire->nodes, 0, (size_t)capacity * sizeof(maudPipewireNode));
    memset(pipewire->cards, 0, (size_t)capacity * sizeof(maudPipewireCard));
    memset(pipewire->streams, 0, (size_t)streams * sizeof(maudPipewireStream));
    memset(pipewire->defaultNames[0], 0, 4 * nameBytes);
    context->native = pipewire;
    if (!maudLoadPipewire(&pipewire->api))
    {
        Release(context, pipewire);
        return maud_errorUnsupported;
    }
    // The first round trip lists the globals; the second answers the
    // binds the first one made: node formats and the default metadata.
    int64_t deadline = maudPipewireNow() + MAUD_PIPEWIRE_DEADLINE_NS;
    if (!Connect(pipewire) || !maudPipewireRoundtrip(pipewire, deadline) ||
        !maudPipewireRoundtrip(pipewire, deadline))
    {
        Release(context, pipewire);
        return maud_errorUnsupported;
    }
    // The listing's devices came with the binding that read every
    // default.
    pipewire->defaults.changedAt = 0;
    pipewire->defaults.firstChangeAt = 0;
    return maud_success;
}

static void CloseContext(maudContext* context)
{
    Release(context, context->native);
}

// Tries a new core once the retry time has come. Its devices arrive
// through the registry as the loop runs on.
static void Reconnect(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    if (maudPipewireNow() < connection->nextAttempt)
    {
        return;
    }
    if (!ConnectCore(pipewire))
    {
        DropCore(pipewire);
        connection->nextAttempt = maudPipewireNow() + MAUD_PIPEWIRE_RETRY_NS;
        return;
    }
    connection->lost = false;
    if (connection->awayUntil != 0)
    {
        connection->listing = 2;
        AskSync(connection);
    }
}

// Asks for a new core's next listing round trip once the last is
// answered, and removes the devices still away once the listing is
// complete or the time to keep them is over.
static void FollowListing(maudPipewire* pipewire)
{
    maudPipewireConnection* connection = &pipewire->connection;
    if (!connection->lost && connection->listing > 0 && connection->synced)
    {
        connection->listing--;
        if (connection->listing > 0)
        {
            AskSync(connection);
        }
    }
    bool listed = !connection->lost && connection->core != nullptr && connection->listing == 0;
    if (connection->awayUntil != 0 && (listed || maudPipewireNow() >= connection->awayUntil))
    {
        DropAway(pipewire);
    }
}

static void Pump(maudContext* context)
{
    maudPipewire* pipewire = context->native;
    maudPipewireConnection* connection = &pipewire->connection;
    if (connection->lost && connection->core == nullptr)
    {
        Reconnect(pipewire);
    }
    pw_loop_enter(connection->loop);
    for (int i = 0; i < MAUD_PIPEWIRE_PUMP_ITERATIONS && !connection->lost; ++i)
    {
        if (pw_loop_iterate(connection->loop, 0) <= 0)
        {
            break;
        }
    }
    pw_loop_leave(connection->loop);
    if (connection->lost && connection->core != nullptr)
    {
        LoseConnection(pipewire);
    }
    FollowListing(pipewire);
    if (!connection->lost && connection->core != nullptr)
    {
        FollowDefaults(pipewire);
    }
    // Without a core, a started stream waits for the platform, one
    // started meanwhile too.
    if (!connection->lost)
    {
        maudPipewireReconnectStreams(context);
    }
    else
    {
        maudPipewireSuspendStreams(context);
    }
}

// PipeWire runs every stream through its graph: a native stream at the
// graph's rate, any other rate on request through PipeWire's converter,
// and a required rate only when it is the graph's. Its streams run on
// libpipewire's thread, so there is no pull mode.
static maudResult OpenStream(const maudContext* context, const maudStreamDef* def,
                             const maudDeviceInfo* device, maudStreamFormat* formatOut)
{
    (void)device;
    uint32_t graph = ((const maudPipewire*)context->native)->clock.graphRate;
    if (def->mode == maud_modePull ||
        (def->ratePolicy == maud_rateRequired && def->sampleRate != graph))
    {
        return maud_errorUnsupported;
    }
    uint32_t rate = def->ratePolicy == maud_rateNative ? graph : def->sampleRate;
    *formatOut = (maudStreamFormat){
        .sampleRate = rate,
        .periodFrames = def->periodFrames != 0 ? def->periodFrames : rate / 100,
        .layout = def->layout,
        .ratePolicy = def->ratePolicy,
    };
    return maud_success;
}

// The halves of a duplex stream share a node group (StreamProperties).
MAUD_NODISCARD static bool SharesClock(const maudContext* context, const maudStreamSlot* output,
                                       const maudStreamSlot* input)
{
    (void)context;
    (void)output;
    (void)input;
    return true;
}

static const maudBackend s_pipewire = {
    .kind = maud_backendPipewire,
    .openContext = OpenContext,
    .closeContext = CloseContext,
    .pump = Pump,
    .openStream = OpenStream,
    .attachStream = maudPipewireAttachStream,
    .detachStream = maudPipewireDetachStream,
    .setStreamActive = maudPipewireSetStreamActive,
    .retargetStream = maudPipewireRetargetStream,
    .sharesClock = SharesClock,
    .rendersOnCaller = false,
    .loopback = true,
};

const maudBackend* maudGetPipewireBackend(void)
{
    return &s_pipewire;
}
