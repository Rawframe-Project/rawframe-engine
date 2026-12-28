// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The PulseAudio backend's connection and devices. The context owns a
// plain pa_mainloop and iterates it on the host's thread: without
// blocking when the host drains notifications, and up to a deadline at
// creation. Sinks and sources become devices, the server's defaults the
// defaults, and subscription events new queries. A server that goes
// away is reconnected on later drains.

#include "allocator.h"
#include "backend.h"
#include "context.h"
#include "device.h"
#include "form.h"
#include "layout.h"
#include "pulse_core.h"
#include "pulse_stream.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

int64_t maudPulseNow(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000ll + now.tv_nsec;
}

static maudPulseNode* FindNode(maudPulse* pulse, maudDirection direction, uint32_t index)
{
    for (uint32_t i = 0; i < pulse->nodeCapacity; ++i)
    {
        maudPulseNode* node = &pulse->nodes[i];
        if (node->used && !node->away && node->direction == direction && node->index == index)
        {
            return node;
        }
    }
    return nullptr;
}

// Points both roles' defaults at the devices the server names, where
// those exist.
static void ResolveDefaults(maudPulse* pulse)
{
    for (uint32_t i = 0; i < pulse->nodeCapacity; ++i)
    {
        const maudPulseNode* node = &pulse->nodes[i];
        const maudDeviceSlot* slot =
            node->used ? maudFindDevice(pulse->context, node->device) : nullptr;
        const char* wanted = slot != nullptr ? pulse->defaultNames[node->direction] : "";
        if (slot != nullptr && strlen(wanted) == slot->key.length &&
            memcmp(wanted, slot->key.bytes, slot->key.length) == 0)
        {
            maudSetDefaultDevice(pulse->context, maud_roleGeneral, node->device);
            maudSetDefaultDevice(pulse->context, maud_roleCommunications, node->device);
        }
    }
}

// Adds a sink or source as a device, or updates the format of one
// already known.
// What a sink or source said of itself.
typedef struct Node
{
    maudDirection direction;
    uint32_t index;
    const char* name;
    const char* description;
    const pa_sample_spec* spec;
    maudDeviceForm form;
} Node;

// The form of a port type, as pa_device_port_type_t numbers them.
static maudDeviceForm FormOfPort(uint32_t type, maudDirection direction)
{
    static const char* const names[] = {
        [PA_DEVICE_PORT_TYPE_SPEAKER] = "speaker",
        [PA_DEVICE_PORT_TYPE_HEADPHONES] = "headphones",
        [PA_DEVICE_PORT_TYPE_LINE] = "line",
        [PA_DEVICE_PORT_TYPE_MIC] = "mic",
        [PA_DEVICE_PORT_TYPE_HEADSET] = "headset",
        [PA_DEVICE_PORT_TYPE_HANDSET] = "handset",
        [PA_DEVICE_PORT_TYPE_EARPIECE] = "earpiece",
        [PA_DEVICE_PORT_TYPE_SPDIF] = "spdif",
        [PA_DEVICE_PORT_TYPE_HDMI] = "hdmi",
        [PA_DEVICE_PORT_TYPE_TV] = "tv",
        [PA_DEVICE_PORT_TYPE_PORTABLE] = "portable",
        [PA_DEVICE_PORT_TYPE_HANDSFREE] = "handsfree",
        [PA_DEVICE_PORT_TYPE_CAR] = "car",
        [PA_DEVICE_PORT_TYPE_HIFI] = "hifi",
        [PA_DEVICE_PORT_TYPE_PHONE] = "phone",
        [PA_DEVICE_PORT_TYPE_ANALOG] = "analog",
    };
    return type < sizeof(names) / sizeof(names[0]) ? maudFormOfName(names[type], direction)
                                                   : maud_formUnknown;
}

// The form a sink or source leads to: its active port's type where
// libpulse has it, else its form factor property.
static maudDeviceForm FormOf(const maudPulse* pulse, maudDirection direction, uint32_t portType,
                             bool hasPort, const pa_proplist* props)
{
    maudDeviceForm form =
        pulse->portTypes && hasPort ? FormOfPort(portType, direction) : maud_formUnknown;
    if (form == maud_formUnknown && props != nullptr)
    {
        form =
            maudFormOfName(pulse->api.proplistGets(props, PA_PROP_DEVICE_FORM_FACTOR), direction);
    }
    return form;
}

static void ApplyNode(maudPulse* pulse, const Node* reported)
{
    maudDirection direction = reported->direction;
    uint32_t index = reported->index;
    const char* name = reported->name;
    const char* description = reported->description;
    maudDeviceInfo info = {
        .direction = direction,
        .nativeLayout = maudLayoutWithChannels(reported->spec->channels),
        .nativeSampleRate = reported->spec->rate,
        .minSampleRate = reported->spec->rate,
        .maxSampleRate = reported->spec->rate,
        .form = reported->form,
    };
    maudPulseNode* node = FindNode(pulse, direction, index);
    maudDeviceSlot* slot = node != nullptr ? maudFindDevice(pulse->context, node->device) : nullptr;
    if (slot != nullptr)
    {
        // The server converts a stream to its sink's rate: the stream
        // keeps its own.
        (void)maudSetDeviceFormat(pulse->context, slot, &info);
        maudSetDeviceForm(pulse->context, slot, info.form);
        return;
    }
    if (name == nullptr)
    {
        return;
    }
    // A device kept from a lost connection, listed again by name.
    for (uint32_t i = 0; i < pulse->nodeCapacity; ++i)
    {
        maudPulseNode* away = &pulse->nodes[i];
        slot = away->used && away->away && away->direction == direction
                   ? maudFindDevice(pulse->context, away->device)
                   : nullptr;
        if (slot != nullptr && strlen(name) == slot->key.length &&
            memcmp(name, slot->key.bytes, slot->key.length) == 0)
        {
            away->index = index;
            away->away = false;
            (void)maudSetDeviceFormat(pulse->context, slot, &info);
            maudSetDeviceForm(pulse->context, slot, info.form);
            ResolveDefaults(pulse);
            return;
        }
    }
    for (uint32_t i = 0; i < pulse->nodeCapacity && node == nullptr; ++i)
    {
        node = pulse->nodes[i].used ? nullptr : &pulse->nodes[i];
    }
    if (node == nullptr)
    {
        return;
    }
    const char* shown = description != nullptr ? description : name;
    maudDeviceSpec deviceSpec = {
        .info = info,
        .name = shown,
        .nameLength = maudCutUtf8(shown, pulse->context->def.limits.deviceTextBytes),
        .key = name,
        .keyLength = strlen(name),
    };
    maudDeviceId device;
    if (maudAddDevice(pulse->context, &deviceSpec, &device) == maud_success)
    {
        *node =
            (maudPulseNode){.device = device, .index = index, .direction = direction, .used = true};
        ResolveDefaults(pulse);
    }
}

static void RemoveNode(maudPulse* pulse, maudPulseNode* node)
{
    maudDeviceSlot* slot = maudFindDevice(pulse->context, node->device);
    if (slot != nullptr)
    {
        maudRemoveDevice(pulse->context, slot);
    }
    *node = (maudPulseNode){0};
}

static void ApplySink(maudPulse* pulse, const pa_sink_info* info)
{
    const pa_sink_port_info* port = info->active_port;
    ApplyNode(pulse, &(Node){
                         .direction = maud_directionOutput,
                         .index = info->index,
                         .name = info->name,
                         .description = info->description,
                         .spec = &info->sample_spec,
                         .form = FormOf(pulse, maud_directionOutput,
                                        port != nullptr && pulse->portTypes ? port->type : 0,
                                        port != nullptr, info->proplist),
                     });
}

// A sink's monitor is a source too, but not a capture device.
static void ApplySource(maudPulse* pulse, const pa_source_info* info)
{
    if (info->monitor_of_sink == PA_INVALID_INDEX)
    {
        const pa_source_port_info* port = info->active_port;
        ApplyNode(pulse, &(Node){
                             .direction = maud_directionInput,
                             .index = info->index,
                             .name = info->name,
                             .description = info->description,
                             .spec = &info->sample_spec,
                             .form = FormOf(pulse, maud_directionInput,
                                            port != nullptr && pulse->portTypes ? port->type : 0,
                                            port != nullptr, info->proplist),
                         });
    }
}

static void ApplyServer(maudPulse* pulse, const pa_server_info* info)
{
    const char* names[2] = {info->default_sink_name, info->default_source_name};
    for (int direction = 0; direction < 2; ++direction)
    {
        char* target = pulse->defaultNames[direction];
        size_t length = names[direction] != nullptr ? strlen(names[direction]) : 0;
        length = length < pulse->nameBytes ? length : 0;
        if (length != 0)
        {
            memcpy(target, names[direction], length);
        }
        target[length] = '\0';
    }
    // PipeWire's server calls itself "PulseAudio (on PipeWire 1.0.5)".
    pulse->onPipewire =
        info->server_name != nullptr && strstr(info->server_name, "PipeWire") != nullptr;
    ResolveDefaults(pulse);
}

// The first listing's callbacks: each counts its query answered.
static void OnSinkListed(pa_context* context, const pa_sink_info* info, int last, void* user)
{
    (void)context;
    maudPulse* pulse = user;
    if (last != 0)
    {
        pulse->server.pending--;
    }
    else if (info != nullptr)
    {
        ApplySink(pulse, info);
    }
}

static void OnSourceListed(pa_context* context, const pa_source_info* info, int last, void* user)
{
    (void)context;
    maudPulse* pulse = user;
    if (last != 0)
    {
        pulse->server.pending--;
    }
    else if (info != nullptr)
    {
        ApplySource(pulse, info);
    }
}

static void OnServerListed(pa_context* context, const pa_server_info* info, void* user)
{
    (void)context;
    maudPulse* pulse = user;
    pulse->server.pending--;
    if (info != nullptr)
    {
        ApplyServer(pulse, info);
    }
}

// The answers to queries a change event asked for.
static void OnSinkChanged(pa_context* context, const pa_sink_info* info, int last, void* user)
{
    (void)context;
    if (last == 0 && info != nullptr)
    {
        ApplySink(user, info);
    }
}

static void OnSourceChanged(pa_context* context, const pa_source_info* info, int last, void* user)
{
    (void)context;
    if (last == 0 && info != nullptr)
    {
        ApplySource(user, info);
    }
}

static void OnServerChanged(pa_context* context, const pa_server_info* info, void* user)
{
    (void)context;
    if (info != nullptr)
    {
        ApplyServer(user, info);
    }
}

// Starts a query and lets go of its operation; its callback still runs.
static void Ask(maudPulse* pulse, pa_operation* operation)
{
    if (operation != nullptr)
    {
        pulse->api.operationUnref(operation);
    }
}

// Notes that a sink or source came or went, so that PipeWire's server
// is asked its defaults again once the devices stay unchanged.
static void DevicesChanged(maudPulse* pulse)
{
    maudPulseCheck* check = &pulse->check;
    if (!pulse->onPipewire)
    {
        return;
    }
    check->changedAt = maudPulseNow();
    if (check->firstChangeAt == 0)
    {
        check->firstChangeAt = check->changedAt;
    }
}

static void OnSubscription(pa_context* context, pa_subscription_event_type_t event, uint32_t index,
                           void* user)
{
    maudPulse* pulse = user;
    uint32_t facility = event & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    uint32_t type = event & PA_SUBSCRIPTION_EVENT_TYPE_MASK;
    maudDirection direction =
        facility == PA_SUBSCRIPTION_EVENT_SINK ? maud_directionOutput : maud_directionInput;
    if (facility == PA_SUBSCRIPTION_EVENT_SERVER)
    {
        Ask(pulse, pulse->api.contextGetServerInfo(context, OnServerChanged, pulse));
    }
    else if (facility != PA_SUBSCRIPTION_EVENT_SINK && facility != PA_SUBSCRIPTION_EVENT_SOURCE)
    {
        return;
    }
    else if (type == PA_SUBSCRIPTION_EVENT_REMOVE)
    {
        maudPulseNode* node = FindNode(pulse, direction, index);
        if (node != nullptr)
        {
            RemoveNode(pulse, node);
        }
    }
    else if (direction == maud_directionOutput)
    {
        Ask(pulse, pulse->api.contextGetSinkInfoByIndex(context, index, OnSinkChanged, pulse));
    }
    else
    {
        Ask(pulse, pulse->api.contextGetSourceInfoByIndex(context, index, OnSourceChanged, pulse));
    }
    if (type == PA_SUBSCRIPTION_EVENT_NEW || type == PA_SUBSCRIPTION_EVENT_REMOVE)
    {
        DevicesChanged(pulse);
    }
}

// Once connected: subscribe to changes and list the server, the sinks
// and the sources.
static void StartListing(maudPulse* pulse, pa_context* context)
{
    const maudPulseApi* api = &pulse->api;
    pulse->server.ready = true;
    pulse->server.pending = 3;
    Ask(pulse, api->contextSubscribe(context,
                                     PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE |
                                         PA_SUBSCRIPTION_MASK_SERVER,
                                     nullptr, nullptr));
    Ask(pulse, api->contextGetServerInfo(context, OnServerListed, pulse));
    Ask(pulse, api->contextGetSinkInfoList(context, OnSinkListed, pulse));
    Ask(pulse, api->contextGetSourceInfoList(context, OnSourceListed, pulse));
}

// Nothing of the context may be released inside its own callback; the
// pump does it once the iteration returns.
static void OnState(pa_context* context, void* user)
{
    maudPulse* pulse = user;
    pa_context_state_t state = pulse->api.contextGetState(context);
    if (state == PA_CONTEXT_READY)
    {
        StartListing(pulse, context);
    }
    else if (state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED)
    {
        pulse->server.lost = true;
    }
}

// Makes a context and starts connecting it, never spawning a server.
// False when the connection fails at once.
MAUD_NODISCARD static bool Connect(maudPulse* pulse)
{
    maudPulseServer* server = &pulse->server;
    server->ready = false;
    server->lost = false;
    server->pending = 0;
    server->context = pulse->api.contextNew(pulse->api.mainloopGetApi(pulse->loop), "Maul Audio");
    if (server->context == nullptr)
    {
        return false;
    }
    pulse->api.contextSetStateCallback(server->context, OnState, pulse);
    pulse->api.contextSetSubscribeCallback(server->context, OnSubscription, pulse);
    return pulse->api.contextConnect(server->context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) >=
           0;
}

// The check's connection answered, or failed: the pump drops it.
static void OnCheckServer(pa_context* context, const pa_server_info* info, void* user)
{
    (void)context;
    maudPulse* pulse = user;
    if (info != nullptr)
    {
        ApplyServer(pulse, info);
    }
    pulse->check.answered = true;
}

static void OnCheckState(pa_context* context, void* user)
{
    maudPulse* pulse = user;
    pa_context_state_t state = pulse->api.contextGetState(context);
    if (state == PA_CONTEXT_READY)
    {
        Ask(pulse, pulse->api.contextGetServerInfo(context, OnCheckServer, pulse));
    }
    else if (state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED)
    {
        pulse->check.answered = true;
    }
}

static void DropCheck(maudPulse* pulse)
{
    maudPulseCheck* check = &pulse->check;
    if (check->context != nullptr)
    {
        pulse->api.contextSetStateCallback(check->context, nullptr, nullptr);
        pulse->api.contextDisconnect(check->context);
        pulse->api.contextUnref(check->context);
        check->context = nullptr;
    }
    check->answered = false;
}

// Connects the check: a new client of PipeWire's server, whose defaults
// that server reads anew for it.
static void StartCheck(maudPulse* pulse)
{
    maudPulseCheck* check = &pulse->check;
    check->changedAt = 0;
    check->firstChangeAt = 0;
    check->answered = false;
    check->context = pulse->api.contextNew(pulse->api.mainloopGetApi(pulse->loop), "Maul Audio");
    if (check->context == nullptr)
    {
        return;
    }
    pulse->api.contextSetStateCallback(check->context, OnCheckState, pulse);
    if (pulse->api.contextConnect(check->context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
    {
        DropCheck(pulse);
    }
}

// Asks the defaults again once the devices changed and then stayed
// unchanged long enough (or changed on for too long), and drops the
// check's connection once it has answered.
static void FollowDefaults(maudPulse* pulse)
{
    maudPulseCheck* check = &pulse->check;
    if (check->context != nullptr)
    {
        if (check->answered)
        {
            DropCheck(pulse);
        }
        return;
    }
    int64_t now = maudPulseNow();
    if (check->changedAt != 0 && (now >= check->changedAt + MAUD_PULSE_QUIET_NS ||
                                  now >= check->firstChangeAt + MAUD_PULSE_STALE_NS))
    {
        StartCheck(pulse);
    }
}

static void DropContext(maudPulse* pulse)
{
    DropCheck(pulse);
    pulse->check.changedAt = 0;
    pulse->check.firstChangeAt = 0;
    maudPulseServer* server = &pulse->server;
    if (server->context != nullptr)
    {
        pulse->api.contextSetStateCallback(server->context, nullptr, nullptr);
        pulse->api.contextSetSubscribeCallback(server->context, nullptr, nullptr);
        pulse->api.contextDisconnect(server->context);
        pulse->api.contextUnref(server->context);
        server->context = nullptr;
    }
    server->ready = false;
    pulse->defaultNames[0][0] = '\0';
    pulse->defaultNames[1][0] = '\0';
}

// The server went away. Its devices are kept, away, for a new server
// to list again (a restart keeps their names). Runs after the loop
// iteration that reported it.
static void LoseConnection(maudPulse* pulse)
{
    for (uint32_t i = 0; i < pulse->nodeCapacity; ++i)
    {
        pulse->nodes[i].away = pulse->nodes[i].used;
    }
    DropContext(pulse);
    int64_t now = maudPulseNow();
    pulse->server.nextAttempt = now + MAUD_PULSE_RETRY_NS;
    pulse->server.awayUntil =
        pulse->server.awayUntil != 0 ? pulse->server.awayUntil : now + MAUD_PULSE_AWAY_NS;
}

// Removes the devices still away: the new server listed everything
// without them, or none came back in time.
static void DropAway(maudPulse* pulse)
{
    for (uint32_t i = 0; i < pulse->nodeCapacity; ++i)
    {
        if (pulse->nodes[i].away)
        {
            RemoveNode(pulse, &pulse->nodes[i]);
        }
    }
    pulse->server.awayUntil = 0;
}

// Runs the loop on the calling thread until the first listing is
// answered, the connection fails, or the deadline passes.
MAUD_NODISCARD static bool WaitForListing(maudPulse* pulse, int64_t deadline)
{
    maudPulseServer* server = &pulse->server;
    while (!(server->ready && server->pending == 0) && !server->lost)
    {
        int64_t remaining = deadline - maudPulseNow();
        if (remaining <= 0)
        {
            return false;
        }
        if (pulse->api.mainloopPrepare(pulse->loop, (int)(remaining / 1000) + 1) < 0 ||
            pulse->api.mainloopPoll(pulse->loop) < 0 ||
            pulse->api.mainloopDispatch(pulse->loop) < 0)
        {
            return false;
        }
    }
    return !server->lost;
}

// Runs the loop until the check has answered, the server went or the
// deadline passed. A PulseAudio client of PipeWire's server binds the
// default metadata as it connects, and one that goes before the session
// manager answered that binding froze the metadata for every client
// before PipeWire 1.6.9; once the check's connection is ready, it has
// been answered.
static void SettleCheck(maudPulse* pulse, int64_t deadline)
{
    maudPulseCheck* check = &pulse->check;
    while (check->context != nullptr && !check->answered && !pulse->server.lost)
    {
        int64_t remaining = deadline - maudPulseNow();
        if (remaining <= 0 ||
            pulse->api.mainloopPrepare(pulse->loop, (int)(remaining / 1000) + 1) < 0 ||
            pulse->api.mainloopPoll(pulse->loop) < 0 ||
            pulse->api.mainloopDispatch(pulse->loop) < 0)
        {
            return;
        }
    }
}

static void Release(maudContext* context, maudPulse* pulse)
{
    if (pulse->loop != nullptr)
    {
        SettleCheck(pulse, maudPulseNow() + MAUD_PULSE_DEADLINE_NS);
    }
    DropContext(pulse);
    if (pulse->loop != nullptr)
    {
        pulse->api.mainloopFree(pulse->loop);
    }
    maudUnloadPulse(&pulse->api);
    maudContextRelease(context, pulse, pulse->bytes, alignof(maudPulse));
    context->native = nullptr;
}

static maudResult OpenContext(maudContext* context)
{
    uint32_t capacity = context->def.limits.devices;
    uint32_t streams = context->def.limits.streams;
    maudLayout layout = {0};
    (void)maudLayoutAdd(&layout, 1, sizeof(maudPulse), alignof(maudPulse));
    size_t nodes = maudLayoutAdd(&layout, capacity, sizeof(maudPulseNode), alignof(maudPulseNode));
    size_t entries =
        maudLayoutAdd(&layout, streams, sizeof(maudPulseStream), alignof(maudPulseStream));
    size_t nameBytes = (size_t)context->def.limits.deviceTextBytes + 1;
    size_t names = maudLayoutAdd(&layout, 2, nameBytes, 1);
    size_t targetBytes = nameBytes + sizeof(MAUD_PULSE_MONITOR) - 1;
    size_t target = maudLayoutAdd(&layout, 1, targetBytes, 1);
    unsigned char* block =
        layout.overflow ? nullptr : maudContextAllocate(context, layout.size, alignof(maudPulse));
    if (block == nullptr)
    {
        return maud_errorCapacity;
    }
    maudLayoutPoison(&layout, block);
    maudPulse* pulse = (maudPulse*)block;
    *pulse = (maudPulse){
        .context = context,
        .nodes = (maudPulseNode*)(block + nodes),
        .streams = (maudPulseStream*)(block + entries),
        .defaultNames = {(char*)block + names, (char*)block + names + nameBytes},
        .nameBytes = nameBytes,
        .target = (char*)block + target,
        .targetBytes = targetBytes,
        .nodeCapacity = capacity,
        .bytes = layout.size,
    };
    memset(pulse->nodes, 0, (size_t)capacity * sizeof(maudPulseNode));
    memset(pulse->streams, 0, (size_t)streams * sizeof(maudPulseStream));
    memset(pulse->defaultNames[0], 0, 2 * nameBytes);
    context->native = pulse;
    if (!maudLoadPulse(&pulse->api))
    {
        Release(context, pulse);
        return maud_errorUnsupported;
    }
    // A port's type is a field libpulse 14.0 added to its structures.
    const char* version = pulse->api.getLibraryVersion();
    pulse->portTypes = version != nullptr && strtol(version, nullptr, 10) >= 14;
    pulse->loop = pulse->api.mainloopNew();
    if (pulse->loop == nullptr || !Connect(pulse) ||
        !WaitForListing(pulse, maudPulseNow() + MAUD_PULSE_DEADLINE_NS))
    {
        Release(context, pulse);
        return maud_errorUnsupported;
    }
    return maud_success;
}

static void CloseContext(maudContext* context)
{
    Release(context, context->native);
}

static void Reconnect(maudPulse* pulse)
{
    if (maudPulseNow() < pulse->server.nextAttempt)
    {
        return;
    }
    if (!Connect(pulse))
    {
        DropContext(pulse);
        pulse->server.lost = true;
        pulse->server.nextAttempt = maudPulseNow() + MAUD_PULSE_RETRY_NS;
    }
}

static void Pump(maudContext* context)
{
    maudPulse* pulse = context->native;
    maudPulseServer* server = &pulse->server;
    if (server->context == nullptr)
    {
        Reconnect(pulse);
    }
    for (int i = 0; i < MAUD_PULSE_PUMP_ITERATIONS && !server->lost; ++i)
    {
        if (pulse->api.mainloopIterate(pulse->loop, 0, nullptr) <= 0)
        {
            break;
        }
    }
    if (server->lost && server->context != nullptr)
    {
        LoseConnection(pulse);
    }
    bool listed = server->ready && server->pending == 0;
    if (server->awayUntil != 0 && (listed || maudPulseNow() >= server->awayUntil))
    {
        DropAway(pulse);
    }
    // Until a server has listed its devices, a started stream waits for
    // the platform, one started meanwhile too.
    if (listed)
    {
        FollowDefaults(pulse);
        maudPulseResumeStreams(context);
    }
    else
    {
        maudPulseSuspendStreams(context);
    }
}

// PulseAudio converts each stream to its sink's rate, so a native
// stream takes the device's rate; with no device yet, the fallback.
static maudResult OpenStream(const maudContext* context, const maudStreamDef* def,
                             const maudDeviceInfo* device, maudStreamFormat* formatOut)
{
    (void)context;
    uint32_t native = device != nullptr ? device->nativeSampleRate : MAUD_PULSE_FALLBACK_RATE;
    if (def->mode == maud_modePull ||
        (def->ratePolicy == maud_rateRequired && def->sampleRate != native))
    {
        return maud_errorUnsupported;
    }
    uint32_t rate = def->ratePolicy == maud_rateNative ? native : def->sampleRate;
    *formatOut = (maudStreamFormat){
        .sampleRate = rate,
        .periodFrames = def->periodFrames != 0 ? def->periodFrames : rate / 100,
        .layout = def->layout,
        .ratePolicy = def->ratePolicy,
    };
    return maud_success;
}

static const maudBackend s_pulse = {
    .kind = maud_backendPulse,
    .openContext = OpenContext,
    .closeContext = CloseContext,
    .pump = Pump,
    .openStream = OpenStream,
    .attachStream = maudPulseAttachStream,
    .detachStream = maudPulseDetachStream,
    .setStreamActive = maudPulseSetStreamActive,
    .retargetStream = maudPulseRetargetStream,
    .rendersOnCaller = false,
    .loopback = true,
};

const maudBackend* maudGetPulseBackend(void)
{
    return &s_pulse;
}
