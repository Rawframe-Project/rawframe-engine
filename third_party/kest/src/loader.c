#include "loader.h"

#include <limits.h>

#include "project.h"

#ifndef KEST_LIB_DIR
#define KEST_LIB_DIR "/usr/local/lib/kest/"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Reads the whole file into arena memory, terminated so the lexer can look one
// byte past the end without a bounds check on every character.
// A stream that cannot be measured is read until it ends. A pipe is one, which
// is what a shell hands over for `kest check <(...)`, and it used to come back
// as a file this could not read.
// Whether what was read was read. A directory opens and refuses to be read, and
// which of the two ways of reading a file notices that is a thing about the
// disk: one filesystem says a directory is nought bytes and the next says nine
// quintillion, so one goes down the stream and the other down the sized read.
// Both ask here, so there is one answer rather than one for each way in.
static bool read_failed(FILE *file) {
    return ferror(file) != 0;
}

static char *read_stream(KestArena *arena, FILE *file, size_t *length,
                         bool *starved) {
    size_t room = 4096;
    size_t used = 0;
    char *text = kest_arena_alloc(arena, room, 1);
    if (text == NULL) {
        *starved = true;
        return NULL;
    }
    while (true) {
        size_t read = fread(text + used, 1, room - used - 1, file);
        used += read;
        if (read == 0 || feof(file)) {
            break;
        }
        if (used + 1 < room) {
            continue;
        }
        // Twice a size past half of what a size can say is no size: where
        // sizes are 32 bits wide it wrapped to nothing past 2 GiB, and what
        // was read was copied into that. No room is what it is.
        if (room > SIZE_MAX / 2) {
            *starved = true;
            return NULL;
        }
        char *grown = kest_arena_alloc(arena, room * 2, 1);
        if (grown == NULL) {
            *starved = true;
            return NULL;
        }
        memcpy(grown, text, used);
        text = grown;
        room *= 2;
    }
    if (read_failed(file)) {
        return NULL;
    }
    text[used] = '\0';
    *length = used;
    return text;
}

static const char *tidied(KestArena *arena, const char *path);

// The slot a path is in, or the empty one it goes in. The first of two alike is
// the one that is found, since it was put there first.
static uint32_t path_slot(const KestPaths *paths, const char *path) {
    uint32_t hash = 2166136261u;
    for (const char *at = path; *at != '\0'; at++) {
        hash = (hash ^ (unsigned char)*at) * 16777619u;
    }
    uint32_t mask = paths->room * 2 - 1;
    uint32_t slot = hash & mask;
    uint32_t looked = 0;
    while (paths->slots[slot] != 0 &&
           strcmp(paths->paths[paths->slots[slot] - 1], path) != 0) {
        slot = (slot + 1) & mask;
        looked++;
    }
    kest_diags_looked(paths->diags, looked);
    return slot;
}

// Where a path is, or how many there are where it is not among them, which one
// there was no room to write out is not.
static uint32_t path_at(const KestPaths *paths, const char *path) {
    uint32_t held = paths->count == 0 || path == NULL
                        ? 0
                        : paths->slots[path_slot(paths, path)];
    return held == 0 ? paths->count : held - 1;
}

// Puts one more path at the end. False where there is no room for it.
static bool path_put(KestArena *arena, KestPaths *paths, const char *path) {
    if (paths->count == paths->room) {
        KestPaths grown = {.diags = paths->diags,
                           .count = paths->count,
                           .room = paths->room == 0 ? 8 : paths->room * 2};
        grown.paths = KEST_ARENA_ARRAY(arena, const char *, grown.room);
        grown.slots = KEST_ARENA_ARRAY(arena, uint32_t, grown.room * 2);
        if (grown.paths == NULL || grown.slots == NULL) {
            return false;
        }
        memset(grown.slots, 0, grown.room * 2 * sizeof *grown.slots);
        for (uint32_t i = 0; i < paths->count; i++) {
            grown.paths[i] = paths->paths[i];
            uint32_t slot = path_slot(&grown, grown.paths[i]);
            grown.slots[slot] =
                grown.slots[slot] == 0 ? i + 1 : grown.slots[slot];
        }
        *paths = grown;
    }
    uint32_t slot = path_slot(paths, path);
    paths->paths[paths->count++] = path;
    if (paths->slots[slot] == 0) {
        paths->slots[slot] = paths->count;
    }
    return true;
}

// The paths of the files a read was handed. A path is a path whichever way it
// was spelled, so both sides are tidied before they are compared, and these
// are once for the whole read.
static bool handed_paths(KestArena *arena, KestDiags *diags, KestUnits *units) {
    units->handed_paths.diags = diags;
    for (uint32_t i = units->handed_paths.count;
         units->handed != NULL && i < units->handed_count; i++) {
        const char *tidy = tidied(arena, units->handed[i].path);
        if (tidy == NULL || !path_put(arena, &units->handed_paths, tidy)) {
            return false;
        }
    }
    return true;
}

// One of those, or NULL.
static const KestFile *handed_file(const KestUnits *units, const char *path) {
    uint32_t at = path_at(&units->handed_paths, path);
    return at < units->handed_paths.count ? &units->handed[at] : NULL;
}

// NULL for a file that could not be read, and for one there was no room to
// read, which `starved` says: the two were one answer, and a file too big for
// what was left was refused as one that could not be read -- K0701 rather than
// that the room had run out.
static char *read_file(KestArena *arena, const KestUnits *units,
                       const char *path, size_t *length, bool *starved) {
    *starved = false;
    if (units != NULL && units->handed != NULL) {
        const KestFile *file = handed_file(units, path);
        if (file == NULL || file->text == NULL) {
            return NULL;
        }
        char *held = kest_arena_alloc(arena, file->length + 1, 1);
        if (held == NULL) {
            *starved = true;
            return NULL;
        }
        memcpy(held, file->text, file->length);
        held[file->length] = '\0';
        *length = file->length;
        return held;
    }
    for (uint32_t i = 0; units != NULL && i < units->over_count; i++) {
        const KestFile *over = &units->over[i];
        if (strcmp(over->path, path) != 0) {
            continue;
        }
        char *held = kest_arena_alloc(arena, over->length + 1, 1);
        if (held == NULL) {
            *starved = true;
            return NULL;
        }
        if (over->length > 0) {
            memcpy(held, over->text, over->length);
        }
        held[over->length] = '\0';
        *length = over->length;
        return held;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    // Not a mistake: a stream that cannot say how long it is is read to the end
    // instead of being refused for not knowing. `LONG_MAX` is the same answer
    // said the other way round -- a directory on one filesystem here measures
    // nought and on the next measures nine quintillion, and nothing has that
    // many bytes in it. Asking the arena for them is how the second was caught
    // before this: not by the read failing but by an allocation nobody could
    // ever have made, which is the right answer for the wrong reason and a
    // different reason on every disk.
    if (size < 0 || size == LONG_MAX) {
        char *text = read_stream(arena, file, length, starved);
        fclose(file);
        return text;
    }

    char *text = kest_arena_alloc(arena, (size_t)size + 1, 1);
    if (text == NULL) {
        *starved = true;
        fclose(file);
        return NULL;
    }
    size_t read = fread(text, 1, (size_t)size, file);
    // A read that failed is not a file this read. A directory opens and refuses
    // to be read, and reading nought bytes of it fails at nothing -- so one
    // more byte than there is said to be is asked for, whatever that number
    // was.
    //
    // Always, rather than only when a file measured nought. How many bytes
    // there are to read is what the filesystem says a directory is, and that is
    // nought on one and four thousand and ninety-six on the next: on the first
    // this asked and caught it, and on the second it read four thousand bytes
    // that were not there, failed, and was caught by `ferror` instead. The same
    // compiler said `this file declares nothing` about a directory on one disk
    // and `cannot read` on another, and the hole written to catch that caught
    // it on one disk only. Asking past the end is the same question on both: a
    // file gives end-of-file and a directory gives an error.
    fgetc(file);
    bool broke = read_failed(file);
    fclose(file);
    if (broke) {
        return NULL;
    }
    text[read] = '\0';
    *length = read;
    return text;
}

// What a byte in a path means. A separator is the one thing about a path that
// belongs to the platform rather than to the program, so a port changes this
// and nothing else in this file. This is that port: on Windows a
// path is separated by either byte and a name may hold neither, so both are
// read; everywhere else a backslash is a character a filename may have and
// reading it as a separator would cut a name in half. What is *written* is
// always `/`, which every platform this builds on accepts.
#if defined(_WIN32)
#define KEST_PATH_SEPARATOR(c) ((c) == '/' || (c) == '\\')
#else
#define KEST_PATH_SEPARATOR(c) ((c) == '/')
#endif

// Where the last separator in a path is, or NULL. Every reading of a path in
// this file goes through it.
static const char *last_separator(const char *path) {
    const char *found = NULL;
    for (const char *at = path; *at != '\0'; at++) {
        if (KEST_PATH_SEPARATOR(*at)) {
            found = at;
        }
    }
    return found;
}

// The directory a path is in, with its separator, or an empty string.
static const char *directory_of(KestArena *arena, const char *path) {
    const char *slash = last_separator(path);
    if (slash == NULL) {
        return "";
    }
    const char *kept =
        kest_arena_strndup(arena, path, (size_t)(slash - path) + 1);
    // No room for the directory is the same answer as there being none: what
    // is written round it is a path, and a path built onto nothing is a path
    // that will not be read.
    return kept == NULL ? "" : kept;
}

// `game.world` under `root` is `root/game/world.kest`. Imports resolve from
// one place rather than from whoever wrote them, so a module path names one
// file however it is reached.
static const char *path_of_import(KestArena *arena, const char *directory,
                                  const char *dotted, size_t length) {
    size_t room = strlen(directory) + length + 6;
    char *path = kest_arena_alloc(arena, room, 1);
    if (path == NULL) {
        return NULL;
    }
    size_t used = kest_put(path, room, 0, "%s", directory);
    for (size_t i = 0; i < length; i++) {
        path[used++] = dotted[i] == '.' ? '/' : dotted[i];
    }
    kest_put(path, room, used, ".kest");
    return path;
}

// Where the package directories start, worked out from what the file calls
// itself: `module a.b.c` in `x/y/a/b/c.kest` means the root is `x/y/`. A file
// that names no module has only its own directory to go on.
static const char *root_of(KestArena *arena, const char *path,
                           const char *dotted, size_t length) {
    if (dotted == NULL) {
        return directory_of(arena, path);
    }

    size_t room = length + 6;
    char *suffix = kest_arena_alloc(arena, room, 1);
    if (suffix == NULL) {
        return directory_of(arena, path);
    }
    for (size_t i = 0; i < length; i++) {
        suffix[i] = dotted[i] == '.' ? '/' : dotted[i];
    }
    kest_put(suffix, room, length, ".kest");

    size_t path_length = strlen(path);
    size_t suffix_length = strlen(suffix);
    if (path_length < suffix_length ||
        strcmp(path + path_length - suffix_length, suffix) != 0) {
        return directory_of(arena, path);
    }
    const char *kept =
        kest_arena_strndup(arena, path, path_length - suffix_length);
    return kept == NULL ? directory_of(arena, path) : kept;
}

static const char *last_segment(KestArena *arena, const char *dotted,
                                size_t length) {
    size_t start = 0;
    for (size_t i = 0; i < length; i++) {
        if (dotted[i] == '.') {
            start = i + 1;
        }
    }
    const char *kept =
        kest_arena_strndup(arena, dotted + start, length - start);
    // An alias nobody could write is an alias nothing matches, which is what a
    // file that named no module already has.
    return kept == NULL ? "" : kept;
}

static KestUnitInfo *reserve(KestArena *arena, KestUnits *units) {
    if (units->count == units->capacity) {
        uint32_t grown = units->capacity == 0 ? 8 : units->capacity * 2;
        KestUnitInfo *moved = KEST_ARENA_ARRAY(arena, KestUnitInfo, grown);
        if (moved == NULL) {
            return NULL;
        }
        if (units->count > 0) {
            memcpy(moved, units->items, sizeof(KestUnitInfo) * units->count);
        }
        units->items = moved;
        units->capacity = grown;
    }
    return &units->items[units->count++];
}

// The same file spelled two ways is the same file. A command line names
// `lib/std/random.kest` and an import of it resolves to `./lib/std/random.kest`
// from the library root, and reading both would declare everything in it
// twice -- which is what happened, and what it said was that the file disagreed
// with itself.
//
// Only the spellings that arise from putting paths together: a leading `./`, a
// doubled slash, and a step into a directory and back out of it. Two paths
// that reach one file by different routes through the file system are two
// files as far as this is concerned, which is the same answer a compiler that
// reads what it is given has to give.
static const char *tidied(KestArena *arena, const char *path) {
    size_t length = strlen(path);
    char *out = kest_arena_alloc(arena, length + 1, 1);
    if (out == NULL) {
        return path;
    }
    size_t used = 0;
    for (size_t i = 0; i < length;) {
        if (KEST_PATH_SEPARATOR(path[i]) && used > 0 && out[used - 1] == '/') {
            i++;
            continue;
        }
        if (path[i] == '.' && KEST_PATH_SEPARATOR(path[i + 1]) &&
            (used == 0 || out[used - 1] == '/')) {
            i += 2;
            continue;
        }
        // `a/b/../c` is `a/c`, and `../c` at the front is left as it is
        // because there is nothing above it to take away.
        if (path[i] == '.' && path[i + 1] == '.' &&
            KEST_PATH_SEPARATOR(path[i + 2]) && used > 1) {
            size_t back = used - 1;
            while (back > 0 && out[back - 1] != '/') {
                back--;
            }
            bool upwards =
                used - back == 3 && out[back] == '.' && out[back + 1] == '.';
            if (!upwards) {
                used = back;
                i += 3;
                continue;
            }
        }
        // A separator is written the one way, so that two spellings of one
        // path are one name here however the platform let them be typed.
        out[used++] = KEST_PATH_SEPARATOR(path[i]) ? '/' : path[i];
        i++;
    }
    out[used] = '\0';
    return out;
}

static bool already_loaded(const KestUnits *units, const char *path) {
    return path_at(&units->loaded, path) < units->loaded.count;
}

// What the loader still holds when a build is done. `files` is the list of what
// was read and the shape kept for each of them; `lines` is where every line of
// every file begins, four bytes a line, held so that a message can say `12:7`
// without counting newlines from the top; `paths` and `names` are the text it
// kept that is not the files themselves -- where each came from, what each
// calls itself, and what each imports. The source text is not counted here,
// because
// `read` already says it file by file.
void kest_units_hold(const KestUnits *units, uint32_t *files, uint32_t *lines,
                     uint32_t *paths, uint32_t *names) {
    *files = (uint32_t)(units->capacity * sizeof(KestUnitInfo) +
                        units->count * sizeof(KestSource));
    *lines = 0;
    *paths = 0;
    *names = 0;
    for (uint32_t i = 0; i < units->count; i++) {
        const KestUnitInfo *one = &units->items[i];
        *lines += (uint32_t)(one->source->line_count * sizeof(uint32_t));
        *paths += (uint32_t)(strlen(one->source->path) + 1);
        if (one->alias != NULL) {
            *names += (uint32_t)(strlen(one->alias) + 1);
        }
        *names += (uint32_t)(one->import_count *
                             (sizeof(const char *) + sizeof(bool)));
        for (uint32_t k = 0; k < one->import_count; k++) {
            if (one->imports[k] != NULL) {
                *names += (uint32_t)(strlen(one->imports[k]) + 1);
            }
        }
    }
}

// `std` is reserved: a module named that always comes from the library, so a
// program cannot shadow one and a reader always knows which is which.
static bool is_library(const char *dotted, size_t length) {
    return length >= 4 && memcmp(dotted, "std.", 4) == 0;
}

// The roots a project says its modules are under, and where the manifest that
// said so is. A file's own root -- worked out from what it calls itself and
// where it is -- is the first place an import is looked for, and these are the
// rest.
typedef struct {
    const char *sources[KEST_MOST_SOURCES];
    uint32_t count;
    // And where its tests are, which name what its sources declare.
    const char *tests;
    const char *where;
    // A manifest that is there and could not be read as a project, and what
    // was wrong with it. Nothing above it is looked at: the project a file is
    // in is the nearest manifest, and a broken one is not a missing one.
    const char *broken;
    const char *why;
} Roots;

// The project above a file, if there is one: `kest.project` in the directory
// the file is in, or in one above it. Every file of a project has to resolve
// an import the same way, so which roots there are is a fact about where the
// program is rather than about who asked for it -- and a host embedding one
// file of a project then resolves what the command line resolves. Bounded,
// because a walk up a path is a walk with a machine at the end of it.
static void roots_above(KestArena *arena, KestUnits *units, const char *path,
                        Roots *roots) {
    roots->count = 0;
    roots->tests = NULL;
    roots->where = NULL;
    roots->broken = NULL;
    roots->why = NULL;
    if (path == NULL) {
        return;
    }
    const char *at = directory_of(arena, path);
    if (at == NULL) {
        return;
    }
    for (uint32_t up = 0; up < 32; up++) {
        const char *why = NULL;
        KestProject *project = NULL;
        if (units != NULL && units->handed != NULL) {
            // Only the manifests the read was handed, and never one that
            // happens to be on a disk where the program is run.
            const char *manifest = kest_project_path(arena, at);
            const KestFile *file =
                manifest == NULL ? NULL
                                 : handed_file(units, tidied(arena, manifest));
            project = file == NULL || file->text == NULL
                          ? NULL
                          : kest_project_from(arena, at, file->text, &why);
        } else {
            project = kest_project_read(arena, at, &why);
        }
        if (project != NULL) {
            // Kept, as what it said, for whoever carries what a program was
            // read from: the text the project was read from, rather than the
            // file read off the disk a second time.
            if (units != NULL) {
                units->manifest_path = project->path;
                units->manifest_text = project->text;
            }
            for (uint32_t i = 0; i < project->source_count; i++) {
                roots->sources[roots->count++] = project->sources[i];
            }
            roots->tests = project->tests;
            roots->where = at[0] == '\0' ? "./" : at;
            return;
        }
        if (why != NULL) {
            const char *manifest = kest_project_path(arena, at);
            roots->broken = manifest == NULL ? at : manifest;
            roots->why = why;
            return;
        }
        // The directory above this one, which is this one with its last piece
        // taken off. `src/` becomes the empty path, which is where the command
        // was run; the empty path has nothing above it without going somewhere
        // nobody named, so that is the top.
        if (at[0] == '\0') {
            return;
        }
        size_t length = strlen(at);
        while (length > 0 && at[length - 1] == '/') {
            length--;
        }
        while (length > 0 && at[length - 1] != '/') {
            length--;
        }
        const char *up_one =
            length == 0 ? "" : kest_arena_strndup(arena, at, length);
        if (up_one == NULL || strcmp(up_one, at) == 0) {
            return;
        }
        at = up_one;
    }
}

// A root a manifest names, put under the directory the manifest is in: a
// `source` line is written from where somebody stands to read it, which is
// beside the project and not beside whoever ran the command.
static const char *beneath(KestArena *arena, const char *where,
                           const char *source) {
    if (where == NULL) {
        return source;
    }
    size_t room = strlen(where) + strlen(source) + 3;
    char *joined = kest_arena_alloc(arena, room, 1);
    if (joined == NULL) {
        return source;
    }
    size_t used = kest_put(joined, room, 0, "%s%s", where, source);
    if (used > 0 && joined[used - 1] != '/') {
        kest_put(joined, room, used, "/");
    }
    return joined;
}

bool kest_project_above(KestArena *arena, const char *path, const char **where,
                        const char **roots, uint32_t *count) {
    *where = NULL;
    *count = 0;
    Roots found;
    roots_above(arena, NULL, path, &found);
    if (found.where == NULL) {
        return false;
    }
    for (uint32_t i = 0; i <= found.count; i++) {
        const char *one = i < found.count ? found.sources[i] : found.tests;
        if (one == NULL || one[0] == '\0') {
            continue;
        }
        // Put under the project, or not at all: a root left as it was written
        // is a root under wherever this was run, and the files under it are
        // somebody else's.
        const char *under = beneath(arena, found.where, one);
        if (under == one) {
            *count = 0;
            return false;
        }
        roots[(*count)++] = under;
    }
    *where = found.where;
    return true;
}

// Whether a file is there to be read, which is what says an import resolved
// under this root and not another.
static bool a_file_is_at(KestArena *arena, const KestUnits *units,
                         const char *path) {
    if (units != NULL && units->handed != NULL) {
        return handed_file(units, tidied(arena, path)) != NULL;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    fclose(file);
    return true;
}

// The one place a file that could not be read is refused, whether a command
// named it or an import asked for it. What a reader is pointed at is the
// import when there is one and nothing when the path came from a command line,
// which has nowhere in a file to point.
static void refuse_to_read(KestDiags *diags, const char *path, KestSpan blame,
                           const KestSource *blamed_in) {
    KestSpan nowhere = {0, 0};
    kest_diags_in(diags, blamed_in);
    kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0701",
                   blamed_in == NULL ? nowhere : blame, "cannot read `%s`",
                   path);
}

// What one read of a tree of files is read with, the same for every file of it.
typedef struct {
    KestArena *arena;
    KestDiags *diags;
    // Where an import resolves from, which the first file settles.
    const char *root;
    const char *library;
    const Roots *roots;
    KestUnits *units;
    bool follow;
} Loading;

// Reads one file and adds it to the units, whose imports are then `*added`'s to
// follow, or adds none where there is nothing more to do about it. `first`
// where it is the file that settles the root.
static bool read_one(Loading *loading, const char *given, KestSpan blame,
                     const KestSource *blamed_in, bool from_library, bool first,
                     bool *added) {
    KestArena *arena = loading->arena;
    KestDiags *diags = loading->diags;
    const Roots *roots = loading->roots;
    KestUnits *units = loading->units;
    units->loaded.diags = diags;
    *added = false;

    // One spelling per file, whether it was named on a command line or worked
    // out from an import.
    const char *path = tidied(arena, given);
    // A file that imports itself. Its own names are already its own, so the
    // line asks for nothing and reads as though it did: two files importing
    // each other is a program, and one importing itself is a mistake nobody
    // means to write.
    if (blamed_in != NULL && strcmp(blamed_in->path, path) == 0) {
        kest_diags_in(diags, blamed_in);
        kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0704", blame,
                       "this file imports itself");
        kest_diags_suggest(diags, "its own names are its own already, written "
                                  "without a module in front of them");
        return true;
    }
    if (already_loaded(units, path)) {
        return true;
    }

    size_t length = 0;
    bool starved = false;
    char *text = read_file(arena, units, path, &length, &starved);
    if (starved) {
        kest_diags_starve(diags);
        return false;
    }
    if (text == NULL) {
        // A missing import is reported where it was written, unless this is
        // the file the command named, which has nowhere to point at.
        refuse_to_read(diags, path, blame, blamed_in);
        // Which directory that path came from, for the reader who is looking
        // at the import and not at the loader. A program handed over as a
        // stream is the case this is really for: it is nowhere, so an import
        // of its own resolves under `/dev` and there is nothing there.
        if (blamed_in != NULL) {
            const char *slash = last_separator(path);
            if (from_library) {
                kest_diags_suggest(diags,
                                   "a `std` import resolves from the library, "
                                   "which is `%.*s`",
                                   slash == NULL ? 1 : (int)(slash - path),
                                   slash == NULL ? "." : path);
            } else if (roots != NULL && roots->count > 0) {
                // A project says where its modules are, so what a reader
                // needs is the list that was looked under rather than the one
                // path that happened to be tried first.
                // Written whole, into the arena: in 512 bytes of its own, a
                // project with long source paths was told a list that
                // stopped inside one of them.
                size_t needed = 1;
                for (uint32_t r = 0; r < roots->count; r++) {
                    needed += strlen(roots->sources[r]) + 4;
                }
                char *under = kest_arena_alloc(arena, needed, 1);
                if (under == NULL) {
                    kest_diags_starve(diags);
                    return false;
                }
                size_t written = 0;
                for (uint32_t r = 0; r < roots->count; r++) {
                    if (r > 0) {
                        memcpy(under + written, ", ", 2);
                        written += 2;
                    }
                    size_t one = strlen(roots->sources[r]);
                    under[written++] = '`';
                    memcpy(under + written, roots->sources[r], one);
                    written += one;
                    under[written++] = '`';
                }
                under[written] = '\0';
                kest_diags_suggest(diags,
                                   "an import resolves from where the file "
                                   "that wrote it is, which is `%.*s`, and "
                                   "then from what this project says its "
                                   "sources are: %s",
                                   slash == NULL ? 1 : (int)(slash - path),
                                   slash == NULL ? "." : path, under);
            } else if (slash == NULL) {
                kest_diags_suggest(diags,
                                   "an import resolves from where the file "
                                   "that wrote it is, which is here");
            } else {
                kest_diags_suggest(diags,
                                   "an import resolves from where the file "
                                   "that wrote it is, which is `%.*s`",
                                   (int)(slash - path), path);
            }
        }
        return blamed_in != NULL;
    }

    // Its path and its source first, so that a file that is counted has both:
    // `check --json` lists what was read after a refusal too.
    const char *owned = kest_arena_strndup(arena, path, strlen(path));
    KestSource *source = KEST_ARENA_NEW(arena, KestSource);
    KestUnitInfo *info =
        owned == NULL || source == NULL ||
                !kest_source_init(source, arena, owned, text, length)
            ? NULL
            : reserve(arena, units);
    if (info == NULL) {
        // Nowhere to write the file down, which is this build having no room
        // left rather than anything about the file. Said here because what the
        // stage above reads is a count of files and a count of errors, and no
        // files with nothing wrong is a program with nothing in it: a build
        // given a ceiling under what reading it costs came back nought and
        // said nothing at all.
        kest_diags_starve(diags);
        return false;
    }
    memset(info, 0, sizeof(*info));
    info->alias = "";
    info->module = "";
    info->source = source;
    if (!path_put(arena, &units->loaded, owned)) {
        kest_diags_starve(diags);
        return false;
    }

    kest_diags_in(diags, info->source);
    // The tree goes where the trees go, and what it costs is charged here
    // rather than when they are given back: a ceiling refuses against what a
    // build asked for, and a build that asked while reading its fourth file
    // has to be refused at the fourth file.
    KestArena *into = units->trees == NULL ? arena : units->trees;
    size_t was = units->trees == NULL ? 0 : kest_arena_used(units->trees);
    size_t was_held = units->trees == NULL ? 0 : kest_arena_held(units->trees);
    // Nought is what an arena with no ceiling answers, and capping at what is
    // already there is a ceiling of nothing left. Only a build that has one
    // hands it on.
    size_t left = units->trees == NULL ? 0 : kest_arena_ceiling_left(arena);
    if (left != 0) {
        kest_arena_cap(units->trees, was + left);
    }
    bool read = kest_parse(into, info->source, diags, &info->unit);
    if (units->trees != NULL) {
        // What reading the file asked for, and how much of that it has already
        // given back: the tokens go in an arena of their own inside the trees'
        // one, so the charge covers both and the return covers the tokens.
        // Without the second line a file that has been read holds the tokens
        // it gave back, until the trees go and they are given back twice.
        size_t asked = kest_arena_used(units->trees) - was;
        size_t holds = kest_arena_held(units->trees) - was_held;
        kest_arena_charge(arena, asked);
        kest_arena_returned(arena, asked - holds);
    }
    if (!read) {
        // A tree that could not be made is the host having nothing left, which
        // is the one thing `kest_parse` answers no for. It used to be the
        // build's own arena that ran out and the stage above that said so;
        // the trees have an arena of their own now, and nothing above it is
        // watching one.
        //
        // And the refusal comes back with it, because the ceiling that stopped
        // this one is written on the arena above and the refusal happened
        // below it.
        kest_arena_also_refused(arena, units->trees);
        kest_diags_starve(diags);
        return false;
    }

    // The array may move as more files are read, so nothing below holds the
    // pointer across a load.
    uint32_t self = units->count - 1;

    // What the file calls itself comes first, because the root that its
    // imports resolve from is worked out from it.
    const KestDecl *module = NULL;
    for (uint32_t i = 0; i < units->items[self].unit.count; i++) {
        if (units->items[self].unit.items[i]->kind == KEST_DECL_MODULE) {
            module = units->items[self].unit.items[i];
            units->items[self].alias = last_segment(
                arena, kest_span_text(units->items[self].source, module->name),
                module->name.length);
            const char *whole = kest_arena_strndup(
                arena, kest_span_text(units->items[self].source, module->name),
                module->name.length);
            units->items[self].module = whole == NULL ? "" : whole;
            units->items[self].from_library = is_library(
                kest_span_text(units->items[self].source, module->name),
                module->name.length);
        }
    }
    // A file that names no module puts its names under nothing, which is what
    // a program written to be run once wants and is no use to anybody
    // importing it: its names would land in the importing file's own, and
    // where a name came from is written at every use of it in this language.
    if (blamed_in != NULL && units->items[self].alias[0] == '\0') {
        kest_diags_in(diags, blamed_in);
        kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0702", blame,
                       "`%s` names no module, so its names have nowhere to "
                       "live",
                       path);
        // The name this import asked for is the name it should have: an
        // import is a path, so the two are the same thing written twice.
        kest_diags_suggest(diags,
                           "a file that is imported says what it is called: "
                           "`module %.*s`",
                           (int)blame.length, kest_span_text(blamed_in, blame));
        return true;
    }

    // A file is imported by its path and says under what name its own names
    // live. Two spellings of one file is a file nothing can import: the names
    // land where nobody wrote them, and the only message was `unknown name`
    // at every use of one, in the file that did nothing wrong.
    if (blamed_in != NULL && module != NULL) {
        const char *called =
            kest_span_text(units->items[self].source, module->name);
        const char *asked = kest_span_text(blamed_in, blame);
        if (module->name.length != blame.length ||
            memcmp(called, asked, blame.length) != 0) {
            kest_diags_in(diags, blamed_in);
            kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0703", blame,
                           "`%s` calls itself `%.*s`", path,
                           (int)module->name.length, called);
            kest_diags_suggest(diags,
                               "an import is a path, so a file read by this "
                               "one says `module %.*s`",
                               (int)blame.length, asked);
            // The line somebody has to change is in the other file, and the
            // reader of this message is looking at their own.
            kest_diags_note(diags, units->items[self].source, module->name,
                            "this is the name it says");
            return true;
        }
    }

    if (first) {
        loading->root =
            root_of(arena, path,
                    module == NULL ? NULL
                                   : kest_span_text(units->items[self].source,
                                                    module->name),
                    module == NULL ? 0 : module->name.length);
    }
    *added = true;
    return true;
}

// One file that has been read, and how many of its lines have been followed.
typedef struct {
    uint32_t self;
    uint32_t next;
} Following;

// The next file that one asks for, or NULL in `*path` where it asks for no
// more. `*refused` where an import of it says two things, which ends it.
static bool next_import(Loading *loading, Following *of, const char **path,
                        const KestDecl **asks, bool *from_library,
                        bool *refused) {
    KestArena *arena = loading->arena;
    KestDiags *diags = loading->diags;
    const Roots *roots = loading->roots;
    const KestUnits *units = loading->units;
    uint32_t self = of->self;
    *path = NULL;
    *refused = false;
    while (loading->follow && of->next < units->items[self].unit.count) {
        const KestDecl *decl = units->items[self].unit.items[of->next++];
        const char *name =
            kest_span_text(units->items[self].source, decl->name);

        if (decl->kind != KEST_DECL_IMPORT) {
            continue;
        }

        bool library_import = is_library(name, decl->name.length);
        const char *from = library_import ? loading->library : loading->root;
        const char *next = path_of_import(arena, from, name, decl->name.length);
        if (next == NULL) {
            kest_diags_starve(diags);
            return false;
        }
        // And where a project says its modules are, which is the whole answer
        // when there is one: every file of a project has to resolve an import
        // the same way, and a file's own directory is one of the sources or
        // the project is written wrongly. A module found under two of them is
        // two modules of one name -- which is the thing a vendored copy is
        // most likely to be -- so it is refused rather than taken from
        // whichever was looked in first.
        if (!library_import && roots != NULL && roots->count > 0) {
            const char *found = NULL;
            const char *twice = NULL;
            for (uint32_t r = 0; r < roots->count; r++) {
                const char *under = path_of_import(
                    arena, beneath(arena, roots->where, roots->sources[r]),
                    name, decl->name.length);
                if (under == NULL || !a_file_is_at(arena, units, under)) {
                    continue;
                }
                if (found == NULL) {
                    found = under;
                } else if (twice == NULL) {
                    twice = under;
                }
            }
            if (twice != NULL) {
                kest_diags_in(diags, units->items[self].source);
                kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0707", decl->name,
                               "`%.*s` is under two of this project's sources",
                               (int)decl->name.length, name);
                kest_diags_suggest(diags,
                                   "`%s` and `%s` are two modules of one "
                                   "name, and which one this is cannot be "
                                   "worked out from the line",
                                   found, twice);
                *refused = true;
                return true;
            }
            // Nothing under any of them is nothing, and what is refused is
            // the path the file's own root would have given: it is the one a
            // reader recognises, and the suggestion beside it says what was
            // looked under.
            if (found != NULL) {
                next = found;
            }
        }
        *path = next;
        *asks = decl;
        *from_library = library_import;
        return true;
    }
    return true;
}

// Writes down what one file imports.
static bool keep_imports(KestArena *arena, KestDiags *diags,
                         KestUnitInfo *loaded) {
    uint32_t imports = 0;
    for (uint32_t i = 0; i < loaded->unit.count; i++) {
        if (loaded->unit.items[i]->kind == KEST_DECL_IMPORT) {
            imports++;
        }
    }
    loaded->imports = KEST_ARENA_ARRAY(arena, const char *, imports + 1);
    loaded->import_paths = KEST_ARENA_ARRAY(arena, const char *, imports + 1);
    loaded->import_reached = KEST_ARENA_ARRAY(arena, bool, imports + 1);
    // Said here, because the stage above reads a false as a file that was not
    // read: `fmt` told its reader so about a file it had read whole, and
    // `parse` printed no tree and came back nought.
    if (loaded->imports == NULL || loaded->import_paths == NULL ||
        loaded->import_reached == NULL) {
        kest_diags_starve(diags);
        return false;
    }
    for (uint32_t i = 0; i < loaded->unit.count; i++) {
        const KestDecl *decl = loaded->unit.items[i];
        if (decl->kind == KEST_DECL_IMPORT) {
            const char *written = kest_span_text(loaded->source, decl->name);
            const char *whole =
                kest_arena_strndup(arena, written, decl->name.length);
            loaded->import_paths[loaded->import_count] =
                whole == NULL ? "" : whole;
            loaded->imports[loaded->import_count++] =
                last_segment(arena, written, decl->name.length);
        }
    }
    return true;
}

// Reads a file and everything it imports, each after the file that asks for it
// first and before what that asks for next. The files whose imports are being
// followed are a list and not a call for each: how long a row of files that
// import one another is, is the program's to choose, and the stack of the
// thread that builds it is not.
static bool load_one(Loading *loading, const char *given, bool first) {
    KestArena *arena = loading->arena;
    KestUnits *units = loading->units;
    KestSpan nowhere = {0, 0};
    Following *inside = NULL;
    uint32_t room = 0;
    uint32_t depth = 0;
    const char *path = given;
    const KestDecl *asks = NULL;
    const KestSource *asked_in = NULL;
    bool from_library = false;
    while (true) {
        bool added = false;
        if (path != NULL &&
            !read_one(loading, path, asks == NULL ? nowhere : asks->name,
                      asked_in, from_library, first && asks == NULL, &added)) {
            return false;
        }
        if (added && depth == room) {
            uint32_t grown = room == 0 ? 8 : room * 2;
            Following *moved = KEST_ARENA_ARRAY(arena, Following, grown);
            if (moved == NULL) {
                kest_diags_starve(loading->diags);
                return false;
            }
            if (depth > 0) {
                memcpy(moved, inside, depth * sizeof *moved);
            }
            inside = moved;
            room = grown;
        }
        if (added) {
            inside[depth++] = (Following){units->count - 1, 0};
        }
        if (depth == 0) {
            return true;
        }
        uint32_t self = inside[depth - 1].self;
        bool refused = false;
        if (!next_import(loading, &inside[depth - 1], &path, &asks,
                         &from_library, &refused)) {
            return false;
        }
        asked_in = units->items[self].source;
        if (path == NULL) {
            depth--;
            if (!refused &&
                !keep_imports(arena, loading->diags, &units->items[self])) {
                return false;
            }
        }
    }
}

bool kest_load_many(KestArena *arena, KestDiags *diags, const char *library,
                    char **paths, int count, KestUnits *units) {
    // A library named without a separator at its end is the same directory as
    // one named with it, and every import is that and a module's path run
    // together. `KEST_LIB` has always been read that way; a host handing the
    // same words to `kest_build` was looked for in `libstd`.
    size_t named = library == NULL ? 0 : strlen(library);
    if (named > 0 && !KEST_PATH_SEPARATOR(library[named - 1])) {
        char *ended = kest_arena_alloc(arena, named + 2, 1);
        if (ended != NULL) {
            memcpy(ended, library, named);
            ended[named] = '/';
            ended[named + 1] = '\0';
            library = ended;
        }
    }
    units->library = library;
    if (count <= 0) {
        return false;
    }
    units->trees = kest_arena_new();
    if (units->trees == NULL) {
        // Said, because nothing after this asks: a build that read nothing
        // has nothing wrong with it, and a run of it answered nought having
        // run nothing at all.
        kest_diags_starve(diags);
        return false;
    }
    kest_arena_watched_by(units->trees, arena);
    if (!handed_paths(arena, diags, units)) {
        kest_diags_starve(diags);
        return false;
    }
    // Where the program stands and what project it is in, each of which copes
    // with no room by answering as though there were nothing there: a
    // directory with no room for its name is the one the command ran in, and a
    // manifest with no room to read it is no manifest. A project's sources
    // were then never looked under, and an import from one said it could not
    // be read. So a refusal anywhere in the two is said as what it is.
    bool refused_before = kest_arena_refused_anywhere(arena);
    const char *root = directory_of(arena, paths[0]);
    Roots roots;
    roots_above(arena, units, paths[0], &roots);
    if (!refused_before && kest_arena_refused_anywhere(arena)) {
        kest_diags_starve(diags);
        return false;
    }
    KestSpan nowhere = {0, 0};
    // Said rather than read past. A manifest with a line this does not know
    // was taken for no manifest, so its sources were never looked under and
    // an import from one said it could not be read; one naming an edition
    // this does not know had its program read in the first.
    if (roots.why != NULL) {
        kest_diags_in(diags, NULL);
        kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0709", nowhere,
                       "`%s` cannot be read as a project: %s", roots.broken,
                       roots.why);
        kest_diags_suggest(diags, "`kest doctor` says what it read of it");
        return false;
    }
    Loading loading = {arena, diags, root, library, &roots, units, true};
    for (int i = 0; i < count; i++) {
        // The first file settles the root; the rest are read against it.
        if (!load_one(&loading, paths[i], i == 0)) {
            return false;
        }
    }
    return true;
}

// The first `length` bytes of `head` and then `tail`, in memory of the
// machine's that the caller frees: as long as the two are, because a path cut
// at a buffer's end names somewhere else. Only for the probes below, which are
// gone before anything is answered, so what a build cost is what it kept.
static char *joined(const char *head, size_t length, const char *tail) {
    size_t more = strlen(tail);
    char *path = kest_malloc(length + more + 1);
    if (path != NULL) {
        memcpy(path, head, length);
        memcpy(path + length, tail, more + 1);
    }
    return path;
}

// Whether the standard library is here, asked by looking for a file that is
// always in it. A path that is merely plausible is worse than no path. No room
// to ask is its own answer: read as "not here", it sent the lookup on to the
// next place, and a lookup that ran out of memory named a library somewhere
// else.
typedef enum {
    LIBRARY_HERE,
    LIBRARY_NOT_HERE,
    LIBRARY_NO_ROOM,
} LibraryAt;

static LibraryAt library_is_at(const char *directory) {
    char *probe = joined(directory, strlen(directory), "std/io.kest");
    if (probe == NULL) {
        return LIBRARY_NO_ROOM;
    }
    FILE *file = fopen(probe, "rb");
    free(probe);
    if (file == NULL) {
        return LIBRARY_NOT_HERE;
    }
    fclose(file);
    return LIBRARY_HERE;
}

bool kest_library_has(KestArena *arena, const char *library, const char *name,
                      size_t length) {
    // A module is one file, so a name with a separator in it is not one: the
    // library is flat and `..` is the only way a name could reach out of it.
    if (library == NULL || length == 0 || length > 64) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        bool plain = (name[i] >= 'a' && name[i] <= 'z') ||
                     (name[i] >= 'A' && name[i] <= 'Z') ||
                     (name[i] >= '0' && name[i] <= '9') || name[i] == '_';
        if (!plain) {
            return false;
        }
    }
    // The same path an import of it would resolve to: the library root holds
    // `std`, which holds the modules. Sized to the library's path, because a
    // path the file system opens is one an import reads, and a fixed buffer
    // said a library over a thousand bytes deep had no modules in it. Out of
    // the arena, so a refusal is one the report says.
    size_t room = strlen(library) + sizeof("std/.kest") + length;
    char *probe = kest_arena_alloc(arena, room, 1);
    if (probe == NULL) {
        return false;
    }
    snprintf(probe, room, "%sstd/%.*s.kest", library, (int)length, name);
    FILE *file = fopen(probe, "rb");
    if (file == NULL) {
        return false;
    }
    fclose(file);
    return true;
}

// Where the program actually is, when what it was called by holds no
// separator at all. A shell that found `kest` on `PATH` hands over the bare
// name, and probing beside a bare name probes beside whatever directory
// somebody happened to be standing in -- which is how an unpacked archive
// with its `bin` on the path could not find the library sitting next to it,
// while the same binary named with a path could. The walk is the one the
// shell already did, in libc and nothing else.
#if defined(_WIN32)
#define KEST_PATH_LIST_SEPARATOR ';'
#else
#define KEST_PATH_LIST_SEPARATOR ':'
#endif
static char *found_on_path(const char *program, bool *starved) {
    // A host that hands over no program at all -- `kest_build` with no
    // library named does, through `build.c` -- is asking about the directory
    // it is standing in and not about any binary. Walking `PATH` for the
    // empty name would open each directory on it, which `fopen` on a
    // directory is happy to do on glibc, and answer with the first one.
    if (program == NULL || program[0] == '\0') {
        return NULL;
    }
    const char *path = getenv("PATH");
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }
    for (const char *at = path; *at != '\0';) {
        const char *end = at;
        while (*end != '\0' && *end != KEST_PATH_LIST_SEPARATOR) {
            end++;
        }
        // An empty entry means the directory somebody is standing in, which
        // is what a bare name already probed, so it is skipped rather than
        // read as the root.
        if (end != at) {
            size_t length = (size_t)(end - at);
            char *directory = joined(
                at, length, KEST_PATH_SEPARATOR(at[length - 1]) ? "" : "/");
            char *into = directory == NULL
                             ? NULL
                             : joined(directory, strlen(directory), program);
            free(directory);
            // No room to ask about one directory is no answer about any of
            // them, rather than a reason to try the next.
            if (into == NULL) {
                *starved = true;
                return NULL;
            }
            FILE *file = fopen(into, "rb");
            if (file != NULL) {
                fclose(file);
                return into;
            }
            free(into);
        }
        at = *end == '\0' ? end : end + 1;
    }
    return NULL;
}

char *kest_library_found(const char *program) {
    const char *given = getenv("KEST_LIB");
    if (given != NULL && given[0] != '\0') {
        size_t length = strlen(given);
        return joined(given, length, given[length - 1] == '/' ? "" : "/");
    }
    bool starved = false;
    char *found = last_separator(program) == NULL
                      ? found_on_path(program, &starved)
                      : NULL;
    if (starved) {
        return NULL;
    }
    if (found != NULL) {
        program = found;
    }
    const char *slash = last_separator(program);
    size_t length = slash == NULL ? 0 : (size_t)(slash - program) + 1;
    // Beside the program, which is where it is in a source tree, and then
    // where it is once installed, which is beside the program's own directory
    // rather than inside it. And where it was put when the language was
    // installed, which is what a host that is not the command line has to fall
    // back on.
    const char *const beside[] = {"lib/", "../lib/kest/"};
    for (size_t i = 0; i < 2; i++) {
        char *probe = joined(program, length, beside[i]);
        LibraryAt at = probe == NULL ? LIBRARY_NO_ROOM : library_is_at(probe);
        if (at == LIBRARY_HERE) {
            free(found);
            return probe;
        }
        free(probe);
        if (at == LIBRARY_NO_ROOM) {
            free(found);
            return NULL;
        }
    }
    free(found);
    return joined(KEST_LIB_DIR, strlen(KEST_LIB_DIR), "");
}

const char *kest_library_path(KestArena *arena, const char *program) {
    if (arena == NULL) {
        return NULL;
    }
    char *found = kest_library_found(program);
    if (found == NULL) {
        return NULL;
    }
    const char *kept = kest_arena_strndup(arena, found, strlen(found));
    free(found);
    return kept;
}

bool kest_read_source(KestArena *arena, KestDiags *diags, const char *path,
                      KestSource *into) {
    const char *tidy = tidied(arena, path);
    size_t length = 0;
    bool starved = false;
    char *text = read_file(arena, NULL, tidy, &length, &starved);
    if (starved) {
        kest_diags_starve(diags);
        return false;
    }
    if (text == NULL) {
        KestSpan nowhere = {0, 0};
        refuse_to_read(diags, tidy, nowhere, NULL);
        return false;
    }
    const char *owned = kest_arena_strndup(arena, tidy, strlen(tidy));
    if (owned == NULL || !kest_source_init(into, arena, owned, text, length)) {
        kest_diags_starve(diags);
        return false;
    }
    return true;
}

bool kest_read_unit(KestArena *arena, KestDiags *diags, const char *path,
                    KestUnits *units) {
    Loading loading = {arena, diags, "", "", NULL, units, false};
    return load_one(&loading, path, false);
}
