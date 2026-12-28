// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The PulseAudio backend's state, shared by its connection and its
// streams.

#ifndef MAUL_AUDIO_SRC_PULSE_CORE_H
#define MAUL_AUDIO_SRC_PULSE_CORE_H

#include "context_core.h"
#include "pulse_api.h"
#include "worker.h"

#include <stdatomic.h>

// How long creation waits for the server, and a stream for its
// connection.
#define MAUD_PULSE_DEADLINE_NS 2000000000ll
// How long after a lost or refused connection the next one is tried.
#define MAUD_PULSE_RETRY_NS 500000000ll
// How long the devices of a lost connection are kept for a new server
// to list again.
#define MAUD_PULSE_AWAY_NS 10000000000ll
// How many loop iterations one pump takes at most.
#define MAUD_PULSE_PUMP_ITERATIONS 64
// The rate of a native stream with no device yet.
#define MAUD_PULSE_FALLBACK_RATE 48000u
// What the server appends to a sink's name to name its monitor source.
#define MAUD_PULSE_MONITOR ".monitor"
// How long the devices must stay unchanged before PipeWire's server is
// asked its defaults again on a connection of its own, and how long
// after the first change it is asked even if they never do.
#define MAUD_PULSE_QUIET_NS 1000000000ll
#define MAUD_PULSE_STALE_NS 5000000000ll

typedef struct maudPulse maudPulse;

// One sink or source, by PulseAudio's index, which is per direction.
typedef struct maudPulseNode
{
    maudDeviceId device;
    uint32_t index;
    maudDirection direction;
    bool used;
    // Kept from a lost connection, its index gone: a new server's node
    // with its name takes it over, else it is removed.
    bool away;
} maudPulseNode;

// The connection to the server and what its first queries owe.
typedef struct maudPulseServer
{
    pa_context* context;
    // Queries of the first listing still unanswered.
    int pending;
    bool ready;
    // The server went away; the context is dropped after the iteration
    // that reported it, and a new one is tried from nextAttempt on.
    bool lost;
    int64_t nextAttempt;
    // When the devices of a lost connection go if no new server has
    // listed them by then; zero with none away.
    int64_t awayUntil;
} maudPulseServer;

// A second, short connection that reads PipeWire's server's defaults
// again. That server keeps each client's defaults from its own binding of
// PipeWire's default metadata, which can miss a change
// (docs/internals/backends.md); a new client's binding reads every
// default. Asked once the sinks and sources change and then stay
// unchanged for MAUD_PULSE_QUIET_NS (or MAUD_PULSE_STALE_NS after the
// first change at most); dropped by the pump once answered.
typedef struct maudPulseCheck
{
    pa_context* context;
    bool answered;
    // When the devices last changed, and first since the last check;
    // zero with no check due.
    int64_t changedAt;
    int64_t firstChangeAt;
} maudPulseCheck;

// A stream's own connection: its loop, context and pa_stream, run by
// its thread while the stream runs and by the control thread otherwise,
// never both at once.
typedef struct maudPulseStream
{
    const maudPulseApi* api;
    maudStreamCore* core;
    pa_mainloop* loop;
    pa_context* context;
    pa_stream* stream;
    maudWorker worker;
    // Asks the thread to return; set by the control thread.
    atomic_bool quit;
    // Set by the thread as it returns on its own: the server ended the
    // stream or the connection, and the drain rebuilds it.
    atomic_bool lost;
    bool threadRunning;
    bool used;
    // Whether the server reads a playback stream's target length ahead
    // of what its latency counts, as PipeWire's does.
    bool readsAhead;
} maudPulseStream;

struct maudPulse
{
    maudPulseApi api;
    maudContext* context;
    pa_mainloop* loop;
    maudPulseServer server;
    maudPulseCheck check;
    maudPulseNode* nodes;
    uint32_t nodeCapacity;
    maudPulseStream* streams;
    // The server's default sink and source names, nameBytes each: room
    // for a key at the text limit, so a longer name, which no device's
    // key can be, is kept as none.
    char* defaultNames[2];
    size_t nameBytes;
    // The name a stream connects to, a key and ".monitor", built on the
    // control thread.
    char* target;
    size_t targetBytes;
    size_t bytes;
    // Whether libpulse's port structures have their type: 14.0 or later.
    bool portTypes;
    // Whether the server is PipeWire's, by the name it gives.
    bool onPipewire;
};

// The monotonic clock in nanoseconds.
int64_t maudPulseNow(void);

#endif // MAUL_AUDIO_SRC_PULSE_CORE_H
