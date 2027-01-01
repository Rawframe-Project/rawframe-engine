#include "held.h"

#include "diag.h"
#include "types.h"
#include "vm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A door this host has called, found by name once and remembered, with what a
// reload holds it to: how many slots it takes past the world, the layouts of
// what it takes there folded into one mark, and the mark of what it gives. The
// world may change shape under a reload, and a door that takes the world takes
// as many more slots as the world now is; so what is in front of those is held
// to being the world and no more, and a door that gives the world is held to
// giving the world it now is.
typedef struct {
    char *name;
    int32_t entry;
    uint32_t beyond;
    uint64_t takes;
    uint64_t gives;
    bool gives_world;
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
    KestWrite write;
    void *own;
    // How many calls, reloads and things said are going on, from inside which
    // a function of the host's may ask for this to be freed or replaced.
    uint32_t busy;
    // Whether a reload is, which makes the next world itself.
    bool reloading;
    KestBuild *build;
    KestRuntime *runtime;
    const KestLayout *shape;
    // The world's type, which is what says a door gives the world: another
    // struct may be laid out as it is.
    const KestType *type;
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

// How many slots of the world a piece is. A piece is one slot, except text,
// which is one piece and two slots: where its bytes are and how many. Reading
// the world a slot a piece read every piece after a piece of text one slot
// early, its length as a handle.
static uint32_t slots_of_piece(const KestPiece *piece) {
    return kest_slot_of(piece->kind) == KEST_S_TEXT ? 2u : 1u;
}

// Every slot of a world said to the machine that made it. Not only the pieces
// that are handles: text the program made is the machine's memory too, and so
// is a handle a case carries, which a layout says only is a payload. A slot
// that is no address of the machine's keeps nothing, so asking about every one
// keeps what the world stands on, as a walk of the slots would.
static bool keep_world(KestRuntime *runtime, const KestLayout *shape,
                       const KestValue *world) {
    for (uint16_t slot = 0; slot < shape->slots; slot++) {
        if (!kest_keeps(runtime, world[slot])) {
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
    held->write = o.write;
    held->own = o.own;
    // In text whatever `form` says: a reload reads the first error's line
    // back to say it.
    o.form = KEST_FORM_TEXT;
    held->build = kest_build(path, &o);
    if (held->build != NULL) {
        held->runtime = kest_start(held->build, host, NULL);
    }
    if (held->path == NULL || held->runtime == NULL) {
        if (held->build != NULL && o.write != NULL) {
            kest_build_report_to(held->build, o.write, o.own, KEST_FORM_TEXT);
        } else if (held->build != NULL && errors != NULL) {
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
    if (held->busy > 0) {
        return false;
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

// What a machine has to say, written where this program's reports go. A
// function of the host's may be handed it, so what is held stands meanwhile.
static void pass_report(KestHeld *held, KestRuntime *runtime) {
    held->busy++;
    if (held->write != NULL) {
        kest_report_to(runtime, held->write, held->own, KEST_FORM_TEXT);
    } else if (held->errors != NULL) {
        kest_report(runtime, held->errors, KEST_FORM_TEXT);
    }
    held->busy--;
}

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
    // Out of what is held while it is called with: a function of the host's
    // may call in again, and that call has a frame of its own.
    uint32_t frame_room = held->frame_room;
    held->frame = NULL;
    held->frame_room = 0;
    held->busy++;
    bool went = kest_call(runtime, entry, frame, wide);
    // Asked before a function of the host's is handed the report, which may
    // call this machine and run it out of room itself.
    bool no_room = kest_runtime_ran_out(runtime) != ran_out;
    if (!went) {
        pass_report(held, runtime);
    }
    held->busy--;
    free(held->frame);
    held->frame = frame;
    held->frame_room = frame_room;
    if (!went) {
        return no_room ? CALL_NO_ROOM : CALL_REFUSED;
    }
    *answered = frame;
    return CALLED;
}

// What a host asked for that this file refuses before a frame is made, written
// where the reports of its calls go.
static void say_refused(KestHeld *held, const char *code, const char *said) {
    KestOut out;
    held->busy++;
    kest_diags_say_out(
        kest_out_begin(&out, held->errors, held->write, held->own),
        KEST_FORM_TEXT, code, said);
    held->busy--;
}

// The function a host calls by name. Where no one function has it, a name of
// several or of one of the host's own is said by the machine, and any other
// here: a call that only answered false looked like one that had failed.
static bool entry_named(KestHeld *held, const char *name, int32_t *entry) {
    if (kest_entry(held->runtime, name, entry)) {
        return true;
    }
    KestSaid said;
    if (kest_said(held->runtime, 0, &said)) {
        pass_report(held, held->runtime);
        return false;
    }
    char line[256];
    snprintf(line, sizeof line, "no one function is `%s`", name);
    say_refused(held, "K0624", line);
    return false;
}

// Values a host said it had and gave no address for, which were copied from
// nothing: refused the way `kest_takes_text` refuses words with no list,
// before a frame is made, and named the way the host named the door.
static bool unhanded(KestHeld *held, const char *entry, const KestValue *args,
                     uint32_t count) {
    if (args != NULL || count == 0) {
        return false;
    }
    char said[256];
    snprintf(said, sizeof said,
             "`%s` was handed %u value%s and no address to find them at", entry,
             count, count == 1 ? "" : "s");
    say_refused(held, "K0636", said);
    return true;
}

// How many slots a door takes past the first `slots` of its frame. Counted in
// slots and not in arguments: the world is one argument however many slots it
// fills, so the arguments past it are as many after a field is added to it
// and the slots of all of them are that many more.
static uint32_t slots_past(KestRuntime *runtime, int32_t entry,
                           uint32_t slots) {
    uint32_t wide =
        kest_frame_at(runtime, entry, kest_frame_takes(runtime, entry));
    return wide > slots ? wide - slots : 0;
}

// Whether a call hands other than the `takes` slots its entry has for the
// host's values: too few were nought to the program, and too many were dropped.
static bool miscounted(KestHeld *held, const char *entry, uint32_t takes,
                       uint32_t count) {
    if (count == takes) {
        return false;
    }
    char said[256];
    snprintf(said, sizeof said, "`%s` takes %u slot%s from the host, not %u",
             entry, takes, takes == 1 ? "" : "s", count);
    say_refused(held, "K0636", said);
    return true;
}

// The type of what a door gives, or NULL where it gives nothing.
static const KestType *type_given(KestRuntime *runtime, int32_t entry) {
    return kest_frame_type(runtime, entry, kest_frame_takes(runtime, entry));
}

// Whether two types are one. A layout does not say: two structs of the same
// fields are laid out alike.
static bool one_type(const KestType *given, const KestType *type) {
    return given != NULL && type != NULL && kest_type_equal(given, type) &&
           kest_type_equal(type, given);
}

// Whether a door gives this type and no other.
static bool gives_type(KestRuntime *runtime, int32_t entry,
                       const KestType *type) {
    return one_type(type_given(runtime, entry), type);
}

// Whether a door takes the world first, or nothing at all. Beside no world, as
// before one is begun, there is none in front.
static bool takes_first(KestRuntime *runtime, int32_t entry,
                        const KestType *world) {
    return world == NULL || kest_frame_takes(runtime, entry) == 0 ||
           one_type(kest_frame_type(runtime, entry, 0), world);
}

// Whether a type is `[u8]`, which is what a save is.
static bool is_bytes(const KestType *type) {
    return type != NULL && type->tag == KEST_T_ARRAY &&
           type->element->tag == KEST_T_INT && type->element->width == 8 &&
           !type->element->is_signed;
}

// One argument's or a result's layout and type folded into `*mark`. The
// layout says where each piece sits and what it is; the type is everything
// reachable from it, which the layout is the same for: what a handle points
// at, what a function takes, gives and promises, and what every field of a
// struct and every case of an enum is, however far down. A host that hands
// what one door gave to another across a reload, or writes a case's payload,
// is holding both programs to all of it. False when there was no room to
// walk it.
static bool shape_of(KestRuntime *runtime, int32_t entry, uint32_t which,
                     const KestLayout *layout, uint64_t *mark) {
    *mark = kest_mark_number(*mark, kest_layout_mark(layout), 8);
    KestTypeWalk walk = {0};
    bool walked =
        kest_type_mark(mark, kest_frame_type(runtime, entry, which), &walk);
    kest_type_walk_free(&walk);
    return walked;
}

// What a door takes past the first `slots` of its frame, every argument that
// reaches past them, folded in order. A slot count alone is held by an `i32`
// turned `f32`, and the host writes the same bits into it.
static bool taken_past(KestRuntime *runtime, int32_t entry, uint32_t slots,
                       uint64_t *mark) {
    *mark = KEST_MARK_START;
    for (uint32_t which = 0;; which++) {
        const KestLayout *layout = kest_frame_layout(runtime, entry, which);
        if (layout == NULL) {
            return true;
        }
        if (kest_frame_at(runtime, entry, which + 1) > slots &&
            !shape_of(runtime, entry, which, layout, mark)) {
            return false;
        }
    }
}

// What a door gives, as a mark: nought for nothing.
static bool given(KestRuntime *runtime, int32_t entry, uint64_t *mark) {
    const KestLayout *layout = kest_frame_gives(runtime, entry);
    *mark = 0;
    if (layout == NULL) {
        return true;
    }
    *mark = KEST_MARK_START;
    return shape_of(runtime, entry, kest_frame_takes(runtime, entry), layout,
                    mark);
}

// What a door is beside a world of `slots` slots and of type `world`: what it
// takes past it, and whether it gives one. False where there is no room to ask.
static bool read_door(KestRuntime *runtime, Door *door, uint32_t slots,
                      const KestType *world) {
    door->beyond = slots_past(runtime, door->entry, slots);
    door->gives_world = gives_type(runtime, door->entry, world);
    return taken_past(runtime, door->entry, slots, &door->takes);
}

// A door by name, where it was called before.
static Door *door_known(KestHeld *held, const char *name) {
    for (uint32_t i = 0; i < held->door_count; i++) {
        if (strcmp(held->doors[i].name, name) == 0) {
            return &held->doors[i];
        }
    }
    return NULL;
}

// Remembers a door that is about to be called for the first time. One that is
// refused is not: a reload holds every door here to what it was.
static bool door_kept(KestHeld *held, const char *name, Door door) {
    if (held->door_count == held->door_room) {
        uint32_t room = held->door_room == 0 ? 8 : held->door_room * 2;
        Door *bigger = realloc(held->doors, room * sizeof(Door));
        if (bigger == NULL) {
            return false;
        }
        held->doors = bigger;
        held->door_room = room;
    }
    door.name = copied(name);
    if (door.name == NULL) {
        return false;
    }
    held->doors[held->door_count++] = door;
    return true;
}

bool kest_held_begin(KestHeld *held, const char *entry, const KestValue *args,
                     uint32_t count) {
    if (held == NULL || entry == NULL || unhanded(held, entry, args, count)) {
        return false;
    }
    if (held->reloading) {
        char said[256];
        snprintf(said, sizeof said,
                 "`%s` was to begin a world while a reload carries one over",
                 entry);
        say_refused(held, "K0636", said);
        return false;
    }
    int32_t found = -1;
    const KestLayout *shape = entry_named(held, entry, &found)
                                  ? kest_frame_gives(held->runtime, found)
                                  : NULL;
    KestValue *frame = NULL;
    if (shape == NULL ||
        miscounted(held, entry, slots_past(held->runtime, found, 0), count) ||
        call_with(held, held->runtime, found, false, args, count, &frame) !=
            CALLED) {
        return false;
    }
    KestValue *world =
        malloc((shape->slots == 0 ? 1 : shape->slots) * sizeof(KestValue));
    if (world == NULL) {
        return false;
    }
    memcpy(world, frame, shape->slots * sizeof(KestValue));
    // A door called before was read beside the world there was then, or none,
    // and is read again beside this one. One that does not take it is no door
    // of this world and is forgotten. Apart from what is held, so that a begin
    // there is no room for leaves everything as it was.
    const KestType *type = type_given(held->runtime, found);
    uint32_t many = held->door_count;
    Door *doors = NULL;
    bool read = true;
    if (many > 0) {
        doors = malloc(many * sizeof(Door));
        read = doors != NULL;
    }
    for (uint32_t i = 0; read && i < many; i++) {
        doors[i] = held->doors[i];
        read = read_door(held->runtime, &doors[i], shape->slots, type);
    }
    if (!read || !keep_world(held->runtime, shape, world)) {
        free(doors);
        free(world);
        return false;
    }
    if (doors != NULL) {
        held->door_count = 0;
        for (uint32_t i = 0; i < many; i++) {
            if (takes_first(held->runtime, doors[i].entry, type)) {
                doors[held->door_count++] = doors[i];
            } else {
                free(doors[i].name);
            }
        }
        free(held->doors);
        held->doors = doors;
        held->door_room = many;
    }
    free(held->world);
    held->world = world;
    held->slots = shape->slots;
    held->shape = shape;
    held->type = type;
    return true;
}

bool kest_held_call(KestHeld *held, const char *entry, const KestValue *args,
                    uint32_t count, KestValue *answer) {
    return kest_held_call_into(held, entry, args, count, answer, 1);
}

bool kest_held_call_into(KestHeld *held, const char *entry,
                         const KestValue *args, uint32_t count,
                         KestValue *answer, uint32_t room) {
    if (held == NULL || entry == NULL || unhanded(held, entry, args, count)) {
        return false;
    }
    Door *known = door_known(held, entry);
    Door door = {0};
    if (known != NULL) {
        door = *known;
    } else if (!entry_named(held, entry, &door.entry) ||
               !read_door(held->runtime, &door, held->slots, held->type) ||
               !given(held->runtime, door.entry, &door.gives)) {
        return false;
    }
    // Those remembered took the world when they were.
    if (known == NULL && !takes_first(held->runtime, door.entry, held->type)) {
        char said[256];
        snprintf(said, sizeof said,
                 "`%s` does not take the world first, which is what is held",
                 entry);
        say_refused(held, "K0636", said);
        return false;
    }
    if (miscounted(held, entry, door.beyond, count)) {
        return false;
    }
    const KestLayout *gives =
        answer == NULL ? NULL : kest_frame_gives(held->runtime, door.entry);
    uint32_t slots = gives == NULL ? 0 : gives->slots;
    if (slots > room) {
        char said[256];
        snprintf(said, sizeof said,
                 "`%s` gives %u slots and there is room for %u", entry, slots,
                 room);
        say_refused(held, "K0636", said);
        return false;
    }
    if (known == NULL && !door_kept(held, entry, door)) {
        return false;
    }
    KestValue *frame = NULL;
    if (call_with(held, held->runtime, door.entry, true, args, count, &frame) !=
        CALLED) {
        return false;
    }
    if (slots > 0) {
        memcpy(answer, frame, slots * sizeof(KestValue));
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
    uint32_t slot = 0;
    for (uint16_t i = 0; i < held->shape->count;
         slot += slots_of_piece(&held->shape->pieces[i]), i++) {
        const char *name = held->shape->pieces[i].name;
        if (name == NULL || strcmp(name, piece) != 0 ||
            kest_slot_of(held->shape->pieces[i].kind) != KEST_S_WORD) {
            continue;
        }
        const KestRun *run = run_of(held->world[slot]);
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

// Every door this host has called, held to being there in a new machine, taking
// what it took beyond the world and giving what it gave.
static bool doors_fit(KestHeld *held, KestRuntime *fresh, int32_t restore,
                      const KestLayout *shape, char *said, size_t room) {
    for (uint32_t i = 0; i < held->door_count; i++) {
        const Door *door = &held->doors[i];
        int32_t entry = -1;
        bool there = kest_entry(fresh, door->name, &entry);
        uint64_t takes = 0;
        uint64_t gives = 0;
        bool asked =
            !there || (taken_past(fresh, entry, shape->slots, &takes) &&
                       given(fresh, entry, &gives));
        bool took = there &&
                    takes_first(fresh, entry, type_given(fresh, restore)) &&
                    slots_past(fresh, entry, shape->slots) == door->beyond &&
                    takes == door->takes;
        bool gave =
            there && (door->gives_world
                          ? gives_type(fresh, entry, type_given(fresh, restore))
                          : gives == door->gives);
        if (!asked || !took || !gave) {
            return refused(said, room,
                           !asked   ? "refused: there was no room to ask what "
                                      "`%s` takes"
                           : !there ? "refused: the new program has no `%s`"
                           : !took  ? "refused: `%s` takes something other "
                                      "than it took"
                                    : "refused: `%s` gives something other "
                                      "than it gave",
                           door->name);
        }
    }
    return true;
}

static bool reloaded(KestHeld *held, const char *path, char *said,
                     size_t room) {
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
                              held->work,
                              heard != NULL ? NULL : held->write,
                              held->own};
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
        KestOut passed;
        kest_out_begin(&passed, held->errors, held->write, held->own);
        while (fgets(line, sizeof(line), heard) != NULL) {
            kest_out_text(&passed, line);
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
        kest_out_end(&passed);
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

    // Before there is a world `save` would be asked for one of noughts, which
    // nobody began.
    if (held->world == NULL) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       "refused: there is no world yet to carry over%s", NULL);
    }

    // What goes from one to the other is the world and bytes, and each of the
    // two is held to taking and giving that and nothing else: what is read and
    // written below is read and written as that, whatever the program says.
    bool gives_bytes = is_bytes(type_given(held->runtime, save));
    bool given_world = kest_frame_takes(held->runtime, save) <= 1 &&
                       takes_first(held->runtime, save, held->type);
    bool given_bytes = kest_frame_takes(fresh, restore) == 1 &&
                       is_bytes(kest_frame_type(fresh, restore, 0));
    if (!gives_bytes || !given_world || !given_bytes) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return refused(said, room,
                       !gives_bytes   ? "refused: `save` did not answer bytes%s"
                       : !given_world ? "refused: `save` does not take the "
                                        "world and nothing else%s"
                                      : "refused: the new program's `restore` "
                                        "does not take bytes and nothing "
                                        "else%s",
                       NULL);
    }

    // Asked before anything is saved, because this is the refusal that costs
    // nothing to back out of.
    if (!doors_fit(held, fresh, restore, shape, said, room)) {
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return false;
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

    // A function of the host's that `save` or `restore` called may have called
    // a door this host had not called before.
    if (!doors_fit(held, fresh, restore, shape, said, room)) {
        free(world);
        kest_runtime_free(fresh);
        kest_build_free(candidate);
        return false;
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
    held->type = type_given(fresh, restore);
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

bool kest_held_reload(KestHeld *held, const char *path, char *said,
                      size_t room) {
    if (held == NULL) {
        return refused(said, room, "nothing is held%s", NULL);
    }
    if (held->busy > 0) {
        return refused(said, room,
                       "refused: this was asked from inside a call or a "
                       "reload of the same%s",
                       NULL);
    }
    held->busy++;
    held->reloading = true;
    bool went = reloaded(held, path, said, room);
    held->reloading = false;
    held->busy--;
    return went;
}
