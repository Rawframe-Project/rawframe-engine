#include "held.h"

#include "diag.h"
#include "vm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A door this host has called, found by name once and remembered. `beyond` is
// how many slots it takes past the world, which is what a reload holds it to:
// the world may change shape under a reload, and a door that takes the world
// takes as many more slots as the world now is.
typedef struct {
    char *name;
    int32_t entry;
    uint32_t beyond;
} Door;

// The files the build read, each with the mark of the bytes it read, so that a
// change is a change of bytes rather than of a time a file system kept.
typedef struct {
    char *path;
    uint64_t mark;
} Watched;

struct KestHeld {
    char *path;
    char *library;
    size_t room;
    uint64_t work;
    const KestHost *host;
    FILE *errors;
    KestBuild *build;
    KestRuntime *runtime;
    const KestLayout *shape;
    KestValue *world;
    uint32_t slots;
    Door *doors;
    uint32_t door_count;
    uint32_t door_room;
    Watched *watched;
    uint32_t watched_count;
    // Whether there was no room to list what to watch. A file that cannot be
    // read is a change, so a reload finds out what is wrong with it; a file
    // there was no room to watch is the same, rather than one that never
    // changes.
    bool unwatched;
    KestValue *frame;
    uint32_t frame_room;
};

static char *copied(const char *text) {
    if (text == NULL) {
        return NULL;
    }
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length + 1);
    }
    return copy;
}

static void forget_watched(KestHeld *held) {
    for (uint32_t i = 0; i < held->watched_count; i++) {
        free(held->watched[i].path);
    }
    free(held->watched);
    held->watched = NULL;
    held->watched_count = 0;
}

static void watch(KestHeld *held) {
    forget_watched(held);
    held->unwatched = false;
    uint32_t many = 0;
    while (kest_build_read(held->build, many) != NULL) {
        many++;
    }
    held->watched = calloc(many == 0 ? 1 : many, sizeof(Watched));
    if (held->watched == NULL) {
        held->unwatched = true;
        return;
    }
    for (uint32_t i = 0; i < many; i++) {
        char *path = copied(kest_build_read(held->build, i));
        if (path == NULL) {
            held->unwatched = true;
            return;
        }
        held->watched[i].path = path;
        held->watched[i].mark = kest_build_read_mark(held->build, i);
        held->watched_count++;
    }
}

// A frame at least this wide, kept between calls.
static KestValue *frame_of(KestHeld *held, uint32_t wide) {
    if (wide > held->frame_room) {
        KestValue *bigger = realloc(held->frame, wide * sizeof(KestValue));
        if (bigger == NULL) {
            return NULL;
        }
        held->frame = bigger;
        held->frame_room = wide;
    }
    memset(held->frame, 0, held->frame_room * sizeof(KestValue));
    return held->frame;
}

// Every handle of a world said to the machine that made it.
static bool keep_world(KestRuntime *runtime, const KestLayout *shape,
                       const KestValue *world) {
    for (uint16_t i = 0; i < shape->count; i++) {
        if (kest_slot_of(shape->pieces[i].kind) == KEST_S_WORD &&
            !kest_keeps(runtime, world[i])) {
            return false;
        }
    }
    return true;
}

KestHeld *kest_held_new(const char *path, const KestHost *host,
                        const KestBuildOptions *options) {
    KestBuildOptions o;
    memset(&o, 0, sizeof o);
    if (options != NULL &&
        kest_sized_read(&o, KEST_BUILD_OPTIONS_SIZE_1_0, sizeof o, options) !=
            KEST_SIZED_READ) {
        // Said, where it can be, by the build that reads them the same way.
        kest_build(path, options);
        return NULL;
    }
    // Handed on as this library's own options, of the size it knows: what
    // the host's said was read above, and the rest was nought.
    o.size = sizeof o;
    FILE *errors = o.errors;
    KestHeld *held = calloc(1, sizeof(KestHeld));
    if (held == NULL) {
        return NULL;
    }
    held->path = copied(path);
    held->library = copied(o.library);
    held->room = o.room;
    held->work = o.work;
    held->host = host;
    held->errors = errors;
    // In text whatever `form` says: a reload reads the first error's line
    // back to say it.
    o.form = KEST_FORM_TEXT;
    held->build = kest_build(path, &o);
    if (held->build != NULL) {
        held->runtime = kest_start(held->build, host, NULL);
    }
    if (held->path == NULL || held->runtime == NULL) {
        if (held->build != NULL && errors != NULL) {
            kest_build_report(held->build, errors, KEST_FORM_TEXT);
        }
        kest_held_free(held);
        return NULL;
    }
    watch(held);
    return held;
}

bool kest_held_free(KestHeld *held) {
    if (held == NULL) {
        return true;
    }
    bool freed =
        kest_runtime_free(held->runtime) && kest_build_free(held->build);
    for (uint32_t i = 0; i < held->door_count; i++) {
        free(held->doors[i].name);
    }
    free(held->doors);
    forget_watched(held);
    free(held->world);
    free(held->frame);
    free(held->path);
    free(held->library);
    free(held);
    return freed;
}

KestRuntime *kest_held_runtime(KestHeld *held) {
    return held == NULL ? NULL : held->runtime;
}

// What a call came to: answered, refused by the machine, or never made for
// want of a frame to make it in, which is this host's room and no answer of
// the program's.
typedef enum {
    CALLED,
    CALL_REFUSED,
    CALL_NO_ROOM,
} Called;

// Where the world goes in a frame, and what the frame has to be to hold a
// call of `entry` with `count` more values in it.
static Called call_with(KestHeld *held, KestRuntime *runtime, int32_t entry,
                        bool with_world, const KestValue *args, uint32_t count,
                        KestValue **answered) {
    uint32_t in_front = with_world ? held->slots : 0;
    uint32_t wide = kest_frame_slots(runtime, entry);
    if (wide < in_front + count) {
        wide = in_front + count;
    }
    KestValue *frame = frame_of(held, wide);
    if (frame == NULL) {
        return CALL_NO_ROOM;
    }
    if (in_front > 0) {
        memcpy(frame, held->world, in_front * sizeof(KestValue));
    }
    if (count > 0) {
        memcpy(frame + in_front, args, count * sizeof(KestValue));
    }
    // A machine that ran out of room while it ran is refused for that and
    // not for what the program answered. What it last had refused is no way
    // to tell: a refusal of the same size as the one before leaves it where it
    // was, and a second reload refused for room blamed `save`.
    uint64_t ran_out = kest_runtime_ran_out(runtime);
    if (!kest_call(runtime, entry, frame, wide)) {
        if (held->errors != NULL) {
            kest_report(runtime, held->errors, KEST_FORM_TEXT);
        }
        return kest_runtime_ran_out(runtime) != ran_out ? CALL_NO_ROOM
                                                        : CALL_REFUSED;
    }
    *answered = frame;
    return CALLED;
}

// Values a host said it had and gave no address for, which were copied from
// nothing: refused the way `kest_takes_text` refuses words with no list,
// before a frame is made, and named the way the host named the door.
static bool unhanded(const KestHeld *held, const char *entry,
                     const KestValue *args, uint32_t count) {
    if (args != NULL || count == 0) {
        return false;
    }
    char said[256];
    snprintf(said, sizeof said,
             "`%s` was handed %u value%s and no address to find them at", entry,
             count, count == 1 ? "" : "s");
    kest_diags_say_one(held->errors, false, "K0636", said);
    return true;
}

bool kest_held_begin(KestHeld *held, const char *entry, const KestValue *args,
                     uint32_t count) {
    if (held == NULL || entry == NULL || unhanded(held, entry, args, count)) {
        return false;
    }
    int32_t found = -1;
    const KestLayout *shape = kest_entry(held->runtime, entry, &found)
                                  ? kest_frame_gives(held->runtime, found)
                                  : NULL;
    KestValue *frame = NULL;
    if (shape == NULL || call_with(held, held->runtime, found, false, args,
                                   count, &frame) != CALLED) {
        return false;
    }
    KestValue *world =
        malloc((shape->slots == 0 ? 1 : shape->slots) * sizeof(KestValue));
    if (world == NULL) {
        return false;
    }
    memcpy(world, frame, shape->slots * sizeof(KestValue));
    if (!keep_world(held->runtime, shape, world)) {
        free(world);
        return false;
    }
    free(held->world);
    held->world = world;
    held->slots = shape->slots;
    held->shape = shape;
    return true;
}

// A door by name: remembered after the first time, with how much it takes
// beyond the world.
static Door *door_named(KestHeld *held, const char *name) {
    for (uint32_t i = 0; i < held->door_count; i++) {
        if (strcmp(held->doors[i].name, name) == 0) {
            return &held->doors[i];
        }
    }
    int32_t entry = -1;
    if (!kest_entry(held->runtime, name, &entry)) {
        return NULL;
    }
    if (held->door_count == held->door_room) {
        uint32_t room = held->door_room == 0 ? 8 : held->door_room * 2;
        Door *bigger = realloc(held->doors, room * sizeof(Door));
        if (bigger == NULL) {
            return NULL;
        }
        held->doors = bigger;
        held->door_room = room;
    }
    char *kept = copied(name);
    if (kept == NULL) {
        return NULL;
    }
    uint32_t takes = kest_frame_takes(held->runtime, entry);
    Door *door = &held->doors[held->door_count++];
    door->name = kept;
    door->entry = entry;
    door->beyond = takes > held->slots ? takes - held->slots : 0;
    return door;
}

bool kest_held_call(KestHeld *held, const char *entry, const KestValue *args,
                    uint32_t count, KestValue *answer) {
    if (held == NULL || entry == NULL || unhanded(held, entry, args, count)) {
        return false;
    }
    Door *door = door_named(held, entry);
    KestValue *frame = NULL;
    if (door == NULL || call_with(held, held->runtime, door->entry, true, args,
                                  count, &frame) != CALLED) {
        return false;
    }
    if (answer != NULL) {
        *answer = frame[0];
    }
    return true;
}

// A run's bytes, where the handle is one. What a handle holds is a run of
// elements, another kind of thing, or nothing, and only the first has bytes to
// read.
static const KestRun *run_of(KestValue value) {
    const KestRun *run = value.object;
    if (run == NULL || run->what != KEST_RUN_IS) {
        return NULL;
    }
    return run;
}

const void *kest_held_run(KestHeld *held, const char *piece, uint32_t *count,
                          uint16_t *stride) {
    if (held == NULL || piece == NULL || held->shape == NULL) {
        return NULL;
    }
    for (uint16_t i = 0; i < held->shape->count; i++) {
        const char *name = held->shape->pieces[i].name;
        if (name == NULL || strcmp(name, piece) != 0 ||
            kest_slot_of(held->shape->pieces[i].kind) != KEST_S_WORD) {
            continue;
        }
        const KestRun *run = run_of(held->world[i]);
        if (run == NULL) {
            return NULL;
        }
        if (count != NULL) {
            *count = run->length;
        }
        if (stride != NULL) {
            *stride = run->stride;
        }
        return run->bytes;
    }
    return NULL;
}

// The mark of a file as it is now, read with the C library and nothing else,
// in the arithmetic the build marked it with.
static bool marked(const char *path, uint64_t *mark) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    uint64_t folded = KEST_MARK_START;
    unsigned char chunk[4096];
    size_t got = 0;
    while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        folded = kest_mark_bytes(folded, chunk, got);
    }
    bool read = !ferror(file);
    fclose(file);
    *mark = folded;
    return read;
}

bool kest_held_changed(KestHeld *held) {
    if (held == NULL) {
        return false;
    }
    if (held->unwatched) {
        return true;
    }
    for (uint32_t i = 0; i < held->watched_count; i++) {
        uint64_t now = 0;
        // A file that cannot be read now is a change as well: it was read
        // once, and what a reload would read is not that.
        if (!marked(held->watched[i].path, &now) ||
            now != held->watched[i].mark) {
            return true;
        }
    }
    return false;
}

static bool refused(char *said, size_t room, const char *why,
                    const char *name) {
    if (said != NULL && room > 0) {
        snprintf(said, room, why, name == NULL ? "" : name);
    }
    return false;
}

// The line of `heard` that starts at `at`, without its break, put into
// `said` after the `used` bytes there, and where the text now ends. A line
// that does not fit is cut where a whole character ends and answered as
// full, the way `kest_put` cuts.
static size_t heard_line(FILE *heard, long at, char *said, size_t room,
                         size_t used) {
    if (used + 1 >= room || fseek(heard, at, SEEK_SET) != 0) {
        return used;
    }
    size_t from = used;
    int c = 0;
    while ((c = fgetc(heard)) != EOF && c != '\n') {
        if (used + 1 == room) {
            size_t lead = used;
            while (lead > from &&
                   ((unsigned char)said[lead - 1] & 0xc0) == 0x80) {
                lead--;
            }
            if (lead > from) {
                unsigned char top = (unsigned char)said[lead - 1];
                size_t width = top >= 0xf0   ? 4
                               : top >= 0xe0 ? 3
                               : top >= 0xc0 ? 2
                                             : 1;
                if (used - (lead - 1) < width) {
                    used = lead - 1;
                }
            }
            memset(said + used, 0, room - used);
            return room - 1;
        }
        said[used++] = (char)c;
    }
    said[used] = '\0';
    return used;
}

bool kest_held_reload(KestHeld *held, const char *path, char *said,
                      size_t room) {
    if (held == NULL) {
        return refused(said, room, "nothing is held%s", NULL);
    }
    const char *from = path == NULL ? held->path : path;
    // Built into a file of its own first, so that the first thing it said can
    // go into `said` as well as all of it to the errors this was made with: a
    // game draws `said` in a corner, and a refusal that says only that it was
    // refused sends the person back to a terminal to find out what for.
    FILE *heard = kest_scratch_file();
    KestBuildOptions again = {sizeof(KestBuildOptions),
                              held->library,
                              heard != NULL ? heard : held->errors,
                              KEST_FORM_TEXT,
                              held->room,
                              held->work};
    KestBuild *candidate = kest_build(from, &again);
    if (heard != NULL) {
        // Where the first error's line starts and where the place after it
        // does, read back whole once everything heard has been passed on.
        // Each was kept in 512 bytes of its own, so a long name in the
        // message cut what the host was told there whatever room it gave.
        long first = -1;
        long where = -1;
        bool starts = true;
        char line[512];
        rewind(heard);
        long at = ftell(heard);
        while (fgets(line, sizeof(line), heard) != NULL) {
            if (held->errors != NULL) {
                fputs(line, held->errors);
            }
            if (starts && first < 0 && strncmp(line, "error", 5) == 0) {
                first = at;
            } else if (starts && first >= 0 && where < 0) {
                const char *arrow = strstr(line, "--> ");
                if (arrow != NULL) {
                    where = at + (long)(arrow - line) + 4;
                }
            }
            size_t got = strlen(line);
            starts = got > 0 && line[got - 1] == '\n';
            at = ftell(heard);
        }
        if (candidate == NULL && first >= 0) {
            if (said != NULL && room > 0) {
                size_t used = kest_put(said, room, 0, "refused at building: ");
                used = heard_line(heard, first, said, room, used);
                used = kest_put(said, room, used, " at ");
                if (where >= 0) {
                    heard_line(heard, where, said, room, used);
                } else {
                    kest_put(said, room, used, "%s", from);
                }
            }
            fclose(heard);
            return false;
        }
        fclose(heard);
    }
    if (candidate == NULL) {
        return refused(said, room, "refused at building `%s`", from);
    }
    KestRuntime *fresh = kest_start(candidate, held->host, NULL);
    int32_t save = -1;
    int32_t restore = -1;
    bool saves = kest_entry(held->runtime, "save", &save);
    const KestLayout *shape =
        fresh != NULL && kest_entry(fresh, "restore", &restore)
            ? kest_frame_gives(fresh, restore)
            : NULL;
    if (fresh == NULL || !saves || shape == NULL) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       fresh == NULL ? "refused at starting a machine%s"
                       : !saves      ? "refused: the running program has no "
                                       "`save`%s"
                                     : "refused: the new program has no "
                                       "`restore` that answers a world%s",
                       NULL);
    }

    // Every door this host has called, held to being there and taking what
    // it took beyond the world. Asked before anything is saved, because this
    // is the refusal that costs nothing to back out of.
    for (uint32_t i = 0; i < held->door_count; i++) {
        int32_t entry = -1;
        bool there = kest_entry(fresh, held->doors[i].name, &entry);
        uint32_t takes = there ? kest_frame_takes(fresh, entry) : 0;
        uint32_t beyond = takes > shape->slots ? takes - shape->slots : 0;
        if (!there || beyond != held->doors[i].beyond) {
            kest_runtime_free(fresh);
            kest_build_free(candidate);
            return refused(said, room,
                           !there ? "refused: the new program has no `%s`"
                                  : "refused: `%s` takes something other "
                                    "than it took",
                           held->doors[i].name);
        }
    }

    // Saved by the running machine, and copied out of it before it goes.
    KestValue *frame = NULL;
    const KestRun *bytes = NULL;
    Called saved = call_with(held, held->runtime, save, true, NULL, 0, &frame);
    if (saved == CALL_NO_ROOM) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: there was no room to call `save`%s", NULL);
    }
    if (saved == CALLED) {
        bytes = run_of(frame[0]);
    }
    if (bytes == NULL || bytes->stride != 1) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room, "refused: `save` did not answer bytes%s",
                       NULL);
    }
    uint32_t length = bytes->length;
    uint8_t *copy = malloc(length == 0 ? 1 : length);
    if (copy == NULL) {
        // The host's room, not the program's answer.
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: there was no room to copy what `save` "
                       "answered%s",
                       NULL);
    }
    if (length > 0) {
        memcpy(copy, bytes->bytes, length);
    }

    // And made again by the new one out of nothing but those bytes.
    // A lend the new machine had no room to write down is its room and not
    // the program's answer, as a frame there was no room for is; the machine
    // is a new one, so any time it has said it had no room is this one.
    KestValue lent = kest_borrow(fresh, copy, length, "u8", 1);
    Called restored =
        lent.object == NULL
            ? (kest_runtime_ran_out(fresh) != 0 ? CALL_NO_ROOM : CALL_REFUSED)
            : call_with(held, fresh, restore, false, &lent, 1, &frame);
    bool made = restored == CALLED;
    KestValue *world =
        malloc((shape->slots == 0 ? 1 : shape->slots) * sizeof(KestValue));
    if (made && world != NULL) {
        memcpy(world, frame, shape->slots * sizeof(KestValue));
    }
    if (lent.object != NULL) {
        kest_lend_ends(fresh, lent);
    }
    free(copy);
    if (restored == CALL_NO_ROOM) {
        free(world);
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: there was no room to hand `restore` what "
                       "was saved%s",
                       NULL);
    }
    if (made && world == NULL) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: there was no room to hold the world "
                       "`restore` made%s",
                       NULL);
    }
    // Keeping a handle is refused only for want of room to remember it.
    if (made && !keep_world(fresh, shape, world)) {
        free(world);
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: there was no room to keep the world "
                       "`restore` made%s",
                       NULL);
    }
    if (!made || world == NULL) {
        free(world);
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: `restore` would not make a world of what "
                       "was saved%s",
                       NULL);
    }

    // Published: the old machine and its build go now and not before.
    kest_runtime_free(held->runtime);
    kest_build_free(held->build);
    held->runtime = fresh;
    held->build = candidate;
    free(held->world);
    held->world = world;
    held->slots = shape->slots;
    held->shape = shape;
    for (uint32_t i = 0; i < held->door_count; i++) {
        // Every one was found above, in the same program.
        kest_entry(fresh, held->doors[i].name, &held->doors[i].entry);
    }
    if (path != NULL && strcmp(path, held->path) != 0) {
        char *kept = copied(path);
        if (kept != NULL) {
            free(held->path);
            held->path = kept;
        }
    }
    watch(held);
    if (said != NULL && room > 0) {
        snprintf(said, room, "reloaded %s, %u byte(s) of world carried over",
                 held->path, (unsigned)length);
    }
    return true;
}
