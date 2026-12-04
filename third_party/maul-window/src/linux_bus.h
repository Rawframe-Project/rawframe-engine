// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The session and system buses for the Linux services: private
// connections of the context's own, made the first time a service needs
// one, and method
// calls answered later, read without blocking at each pump. The
// library's own timeouts need a main loop the program does not have,
// so each call has a deadline of its own.
//
// The session bus is the one DBUS_SESSION_BUS_ADDRESS names, else the
// user's bus in XDG_RUNTIME_DIR; the system bus the one
// DBUS_SYSTEM_BUS_ADDRESS names, else the socket in /run/dbus. With
// neither there is none, and the library is never let start a bus of
// its own.

#ifndef MAUL_WINDOW_SRC_LINUX_BUS_H
#define MAUL_WINDOW_SRC_LINUX_BUS_H

#include "dbus_api.h"

// How long a call may wait for its answer.
#define MWIN_BUS_DEADLINE_NS 10000000000u

typedef struct mwinLinuxBus
{
    mwinDBusApi api;
    DBusConnection* connection;
    // The system bus, else the session bus; set before it connects.
    bool system;
    // A connection was tried, whether or not there is one.
    bool tried;
    // The connection's socket, where libdbus gives it: a pump that waits
    // for nothing first asks it whether anything came, so that a frame
    // with nothing to read or write leaves libdbus alone. Without it,
    // every pump reads and writes.
    int fd;
    bool watched;
    // The connection may hold something for the next pump to do: a
    // message queued, one left unwritten, or one read and not yet
    // dispatched.
    bool stirred;
} mwinLinuxBus;

// A call on its way: its answer, when it came, and its deadline.
typedef struct mwinBusCall
{
    DBusPendingCall* pending;
    uint64_t deadlineNs;
} mwinBusCall;

// The connection, made now if it was never tried; false with none.
MWIN_NODISCARD bool mwinBusConnect(mwinLinuxBus* bus);

// A method call to fill in; NULL when there is no bus or memory.
DBusMessage* mwinBusMethod(mwinLinuxBus* bus, const char* destination, const char* path,
                           const char* interface, const char* method);

// Sends a method call and lets it go: false when it was not sent. The
// bus is pumped after, which dispatches what came: never from inside a
// filter, or between taking an answer and using what it set.
MWIN_NODISCARD bool mwinBusSend(mwinLinuxBus* bus, DBusMessage* message, mwinBusCall* call,
                                uint64_t nowNs);

// Sends a method call whose answer does not matter, and lets it go; the
// bus is pumped after, as by mwinBusSend.
void mwinBusTell(mwinLinuxBus* bus, DBusMessage* message);

// mwinBusSend and mwinBusTell without the pump: the call is queued, and
// the next pump writes it. Nothing is dispatched, so a module's state
// stays as it was.
MWIN_NODISCARD bool mwinBusQueue(mwinLinuxBus* bus, DBusMessage* message, mwinBusCall* call,
                                 uint64_t nowNs);
void mwinBusQueueTell(mwinLinuxBus* bus, DBusMessage* message);

// Reads and writes what the connection can, waiting up to waitMs for
// something to come, and completes the calls answered. A pump that waits
// for nothing does nothing when the socket has nothing to read and
// nothing waits to be written or dispatched.
void mwinBusPump(mwinLinuxBus* bus, int waitMs);

// The answer to a call: NULL while it waits, else the reply, which the
// caller lets go; with *failed set for an error, a call that passed its
// deadline (answered by no reply) or one whose connection went.
DBusMessage* mwinBusAnswer(mwinLinuxBus* bus, mwinBusCall* call, uint64_t nowNs, bool* failed);

// Lets a call go unanswered.
void mwinBusDrop(mwinLinuxBus* bus, mwinBusCall* call);

// Enters the dict entry an array's iterator is at: its key, when it is a
// string, and the iterator of its value, whose type the caller checks
// before reading it. False for an entry of another key or none: a reply
// or a signal is whatever the bus name's owner sent, and libdbus ends the
// process on a read of the wrong type.
MWIN_NODISCARD bool mwinBusEntry(const mwinDBusApi* api, mwinDBusIter* entries, const char** keyOut,
                                 mwinDBusIter* valueOut);

// Closes the connection, which lets the calls on it go, and the library.
void mwinBusClose(mwinLinuxBus* bus);

// The bytes of a unique connection name kept, with its NUL; a longer one
// is never believed.
#define MWIN_BUS_UNIQUE_BYTES 64

// The connection that owns a bus name, followed from owner to owner. Any
// program may send a signal on a bus, to every listener or to one
// connection alone, and a signal's path, interface and member say
// nothing of who sent it: a service's signals are believed only from the
// connection that owns its name.
typedef struct mwinBusOwner
{
    const char* name;
    // The owner's unique name; empty while it is not known, or with no
    // owner.
    char unique[MWIN_BUS_UNIQUE_BYTES];
    // GetNameOwner on its way.
    mwinBusCall call;
} mwinBusOwner;

// Follows a name's owner: listens for the bus's NameOwnerChanged of it,
// then asks GetNameOwner, both queued, so that a change after the answer
// comes behind it.
void mwinBusFollow(mwinLinuxBus* bus, mwinBusOwner* owner, const char* name, uint64_t nowNs);

// Whether message is the bus saying the name changed owner, which it
// takes in place of an answer to GetNameOwner, as it is newer. It sends
// nothing, so a filter may call it.
MWIN_NODISCARD bool mwinBusOwnerChanged(mwinLinuxBus* bus, mwinBusOwner* owner,
                                        DBusMessage* message);

// Whether the name's owner sent message, taking GetNameOwner's answer
// first if it came. It sends nothing, so a filter may call it.
MWIN_NODISCARD bool mwinBusFromOwner(mwinLinuxBus* bus, mwinBusOwner* owner, DBusMessage* message);

// Stops following: lets GetNameOwner go.
void mwinBusUnfollow(mwinLinuxBus* bus, mwinBusOwner* owner);

#endif // MAUL_WINDOW_SRC_LINUX_BUS_H
