// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The system's time zone on Linux (linux_time_zone.h).

#include "linux_time_zone.h"

#include <fcntl.h>
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define DRAIN_NS  500000000ull
#define MAX_LINKS 8
#define ZONEINFO  "zoneinfo/"

size_t mwinLinuxZoneOfPath(const char* path, const char** idOut)
{
    *idOut = nullptr;
    const char* found = nullptr;
    for (const char* at = strstr(path, ZONEINFO); at != nullptr; at = strstr(at + 1, ZONEINFO))
    {
        found = at + strlen(ZONEINFO);
    }
    if (found == nullptr)
    {
        return 0;
    }
    if (strncmp(found, "posix/", 6) == 0 || strncmp(found, "right/", 6) == 0)
    {
        found += 6;
    }
    *idOut = found;
    return strlen(found);
}

// The zone a link names, followed through links to a path with
// "zoneinfo/" in it.
static void ReadLink(const mwinLinuxTimeZone* zone, const char* link, uint64_t nowNs)
{
    char path[MWIN_LINUX_ZONE_PATH_BYTES];
    char target[MWIN_LINUX_ZONE_PATH_BYTES];
    size_t linkLength = strlen(link);
    if (linkLength >= sizeof(path))
    {
        mwinSetTimeZone(zone->context, nullptr, 0, nowNs);
        return;
    }
    memcpy(path, link, linkLength + 1);
    for (int hop = 0; hop < MAX_LINKS; hop++)
    {
        ssize_t got = readlink(path, target, sizeof(target) - 1);
        if (got <= 0 || (size_t)got >= sizeof(target) - 1)
        {
            break;
        }
        target[got] = '\0';
        const char* id = nullptr;
        size_t length = mwinLinuxZoneOfPath(target, &id);
        if (length > 0)
        {
            mwinSetTimeZone(zone->context, id, length, nowNs);
            return;
        }
        // A relative target is from the link's folder.
        const char* slash = strrchr(path, '/');
        int folder = target[0] == '/' || slash == nullptr ? 0 : (int)(slash - path);
        char next[MWIN_LINUX_ZONE_PATH_BYTES];
        int written = folder > 0 ? snprintf(next, sizeof(next), "%.*s/%s", folder, path, target)
                                 : snprintf(next, sizeof(next), "%s", target);
        if (written < 0 || (size_t)written >= sizeof(next))
        {
            break;
        }
        memcpy(path, next, (size_t)written + 1);
    }
    mwinSetTimeZone(zone->context, nullptr, 0, nowNs);
}

// Debian's timezone file: its first line, where the file is a regular
// one short enough to hold an id.
MWIN_NODISCARD static bool ReadTimezoneFile(const mwinLinuxTimeZone* zone, uint64_t nowNs)
{
    char path[MWIN_LINUX_ZONE_PATH_BYTES + 16];
    (void)snprintf(path, sizeof(path), "%s/timezone", zone->folder);
    int file = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (file < 0)
    {
        return false;
    }
    struct stat status;
    char text[MWIN_TIME_ZONE_BYTES + 2];
    ssize_t got = -1;
    if (fstat(file, &status) == 0 && S_ISREG(status.st_mode))
    {
        got = read(file, text, sizeof(text));
    }
    (void)close(file);
    if (got < 0)
    {
        return false;
    }
    size_t length = 0;
    while (length < (size_t)got && text[length] != '\n')
    {
        length++;
    }
    // A first line that fills the room may go on past it.
    mwinSetTimeZone(zone->context, text, length < sizeof(text) ? length : 0, nowNs);
    return true;
}

// The zone from the folder: localtime's link, else the timezone file.
static void ReadFolder(const mwinLinuxTimeZone* zone, uint64_t nowNs)
{
    char link[MWIN_LINUX_ZONE_PATH_BYTES + 16];
    (void)snprintf(link, sizeof(link), "%s/localtime", zone->folder);
    struct stat status;
    if (lstat(link, &status) == 0 && S_ISLNK(status.st_mode))
    {
        ReadLink(zone, link, nowNs);
        return;
    }
    if (!ReadTimezoneFile(zone, nowNs))
    {
        mwinSetTimeZone(zone->context, nullptr, 0, nowNs);
    }
}

// The zone TZ names; false where it names the folder's localtime, which
// is read as though TZ were not set.
MWIN_NODISCARD static bool ReadTz(const mwinLinuxTimeZone* zone, const char* tz, uint64_t nowNs)
{
    if (tz[0] == ':')
    {
        tz++;
    }
    if (tz[0] == '\0')
    {
        mwinSetTimeZone(zone->context, "UTC", 3, nowNs);
        return true;
    }
    if (tz[0] != '/')
    {
        mwinSetTimeZone(zone->context, tz, strlen(tz), nowNs);
        return true;
    }
    char local[MWIN_LINUX_ZONE_PATH_BYTES + 16];
    (void)snprintf(local, sizeof(local), "%s/localtime", zone->folder);
    if (strcmp(tz, local) == 0)
    {
        return false;
    }
    const char* id = nullptr;
    size_t length = mwinLinuxZoneOfPath(tz, &id);
    mwinSetTimeZone(zone->context, id, length, nowNs);
    return true;
}

void mwinTimeZoneStart(mwinLinuxTimeZone* zone, mwinContext* context, const char* folder,
                       uint64_t nowNs)
{
    *zone = (mwinLinuxTimeZone){.context = context, .watch = -1, .drainedNs = nowNs};
    int written = snprintf(zone->folder, sizeof(zone->folder), "%s", folder);
    if (written < 0 || (size_t)written >= sizeof(zone->folder))
    {
        zone->folder[0] = '\0';
        return;
    }
    const char* tz = getenv("TZ");
    if (tz != nullptr && ReadTz(zone, tz, nowNs))
    {
        return;
    }
    int watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (watch >= 0 && inotify_add_watch(watch, zone->folder,
                                        IN_CREATE | IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM |
                                            IN_DELETE | IN_ONLYDIR) < 0)
    {
        (void)close(watch);
        watch = -1;
    }
    zone->watch = watch;
    ReadFolder(zone, nowNs);
}

void mwinTimeZonePump(mwinLinuxTimeZone* zone, uint64_t nowNs)
{
    if (zone->watch < 0 || nowNs - zone->drainedNs < DRAIN_NS)
    {
        return;
    }
    zone->drainedNs = nowNs;
    alignas(struct inotify_event) char events[4096];
    bool changed = false;
    for (;;)
    {
        ssize_t got = read(zone->watch, events, sizeof(events));
        if (got <= 0)
        {
            break;
        }
        for (size_t at = 0; at + sizeof(struct inotify_event) <= (size_t)got;)
        {
            const struct inotify_event* event = (const struct inotify_event*)(events + at);
            changed = changed || (event->mask & IN_Q_OVERFLOW) != 0 ||
                      (event->len > 0 && (strcmp(event->name, "localtime") == 0 ||
                                          strcmp(event->name, "timezone") == 0));
            at += sizeof(struct inotify_event) + event->len;
        }
    }
    if (changed)
    {
        ReadFolder(zone, nowNs);
    }
}

void mwinTimeZoneStop(mwinLinuxTimeZone* zone)
{
    if (zone->watch >= 0)
    {
        (void)close(zone->watch);
        zone->watch = -1;
    }
}
