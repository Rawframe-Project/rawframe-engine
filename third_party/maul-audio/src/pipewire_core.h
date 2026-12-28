// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the PipeWire backend holds for a context: the loaded library,
// the connection, the default metadata, one entry per device node and
// one per stream, in the context's stream slot order.

#ifndef MAUL_AUDIO_SRC_PIPEWIRE_CORE_H
#define MAUL_AUDIO_SRC_PIPEWIRE_CORE_H

#include "context_core.h"
#include "pipewire_api.h"

// How long creation and stream opening wait for PipeWire's answers.
#define MAUD_PIPEWIRE_DEADLINE_NS 2000000000ll
// How long after a failed connection the next one is tried.
#define MAUD_PIPEWIRE_RETRY_NS 500000000ll
// How long the devices of a lost connection are kept for a new core to
// list again.
#define MAUD_PIPEWIRE_AWAY_NS 10000000000ll
// How many loop iterations one pump takes at most.
#define MAUD_PIPEWIRE_PUMP_ITERATIONS 64
// The graph rate until the settings metadata gives it.
#define MAUD_PIPEWIRE_FALLBACK_RATE 48000u
// How long the devices must stay unchanged before the default metadata
// is bound again to read every default anew, and how long after the
// first change it is bound again even if they never do.
#define MAUD_PIPEWIRE_QUIET_NS 1000000000ll
#define MAUD_PIPEWIRE_STALE_NS 5000000000ll

typedef struct maudPipewire maudPipewire;

// One sink or source node and the proxy that reports its formats.
typedef struct maudPipewireNode
{
    maudPipewire* owner;
    struct pw_proxy* proxy;
    struct spa_hook listener;
    // The null id until the node's info arrives and adds the device.
    maudDeviceId device;
    uint32_t globalId;
    maudDirection direction;
    // Its own form factor, and the card and card profile device it is
    // on, whose route may say more.
    maudDeviceForm factorForm;
    bool hasCard;
    uint32_t cardId;
    int32_t profileDevice;
    bool used;
    // Kept from a lost connection with its device and nothing else: a
    // new core's node with its name takes the device over, else it is
    // removed.
    bool away;
} maudPipewireNode;

// How many routes a card keeps: one per profile device and direction.
#define MAUD_PIPEWIRE_CARD_ROUTES 8

// One active route: the card profile device it serves, its direction
// and the form its port type names.
typedef struct maudPipewireRoute
{
    int32_t device;
    maudDirection direction;
    maudDeviceForm form;
} maudPipewireRoute;

// One card's Device proxy and its active routes, filled by
// pipewire_card.
typedef struct maudPipewireCard
{
    maudPipewire* owner;
    struct pw_proxy* proxy;
    struct spa_hook listener;
    uint32_t globalId;
    maudPipewireRoute routes[MAUD_PIPEWIRE_CARD_ROUTES];
    uint32_t routeCount;
    bool used;
} maudPipewireCard;

// The connection: the loop, the core and the registry.
typedef struct maudPipewireConnection
{
    struct pw_loop* loop;
    struct pw_context* context;
    struct pw_core* core;
    struct spa_hook coreListener;
    struct pw_registry* registry;
    struct spa_hook registryListener;
    int pendingSync;
    bool synced;
    // The daemon went away; the core is dropped after the iteration
    // that reported it, and a new one is tried from nextAttempt on.
    bool lost;
    int64_t nextAttempt;
    // When the devices of a lost connection go if no new core has listed
    // them by then; zero with none away. A new core's listing is two
    // round trips (its globals, then the nodes' info); listing counts
    // those still unanswered.
    int64_t awayUntil;
    int listing;
    // The round trip asked after the last binding of a metadata, and
    // whether it is unanswered: until the metadata's owner has answered
    // a binding, the daemon holds back every other binding's changes,
    // and a client that goes before the answer froze them for good
    // before PipeWire 1.6.9, so the context does not disconnect then.
    int boundSync;
    bool boundUnanswered;
} maudPipewireConnection;

// The default metadata, whose node names go to maudPipewire's
// defaultNames.
//
// The daemon can drop a change of it (docs/internals/backends.md): while
// any client's binding of it awaits the session manager's answer, the
// changes go to that binding alone. A new binding receives every
// property again, so once the devices change, and then stay unchanged
// for MAUD_PIPEWIRE_QUIET_NS (or MAUD_PIPEWIRE_STALE_NS after the first
// change at most), a fresh binding reads them into freshNames. When the
// round trip asked after it is answered, it replaces the old one and its
// names replace defaultNames.
typedef struct maudPipewireDefaults
{
    struct pw_proxy* metadata;
    // The bound metadata's global, so its removal is noticed.
    uint32_t global;
    struct spa_hook listener;
    struct pw_proxy* fresh;
    struct spa_hook freshListener;
    // When the devices last changed, and first since the last binding;
    // zero with no binding due.
    int64_t changedAt;
    int64_t firstChangeAt;
} maudPipewireDefaults;

// The settings metadata and the graph rate it gives: the forced rate
// when one is set, otherwise the clock rate.
typedef struct maudPipewireClock
{
    struct pw_proxy* metadata;
    // The bound metadata's global, so its removal is noticed.
    uint32_t global;
    struct spa_hook listener;
    uint32_t clockRate;
    uint32_t forceRate;
    uint32_t graphRate;
} maudPipewireClock;

// One stream: the PipeWire stream and the core it feeds. The process
// callback reads core from libpipewire's data thread.
typedef struct maudPipewireStream
{
    maudPipewire* owner;
    maudStreamCore* core;
    struct pw_stream* stream;
    struct spa_hook listener;
    enum pw_stream_state state;
    bool used;
    // Set on the main loop when the graph ends a stream it had taken (its
    // node destroyed, or failed): the drain builds the stream again.
    bool ended;
    // When the drain rebuilt the stream, until the graph takes it (paused
    // or streaming); zero for a stream the host opened or one taken.
    int64_t rebuiltAt;
    // The graph's ticks at the last cycle and the frames it moved, to see
    // a skipped cycle; forgotten when the control thread sets
    // forgetTicks, as when the stream is activated.
    uint64_t lastTicks;
    uint32_t lastFrames;
    atomic_bool forgetTicks;
    // Process callbacks in flight on the data thread, and the control
    // thread's word that the stream is going: pw_stream_destroy does not
    // always wait for a callback already running, so detaching does.
    atomic_uint inside;
    atomic_bool closing;
} maudPipewireStream;

struct maudPipewire
{
    maudPipewireApi api;
    maudContext* context;
    maudPipewireConnection connection;
    maudPipewireDefaults defaults;
    // The default metadata's node name per direction, nameBytes each:
    // room for a key at the text limit, so a longer name, which no
    // device's key can be, reads as none.
    char* defaultNames[2];
    // The same, as a fresh binding of the default metadata reads them.
    char* freshNames[2];
    size_t nameBytes;
    maudPipewireClock clock;
    maudPipewireNode* nodes;
    uint32_t nodeCapacity;
    maudPipewireCard* cards;
    uint32_t cardCapacity;
    maudPipewireStream* streams;
    size_t bytes;
};

// The monotonic clock, in nanoseconds.
int64_t maudPipewireNow(void);

// Notes that the devices changed (a node or a card came or went, or a
// card's route changed), so that the default metadata is bound again
// once they stay unchanged.
void maudPipewireDevicesChanged(maudPipewire* pipewire);

// Waits on the calling thread until PipeWire has answered everything
// asked so far, or the deadline passes. False on the deadline or a
// lost connection.
MAUD_NODISCARD bool maudPipewireRoundtrip(maudPipewire* pipewire, int64_t deadline);

#endif // MAUL_AUDIO_SRC_PIPEWIRE_CORE_H
