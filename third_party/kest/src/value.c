#include "value.h"

#include "real.h"

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int kest_write_whole(char *buffer, uint64_t bits, bool is_signed) {
    static const char PAIRS[] = "00010203040506070809"
                                "10111213141516171819"
                                "20212223242526272829"
                                "30313233343536373839"
                                "40414243444546474849"
                                "50515253545556575859"
                                "60616263646566676869"
                                "70717273747576777879"
                                "80818283848586878889"
                                "90919293949596979899";
    bool negative = is_signed && (int64_t)bits < 0;
    // The magnitude of the least `i64` is one more than the greatest, and it
    // is what nought minus it is in unsigned arithmetic.
    uint64_t left = negative ? (uint64_t)0 - bits : bits;
    char digits[KEST_WHOLE_ROOM];
    int at = KEST_WHOLE_ROOM;
    while (left >= 100) {
        unsigned pair = (unsigned)(left % 100) * 2;
        left /= 100;
        digits[--at] = PAIRS[pair + 1];
        digits[--at] = PAIRS[pair];
    }
    if (left >= 10) {
        digits[--at] = PAIRS[left * 2 + 1];
        digits[--at] = PAIRS[left * 2];
    } else {
        digits[--at] = (char)('0' + left);
    }
    if (negative) {
        digits[--at] = '-';
    }
    int written = KEST_WHOLE_ROOM - at;
    memcpy(buffer, digits + at, (size_t)written);
    buffer[written] = '\0';
    return written;
}

// What an array starts at. Everything an arena hands out and never takes back
// is kept, including every size an array grew through, so a floor too low costs
// the sizes under it and a floor too high costs the room over it. The module's
// own lists are few and long and one number in bytes does for them; the arrays
// a chunk holds are three shapes of thing and each has its own, measured.
#define FLOOR_BYTES 64

// What a body holds, measured over the library and the examples: the middle
// body is ninety-two bytes of code in thirty instructions with three
// constants, and nine in ten are under two hundred and thirty bytes in
// eighty-five instructions with nine constants. A floor at the middle, so half
// of them never double and the rest double once.
#define FLOOR_CODE 128
#define FLOOR_ORIGINS 32
#define FLOOR_CONSTANTS 4

static void *grow_from(KestArena *arena, void *items, uint32_t count,
                       uint32_t *capacity, size_t size, uint32_t floor) {
    uint32_t grown = kest_more(*capacity, floor == 0 ? 1 : floor, UINT32_MAX);
    void *moved = grown == 0
                      ? NULL
                      : kest_arena_alloc(arena, kest_room(size, grown, 0), 16);
    if (moved == NULL) {
        return NULL;
    }
    // The array starts out NULL, and memcpy is not allowed a null source
    // even for nothing.
    if (count > 0) {
        memcpy(moved, items, size * count);
    }
    *capacity = grown;
    return moved;
}

static void *grow(KestArena *arena, void *items, uint32_t count,
                  uint32_t *capacity, size_t size) {
    return grow_from(arena, items, count, capacity, size,
                     (uint32_t)(FLOOR_BYTES / size));
}

void kest_module_init(KestModule *module, KestArena *arena) {
    module->arena = arena;
    module->out_of_room = false;
    module->carrying_off = false;
    module->functions = NULL;
    module->count = 0;
    module->capacity = 0;
    module->places = NULL;
    module->place_capacity = 0;
    module->externs = NULL;
    module->extern_count = 0;
    module->extern_capacity = 0;
    module->layouts = NULL;
    module->alias = "";
    module->layout_types = NULL;
    module->layout_count = 0;
    module->layout_capacity = 0;
    module->layout_places = NULL;
    module->layout_place_capacity = 0;
    module->layout_index_off = false;
}

static uint32_t name_hash(const char *name) {
    uint32_t hash = 2166136261u;
    for (const unsigned char *at = (const unsigned char *)name; *at; at++) {
        hash = (hash ^ *at) * 16777619u;
    }
    return hash;
}

// The slot of the table a name is in, or the empty one it would go in.
static uint32_t place_of(const KestModule *module, const char *name) {
    uint32_t mask = module->place_capacity - 1;
    uint32_t at = name_hash(name) & mask;
    while (module->places[at] != 0 &&
           strcmp(module->functions[module->places[at] - 1]->name, name) != 0) {
        at = (at + 1) & mask;
    }
    return at;
}

// The table made again at twice the size, with every function in it.
static bool places_grown(KestModule *module) {
    uint32_t wanted =
        module->place_capacity == 0 ? 64 : module->place_capacity * 2;
    uint32_t *places = KEST_ARENA_ARRAY(module->arena, uint32_t, wanted);
    if (places == NULL) {
        return false;
    }
    memset(places, 0, sizeof(uint32_t) * wanted);
    module->places = places;
    module->place_capacity = wanted;
    for (uint32_t i = 0; i < module->count; i++) {
        module->places[place_of(module, module->functions[i]->name)] = i + 1;
    }
    return true;
}

KestChunk *kest_module_add(KestModule *module, const char *name) {
    // One name, one function. What a function is compiled under carries what
    // tells it from the others of its name -- what it takes, or what a copy was
    // given -- so two of them here is this project having built one of those
    // names wrongly, and the second would quietly be the one that runs.
    if (module->place_capacity > 0 &&
        module->places[place_of(module, name)] != 0) {
        return NULL;
    }
    if ((module->count + 1) * 2 > module->place_capacity &&
        !places_grown(module)) {
        module->out_of_room = true;
        return NULL;
    }

    // And nowhere to put one is not two of a name. Both answer nothing here,
    // and the caller said the same thing about both: `two functions are
    // compiled under this name, which the checker allowed`, which is this
    // compiler calling itself wrong about a machine that had simply run out.
    // Three rungs of a ladder said it before anybody read one.
    if (module->count == module->capacity) {
        void *moved = grow(module->arena, module->functions, module->count,
                           &module->capacity, sizeof(KestChunk *));
        if (moved == NULL) {
            module->out_of_room = true;
            return NULL;
        }
        module->functions = moved;
    }

    KestChunk *chunk = KEST_ARENA_NEW(module->arena, KestChunk);
    if (chunk == NULL) {
        module->out_of_room = true;
        return NULL;
    }
    chunk->name = name;
    // And the same name as somebody wrote it, once. A name with nothing after
    // it is its own written form, so most functions share the one string.
    const char *hash = strchr(name, '#');
    chunk->wrote = hash == NULL ? name
                                : kest_arena_strndup(module->arena, name,
                                                     (size_t)(hash - name));
    if (chunk->wrote == NULL) {
        module->out_of_room = true;
        return NULL;
    }
    module->functions[module->count++] = chunk;
    module->places[place_of(module, name)] = module->count;
    return chunk;
}

static uint32_t name_found(const KestByName *names, uint32_t count,
                           const char *name, uint32_t *first);

// The function that is compiled under exactly this name, or -1. Once the
// program is whole it is looked for among the sorted names and not in the
// table: how long the table takes follows what the functions are called.
static int32_t function_called(const KestModule *module, const char *name) {
    if (module->indexed) {
        uint32_t first = 0;
        return name_found(module->functions_named, module->count, name,
                          &first) == 0
                   ? -1
                   : (int32_t)module->functions_named[first].which;
    }
    return module->place_capacity == 0
               ? -1
               : (int32_t)module->places[place_of(module, name)] - 1;
}

int32_t kest_module_find(const KestModule *module, const char *name) {
    int32_t exact = function_called(module, name);
    if (exact >= 0) {
        return exact;
    }

    // A host calls by name and should not have to know that a function is
    // compiled under what it takes as well. That works while the name means
    // one function, and when it means several the host has to say which.
    int32_t only = -1;
    return kest_module_copies(module, name, &only, 1) == 1 ? only : -1;
}

// Which function a host means by a name. What a file writes is registered
// under the module it wrote it in, and a host writes what the file writes, so
// a bare name is looked for under the module of the file that was named as
// well. -1 when there is no such function.
int32_t kest_module_entry(const KestModule *module, const char *name) {
    int32_t found = kest_module_find(module, name);
    if (found >= 0) {
        return found;
    }
    char stack[256];
    bool starved = false;
    char *qualified =
        kest_module_qualify(module, name, stack, sizeof stack, &starved);
    if (qualified == NULL) {
        return -1;
    }
    found = kest_module_find(module, qualified);
    kest_module_unqualify(qualified, stack);
    return found;
}

char *kest_module_qualify(const KestModule *module, const char *name,
                          char *stack, size_t room, bool *starved) {
    *starved = false;
    const char *alias = module->alias;
    size_t prefix = alias == NULL ? 0 : strlen(alias);
    if (prefix == 0) {
        return NULL;
    }
    size_t length = strlen(name);
    size_t needed = prefix + 1 + length + 1;
    // Not the module's arena: machines on two threads ask a build's module
    // at once, and a bump pointer is one thing two of them write.
    char *into = needed <= room ? stack : malloc(needed);
    if (into == NULL) {
        *starved = true;
        return NULL;
    }
    memcpy(into, alias, prefix);
    into[prefix] = '.';
    memcpy(into + prefix + 1, name, length + 1);
    return into;
}

void kest_module_unqualify(char *qualified, const char *stack) {
    if (qualified != stack) {
        free(qualified);
    }
}

// What making a copy per set of types costs a module, by the rule that a chunk
// says where its declaration is written: two chunks written the same and
// declared in one place are one generic compiled twice. `bodies` comes back as
// how many were copied at all and the answer as how many chunks those became,
// so the difference between them is what the rule cost over compiling each body
// once, and `bytes` is what that difference is in code.
// What a module still holds when a build is done, by what asked for it. Four
// numbers because a total is a number with nothing to divide it by: the code
// itself and the room it sits in, where every instruction came from, the values
// worked out where they stood, and the layouts a host is told about. Everything
// a build holds that is not one of these is the program's rather than the
// module's -- its source, its types, the names it registered.
void kest_module_holds(const KestModule *module, uint32_t *code,
                       uint32_t *origins, uint32_t *constants,
                       uint32_t *layouts, uint32_t *chunks) {
    *code = 0;
    *origins = 0;
    *constants = 0;
    // The chunks themselves and the list they are found in, which is what a
    // module is when the four arrays below are taken out of it.
    *chunks = (uint32_t)(module->capacity * sizeof(KestChunk *) +
                         module->count * sizeof(KestChunk) +
                         module->extern_capacity * sizeof(KestExtern));
    *layouts = (uint32_t)(module->layout_capacity * sizeof(KestLaid));
    for (uint32_t i = 0; i < module->layout_count; i++) {
        *layouts += (uint32_t)(module->layouts[i].count * sizeof(KestPiece));
    }
    for (uint32_t i = 0; i < module->count; i++) {
        const KestChunk *chunk = module->functions[i];
        *code += chunk->code_capacity;
        *origins += (uint32_t)(chunk->origin_capacity * sizeof(uint32_t));
        *constants += (uint32_t)(chunk->constant_capacity * sizeof(KestValue));
    }
}

uint32_t kest_module_copied(const KestModule *module, uint32_t *bodies,
                            uint32_t *bytes) {
    uint32_t made = 0;
    *bodies = 0;
    *bytes = 0;
    // The first compiled from each body, by where it was declared, with how
    // many were in all.
    uint32_t mask = 15;
    while (mask / 2 < module->count) {
        mask = mask * 2 + 1;
    }
    uint32_t *first = KEST_ARENA_ARRAY(module->arena, uint32_t, mask + 1);
    uint32_t *many = KEST_ARENA_ARRAY(module->arena, uint32_t, mask + 1);
    if (first == NULL || many == NULL) {
        return 0;
    }
    memset(first, 0, (mask + 1) * sizeof *first);
    memset(many, 0, (mask + 1) * sizeof *many);
    for (uint32_t i = 0; i < module->count; i++) {
        const KestChunk *one = module->functions[i];
        if (one->of_known) {
            continue;
        }
        uint32_t slot = (one->declared.offset * 2654435761u >> 7) & mask;
        while (first[slot] != 0) {
            const KestChunk *other = module->functions[first[slot] - 1];
            if (one->source == other->source &&
                one->declared.offset == other->declared.offset &&
                strcmp(one->wrote, other->wrote) == 0) {
                break;
            }
            slot = (slot + 1) & mask;
        }
        if (first[slot] == 0) {
            first[slot] = i + 1;
        } else {
            *bytes += one->code_count;
        }
        many[slot]++;
    }
    for (uint32_t slot = 0; slot <= mask; slot++) {
        if (many[slot] > 1) {
            made += many[slot];
            (*bodies)++;
        }
    }
    return made;
}

// Whether `one` comes after `name`, before it or is it, as a number above
// nought, below it or nought.
static int name_order(const KestByName *one, const char *name,
                      uint32_t length) {
    uint32_t both = one->length < length ? one->length : length;
    int order = memcmp(one->name, name, both);
    if (order != 0) {
        return order;
    }
    return one->length < length ? -1 : one->length > length;
}

// Sorted by halves, each name of one length with the next: what is equal stays
// in the order it came in. Not `qsort`, whose order of equals and whose worst
// case are the platform's.
static bool names_sorted(KestByName *names, KestByName *beside, uint32_t count,
                         KestDiags *diags) {
    for (uint32_t half = 1; half < count; half *= 2) {
        if (!kest_diags_looked(diags, count)) {
            return false;
        }
        for (uint32_t from = 0; from < count; from += 2 * half) {
            uint32_t middle = count - from < half ? count : from + half;
            uint32_t end = count - from < 2 * half ? count : from + 2 * half;
            uint32_t left = from;
            uint32_t right = middle;
            for (uint32_t at = from; at < end; at++) {
                bool first =
                    right == end || (left < middle &&
                                     name_order(&names[left], names[right].name,
                                                names[right].length) <= 0);
                beside[at] = names[first ? left++ : right++];
            }
        }
        memcpy(names, beside, sizeof *names * count);
    }
    return true;
}

// The first of these after `name`, or with `or_it` the first that is not
// before it.
static uint32_t name_bound(const KestByName *names, uint32_t count,
                           const char *name, uint32_t length, bool or_it) {
    uint32_t low = 0;
    while (low < count) {
        uint32_t middle = low + (count - low) / 2;
        int order = name_order(&names[middle], name, length);
        if (order < 0 || (order == 0 && !or_it)) {
            low = middle + 1;
        } else {
            count = middle;
        }
    }
    return low;
}

// How many of these there are of a name, and where the first is.
static uint32_t name_found(const KestByName *names, uint32_t count,
                           const char *name, uint32_t *first) {
    size_t length = strlen(name);
    if (length > UINT32_MAX) {
        *first = 0;
        return 0;
    }
    *first = name_bound(names, count, name, (uint32_t)length, true);
    return name_bound(names, count, name, (uint32_t)length, false) - *first;
}

bool kest_module_index(KestModule *module, KestArena *arena, KestDiags *diags) {
    uint32_t copies = 0;
    for (uint32_t i = 0; i < module->count; i++) {
        copies += !module->functions[i]->of_known &&
                  strchr(module->functions[i]->name, '#') != NULL;
    }
    uint32_t types = module->layout_count * 2;
    uint32_t most = types > module->count ? types : module->count;
    KestArena *scratch = kest_arena_new_under(arena);
    if (scratch == NULL) {
        return false;
    }
    KestByName *beside = KEST_ARENA_ARRAY(scratch, KestByName, most + 1);
    module->types_named =
        KEST_ARENA_ARRAY(module->arena, KestByName, types + 1);
    module->functions_named =
        KEST_ARENA_ARRAY(module->arena, KestByName, module->count + 1);
    module->copies_named =
        KEST_ARENA_ARRAY(module->arena, KestByName, copies + 1);
    bool made = beside != NULL && module->types_named != NULL &&
                module->functions_named != NULL && module->copies_named != NULL;
    uint32_t at = 0;
    for (uint32_t i = 0; made && i < module->layout_count; i++) {
        const KestType *type = module->layout_types[i];
        const char *written = kest_type_written(type);
        if (written == NULL) {
            continue;
        }
        module->types_named[at++] =
            (KestByName){written, (uint32_t)strlen(written), i};
        if (written != type->name) {
            module->types_named[at++] =
                (KestByName){type->name, (uint32_t)strlen(type->name), i};
        }
    }
    module->types_named_count = at;
    at = 0;
    for (uint32_t i = 0; made && i < module->count; i++) {
        const KestChunk *chunk = module->functions[i];
        module->functions_named[i] =
            (KestByName){chunk->name, (uint32_t)strlen(chunk->name), i};
        const char *past = chunk->of_known ? NULL : strchr(chunk->name, '#');
        if (past != NULL) {
            module->copies_named[at++] =
                (KestByName){chunk->name, (uint32_t)(past - chunk->name), i};
        }
    }
    module->copies_named_count = at;
    made =
        made &&
        names_sorted(module->types_named, beside, module->types_named_count,
                     diags) &&
        names_sorted(module->functions_named, beside, module->count, diags) &&
        names_sorted(module->copies_named, beside, module->copies_named_count,
                     diags);
    module->indexed = made;
    kest_arena_free(scratch);
    return made;
}

uint32_t kest_module_copies(const KestModule *module, const char *name,
                            int32_t *found, uint32_t room) {
    size_t length = strlen(name);
    uint32_t count = 0;
    // A name with a `#` in it may be followed by another.
    if (module->indexed && strchr(name, '#') == NULL) {
        uint32_t first = 0;
        count = name_found(module->copies_named, module->copies_named_count,
                           name, &first);
        for (uint32_t i = 0; i < count && i < room; i++) {
            found[i] = (int32_t)module->copies_named[first + i].which;
        }
        return count;
    }
    for (uint32_t i = 0; i < module->count; i++) {
        const char *candidate = module->functions[i]->name;
        if (module->functions[i]->of_known ||
            strncmp(candidate, name, length) != 0 || candidate[length] != '#') {
            continue;
        }
        if (count < room) {
            found[count] = (int32_t)i;
        }
        count++;
    }
    return count;
}

int32_t kest_module_nth(const KestModule *module, const char *name,
                        uint32_t at) {
    int32_t exact = function_called(module, name);
    if (exact >= 0) {
        return at == 0 ? exact : -1;
    }
    if (module->indexed && strchr(name, '#') == NULL) {
        uint32_t first = 0;
        uint32_t count = name_found(module->copies_named,
                                    module->copies_named_count, name, &first);
        return at < count ? (int32_t)module->copies_named[first + at].which
                          : -1;
    }
    // Counted rather than gathered: nothing has to be held to find the one at
    // a place.
    size_t length = strlen(name);
    uint32_t seen = 0;
    for (uint32_t i = 0; i < module->count; i++) {
        const char *candidate = module->functions[i]->name;
        if (module->functions[i]->of_known ||
            strncmp(candidate, name, length) != 0 || candidate[length] != '#') {
            continue;
        }
        if (seen == at) {
            return (int32_t)i;
        }
        seen++;
    }
    return -1;
}

// Whether anything in here is a thing whose value the pieces cannot weigh: a
// handle is a handle of something, a tag is a tag of an enum, and a set of bits
// is a set of named ones. Worked out where the layout is made, because the
// alternative is looking at every piece of every argument of every call.
static bool by_the_type(const KestType *type) {
    if (type == NULL) {
        return false;
    }
    switch (type->tag) {
    case KEST_T_ENUM:
    case KEST_T_FLAGS:
    case KEST_T_TEXT:
    case KEST_T_ARRAY:
    case KEST_T_STORE:
        return true;
    case KEST_T_OPTIONAL:
    case KEST_T_FIXED:
        return by_the_type(type->element);
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (by_the_type(type->members[i].type)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

// Whether anything in here is a tagged union, which is what makes the piece
// list not enough to move a value by.
static bool holds_a_tag(const KestType *type) {
    if (type == NULL) {
        return false;
    }
    if (type->tag == KEST_T_ENUM) {
        return true;
    }
    if (type->tag == KEST_T_OPTIONAL) {
        return holds_a_tag(type->element);
    }
    if (type->tag == KEST_T_FIXED) {
        return holds_a_tag(type->element);
    }
    if (type->tag == KEST_T_STRUCT) {
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (holds_a_tag(type->members[i].type)) {
                return true;
            }
        }
    }
    return false;
}

// A field's name under the one it is a field of, which is what a host asking
// about a shape reads a piece by. Made where the piece is, because the walk
// below is the only place that knows both halves.
static const char *under(KestArena *arena, const char *path, const char *name,
                         bool an_index) {
    if (path == NULL) {
        return an_index ? NULL : name;
    }
    size_t room = strlen(path) + strlen(name) + 2;
    char *joined = KEST_ARENA_ARRAY(arena, char, room);
    if (joined == NULL) {
        return path;
    }
    snprintf(joined, room, an_index ? "%s%s" : "%s.%s", path, name);
    return joined;
}

// One piece per slot, in the order the slots are, each with where it is in
// memory and what the program calls it. A nested struct contributes its own
// pieces at its own offset and under its own name.
static uint16_t describe(KestArena *arena, KestPiece *pieces, uint16_t at,
                         const KestType *type, uint16_t base,
                         const char *path) {
    if (type == NULL) {
        pieces[at].offset = base;
        pieces[at].kind = KEST_L_WORD;
        pieces[at].name = path;
        return at + 1;
    }
    if (type->tag == KEST_T_STRUCT) {
        // One with nothing in it is one slot all the same, and the piece that
        // says so has to be written: a walk that filled none of them left a
        // host reading whatever the block had been zeroed to, which is the
        // first kind there is.
        if (type->member_count == 0) {
            pieces[at].offset = base;
            pieces[at].kind = KEST_L_NOTHING;
            pieces[at].name = path;
            return at + 1;
        }
        for (uint32_t i = 0; i < type->member_count; i++) {
            at = describe(arena, pieces, at, type->members[i].type,
                          (uint16_t)(base + type->members[i].byte_offset),
                          under(arena, path, type->members[i].name, false));
        }
        return at;
    }
    // That many of the same thing, one after another, which is what a C array
    // inside a struct is.
    if (type->tag == KEST_T_FIXED) {
        for (uint32_t i = 0; i < type->count; i++) {
            char which[16];
            snprintf(which, sizeof(which), "[%u]", i);
            at = describe(arena, pieces, at, type->element,
                          (uint16_t)(base + i * type->element->byte_size),
                          under(arena, path, which, true));
        }
        return at;
    }
    if (type->tag == KEST_T_OPTIONAL) {
        at = describe(arena, pieces, at, type->element, base, path);
        pieces[at].offset = (uint16_t)(base + type->element->byte_size);
        // The byte that says whether it is there is not the field: a host
        // reading names off these is reading what a program wrote, and nobody
        // wrote this one.
        pieces[at].name = NULL;
        // The byte says it is the one that says whether the value is there,
        // rather than saying it is a byte. What is worth saying is what a host
        // cannot work out: a number, this byte and a number is a shape a
        // program can write two ways, and a layout said the same of both.
        pieces[at].kind = KEST_L_HELD;
        return at + 1;
    }
    // The tag, and then one slot per thing the widest case carries. What each
    // of those is depends on the tag, so they are placeholders and the moving
    // is done by type; the pieces are here so the count is the truth.
    //
    // Where they sit is the widest case's, which is the case that decided how
    // big this is. They used to say the tag's own offset -- three pieces of one
    // enum all at nought -- and a host reading that would lay its own payload
    // over the tag.
    if (type->tag == KEST_T_ENUM) {
        // The tag says it is a tag, rather than saying the four bytes it is
        // laid out as. What it is worth saying is what a host cannot work out:
        // a layout of a shape with an enum in it is a run of pieces, and the
        // tag of the field is a whole number among whole numbers unless it
        // says so.
        pieces[at].offset = base;
        pieces[at].kind = KEST_L_TAG;
        pieces[at].name = path;
        at++;

        const KestVariantType *widest = NULL;
        for (uint32_t c = 0; c < type->case_count; c++) {
            if (widest == NULL ||
                type->cases[c].payload_count > widest->payload_count) {
                widest = &type->cases[c];
            }
        }
        for (uint16_t s = 1; s < type->slots; s++) {
            uint32_t which = (uint32_t)s - 1;
            uint16_t where = widest != NULL && which < widest->payload_count
                                 ? widest->byte_offsets[which]
                                 : 4;
            pieces[at].offset = (uint16_t)(base + where);
            pieces[at].kind = KEST_L_PAYLOAD;
            // What a case carries is named by the case rather than by the
            // shape: `kest_case_of` is the door to those.
            pieces[at].name = NULL;
            at++;
        }
        return at;
    }
    pieces[at].offset = base;
    pieces[at].kind = kest_scalar_of(type);
    pieces[at].name = path;
    return at + 1;
}

const char *kest_module_nearest(const KestModule *module, const char *name) {
    size_t length = strlen(name);
    // The same rule the rest of the language suggests by: at one or two
    // characters everything is one edit from everything.
    if (length < 3) {
        return NULL;
    }
    uint32_t limit = length == 3 ? 1 : (uint32_t)length / 3;
    const KestType *best = NULL;
    uint32_t nearest = limit + 1;
    for (uint32_t i = 0; i < module->layout_count; i++) {
        const KestType *type = module->layout_types[i];
        const char *written = kest_type_written(type);
        if (written == NULL) {
            continue;
        }
        uint32_t distance =
            kest_word_distance(name, length, written, strlen(written), limit);
        if (distance < nearest) {
            nearest = distance;
            best = type;
        }
    }
    return best == NULL ? NULL
                        : kest_module_askable(module, kest_type_written(best));
}

const char *kest_module_askable(const KestModule *module, const char *name) {
    const KestLaid *found[8];
    uint32_t count = kest_module_layout_of(module, name, found, 8);
    if (count <= 1) {
        return count == 0 ? NULL : name;
    }
    // Two of a name are told apart by the module in front of one, so that is
    // the only one of them a host can ask for and get.
    for (uint32_t i = 0; i < count && i < 8; i++) {
        const KestType *type = found[i]->type;
        if (type != NULL && type->name != NULL &&
            strchr(type->name, '.') != NULL) {
            return type->name;
        }
    }
    return NULL;
}

uint32_t kest_module_layout_of(const KestModule *module, const char *name,
                               const KestLaid **found, uint32_t room) {
    // The name a program writes for a type is the last piece of the one it is
    // registered under, and a host may write either.
    uint32_t first = 0;
    uint32_t count = name_found(module->types_named, module->types_named_count,
                                name, &first);
    for (uint32_t i = 0; i < count && i < room; i++) {
        found[i] = &module->layouts[module->types_named[first + i].which];
    }
    return count;
}

// What each case of every enum in a type carries, which the pieces of a layout
// cannot say: which type is in a payload slot depends on the tag, so the layout
// says `KEST_L_PAYLOAD` there and this says what is really in one. Laid out
// where the type is laid out, because a host asking afterwards has nowhere to
// put the answer -- and for every enum the type reaches by value rather than
// for the one that is the type, because a tag inside a shape is a tag a host
// meets.
static bool lay_out_cases(KestModule *module, const KestType *type) {
    if (type == NULL) {
        return true;
    }
    if (type->tag == KEST_T_STRUCT) {
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (!lay_out_cases(module, type->members[i].type)) {
                return false;
            }
        }
        return true;
    }
    if (type->tag == KEST_T_FIXED || type->tag == KEST_T_OPTIONAL) {
        return lay_out_cases(module, type->element);
    }
    if (type->tag != KEST_T_ENUM) {
        return true;
    }
    for (uint32_t c = 0; c < type->case_count; c++) {
        KestVariantType *variant = &type->cases[c];
        if (variant->payload_count == 0 || variant->carries != NULL) {
            continue;
        }
        uint16_t carried = 0;
        for (uint32_t p = 0; p < variant->payload_count; p++) {
            uint16_t wide = variant->payload[p]->slots;
            carried = (uint16_t)(carried + (wide == 0 ? 1 : wide));
        }
        KestPiece *carries =
            KEST_ARENA_ARRAY(module->arena, KestPiece, carried);
        if (carries == NULL) {
            return false;
        }
        uint16_t at = 0;
        for (uint32_t p = 0; p < variant->payload_count; p++) {
            at = describe(module->arena, carries, at, variant->payload[p],
                          variant->byte_offsets[p], NULL);
        }
        variant->carries = carries;
        variant->carry_count = at;
    }
    return true;
}

// Which enum the tag at a piece belongs to, found by walking the type the way
// its pieces were laid out: the same walk `describe` makes, counting instead of
// writing. A value that is an enum has its tag at piece nought and one inside a
// shape has it wherever the fields in front of it end.
// And the same walk for a set of named bits, which is the other kind whose
// meaning is its declaration order: a bit's value is one shifted by its place
// in the list, so a bit put in the middle doubles every bit after it. Both are
// walked by the one function, because a walk that knew about one and stepped
// over the other would count the pieces differently depending on what it was
// looking for.
static const KestType *named_at(const KestType *type, uint16_t want,
                                uint16_t *at, uint8_t looking);

static const KestType *enum_at(const KestType *type, uint16_t want,
                               uint16_t *at) {
    return named_at(type, want, at, (uint8_t)KEST_T_ENUM);
}

static const KestType *named_at(const KestType *type, uint16_t want,
                                uint16_t *at, uint8_t looking) {
    if (type == NULL) {
        *at = (uint16_t)(*at + 1);
        return NULL;
    }
    if (type->tag == KEST_T_STRUCT) {
        // One with nothing in it is one piece, as `describe` lays it out.
        if (type->member_count == 0) {
            *at = (uint16_t)(*at + 1);
            return NULL;
        }
        for (uint32_t i = 0; i < type->member_count; i++) {
            const KestType *found =
                named_at(type->members[i].type, want, at, looking);
            if (found != NULL) {
                return found;
            }
        }
        return NULL;
    }
    if (type->tag == KEST_T_FIXED) {
        for (uint32_t i = 0; i < type->count; i++) {
            const KestType *found = named_at(type->element, want, at, looking);
            if (found != NULL) {
                return found;
            }
        }
        return NULL;
    }
    if (type->tag == KEST_T_OPTIONAL) {
        const KestType *found = named_at(type->element, want, at, looking);
        if (found != NULL) {
            return found;
        }
        *at = (uint16_t)(*at + 1);
        return NULL;
    }
    if (type->tag == KEST_T_ENUM) {
        bool here = *at == want;
        *at = (uint16_t)(*at + (type->slots == 0 ? 1 : type->slots));
        return here && looking == (uint8_t)KEST_T_ENUM ? type : NULL;
    }
    if (type->tag == KEST_T_FLAGS) {
        bool here = *at == want;
        *at = (uint16_t)(*at + 1);
        return here && looking == (uint8_t)KEST_T_FLAGS ? type : NULL;
    }
    *at = (uint16_t)(*at + 1);
    return NULL;
}

// How many slots moving a value takes, which is what the type walk the steps
// below replaced answered as it went.
static uint16_t walked_slots(const KestType *type) {
    if (type == NULL) {
        return 1;
    }
    switch (type->tag) {
    case KEST_T_STRUCT: {
        uint16_t used = 0;
        for (uint32_t i = 0; i < type->member_count; i++) {
            used = (uint16_t)(used + walked_slots(type->members[i].type));
        }
        // One with nothing in it is one slot all the same, and what comes
        // after it in a shape is after that slot.
        return used == 0 ? 1 : used;
    }
    case KEST_T_FIXED:
        return (uint16_t)(type->count * walked_slots(type->element));
    case KEST_T_OPTIONAL:
        return (uint16_t)(walked_slots(type->element) + 1);
    case KEST_T_ENUM:
        return type->slots;
    default:
        return type->tag == KEST_T_TEXT ? 2 : 1;
    }
}

// How many steps and how many case ranges a value's walk is, cases and all.
static void walk_size(const KestType *type, uint64_t *steps, uint64_t *ranges) {
    if (type == NULL) {
        (*steps)++;
        return;
    }
    switch (type->tag) {
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            walk_size(type->members[i].type, steps, ranges);
        }
        return;
    case KEST_T_FIXED:
        for (uint32_t i = 0; i < type->count; i++) {
            walk_size(type->element, steps, ranges);
        }
        return;
    case KEST_T_OPTIONAL:
        walk_size(type->element, steps, ranges);
        (*steps)++;
        return;
    case KEST_T_ENUM:
        (*steps)++;
        *ranges += type->case_count;
        for (uint32_t c = 0; c < type->case_count; c++) {
            for (uint32_t p = 0; p < type->cases[c].payload_count; p++) {
                walk_size(type->cases[c].payload[p], steps, ranges);
            }
        }
        return;
    default:
        (*steps)++;
        return;
    }
}

// The steps of one value at `slot` and `byte`, written from `n` on, with a
// tag's cases left for the caller to write after them. Answers where the next
// step goes.
static uint32_t flatten(KestMoveStep *steps, uint32_t n, const KestType *type,
                        uint16_t slot, uint32_t byte) {
    if (type == NULL) {
        steps[n] =
            (KestMoveStep){.kind = KEST_L_WORD, .slot = slot, .byte = byte};
        return n + 1;
    }
    switch (type->tag) {
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            n = flatten(steps, n, type->members[i].type, slot,
                        byte + type->members[i].byte_offset);
            slot = (uint16_t)(slot + walked_slots(type->members[i].type));
        }
        return n;
    case KEST_T_FIXED:
        for (uint32_t i = 0; i < type->count; i++) {
            n = flatten(steps, n, type->element, slot,
                        byte + i * type->element->byte_size);
            slot = (uint16_t)(slot + walked_slots(type->element));
        }
        return n;
    case KEST_T_OPTIONAL:
        n = flatten(steps, n, type->element, slot, byte);
        steps[n] = (KestMoveStep){
            .kind = KEST_L_HELD,
            .slot = (uint16_t)(slot + walked_slots(type->element)),
            .byte = byte + type->element->byte_size};
        return n + 1;
    case KEST_T_ENUM:
        steps[n] = (KestMoveStep){.kind = KEST_MOVE_CASES,
                                  .slot = slot,
                                  .byte = byte,
                                  .slots = type->slots,
                                  .size = type->byte_size,
                                  .case_count = type->case_count,
                                  .type = type};
        return n + 1;
    default:
        steps[n] = (KestMoveStep){
            .kind = kest_scalar_of(type), .slot = slot, .byte = byte};
        return n + 1;
    }
}

// How far apart two of a kind lie in the bytes, and in the slots: what the
// merging below asks of two steps before it makes them one run.
static uint32_t bytes_apart(uint8_t kind) {
    switch (kind) {
    case KEST_L_I8:
    case KEST_L_U8:
    case KEST_L_BOOL:
    case KEST_L_HELD:
    case KEST_L_FLAGS8:
        return 1;
    case KEST_L_I16:
    case KEST_L_U16:
    case KEST_L_FLAGS16:
        return 2;
    case KEST_L_I32:
    case KEST_L_U32:
    case KEST_L_F32:
    case KEST_L_FLAGS32:
        return 4;
    case KEST_L_TEXT:
        return 16;
    default:
        return 8;
    }
}

// How many words of eight bytes a kind is moved as, a slot each, by a copy
// that does not look at what they hold: nought for a kind that is converted
// on the way. A piece of text is two.
static uint32_t words_of(uint8_t kind) {
    switch (kind) {
    case KEST_L_TEXT:
        return 2;
    case KEST_L_I64:
    case KEST_L_U64:
    case KEST_L_F64:
    case KEST_L_WORD:
    case KEST_L_FLAGS64:
    case KEST_L_FN:
    case KEST_L_REF:
        return 1;
    default:
        return 0;
    }
}

bool kest_word_or_i32(const KestLaid *layout) {
    return layout->lone == KEST_LONE(KEST_L_I32) ||
           kest_words_whole(layout) == 1;
}

bool kest_moves_whole(const KestLaid *layout) {
    return kest_word_or_i32(layout) || kest_words_whole(layout) == 2 ||
           (layout->words > 0 && !((const KestMoving *)layout->walk)->looks);
}

uint32_t kest_words_whole(const KestLaid *layout) {
    if (layout->lone == 0) {
        return 0;
    }
    switch (layout->lone - 1) {
    case KEST_L_I64:
    case KEST_L_U64:
    case KEST_L_F64:
    case KEST_L_WORD:
    case KEST_L_FN:
    case KEST_L_REF:
        return 1;
    case KEST_L_TEXT:
        return 2;
    default:
        return 0;
    }
}

// The steps from `first` up to `end` with every step that carries on the run
// before it -- the same kind, the next slot and the next bytes -- folded into
// that run. Every kind that is words copied as they are is one kind here, so
// a shape of a number, a piece of text, two reals and a reference laid end to
// end is one copy of six words rather than four steps of a walk, which was a
// sixth of a frame that moves a store of them. Answers where the steps end
// now.
static uint32_t merged(KestMoveStep *steps, uint32_t first, uint32_t end) {
    uint32_t kept = first;
    for (uint32_t i = first; i < end; i++) {
        KestMoveStep step = steps[i];
        uint32_t words = words_of(step.kind);
        if (words > 0) {
            step.kind = KEST_L_WORD;
        }
        step.many = (uint16_t)(words > 0 ? words : 1u);
        if (kept > first && step.kind != KEST_MOVE_CASES) {
            KestMoveStep *run = &steps[kept - 1];
            uint32_t apart = bytes_apart(step.kind);
            if (run->kind == step.kind && run->many + step.many <= UINT16_MAX &&
                step.byte == run->byte + run->many * apart &&
                step.slot == run->slot + run->many) {
                run->many = (uint16_t)(run->many + step.many);
                continue;
            }
        }
        steps[kept++] = step;
    }
    for (uint32_t i = first; i < kept; i++) {
        if (steps[i].many > 1) {
            steps[i].kind |= KEST_MOVE_RUN;
        }
    }
    return kept;
}

// The steps from `first` up to `end` with every tag after every scalar, in
// the order each was in. A step says its own slot and its own bytes, so the
// order moves nothing; what it buys is that the last step of a run is a tag
// wherever there is one, and a walk goes on into that tag's case rather than
// calling itself for it.
static void cases_last(KestMoveStep *steps, uint32_t first, uint32_t end) {
    uint32_t kept = first;
    for (uint32_t i = first; i < end; i++) {
        if (steps[i].kind == KEST_MOVE_CASES) {
            continue;
        }
        KestMoveStep step = steps[i];
        for (uint32_t j = i; j > kept; j--) {
            steps[j] = steps[j - 1];
        }
        steps[kept++] = step;
    }
}

// A value's walk. The value's own steps come first; then, for every tag
// among the steps so far in the order they were written, each of its cases as
// a run of steps of its own -- which may hold tags, whose cases are written
// when the walk reaches them. NULL for no memory.
// Whether a value of this type holds a piece whose bytes can spell what the
// type has no value for, beside a tag, which every read of one looks at: a
// truth is nought or one in a byte, a set is the bits it has names for in
// its width, and the byte that says whether an optional holds something is
// nought or one as a truth is.
static bool looked_at(const KestType *type) {
    if (type == NULL) {
        return false;
    }
    switch (type->tag) {
    case KEST_T_BOOL:
    case KEST_T_OPTIONAL:
        return true;
    case KEST_T_FLAGS:
        return type->case_count < type->width;
    case KEST_T_FIXED:
        return looked_at(type->element);
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (looked_at(type->members[i].type)) {
                return true;
            }
        }
        return false;
    case KEST_T_ENUM:
        for (uint32_t i = 0; i < type->case_count; i++) {
            for (uint32_t p = 0; p < type->cases[i].payload_count; p++) {
                if (looked_at(type->cases[i].payload[p])) {
                    return true;
                }
            }
        }
        return false;
    default:
        return false;
    }
}

static const KestMoving *walk_of(KestArena *arena, const KestType *type) {
    uint64_t total = 0;
    uint64_t ranges = 0;
    walk_size(type, &total, &ranges);
    // Held where the type was declared, so never past it here: what is written
    // below is what was counted, and this is where the room for it is made.
    if (total + ranges > KEST_MOST_SPREAD) {
        return NULL;
    }
    KestMoving *walk = KEST_ARENA_NEW(arena, KestMoving);
    KestMoveStep *steps = KEST_ARENA_ARRAY(arena, KestMoveStep, total);
    KestMoveRun *runs =
        KEST_ARENA_ARRAY(arena, KestMoveRun, ranges == 0 ? 1 : ranges);
    if (walk == NULL || steps == NULL || runs == NULL) {
        return NULL;
    }
    uint32_t n = merged(steps, 0, flatten(steps, 0, type, 0, 0));
    cases_last(steps, 0, n);
    walk->count = n;
    walk->looks = looked_at(type);
    uint32_t r = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (steps[i].kind != KEST_MOVE_CASES) {
            continue;
        }
        const KestType *chosen = steps[i].type;
        steps[i].cases = r;
        r += chosen->case_count;
        for (uint32_t c = 0; c < chosen->case_count; c++) {
            const KestVariantType *variant = &chosen->cases[c];
            uint32_t first = n;
            for (uint32_t p = 0; p < variant->payload_count; p++) {
                n = flatten(steps, n, variant->payload[p],
                            (uint16_t)(steps[i].slot + variant->offsets[p]),
                            steps[i].byte + variant->byte_offsets[p]);
            }
            n = merged(steps, first, n);
            cases_last(steps, first, n);
            runs[steps[i].cases + c] = (KestMoveRun){first, n - first};
        }
    }
    walk->steps = steps;
    walk->ranges = runs;
    return walk;
}

// Tiny lists finish faster with a linear scan and skip hashing or allocating
// a lookup table for short modules and functions.
#define LAYOUT_INDEX_AT 16

// The last step of MurmurHash3, as `kest_mix` is.
static uint32_t mix_u64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return (uint32_t)x;
}

static uint32_t layout_place_of(const KestModule *module,
                                const KestType *type) {
    uint32_t mask = module->layout_place_capacity - 1;
    uint32_t at = mix_u64((uint64_t)(uintptr_t)type) & mask;
    while (module->layout_places[at] != 0 &&
           module->layout_types[module->layout_places[at] - 1] != type) {
        at = (at + 1) & mask;
    }
    return at;
}

static bool layout_places_grown(KestModule *module) {
    if (module->layout_place_capacity > UINT32_MAX / 2) {
        module->layout_places = NULL;
        module->layout_place_capacity = 0;
        module->layout_index_off = true;
        return false;
    }
    uint32_t wanted = module->layout_place_capacity == 0
                          ? 64
                          : module->layout_place_capacity * 2;
    while (wanted / 2 < module->layout_count) {
        if (wanted > UINT32_MAX / 2) {
            module->layout_places = NULL;
            module->layout_place_capacity = 0;
            module->layout_index_off = true;
            return false;
        }
        wanted *= 2;
    }
    uint32_t *places = KEST_ARENA_ARRAY(module->arena, uint32_t, wanted);
    if (places == NULL) {
        module->layout_places = NULL;
        module->layout_place_capacity = 0;
        module->layout_index_off = true;
        return false;
    }
    memset(places, 0, sizeof(uint32_t) * wanted);
    module->layout_places = places;
    module->layout_place_capacity = wanted;
    for (uint32_t i = 0; i < module->layout_count; i++) {
        module
            ->layout_places[layout_place_of(module, module->layout_types[i])] =
            i + 1;
    }
    return true;
}

int32_t kest_module_laid_out(const KestModule *module, const KestType *type) {
    if (module->layout_places != NULL) {
        uint32_t slot = module->layout_places[layout_place_of(module, type)];
        if (slot != 0) {
            return (int32_t)(slot - 1);
        }
    } else {
        for (uint32_t i = 0; i < module->layout_count; i++) {
            if (module->layout_types[i] == type) {
                return (int32_t)i;
            }
        }
    }
    return -1;
}

// `KestLaid.runs` of these pieces, or nought.
static uint32_t runs_of(const KestPiece *pieces, uint16_t count) {
    uint32_t runs = 0;
    uint32_t turn = 0;
    for (uint16_t p = 0; p < count; p++) {
        uint8_t kind = pieces[p].kind;
        if (kind != KEST_L_F32 && kind != KEST_L_I32) {
            return 0;
        }
        // The even turns are the `f32`, and a value may start with none.
        if ((turn % 2 == 0) != (kind == KEST_L_F32)) {
            turn++;
        }
        if (turn == 8 || (runs >> (turn * 4) & 15u) == 15) {
            return 0;
        }
        runs += UINT32_C(1) << (turn * 4);
    }
    return runs;
}

int32_t kest_module_layout(KestModule *module, const KestType *type) {
    int32_t found = kest_module_laid_out(module, type);
    if (found >= 0) {
        return found;
    }
    if (module->layout_count == module->layout_capacity) {
        uint32_t capacity = module->layout_capacity;
        void *layouts = grow(module->arena, module->layouts,
                             module->layout_count, &capacity, sizeof(KestLaid));
        uint32_t types_capacity = module->layout_capacity;
        void *types =
            grow(module->arena, module->layout_types, module->layout_count,
                 &types_capacity, sizeof(const KestType *));
        if (layouts == NULL || types == NULL) {
            return -1;
        }
        module->layouts = layouts;
        module->layout_types = types;
        module->layout_capacity = capacity;
        // Each says where it is, and growing moved them all.
        for (uint32_t i = 0; i < module->layout_count; i++) {
            module->layouts[i].own = &module->layouts[i];
        }
    }

    uint16_t slots = type == NULL || type->slots == 0 ? 1 : type->slots;
    KestPiece *pieces = KEST_ARENA_ARRAY(module->arena, KestPiece, slots);
    if (pieces == NULL) {
        return -1;
    }
    if (!lay_out_cases(module, type)) {
        return -1;
    }

    KestLaid *layout = &module->layouts[module->layout_count];
    layout->own = layout;
    layout->pieces = pieces;
    layout->count = describe(module->arena, pieces, 0, type, 0, NULL);
    layout->slots = slots;
    layout->type = type;
    layout->tagged = holds_a_tag(type);
    layout->by_the_type = by_the_type(type);
    const KestType *own = NULL;
    layout->holds_own = kest_type_holds_own(type, &own);
    layout->any_value = !layout->by_the_type && layout->count > 0;
    for (uint16_t p = 0; p < layout->count; p++) {
        uint8_t kind = pieces[p].kind;
        if (kind != KEST_L_I64 && kind != KEST_L_U64 && kind != KEST_L_F64) {
            layout->any_value = false;
        }
    }
    // Every value is moved by its walk, a tag or none: what used to be a loop
    // over the pieces moved one piece a turn of a switch, which was most of
    // what reading a struct out of an array cost.
    layout->walk = walk_of(module->arena, type);
    if (layout->walk == NULL) {
        return -1;
    }
    const KestMoving *moving = layout->walk;
    const KestMoveStep *first = moving->steps;
    layout->size = type == NULL || type->byte_size == 0 ? 8 : type->byte_size;
    layout->align =
        type == NULL || type->byte_align == 0 ? 8 : type->byte_align;
    layout->words = !layout->tagged && moving->count == 1 &&
                            first->kind == (KEST_MOVE_RUN | KEST_L_WORD) &&
                            first->slot == 0 && first->byte == 0 &&
                            layout->size == first->many * 8u
                        ? first->many
                        : 0;
    layout->lone =
        !layout->tagged && layout->count == 1 && pieces[0].offset == 0
            ? KEST_LONE(pieces[0].kind)
            : 0;
    layout->runs = !layout->tagged && layout->count > 1 &&
                           layout->size == layout->count * 4u
                       ? runs_of(pieces, layout->count)
                       : 0;
    layout->side_by_side = layout->runs != 0 || layout->words > 0;
    module->layout_types[module->layout_count] = type;
    uint32_t index = module->layout_count++;
    if (!module->layout_index_off) {
        if (module->layout_places == NULL) {
            if (module->layout_count >= LAYOUT_INDEX_AT) {
                layout_places_grown(module);
            }
        } else if (module->layout_count > module->layout_place_capacity / 2) {
            layout_places_grown(module);
        } else {
            module->layout_places[layout_place_of(module, type)] = index + 1;
        }
    }
    return (int32_t)index;
}

// Whether a call laid out for one of these is laid out for the other. A
// function type inside either is a function and nothing more: what it takes
// is asked again where it is called. Everything else is what `kest_type_equal`
// asks of it, so a function that fits a type a program calls it as is alike
// to it, and two that are alike hold the same things in the same slots.
static bool alike(const KestType *a, const KestType *b) {
    bool a_none = a == NULL || a->tag == KEST_T_VOID;
    bool b_none = b == NULL || b->tag == KEST_T_VOID;
    if (a_none || b_none) {
        return a_none == b_none;
    }
    if (a == b) {
        return true;
    }
    if (a->tag != b->tag) {
        return false;
    }
    switch (a->tag) {
    case KEST_T_INT:
        return a->width == b->width && a->is_signed == b->is_signed;
    case KEST_T_FLOAT:
        return a->width == b->width;
    case KEST_T_ARRAY:
    case KEST_T_REF:
    case KEST_T_STORE:
    case KEST_T_OPTIONAL:
        return alike(a->element, b->element);
    case KEST_T_FIXED:
        return a->count == b->count && alike(a->element, b->element);
    case KEST_T_FN:
        return a->block == b->block;
    case KEST_T_PARAM:
        return a->name != NULL && b->name != NULL &&
               strcmp(a->name, b->name) == 0;
    // One object each, so two that are not the same pointer are two types.
    case KEST_T_ERROR:
    case KEST_T_VOID:
    case KEST_T_BOOL:
    case KEST_T_TEXT:
    case KEST_T_ENUM:
    case KEST_T_FLAGS:
    case KEST_T_STRUCT:
    case KEST_T_MODULE:
        return false;
    }
    return false;
}

// A number that is the same for two types `alike` says are, which is all it
// is for: where to look first. Which type is which is decided by `alike`.
static uint64_t alike_mark(uint64_t mark, const KestType *type) {
    while (type != NULL && type->tag != KEST_T_VOID) {
        mark = kest_mark_number(mark, (uint64_t)type->tag, 1);
        switch (type->tag) {
        case KEST_T_INT:
            return kest_mark_number(
                mark, (uint64_t)type->width * 2u + (type->is_signed ? 1u : 0u),
                4);
        case KEST_T_FLOAT:
            return kest_mark_number(mark, (uint64_t)type->width, 4);
        case KEST_T_FIXED:
            mark = kest_mark_number(mark, (uint64_t)type->count, 4);
            type = type->element;
            continue;
        case KEST_T_ARRAY:
        case KEST_T_REF:
        case KEST_T_STORE:
        case KEST_T_OPTIONAL:
            type = type->element;
            continue;
        case KEST_T_FN:
            return kest_mark_number(mark, type->block ? 1u : 0u, 1);
        case KEST_T_PARAM:
            for (const char *c = type->name; c != NULL && *c != '\0'; c++) {
                mark = kest_mark_number(mark, (uint64_t)(unsigned char)*c, 1);
            }
            return mark;
        case KEST_T_ERROR:
        case KEST_T_VOID:
        case KEST_T_BOOL:
        case KEST_T_TEXT:
        case KEST_T_ENUM:
        case KEST_T_FLAGS:
        case KEST_T_STRUCT:
        case KEST_T_MODULE:
            return kest_mark_number(mark, (uint64_t)(uintptr_t)type, 8);
        }
        return mark;
    }
    return kest_mark_number(mark, 0, 1);
}

// A function or a function type, read as the call laid out for it: what it
// takes, one argument at a time, and what it gives.
typedef struct {
    const KestModule *module;
    const KestChunk *chunk;
    const KestType *type;
    uint64_t mark;
    uint32_t called;
} Callable;

static uint32_t callable_takes(const Callable *one) {
    return one->chunk != NULL ? one->chunk->takes_count
                              : one->type->param_count;
}

static const KestType *callable_taken(const Callable *one, uint32_t p) {
    return one->chunk != NULL ? one->module->layout_types[one->chunk->takes[p]]
                              : one->type->params[p];
}

static const KestType *callable_given(const Callable *one) {
    if (one->chunk != NULL) {
        return one->chunk->result_slots == 0
                   ? NULL
                   : one->module->layout_types[one->chunk->gives];
    }
    return one->type->result;
}

static bool callables_alike(const Callable *a, const Callable *b) {
    uint32_t count = callable_takes(a);
    if (count != callable_takes(b) ||
        !alike(callable_given(a), callable_given(b))) {
        return false;
    }
    for (uint32_t p = 0; p < count; p++) {
        if (!alike(callable_taken(a, p), callable_taken(b, p))) {
            return false;
        }
    }
    return true;
}

// The number of a callable among the ones seen, giving it the next one if it
// is new. `seen` has room for every callable the module has and twice over,
// so a look always ends on one that is empty.
static uint32_t callable_number(Callable *seen, uint32_t room, uint32_t *next,
                                Callable *one) {
    uint64_t mark = alike_mark(KEST_MARK_START, callable_given(one));
    uint32_t count = callable_takes(one);
    for (uint32_t p = 0; p < count; p++) {
        mark = alike_mark(mark, callable_taken(one, p));
    }
    mark = kest_mark_number(mark, count, 4);
    uint32_t at = (uint32_t)(mark & (room - 1));
    while (seen[at].called != 0) {
        if (seen[at].mark == mark && callables_alike(&seen[at], one)) {
            return seen[at].called;
        }
        at = (at + 1) & (room - 1);
    }
    one->mark = mark;
    one->called = ++*next;
    seen[at] = *one;
    return one->called;
}

static uint8_t keeps(bool no_alloc, bool no_host, bool deterministic) {
    return (uint8_t)((no_alloc ? KEST_KEEPS_NO_ALLOC : 0u) |
                     (no_host ? KEST_KEEPS_NO_HOST : 0u) |
                     (deterministic ? KEST_KEEPS_DETERMINISTIC : 0u));
}

bool kest_module_type_calls(KestModule *module, KestArena *arena) {
    uint64_t want = (uint64_t)module->count + module->layout_count;
    if (want >= ((uint64_t)1 << (32 - KEST_KEEPS_BITS))) {
        return false;
    }
    uint32_t room = 16;
    while (room < want * 2) {
        if (room > UINT32_MAX / 2) {
            return false;
        }
        room *= 2;
    }
    KestArena *scratch = kest_arena_new_under(arena);
    Callable *seen =
        scratch == NULL ? NULL : KEST_ARENA_ARRAY(scratch, Callable, room);
    if (seen == NULL) {
        kest_arena_free(scratch);
        return false;
    }
    module->called_as =
        KEST_ARENA_ARRAY(module->arena, uint32_t,
                         module->layout_count == 0 ? 1 : module->layout_count);
    if (module->called_as == NULL) {
        kest_arena_free(scratch);
        return false;
    }
    // Every number is shifted up past the promises, and there are fewer
    // callables than a shifted number has room for, which is asked above.
    uint32_t next = 0;
    for (uint32_t i = 0; i < module->count; i++) {
        KestChunk *chunk = module->functions[i];
        Callable one = {module, chunk, NULL, 0, 0};
        uint32_t number = callable_number(seen, room, &next, &one);
        chunk->called =
            number << KEST_KEEPS_BITS |
            keeps(chunk->no_alloc, chunk->no_host, chunk->deterministic);
    }
    for (uint32_t i = 0; i < module->layout_count; i++) {
        const KestType *type = module->layout_types[i];
        module->called_as[i] = 0;
        if (type == NULL || type->tag != KEST_T_FN || type->block) {
            continue;
        }
        Callable one = {module, NULL, type, 0, 0};
        uint32_t number = callable_number(seen, room, &next, &one);
        module->called_as[i] =
            number << KEST_KEEPS_BITS |
            keeps(type->no_alloc, type->no_host, type->deterministic);
    }
    kest_arena_free(scratch);
    return true;
}

// The machine's layout behind one a host hands back. Read through `own`
// rather than by casting what was handed: a host may hand back a copy, and a
// copy of the host's half is not followed by the machine's.
static const KestLaid *laid_of(const KestLayout *layout) {
    return layout == NULL ? NULL : (const KestLaid *)layout->own;
}

// What the tag names and what it carries, out of what the layout above laid
// out for each case. A host that has read a tag out of slot nought has this and
// nothing else: the pieces of the case, which are the ones the enum's own
// layout could not name.
const char *kest_case_of(const KestLayout *handed, uint16_t piece, int32_t tag,
                         const KestPiece **carries, uint16_t *count) {
    const KestLaid *layout = laid_of(handed);
    if (layout == NULL || piece >= layout->count ||
        layout->pieces[piece].kind != KEST_L_TAG) {
        return NULL;
    }
    uint16_t walked = 0;
    const KestType *type = enum_at(layout->type, piece, &walked);
    if (type == NULL || tag < 0 || (uint32_t)tag >= type->case_count) {
        return NULL;
    }
    const KestVariantType *variant = &type->cases[tag];
    if (carries != NULL) {
        *carries = variant->carries;
    }
    if (count != NULL) {
        *count = variant->carry_count;
    }
    return variant->name;
}

int32_t kest_module_extern(KestModule *module, const char *name, KestSpan span,
                           const KestSource *source, bool promises,
                           bool deterministic) {
    for (uint32_t i = 0; i < module->extern_count; i++) {
        if (strcmp(module->externs[i].name, name) == 0) {
            return (int32_t)i;
        }
    }
    if (module->extern_count == module->extern_capacity) {
        void *moved = grow(module->arena, module->externs, module->extern_count,
                           &module->extern_capacity, sizeof(KestExtern));
        if (moved == NULL) {
            return -1;
        }
        module->externs = moved;
    }
    module->externs[module->extern_count].name = name;
    module->externs[module->extern_count].span = span;
    module->externs[module->extern_count].source = source;
    module->externs[module->extern_count].takes = NULL;
    module->externs[module->extern_count].takes_count = 0;
    module->externs[module->extern_count].gives = 0;
    module->externs[module->extern_count].gives_value = false;
    module->externs[module->extern_count].promises = promises;
    module->externs[module->extern_count].deterministic = deterministic;
    return (int32_t)module->extern_count++;
}

void kest_module_extern_shape(KestModule *module, uint32_t at, uint16_t *takes,
                              uint16_t count, uint16_t gives,
                              bool gives_value) {
    if (at >= module->extern_count) {
        return;
    }
    module->externs[at].takes = takes;
    module->externs[at].takes_count = count;
    module->externs[at].gives = gives;
    module->externs[at].gives_value = gives_value;
}

bool kest_chunk_emit(KestModule *module, KestChunk *chunk, uint8_t byte,
                     uint32_t origin) {
    if (chunk->code_count == chunk->code_capacity) {
        uint32_t capacity = chunk->code_capacity;
        void *code = grow_from(module->arena, chunk->code, chunk->code_count,
                               &capacity, sizeof(uint8_t), FLOOR_CODE);
        if (code == NULL) {
            module->out_of_room = true;
            return false;
        }
        chunk->code = code;
        chunk->code_capacity = capacity;
    }
    // An opcode starts an instruction and what follows it does not, so where a
    // thing was written is kept once for the instruction rather than once for
    // every byte of it. Which of the two this byte is comes from the width of
    // the last opcode, asked of the one table that answers that.
    if (chunk->code_count == chunk->next_instruction) {
        if (chunk->origin_count == chunk->origin_capacity) {
            uint32_t capacity = chunk->origin_capacity;
            void *origins =
                grow_from(module->arena, chunk->origins, chunk->origin_count,
                          &capacity, sizeof(uint32_t), FLOOR_ORIGINS);
            if (origins == NULL) {
                module->out_of_room = true;
                return false;
            }
            chunk->origins = origins;
            chunk->origin_capacity = capacity;
        }
        chunk->origins[chunk->origin_count++] = origin;
        chunk->next_instruction += kest_op_wide(byte);
    }
    chunk->code[chunk->code_count++] = byte;
    return true;
}

bool kest_chunk_made(KestModule *module, KestChunk *chunk, uint32_t at,
                     uint16_t layout) {
    if (chunk->made_count == chunk->made_room) {
        if (chunk->made_room > UINT32_MAX / 2) {
            return false;
        }
        uint32_t room = chunk->made_room == 0 ? 8u : chunk->made_room * 2u;
        KestMadeCase *grown =
            KEST_ARENA_ARRAY(module->arena, KestMadeCase, room);
        if (grown == NULL) {
            return false;
        }
        if (chunk->made_count > 0) {
            memcpy(grown, chunk->made,
                   sizeof(KestMadeCase) * chunk->made_count);
        }
        chunk->made = grown;
        chunk->made_room = room;
    }
    chunk->made[chunk->made_count].at = at;
    chunk->made[chunk->made_count].layout = layout;
    chunk->made_count++;
    return true;
}

void kest_chunk_take_back(KestChunk *chunk, uint32_t to) {
    if (chunk == NULL || to > chunk->code_count) {
        return;
    }
    // A value said to be made by an instruction taken back is made by
    // nothing.
    while (chunk->made_count > 0 &&
           chunk->made[chunk->made_count - 1].at >= to) {
        chunk->made_count--;
    }
    // The instruction being taken back is one byte and started where the code
    // now ends, so what it wrote is one origin and one expectation. Both go
    // back with it: a `code_count` moved on its own leaves the next byte
    // looking like an operand and the origin of every instruction after it
    // off by one.
    chunk->code_count = to;
    if (chunk->next_instruction > to) {
        chunk->next_instruction = to;
        if (chunk->origin_count > 0) {
            chunk->origin_count--;
        }
    }
}

uint32_t kest_chunk_origin(const KestChunk *chunk, uint32_t offset) {
    // Walked rather than looked up: a table of where every instruction starts
    // would be the thing this is for getting rid of. What reads one is a
    // program that has already failed, and a walk over a body is nothing
    // beside writing a message about it.
    if (chunk == NULL || chunk->origins == NULL || chunk->code == NULL) {
        return 0;
    }
    uint32_t at = 0;
    uint32_t which = 0;
    while (at < chunk->code_count && which < chunk->origin_count) {
        uint32_t width = kest_op_wide(chunk->code[at]);
        if (offset < at + width) {
            return chunk->origins[which];
        }
        at += width;
        which++;
    }
    return chunk->origin_count > 0 ? chunk->origins[chunk->origin_count - 1]
                                   : 0;
}

bool kest_chunk_names(KestModule *module, KestChunk *chunk, const char *name,
                      uint16_t slot, uint16_t slots, uint8_t kind,
                      bool at_address) {
    if (chunk == NULL || name == NULL) {
        return false;
    }
    if (chunk->named_count == chunk->named_capacity) {
        uint16_t grown =
            (uint16_t)kest_more(chunk->named_capacity, 8, UINT16_MAX);
        if (grown == 0) {
            return false;
        }
        KestNamed *moved = KEST_ARENA_ARRAY(module->arena, KestNamed, grown);
        if (moved == NULL) {
            // A name a debugger cannot show is not worth refusing a compile
            // over. What it costs is that a stopped machine says the slot and
            // not what it was called.
            return false;
        }
        for (uint16_t i = 0; i < chunk->named_count; i++) {
            moved[i] = chunk->named[i];
        }
        chunk->named = moved;
        chunk->named_capacity = grown;
    }
    KestNamed *one = &chunk->named[chunk->named_count++];
    one->name = name;
    one->slot = slot;
    one->slots = slots;
    one->kind = kind;
    one->at_address = at_address;
    return true;
}

const char *kest_chunk_named(const KestChunk *chunk, uint16_t slot,
                             uint16_t *slots, uint8_t *kind, bool *at_address) {
    if (chunk == NULL) {
        return NULL;
    }
    // Backwards, because the last name written for a slot is the one a body
    // gave it most recently and a body that reuses a slot after a scope ends
    // gave it two.
    for (uint16_t i = chunk->named_count; i > 0; i--) {
        const KestNamed *one = &chunk->named[i - 1];
        if (one->slot != slot) {
            continue;
        }
        if (slots != NULL) {
            *slots = one->slots;
        }
        if (kind != NULL) {
            *kind = one->kind;
        }
        if (at_address != NULL) {
            *at_address = one->at_address;
        }
        return one->name;
    }
    return NULL;
}

bool kest_chunk_emit_u16(KestModule *module, KestChunk *chunk, uint16_t value,
                         uint32_t origin) {
    return kest_chunk_emit(module, chunk, (uint8_t)(value & 0xff), origin) &&
           kest_chunk_emit(module, chunk, (uint8_t)(value >> 8), origin);
}

_Static_assert(sizeof(KestValue) == 8,
               "constant hashing reads all eight bytes of KestValue");

// Tiny chunks finish faster with a linear scan and skip allocating a lookup
// table for every short function.
#define CONST_INDEX_AT 16
#define CONST_PLACES_FLOOR 64

static uint32_t const_hash(uint8_t kind, const KestValue *value) {
    uint64_t x = 0;
    memcpy(&x, value, sizeof x);
    return mix_u64(x ^ ((uint64_t)kind * 0x9e3779b97f4a7c15ULL));
}

static inline bool const_same_at(const KestChunk *chunk, uint32_t index,
                                 uint8_t kind, const KestValue *value) {
    return chunk->constant_classes[index] == kind &&
           memcmp(&chunk->constants[index], value, sizeof(KestValue)) == 0;
}

static uint32_t const_place_of(const KestChunk *chunk, uint8_t kind,
                               const KestValue *value) {
    uint32_t mask = chunk->constant_place_capacity - 1;
    uint32_t at = const_hash(kind, value) & mask;
    while (chunk->constant_places[at].first != 0 &&
           !const_same_at(chunk, chunk->constant_places[at].first - 1, kind,
                          value)) {
        at = (at + 1) & mask;
    }
    return at;
}

static inline bool const_run_same(const KestChunk *chunk, uint32_t start,
                                  const KestValue *values,
                                  const uint8_t *classes, uint32_t count) {
    if (count > chunk->constant_count ||
        start > chunk->constant_count - count) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!const_same_at(chunk, start + i, classes[i], &values[i])) {
            return false;
        }
    }
    return true;
}

static void drop_const_index(KestChunk *chunk) {
    chunk->constant_next = NULL;
    chunk->constant_places = NULL;
    chunk->constant_place_capacity = 0;
    chunk->constant_distinct = 0;
    chunk->constant_index_off = true;
}

static void const_places_insert(KestChunk *chunk, uint32_t index) {
    uint32_t at = const_place_of(chunk, chunk->constant_classes[index],
                                 &chunk->constants[index]);
    KestConstPlace *place = &chunk->constant_places[at];
    chunk->constant_next[index] = 0;
    if (place->first == 0) {
        place->first = index + 1;
        place->last = index + 1;
        chunk->constant_distinct++;
    } else {
        chunk->constant_next[place->last - 1] = index + 1;
        place->last = index + 1;
    }
}

static bool const_places_grown(KestModule *module, KestChunk *chunk,
                               uint32_t existing) {
    if (chunk->constant_place_capacity > UINT32_MAX / 2) {
        return false;
    }
    uint32_t wanted = chunk->constant_place_capacity == 0
                          ? CONST_PLACES_FLOOR
                          : chunk->constant_place_capacity * 2;
    if (chunk->constant_place_capacity == 0) {
        while (wanted / 2 < existing) {
            if (wanted > UINT32_MAX / 2) {
                return false;
            }
            wanted *= 2;
        }
    }
    KestConstPlace *places =
        KEST_ARENA_ARRAY(module->arena, KestConstPlace, wanted);
    if (places == NULL) {
        return false;
    }
    memset(places, 0, sizeof(KestConstPlace) * wanted);
    chunk->constant_places = places;
    chunk->constant_place_capacity = wanted;
    chunk->constant_distinct = 0;
    for (uint32_t i = 0; i < existing; i++) {
        const_places_insert(chunk, i);
    }
    return true;
}

static void const_index_append(KestModule *module, KestChunk *chunk,
                               uint32_t index) {
    if (chunk->constant_index_off) {
        return;
    }
    if (chunk->constant_places == NULL) {
        if (chunk->constant_count < CONST_INDEX_AT) {
            return;
        }
        uint32_t *next =
            KEST_ARENA_ARRAY(module->arena, uint32_t, chunk->constant_capacity);
        if (next == NULL) {
            drop_const_index(chunk);
            return;
        }
        chunk->constant_next = next;
        if (!const_places_grown(module, chunk, chunk->constant_count)) {
            drop_const_index(chunk);
        }
        return;
    }
    if (chunk->constant_distinct >= chunk->constant_place_capacity / 2 &&
        !const_places_grown(module, chunk, index)) {
        drop_const_index(chunk);
        return;
    }
    const_places_insert(chunk, index);
}

uint32_t kest_chunk_constant_run(KestModule *module, KestChunk *chunk,
                                 const KestValue *values,
                                 const uint8_t *classes, uint32_t count) {
    if (count == 0) {
        return 0;
    }
    // Looked up as a run rather than a value at a time: the entries have to
    // be together and in order, so what is compared is the whole run. A table
    // read in ten places is stored once.
    if (chunk->constant_places != NULL) {
        const KestConstPlace *place = &chunk->constant_places[const_place_of(
            chunk, classes[0], &values[0])];
        for (uint32_t cur = place->first; cur != 0;
             cur = chunk->constant_next[cur - 1]) {
            uint32_t start = cur - 1;
            if (count > chunk->constant_count ||
                start > chunk->constant_count - count) {
                break;
            }
            if (count == 1 || const_run_same(chunk, start + 1, values + 1,
                                             classes + 1, count - 1)) {
                return start;
            }
        }
    } else {
        for (uint32_t start = 0; count <= chunk->constant_count &&
                                 start <= chunk->constant_count - count;
             start++) {
            if (const_run_same(chunk, start, values, classes, count)) {
                return start;
            }
        }
    }

    uint32_t first = chunk->constant_count;
    for (uint32_t i = 0; i < count; i++) {
        if (chunk->constant_count == chunk->constant_capacity) {
            uint32_t capacity = chunk->constant_capacity;
            void *held = grow_from(module->arena, chunk->constants,
                                   chunk->constant_count, &capacity,
                                   sizeof(KestValue), FLOOR_CONSTANTS);
            uint32_t class_capacity = chunk->constant_capacity;
            void *kinds = grow_from(module->arena, chunk->constant_classes,
                                    chunk->constant_count, &class_capacity,
                                    sizeof(uint8_t), FLOOR_CONSTANTS);
            if (held == NULL || kinds == NULL) {
                module->out_of_room = true;
                return 0;
            }
            chunk->constants = held;
            chunk->constant_classes = kinds;
            if (chunk->constant_places != NULL) {
                uint32_t next_capacity = chunk->constant_capacity;
                void *next = grow_from(module->arena, chunk->constant_next,
                                       chunk->constant_count, &next_capacity,
                                       sizeof(uint32_t), FLOOR_CONSTANTS);
                if (next == NULL) {
                    drop_const_index(chunk);
                } else {
                    chunk->constant_next = next;
                }
            }
            chunk->constant_capacity = capacity;
        }
        uint32_t index = chunk->constant_count++;
        chunk->constant_classes[index] = classes[i];
        chunk->constants[index] = values[i];
        const_index_append(module, chunk, index);
    }
    return first;
}

// A shape's low four bits are how many bytes an instruction of it takes, which
// is how `kest_op_wide` reads a width out of a row without a switch; the bits
// above them tell apart shapes of one width.
typedef enum {
    NONE = 1,
    U16 = 3,
    U16_U16 = 5,
    U16_U16_U16 = 7,
    JUMP = 0x13,
    BACK = 0x23,
    WALK = 0x17,
    FIND = 0x27,
    FIND_BACK = 0x37,
    // A constant and then a forward jump, which is five bytes.
    WEIGH = 0x15,
    // Four and five numbers: an element moved by a run and an index read
    // where they are.
    U16_X4 = 9,
    U16_X5 = 11,
    // An element by a run and an index, a constant, and a forward jump,
    // which is eleven bytes.
    WEIGH_ELEMENT = 0x1B,
} Operands;

// The table below is written in the header's names for what an operand is,
// shortened so that a row still reads as one line.
#define IS_NUMBER KEST_OPERAND_NUMBER
#define IS_SLOT KEST_OPERAND_SLOT
#define IS_SLOT_RUN KEST_OPERAND_SLOT_RUN
#define IS_CONSTANT KEST_OPERAND_CONSTANT
#define IS_CONSTANT_RUN KEST_OPERAND_CONSTANT_RUN
#define IS_FUNCTION KEST_OPERAND_FUNCTION
#define IS_EXTERN KEST_OPERAND_EXTERN
#define IS_LAYOUT KEST_OPERAND_LAYOUT
#define IS_FORWARD KEST_OPERAND_FORWARD
#define IS_BACKWARD KEST_OPERAND_BACKWARD

typedef KestInstruction Instruction;

#define WIDE KEST_WEIGHS_WIDE

static const Instruction INSTRUCTIONS[] = {
    {"const", U16, {IS_CONSTANT}, 1},
    {"const.run", U16_U16, {IS_CONSTANT, IS_CONSTANT_RUN}, WIDE + 1},
    {"const.at", U16_U16_U16, {IS_CONSTANT, IS_NUMBER, IS_NUMBER}, 1},
    {"load", U16, {IS_SLOT}, 1},
    {"store", U16, {IS_SLOT}, 1},
    {"load.n", U16_U16, {IS_SLOT, IS_SLOT_RUN}, WIDE + 1},
    {"store.n", U16_U16, {IS_SLOT, IS_SLOT_RUN}, WIDE + 1},
    {"load2", U16_U16, {IS_SLOT, IS_SLOT}, 1},
    {"load.k", U16_U16, {IS_SLOT, IS_CONSTANT}, 1},
    {"field", U16_U16_U16, {IS_NUMBER, IS_NUMBER, IS_NUMBER}, WIDE + 1},
    {"array", U16_U16, {IS_NUMBER, IS_LAYOUT}, WIDE + 70},
    {"make.array", U16, {IS_LAYOUT}, WIDE + 95},
    {"push", U16, {IS_LAYOUT}, WIDE + 16},
    {"fit", U16, {IS_LAYOUT}, WIDE + 6},
    {"push.text", U16, {IS_LAYOUT}, WIDE + 20},
    {"fit.text", U16, {IS_LAYOUT}, WIDE + 6},
    {"room", U16, {IS_LAYOUT}, WIDE + 68},
    {"index", U16, {IS_LAYOUT}, WIDE + 4},
    {"index.ll", U16_U16_U16, {IS_SLOT, IS_SLOT, IS_LAYOUT}, WIDE + 4},
    {"index.ll.w", U16_U16_U16, {IS_SLOT, IS_SLOT, IS_LAYOUT}, WIDE + 4},
    {"index.ll.t", U16_U16_U16, {IS_SLOT, IS_SLOT, IS_LAYOUT}, WIDE + 4},
    {"index.l", U16_U16, {IS_SLOT, IS_LAYOUT}, WIDE + 4},
    {"index.lll",
     U16_X5,
     {IS_SLOT, IS_SLOT, IS_SLOT, IS_LAYOUT, IS_LAYOUT},
     WIDE + 4},
    {"index.lll.s",
     U16_X5,
     {IS_SLOT, IS_SLOT, IS_SLOT, IS_LAYOUT, IS_LAYOUT},
     WIDE + 4},
    {"pop.last", U16, {IS_LAYOUT}, WIDE + 8},
    {"take", U16, {IS_LAYOUT}, WIDE + 22},
    {"clear", NONE, {}, 5},
    {"elem.addr", U16, {IS_NUMBER}, WIDE + 1},
    {"elem.at", U16_U16, {IS_NUMBER, IS_LAYOUT}, WIDE + 1},
    {"load.slots",
     U16_X4,
     {IS_SLOT, IS_NUMBER, IS_NUMBER, IS_NUMBER},
     WIDE + 5},
    {"store.slots",
     U16_X4,
     {IS_SLOT, IS_NUMBER, IS_NUMBER, IS_NUMBER},
     WIDE + 5},
    {"in.run", U16, {IS_NUMBER}, WIDE + 1},
    {"offset.addr", U16_U16, {IS_NUMBER, IS_NUMBER}, 1},
    {"load.at", U16_U16, {IS_NUMBER, IS_LAYOUT}, WIDE + 4},
    {"len", NONE, {}, 1},
    {"text.len", NONE, {}, 1},
    {"text.at", NONE, {}, 5},
    {"text.in", U16_U16, {IS_SLOT, IS_SLOT}, 8},
    {"text.slice", NONE, {}, 8},
    {"text.rest", NONE, {}, 8},
    {"text.matches", NONE, {}, 15},
    {"text.find", NONE, {}, 25},
    {"text.i", NONE, {}, 30},
    {"text.u", NONE, {}, 30},
    {"text.f", NONE, {}, 12},
    {"text.f32", NONE, {}, 12},
    {"text.b", NONE, {}, 38},
    {"text.flags", U16, {IS_LAYOUT}, WIDE + 38},
    {"text.value", U16, {IS_LAYOUT}, WIDE + 30},
    {"concat", U16, {IS_NUMBER}, WIDE + 30},
    {"concat.i", U16_U16, {IS_NUMBER, IS_NUMBER}, WIDE + 45},
    {"hash.i", NONE, {}, 10},
    {"hash.f", NONE, {}, 10},
    {"hash.t", NONE, {}, 37},
    {"hash.value", U16, {IS_LAYOUT}, WIDE + 66},
    {"eq.value", U16, {IS_LAYOUT}, WIDE + 30},
    {"ne.value", U16, {IS_LAYOUT}, WIDE + 30},
    {"text.from", NONE, {}, 54},
    {"new.store", U16_U16, {IS_NUMBER, IS_LAYOUT}, WIDE + 68},
    {"load.elem", U16_U16, {IS_NUMBER, IS_LAYOUT}, WIDE + 4},
    {"store.elem", U16_U16, {IS_NUMBER, IS_LAYOUT}, WIDE + 4},
    {"store.elem.ll",
     U16_X4,
     {IS_NUMBER, IS_LAYOUT, IS_SLOT, IS_SLOT},
     WIDE + 4},
    {"load.elem.run",
     U16_X4,
     {IS_NUMBER, IS_LAYOUT, IS_NUMBER, IS_NUMBER},
     WIDE + 4},
    {"store.elem.run",
     U16_X4,
     {IS_NUMBER, IS_LAYOUT, IS_NUMBER, IS_NUMBER},
     WIDE + 4},
    {"index.to", U16_U16, {IS_LAYOUT, IS_SLOT}, WIDE + 4},
    {"elem.from", U16_U16_U16, {IS_NUMBER, IS_LAYOUT, IS_SLOT}, WIDE + 4},
    {"add.i.narrow.to", U16_U16, {IS_NUMBER, IS_SLOT}, 1},
    {"sub.i.narrow.to", U16_U16, {IS_NUMBER, IS_SLOT}, 1},
    {"add.f.to", U16, {IS_SLOT}, 1},
    {"sub.f.to", U16, {IS_SLOT}, 1},
    {"add.f.self", U16, {IS_SLOT}, 1},
    {"sub.f.self", U16, {IS_SLOT}, 1},
    {"add.mul.f.self", U16, {IS_SLOT}, 1},
    {"sub.mul.f.self", U16, {IS_SLOT}, 1},
    {"add.f32.self", U16, {IS_SLOT}, 1},
    {"sub.f32.self", U16, {IS_SLOT}, 1},
    {"add.mul.f32.self", U16, {IS_SLOT}, 1},
    {"sub.mul.f32.self", U16, {IS_SLOT}, 1},
    {"add", U16, {IS_NUMBER}, WIDE + 15},
    {"get", U16, {IS_NUMBER}, WIDE + 12},
    {"set", U16, {IS_NUMBER}, WIDE + 10},
    {"remove", NONE, {}, 10},
    {"count", NONE, {}, 5},
    {"seek.from", FIND, {IS_SLOT, IS_SLOT, IS_FORWARD}, 20},
    {"seek.next", FIND_BACK, {IS_SLOT, IS_SLOT, IS_BACKWARD}, 20},
    {"store.ref", NONE, {}, 8},
    {"true", NONE, {}, 1},
    {"false", NONE, {}, 1},
    {"pop", NONE, {}, 1},
    {"pop.n", U16, {IS_NUMBER}, WIDE + 1},
    {"rotate", U16, {IS_NUMBER}, WIDE + 1},
    {"add.i", NONE, {}, 1},
    {"sub.i", NONE, {}, 1},
    {"mul.i", NONE, {}, 1},
    {"div.i", NONE, {}, 4},
    {"mod.i", NONE, {}, 4},
    {"div.u", NONE, {}, 4},
    {"mod.u", NONE, {}, 4},
    {"neg.i", NONE, {}, 1},
    {"and.i", NONE, {}, 1},
    {"or.i", NONE, {}, 1},
    {"xor.i", NONE, {}, 1},
    {"not.i", NONE, {}, 1},
    {"shl", U16, {}, 1},
    {"shr.i", U16, {}, 1},
    {"shr.u", U16, {}, 1},
    {"narrow", U16, {IS_NUMBER}, 1},
    {"wrap", U16, {IS_NUMBER}, 1},
    {"add.i.narrow", U16, {IS_NUMBER}, 1},
    {"sub.i.narrow", U16, {IS_NUMBER}, 1},
    {"mul.i.narrow", U16, {IS_NUMBER}, 1},
    {"neg.i.narrow", U16, {IS_NUMBER}, 1},
    {"i2f", NONE, {}, 1},
    {"u2f", NONE, {}, 1},
    {"f2i", U16, {IS_NUMBER}, 2},
    {"to.f32", NONE, {}, 1},
    {"i2f32", U16, {IS_NUMBER}, 1},
    {"add.f", NONE, {}, 1},
    {"sub.f", NONE, {}, 1},
    {"mul.f", NONE, {}, 1},
    {"div.f", NONE, {}, 1},
    {"mod.f", NONE, {}, 25},
    {"neg.f", NONE, {}, 1},
    {"add.f32", NONE, {}, 1},
    {"sub.f32", NONE, {}, 1},
    {"mul.f32", NONE, {}, 1},
    {"div.f32", NONE, {}, 1},
    {"mod.f32", NONE, {}, 25},
    {"neg.f32", NONE, {}, 1},
    {"sin.f", NONE, {}, 10},
    {"cos.f", NONE, {}, 10},
    {"exact.f", U16, {IS_NUMBER}, 10},
    {"lt.i", NONE, {}, 1},
    {"le.i", NONE, {}, 1},
    {"gt.i", NONE, {}, 1},
    {"ge.i", NONE, {}, 1},
    {"lt.u", NONE, {}, 1},
    {"le.u", NONE, {}, 1},
    {"gt.u", NONE, {}, 1},
    {"ge.u", NONE, {}, 1},
    {"lt.f", NONE, {}, 1},
    {"le.f", NONE, {}, 1},
    {"gt.f", NONE, {}, 1},
    {"ge.f", NONE, {}, 1},
    {"eq.i", NONE, {}, 1},
    {"ne.i", NONE, {}, 1},
    {"eq.f", NONE, {}, 1},
    {"ne.f", NONE, {}, 1},
    {"eq.t", NONE, {}, 16},
    {"ne.t", NONE, {}, 16},
    {"lt.t", NONE, {}, 16},
    {"le.t", NONE, {}, 16},
    {"gt.t", NONE, {}, 16},
    {"ge.t", NONE, {}, 16},
    {"not", NONE, {}, 1},
    {"jump", JUMP, {IS_FORWARD}, 1},
    {"jump.false", JUMP, {IS_FORWARD}, 1},
    {"jump.true", JUMP, {IS_FORWARD}, 1},
    {"jump.false.lt.i", JUMP, {IS_FORWARD}, 1},
    {"jump.false.le.i", JUMP, {IS_FORWARD}, 1},
    {"jump.false.gt.i", JUMP, {IS_FORWARD}, 1},
    {"jump.false.ge.i", JUMP, {IS_FORWARD}, 1},
    {"jump.false.eq.i", JUMP, {IS_FORWARD}, 1},
    {"jump.false.ne.i", JUMP, {IS_FORWARD}, 1},
    {"jump.false.lt.f", JUMP, {IS_FORWARD}, 1},
    {"jump.false.le.f", JUMP, {IS_FORWARD}, 1},
    {"jump.false.gt.f", JUMP, {IS_FORWARD}, 1},
    {"jump.false.ge.f", JUMP, {IS_FORWARD}, 1},
    {"jump.false.eq.f", JUMP, {IS_FORWARD}, 1},
    {"jump.false.ne.f", JUMP, {IS_FORWARD}, 1},
    {"jump.true.gt.f", JUMP, {IS_FORWARD}, 1},
    {"store.k", U16_U16, {IS_SLOT, IS_CONSTANT}, 1},
    {"add.k.self", U16_U16_U16, {IS_NUMBER, IS_SLOT, IS_CONSTANT}, 1},
    {"sub.k.self", U16_U16_U16, {IS_NUMBER, IS_SLOT, IS_CONSTANT}, 1},
    {"jump.false.lt.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.le.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.gt.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.ge.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.eq.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.ne.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.lt.ll", FIND, {IS_SLOT, IS_SLOT, IS_FORWARD}, 1},
    {"jump.false.le.ll", FIND, {IS_SLOT, IS_SLOT, IS_FORWARD}, 1},
    {"jump.false.lt.c", WEIGH, {IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.le.c", WEIGH, {IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.gt.c", WEIGH, {IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.ge.c", WEIGH, {IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.eq.c", WEIGH, {IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.ne.c", WEIGH, {IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.lt.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.le.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.gt.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.ge.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.eq.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.false.ne.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"jump.true.lt.f.k", FIND, {IS_SLOT, IS_CONSTANT, IS_FORWARD}, 1},
    {"add.f.ll", U16_U16_U16, {IS_SLOT, IS_SLOT, IS_SLOT}, 1},
    {"sub.f.ll", U16_U16_U16, {IS_SLOT, IS_SLOT, IS_SLOT}, 1},
    {"mul.f.ll", U16_U16, {IS_SLOT, IS_SLOT}, 1},
    {"move", U16_U16, {IS_SLOT, IS_SLOT}, 1},
    {"index.to.ll.w", U16_X4, {IS_LAYOUT, IS_SLOT, IS_SLOT, IS_SLOT}, WIDE + 4},
    {"elem.from.ll.w",
     U16_X4,
     {IS_LAYOUT, IS_SLOT, IS_SLOT, IS_SLOT},
     WIDE + 4},
    {"store.elem.ll.w", U16_U16_U16, {IS_LAYOUT, IS_SLOT, IS_SLOT}, WIDE + 4},
    {"index.to.ll", U16_X4, {IS_LAYOUT, IS_SLOT, IS_SLOT, IS_SLOT}, WIDE + 4},
    {"elem.from.ll",
     U16_X5,
     {IS_NUMBER, IS_LAYOUT, IS_SLOT, IS_SLOT, IS_SLOT},
     WIDE + 4},
    {"mod.i.c", U16, {IS_CONSTANT}, 4},
    {"mod.i.k", U16_U16, {IS_SLOT, IS_CONSTANT}, 4},
    {"div.i.c", U16, {IS_CONSTANT}, 4},
    {"div.i.k", U16_U16, {IS_SLOT, IS_CONSTANT}, 4},
    {"add.i.narrow.c", U16_U16, {IS_NUMBER, IS_CONSTANT}, 1},
    {"add.i.narrow.k", U16_U16_U16, {IS_NUMBER, IS_SLOT, IS_CONSTANT}, 1},
    {"sub.i.narrow.c", U16_U16, {IS_NUMBER, IS_CONSTANT}, 1},
    {"sub.i.narrow.k", U16_U16_U16, {IS_NUMBER, IS_SLOT, IS_CONSTANT}, 1},
    {"mul.i.narrow.c", U16_U16, {IS_NUMBER, IS_CONSTANT}, 1},
    {"mul.i.narrow.k", U16_U16_U16, {IS_NUMBER, IS_SLOT, IS_CONSTANT}, 1},
    {"float.bits", U16, {IS_NUMBER}, 1},
    {"bits.f32", NONE, {}, 2},
    {"jump.false.le.e",
     WEIGH_ELEMENT,
     {IS_SLOT, IS_SLOT, IS_LAYOUT, IS_CONSTANT, IS_FORWARD},
     WIDE + 1},
    {"jump.false.gt.e",
     WEIGH_ELEMENT,
     {IS_SLOT, IS_SLOT, IS_LAYOUT, IS_CONSTANT, IS_FORWARD},
     WIDE + 1},
    {"jump.false.eq.e",
     WEIGH_ELEMENT,
     {IS_SLOT, IS_SLOT, IS_LAYOUT, IS_CONSTANT, IS_FORWARD},
     WIDE + 1},
    {"jump.false.ne.e",
     WEIGH_ELEMENT,
     {IS_SLOT, IS_SLOT, IS_LAYOUT, IS_CONSTANT, IS_FORWARD},
     WIDE + 1},
    {"loop", BACK, {IS_BACKWARD}, 1},
    {"next.less.i", WALK, {IS_SLOT, IS_SLOT, IS_BACKWARD}, 1},
    {"next.less.u", WALK, {IS_SLOT, IS_SLOT, IS_BACKWARD}, 1},
    {"weigh", U16, {IS_NUMBER}, 1},
    {"scratch", U16, {IS_SLOT}, 16},
    {"unscratch", U16, {IS_SLOT}, 16},
    {"call", U16_U16, {IS_FUNCTION, IS_NUMBER}, 2},
    {"call.value", U16_U16_U16, {IS_NUMBER, IS_NUMBER, IS_LAYOUT}, WIDE + 3},
    {"call.host", U16_U16_U16, {IS_EXTERN, IS_NUMBER, IS_NUMBER}, WIDE + 10},
    {"return", U16, {IS_NUMBER}, WIDE + 2},
    {"broken", U16, {IS_NUMBER}, 1},
    {"stop", NONE, {}, 1},
};

// One name an opcode, and the compiler counts them, the same way the token
// names are counted. What each is called is `check-tables.sh`'s to hold.
_Static_assert(sizeof(INSTRUCTIONS) / sizeof(INSTRUCTIONS[0]) ==
                   KEST_OP_STOP + 1,
               "every instruction has a name and nothing else does");
// An instruction is one byte. The last twenty numbers are kept for what nobody
// has thought of yet, so past this a new one takes the place of another.
_Static_assert(KEST_OP_STOP + 1 <= 236,
               "a new instruction says which one it replaces");

const KestInstruction *const kest_instructions = INSTRUCTIONS;

static uint16_t read_u16(const KestChunk *chunk, uint32_t offset) {
    return kest_chunk_u16(chunk, offset);
}

// The deepest run of frames a call can make, and the slots those frames take
// together, written into `depth` and `slots` at this function's own place. A
// program that can reach itself has no answer and neither has one that calls
// through a value, because what a value points at is not known until it runs.
// What one call adds to what a body needs, gathered as the walk goes. Kept
// apart from the walk's own numbers because a call is counted in two places:
// where the code calls, and where a body was carried rather than called.
typedef struct {
    uint32_t deepest;
    uint32_t widest;
    bool reaches_host;
    uint32_t host_deepest;
    uint32_t host_widest;
    uint32_t host_started;
} Sums;

// What the walk over the calls writes down, each a place for every function.
// `state` says of one whether nothing has been asked of it, whether the walk is
// inside it, whether its answer is known or whether it is known to have none:
// nought to three. One that has none is not walked again, or a long ring of
// calls would be gone round once for each function on it.
//
// A call through a value may enter every function that ever becomes one, so the
// lists of what is walked have one place more than there are functions: all of
// those together, at `module->count`, which every such call goes to and which
// goes to each of them. Asked at each call, the functions of a program would be
// gone over once for each that calls through a value.
typedef struct {
    const KestModule *module;
    uint8_t *state;
    uint32_t *depth;
    uint32_t *slots;
    uint32_t *host_depth;
    uint32_t *host_slots;
    uint32_t *host_from;
    KestNoLeast *reasons;
    KestReason *why;
    // What a call through a value adds, once that is known, and why it is not
    // where it is not.
    Sums *through;
    KestNoLeast *no_value;
    // Whether any function ever becomes a value.
    bool valued;
    // The functions the walk is inside, outermost first, and how far it has
    // read each. A list of its own rather than a call for each: how deep the
    // calls of a program go is the program's to choose, and the stack of the
    // thread that asks is not.
    struct Within *within;
} Measuring;

typedef struct Within {
    uint32_t which;
    uint32_t at;
    // How many of the bodies carried here have been looked at.
    uint32_t carried;
} Within;

static void count_the_call(const Measuring *m, uint32_t callee, Sums *sums,
                           bool framed) {
    // A body carried rather than called runs in its caller's frame, on both
    // engines: what it adds is its slots and not a frame.
    uint32_t deeper = framed ? m->depth[callee] : m->depth[callee] - 1;
    if (deeper > sums->deepest) {
        sums->deepest = deeper;
    }
    // What a call adds is what the callee needs less the arguments it was
    // handed: the machine puts the callee's frame at `top` less the slots the
    // call carries, so the caller's arguments and the callee's parameters are
    // the same slots counted once. Added whole, a chain of calls was charged
    // its arguments twice at every step -- which is room a host is told to
    // find and no program reaches.
    uint32_t handed = m->module->functions[callee]->param_slots;
    uint32_t callee_adds =
        m->slots[callee] == UINT32_MAX ? UINT32_MAX : m->slots[callee] - handed;
    if (callee_adds > sums->widest) {
        sums->widest = callee_adds;
    }
    if (m->host_depth[callee] == 0) {
        return;
    }
    if (m->host_depth[callee] > sums->host_deepest) {
        sums->host_deepest = m->host_depth[callee];
    }
    uint32_t host_adds = m->host_slots[callee] == UINT32_MAX
                             ? UINT32_MAX
                             : m->host_slots[callee] - handed;
    if (!sums->reaches_host || host_adds > sums->host_widest) {
        sums->host_widest = host_adds;
        sums->host_started = m->host_from[callee];
    }
    sums->reaches_host = true;
}

static bool ever_a_value(const KestModule *module, uint32_t which) {
    return module->functions[which] != NULL &&
           module->functions[which]->as_value;
}

// What a call through a value adds: the worst of every function that ever
// becomes one, once what each of those needs is known.
static void measure_values(const Measuring *m) {
    *m->through = (Sums){0};
    for (uint32_t i = 0; i < m->module->count; i++) {
        if (ever_a_value(m->module, i)) {
            count_the_call(m, i, m->through, true);
        }
    }
}

// What one function needs, once what each it calls needs is known.
static void measure_one(const Measuring *m, uint32_t which) {
    const KestModule *module = m->module;
    const KestChunk *chunk = module->functions[which];
    // The same numbers twice, the second time over the runs of calls that end
    // at a host function rather than at a `return`. A host function is where a
    // host may call back in, and what it starts on top of is what is in use
    // there. Which function the deepest call into the host is in is this one
    // until a callee turns out to reach one from further in: a host reads the
    // number to size a machine and the name to know what to shorten.
    Sums sums = {0, 0, false, 0, 0, which};
    // Any call through a value costs the same, so the second in a body adds
    // nothing to the first.
    Sums through = sums;
    bool valued = false;
    bool calls_host = false;
    for (uint32_t at = 0; at < chunk->code_count;) {
        uint8_t op = chunk->code[at];
        valued = valued || op == KEST_OP_CALL_VALUE;
        calls_host = calls_host || op == KEST_OP_CALL_HOST;
        if (op == KEST_OP_CALL) {
            count_the_call(m, read_u16(chunk, at + 1), &sums, true);
        }
        at += kest_op_wide(op);
    }
    // And the bodies carried here rather than called: the other backend
    // still calls them, above this body's own slots, and neither engine gives
    // one a frame.
    for (uint32_t i = 0; i < chunk->carried_count; i++) {
        count_the_call(m, chunk->carried[i], &sums, false);
    }

    if (valued) {
        through = *m->through;
    }
    if (!through.reaches_host) {
        through.host_started = which;
    }
    through.reaches_host = through.reaches_host || calls_host;
    if (through.deepest > sums.deepest) {
        sums.deepest = through.deepest;
    }
    if (through.widest > sums.widest) {
        sums.widest = through.widest;
    }
    if (through.host_deepest > sums.host_deepest) {
        sums.host_deepest = through.host_deepest;
    }
    if (through.reaches_host &&
        (!sums.reaches_host || through.host_widest >= sums.host_widest)) {
        sums.host_widest = through.host_widest;
        sums.host_started = through.host_started;
    }
    sums.reaches_host = sums.reaches_host || through.reaches_host;

    uint32_t own = chunk->slot_count + chunk->stack_needed;
    m->depth[which] = sums.deepest + 1;
    m->slots[which] = kest_needs_both(sums.widest, own);
    // A chunk that reaches no host function is nought rather than its own
    // width: what this measures is where a call into the host happens, and one
    // that never happens is not a place.
    m->host_depth[which] = sums.reaches_host ? sums.host_deepest + 1 : 0;
    m->host_slots[which] =
        sums.reaches_host ? kest_needs_both(sums.host_widest, own) : 0;
    m->host_from[which] = sums.host_started;
}

typedef enum {
    CALLS_ONE,
    CALLS_NOBODY,
    CALLS_NO_MORE,
} Calls;

// The next this one calls whose answer is not known, in the order it is
// written. `CALLS_NOBODY` for a call through a value in a program that never
// makes a function one.
static Calls calls_next(const Measuring *m, Within *in, uint32_t *callee) {
    const KestModule *module = m->module;
    if (in->which == module->count) {
        while (in->at < module->count) {
            uint32_t maybe = in->at++;
            if (ever_a_value(module, maybe) && m->state[maybe] != 2) {
                *callee = maybe;
                return CALLS_ONE;
            }
        }
        return CALLS_NO_MORE;
    }
    const KestChunk *chunk = module->functions[in->which];
    while (in->at < chunk->code_count) {
        uint8_t op = chunk->code[in->at];
        // Which function a call through a value enters is not known here, but
        // which functions it could enter is: a function becomes a value in one
        // place, and every one that ever does is written down. So the call
        // costs the worst of those, the same way an ordinary call costs the
        // one it names -- and a program that turns none of its functions into
        // a value has no candidates at all, which leaves a host that handed
        // one in and no answer to give. A host that hands in something wider
        // than these meets the machine asking for room at the call and being
        // told no, which is what every other under-asking meets.
        if (op == KEST_OP_CALL_VALUE && !m->valued) {
            return CALLS_NOBODY;
        }
        uint32_t called =
            op == KEST_OP_CALL ? read_u16(chunk, in->at + 1) : module->count;
        if (op == KEST_OP_CALL && called >= module->count) {
            return CALLS_NOBODY;
        }
        in->at += kest_op_wide(op);
        if ((op == KEST_OP_CALL || op == KEST_OP_CALL_VALUE) &&
            m->state[called] != 2) {
            *callee = called;
            return CALLS_ONE;
        }
    }
    while (in->carried < chunk->carried_count) {
        uint32_t called = chunk->carried[in->carried++];
        if (m->state[called] != 2) {
            *callee = called;
            return CALLS_ONE;
        }
    }
    return CALLS_NO_MORE;
}

// Where why this one has no answer is written, or NULL where nobody asked.
static KestNoLeast *why_none(const Measuring *m, uint32_t which) {
    if (m->reasons == NULL) {
        return NULL;
    }
    return which == m->module->count ? m->no_value : &m->reasons[which];
}

// The deepest run of frames a call can make, and the slots those frames take
// together, written into `depth` and `slots` at this function's own place. A
// program that can reach itself has no answer and neither has one that calls
// through a value, because what a value points at is not known until it runs.
static bool measure_chunk(const Measuring *m, uint32_t which) {
    if (m->state[which] >= 2) {
        return m->state[which] == 2;
    }
    const KestModule *module = m->module;
    uint32_t inside = 0;
    m->within[inside++] = (Within){.which = which};
    m->state[which] = 1;
    while (inside > 0) {
        Within *in = &m->within[inside - 1];
        uint32_t callee = in->which;
        Calls calls = calls_next(m, in, &callee);
        if (calls == CALLS_NO_MORE) {
            if (in->which == module->count) {
                measure_values(m);
            } else {
                measure_one(m, in->which);
            }
            m->state[in->which] = 2;
            inside--;
            continue;
        }
        if (calls == CALLS_ONE && m->state[callee] == 0) {
            m->state[callee] = 1;
            m->within[inside++] = (Within){.which = callee};
            continue;
        }

        // There is no answer: the one that is called is one the walk is
        // inside, which is where the run of calls closes and so the one to
        // name, or nobody knows which it is. Or it is one known to have none,
        // whose reason was written down then.
        if (calls == CALLS_NOBODY || m->state[callee] == 1) {
            // Where it closes through a value, the function that was entered
            // as one.
            for (uint32_t i = 0; callee == module->count && i < inside; i++) {
                if (m->within[i].which == module->count) {
                    callee = m->within[i + 1].which;
                }
            }
            m->why->reach =
                calls == CALLS_NOBODY ? KEST_REACH_VALUE : KEST_REACH_ITSELF;
            m->why->where = module->functions[callee]->name;
            if (m->reasons != NULL) {
                m->reasons[callee].reach = (uint8_t)m->why->reach;
                m->reasons[callee].from = callee;
            }
        }
        // A function that calls one with no answer has none either, and for
        // the same reason: what a reader asks about a function is whether its
        // own stack can be worked out, and it cannot if anything it reaches
        // has no bottom. And where it came from, which is what a reader opens:
        // a function three calls above a `call.value` is told it calls through
        // a value, and the one that does is the one to look at.
        const KestNoLeast *because = why_none(m, callee);
        while (inside > 0) {
            uint32_t caller = m->within[--inside].which;
            m->state[caller] = 3;
            KestNoLeast *said = why_none(m, caller);
            if (said != NULL && said != because) {
                said->reach = because->reach;
                said->from = because->from;
            }
        }
        return false;
    }
    return true;
}

// Which functions lie on a run of calls that comes back round, and which reach
// a host function, both from one walk that reads each body once.
//
// Functions that can all reach each other are one turn: whichever of them the
// walk met first stays open until everything it calls has been read, and then
// it and all that are still open after it are the turn, and closed together.
// Whatever a turn calls outside itself was closed before it, so what a turn
// reaches is known when it closes. A call through a value goes to every
// function this program ever names as one, by way of the one place more that
// `Measuring` has, so a turn that closes through a value is one of these too.
typedef struct {
    const KestModule *module;
    // The order each was met in, from one, and nought for one the walk never
    // got to.
    uint32_t *met;
    // The first met of those still open that each leads back to, and nought
    // once it is closed.
    uint32_t *back_to;
    uint8_t *round;
    uint8_t *to_host;
    uint32_t *open;
    uint32_t open_count;
    uint32_t count;
    Within *within;
} Turning;

// The next this one calls, or one past the last there is. That it calls the
// host is written down on the way.
static uint32_t turns_next(Turning *t, Within *in) {
    const KestModule *module = t->module;
    while (in->which == module->count && in->at < module->count) {
        uint32_t maybe = in->at++;
        if (ever_a_value(module, maybe)) {
            return maybe;
        }
    }
    const KestChunk *chunk =
        in->which == module->count ? NULL : module->functions[in->which];
    while (chunk != NULL && in->at < chunk->code_count) {
        uint8_t op = chunk->code[in->at];
        uint32_t called = op == KEST_OP_CALL ? read_u16(chunk, in->at + 1) : 0;
        in->at += kest_op_wide(op);
        if (op == KEST_OP_CALL_HOST) {
            t->to_host[in->which] = 1;
        } else if (op == KEST_OP_CALL_VALUE) {
            return module->count;
        } else if (op == KEST_OP_CALL && called < module->count) {
            return called;
        }
    }
    return module->count + 1;
}

static void turn_enter(Turning *t, uint32_t which, uint32_t inside) {
    t->met[which] = ++t->count;
    t->back_to[which] = t->count;
    t->open[t->open_count++] = which;
    t->within[inside] = (Within){.which = which};
}

// Closes `which` and all that are open after it, which are one turn.
static void turn_close(Turning *t, uint32_t which) {
    uint32_t first = t->open_count;
    uint8_t reaches = 0;
    do {
        first--;
        reaches = reaches | t->to_host[t->open[first]];
    } while (t->open[first] != which);
    for (uint32_t i = first; i < t->open_count; i++) {
        uint32_t one = t->open[i];
        t->back_to[one] = 0;
        t->to_host[one] = reaches;
        t->round[one] = t->round[one] || t->open_count - first > 1;
    }
    t->open_count = first;
}

static void turn_walk(Turning *t, uint32_t from) {
    uint32_t inside = 0;
    turn_enter(t, from, inside++);
    while (inside > 0) {
        Within *in = &t->within[inside - 1];
        uint32_t which = in->which;
        uint32_t callee = turns_next(t, in);
        if (callee <= t->module->count && t->met[callee] == 0) {
            turn_enter(t, callee, inside++);
            continue;
        }
        if (callee > t->module->count) {
            if (t->back_to[which] == t->met[which]) {
                turn_close(t, which);
            }
            if (--inside == 0) {
                return;
            }
            callee = which;
            which = t->within[inside - 1].which;
        } else if (callee == which) {
            t->round[which] = 1;
        }
        // What was called is closed, and what it reaches is known, or open,
        // and then the two are one turn.
        if (t->back_to[callee] == 0) {
            t->to_host[which] = t->to_host[which] | t->to_host[callee];
        } else if (t->back_to[callee] < t->back_to[which]) {
            t->back_to[which] = t->back_to[callee];
        }
    }
}

// Where a walk of the calls from one function has been. `from` is one more than
// the function that led to each, or nought where the walk began, and `queue`
// the functions it got to, in the order it did.
typedef struct {
    const KestModule *module;
    uint8_t *seen;
    uint32_t *from;
    uint32_t *queue;
    uint32_t queued;
    // For each layout, a bit for each set of promises a call through a value
    // of that type has been followed under: the second such call enters what
    // the first did.
    uint8_t *followed;
    // The functions that ever become a value, in lists by what they are called
    // as but for their promises: one more than the first of each list, and one
    // more than the next after each function, nought at an end.
    uint32_t *first_value;
    uint32_t *next_value;
} Reaching;

// Which list a function called as `called` is in, whatever it promises.
static uint32_t values_list(const Reaching *r, uint32_t called) {
    return (called & ~(uint32_t)KEST_KEEPS_ALL) * 2654435761u %
           r->module->count;
}

static void list_values(Reaching *r) {
    const KestModule *module = r->module;
    memset(r->first_value, 0, sizeof *r->first_value * module->count);
    // From the last to the first, so that each list is in their order.
    for (uint32_t i = module->count; i-- > 0;) {
        if (ever_a_value(module, i)) {
            uint32_t list = values_list(r, module->functions[i]->called);
            r->next_value[i] = r->first_value[list];
            r->first_value[list] = i + 1;
        }
    }
}

static void reach_one(Reaching *r, uint32_t which, uint32_t from) {
    if (which >= r->module->count || r->module->functions[which] == NULL ||
        r->seen[which]) {
        return;
    }
    r->seen[which] = 1;
    r->from[which] = from;
    r->queue[r->queued++] = which;
}

// Every function a call through a value of this type may enter, which is what
// the machine asks before it enters one: of the type, and keeping what the
// type and the calling body promise.
static void reach_values(Reaching *r, uint32_t caller, uint32_t type) {
    const KestModule *module = r->module;
    uint32_t kept = module->functions[caller]->called & KEST_KEEPS_ALL;
    if (type >= module->layout_count || (r->followed[type] >> kept & 1) != 0) {
        return;
    }
    r->followed[type] = (uint8_t)(r->followed[type] | 1u << kept);
    uint32_t owed = module->called_as[type] | kept;
    for (uint32_t i = r->first_value[values_list(r, owed)]; i != 0;
         i = r->next_value[i - 1]) {
        uint32_t has = module->functions[i - 1]->called;
        if ((((has ^ owed) & ~KEST_KEEPS_ALL) | (owed & ~has)) == 0) {
            reach_one(r, i - 1, caller + 1);
        }
    }
}

// Types still to be looked into, and those that were, each once: a type may
// hold itself through an array, a store or a `ref`.
typedef struct {
    KestArena *arena;
    const KestType **at;
    uint32_t count;
    uint32_t room;
    bool starved;
} Types;

static void look_into(Types *types, const KestType *type) {
    if (type == NULL || types->starved) {
        return;
    }
    // A type that is a number or text holds nothing, and is what most are.
    if (type->tag != KEST_T_FN && type->tag != KEST_T_STRUCT &&
        type->tag != KEST_T_ENUM && type->element == NULL) {
        return;
    }
    uint32_t mask = types->room - 1;
    if (types->count * 2 >= types->room) {
        uint32_t room = types->room == 0 ? 32 : types->room * 2;
        const KestType **grown =
            KEST_ARENA_ARRAY(types->arena, const KestType *, (size_t)room * 2);
        if (grown == NULL) {
            types->starved = true;
            return;
        }
        memset(grown, 0, sizeof *grown * room * 2);
        mask = room - 1;
        // The list first and the table that finds one in it behind it.
        for (uint32_t i = 0; i < types->count; i++) {
            grown[i] = types->at[i];
            uint32_t slot = (uint32_t)((uintptr_t)types->at[i] >> 4) & mask;
            while (grown[room + slot] != NULL) {
                slot = (slot + 1) & mask;
            }
            grown[room + slot] = types->at[i];
        }
        types->at = grown;
        types->room = room;
    }
    uint32_t slot = (uint32_t)((uintptr_t)type >> 4) & mask;
    while (types->at[types->room + slot] != NULL) {
        if (types->at[types->room + slot] == type) {
            return;
        }
        slot = (slot + 1) & mask;
    }
    types->at[types->room + slot] = type;
    types->at[types->count++] = type;
}

// Whether a door is handed a function, by itself or inside of what it takes. A
// host calls one with `kest_call`, so what runs under the door is what it
// chooses.
static bool takes_a_function(const Reaching *r, KestArena *scratch,
                             const KestExtern *door, bool *starved) {
    Types types = {.arena = scratch};
    for (uint16_t p = 0; p < door->takes_count; p++) {
        look_into(&types, r->module->layouts[door->takes[p]].type);
    }
    for (uint32_t i = 0; i < types.count && !types.starved; i++) {
        const KestType *type = types.at[i];
        if (type->tag == KEST_T_FN) {
            return true;
        }
        look_into(&types, type->element);
        for (uint32_t m = 0;
             type->tag == KEST_T_STRUCT && m < type->member_count; m++) {
            look_into(&types, type->members[m].type);
        }
        for (uint32_t c = 0; type->tag == KEST_T_ENUM && c < type->case_count;
             c++) {
            for (uint32_t p = 0; p < type->cases[c].payload_count; p++) {
                look_into(&types, type->cases[c].payload[p]);
            }
        }
    }
    *starved = *starved || types.starved;
    return false;
}

// The way from where the walk began to `which`, outermost first.
static bool way_to(const Reaching *r, KestArena *arena, uint32_t which,
                   KestHostCall *call) {
    call->through_count = 1;
    for (uint32_t at = which; r->from[at] != 0; at = r->from[at] - 1) {
        call->through_count++;
    }
    call->through = KEST_ARENA_ARRAY(arena, uint32_t, call->through_count);
    if (call->through == NULL) {
        return false;
    }
    uint32_t at = which;
    for (uint32_t left = call->through_count; left > 0; left--) {
        call->through[left - 1] = at;
        at = left > 1 ? r->from[at] - 1 : at;
    }
    return true;
}

bool kest_module_reaches(const KestModule *module, KestArena *arena,
                         int32_t only, KestHostCall **calls, uint32_t *count,
                         KestReason *why) {
    *calls = NULL;
    *count = 0;
    why->reach = KEST_REACH_KNOWN;
    why->where = NULL;
    if (module->count == 0 || module->extern_count == 0) {
        return true;
    }
    why->reach = KEST_REACH_NO_ROOM;
    // The answer first and the walk's own lists in an arena under it, which
    // goes back whole.
    KestHostCall *found =
        KEST_ARENA_ARRAY(arena, KestHostCall, module->extern_count);
    KestArena *scratch = kest_arena_new_under(arena);
    if (found == NULL || scratch == NULL) {
        kest_arena_free(scratch);
        return false;
    }
    Reaching r = {
        .module = module,
        .seen = KEST_ARENA_ARRAY(scratch, uint8_t, module->count),
        .from = KEST_ARENA_ARRAY(scratch, uint32_t, module->count),
        .queue = KEST_ARENA_ARRAY(scratch, uint32_t, module->count),
        .followed =
            KEST_ARENA_ARRAY(scratch, uint8_t, module->layout_count + 1),
        .first_value = KEST_ARENA_ARRAY(scratch, uint32_t, module->count),
        .next_value = KEST_ARENA_ARRAY(scratch, uint32_t, module->count),
    };
    if (r.seen == NULL || r.from == NULL || r.queue == NULL ||
        r.followed == NULL || r.first_value == NULL || r.next_value == NULL) {
        kest_arena_free(scratch);
        return false;
    }
    memset(found, 0, sizeof *found * module->extern_count);
    memset(r.seen, 0, module->count);
    memset(r.followed, 0, module->layout_count);
    list_values(&r);
    if (only >= 0) {
        reach_one(&r, (uint32_t)only, 0);
    }
    for (uint32_t i = 0; only < 0 && i < module->count; i++) {
        reach_one(&r, i, 0);
    }
    uint32_t valued = 0;
    bool whole = true;
    // Nearest first, so the first way found to anything is the shortest. A body
    // that calls is never written into another, so every call is in the code
    // of the function it was written in.
    for (uint32_t next = 0; whole && next < r.queued; next++) {
        uint32_t which = r.queue[next];
        const KestChunk *chunk = module->functions[which];
        for (uint32_t at = 0; whole && at < chunk->code_count;
             at += kest_op_wide(chunk->code[at])) {
            uint8_t op = chunk->code[at];
            if (op == KEST_OP_CALL) {
                reach_one(&r, read_u16(chunk, at + 1), which + 1);
            } else if (op == KEST_OP_CALL_VALUE) {
                valued = valued == 0 ? which + 1 : valued;
                reach_values(&r, which, read_u16(chunk, at + 5));
            } else if (op == KEST_OP_CALL_HOST) {
                uint32_t host = read_u16(chunk, at + 1);
                KestHostCall *call =
                    host < module->extern_count ? &found[host] : NULL;
                if (call != NULL && call->through == NULL) {
                    call->host = host;
                    call->call = (KestSpan){kest_chunk_origin(chunk, at), 1};
                    call->source = chunk->source;
                    whole = way_to(&r, arena, which, call);
                    bool starved = false;
                    if (valued == 0 &&
                        takes_a_function(&r, scratch, &module->externs[host],
                                         &starved)) {
                        valued = which + 1;
                    }
                    whole = whole && !starved;
                }
            }
        }
    }
    kest_arena_free(scratch);
    if (!whole) {
        return false;
    }
    for (uint32_t i = 0; i < module->extern_count; i++) {
        if (found[i].through != NULL) {
            found[(*count)++] = found[i];
        }
    }
    *calls = found;
    why->reach = valued == 0 ? KEST_REACH_KNOWN : KEST_REACH_VALUE;
    why->where = valued == 0 ? NULL : module->functions[valued - 1]->name;
    return true;
}

uint64_t kest_turns_slots(const KestTurns *turns, uint32_t frames) {
    uint64_t a_frame_each = (uint64_t)turns->widest * frames;
    // And the same chain read the other way round: the frames that go round
    // cost the widest body that does, and the ones that do not can each stand
    // in the chain once, because twice would be a run of calls coming back
    // round through them. Neither is the other's: a program whose loop is its
    // widest body is smaller by the first, and one whose loop is narrow and
    // whose bodies are many is smaller by the second. Both are true, so the
    // smaller is.
    uint64_t a_turn_each =
        (uint64_t)turns->off_the_turns + (uint64_t)turns->in_a_turn * frames;
    if (turns->in_a_turn > 0 && a_turn_each < a_frame_each) {
        a_frame_each = a_turn_each;
    }
    return a_frame_each + turns->carried_in;
}

bool kest_module_cycles(const KestModule *module, KestArena *arena,
                        int32_t only, bool to_host, KestTurns *turns) {
    memset(turns, 0, sizeof *turns);
    if (module == NULL || module->count == 0 ||
        (only >= 0 && (uint32_t)only >= module->count)) {
        return true;
    }
    KestMark before = kest_arena_mark(arena);
    size_t places = (size_t)module->count + 1;
    Turning t = {
        .module = module,
        .met = KEST_ARENA_ARRAY(arena, uint32_t, places),
        .back_to = KEST_ARENA_ARRAY(arena, uint32_t, places),
        .round = KEST_ARENA_ARRAY(arena, uint8_t, places),
        .to_host = KEST_ARENA_ARRAY(arena, uint8_t, places),
        .open = KEST_ARENA_ARRAY(arena, uint32_t, places),
        .within = KEST_ARENA_ARRAY(arena, Within, places),
    };
    if (t.met == NULL || t.back_to == NULL || t.round == NULL ||
        t.to_host == NULL || t.open == NULL || t.within == NULL) {
        kest_arena_rewind(arena, before);
        return false;
    }
    memset(t.met, 0, sizeof *t.met * places);
    memset(t.round, 0, places);
    memset(t.to_host, 0, places);
    if (only >= 0) {
        turn_walk(&t, (uint32_t)only);
    }
    for (uint32_t i = 0; only < 0 && i < module->count; i++) {
        if (t.met[i] == 0) {
            turn_walk(&t, i);
        }
    }
    // Only what the walk got to. A function nothing here reaches cannot stand
    // in a chain of frames under the one asked about, so it is not part of
    // what that one can want. And only what reaches a host function, when that
    // is what was asked: a body that never does cannot be on a chain of frames
    // that ends at a host call, above it or below it, so it is not part of
    // where the machine can be when one happens.
    for (uint32_t i = 0; i < module->count; i++) {
        const KestChunk *one = module->functions[i];
        uint32_t own =
            one == NULL ? 0 : (uint32_t)one->slot_count + one->stack_needed;
        if (t.met[i] == 0 || (to_host && !t.to_host[i])) {
            continue;
        }
        turns->bodies++;
        // Not where a call of the host is what the chain ends at, which one
        // that is carried does not make.
        if (!to_host && one != NULL && one->past_its_own > turns->carried_in) {
            turns->carried_in = one->past_its_own;
        }
        if (own > turns->widest) {
            turns->widest = own;
        }
        if (!t.round[i]) {
            turns->off_the_turns = kest_needs_both(turns->off_the_turns, own);
        } else if (own > turns->in_a_turn) {
            turns->in_a_turn = own;
        }
    }
    kest_arena_rewind(arena, before);
    return true;
}

// Whether an instruction reaches the heap. This is the list the machine
// itself keeps, read off the cases that call the allocator, and it is the one
// thing that makes a `no.alloc` promise a property of what runs rather than
// of what was read.
bool kest_op_allocates(uint8_t op) {
    // Every instruction is named, and none of them falls into a `default`: an
    // instruction added to the language that reaches the heap would otherwise
    // be one this proof does not know about, and a promise kept by not
    // looking. The walk over the tree is the first proof of a `no.alloc`
    // promise and this is the second; the second is what says the first was
    // wrong, so it cannot be the one that is quietly out of date.
    switch ((KestOp)op) {
    case KEST_OP_ARRAY:
    case KEST_OP_MAKE_ARRAY:
    case KEST_OP_PUSH:
    case KEST_OP_PUSH_TEXT:
    case KEST_OP_ROOM:
    case KEST_OP_ADD:
    case KEST_OP_NEW_STORE:
    case KEST_OP_TEXT_I:
    case KEST_OP_TEXT_U:
    case KEST_OP_TEXT_F:
    case KEST_OP_TEXT_F32:
    case KEST_OP_TEXT_B:
    case KEST_OP_TEXT_FLAGS:
    case KEST_OP_TEXT_VALUE:
    case KEST_OP_CONCAT:
    case KEST_OP_CONCAT_I:
    case KEST_OP_TEXT_FROM:
        return true;
    case KEST_OP_CONST:
    case KEST_OP_CONST_RUN:
    case KEST_OP_CONST_AT:
    case KEST_OP_LOAD:
    case KEST_OP_STORE:
    case KEST_OP_LOADN:
    case KEST_OP_STOREN:
    case KEST_OP_LOAD2:
    case KEST_OP_LOADK:
    case KEST_OP_FIELD:
    case KEST_OP_INDEX:
    case KEST_OP_INDEX_LL:
    case KEST_OP_INDEX_LL_W:
    case KEST_OP_INDEX_LL_T:
    case KEST_OP_INDEX_L:
    case KEST_OP_INDEX_LLL:
    case KEST_OP_INDEX_LLL_S:
    case KEST_OP_POP_LAST:
    case KEST_OP_TAKE:
    case KEST_OP_CLEAR:
    case KEST_OP_FIT:
    case KEST_OP_FIT_TEXT:
    case KEST_OP_ELEM_ADDR:
    case KEST_OP_ELEM_AT:
    // Neither of these reaches the heap: one reads a place and one writes it,
    // and the block is the one the array already has.
    case KEST_OP_LOAD_ELEM:
    case KEST_OP_STORE_ELEM:
    case KEST_OP_STORE_ELEM_LL:
    case KEST_OP_STORE_ELEM_LL_W:
    case KEST_OP_LOAD_ELEM_RUN:
    case KEST_OP_STORE_ELEM_RUN:
    case KEST_OP_INDEX_TO:
    case KEST_OP_ELEM_FROM:
    case KEST_OP_INDEX_TO_LL:
    case KEST_OP_INDEX_TO_LL_W:
    case KEST_OP_ELEM_FROM_LL:
    case KEST_OP_ELEM_FROM_LL_W:
    case KEST_OP_MOD_I_C:
    case KEST_OP_MOD_I_K:
    case KEST_OP_DIV_I_C:
    case KEST_OP_DIV_I_K:
    case KEST_OP_ADD_I_NARROW_C:
    case KEST_OP_ADD_I_NARROW_K:
    case KEST_OP_SUB_I_NARROW_C:
    case KEST_OP_SUB_I_NARROW_K:
    case KEST_OP_MUL_I_NARROW_C:
    case KEST_OP_MUL_I_NARROW_K:
    case KEST_OP_FLOAT_BITS:
    case KEST_OP_BITS_F32:
    case KEST_OP_ADD_I_NARROW_TO:
    case KEST_OP_SUB_I_NARROW_TO:
    case KEST_OP_ADD_F_TO:
    case KEST_OP_SUB_F_TO:
    case KEST_OP_ADD_F_SELF:
    case KEST_OP_ADD_F32_SELF:
    case KEST_OP_SUB_F_SELF:
    case KEST_OP_SUB_F32_SELF:
    case KEST_OP_ADD_MUL_F_SELF:
    case KEST_OP_ADD_MUL_F32_SELF:
    case KEST_OP_SUB_MUL_F_SELF:
    case KEST_OP_SUB_MUL_F32_SELF:
    case KEST_OP_ADD_F_LL:
    case KEST_OP_SUB_F_LL:
    case KEST_OP_MUL_F_LL:
    case KEST_OP_MOVE:
    case KEST_OP_LOAD_SLOTS:
    case KEST_OP_STORE_SLOTS:
    case KEST_OP_IN_RUN:
    case KEST_OP_OFFSET_ADDR:
    case KEST_OP_LOAD_AT:
    case KEST_OP_LEN:
    case KEST_OP_TEXT_LEN:
    case KEST_OP_TEXT_AT:
    case KEST_OP_TEXT_IN:
    case KEST_OP_WEIGH:
    case KEST_OP_SCRATCH:
    case KEST_OP_UNSCRATCH:
    case KEST_OP_TEXT_SLICE:
    case KEST_OP_TEXT_REST:
    case KEST_OP_TEXT_MATCHES:
    case KEST_OP_TEXT_FIND:
    case KEST_OP_HASH_I:
    case KEST_OP_HASH_F:
    case KEST_OP_HASH_T:
    case KEST_OP_HASH_VALUE:
    case KEST_OP_EQ_VALUE:
    case KEST_OP_NE_VALUE:
    case KEST_OP_GET:
    case KEST_OP_SET:
    case KEST_OP_REMOVE:
    case KEST_OP_COUNT:
    case KEST_OP_SEEK_FROM:
    case KEST_OP_SEEK_NEXT:
    case KEST_OP_STORE_REF:
    case KEST_OP_TRUE:
    case KEST_OP_FALSE:
    case KEST_OP_POP:
    case KEST_OP_POPN:
    case KEST_OP_ROTATE:
    case KEST_OP_ADD_I:
    case KEST_OP_SUB_I:
    case KEST_OP_MUL_I:
    case KEST_OP_DIV_I:
    case KEST_OP_MOD_I:
    case KEST_OP_DIV_U:
    case KEST_OP_MOD_U:
    case KEST_OP_NEG_I:
    case KEST_OP_NEG_I_NARROW:
    case KEST_OP_AND_I:
    case KEST_OP_OR_I:
    case KEST_OP_XOR_I:
    case KEST_OP_NOT_I:
    case KEST_OP_SHL:
    case KEST_OP_SHR_I:
    case KEST_OP_SHR_U:
    case KEST_OP_NARROW:
    case KEST_OP_WRAP:
    case KEST_OP_ADD_I_NARROW:
    case KEST_OP_SUB_I_NARROW:
    case KEST_OP_MUL_I_NARROW:
    case KEST_OP_I2F:
    case KEST_OP_U2F:
    case KEST_OP_F2I:
    case KEST_OP_TO_F32:
    case KEST_OP_I2F32:
    case KEST_OP_ADD_F:
    case KEST_OP_SUB_F:
    case KEST_OP_MUL_F:
    case KEST_OP_DIV_F:
    case KEST_OP_MOD_F:
    case KEST_OP_NEG_F:
    case KEST_OP_ADD_F32:
    case KEST_OP_SUB_F32:
    case KEST_OP_MUL_F32:
    case KEST_OP_DIV_F32:
    case KEST_OP_MOD_F32:
    case KEST_OP_NEG_F32:
    case KEST_OP_SIN_F:
    case KEST_OP_COS_F:
    case KEST_OP_EXACT_F:
    case KEST_OP_LT_I:
    case KEST_OP_LE_I:
    case KEST_OP_GT_I:
    case KEST_OP_GE_I:
    case KEST_OP_LT_U:
    case KEST_OP_LE_U:
    case KEST_OP_GT_U:
    case KEST_OP_GE_U:
    case KEST_OP_LT_F:
    case KEST_OP_LE_F:
    case KEST_OP_GT_F:
    case KEST_OP_GE_F:
    case KEST_OP_EQ_I:
    case KEST_OP_NE_I:
    case KEST_OP_EQ_F:
    case KEST_OP_NE_F:
    case KEST_OP_EQ_T:
    case KEST_OP_NE_T:
    case KEST_OP_LT_T:
    case KEST_OP_LE_T:
    case KEST_OP_GT_T:
    case KEST_OP_GE_T:
    case KEST_OP_NOT:
    case KEST_OP_JUMP:
    case KEST_OP_JUMP_FALSE:
    case KEST_OP_JUMP_TRUE:
    case KEST_OP_JUMP_FALSE_LT_I:
    case KEST_OP_JUMP_FALSE_LE_I:
    case KEST_OP_JUMP_FALSE_GT_I:
    case KEST_OP_JUMP_FALSE_GE_I:
    case KEST_OP_JUMP_FALSE_EQ_I:
    case KEST_OP_JUMP_FALSE_NE_I:
    case KEST_OP_JUMP_FALSE_LT_F:
    case KEST_OP_JUMP_FALSE_LE_F:
    case KEST_OP_JUMP_FALSE_GT_F:
    case KEST_OP_JUMP_FALSE_GE_F:
    case KEST_OP_JUMP_FALSE_EQ_F:
    case KEST_OP_JUMP_FALSE_NE_F:
    case KEST_OP_JUMP_TRUE_GT_F:
    case KEST_OP_STORE_K:
    case KEST_OP_ADD_K_SELF:
    case KEST_OP_SUB_K_SELF:
    case KEST_OP_JUMP_FALSE_LT_LL:
    case KEST_OP_JUMP_FALSE_LE_LL:
    case KEST_OP_JUMP_FALSE_LT_K:
    case KEST_OP_JUMP_FALSE_LE_K:
    case KEST_OP_JUMP_FALSE_GT_K:
    case KEST_OP_JUMP_FALSE_GE_K:
    case KEST_OP_JUMP_FALSE_EQ_K:
    case KEST_OP_JUMP_FALSE_NE_K:
    case KEST_OP_JUMP_FALSE_LT_C:
    case KEST_OP_JUMP_FALSE_LE_C:
    case KEST_OP_JUMP_FALSE_GT_C:
    case KEST_OP_JUMP_FALSE_GE_C:
    case KEST_OP_JUMP_FALSE_EQ_C:
    case KEST_OP_JUMP_FALSE_LT_FK:
    case KEST_OP_JUMP_FALSE_LE_FK:
    case KEST_OP_JUMP_FALSE_GT_FK:
    case KEST_OP_JUMP_FALSE_GE_FK:
    case KEST_OP_JUMP_FALSE_EQ_FK:
    case KEST_OP_JUMP_FALSE_NE_FK:
    case KEST_OP_JUMP_TRUE_LT_FK:
    case KEST_OP_JUMP_FALSE_NE_C:
    case KEST_OP_JUMP_FALSE_LE_E:
    case KEST_OP_JUMP_FALSE_GT_E:
    case KEST_OP_JUMP_FALSE_EQ_E:
    case KEST_OP_JUMP_FALSE_NE_E:
    case KEST_OP_LOOP:
    case KEST_OP_NEXT_LESS_I:
    case KEST_OP_NEXT_LESS_U:
    case KEST_OP_CALL:
    case KEST_OP_CALL_VALUE:
    case KEST_OP_CALL_HOST:
    case KEST_OP_RETURN:
    case KEST_OP_BROKEN:
    // Nothing compiles to this, so nothing this proof reads ever holds one.
    // It is here because the switch has no `default` and that is the point of
    // the switch: an instruction added to the language has to be decided
    // about here rather than let through.
    case KEST_OP_STOP:
        return false;
    }
    return false;
}

uint32_t kest_pieces_numbered(uint32_t which) {
    uint32_t many = 0;
    for (; which != 0; which &= which - 1) {
        many++;
    }
    return many;
}

const char *kest_op_stack(const KestModule *module, const KestChunk *chunk,
                          uint32_t at, uint32_t *takes, uint32_t *gives) {
    uint8_t op = chunk->code[at];
    uint32_t u[5] = {0, 0, 0, 0, 0};
    // A layout or a function this names is one there is before anything is
    // read out of it: the verifier has asked by the time it gets here, and
    // the machine that checks itself asks this before the handler's own
    // guard has had its turn.
    for (uint32_t k = 0; k < (kest_op_wide(op) - 1) / 2 && k < 5; k++) {
        u[k] = read_u16(chunk, at + 1 + 2 * k);
        if ((INSTRUCTIONS[op].is[k] == IS_LAYOUT &&
             u[k] >= module->layout_count) ||
            (INSTRUCTIONS[op].is[k] == IS_FUNCTION && u[k] >= module->count)) {
            return "names what the program has not got";
        }
    }
    // What a layout operand holds, in slots: the machine reads it as the
    // layout's width in one place and as the type's in another, and the two
    // are the same number except for a type of no slots, which the layout
    // counts as one.
#define LAID(k) ((uint32_t)module->layouts[u[k]].slots)
#define TYPED(k)                                                               \
    (module->layout_types[u[k]] == NULL                                        \
         ? UINT32_MAX                                                          \
         : (uint32_t)module->layout_types[u[k]]->slots)
    uint32_t t = 0;
    uint32_t g = 0;
    switch ((KestOp)op) {
    case KEST_OP_CONST:
    case KEST_OP_LOAD:
    case KEST_OP_TRUE:
    case KEST_OP_FALSE:
    case KEST_OP_TEXT_IN:
    case KEST_OP_MOD_I_K:
    case KEST_OP_DIV_I_K:
    case KEST_OP_ADD_I_NARROW_K:
    case KEST_OP_SUB_I_NARROW_K:
    case KEST_OP_MUL_I_NARROW_K:
    case KEST_OP_MUL_F_LL:
        g = 1;
        break;
    case KEST_OP_LOAD2:
    case KEST_OP_LOADK:
        g = 2;
        break;
    case KEST_OP_CONST_RUN:
    case KEST_OP_LOADN:
        g = u[1];
        break;
    case KEST_OP_STOREN:
        t = u[1];
        break;
    case KEST_OP_CONST_AT:
        t = 1;
        g = u[1];
        break;
    case KEST_OP_LOAD_SLOTS:
        t = 1;
        g = u[3];
        break;
    case KEST_OP_STORE_SLOTS:
        t = u[3] + 1;
        break;
    case KEST_OP_ADD_F_SELF:
    case KEST_OP_ADD_F32_SELF:
    case KEST_OP_SUB_F_SELF:
    case KEST_OP_SUB_F32_SELF:
    case KEST_OP_STORE:
    case KEST_OP_POP:
    case KEST_OP_CLEAR:
    case KEST_OP_JUMP_FALSE:
    case KEST_OP_JUMP_TRUE:
    case KEST_OP_JUMP_FALSE_LT_C:
    case KEST_OP_JUMP_FALSE_LE_C:
    case KEST_OP_JUMP_FALSE_GT_C:
    case KEST_OP_JUMP_FALSE_GE_C:
    case KEST_OP_JUMP_FALSE_EQ_C:
    case KEST_OP_JUMP_FALSE_NE_C:
        t = 1;
        break;
    case KEST_OP_POPN:
        t = u[0];
        break;
    case KEST_OP_ROTATE:
        t = u[0];
        g = u[0];
        break;
    case KEST_OP_FIELD:
        t = u[2];
        g = u[1];
        break;
    case KEST_OP_ARRAY:
        t = u[0] * LAID(1);
        g = 1;
        break;
    case KEST_OP_MAKE_ARRAY:
    case KEST_OP_FIT:
        t = 1 + LAID(0);
        g = 1;
        break;
    case KEST_OP_PUSH:
        t = 1 + LAID(0);
        break;
    case KEST_OP_PUSH_TEXT:
        t = 3;
        break;
    case KEST_OP_FIT_TEXT:
        t = 3;
        g = 1;
        break;
    case KEST_OP_ROOM:
    case KEST_OP_INDEX_TO:
    case KEST_OP_ELEM_FROM:
    case KEST_OP_ADD_I_NARROW_TO:
    case KEST_OP_SUB_I_NARROW_TO:
    case KEST_OP_ADD_F_TO:
    case KEST_OP_SUB_F_TO:
    case KEST_OP_ADD_MUL_F_SELF:
    case KEST_OP_ADD_MUL_F32_SELF:
    case KEST_OP_SUB_MUL_F_SELF:
    case KEST_OP_SUB_MUL_F32_SELF:
    case KEST_OP_JUMP_FALSE_LT_I:
    case KEST_OP_JUMP_FALSE_LE_I:
    case KEST_OP_JUMP_FALSE_GT_I:
    case KEST_OP_JUMP_FALSE_GE_I:
    case KEST_OP_JUMP_FALSE_EQ_I:
    case KEST_OP_JUMP_FALSE_NE_I:
    case KEST_OP_JUMP_FALSE_LT_F:
    case KEST_OP_JUMP_FALSE_LE_F:
    case KEST_OP_JUMP_FALSE_GT_F:
    case KEST_OP_JUMP_FALSE_GE_F:
    case KEST_OP_JUMP_FALSE_EQ_F:
    case KEST_OP_JUMP_FALSE_NE_F:
    case KEST_OP_JUMP_TRUE_GT_F:
        t = 2;
        break;
    case KEST_OP_INDEX:
    case KEST_OP_TAKE:
        t = 2;
        g = LAID(0);
        break;
    case KEST_OP_ELEM_AT:
        t = 2;
        g = LAID(1);
        break;
    case KEST_OP_INDEX_LL:
    case KEST_OP_INDEX_LL_W:
    case KEST_OP_INDEX_LL_T:
        g = LAID(2);
        break;
    case KEST_OP_INDEX_L:
        t = 1;
        g = LAID(1);
        break;
    case KEST_OP_INDEX_LLL:
    case KEST_OP_INDEX_LLL_S:
        g = LAID(4);
        break;
    case KEST_OP_POP_LAST:
        t = 1;
        g = LAID(0) + 1;
        break;
    case KEST_OP_ELEM_ADDR:
    case KEST_OP_OFFSET_ADDR:
    case KEST_OP_REMOVE:
    case KEST_OP_STORE_REF:
    case KEST_OP_ADD_I:
    case KEST_OP_SUB_I:
    case KEST_OP_MUL_I:
    case KEST_OP_DIV_I:
    case KEST_OP_MOD_I:
    case KEST_OP_DIV_U:
    case KEST_OP_MOD_U:
    case KEST_OP_AND_I:
    case KEST_OP_OR_I:
    case KEST_OP_XOR_I:
    case KEST_OP_SHL:
    case KEST_OP_SHR_I:
    case KEST_OP_SHR_U:
    case KEST_OP_ADD_I_NARROW:
    case KEST_OP_SUB_I_NARROW:
    case KEST_OP_MUL_I_NARROW:
    case KEST_OP_ADD_F:
    case KEST_OP_SUB_F:
    case KEST_OP_MUL_F:
    case KEST_OP_DIV_F:
    case KEST_OP_MOD_F:
    case KEST_OP_ADD_F32:
    case KEST_OP_SUB_F32:
    case KEST_OP_MUL_F32:
    case KEST_OP_DIV_F32:
    case KEST_OP_MOD_F32:
    case KEST_OP_LT_I:
    case KEST_OP_LE_I:
    case KEST_OP_GT_I:
    case KEST_OP_GE_I:
    case KEST_OP_LT_U:
    case KEST_OP_LE_U:
    case KEST_OP_GT_U:
    case KEST_OP_GE_U:
    case KEST_OP_LT_F:
    case KEST_OP_LE_F:
    case KEST_OP_GT_F:
    case KEST_OP_GE_F:
    case KEST_OP_EQ_I:
    case KEST_OP_NE_I:
    case KEST_OP_EQ_F:
    case KEST_OP_NE_F:
    case KEST_OP_HASH_T:
    case KEST_OP_TEXT_LEN:
        t = 2;
        g = 1;
        break;
    case KEST_OP_LOAD_AT:
        t = 1;
        g = LAID(1);
        break;
    case KEST_OP_LOAD_ELEM:
        t = 2;
        g = 2 + LAID(1);
        break;
    case KEST_OP_STORE_ELEM:
        t = 2 + LAID(1);
        break;
    case KEST_OP_STORE_ELEM_LL:
        t = LAID(1);
        break;
    case KEST_OP_STORE_ELEM_LL_W:
        t = LAID(0);
        break;
    case KEST_OP_LOAD_ELEM_RUN:
        t = 3;
        g = 3 + LAID(1);
        break;
    case KEST_OP_STORE_ELEM_RUN:
        t = 3 + LAID(1);
        break;
    case KEST_OP_LEN:
    case KEST_OP_COUNT:
    case KEST_OP_HASH_I:
    case KEST_OP_HASH_F:
    case KEST_OP_NEW_STORE:
    case KEST_OP_NEG_I:
    case KEST_OP_NEG_I_NARROW:
    case KEST_OP_NOT_I:
    case KEST_OP_NARROW:
    case KEST_OP_WRAP:
    case KEST_OP_IN_RUN:
    case KEST_OP_I2F:
    case KEST_OP_U2F:
    case KEST_OP_F2I:
    case KEST_OP_TO_F32:
    case KEST_OP_I2F32:
    case KEST_OP_NEG_F:
    case KEST_OP_NEG_F32:
    case KEST_OP_SIN_F:
    case KEST_OP_COS_F:
    case KEST_OP_EXACT_F:
    case KEST_OP_NOT:
    case KEST_OP_MOD_I_C:
    case KEST_OP_DIV_I_C:
    case KEST_OP_ADD_I_NARROW_C:
    case KEST_OP_SUB_I_NARROW_C:
    case KEST_OP_MUL_I_NARROW_C:
    case KEST_OP_FLOAT_BITS:
    case KEST_OP_BITS_F32:
        t = 1;
        g = 1;
        break;
    case KEST_OP_TEXT_AT:
        t = 3;
        g = 1;
        break;
    case KEST_OP_TEXT_SLICE:
        t = 4;
        g = 2;
        break;
    case KEST_OP_TEXT_REST:
        t = 3;
        g = 2;
        break;
    case KEST_OP_TEXT_MATCHES:
        t = 5;
        g = 1;
        break;
    case KEST_OP_TEXT_FIND:
        t = 5;
        g = 2;
        break;
    case KEST_OP_TEXT_I:
    case KEST_OP_TEXT_U:
    case KEST_OP_TEXT_F:
    case KEST_OP_TEXT_F32:
    case KEST_OP_TEXT_B:
    case KEST_OP_TEXT_FROM:
        t = 1;
        g = 2;
        break;
    case KEST_OP_TEXT_FLAGS:
    case KEST_OP_TEXT_VALUE:
        t = TYPED(0);
        g = 2;
        break;
    case KEST_OP_CONCAT:
        t = 2 * u[0];
        g = 2;
        break;
    case KEST_OP_CONCAT_I:
        if (u[0] > KEST_NUMBERED_MOST || (u[1] >> u[0]) != 0) {
            return "joins more pieces than it can say which are numbers, or "
                   "says one past the last is";
        }
        t = 2 * u[0] - kest_pieces_numbered(u[1]);
        g = 2;
        break;
    case KEST_OP_HASH_VALUE:
        t = TYPED(0);
        g = 1;
        break;
    case KEST_OP_EQ_VALUE:
    case KEST_OP_NE_VALUE:
        t = TYPED(0) == UINT32_MAX ? UINT32_MAX : 2 * TYPED(0);
        g = 1;
        break;
    case KEST_OP_EQ_T:
    case KEST_OP_NE_T:
    case KEST_OP_LT_T:
    case KEST_OP_LE_T:
    case KEST_OP_GT_T:
    case KEST_OP_GE_T:
        t = 4;
        g = 1;
        break;
    case KEST_OP_ADD:
        t = u[0] + 1;
        g = 1;
        break;
    case KEST_OP_GET:
        t = 2;
        g = u[0] + 1;
        break;
    case KEST_OP_SET:
        t = u[0] + 2;
        g = 1;
        break;
    case KEST_OP_SEEK_FROM:
    case KEST_OP_SEEK_NEXT:
    case KEST_OP_JUMP:
    case KEST_OP_STORE_K:
    case KEST_OP_ADD_K_SELF:
    case KEST_OP_SUB_K_SELF:
    case KEST_OP_JUMP_FALSE_LT_LL:
    case KEST_OP_JUMP_FALSE_LE_LL:
    case KEST_OP_JUMP_FALSE_LT_K:
    case KEST_OP_JUMP_FALSE_LE_K:
    case KEST_OP_JUMP_FALSE_GT_K:
    case KEST_OP_JUMP_FALSE_GE_K:
    case KEST_OP_JUMP_FALSE_EQ_K:
    case KEST_OP_JUMP_FALSE_NE_K:
    case KEST_OP_JUMP_FALSE_LT_FK:
    case KEST_OP_JUMP_FALSE_LE_FK:
    case KEST_OP_JUMP_FALSE_GT_FK:
    case KEST_OP_JUMP_FALSE_GE_FK:
    case KEST_OP_JUMP_FALSE_EQ_FK:
    case KEST_OP_JUMP_FALSE_NE_FK:
    case KEST_OP_JUMP_TRUE_LT_FK:
    case KEST_OP_ADD_F_LL:
    case KEST_OP_SUB_F_LL:
    case KEST_OP_MOVE:
    case KEST_OP_INDEX_TO_LL:
    case KEST_OP_INDEX_TO_LL_W:
    case KEST_OP_ELEM_FROM_LL:
    case KEST_OP_ELEM_FROM_LL_W:
    case KEST_OP_JUMP_FALSE_LE_E:
    case KEST_OP_JUMP_FALSE_GT_E:
    case KEST_OP_JUMP_FALSE_EQ_E:
    case KEST_OP_JUMP_FALSE_NE_E:
    case KEST_OP_LOOP:
    case KEST_OP_NEXT_LESS_I:
    case KEST_OP_NEXT_LESS_U:
    case KEST_OP_WEIGH:
    case KEST_OP_SCRATCH:
    case KEST_OP_UNSCRATCH:
    case KEST_OP_BROKEN:
    case KEST_OP_STOP:
        break;
    case KEST_OP_CALL: {
        // What a call leaves is what the body it enters gives back, which is
        // held to its declaration at every `return` it reaches; what it takes
        // is held here, because the machine starts the callee's frame that
        // many slots down and a frame that starts anywhere else reads the
        // caller's values as its own arguments.
        const KestChunk *callee = module->functions[u[0]];
        if (u[1] != callee->param_slots) {
            return "hands a function other than what it takes";
        }
        t = u[1];
        g = callee->result_slots;
        break;
    }
    case KEST_OP_CALL_VALUE:
        // The function is a number only a run can know, so the machine holds
        // the one it finds to taking and giving what this says.
        t = u[0] + 1;
        g = u[1];
        break;
    case KEST_OP_CALL_HOST: {
        // Held to the door's declaration for the reason a call is held to
        // its callee's: the host is handed that many slots from the top, and
        // a count that differs hands it the caller's values as arguments, or
        // leaves what it gives where the caller does not look.
        const KestExtern *door = &module->externs[u[0]];
        uint32_t takes_slots = 0;
        for (uint32_t p = 0; p < door->takes_count; p++) {
            takes_slots += module->layouts[door->takes[p]].slots;
        }
        uint32_t gives_slots =
            door->gives_value ? module->layouts[door->gives].slots : 0;
        if (u[1] != takes_slots || u[2] != gives_slots) {
            return "hands a door other than what it takes or gives";
        }
        t = u[1];
        g = u[2];
        break;
    }
    case KEST_OP_RETURN:
        t = u[0];
        break;
    }
#undef LAID
#undef TYPED
    if (t == UINT32_MAX) {
        return "reads a value of a layout with no type";
    }
    *takes = t;
    *gives = g;
    return NULL;
}

uint32_t kest_op_moves(const KestModule *module, const KestChunk *chunk,
                       uint32_t at) {
    uint32_t moved = 0;
    uint32_t gives = 0;
    switch ((KestOp)chunk->code[at]) {
    // What these take and give stays where it is, or is only let go.
    case KEST_OP_POPN:
    case KEST_OP_CALL:
    case KEST_OP_CALL_VALUE:
    // And these pay for the slots with the texts in them.
    case KEST_OP_EQ_T:
    case KEST_OP_NE_T:
    case KEST_OP_EQ_VALUE:
    case KEST_OP_NE_VALUE:
    case KEST_OP_HASH_VALUE:
    case KEST_OP_TEXT_VALUE:
        return 0;
    // An element that goes into the body's own slots and past the stack.
    case KEST_OP_INDEX_TO:
    case KEST_OP_INDEX_TO_LL:
    case KEST_OP_INDEX_TO_LL_W:
    case KEST_OP_ELEM_FROM_LL_W:
        return module->layouts[kest_chunk_u16(chunk, at + 1)].slots;
    case KEST_OP_ELEM_FROM:
    case KEST_OP_ELEM_FROM_LL:
        return module->layouts[kest_chunk_u16(chunk, at + 3)].slots;
    // What these take says where the element is, and stays under it.
    case KEST_OP_LOAD_ELEM:
    case KEST_OP_LOAD_ELEM_RUN:
        return kest_op_stack(module, chunk, at, &gives, &moved) != NULL
                   ? 0
                   : moved - gives;
    default:
        if (kest_op_stack(module, chunk, at, &moved, &gives) != NULL) {
            return 0;
        }
        return moved > gives ? moved : gives;
    }
}

bool kest_module_needs(const KestModule *module, KestArena *arena, int32_t only,
                       uint32_t *stack_slots, uint32_t *call_depth,
                       uint32_t *from_host_slots, uint32_t *from_host_frames,
                       KestNoLeast *reasons, KestReason *why) {
    why->reach = KEST_REACH_KNOWN;
    why->where = NULL;
    if (from_host_slots != NULL) {
        *from_host_slots = 0;
    }
    if (from_host_frames != NULL) {
        *from_host_frames = 0;
    }
    if (module->count == 0) {
        *stack_slots = 0;
        *call_depth = 0;
        return true;
    }
    size_t places = (size_t)module->count + 1;
    uint8_t *state = kest_arena_alloc(arena, places, 1);
    uint32_t *depth = KEST_ARENA_ARRAY(arena, uint32_t, module->count);
    uint32_t *slots = KEST_ARENA_ARRAY(arena, uint32_t, module->count);
    uint32_t *host_depth = KEST_ARENA_ARRAY(arena, uint32_t, module->count);
    uint32_t *host_slots = KEST_ARENA_ARRAY(arena, uint32_t, module->count);
    uint32_t *host_from = KEST_ARENA_ARRAY(arena, uint32_t, module->count);
    Within *within = KEST_ARENA_ARRAY(arena, Within, places);
    if (state == NULL || depth == NULL || slots == NULL || host_depth == NULL ||
        host_slots == NULL || host_from == NULL || within == NULL) {
        // Not that there is no answer: a host that frees something and asks
        // again may be told one, and a host told nothing was asked would not
        // know to.
        why->reach = KEST_REACH_NO_ROOM;
        return false;
    }
    memset(state, 0, places);
    bool valued = false;
    for (uint32_t i = 0; i < module->count && !valued; i++) {
        valued = ever_a_value(module, i);
    }
    Sums through = {0};
    KestNoLeast no_value = {0};
    const Measuring measuring = {
        .module = module,
        .state = state,
        .depth = depth,
        .slots = slots,
        .host_depth = host_depth,
        .host_slots = host_slots,
        .host_from = host_from,
        .reasons = reasons,
        .why = why,
        .through = &through,
        .no_value = &no_value,
        .valued = valued,
        .within = within,
    };

    // A host may call anything the program defines, so the answer is the worst
    // of them -- unless a host says which one it calls, and then the answer is
    // that one and what it reaches. A host that knows is not made to pay for
    // what it will never call.
    uint32_t worst_depth = 0;
    uint32_t worst_slots = 0;
    uint32_t worst_host_depth = 0;
    uint32_t worst_host_slots = 0;
    // None yet, which is not told by the slots: a body that reaches the host
    // may need no slot.
    uint32_t started_at = module->count;
    uint32_t from = only < 0 ? 0 : (uint32_t)only;
    uint32_t until = only < 0 ? module->count : from + 1;
    if (from >= module->count) {
        why->reach = KEST_REACH_NO_NAME;
        return false;
    }
    // The first function with no answer is the one the program is told about,
    // and it is not the only one there is: a caller of it has no answer
    // either, and a walk that stopped at the first would leave every other one
    // looking as if it had been worked out. So when somebody wants them all,
    // the walk carries on and the first reason is kept.
    bool answered = true;
    KestReason first = {KEST_REACH_KNOWN, NULL};
    for (uint32_t i = from; i < until; i++) {
        if (!measure_chunk(&measuring, i)) {
            if (answered) {
                first = *why;
                answered = false;
            }
            if (reasons == NULL) {
                return false;
            }
            continue;
        }
        if (depth[i] > worst_depth) {
            worst_depth = depth[i];
        }
        if (slots[i] > worst_slots) {
            worst_slots = slots[i];
        }
        if (host_depth[i] > worst_host_depth) {
            worst_host_depth = host_depth[i];
        }
        if (host_depth[i] > 0 &&
            (started_at == module->count || host_slots[i] > worst_host_slots)) {
            worst_host_slots = host_slots[i];
            started_at = host_from[i];
        }
    }
    // And what each of them needs on its own, which the walk above worked out
    // for every function it reached: a host that calls one function is sized
    // for that one rather than for the worst there is, and it does not have to
    // ask about it by name to be told.
    if (reasons != NULL) {
        for (uint32_t i = 0; i < module->count; i++) {
            if (state[i] == 2) {
                reasons[i].slots = slots[i];
                reasons[i].frames = depth[i];
            }
        }
    }
    if (!answered) {
        *why = first;
        return false;
    }
    *stack_slots = worst_slots;
    *call_depth = worst_depth;
    if (from_host_slots != NULL) {
        *from_host_slots = worst_host_slots;
        // And the function it is in, in the field that says which function an
        // answer is about. A host reads the number to size a machine; the name
        // is what it would have to shorten to make the number smaller, and
        // nothing said it.
        if (started_at < module->count) {
            why->where = module->functions[started_at]->name;
        }
    }
    if (from_host_frames != NULL) {
        *from_host_frames = worst_host_depth;
    }
    return true;
}

// Prints one instruction and says where the next one starts. What it prints is
// its own business; how far it moves is `kest_op_width` and nothing else.
static uint32_t disassemble_one(const KestModule *module,
                                const KestChunk *chunk, uint32_t offset,
                                FILE *out) {
    uint8_t op = chunk->code[offset];
    const Instruction *instruction = &INSTRUCTIONS[op];
    // Wide enough for the longest name there is, so a number after one never
    // runs into it.
    // A name as wide as the column still has a space after it.
    fprintf(out, "  %04u  %-16s%s", offset, instruction->name,
            strlen(instruction->name) >= 16 ? " " : "");

    switch ((Operands)instruction->shape) {
    case NONE:
        fputc('\n', out);
        break;
    case U16: {
        uint16_t operand = read_u16(chunk, offset + 1);
        if (op == KEST_OP_CONST) {
            KestValue value = chunk->constants[operand];
            switch ((KestConstClass)chunk->constant_classes[operand]) {
            case KEST_CONST_FLOAT: {
                char number[64];
                kest_real_write(number, sizeof(number), 'g', -1, value.real);
                fprintf(out, "%u  ; %s\n", operand, number);
                break;
            }
            case KEST_CONST_TEXT:
                fprintf(out, "%u  ; \"%s\"\n", operand, value.text);
                break;
            case KEST_CONST_FN:
                if (module != NULL && value.integer >= 0 &&
                    (uint64_t)value.integer < module->count) {
                    fprintf(out, "%u  ; fn %s\n", operand,
                            module->functions[value.integer]->name);
                    break;
                }
                fprintf(out, "%u  ; fn %lld\n", operand,
                        (long long)value.integer);
                break;
            case KEST_CONST_INT:
                fprintf(out, "%u  ; %lld\n", operand, (long long)value.integer);
                break;
            }
        } else {
            fprintf(out, "%u\n", operand);
        }
        break;
    }
    case U16_U16:
        // The name of what a call reaches, beside the number that reaches it.
        // Every other instruction that names something says what it named --
        // a constant prints its value -- and this one printed an index into a
        // list a reader would have to count. What calls what is the one thing
        // the emitted code already knows and nobody could read.
        if (op == KEST_OP_CALL && module != NULL &&
            read_u16(chunk, offset + 1) < module->count) {
            fprintf(out, "%u  %u  ; %s\n", read_u16(chunk, offset + 1),
                    read_u16(chunk, offset + 3),
                    module->functions[read_u16(chunk, offset + 1)]->name);
            break;
        }
        fprintf(out, "%u  %u\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3));
        break;
    case U16_U16_U16:
        fprintf(out, "+%u  %u of %u\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3), read_u16(chunk, offset + 5));
        break;
    case JUMP:
        fprintf(out, "%u  -> %u\n", read_u16(chunk, offset + 1),
                offset + 3 + read_u16(chunk, offset + 1));
        break;
    case BACK:
        fprintf(out, "%u  -> %u\n", read_u16(chunk, offset + 1),
                offset + 3 - read_u16(chunk, offset + 1));
        break;
    case WALK:
        fprintf(out, "%u  < %u  -> %u\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3),
                offset + 7 - read_u16(chunk, offset + 5));
        break;
    case FIND:
        fprintf(out, "%u  %u  -> %u\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3),
                offset + 7 + read_u16(chunk, offset + 5));
        break;
    case FIND_BACK:
        fprintf(out, "%u  %u  -> %u\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3),
                offset + 7 - read_u16(chunk, offset + 5));
        break;
    case WEIGH:
        fprintf(out, "%u  -> %u\n", read_u16(chunk, offset + 1),
                offset + 5 + read_u16(chunk, offset + 3));
        break;
    case U16_X4:
        // The slots of a run read as `const.at` reads the constants of one,
        // with how many of each when that is not all of it.
        if (op == KEST_OP_LOAD_SLOTS || op == KEST_OP_STORE_SLOTS) {
            fprintf(out, "+%u  %u of %u", read_u16(chunk, offset + 1),
                    read_u16(chunk, offset + 3), read_u16(chunk, offset + 5));
            if (read_u16(chunk, offset + 7) != read_u16(chunk, offset + 3)) {
                fprintf(out, "  %u of each", read_u16(chunk, offset + 7));
            }
            fprintf(out, "\n");
            break;
        }
        fprintf(out, "%u  %u  %u[%u]\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3), read_u16(chunk, offset + 5),
                read_u16(chunk, offset + 7));
        break;
    case U16_X5:
        fprintf(out, "+%u  %u  %u  %u[%u]\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3), read_u16(chunk, offset + 5),
                read_u16(chunk, offset + 7), read_u16(chunk, offset + 9));
        break;
    case WEIGH_ELEMENT:
        fprintf(out, "%u  %u  %u  %u  -> %u\n", read_u16(chunk, offset + 1),
                read_u16(chunk, offset + 3), read_u16(chunk, offset + 5),
                read_u16(chunk, offset + 7),
                offset + 11 + read_u16(chunk, offset + 9));
        break;
    }
    return offset + kest_op_wide(op);
}

static const char *const SCALARS[] = {
    "i8",      "i16",    "i32",     "i64",     "u8",      "u16", "u32",  "u64",
    "f32",     "f64",    "word",    "text",    "payload", "tag", "held", "bool",
    "nothing", "flags8", "flags16", "flags32", "flags64", "fn",  "ref"};

// A reason built where it is kept, because it names the type the word did not
// fit in.
static const char *reason_of(KestArena *arena, const char *format, ...) {
    va_list args;
    va_list again;
    va_start(args, format);
    va_copy(again, args);
    int room = vsnprintf(NULL, 0, format, args);
    va_end(args);
    char *out = room < 0 ? NULL : kest_arena_alloc(arena, (size_t)room + 1, 1);
    if (out != NULL) {
        vsnprintf(out, (size_t)room + 1, format, again);
    }
    va_end(again);
    return out == NULL ? "does not fit" : out;
}

// The ends of a whole number of that width and sign. `u64` is cut short at
// what a signed read can carry, which is the widest thing the shell can hand
// over anyway.
// What reading a whole number came to.
typedef enum {
    WHOLE_READ,
    WHOLE_NOT,
    WHOLE_PAST_64,
} WholeRead;

// A whole number as the language writes one: decimal digits, or `0x` and
// hexadecimal ones, with a `-` in front for a negative one, and its size
// apart from the sign in `magnitude`. `strtoll` read `010` as eight, took a
// `+` and spaces the language does not write, and nothing past 2^63, so a
// `u64` could not be handed most of what it holds.
static WholeRead whole_written(const char *text, bool *negative,
                               uint64_t *magnitude) {
    *negative = text[0] == '-';
    const char *at = *negative ? text + 1 : text;
    bool hex = at[0] == '0' && (at[1] == 'x' || at[1] == 'X');
    if (hex) {
        at += 2;
    }
    if (*at == '\0') {
        return WHOLE_NOT;
    }
    uint64_t base = hex ? 16 : 10;
    uint64_t value = 0;
    bool past = false;
    for (; *at != '\0'; at++) {
        uint64_t digit = 0;
        if (*at >= '0' && *at <= '9') {
            digit = (uint64_t)(*at - '0');
        } else if (hex && *at >= 'a' && *at <= 'f') {
            digit = (uint64_t)(*at - 'a' + 10);
        } else if (hex && *at >= 'A' && *at <= 'F') {
            digit = (uint64_t)(*at - 'A' + 10);
        } else {
            return WHOLE_NOT;
        }
        if (value > (UINT64_MAX - digit) / base) {
            past = true;
        } else {
            value = value * base + digit;
        }
    }
    *magnitude = value;
    return past ? WHOLE_PAST_64 : WHOLE_READ;
}

// Whether a number of this size and sign is one the type holds.
static bool whole_fits(const KestType *type, bool negative,
                       uint64_t magnitude) {
    uint32_t width = type->width >= 64 ? 64 : type->width;
    if (!type->is_signed) {
        uint64_t most = width == 64 ? UINT64_MAX : ((uint64_t)1 << width) - 1;
        return magnitude <= most && (!negative || magnitude == 0);
    }
    uint64_t most = ((uint64_t)1 << (width - 1)) - 1;
    return magnitude <= (negative ? most + 1 : most);
}

bool kest_value_read(KestArena *arena, const char *text, const KestType *type,
                     KestValue *into, const char **why) {
    char *end = NULL;
    switch (type->tag) {
    case KEST_T_INT: {
        bool negative = false;
        uint64_t magnitude = 0;
        WholeRead read = whole_written(text, &negative, &magnitude);
        if (read == WHOLE_NOT) {
            *why = "is not a number";
            return false;
        }
        // A number the machine cannot carry, and one it can carry and the
        // type cannot hold. Both were taken before, and what the program got
        // was a number nobody typed.
        if (read == WHOLE_PAST_64 || !whole_fits(type, negative, magnitude)) {
            *why = reason_of(arena, "does not fit in `%s`",
                             kest_type_name(arena, type));
            return false;
        }
        // A negative one as its two's complement, worked out without passing
        // through a number `int64_t` cannot hold; a `u64` past 2^63 is the
        // same bits the machine keeps it as.
        into->integer = negative && magnitude > 0
                            ? -(int64_t)(magnitude - 1) - 1
                            : (int64_t)magnitude;
        return true;
    }
    case KEST_T_FLOAT: {
        errno = 0;
        double value = kest_real_read(text, &end, type->width == 32);
        if (end == text || *end != '\0') {
            *why = "is not a number";
            return false;
        }
        if (errno == ERANGE) {
            *why = reason_of(arena, "does not fit in `%s`",
                             kest_type_name(arena, type));
            return false;
        }
        into->real = value;
        return true;
    }
    case KEST_T_BOOL:
        if (strcmp(text, "true") == 0 || strcmp(text, "false") == 0) {
            into->integer = strcmp(text, "true") == 0;
            return true;
        }
        *why = "is not `true` or `false`";
        return false;
    case KEST_T_TEXT:
        into->text = text;
        return true;
    default:
        *why = "cannot be written as a word";
        return false;
    }
}

const char *kest_scalar_name(uint8_t kind) {
    // One list, so a message about what a slot holds and a walk that prints a
    // layout cannot come to call the same thing two names.
    return kind < sizeof(SCALARS) / sizeof(SCALARS[0]) ? SCALARS[kind]
                                                       : "something else";
}

_Static_assert(sizeof(SCALARS) / sizeof(SCALARS[0]) == KEST_L_REF + 1,
               "every scalar a layout holds has a name and nothing else does");

// What a reason there is no least is called, which the JSON and the words a
// listing prints are the same list of: a reason added to `KestReach` is caught
// here rather than printed as whatever the last one fell through to.
const char *kest_reach_name(KestReach reach) {
    switch (reach) {
    case KEST_REACH_KNOWN:
        return "worked out";
    case KEST_REACH_ITSELF:
        return "reaches itself";
    case KEST_REACH_VALUE:
        return "calls through a value";
    case KEST_REACH_NO_NAME:
        return "no function of that name";
    case KEST_REACH_NO_ROOM:
        return "no room to work it out";
    case KEST_REACH_UNASKED:
        return "not worked out";
    }
    // Not reached while those are the reasons there are, and the switch above
    // is what holds them to being all of them.
    return "not worked out";
}

bool kest_module_needs_json(const KestModule *module, int32_t only, FILE *out) {
    uint32_t stack = 0;
    uint32_t deep = 0;
    KestReason why = {KEST_REACH_UNASKED, NULL};
    if (kest_module_needs(module, module->arena, only, &stack, &deep, NULL,
                          NULL, NULL, &why)) {
        fprintf(out, "\"slots\":%u,\"frames\":%u", stack, deep);
        return true;
    }
    fputs("\"slots\":null,\"frames\":null,\"why\":", out);
    kest_json_text(kest_reach_name(why.reach), out);
    fputs(",\"where\":", out);
    if (why.where == NULL) {
        fputs("null", out);
    } else {
        kest_json_text(why.where, out);
    }
    return why.reach != KEST_REACH_NO_ROOM;
}

// The fold is `kest_mark_bytes`, which is the one arithmetic every mark here is
// made of; these are what a module is folded in terms of.
static void fold(uint64_t *mark, const void *bytes, size_t length) {
    *mark = kest_mark_bytes(*mark, bytes, length);
}

static void fold_text(uint64_t *mark, const char *text) {
    fold(mark, text == NULL ? "" : text, text == NULL ? 1 : strlen(text) + 1);
}

static void fold_number(uint64_t *mark, uint64_t value, unsigned bytes) {
    *mark = kest_mark_number(*mark, value, bytes);
}

uint64_t kest_layout_mark(const KestLayout *handed) {
    // A layout a host made rather than was handed says nowhere it lives: a
    // mark of nothing, as for no layout at all.
    const KestLaid *layout = laid_of(handed);
    if (layout == NULL) {
        return 0;
    }
    uint64_t mark = KEST_MARK_START;
    fold_number(&mark, layout->size, 2);
    fold_number(&mark, layout->align, 2);
    // How many slots it is, which is not how many pieces it has: a piece of
    // text is one piece and two slots, and a host filling a frame is told the
    // second.
    fold_number(&mark, layout->slots, 2);
    fold_number(&mark, layout->tagged, 1);
    for (uint16_t p = 0; p < layout->count; p++) {
        fold_number(&mark, layout->pieces[p].offset, 2);
        fold_number(&mark, layout->pieces[p].kind, 1);
        // The name is part of the shape for the question this answers: a field
        // somebody renamed is a field a save format has to be told about, and
        // a number that stayed the same would be the host told nothing.
        fold_text(&mark, layout->pieces[p].name);
        // And which cases a tag can name, in the order they are numbered. A
        // tag is a number and the number is the case's place, so a case put in
        // the middle of an enum renumbers every case after it: a world saved
        // before it reads back with each of those meaning the one below. The
        // size does not move, the pieces do not move and nothing else here
        // moved either, so until this was folded the mark said nothing had
        // changed.
        if (layout->pieces[p].kind == KEST_L_TAG) {
            for (int32_t tag = 0;; tag++) {
                const char *named = kest_case_of(handed, p, tag, NULL, NULL);
                if (named == NULL) {
                    fold_number(&mark, (uint64_t)tag, 2);
                    break;
                }
                fold_text(&mark, named);
            }
            continue;
        }
        // And which bits a set of named ones has, in the order they are
        // declared. A bit is one shifted by its place in the list, so a bit
        // put in the middle doubles every bit after it -- and the width, the
        // size, the alignment and every piece stay exactly where they were,
        // which is the same shape of silence as a case put in the middle of
        // an enum.
        if (layout->pieces[p].kind < KEST_L_FLAGS8 ||
            layout->pieces[p].kind > KEST_L_FLAGS64) {
            continue;
        }
        uint16_t walked = 0;
        const KestType *set =
            named_at(layout->type, p, &walked, (uint8_t)KEST_T_FLAGS);
        if (set == NULL) {
            continue;
        }
        for (uint32_t bit = 0; bit < set->case_count; bit++) {
            fold_text(&mark, set->cases[bit].name);
        }
        fold_number(&mark, set->case_count, 2);
    }
    return mark;
}

// How many bytes a text constant is. Text is two constants -- the bytes and
// how many -- so the count is the one after it, and what a mark is taken over
// is that many bytes rather than as far as the first nought, which is a byte
// text may hold. Two pieces of text that are the same up
// to a nought and differ after it are two programs, and a mark that could not
// tell them apart is a reload that says nothing moved.
static size_t text_constant_length(const KestChunk *chunk, uint32_t which,
                                   const char *bytes) {
    if (bytes == NULL) {
        return 0;
    }
    if (which + 1 < chunk->constant_count) {
        return (size_t)chunk->constants[which + 1].integer;
    }
    return strlen(bytes);
}

// The bytes of a text constant, folded over as many as there are. A constant
// with no bytes at all is folded as the empty one, so that a chunk which has
// one and a chunk which does not are two chunks.
static void fold_text_bytes(uint64_t *mark, const char *bytes, size_t length) {
    fold(mark, bytes == NULL ? "" : bytes, bytes == NULL ? 1 : length);
}

static uint64_t body_mark(const KestChunk *chunk) {
    uint64_t mark = KEST_MARK_START;
    fold(&mark, chunk->code, chunk->code_count);
    for (uint32_t which = 0; which < chunk->constant_count; which++) {
        fold_number(&mark, chunk->constant_classes[which], 1);
        if (chunk->constant_classes[which] == KEST_CONST_TEXT) {
            fold_text_bytes(&mark, chunk->constants[which].text,
                            text_constant_length(chunk, which,
                                                 chunk->constants[which].text));
        } else {
            fold_number(&mark, (uint64_t)chunk->constants[which].integer, 8);
        }
    }
    return mark;
}

uint64_t kest_module_mark(const KestModule *module) {
    if (module == NULL) {
        return 0;
    }
    // What the machine will run, and nothing about where it was written. The
    // instructions, the constants, the shapes crossing the boundary, the names
    // a host looks up and the promises it is held to -- but not the spans, not
    // the origins and not the file, because a program with a comment added is
    // the same program to run and a host caching what it compiled would
    // otherwise throw it away for a reformat. What that costs a reader is that
    // two programs with one mark may say different places when they fail, and
    // the reference says so.
    uint64_t mark = KEST_MARK_START;
    fold_text(&mark, module->alias);
    for (uint32_t at = 0; at < module->count; at++) {
        const KestChunk *chunk = module->functions[at];
        fold_text(&mark, chunk->name);
        fold(&mark, chunk->code, chunk->code_count);
        for (uint32_t which = 0; which < chunk->constant_count; which++) {
            fold_number(&mark, chunk->constant_classes[which], 1);
            if (chunk->constant_classes[which] == KEST_CONST_TEXT) {
                fold_text_bytes(
                    &mark, chunk->constants[which].text,
                    text_constant_length(chunk, which,
                                         chunk->constants[which].text));
            } else {
                fold_number(&mark, (uint64_t)chunk->constants[which].integer,
                            8);
            }
        }
        for (uint16_t which = 0; which < chunk->takes_count; which++) {
            fold_number(&mark, chunk->takes[which], 2);
        }
        fold_number(&mark, chunk->gives, 2);
        fold_number(&mark, chunk->param_slots, 2);
        fold_number(&mark, chunk->result_slots, 2);
        fold_number(&mark, chunk->slot_count, 2);
        fold_number(&mark, chunk->stack_needed, 2);
        fold_number(&mark, chunk->returns_value, 1);
        fold_number(&mark, chunk->no_alloc, 1);
        fold_number(&mark, chunk->no_host, 1);
        fold_number(&mark, chunk->deterministic, 1);
    }
    for (uint32_t at = 0; at < module->extern_count; at++) {
        const KestExtern *host = &module->externs[at];
        fold_text(&mark, host->name);
        for (uint16_t which = 0; which < host->takes_count; which++) {
            fold_number(&mark, host->takes[which], 2);
        }
        fold_number(&mark, host->gives, 2);
        fold_number(&mark, host->gives_value, 1);
        fold_number(&mark, host->promises, 1);
        fold_number(&mark, host->deterministic, 1);
    }
    for (uint32_t at = 0; at < module->layout_count; at++) {
        const KestLaid *shape = &module->layouts[at];
        fold_number(&mark, shape->size, 2);
        fold_number(&mark, shape->align, 2);
        // How wide it is in slots, which is not how many pieces it has: a
        // piece of text is one piece and two slots. A host filling a frame is
        // told the second, so a build where that moved is a build a host has
        // to be told about.
        fold_number(&mark, shape->slots, 2);
        fold_number(&mark, shape->tagged, 1);
        for (uint16_t piece = 0; piece < shape->count; piece++) {
            fold_number(&mark, shape->pieces[piece].offset, 2);
            fold_number(&mark, shape->pieces[piece].kind, 1);
        }
    }
    return mark;
}

uint64_t kest_module_text_mark(const KestModule *module) {
    if (module == NULL) {
        return 0;
    }
    uint64_t mark = kest_module_mark(module);
    for (uint32_t at = 0; at < module->count; at++) {
        const KestSource *source = module->functions[at]->source;
        fold_number(&mark, source == NULL ? 0 : source->mark, 8);
    }
    return mark;
}

bool kest_module_disassemble_json(const KestModule *module,
                                  const char *const *entries, FILE *out) {
    bool whole = true;
    fputs("\"layouts\":[", out);
    for (uint32_t i = 0; i < module->layout_count; i++) {
        const KestLaid *layout = &module->layouts[i];
        // `tagged` is what the C side of this carries and the JSON did not:
        // a host reading pieces has to know whether they are pieces it may
        // walk or a payload it has to switch on.
        fprintf(out, "%s{\"bytes\":%u,\"align\":%u,\"tagged\":%s,\"of\":",
                i == 0 ? "" : ",", layout->size, layout->align,
                layout->tagged ? "true" : "false");
        // Which type this is the layout of. Without it two layouts that differ
        // only in what they are of read as one -- every `[T]` is one word
        // whatever `T` is -- and a reader counting what a module holds would
        // say half of them were written twice. They are not: the machine reads
        // `type` to pack a value across the boundary, to name an enum's cases
        // and to ask whether a value holds its own memory, so `[i32]` and
        // `[text]` are one shape and two layouts.
        if (layout->type != NULL) {
            const char *of = kest_type_name(module->arena, layout->type);
            whole = whole && kest_type_named(of);
            kest_json_text(of, out);
        } else {
            fputs("null", out);
        }
        fputs(",\"pieces\":[", out);
        for (uint16_t p = 0; p < layout->count; p++) {
            fprintf(out,
                    "%s{\"byte\":%u,\"is\":\"%s\",\"name\":", p == 0 ? "" : ",",
                    layout->pieces[p].offset, SCALARS[layout->pieces[p].kind]);
            // Null rather than left out where a piece is nobody's field, so a
            // tool reading these reads the same shape for every piece.
            if (layout->pieces[p].name == NULL) {
                fputs("null", out);
            } else {
                kest_json_text(layout->pieces[p].name, out);
            }
            fputc('}', out);
        }
        fprintf(out, "],\"mark\":\"%016llx\"}",
                (unsigned long long)kest_layout_mark(&layout->seen));
    }

    fputs("],\"hosts\":[", out);
    for (uint32_t i = 0; i < module->extern_count; i++) {
        fputs(i == 0 ? "" : ",", out);
        kest_json_text(module->externs[i].name, out);
    }

    // The same two numbers the text form prints, and null where there are
    // none to give: a run of calls that comes back round has no deepest frame
    // and a call through a value reaches what is not known until it runs, so
    // `why` says which of the two it was.
    fputs("],\"needs\":{", out);
    whole = kest_module_needs_json(module, -1, out) && whole;

    // And one for each name the caller asked about that the program has,
    // whether or not it differs from the whole. The text form leaves out the
    // ones that are the same because a reader would be reading them twice; a
    // tool looks one up by name and wants it there.
    fputs(",\"entries\":[", out);
    bool first_entry = true;
    for (uint32_t e = 0; entries != NULL && entries[e] != NULL; e++) {
        int32_t at = kest_module_entry(module, entries[e]);
        if (at < 0) {
            continue;
        }
        fputs(first_entry ? "{\"name\":" : ",{\"name\":", out);
        first_entry = false;
        kest_json_text(entries[e], out);
        fputc(',', out);
        whole = kest_module_needs_json(module, at, out) && whole;
        fputc('}', out);
    }
    fputs("]}", out);

    // The same walk the words make, for the same reason: which function the
    // answer stopped at is a thing about that function and is said beside it.
    uint32_t reached = 0;
    uint32_t deep = 0;
    KestReason why = {KEST_REACH_UNASKED, NULL};
    // One byte a function, which is what saying it about every one of them
    // costs: the walk visits them all anyway, and a reason it does not write
    // down is a function that looks as if it had been worked out.
    KestNoLeast *reasons =
        module->count == 0
            ? NULL
            : KEST_ARENA_ARRAY(module->arena, KestNoLeast, module->count);
    if (reasons != NULL) {
        memset(reasons, 0, sizeof(KestNoLeast) * module->count);
    }
    (void)kest_module_needs(module, module->arena, -1, &reached, &deep, NULL,
                            NULL, reasons, &why);
    // With no room for the reasons, or for the walk, every function below
    // would read as one the walk did not stop at.
    if ((module->count > 0 && reasons == NULL) ||
        why.reach == KEST_REACH_NO_ROOM) {
        whole = false;
    }

    fputs(",\"functions\":[", out);
    for (uint32_t i = 0; i < module->count; i++) {
        const KestChunk *chunk = module->functions[i];
        fputs(i == 0 ? "" : ",", out);
        fputs("{\"name\":", out);
        kest_json_text(chunk->name, out);
        // And what it was written as, which is the name a declaration has and
        // this one has what it was compiled with on the end of. A tool reading
        // a listing beside `check` joins the two on it; cutting the name at
        // the `#` is the same rule written a second time, in whoever is
        // reading it. The words form says it as the front of the name, which
        // is where a person reads it.
        fputs(",\"wrote\":", out);
        kest_json_text(chunk->wrote, out);
        // And where the declaration it was compiled from is written, under the
        // names `check` lists a declaration's place under: two chunks written
        // the same and declared in one place are one generic compiled twice,
        // and two chunks written the same and declared in two are two
        // functions of a name. Nothing said which before.
        if (chunk->source != NULL) {
            uint32_t line = 0;
            uint32_t column = 0;
            kest_source_locate(chunk->source, chunk->declared.offset, &line,
                               &column);
            fputs(",\"file\":", out);
            kest_json_text(chunk->source->path, out);
            fprintf(out, ",\"line\":%u,\"column\":%u", line, column);
        }
        // What the code itself takes, which is the one thing about a compiled
        // function a reader could only get by adding up the instructions
        // below and knowing how wide each of them is. Beside it,
        // the room it is in: a chunk's arrays double from a floor as a body is
        // written, so the room is between what the body took and twice it, and
        // beside every byte of code is four bytes saying where it came from.
        // A reader with both can see what a module holds of a function against
        // what it wrote.
        fprintf(out,
                ",\"bytes\":%u,\"room\":%u,\"constants\":%u"
                ",\"parameterSlots\":%u,\"slots\":%u,\"deep\":%u"
                ",\"folded\":%u,\"foldedSlots\":%u"
                ",\"noAlloc\":%s,\"noHost\":%s,\"deterministic\":%s"
                ",\"body\":\"%016llx\",\"why\":",
                chunk->code_count, chunk->code_capacity, chunk->constant_count,
                chunk->param_slots, chunk->slot_count, chunk->stack_needed,
                chunk->folded, chunk->folded_slots,
                chunk->no_alloc ? "true" : "false",
                chunk->no_host ? "true" : "false",
                chunk->deterministic ? "true" : "false",
                (unsigned long long)body_mark(chunk));
        if (reasons != NULL && reasons[i].reach != 0) {
            kest_json_text(kest_reach_name((KestReach)reasons[i].reach), out);
            fputs(",\"where\":", out);
            kest_json_text(module->functions[reasons[i].from]->name, out);
            fputs(",\"least\":null", out);
        } else if (reasons != NULL) {
            fprintf(out,
                    "null,\"where\":null,\"least\":{\"slots\":%u,"
                    "\"frames\":%u}",
                    reasons[i].slots, reasons[i].frames);
        } else {
            fputs("null,\"where\":null,\"least\":null", out);
        }
        fputs(",\"code\":[", out);
        uint32_t offset = 0;
        bool first = true;
        while (offset < chunk->code_count) {
            uint8_t op = chunk->code[offset];
            fputs(first ? "" : ",", out);
            first = false;
            fputs("{\"at\":", out);
            fprintf(out, "%u,\"op\":", offset);
            kest_json_text(INSTRUCTIONS[op].name, out);
            fputs(",\"operands\":[", out);
            // How many numbers follow is the width and nothing else, so this
            // cannot come apart from what a walk of the code steps by.
            uint32_t count = (kest_op_wide(op) - 1) / 2;
            for (uint32_t k = 0; k < count; k++) {
                fprintf(out, "%s%u", k == 0 ? "" : ",",
                        read_u16(chunk, offset + 1 + k * 2));
            }
            fputs("]}", out);
            offset += kest_op_wide(op);
        }
        fputs("]}", out);
    }
    fputc(']', out);
    return whole;
}

bool kest_module_disassemble(const KestModule *module,
                             const char *const *entries, FILE *out) {
    bool whole = true;
    // A file of nothing but generic functions has no bodies: a copy exists
    // where one is called, and nothing here called any. A file that declares
    // nothing has none either, and the sentence has to be true of both. It is
    // said whatever else there is to show -- a file may lay a shape out and
    // still have nothing with a body in it, which is what `std.sort` became
    // the day its two functions took types.
    if (module->count == 0) {
        fputs("nothing to run: nothing here has a body, and a function that "
              "takes types only gets one where it is called\n",
              out);
    }
    for (uint32_t i = 0; i < module->layout_count; i++) {
        const KestLaid *layout = &module->layouts[i];
        fprintf(out, "layout %u  %u byte%s aligned %u%s:", i, layout->size,
                layout->size == 1 ? "" : "s", layout->align,
                layout->tagged ? ", tagged" : "");
        for (uint16_t p = 0; p < layout->count; p++) {
            fprintf(out, " +%u %s", layout->pieces[p].offset,
                    SCALARS[layout->pieces[p].kind]);
            // The name where there is one, so the words say what the object
            // says: a reader of a listing and a tool reading the JSON beside
            // it are reading one thing.
            if (layout->pieces[p].name != NULL) {
                fprintf(out, " %s", layout->pieces[p].name);
            }
        }
        fputc('\n', out);
    }
    for (uint32_t i = 0; i < module->extern_count; i++) {
        fprintf(out, "host %s\n", module->externs[i].name);
    }

    // What a host has to give the machine before any of this runs. It is the
    // worst of every function, because a host may call anything the program
    // defines, and it is the one number here that is not about the code below
    // it.
    uint32_t stack = 0;
    uint32_t deep = 0;
    KestReason why = {KEST_REACH_UNASKED, NULL};
    // The same byte a function the JSON writer keeps, for the same reason.
    KestNoLeast *reasons =
        module->count == 0
            ? NULL
            : KEST_ARENA_ARRAY(module->arena, KestNoLeast, module->count);
    if (reasons != NULL) {
        memset(reasons, 0, sizeof(KestNoLeast) * module->count);
    }
    // With no room for the reasons, or for the walk, the lines below that
    // say what a machine takes would be left out with nothing said.
    if (module->count > 0 && reasons == NULL) {
        whole = false;
    }
    if (kest_module_needs(module, module->arena, -1, &stack, &deep, NULL, NULL,
                          reasons, &why)) {
        fprintf(out, "needs %u slot%s and %u frame%s\n", stack,
                stack == 1 ? "" : "s", deep, deep == 1 ? "" : "s");
        // And what an entry point costs on its own, when it is less. A host
        // that calls one of these and nothing else can ask for that instead,
        // and the difference is what the rest of the program costs it. Which
        // names those are is the caller's: this is a library and the names a
        // command line calls are not its business.
        for (uint32_t e = 0; entries != NULL && entries[e] != NULL; e++) {
            int32_t at = kest_module_entry(module, entries[e]);
            uint32_t alone_slots = 0;
            uint32_t alone_deep = 0;
            KestReason alone = {KEST_REACH_UNASKED, NULL};
            if (at >= 0 &&
                kest_module_needs(module, module->arena, at, &alone_slots,
                                  &alone_deep, NULL, NULL, NULL, &alone) &&
                (alone_slots != stack || alone_deep != deep)) {
                fprintf(out, "     %u and %u for `%s` on its own\n",
                        alone_slots, alone_deep, entries[e]);
            }
            if (alone.reach == KEST_REACH_NO_ROOM) {
                whole = false;
            }
        }
    } else if (why.reach == KEST_REACH_NO_ROOM) {
        whole = false;
    } else if (why.reach == KEST_REACH_ITSELF ||
               why.reach == KEST_REACH_VALUE) {
        // The two a host answers by picking a number. The others are not about
        // the program in front of the reader -- a build that did not compile
        // has said so already -- so nothing is printed for them here.
        fprintf(out, "needs a number a host picks: `%s` %s\n",
                why.where == NULL ? "something here" : why.where,
                kest_reach_name(why.reach));
    }

    for (uint32_t i = 0; i < module->count; i++) {
        const KestChunk *chunk = module->functions[i];
        // What it carries, and not what its declaration says: the machine
        // reads this and nothing else when it checks the one call the second
        // proof cannot see through, and until now nothing anywhere could see
        // it. A generic instance carries what the generic promised, which is
        // a thing worth being able to look at rather than to trust.
        // And which function the walk stopped at, said where a reader is
        // looking when they ask why there is no number. The line above says
        // the program has none and names the function; this is that function,
        // and a reader who came here from the disassembly rather than from the
        // top of it would otherwise have to go back.
        const char *stopped_at = "";
        const char *came_from = "";
        if (reasons != NULL && reasons[i].reach != 0) {
            stopped_at = kest_reach_name((KestReach)reasons[i].reach);
            // Where it came from, when that is somebody else: the function
            // that is the reason says so by being it.
            if (reasons[i].from != i && reasons[i].from < module->count) {
                came_from = module->functions[reasons[i].from]->name;
            }
        }
        fprintf(
            out, "fn %s  %u parameter slot%s, %u slot%s, %u deep%s%s%s%s%s\n",
            chunk->name, chunk->param_slots, chunk->param_slots == 1 ? "" : "s",
            chunk->slot_count, chunk->slot_count == 1 ? "" : "s",
            chunk->stack_needed, chunk->no_alloc ? ", promises `no.alloc`" : "",
            chunk->no_host ? ", promises `no.host`" : "",
            chunk->deterministic ? ", promises `deterministic`" : "",
            stopped_at[0] == '\0' ? "" : ", ", stopped_at);
        if (came_from[0] != '\0') {
            fprintf(out, "     in %s\n", came_from);
        }
        // Where it was declared, for the chunks a reader cannot place: one
        // written name that is two chunks is either a generic compiled twice
        // or two functions of a name, and which it is is whether they were
        // written in one place. Said only there, because for a name that is
        // one chunk the listing is already about the one declaration there is.
        // Under the header and indented, like everything else said about the
        // function above it: a line beginning `fn` is a function, and a count
        // of them is a thing this tree takes.
        bool shared = false;
        for (uint32_t other = 0; other < module->count && !shared; other++) {
            shared = other != i &&
                     strcmp(module->functions[other]->wrote, chunk->wrote) == 0;
        }
        if (shared && chunk->source != NULL) {
            uint32_t line = 0;
            uint32_t column = 0;
            kest_source_locate(chunk->source, chunk->declared.offset, &line,
                               &column);
            fprintf(out, "     declared at %s:%u:%u\n", chunk->source->path,
                    line, column);
        }
        // And what a machine to call this one takes, which is not the two
        // numbers above it: those are this function's own frame, and this is
        // everything it reaches.
        if (reasons != NULL && reasons[i].reach == 0) {
            fprintf(out, "     %u slot%s and %u frame%s to call it\n",
                    reasons[i].slots, reasons[i].slots == 1 ? "" : "s",
                    reasons[i].frames, reasons[i].frames == 1 ? "" : "s");
        }
        uint32_t offset = 0;
        while (offset < chunk->code_count) {
            offset = disassemble_one(module, chunk, offset, out);
        }
    }
    return whole;
}

// The sine and the cosine of `KEST_SINE_PARTS`.
KEST_SINE_PARTS(KEST_AS_CODE)
KEST_SINE_CODE(KEST_AS_CODE)
KEST_COSINE_CODE(KEST_AS_CODE)

// WebAssembly has the three as instructions of its own, rounded right by its
// specification, where the compiler has a name for them that asks for no
// library.
#if defined(__wasm__) && defined(__has_builtin)
#if __has_builtin(__builtin_elementwise_sqrt)
#define KEST_WASM_ANSWERS 1
#endif
#endif
#ifndef KEST_WASM_ANSWERS
#define KEST_WASM_ANSWERS 0
#endif

// The square root, correctly rounded, which is one instruction of the
// processor's on each that is named here, and nowhere a flag of the host's
// compiler or C's library, which some systems keep apart from libc. Elsewhere
// it is worked out by hand, the way `std.fdlibm` does it, and the build that
// checks itself holds the two to each other at every root it takes.
#if defined(__SSE2__) || defined(_M_X64) || defined(__aarch64__) ||            \
    defined(_M_ARM64) || KEST_WASM_ANSWERS
#define KEST_ROOTS 1
static double root_taken(double value) {
#if defined(__SSE2__) || defined(_M_X64)
    __m128d wide = _mm_set_sd(value);
    return _mm_cvtsd_f64(_mm_sqrt_sd(wide, wide));
#elif KEST_WASM_ANSWERS
    return __builtin_elementwise_sqrt(value);
#else
    return vget_lane_f64(vsqrt_f64(vdup_n_f64(value)), 0);
#endif
}
#else
#define KEST_ROOTS 0
#endif

#if KEST_CHECKED || !KEST_ROOTS
static double root_by_hand(double value) {
    uint64_t raw;
    memcpy(&raw, &value, sizeof raw);
    if (value == 0.0 || value != value || raw == UINT64_C(0x7FF0000000000000)) {
        return value + value;
    }
    if (value < 0.0) {
        double apart = value - value;
        return apart / apart;
    }
    int32_t exponent = (int32_t)(raw >> 52) - 1023;
    // Too small to have the first bit left out: made large by an even power of
    // two, and the root small again by half of it.
    if (exponent == -1023) {
        value *= 0x1p+54;
        memcpy(&raw, &value, sizeof raw);
        exponent = (int32_t)(raw >> 52) - 1023 - 54;
    }
    uint64_t left =
        (raw & UINT64_C(0xFFFFFFFFFFFFF)) | UINT64_C(0x10000000000000);
    if ((exponent & 1) != 0) {
        left <<= 1;
        exponent -= 1;
    }
    uint64_t rest = 0;
    uint64_t root = 0;
    for (uint32_t turn = 0; turn < 54; turn++) {
        rest = rest << 2 | (turn < 27 ? left >> (52 - 2 * turn) & 3u : 0u);
        uint64_t tried = root << 2 | 1u;
        root <<= 1;
        if (rest >= tried) {
            rest -= tried;
            root |= 1u;
        }
    }
    raw = ((uint64_t)(exponent / 2 + 1022) << 52) + ((root + 1) >> 1);
    memcpy(&value, &raw, sizeof value);
    return value;
}
#endif

static double root_of(double value) {
#if KEST_ROOTS
    double root = root_taken(value);
#if KEST_CHECKED
    double other = root_by_hand(value);
    assert(root != root ? other != other
                        : memcmp(&root, &other, sizeof root) == 0);
#endif
    return root;
#else
    return root_by_hand(value);
#endif
}

// The greatest whole number not above a number, out of its bits: what is after
// the point is the low bits of the fraction, as many as the exponent leaves.
// Nought keeps its sign, and what is not a number stays one.
static double whole_below(double value) {
#if KEST_WASM_ANSWERS
    return __builtin_elementwise_floor(value);
#else
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    int32_t exponent = (int32_t)((bits >> 52) & 0x7FFu) - 1023;
    if (exponent >= 52) {
        return exponent == 1024 ? value + value : value;
    }
    if (exponent < 0) {
        return value < 0.0 ? -1.0 : value == 0.0 ? value : 0.0;
    }
    uint64_t after = UINT64_C(0xFFFFFFFFFFFFF) >> exponent;
    if ((bits & after) == 0) {
        return value;
    }
    if (value < 0.0) {
        bits += after;
    }
    bits &= ~after;
    memcpy(&value, &bits, sizeof value);
    return value;
#endif
}

double kest_exactly(uint16_t which, double value) {
    return which == KEST_EXACT_ROOT    ? root_of(value)
           : which == KEST_EXACT_FLOOR ? whole_below(value)
                                       : -whole_below(-value);
}

double kest_fdlibm_sin(double value) {
    return sine_of(value);
}

double kest_fdlibm_cos(double value) {
    return cosine_of(value);
}

uint64_t kest_slot_bits(uint32_t first, uint32_t count) {
    uint64_t slots = 0;
    for (uint32_t s = first; s < first + count; s++) {
        slots |= (uint64_t)1 << (s < KEST_MOST_SLOTS ? s : KEST_MOST_SLOTS);
        if (s >= KEST_MOST_SLOTS) {
            break;
        }
    }
    return slots;
}

bool kest_chunk_puts_itself(const KestModule *module, const KestChunk *chunk,
                            KestInsides *insides) {
    uint32_t at = 0;
    for (uint32_t p = 0; p < chunk->takes_count; p++) {
        uint32_t slots = module->layouts[chunk->takes[p]].slots;
        if ((kest_slot_bits(at, slots) &
             (chunk->puts_into | chunk->puts_made_into)) != 0) {
            KestInside held =
                kest_inside(insides, module->layout_types[chunk->takes[p]]);
            if ((held.within_types & (chunk->puts_handed | chunk->puts_made)) !=
                0) {
                return false;
            }
        }
        at += slots;
    }
    return true;
}
