// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The system's time zone on Linux, for the Wayland and X11 backends
// alike. TZ means what it means to the GNU C Library, read by code of our
// own:
// - TZ, when it is set: empty for UTC; else, less a leading ':', a path
//   names its zone by what follows "zoneinfo/" in it, and anything else
//   is the zone's name. TZ naming the folder's localtime is as if it
//   were not set.
// - Else the link /etc/localtime, followed up to eight links to a path
//   with "zoneinfo/" in it, whose rest names the zone. A "posix/" or
//   "right/" before the name is the database's variant, not the zone's
//   name.
// - Else Debian's /etc/timezone, its first line.
// What comes out is only taken where it can be a zone's id
// (mwinSetTimeZone), so a POSIX rule string or a path past "zoneinfo/"
// that climbs out of it is none. Without TZ, /etc is watched through
// inotify for localtime or timezone made, written, renamed or removed
// (timedatectl renames a new link into place; ln -sf removes and makes
// one), and the zone read again: the watch is drained without waiting
// at most every half second, a time zone changing rarely.

#ifndef MAUL_WINDOW_SRC_LINUX_TIME_ZONE_H
#define MAUL_WINDOW_SRC_LINUX_TIME_ZONE_H

#include "core.h"

// The longest path of a link followed, in bytes.
#define MWIN_LINUX_ZONE_PATH_BYTES 512

typedef struct mwinLinuxTimeZone
{
    mwinContext* context;
    // The inotify watch, -1 for none, and when it was last drained.
    int watch;
    uint64_t drainedNs;
    // The folder that holds localtime and timezone, /etc but for tests.
    char folder[MWIN_LINUX_ZONE_PATH_BYTES];
} mwinLinuxTimeZone;

// The zone a path names: what follows its last "zoneinfo/", less the
// database's variant, and its length; 0 and null for none. Plain values,
// for tests.
size_t mwinLinuxZoneOfPath(const char* path, const char** idOut);

// Reads the zone in a folder (/etc), from TZ first, and watches the
// folder while TZ is not set; a folder that cannot be watched is read
// once.
void mwinTimeZoneStart(mwinLinuxTimeZone* zone, mwinContext* context, const char* folder,
                       uint64_t nowNs);

// Drains the watch, at most every half second, and reads the zone again
// when localtime or timezone changed.
void mwinTimeZonePump(mwinLinuxTimeZone* zone, uint64_t nowNs);

// Closes the watch.
void mwinTimeZoneStop(mwinLinuxTimeZone* zone);

#endif // MAUL_WINDOW_SRC_LINUX_TIME_ZONE_H
