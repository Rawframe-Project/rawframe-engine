#include "ir.h"

#include <stdlib.h>
#include <string.h>

// One row an operation: what it is called where a reader sees it, and what it
// does that a promise is about. Everything that can be answered from the
// operation alone is answered here rather than at the places that ask, so that
// a backend, the contract proof and a reader are reading one list.
// `check-tables.sh` holds it to the enum beside it, name for name.
static const struct {
    const char *word;
    uint16_t effects;
} IR_OPS[] = {
    [KEST_IR_CONST] = {"const", KEST_IR_EFFECT_NONE},
    [KEST_IR_CONST_AT] = {"const.at", KEST_IR_EFFECT_NONE},
    [KEST_IR_TRUE] = {"true", KEST_IR_EFFECT_NONE},
    [KEST_IR_FALSE] = {"false", KEST_IR_EFFECT_NONE},
    [KEST_IR_LOAD] = {"load", KEST_IR_EFFECT_NONE},
    [KEST_IR_PUT] = {"put", KEST_IR_EFFECT_WRITES},
    [KEST_IR_ADDR] = {"addr", KEST_IR_EFFECT_NONE},
    [KEST_IR_MAKE] = {"make", KEST_IR_EFFECT_NONE},
    [KEST_IR_PART] = {"part", KEST_IR_EFFECT_NONE},
    [KEST_IR_TURN] = {"turn", KEST_IR_EFFECT_NONE},
    [KEST_IR_DROP] = {"drop", KEST_IR_EFFECT_NONE},

    [KEST_IR_ADD] = {"add", KEST_IR_EFFECT_NONE},
    [KEST_IR_SUB] = {"sub", KEST_IR_EFFECT_NONE},
    [KEST_IR_MUL] = {"mul", KEST_IR_EFFECT_NONE},
    [KEST_IR_DIV] = {"div", KEST_IR_EFFECT_NONE},
    [KEST_IR_MOD] = {"mod", KEST_IR_EFFECT_NONE},
    [KEST_IR_NEG] = {"neg", KEST_IR_EFFECT_NONE},
    [KEST_IR_AND] = {"and", KEST_IR_EFFECT_NONE},
    [KEST_IR_OR] = {"or", KEST_IR_EFFECT_NONE},
    [KEST_IR_XOR] = {"xor", KEST_IR_EFFECT_NONE},
    [KEST_IR_FLIP] = {"flip", KEST_IR_EFFECT_NONE},
    [KEST_IR_SHL] = {"shl", KEST_IR_EFFECT_NONE},
    [KEST_IR_SHR] = {"shr", KEST_IR_EFFECT_NONE},
    [KEST_IR_NARROW] = {"narrow", KEST_IR_EFFECT_NONE},
    [KEST_IR_IN_RUN] = {"in.run", KEST_IR_EFFECT_NONE},
    [KEST_IR_TO_FLOAT] = {"to.float", KEST_IR_EFFECT_NONE},
    [KEST_IR_TO_WHOLE] = {"to.whole", KEST_IR_EFFECT_NONE},
    [KEST_IR_TO_F32] = {"to.f32", KEST_IR_EFFECT_NONE},
    [KEST_IR_BITS] = {"bits", KEST_IR_EFFECT_NONE},

    [KEST_IR_LT] = {"lt", KEST_IR_EFFECT_NONE},
    [KEST_IR_LE] = {"le", KEST_IR_EFFECT_NONE},
    [KEST_IR_GT] = {"gt", KEST_IR_EFFECT_NONE},
    [KEST_IR_GE] = {"ge", KEST_IR_EFFECT_NONE},
    [KEST_IR_EQ] = {"eq", KEST_IR_EFFECT_NONE},
    [KEST_IR_NE] = {"ne", KEST_IR_EFFECT_NONE},
    [KEST_IR_NOT] = {"not", KEST_IR_EFFECT_NONE},
    [KEST_IR_HASH] = {"hash", KEST_IR_EFFECT_WEIGHED},

    [KEST_IR_TEXT_LEN] = {"text.len", KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_AT] = {"text.at", KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_IN] = {"text.in", KEST_IR_EFFECT_NONE},
    [KEST_IR_TEXT_SLICE] = {"text.slice",
                            KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_REST] = {"text.rest", KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_MATCHES] = {"text.matches", KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_FIND] = {"text.find", KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_OF] = {"text.of",
                         KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_JOIN] = {"text.join",
                           KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_TEXT_FROM] = {"text.from",
                           KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},

    [KEST_IR_ARRAY] = {"array",
                       KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_ARRAY_NEW] = {"array.new",
                           KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_LEN] = {"len", KEST_IR_EFFECT_NONE},
    [KEST_IR_APPEND] = {"append", KEST_IR_EFFECT_ALLOCATES |
                                      KEST_IR_EFFECT_WRITES |
                                      KEST_IR_EFFECT_MOVES},
    [KEST_IR_FIT] = {"fit", KEST_IR_EFFECT_WRITES},
    [KEST_IR_APPEND_TEXT] = {"append.text", KEST_IR_EFFECT_ALLOCATES |
                                                KEST_IR_EFFECT_WRITES |
                                                KEST_IR_EFFECT_MOVES},
    [KEST_IR_FIT_TEXT] = {"fit.text", KEST_IR_EFFECT_WRITES},
    [KEST_IR_ROOM] = {"room", KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WRITES |
                                  KEST_IR_EFFECT_MOVES},
    [KEST_IR_POP_LAST] = {"pop.last", KEST_IR_EFFECT_WRITES},
    [KEST_IR_TAKE] = {"take", KEST_IR_EFFECT_WRITES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_CLEAR] = {"clear", KEST_IR_EFFECT_WRITES},

    [KEST_IR_STORE_NEW] = {"store.new",
                           KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_STORE_ADD] = {"store.add", KEST_IR_EFFECT_ALLOCATES |
                                            KEST_IR_EFFECT_WRITES |
                                            KEST_IR_EFFECT_MOVES},
    [KEST_IR_STORE_GET] = {"store.get", KEST_IR_EFFECT_NONE},
    [KEST_IR_STORE_SET] = {"store.set", KEST_IR_EFFECT_WRITES},
    [KEST_IR_STORE_REMOVE] = {"store.remove", KEST_IR_EFFECT_WRITES},
    [KEST_IR_STORE_COUNT] = {"store.count", KEST_IR_EFFECT_NONE},
    [KEST_IR_STORE_REF] = {"store.ref", KEST_IR_EFFECT_NONE},
    [KEST_IR_NEXT] = {"next", KEST_IR_EFFECT_NONE},
    [KEST_IR_SEEK_FROM] = {"seek.from", KEST_IR_EFFECT_WEIGHED},
    [KEST_IR_SEEK_NEXT] = {"seek.next", KEST_IR_EFFECT_WEIGHED},

    [KEST_IR_CALL] = {"call", KEST_IR_EFFECT_NONE},
    [KEST_IR_CALL_VALUE] = {"call.value", KEST_IR_EFFECT_NONE},
    [KEST_IR_CALL_HOST] = {"call.host",
                           KEST_IR_EFFECT_HOST | KEST_IR_EFFECT_UNSETTLED},

    [KEST_IR_REGION_OPEN] = {"region.open", KEST_IR_EFFECT_NONE},
    [KEST_IR_REGION_CLOSE] = {"region.close", KEST_IR_EFFECT_NONE},

    [KEST_IR_GO] = {"go", KEST_IR_EFFECT_NONE},
    [KEST_IR_ASK] = {"ask", KEST_IR_EFFECT_NONE},
    [KEST_IR_GIVE] = {"give", KEST_IR_EFFECT_NONE},
    [KEST_IR_BROKEN] = {"broken", KEST_IR_EFFECT_NONE},
    [KEST_IR_MEET] = {"meet", KEST_IR_EFFECT_NONE},
    [KEST_IR_NOTHING] = {"nothing", KEST_IR_EFFECT_NONE},
};

_Static_assert(sizeof(IR_OPS) / sizeof(IR_OPS[0]) == KEST_IR_OP_COUNT,
               "every operation is named and says what it does");

const char *kest_ir_word(KestIrKind kind) {
    return kind < KEST_IR_OP_COUNT ? IR_OPS[kind].word : "?";
}

static uint16_t kest_ir_effects(KestIrKind kind) {
    return kind < KEST_IR_OP_COUNT ? IR_OPS[kind].effects : 0;
}

// What each of a body's lists starts at, measured over the library and the
// examples the way a chunk's are: the middle body is forty-one
// operations over six blocks with nine values and four places.
#define FLOOR_OPS 32
#define FLOOR_ARGS 32
#define FLOOR_VALUES 16
#define FLOOR_PLACES 8
#define FLOOR_NAMES 8
#define FLOOR_CONSTANTS 4

static void *grow(KestArena *arena, void *items, uint32_t count,
                  uint32_t *capacity, size_t size, uint32_t floor) {
    uint32_t grown = kest_more(*capacity, floor, UINT32_MAX);
    void *moved = grown == 0
                      ? NULL
                      : kest_arena_alloc(arena, kest_room(size, grown, 0), 16);
    if (moved == NULL) {
        return NULL;
    }
    if (count > 0) {
        memcpy(moved, items, size * count);
    }
    *capacity = grown;
    return moved;
}

void kest_ir_program_init(KestIrProgram *program, KestArena *arena,
                          KestArena *kept, KestIrWritten written,
                          void *backend) {
    memset(program, 0, sizeof *program);
    program->arena = arena;
    program->kept = kept;
    program->written = written;
    program->backend = backend;
    program->insides.arena = kept;
    program->insides.work = arena;
}

KestIrBody *kest_ir_body_begin(KestIrProgram *program) {
    program->before = kest_arena_mark(program->arena);
    memset(&program->body, 0, sizeof program->body);
    program->body.function = KEST_IR_NONE;
    return &program->body;
}

bool kest_ir_program_functions(KestIrProgram *program, uint32_t count) {
    if (!program->proves) {
        program->function_count = 0;
        return true;
    }
    KestArena *arena = program->kept != NULL ? program->kept : program->arena;
    uint32_t room = count == 0 ? 1 : count;
    program->gives_least = KEST_ARENA_ARRAY(arena, int64_t, room);
    program->gives_most = KEST_ARENA_ARRAY(arena, int64_t, room);
    program->gives_known = KEST_ARENA_ARRAY(arena, bool, room);
    if (program->gives_least == NULL || program->gives_most == NULL ||
        program->gives_known == NULL) {
        program->out_of_memory = true;
        return false;
    }
    program->function_count = count;
    return true;
}

// The pass, which is written where the walks it needs are and is named here
// because this is where it is used.
static bool optimize(KestIrProgram *program, KestIrBody *body,
                     KestIrFound *found);

bool kest_ir_body_end(KestIrProgram *program) {
    // Verified, optimized, verified again, and only then handed over. What
    // goes into the optimizer is a body the verifier accepted and what comes
    // out has to be one too, which is the whole of what the shape is for: a
    // pass that breaks a body is found here rather than in the machine.
    //
    // The second verification is the backend's own, at the top of
    // `kest_lower_body`, and is left there rather than repeated here: what a
    // body that is not one needs is a diagnostic naming where it was
    // declared, and the backend is what has the diagnostics. A backend is
    // entitled to refuse what it is handed, and this is the one that does.
    uint64_t at = kest_ir_ticked(program->now, program->now_context);
    if (!program->out_of_memory && kest_ir_verify(&program->body) == NULL) {
        program->verifying +=
            kest_ir_ticked(program->now, program->now_context) - at;
        at = kest_ir_ticked(program->now, program->now_context);
        KestIrFound found;
        memset(&found, 0, sizeof found);
        if (!optimize(program, &program->body, &found)) {
            program->out_of_memory = true;
        } else {
            program->found.bodies += found.bodies;
            program->found.ops += found.ops;
            program->found.slot_copies += found.slot_copies;
            program->found.reloads += found.reloads;
            program->found.reloaded_slots += found.reloaded_slots;
            program->found.dead_writes += found.dead_writes;
            program->found.materialized += found.materialized;
            program->found.hot_copies += found.hot_copies;
            program->found.hot_reloads += found.hot_reloads;
            program->found.hot_dead += found.hot_dead;
            program->found.hot_materialized += found.hot_materialized;
            program->found.copies_taken += found.copies_taken;
            program->found.checks += found.checks;
            program->found.proved += found.proved;
            if (program->say_found != NULL) {
                program->say_found(&program->body, &found);
            }
        }
        program->optimizing +=
            kest_ir_ticked(program->now, program->now_context) - at;
    }
    at = kest_ir_ticked(program->now, program->now_context);
    bool went = program->out_of_memory
                    ? false
                    : program->written(program->backend, &program->body);
    program->lowering +=
        kest_ir_ticked(program->now, program->now_context) - at;
    kest_arena_rewind(program->arena, program->before);
    memset(&program->body, 0, sizeof program->body);
    return went;
}

void kest_ir_slots_named(KestIrProgram *program, KestIrBody *body,
                         uint32_t slot, uint32_t slots) {
    if (body->named_by_slot || slots == 0) {
        return;
    }
    if (slot + slots > body->named_room) {
        uint32_t room = body->named_room == 0 ? 64 : body->named_room;
        while (room < slot + slots) {
            room *= 2;
        }
        uint32_t *named = KEST_ARENA_ARRAY(program->arena, uint32_t, room);
        if (named == NULL) {
            program->out_of_memory = true;
            return;
        }
        memset(named, 0, sizeof *named * room);
        if (body->named_room > 0) {
            memcpy(named, body->named, sizeof *named * body->named_room);
        }
        body->named = named;
        body->named_room = room;
    }
    for (uint32_t s = 0; s < slots; s++) {
        body->named[slot + s] = ++body->named_count;
    }
}

uint32_t kest_ir_place_add(KestIrProgram *program, KestIrBody *body,
                           const KestIrPlace *place) {
    if (body->place_count == body->place_capacity) {
        uint32_t capacity = body->place_capacity;
        void *places = grow(program->arena, body->places, body->place_count,
                            &capacity, sizeof(KestIrPlace), FLOOR_PLACES);
        if (places == NULL) {
            program->out_of_memory = true;
            return KEST_IR_NO_PLACE;
        }
        body->places = places;
        body->place_capacity = capacity;
    }
    KestIrPlace *added = &body->places[body->place_count];
    *added = *place;
    if (place->kind == KEST_IR_PLACE_SLOT || place->kind == KEST_IR_PLACE_RUN) {
        uint32_t wide = place->slots;
        if (place->kind == KEST_IR_PLACE_RUN && place->count > 0) {
            wide += (uint32_t)(place->count - 1) * place->stride;
        }
        uint32_t last = place->slot + (wide == 0 ? 0 : wide - 1u);
        if (last >= body->named_room || body->named[place->slot] == 0 ||
            body->named[last] - body->named[place->slot] !=
                last - place->slot) {
            body->named_by_slot = true;
        } else {
            added->named = body->named[place->slot] - 1u;
        }
    }
    return body->place_count++;
}

KestIrRef kest_ir_value_add(KestIrProgram *program, KestIrBody *body,
                            const KestType *type, uint16_t slots) {
    if (body->value_count == body->value_capacity) {
        uint32_t capacity = body->value_capacity;
        void *values = grow(program->arena, body->values, body->value_count,
                            &capacity, sizeof(KestIrValue), FLOOR_VALUES);
        if (values == NULL) {
            program->out_of_memory = true;
            return KEST_IR_NONE;
        }
        body->values = values;
        body->value_capacity = capacity;
    }
    KestIrValue *value = &body->values[body->value_count];
    value->type = type;
    value->slots = slots;
    value->made_by = body->op_count;
    value->read_by = KEST_IR_NONE;
    return body->value_count++;
}

uint32_t kest_ir_name_add(KestIrProgram *program, KestIrBody *body,
                          const KestIrName *name) {
    if (body->name_count == body->name_capacity) {
        uint32_t capacity = body->name_capacity;
        void *names = grow(program->arena, body->names, body->name_count,
                           &capacity, sizeof(KestIrName), FLOOR_NAMES);
        if (names == NULL) {
            program->out_of_memory = true;
            return 0;
        }
        body->names = names;
        body->name_capacity = capacity;
    }
    body->names[body->name_count] = *name;
    return body->name_count++;
}

uint32_t kest_ir_constants_add(KestIrProgram *program, KestIrBody *body,
                               const KestValue *values, const uint8_t *classes,
                               uint16_t count) {
    while (body->constant_count + count > body->constant_capacity) {
        uint32_t capacity = body->constant_capacity;
        void *constants =
            grow(program->arena, body->constants, body->constant_count,
                 &capacity, sizeof(KestValue), FLOOR_CONSTANTS);
        uint32_t for_classes = body->constant_capacity;
        void *held =
            grow(program->arena, body->constant_classes, body->constant_count,
                 &for_classes, sizeof(uint8_t), FLOOR_CONSTANTS);
        if (constants == NULL || held == NULL) {
            program->out_of_memory = true;
            return 0;
        }
        body->constants = constants;
        body->constant_classes = held;
        body->constant_capacity = capacity;
    }
    uint32_t first = body->constant_count;
    for (uint16_t i = 0; i < count; i++) {
        body->constants[first + i] = values[i];
        body->constant_classes[first + i] = classes[i];
    }
    body->constant_count += count;
    return first;
}

uint32_t kest_ir_op(KestIrProgram *program, KestIrBody *body, KestIrKind kind,
                    const KestType *type, const KestIrRef *args,
                    uint16_t arg_count, KestSpan span) {
    while (body->arg_count + arg_count > body->arg_capacity) {
        uint32_t capacity = body->arg_capacity;
        void *grown = grow(program->arena, body->args, body->arg_count,
                           &capacity, sizeof(KestIrRef), FLOOR_ARGS);
        if (grown == NULL) {
            program->out_of_memory = true;
            return 0;
        }
        body->args = grown;
        body->arg_capacity = capacity;
    }
    if (body->op_count == body->op_capacity) {
        uint32_t capacity = body->op_capacity;
        void *ops = grow(program->arena, body->ops, body->op_count, &capacity,
                         sizeof(KestIrOp), FLOOR_OPS);
        if (ops == NULL) {
            program->out_of_memory = true;
            return 0;
        }
        body->ops = ops;
        body->op_capacity = capacity;
    }
    uint32_t at = body->op_count++;
    KestIrOp *op = &body->ops[at];
    memset(op, 0, sizeof *op);
    op->kind = (uint16_t)kind;
    op->effects = kest_ir_effects(kind);
    op->dest = KEST_IR_NONE;
    op->place = KEST_IR_NO_PLACE;
    op->type = type;
    op->span = span;
    op->first_arg = body->arg_count;
    op->arg_count = arg_count;
    for (uint16_t i = 0; i < arg_count; i++) {
        body->args[body->arg_count++] = args[i];
        if (args[i] < body->value_count) {
            body->values[args[i]].read_by = at;
        }
    }
    return at;
}

void kest_ir_lands_here(KestIrBody *body, uint32_t branch) {
    if (branch < body->op_count) {
        body->ops[branch].target = body->op_count;
    }
}

// What a body has to be for a backend to read it without asking anything else.
// Said as a sentence rather than an index, because what a reader does with the
// answer is print it, and a number would send them back here.
// Whether what an operation leaves is made out of what it read rather than out
// of the heap. A cut of a piece of text is the piece it was cut from; an
// element read out of an array is the array's; a value out of its parts is its
// parts. Everything else that can hold what the machine keeps -- a call, a
// piece of text built, an array made -- is taken to have made it here, because
// what a called body did with the heap is not this body's to know.
static bool passes_through(uint16_t kind) {
    switch (kind) {
    case KEST_IR_CONST:
    case KEST_IR_CONST_AT:
    case KEST_IR_TRUE:
    case KEST_IR_FALSE:
    case KEST_IR_LOAD:
    case KEST_IR_ADDR:
    case KEST_IR_MAKE:
    case KEST_IR_PART:
    case KEST_IR_TURN:
    case KEST_IR_MEET:
    case KEST_IR_TEXT_SLICE:
    case KEST_IR_TEXT_REST:
    case KEST_IR_POP_LAST:
    case KEST_IR_TAKE:
    case KEST_IR_STORE_GET:
    case KEST_IR_STORE_REF:
    // `if let` in the form that leaves what the optional held: the branch
    // reads one value and leaves part of it, which is what `part` and `meet`
    // beside it do. It was not here, so every name an `if let` bound inside a
    // block was read as something the block made -- and handing one to a call
    // that also takes something older is refused. A frame that walks a world
    // inside a `scratch { }` block and looks each thing up in a table is that
    // shape, and it could not be written.
    case KEST_IR_ASK:
        return true;
    default:
        return false;
    }
}

// What a block of working memory makes is gone when it ends, so nothing it
// made may be put into anything older than it. How old a thing is, is how many
// blocks were open where it was made, the body itself among them, and nought
// for what was there before the body.
//
// Two numbers follow every value and every name. `young` is the deepest block
// that what it holds itself may have been made in, one number for each kind of
// thing, since a struct may hold a new piece of text beside an old array; and
// `old` the shallowest an array or a store it holds itself may have been, since
// one name may hold either of two. What is inside an array
// or a store is asked of its class: two that may be one array are of one, and
// so are what is inside of two that are. A class has the same two numbers, of
// everything that was put into any of it. What is inside one that was there
// before is as old.
//
// They are what the operations say of each other and not of when: each says
// what flows where, and the numbers are carried along until none changes, so
// that a loop's next turn is in them. How deep comes first, since what is
// inside one is asked by whether a block made it. A slot that serves one name
// after another is another thing for each.

#define HOLDS_TEXT KEST_INSIDE_TEXT
#define HOLDS_HANDLE KEST_INSIDE_HANDLE
#define HOLDS_KINDS KEST_INSIDE_KINDS

// How many blocks one inside another are told apart. A body has at most eight,
// and is the first itself.
#define MOST_OPEN 16u
#define NO_HANDLE UINT8_MAX

typedef enum {
    // What is true of one is true of the other.
    FLOWS,
    // The other is read out of an array or a store the one holds.
    READ_OUT,
    // What is inside it goes along, into others: as new as it and as what went
    // in, and as old as it where it was there before.
    GOES_ACROSS,
} FlowKind;

typedef struct {
    uint32_t from;
    uint32_t to;
    // Of what is read out: the class of what it is read out of.
    uint32_t in;
    // The next out of `from`, and the next out of `in`.
    uint32_t next_from;
    uint32_t next_in;
    uint8_t kind;
    // Which kinds of thing go along.
    uint8_t kinds;
} Flow;

typedef struct {
    KestIrProgram *program;
    const KestIrBody *body;
    KestArena *arena;
    KestInsides *insides;
    Flow *flows;
    uint32_t count;
    uint32_t room;
    // For each thing, a value, a name's slot, a depth or a class: its numbers,
    // the flows out of it and those read out of it; and how deep a name is
    // itself, which is as deep as what is kept in it may be. Something
    // deeper is said where it is put there, and not of every other line that
    // reads the name.
    uint8_t (*young)[HOLDS_KINDS];
    uint8_t *old;
    uint8_t *most;
    uint32_t *out;
    uint32_t *waiting;
    // For each slot of a name, the last of those that are one thing with it.
    uint32_t *joined;
    // The class of each value and slot that has one, and for each class the one
    // it has become part of, or itself, and the class of what is inside.
    // `classing` while they are found, which is before anything flows.
    uint32_t *class_of;
    uint32_t *part_of;
    uint32_t *inner;
    uint32_t class_count;
    uint32_t class_room;
    bool classing;
    // One more than the class of those that the host may have kept, for each
    // bit that a type goes by, or nought before there is any.
    uint32_t kept[64];
    // Classes that nothing is of, which what a call moves goes through: found
    // while `classing`, and met again in the same order when it flows.
    uint32_t *through;
    uint32_t through_count;
    uint32_t through_room;
    uint32_t through_at;
    // Whether what is read out of an array or a store is taken to be old, which
    // is asked to tell what is wrong for being read there.
    bool reads_old;
    // Whether something rests on what a function gives back that has not been
    // read, so that it may be anything that was handed over.
    bool unsure;
    // For each thing, whose of the slots the body was handed it is or came out
    // of, and which flow said so.
    uint64_t *whose;
    // And of what is inside those of each class, the arrays and stores alone.
    uint64_t *whose_arrays;
    uint32_t *said_by;
    uint32_t things;
    uint32_t slots;
    uint32_t depths;
    uint32_t classes;
    // Room to carry them again.
    uint32_t *work;
    bool *waits;
    bool starved;
} Ages;

static KestInside holds(const Ages *ages, const KestType *type) {
    return kest_inside(ages->insides, type);
}

static KestInside value_holds(const Ages *ages, KestIrRef ref) {
    return holds(ages,
                 ref == KEST_IR_NONE ? NULL : ages->body->values[ref].type);
}

// Which kinds of thing a value holds itself.
static unsigned itself(const Ages *ages, KestIrRef ref) {
    return value_holds(ages, ref).itself;
}

// The last of those that `up` says are one with this one, which is what they
// go by.
static uint32_t root_of(uint32_t *up, uint32_t at) {
    while (up[at] != at) {
        up[at] = up[up[at]];
        at = up[at];
    }
    return at;
}

static uint32_t new_class(Ages *ages) {
    if (ages->class_count == ages->class_room) {
        uint32_t room = ages->class_room == 0 ? 64 : ages->class_room * 2;
        uint32_t *part_of = KEST_ARENA_ARRAY(ages->arena, uint32_t, room);
        uint32_t *inner = KEST_ARENA_ARRAY(ages->arena, uint32_t, room);
        if (part_of == NULL || inner == NULL) {
            ages->starved = true;
            return 0;
        }
        if (ages->class_count > 0) {
            memcpy(part_of, ages->part_of, sizeof *part_of * ages->class_count);
            memcpy(inner, ages->inner, sizeof *inner * ages->class_count);
        }
        ages->part_of = part_of;
        ages->inner = inner;
        ages->class_room = room;
    }
    uint32_t class = ages->class_count++;
    ages->part_of[class] = class;
    ages->inner[class] = KEST_IR_NONE;
    return class;
}

// Two classes that may hold one array are one, and what is inside them too.
static void one_class(Ages *ages, uint32_t a, uint32_t b) {
    while (!ages->starved) {
        a = root_of(ages->part_of, a);
        b = root_of(ages->part_of, b);
        if (a == b) {
            return;
        }
        uint32_t in_a = ages->inner[a];
        uint32_t in_b = ages->inner[b];
        ages->part_of[b] = a;
        if (in_a == KEST_IR_NONE || in_b == KEST_IR_NONE) {
            ages->inner[a] = in_a == KEST_IR_NONE ? in_b : in_a;
            return;
        }
        a = in_a;
        b = in_b;
    }
}

// The class of the arrays and stores a value or a slot holds itself.
static uint32_t class_of(Ages *ages, uint32_t thing) {
    if (ages->class_of[thing] == KEST_IR_NONE) {
        ages->class_of[thing] = new_class(ages);
    }
    return ages->starved ? 0 : root_of(ages->part_of, ages->class_of[thing]);
}

// The class of those that are inside the arrays and stores of one.
static uint32_t inside_class(Ages *ages, uint32_t class) {
    if (ages->starved) {
        return 0;
    }
    class = root_of(ages->part_of, class);
    if (ages->inner[class] == KEST_IR_NONE) {
        uint32_t made = new_class(ages);
        if (ages->starved) {
            return 0;
        }
        ages->inner[class] = made;
    }
    return root_of(ages->part_of, ages->inner[class]);
}

static void flow_into(Ages *ages, uint32_t from, uint32_t to, FlowKind kind,
                      uint32_t in, unsigned kinds) {
    if (kinds == 0 || from == to || ages->classing || ages->starved) {
        return;
    }
    if (ages->count == ages->room) {
        uint32_t room = ages->room == 0 ? 256 : ages->room * 2;
        Flow *grown = room < ages->room
                          ? NULL
                          : KEST_ARENA_ARRAY(ages->arena, Flow, room);
        if (grown == NULL) {
            ages->starved = true;
            return;
        }
        if (ages->count > 0) {
            memcpy(grown, ages->flows, sizeof *grown * ages->count);
        }
        ages->flows = grown;
        ages->room = room;
    }
    uint32_t at = ages->count++;
    Flow *flow = &ages->flows[at];
    *flow = (Flow){
        from,          to, in, ages->out[from], KEST_IR_NONE, (uint8_t)kind,
        (uint8_t)kinds};
    ages->out[from] = at;
    if (in != KEST_IR_NONE) {
        flow->next_in = ages->waiting[in];
        ages->waiting[in] = at;
    }
}

// What something made `depth` blocks deep says of the kinds it holds.
static void made_at(Ages *ages, uint32_t depth, uint32_t to, unsigned kinds) {
    if (to != KEST_IR_NONE) {
        flow_into(ages, ages->depths + depth, to, FLOWS, KEST_IR_NONE, kinds);
    }
}

// The kinds in `kinds` of one value or slot are another's too.
static void passes(Ages *ages, uint32_t from, uint32_t to, unsigned kinds) {
    if (kinds == 0 || from == KEST_IR_NONE || to == KEST_IR_NONE) {
        return;
    }
    if (ages->classing && (kinds & HOLDS_HANDLE) != 0) {
        one_class(ages, class_of(ages, from), class_of(ages, to));
    }
    flow_into(ages, from, to, FLOWS, KEST_IR_NONE, kinds);
}

// They are what is read out of the arrays and stores of one.
static void reads(Ages *ages, uint32_t from, uint32_t to, unsigned kinds) {
    if (kinds == 0 || from == KEST_IR_NONE || to == KEST_IR_NONE) {
        return;
    }
    uint32_t class = class_of(ages, from);
    if (ages->classing && (kinds & HOLDS_HANDLE) != 0) {
        one_class(ages, class_of(ages, to), inside_class(ages, class));
    }
    flow_into(ages, from, to, READ_OUT, ages->classes + class, kinds);
}

// They go inside those of a class.
static void goes_in(Ages *ages, uint32_t from, uint32_t class, unsigned kinds) {
    if (kinds == 0 || from == KEST_IR_NONE) {
        return;
    }
    if (ages->classing && (kinds & HOLDS_HANDLE) != 0) {
        one_class(ages, inside_class(ages, class), class_of(ages, from));
    }
    flow_into(ages, from, ages->classes + class, FLOWS, KEST_IR_NONE, kinds);
}

// More slots than this moved at once are one thing, and so are those of a run
// that is read by a number worked out while running: what an operation says is
// then a few things however wide what it moves is.
#define MOST_APART 16u

// The slots a place in the frame is, `*many` of them from the one answered.
static uint32_t slots_of(const Ages *ages, const KestIrPlace *place,
                         uint32_t *many) {
    uint32_t first = ages->body->named_by_slot ? place->slot : place->named;
    *many = place->slots;
    if (place->kind == KEST_IR_PLACE_RUN && place->count > 0) {
        *many += (uint32_t)(place->count - 1) * place->stride;
    }
    if (first >= ages->depths - ages->slots ||
        *many > ages->depths - ages->slots - first) {
        *many = 0;
    }
    return first;
}

static void join_slots(Ages *ages, const KestIrPlace *place) {
    uint32_t many = 0;
    uint32_t first = slots_of(ages, place, &many);
    if (many == 0 || (place->kind != KEST_IR_PLACE_RUN && many <= MOST_APART)) {
        return;
    }
    uint32_t last = first + many - 1u;
    for (uint32_t s = root_of(ages->joined, first); s < last;
         s = root_of(ages->joined, s + 1u)) {
        ages->joined[s] = s + 1u;
    }
}

// A value goes into the slots of a place in the frame, or comes out of them.
static void slot_flows(Ages *ages, const KestIrPlace *place, uint32_t value,
                       bool in, unsigned kinds) {
    uint32_t many = 0;
    uint32_t first = slots_of(ages, place, &many);
    for (uint32_t s = first; s < first + many; s++) {
        s = root_of(ages->joined, s);
        uint32_t thing = ages->slots + s;
        passes(ages, in ? value : thing, in ? thing : value, kinds);
    }
}

static KestIrRef arg_of(const KestIrBody *body, const KestIrOp *op,
                        uint32_t which) {
    if (which >= op->arg_count) {
        return KEST_IR_NONE;
    }
    KestIrRef ref = body->args[op->first_arg + which];
    return ref < body->value_count ? ref : KEST_IR_NONE;
}

// Whether a place is slots of the frame, which are the first two kinds.
static bool in_the_frame(const KestIrPlace *place) {
    return place != NULL && place->kind <= KEST_IR_PLACE_RUN;
}

// The array or store an operation writes into, and which of what it reads goes
// in, from `*from` on. An address is as old as what it points into.
static KestIrRef written_into(const KestIrBody *body, const KestIrOp *op,
                              const KestIrPlace *place, uint32_t *from) {
    switch ((KestIrKind)op->kind) {
    case KEST_IR_PUT:
        *from = op->arg_count == 0 ? 0 : op->arg_count - 1u;
        return place == NULL || in_the_frame(place) ||
                       place->base >= body->value_count
                   ? KEST_IR_NONE
                   : place->base;
    case KEST_IR_APPEND:
    case KEST_IR_FIT:
    case KEST_IR_STORE_ADD:
    case KEST_IR_STORE_SET:
        *from = 1;
        return arg_of(body, op, 0);
    default:
        return KEST_IR_NONE;
    }
}

static bool is_read(const KestIrProgram *program, const KestIrOp *op) {
    return op->kind == KEST_IR_CALL && op->imm[0] < program->puts_room &&
           program->puts[op->imm[0]].known;
}

// What a function is known to put into what it was handed. One that nothing is
// known of, or that is called through a value, may put in anything, and
// anything it makes unless it promises `no.alloc`.
static KestIrPuts puts_of(const KestIrProgram *program, const KestIrOp *op) {
    bool makes = op->kind == KEST_IR_CALL_HOST || op->imm[2] == 0;
    if (program->settled && is_read(program, op)) {
        return program->puts[op->imm[0]];
    }
    // What it gives back is known as soon as its own body is read.
    uint64_t back = UINT64_MAX;
    if (is_read(program, op) && !program->doubts) {
        back = program->puts[op->imm[0]].back;
    }
    return (KestIrPuts){.made = makes ? UINT64_MAX : 0,
                        .handed = UINT64_MAX,
                        .back = back,
                        .from = KEST_ANY_SLOT,
                        .into = KEST_ANY_SLOT,
                        .made_into = makes ? KEST_ANY_SLOT : 0};
}

// Which slots of what it calls an argument is, `*at` being the first of it and
// after it of the next.
static uint64_t arg_slots(const KestIrBody *body, KestIrRef ref, uint32_t *at) {
    uint32_t count = ref == KEST_IR_NONE ? 1u : body->values[ref].slots;
    uint32_t first = *at;
    *at += count;
    return kest_slot_bits(first, count);
}

static unsigned handle_if(uint64_t types) {
    return types != 0 ? HOLDS_HANDLE : 0;
}

#define LAST_LEVEL (KEST_INSIDE_LEVELS - 1u)

// The class of those `level` in from those of one, three being as far in as
// that and further.
static uint32_t class_at(Ages *ages, uint32_t class, uint32_t level) {
    for (uint32_t i = 0; i < level; i++) {
        class = inside_class(ages, class);
    }
    if (ages->classing && level == LAST_LEVEL) {
        one_class(ages, class, inside_class(ages, class));
    }
    return ages->starved ? 0 : root_of(ages->part_of, class);
}

// What those `level` in from the arrays and stores of a value hold goes to a
// thing. It may be as old as any on the way there, and whose any of those is.
static void inner_goes(Ages *ages, KestIrRef from, uint32_t level, uint32_t to,
                       FlowKind kind, unsigned kinds) {
    for (uint32_t i = 0; i <= level; i++) {
        flow_into(ages, from, to, kind,
                  ages->classes + class_at(ages, class_of(ages, from), i),
                  kinds);
    }
}

// The arrays and stores `level` in a value go to a thing.
static void level_goes(Ages *ages, KestIrRef from, uint32_t level,
                       uint32_t to) {
    if (level == 0) {
        flow_into(ages, from, to, FLOWS, KEST_IR_NONE, HOLDS_HANDLE);
        return;
    }
    inner_goes(ages, from, level == LAST_LEVEL ? level : level - 1u, to,
               GOES_ACROSS, HOLDS_HANDLE);
}

// What a call moves, for each bit that a type goes by: one more than the class
// of those of the type, and the thing that all of them go through, which is as
// new, as old and whose as any of them is. `others` is the thing for what is no
// array and no store.
typedef struct {
    uint32_t class[64];
    uint32_t through[64];
    uint32_t others;
} Moved;

#define OTHERS (HOLDS_KINDS & ~HOLDS_HANDLE)

static uint32_t next_through(Ages *ages) {
    if (!ages->classing) {
        return ages->classes + (ages->through_at < ages->through_count
                                    ? ages->through[ages->through_at++]
                                    : 0u);
    }
    if (ages->through_count == ages->through_room) {
        uint32_t room = ages->through_room == 0 ? 16 : ages->through_room * 2;
        uint32_t *grown = KEST_ARENA_ARRAY(ages->arena, uint32_t, room);
        if (grown == NULL) {
            ages->starved = true;
            return 0;
        }
        if (ages->through_count > 0) {
            memcpy(grown, ages->through, sizeof *grown * ages->through_count);
        }
        ages->through = grown;
        ages->through_room = room;
    }
    ages->through[ages->through_count++] = new_class(ages);
    return 0;
}

// Those of a type are of one class with the ones already in `class`.
static void one_by_type(Ages *ages, uint32_t class[64], KestIrRef ref,
                        uint32_t level, uint64_t types) {
    for (uint32_t bit = 0; ages->classing && types != 0; bit++, types >>= 1) {
        if ((types & 1u) == 0) {
            continue;
        }
        uint32_t of = class_at(ages, class_of(ages, ref), level);
        if (class[bit] != 0) {
            one_class(ages, class[bit] - 1u, of);
        }
        class[bit] = of + 1u;
    }
}

// Which types go inside what holds `held`, and whether anything else does,
// where something is put into one of a type in `into`.
static uint64_t goes_inside(const KestInside *held, uint64_t into,
                            unsigned *others) {
    uint64_t types = 0;
    for (uint32_t in = 0; in < KEST_INSIDE_LEVELS; in++) {
        types |= in == 0 ? 0 : kest_inside_put(held, into, in);
        *others |= kest_inside_holds(held, into, in) & OTHERS;
    }
    return types;
}

static Moved moved_begins(Ages *ages, uint64_t types, unsigned others) {
    Moved moved = {{0}, {0}, 0};
    for (uint32_t bit = 0; types != 0; bit++, types >>= 1) {
        if ((types & 1u) != 0) {
            moved.through[bit] = next_through(ages);
        }
    }
    moved.others = others == 0 ? 0 : next_through(ages);
    return moved;
}

// A call may take any of what is in a value, at any depth, of `types`.
static void moved_from(Ages *ages, Moved *moved, KestIrRef ref, uint64_t types,
                       unsigned others) {
    KestInside held = value_holds(ages, ref);
    for (uint32_t level = 0; level < KEST_INSIDE_LEVELS; level++) {
        uint64_t left = kest_inside_types(&held, level) & types;
        one_by_type(ages, moved->class, ref, level, left);
        for (uint32_t bit = 0; left != 0; bit++, left >>= 1) {
            if ((left & 1u) != 0) {
                level_goes(ages, ref, level, moved->through[bit]);
            }
        }
        if (others != 0) {
            inner_goes(ages, ref, level, moved->others, GOES_ACROSS,
                       kest_inside_holds(&held, UINT64_MAX, level) & OTHERS);
        }
    }
    if (others != 0) {
        flow_into(ages, ref, moved->others, FLOWS, KEST_IR_NONE,
                  held.itself & OTHERS);
    }
}

// And put it inside a value, into one of a type in `into`, or into what it
// makes and puts there. What of a type nothing is taken of stays apart.
static void moved_into(Ages *ages, Moved *moved, KestIrRef ref, uint64_t into) {
    KestInside held = value_holds(ages, ref);
    for (uint32_t level = 0; level < KEST_INSIDE_LEVELS; level++) {
        uint32_t class =
            ages->classes + class_at(ages, class_of(ages, ref), level);
        flow_into(ages, moved->others, class, FLOWS, KEST_IR_NONE,
                  kest_inside_holds(&held, into, level) & OTHERS);
        uint64_t left = level == 0 ? 0 : kest_inside_put(&held, into, level);
        for (uint32_t bit = 0; left != 0; bit++, left >>= 1) {
            if ((left & 1u) == 0) {
                continue;
            }
            if (moved->class[bit] != 0) {
                one_by_type(ages, moved->class, ref, level, (uint64_t)1 << bit);
            }
            uint32_t around = class_at(ages, class_of(ages, ref), level - 1u);
            flow_into(ages, moved->through[bit], ages->classes + around, FLOWS,
                      KEST_IR_NONE, HOLDS_HANDLE);
            if (level == LAST_LEVEL) {
                flow_into(ages, moved->through[bit], class, FLOWS, KEST_IR_NONE,
                          HOLDS_HANDLE);
            }
        }
    }
}

// What a call makes, `depth` blocks deep, may be put into `into`, into one of a
// type in `types`, and hold more of what it makes; and what the host kept may,
// with `kept`.
static void made_by_depth(Ages *ages, uint32_t into, KestInside takes,
                          uint64_t types, uint32_t depth, bool kept) {
    for (uint32_t in = 0; in < KEST_INSIDE_LEVELS; in++) {
        unsigned kinds = kest_inside_holds(&takes, types, in);
        if (kinds == 0) {
            continue;
        }
        uint32_t class =
            ages->classes + class_at(ages, class_of(ages, into), in);
        if (depth != 0) {
            made_at(ages, depth, class, kinds);
        }
        if (kept) {
            made_at(ages, 0, class, kinds & HOLDS_HANDLE);
        }
    }
}

// What a call gives back may be what is in something it was handed, of a type
// in `back`, or a piece of text there.
static void out_by_depth(Ages *ages, KestIrRef from, uint32_t to,
                         unsigned itself, uint64_t back) {
    KestInside of = value_holds(ages, from);
    unsigned others = itself & HOLDS_KINDS & ~HOLDS_HANDLE;
    for (uint32_t level = 0; level < KEST_INSIDE_LEVELS; level++) {
        unsigned kinds = kest_inside_holds(&of, UINT64_MAX, level) & others;
        uint32_t next = level == LAST_LEVEL ? level : level + 1u;
        if ((kest_inside_types(&of, next) & back) != 0 &&
            kest_inside_types(&of, level) != 0) {
            kinds |= HOLDS_HANDLE;
            if (ages->classing) {
                one_class(ages, class_of(ages, to),
                          class_at(ages, class_of(ages, from), next));
            }
        }
        if (kinds != 0) {
            inner_goes(ages, from, level, to, READ_OUT, kinds);
        }
    }
}

// What a call may do with what it is handed: put it into anything it is handed
// that takes it, as far as its body is known to, and give it back, or something
// new that holds it. A kind says what may go where, and for arrays and stores
// the type does. It is asked by type and not by pairs, so that none is missed:
//
// - What it moves may be any of the type that it takes, wherever it puts it.
// - What it makes is one for each type, wherever that stands: in several of the
//   things it was handed, in what it gives back, and twice in one of them.
// - So is what the host may have kept, over all calls of the body.
static void call_flows(Ages *ages, const KestIrOp *op, uint32_t depth) {
    const KestIrBody *body = ages->body;
    KestIrPuts puts = puts_of(ages->program, op);
    bool host = op->kind == KEST_IR_CALL_HOST;
    bool makes = host || op->imm[2] == 0;
    bool kept = host || op->reaches_kept;
    uint32_t made_of[64] = {0};
    uint64_t types = 0;
    unsigned others = 0;
    uint32_t at = 0;
    for (uint32_t a = 0; a < op->arg_count && !ages->starved; a++) {
        KestIrRef into = arg_of(body, op, a);
        uint64_t slots = arg_slots(body, into, &at);
        if (into == KEST_IR_NONE) {
            continue;
        }
        KestInside held = value_holds(ages, into);
        uint64_t takes = (slots & puts.into) != 0 ? puts.handed : 0;
        uint64_t made = makes && (slots & puts.made_into) != 0 ? puts.made : 0;
        types |= goes_inside(&held, takes, &others);
        for (uint32_t in = 0; in < KEST_INSIDE_LEVELS; in++) {
            if (in > 0) {
                one_by_type(ages, made_of, into, in,
                            kest_inside_put(&held, made, in));
            }
            if (kept) {
                one_by_type(ages, ages->kept, into, in,
                            kest_inside_types(&held, in) & (takes | made));
            }
        }
        if (kest_inside_taken(held, takes | made) != 0) {
            made_by_depth(ages, into, held, made, depth, false);
            made_by_depth(ages, into, held, takes | made, 0, kept);
        }
    }
    if ((types | others) != 0) {
        Moved moved = moved_begins(ages, types, others);
        at = 0;
        for (uint32_t a = 0; a < op->arg_count && !ages->starved; a++) {
            KestIrRef from = arg_of(body, op, a);
            uint64_t slots = arg_slots(body, from, &at);
            if (from != KEST_IR_NONE && (slots & puts.from) != 0) {
                moved_from(ages, &moved, from, types, others);
            }
        }
        at = 0;
        for (uint32_t a = 0; a < op->arg_count && !ages->starved; a++) {
            KestIrRef into = arg_of(body, op, a);
            uint64_t slots = arg_slots(body, into, &at);
            if (into != KEST_IR_NONE && (slots & puts.into) != 0) {
                moved_into(ages, &moved, into, puts.handed);
            }
        }
    }
    if (op->dest == KEST_IR_NONE || ages->starved) {
        return;
    }
    KestInside given = value_holds(ages, op->dest);
    uint64_t back = given.itself_types & puts.back;
    for (uint32_t a = 0; a < op->arg_count && !ages->starved; a++) {
        KestIrRef ref = arg_of(body, op, a);
        if (ref == KEST_IR_NONE) {
            continue;
        }
        // Given back as it is, or as something out of it.
        KestInside held = value_holds(ages, ref);
        if (op->kind == KEST_IR_CALL && !is_read(ages->program, op) &&
            (back & (held.itself_types | held.within_types)) != 0) {
            ages->unsure = true;
        }
        passes(ages, ref, op->dest,
               (given.itself & held.itself & ~HOLDS_HANDLE) |
                   handle_if(back & held.itself_types));
        out_by_depth(ages, ref, op->dest, given.itself, back);
    }
    for (uint32_t in = 0; in < KEST_INSIDE_LEVELS; in++) {
        uint64_t there = kest_inside_types(&given, in);
        one_by_type(ages, made_of, op->dest, in, makes ? there : 0);
        one_by_type(ages, ages->kept, op->dest, in, kept ? there : 0);
    }
    if (kept) {
        made_at(ages, 0, op->dest, given.itself & HOLDS_HANDLE);
    }
    if (!makes) {
        return;
    }
    made_at(ages, depth, op->dest, given.itself);
    made_by_depth(ages, op->dest, given, UINT64_MAX, depth, kept);
    // Or in something new.
    others = 0;
    types = goes_inside(&given, UINT64_MAX, &others);
    if ((types | others) != 0) {
        Moved moved = moved_begins(ages, types, others);
        for (uint32_t a = 0; a < op->arg_count && !ages->starved; a++) {
            KestIrRef from = arg_of(body, op, a);
            if (from != KEST_IR_NONE) {
                moved_from(ages, &moved, from, types, others);
            }
        }
        moved_into(ages, &moved, op->dest, UINT64_MAX);
    }
}

// The three calls are beside each other in the list.
static bool calls_out(uint16_t kind) {
    return kind >= KEST_IR_CALL && kind <= KEST_IR_CALL_HOST;
}

static void op_flows(Ages *ages, const KestIrOp *op, uint32_t depth) {
    const KestIrBody *body = ages->body;
    const KestIrPlace *place =
        op->place == KEST_IR_NO_PLACE ? NULL : &body->places[op->place];
    if (calls_out(op->kind)) {
        call_flows(ages, op, depth);
        return;
    }
    if (op->kind == KEST_IR_PUT && in_the_frame(place)) {
        KestIrRef value = arg_of(body, op, op->arg_count - 1u);
        if (value != KEST_IR_NONE) {
            slot_flows(ages, place, value, true, itself(ages, value));
        }
        return;
    }
    // An array written out is made and filled at once.
    uint32_t from = 0;
    KestIrRef into = written_into(body, op, place, &from);
    if (op->kind == KEST_IR_ARRAY || op->kind == KEST_IR_ARRAY_NEW) {
        into = op->dest;
    }
    if (into != KEST_IR_NONE) {
        for (uint32_t a = from; a < op->arg_count; a++) {
            KestIrRef ref = arg_of(body, op, a);
            if (ref != KEST_IR_NONE && itself(ages, ref) != 0) {
                goes_in(ages, ref, class_of(ages, into), itself(ages, ref));
            }
        }
    }
    if (op->dest == KEST_IR_NONE) {
        return;
    }
    if (op->kind == KEST_IR_ADDR) {
        if (place != NULL && place->base < body->value_count) {
            passes(ages, place->base, op->dest, HOLDS_HANDLE);
        }
        return;
    }
    unsigned kinds = itself(ages, op->dest);
    if (op->kind == KEST_IR_LOAD && place != NULL) {
        if (in_the_frame(place)) {
            slot_flows(ages, place, op->dest, false, kinds);
        } else if (place->base < body->value_count) {
            reads(ages, place->base, op->dest, kinds);
        }
        return;
    }
    if (op->kind == KEST_IR_POP_LAST || op->kind == KEST_IR_TAKE ||
        op->kind == KEST_IR_STORE_GET) {
        reads(ages, arg_of(body, op, 0), op->dest, kinds);
        return;
    }
    if (passes_through(op->kind)) {
        for (uint32_t a = 0; a < op->arg_count; a++) {
            KestIrRef ref = arg_of(body, op, a);
            passes(ages, ref, op->dest, kinds & itself(ages, ref));
        }
        return;
    }
    made_at(ages, depth, op->dest, kinds);
}

static uint8_t younger(uint8_t a, uint8_t b) {
    return a > b ? a : b;
}

static uint8_t older(uint8_t a, uint8_t b) {
    return a < b ? a : b;
}

// The number of the arrays and stores among what a thing holds.
#define HANDLES 1u
_Static_assert(HOLDS_HANDLE == 1u << HANDLES, "the kinds are bits in order");

// The deepest of what a thing holds, of some kinds.
static uint8_t youngest(const Ages *ages, uint32_t of, unsigned kinds) {
    uint8_t young = 0;
    for (unsigned k = 0; k < HOLDS_KINDS; k++) {
        if ((kinds & 1u << k) != 0) {
            young = younger(young, ages->young[of][k]);
        }
    }
    return young;
}

// How old the oldest array or store is inside those that `of` holds, which are
// of the class `in`.
static uint8_t old_in(const Ages *ages, uint32_t of, uint32_t in) {
    return ages->young[of][HANDLES] == 0 ? 0
                                         : older(ages->old[of], ages->old[in]);
}

// Whether a flow changes where it goes to. What is read out of an array or a
// store is taken to be as new as it, which is how the verifier takes it.
static bool flowed(Ages *ages, const Flow *flow, bool second) {
    bool out = flow->kind != FLOWS;
    if (second) {
        uint8_t *held = &ages->old[flow->to];
        uint8_t now = older(*held, out ? old_in(ages, flow->from, flow->in)
                                       : ages->old[flow->from]);
        bool more = (flow->kinds & HOLDS_HANDLE) != 0 && now != *held;
        *held = more ? now : *held;
        return more;
    }
    bool more = false;
    for (unsigned k = 0; k < HOLDS_KINDS; k++) {
        uint8_t *held = &ages->young[flow->to][k];
        uint8_t from = ages->young[flow->from][out ? HANDLES : k];
        if (flow->kind == READ_OUT && ages->reads_old) {
            from = 0;
        }
        if (flow->kind == GOES_ACROSS) {
            from = older(from, ages->young[flow->in][k]);
        }
        uint8_t now = older(younger(*held, from), ages->most[flow->to]);
        if ((flow->kinds & 1u << k) != 0 && now != *held) {
            *held = now;
            more = true;
        }
    }
    return more;
}

// Carries one of the two numbers along until none changes, the second when the
// first is known. Each thing changes at most once for each block that is open,
// so what this costs is what flows there are.
static void carried(Ages *ages, bool second, uint32_t *work, bool *waits) {
    uint32_t count = 0;
    for (uint32_t t = 0; t < ages->things; t++) {
        work[count++] = t;
        waits[t] = true;
    }
    while (count > 0) {
        uint32_t of = work[--count];
        waits[of] = false;
        for (uint32_t list = 0; list < 2; list++) {
            uint32_t at = list == 0 ? ages->out[of] : ages->waiting[of];
            while (at != KEST_IR_NONE) {
                const Flow *flow = &ages->flows[at];
                at = list == 0 ? flow->next_from : flow->next_in;
                if (flowed(ages, flow, second) && !waits[flow->to]) {
                    waits[flow->to] = true;
                    work[count++] = flow->to;
                }
            }
        }
    }
}

// Whether a value may be an array or a store that was there before, or hold
// one, where nothing is said to flow into it.
static bool may_be_old(const Ages *ages, KestIrRef ref) {
    const KestIrBody *body = ages->body;
    uint32_t by = body->values[ref].made_by;
    if (by > 0 && by <= body->op_count) {
        uint16_t kind = body->ops[by - 1u].kind;
        // What is put together holds what its parts do, which was said of it
        // then. Of noughts alone it is an empty one: the element that an array
        // is made for.
        if (kind == KEST_IR_CONST || kind == KEST_IR_TRUE ||
            kind == KEST_IR_FALSE || kind == KEST_IR_MAKE) {
            return false;
        }
    }
    return (itself(ages, ref) & HOLDS_HANDLE) != 0;
}

// How deep a slot of the frame is: `inside` says from which slot on each
// block's own names are.
static uint32_t slot_deep(const uint16_t *inside, uint32_t depth,
                          uint32_t slot) {
    uint32_t of = 1;
    while (of < depth && slot >= inside[of]) {
        of++;
    }
    return of;
}

// A name is as deep as the block it was written in.
static void name_deep(Ages *ages, const KestIrPlace *place,
                      const uint16_t *inside, uint32_t depth) {
    if (!in_the_frame(place)) {
        return;
    }
    uint32_t deep = slot_deep(inside, depth, place->slot);
    uint32_t many = 0;
    uint32_t first = slots_of(ages, place, &many);
    for (uint32_t s = first; s < first + many; s++) {
        s = root_of(ages->joined, s);
        uint8_t *most = &ages->most[ages->slots + s];
        *most =
            *most == UINT8_MAX ? (uint8_t)deep : younger(*most, (uint8_t)deep);
    }
}

static void carried_again(Ages *ages) {
    memset(ages->young, 0, sizeof *ages->young * ages->depths);
    memset(ages->young + ages->classes, 0,
           sizeof *ages->young * ages->class_count);
    carried(ages, false, ages->work, ages->waits);
}

// Says of every operation what flows where, or, the first time, which arrays
// and stores may be one.
static void body_flows(Ages *ages, bool classing) {
    const KestIrBody *body = ages->body;
    uint32_t depth = 1;
    uint16_t inside[MOST_OPEN];
    ages->classing = classing;
    ages->through_at = 0;
    for (uint32_t i = 0; i < body->op_count && !ages->starved; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind == KEST_IR_REGION_OPEN) {
            if (depth < MOST_OPEN) {
                inside[depth++] = op->imm[1];
            }
        } else if (op->kind == KEST_IR_REGION_CLOSE) {
            depth -= op->imm[2] == 0 && depth > 1;
        } else {
            op_flows(ages, op, depth);
            if (!classing && op->kind == KEST_IR_PUT &&
                op->place != KEST_IR_NO_PLACE) {
                name_deep(ages, &body->places[op->place], inside, depth);
            }
        }
    }
}

static bool aged(Ages *ages, KestIrProgram *program, const KestIrBody *body) {
    KestArena *arena = program->arena;
    *ages = (Ages){.program = program,
                   .body = body,
                   .arena = arena,
                   .insides = &program->insides};
    uint32_t names = body->named_by_slot ? body->slot_count : body->named_count;
    ages->slots = body->value_count;
    ages->depths = ages->slots + names;
    ages->classes = ages->depths + MOST_OPEN + 1;
    ages->joined = KEST_ARENA_ARRAY(arena, uint32_t, names + 1u);
    ages->class_of = KEST_ARENA_ARRAY(arena, uint32_t, ages->depths + 1u);
    if (ages->joined == NULL || ages->class_of == NULL) {
        return false;
    }
    memset(ages->class_of, 0xFF, sizeof *ages->class_of * ages->depths);
    for (uint32_t s = 0; s < names; s++) {
        ages->joined[s] = s;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        uint32_t place = body->ops[i].place;
        if (place != KEST_IR_NO_PLACE && in_the_frame(&body->places[place])) {
            join_slots(ages, &body->places[place]);
        }
    }
    body_flows(ages, true);
    ages->things = ages->classes + ages->class_count;
    ages->young =
        kest_arena_alloc(arena, sizeof *ages->young * ages->things, 1);
    ages->most = KEST_ARENA_ARRAY(arena, uint8_t, ages->things);
    ages->old = KEST_ARENA_ARRAY(arena, uint8_t, ages->things);
    ages->out = KEST_ARENA_ARRAY(arena, uint32_t, ages->things);
    ages->waiting = KEST_ARENA_ARRAY(arena, uint32_t, ages->things);
    uint32_t *work = KEST_ARENA_ARRAY(arena, uint32_t, ages->things);
    bool *waits = KEST_ARENA_ARRAY(arena, bool, ages->things);
    if (ages->starved || ages->young == NULL || ages->most == NULL ||
        ages->old == NULL || ages->out == NULL || ages->waiting == NULL ||
        work == NULL || waits == NULL) {
        return false;
    }
    memset(ages->young, 0, sizeof *ages->young * ages->things);
    memset(ages->most, UINT8_MAX, ages->things);
    memset(ages->old, NO_HANDLE, ages->things);
    memset(ages->out, 0xFF, sizeof *ages->out * ages->things);
    memset(ages->waiting, 0xFF, sizeof *ages->waiting * ages->things);
    for (uint32_t s = 0; s < body->param_slots && s < names; s++) {
        ages->old[ages->slots + root_of(ages->joined, s)] = 0;
    }
    for (uint32_t d = 0; d <= MOST_OPEN; d++) {
        memset(ages->young[ages->depths + d], (int)d, HOLDS_KINDS);
        ages->old[ages->depths + d] = (uint8_t)d;
    }
    body_flows(ages, false);
    if (ages->starved) {
        return false;
    }
    // A value or a name that nothing says anything of may be anything that was
    // there before.
    memset(waits, 0, sizeof *waits * ages->things);
    for (uint32_t f = 0; f < ages->count; f++) {
        waits[ages->flows[f].to] = true;
    }
    for (uint32_t t = 0; t < ages->depths; t++) {
        if (!waits[t] && (t >= ages->slots || may_be_old(ages, t))) {
            ages->old[t] = 0;
        }
    }
    carried(ages, false, work, waits);
    carried(ages, true, work, waits);
    ages->work = work;
    ages->waits = waits;
    return !ages->insides->starved;
}

// What is inside those that a value holds, at any depth: how new the newest of
// each kind is and how old the oldest array or store.
typedef struct {
    uint8_t first[HOLDS_KINDS];
    uint8_t further[HOLDS_KINDS];
    uint8_t old;
} Contents;

static Contents contents_of(const Ages *ages, KestIrRef ref, bool deep) {
    Contents all;
    memset(&all, 0, sizeof all);
    all.old = NO_HANDLE;
    uint32_t class = ages->class_of[ref];
    if (class == KEST_IR_NONE) {
        // Nothing was put in or read out here.
        all.old = 0;
        return all;
    }
    class = root_of(ages->part_of, class);
    memcpy(all.first, ages->young[ages->classes + class], HOLDS_KINDS);
    all.old = old_in(ages, ref, ages->classes + class);
    // As far in as a type is written, and round where it holds itself.
    // What is in one is no newer than it: something newer is said where it is
    // put there. So what is further in is no newer than the newest array or
    // store on the way to it.
    uint8_t most = older(ages->young[ref][HANDLES], all.first[HANDLES]);
    KestRound round = {0};
    for (uint32_t in = ages->inner[class]; deep && in != KEST_IR_NONE;
         in = ages->inner[in]) {
        in = root_of(ages->part_of, in);
        if (kest_been_round(&round, in)) {
            break;
        }
        for (unsigned k = 0; k < HOLDS_KINDS; k++) {
            all.further[k] =
                younger(all.further[k],
                        older(most, ages->young[ages->classes + in][k]));
        }
        all.old = older(all.old, ages->old[ages->classes + in]);
        most = older(most, ages->young[ages->classes + in][HANDLES]);
    }
    return all;
}

// What a call is handed, by kind: how new the newest of it is, `inner` by what
// is known to be inside what holds it; and, of the arrays and stores of the
// types in `into`, how old the oldest is that takes the kind or leads to one
// that does, `further` by what is known to be inside.
typedef struct {
    uint8_t young[HOLDS_KINDS];
    uint8_t inner[HOLDS_KINDS];
    uint8_t first[HOLDS_KINDS];
    uint8_t further[HOLDS_KINDS];
} Handed;

static Handed handed(const Ages *ages, const KestIrOp *op, uint64_t types,
                     uint64_t out_of, uint64_t into_slots) {
    Handed all;
    memset(&all, 0, sizeof all);
    memset(all.first, NO_HANDLE, sizeof all.first);
    memset(all.further, NO_HANDLE, sizeof all.further);
    uint64_t taken = 0;
    uint32_t at = 0;
    for (uint32_t a = 0; a < op->arg_count; a++) {
        KestIrRef ref = arg_of(ages->body, op, a);
        if ((arg_slots(ages->body, ref, &at) & into_slots) != 0) {
            taken |= value_holds(ages, ref).within_types;
        }
    }
    at = 0;
    for (uint32_t a = 0; a < op->arg_count; a++) {
        KestIrRef ref = arg_of(ages->body, op, a);
        uint64_t slots = arg_slots(ages->body, ref, &at);
        if (ref == KEST_IR_NONE) {
            continue;
        }
        bool out = (slots & out_of) != 0;
        uint64_t into = (slots & into_slots) != 0 ? types : 0;
        KestInside held = value_holds(ages, ref);
        Contents in = contents_of(ages, ref, held.further != 0);
        for (unsigned k = 0; k < HOLDS_KINDS; k++) {
            unsigned bit = 1u << k;
            bool typed = bit != HOLDS_HANDLE;
            uint8_t young = ages->young[ref][HANDLES];
            if (out && (held.itself & bit) != 0 &&
                (typed || (held.itself_types & taken) != 0)) {
                all.young[k] = younger(all.young[k], ages->young[ref][k]);
                all.inner[k] = younger(all.inner[k], ages->young[ref][k]);
            }
            // What is in one of them is no newer than it, nor than anything
            // of its kind that was put into any of its class.
            if (out && ((held.first | held.further) & bit) != 0 &&
                (typed || (held.within_types & taken) != 0)) {
                all.young[k] = younger(all.young[k], young);
                uint8_t inner =
                    younger((held.first & bit) != 0 ? in.first[k] : 0,
                            (held.further & bit) != 0 ? in.further[k] : 0);
                all.inner[k] = younger(all.inner[k], older(young, inner));
            }
            if ((kest_inside_taken(held, into) & bit) != 0) {
                all.first[k] = older(all.first[k], ages->old[ref]);
            }
            if ((held.further & bit) != 0 && (held.within_types & into) != 0) {
                all.further[k] = older(all.further[k], in.old);
            }
        }
    }
    return all;
}

// The deepest of anything a call is handed.
static uint8_t youngest_handed(const Ages *ages, const KestIrOp *op) {
    uint8_t young = 0;
    for (uint32_t a = 0; a < op->arg_count; a++) {
        KestIrRef ref = arg_of(ages->body, op, a);
        if (ref != KEST_IR_NONE) {
            young = younger(young, youngest(ages, ref, itself(ages, ref)));
        }
    }
    return young;
}

// Whether something made `young` deep outlives none that is `old`. What the
// body makes outside its blocks may go into what it was handed.
static bool outlived(uint8_t young, uint8_t old) {
    return young > (old == 0 ? 1 : old);
}

struct KestIrWaiting {
    KestIrBody body;
    KestIrWaiting *next;
    // What is asked of it: what it puts where, which rests on what a function
    // read later gives back, and whether a block in it lets something out.
    bool sums;
    bool blocks;
    // What it handed on when it was last read, and how often it was.
    uint32_t first_hand;
    uint32_t hands;
    uint32_t reads;
};

// What to write instead. `test/regress/block-advice.kest` does what each says,
// so that one that does not work is found.
#define ADVICE_KEPT                                                            \
    "what a `scratch { }` block makes is gone when it ends: copy out a "       \
    "number, or make the thing outside the block"
#define ADVICE_CALL                                                            \
    "write its lines in the block itself, or hand it nothing older to put "    \
    "things into"
#define ADVICE_MADE                                                            \
    "make the call outside the block: what it makes and puts there would be "  \
    "gone when the block ends"

// What a value comes out of, or NULL.
static const KestIrOp *made_by(const KestIrBody *body, KestIrRef ref) {
    uint32_t by = body->values[ref].made_by;
    return by > 0 && by <= body->op_count ? &body->ops[by - 1u] : NULL;
}

// What a function puts into what its caller was handed, by what it was handed
// for each parameter, is what the caller puts there. So is what the caller puts
// into what the function gives back, where that may be what it put there:
// `arrays` is whose the arrays and stores in it are.
static void put_by(KestIrPuts *caller, const KestIrPuts *callee,
                   const KestIrHanded *args, uint32_t count,
                   const KestIrHanded *given, uint64_t arrays) {
    uint64_t gives = given->held.itself_types | given->held.within_types;
    uint64_t from = 0;
    uint64_t laid = 0;
    bool made = false;
    for (uint32_t a = 0; a < count; a++) {
        const KestIrHanded *one = &args[a];
        if ((one->slots & callee->from) == 0) {
            continue;
        }
        from |= one->from;
        made = made || one->made;
        laid |= ((one->held.itself | one->held.first | one->held.further) &
                 HOLDS_HANDLE) != 0
                    ? one->from
                    : 0;
    }
    for (uint32_t a = 0; a < count; a++) {
        const KestIrHanded *one = &args[a];
        uint64_t handed =
            (one->slots & callee->into) != 0 ? callee->handed & one->takes : 0;
        uint64_t makes = (one->slots & callee->made_into) != 0
                             ? callee->made & one->takes
                             : 0;
        if (handed != 0) {
            caller->handed |= handed;
            caller->into |= one->into;
            caller->from |= from;
            caller->made |= made ? handed : 0;
            caller->made_into |= made ? one->into : 0;
            if ((kest_inside_taken(one->held, callee->handed) & HOLDS_HANDLE) !=
                0) {
                caller->laid |= laid;
            }
        }
        if (makes != 0) {
            caller->made |= makes;
            caller->made_into |= one->into;
            if ((kest_inside_taken(one->held, makes) & HOLDS_HANDLE) != 0 &&
                (one->held.within_types & gives) != 0) {
                caller->handed |= makes;
                caller->into |= one->into;
                caller->from |= given->from;
                caller->laid |= arrays;
            }
        }
    }
}

// Where a function puts something into what it was handed in the slots `into`,
// of the types in `types`: what it made, or something out of the slots `from`.
static bool puts_there(const KestIrProgram *program, const KestIrOp *op,
                       const KestIrPuts *puts, uint64_t types, uint64_t from,
                       uint64_t into, KestIrWrong *wrong) {
    for (const KestIrPutAt *at = puts->at; at != NULL; at = at->next) {
        if ((at->types & types) != 0 && (at->into & into) != 0 &&
            (wrong->makes ? at->made : (at->from & from) != 0)) {
            wrong->put_in = at->source;
            wrong->put = at->span;
            return true;
        }
    }
    if (op->kind != KEST_IR_CALL) {
        return false;
    }
    // Or a call in it that does.
    for (uint32_t h = 0; h < program->hands_on_count; h++) {
        const KestIrHandsOn *on = &program->hands_on[h];
        if (on->caller != op->imm[0] || on->callee >= program->puts_room) {
            continue;
        }
        KestIrPuts does = {.known = true};
        put_by(&does, &program->puts[on->callee], on->args, on->arg_count,
               &on->given, on->laid);
        uint64_t in = wrong->makes ? does.made_into : does.into;
        if (((wrong->makes ? does.made : does.handed) & types) != 0 &&
            (in & into) != 0 && (wrong->makes || (does.from & from) != 0)) {
            wrong->put_in = on->source;
            wrong->put = on->span;
            return true;
        }
    }
    return false;
}

// Which argument of a call that is refused is the older one, and where the
// called puts into it what it makes, or what else it is handed.
static void told_of(const Ages *ages, const KestIrOp *op,
                    const KestIrPuts *puts, unsigned kind, bool makes,
                    KestIrWrong *wrong) {
    const KestIrBody *body = ages->body;
    uint64_t types = makes ? puts->made : puts->handed;
    uint64_t into = makes ? puts->made_into : puts->into;
    uint8_t oldest = NO_HANDLE;
    uint8_t newest = 0;
    uint64_t takes = 0;
    uint64_t takers = 0;
    uint64_t from = 0;
    uint32_t at = 0;
    for (uint32_t a = 0; a < op->arg_count; a++) {
        KestIrRef ref = arg_of(body, op, a);
        uint64_t slots = arg_slots(body, ref, &at);
        if (ref == KEST_IR_NONE) {
            continue;
        }
        KestInside held = value_holds(ages, ref);
        uint8_t young = youngest(ages, ref, held.itself);
        if ((slots & puts->from) != 0 && young > newest) {
            newest = young;
            from = slots;
        }
        uint8_t old = ages->old[ref];
        if ((held.further & 1u << kind) != 0) {
            old = older(old, contents_of(ages, ref, true).old);
        }
        if ((slots & into) != 0 &&
            (kest_inside_taken(held, types) & 1u << kind) != 0 &&
            old < oldest) {
            oldest = old;
            takes = types & (held.itself_types | held.within_types);
            takers = slots & into;
            const KestIrOp *by = made_by(body, ref);
            wrong->older = by == NULL ? (KestSpan){0, 0} : by->span;
        }
    }
    wrong->makes = makes;
    (void)puts_there(ages->program, op, puts, takes, from, takers, wrong);
}

// The first thing a body does that a block cannot allow, or NULL. `calls` says
// whether it is a call that what the callee does would answer otherwise.
static const char *escapes(const Ages *ages, KestIrWrong *wrong, bool *calls) {
    const KestIrBody *body = ages->body;
    uint16_t inside[MOST_OPEN];
    uint32_t open = 1;
    wrong->advice = ADVICE_KEPT;
    *calls = false;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        wrong->where = op->span;
        if (op->kind == KEST_IR_REGION_OPEN) {
            if (open < MOST_OPEN) {
                inside[open++] = op->imm[1];
            }
            continue;
        }
        if (op->kind == KEST_IR_REGION_CLOSE) {
            // A way out of the block rather than the end of it: the heap goes
            // back here and the block is still what a value made inside it
            // belongs to, so this one is not what stops the counting.
            open -= op->imm[2] == 0 && open > 1;
            continue;
        }
        if (open == 1) {
            continue;
        }
        const KestIrPlace *place =
            op->place == KEST_IR_NO_PLACE ? NULL : &body->places[op->place];
        if (op->kind == KEST_IR_PUT && in_the_frame(place)) {
            KestIrRef value = arg_of(body, op, op->arg_count - 1u);
            if (value != KEST_IR_NONE &&
                youngest(ages, value, itself(ages, value)) >
                    slot_deep(inside, open, place->slot)) {
                return "this keeps what the block made in a name the block "
                       "does not own";
            }
            continue;
        }
        uint32_t from = 0;
        KestIrRef into = written_into(body, op, place, &from);
        for (uint32_t a = from; into != KEST_IR_NONE && a < op->arg_count;
             a++) {
            KestIrRef ref = arg_of(body, op, a);
            if (ref != KEST_IR_NONE &&
                outlived(youngest(ages, ref, itself(ages, ref)),
                         ages->old[into])) {
                return "this puts what the block made into something that "
                       "outlives it";
            }
        }
        KestIrRef first = arg_of(body, op, 0);
        if (op->kind == KEST_IR_GIVE && first != KEST_IR_NONE &&
            youngest(ages, first, itself(ages, first)) > 1) {
            return "this gives back what the block made, and the block puts "
                   "it away";
        }
        // A crossing into the host is not one of these: the host keeps a
        // block's rule itself.
        if (op->kind != KEST_IR_CALL && op->kind != KEST_IR_CALL_VALUE) {
            continue;
        }
        wrong->advice = ADVICE_CALL;
        *calls = op->kind == KEST_IR_CALL;
        KestIrPuts puts = puts_of(ages->program, op);
        Handed made = handed(ages, op, puts.made, 0, puts.made_into);
        Handed gone = handed(ages, op, puts.handed, puts.from, puts.into);
        for (unsigned k = 0; k < HOLDS_KINDS; k++) {
            if (outlived((uint8_t)open,
                         older(made.first[k], made.further[k]))) {
                wrong->advice = ADVICE_MADE;
                told_of(ages, op, &puts, k, true, wrong);
                return "this hands something that outlives the block to a "
                       "call that may put what it makes in it";
            }
            if (outlived(gone.young[k], gone.first[k]) ||
                outlived(gone.inner[k], gone.further[k])) {
                told_of(ages, op, &puts, k, false, wrong);
                return "this hands what the block made to something that "
                       "outlives it and could keep it";
            }
        }
        // What the host kept is not among what the call is handed.
        if (op->reaches_kept &&
            ((op->imm[2] == 0 && puts.made != 0) ||
             (puts.handed != 0 && youngest_handed(ages, op) > 1))) {
            wrong->advice = ADVICE_MADE;
            return "this calls something that may put what the block made "
                   "into what the host kept";
        }
        wrong->advice = ADVICE_KEPT;
        *calls = false;
    }
    return NULL;
}

// The arrays a body is in, kept past it.
static void *kept_copy(KestArena *arena, const void *from, size_t size,
                       uint32_t count, size_t align) {
    void *made =
        kest_arena_alloc(arena, size * (count == 0 ? 1u : count), align);
    if (made != NULL && count > 0) {
        memcpy(made, from, size * count);
    }
    return made;
}

static bool kept_waiting(KestIrProgram *program, const KestIrBody *body,
                         bool sums, bool blocks) {
    KestArena *arena = program->kept;
    KestIrWaiting *one = KEST_ARENA_ARRAY(arena, KestIrWaiting, 1);
    if (one == NULL) {
        return false;
    }
    one->body = *body;
    one->body.ops = kept_copy(arena, body->ops, sizeof *body->ops,
                              body->op_count, _Alignof(KestIrOp));
    one->body.args = kept_copy(arena, body->args, sizeof *body->args,
                               body->arg_count, _Alignof(KestIrRef));
    one->body.values = kept_copy(arena, body->values, sizeof *body->values,
                                 body->value_count, _Alignof(KestIrValue));
    one->body.places = kept_copy(arena, body->places, sizeof *body->places,
                                 body->place_count, _Alignof(KestIrPlace));
    if (one->body.ops == NULL || one->body.args == NULL ||
        one->body.values == NULL || one->body.places == NULL) {
        return false;
    }
    one->sums = sums;
    one->blocks = blocks;
    one->first_hand = 0;
    one->hands = 0;
    one->reads = 0;
    one->next = program->waiting;
    program->waiting = one;
    return true;
}

static bool hands_on(KestIrProgram *program, KestIrHandsOn one) {
    if (program->hands_on_count == program->hands_on_room) {
        uint32_t room =
            program->hands_on_room == 0 ? 64 : program->hands_on_room * 2;
        KestIrHandsOn *grown =
            KEST_ARENA_ARRAY(program->kept, KestIrHandsOn, room);
        if (grown == NULL) {
            return false;
        }
        if (program->hands_on_count > 0) {
            memcpy(grown, program->hands_on,
                   sizeof *grown * program->hands_on_count);
        }
        program->hands_on = grown;
        program->hands_on_room = room;
    }
    program->hands_on[program->hands_on_count++] = one;
    return true;
}

// How often what a thing may be of grows before it is taken to be anyone's.
#define MOST_OWNERS 8u

// How many values made of others are looked through for one slot.
#define MOST_WITHIN 8u

// Whose one slot of a value is, where it was read out of slots of the frame or
// is made of values that were, and otherwise whose any of it is.
static uint64_t whose_slot(const Ages *ages, KestIrRef ref, uint32_t slot) {
    const KestIrBody *body = ages->body;
    for (uint32_t deep = 0; deep < MOST_WITHIN; deep++) {
        const KestIrOp *op = made_by(body, ref);
        uint32_t slots = body->values[ref].slots;
        if (op == NULL || slots < 2) {
            break;
        }
        const KestIrPlace *place =
            op->place == KEST_IR_NO_PLACE ? NULL : &body->places[op->place];
        if (op->kind == KEST_IR_LOAD && in_the_frame(place)) {
            uint32_t many = 0;
            uint32_t first = slots_of(ages, place, &many);
            return many == slots
                       ? ages->whose[ages->slots +
                                     root_of(ages->joined, first + slot)]
                       : ages->whose[ref];
        }
        if (op->kind != KEST_IR_MAKE) {
            break;
        }
        uint32_t all = 0;
        KestIrRef holds = KEST_IR_NONE;
        uint32_t within = 0;
        for (uint32_t a = 0; a < op->arg_count; a++) {
            KestIrRef arg = arg_of(body, op, a);
            uint32_t wide = arg == KEST_IR_NONE ? 1u : body->values[arg].slots;
            if (slot >= all && slot < all + wide) {
                holds = arg;
                within = slot - all;
            }
            all += wide;
        }
        if (all != slots || holds == KEST_IR_NONE) {
            break;
        }
        ref = holds;
        slot = within;
    }
    return ages->whose[ref];
}

// Whose what goes along a flow is: into a slot of the frame, only what that
// slot is given.
static uint64_t whose_flows(const Ages *ages, const Flow *flow) {
    const KestIrBody *body = ages->body;
    uint64_t whose = ages->whose[flow->from];
    if (flow->kind != FLOWS) {
        return whose |
               (flow->kinds == HOLDS_HANDLE ? ages->whose_arrays[flow->in]
                                            : ages->whose[flow->in]);
    }
    if (flow->from >= ages->slots || flow->to < ages->slots ||
        flow->to >= ages->depths || body->values[flow->from].slots < 2 ||
        body->values[flow->from].read_by >= body->op_count) {
        return whose;
    }
    const KestIrOp *put = &body->ops[body->values[flow->from].read_by];
    const KestIrPlace *place =
        put->place == KEST_IR_NO_PLACE ? NULL : &body->places[put->place];
    if (put->kind != KEST_IR_PUT || !in_the_frame(place)) {
        return whose;
    }
    uint32_t many = 0;
    uint32_t first = slots_of(ages, place, &many);
    uint32_t to = flow->to - ages->slots;
    // One of several that are one thing is any of them.
    if (many != body->values[flow->from].slots || many > MOST_APART ||
        to < first || to >= first + many) {
        return whose;
    }
    for (uint32_t s = first; s < first + many; s++) {
        if (root_of(ages->joined, s) != s) {
            return whose;
        }
    }
    return whose_slot(ages, flow->from, to - first);
}

// What one flow says of whose a thing is. A value made of others, and what is
// inside those of a class, is of all that go in. What is one thing, or comes
// out of a container or a call, and could be of either of two is anyone's, as
// it is to the verifier, which remembers one.
static bool owned(Ages *ages, uint32_t at, const Flow *flow, uint8_t *grew) {
    uint32_t to = flow->to;
    uint64_t more = whose_flows(ages, flow);
    uint64_t held = ages->whose[to];
    bool arrays = false;
    if (to >= ages->classes && (flow->kinds & HOLDS_HANDLE) != 0) {
        uint64_t of = ages->whose[flow->from] |
                      (flow->kind == FLOWS ? 0 : ages->whose_arrays[flow->in]);
        arrays = (ages->whose_arrays[to] | of) != ages->whose_arrays[to];
        ages->whose_arrays[to] |= of;
    }
    if (more == 0 || (held | more) == held) {
        return arrays;
    }
    bool of_all = to >= ages->classes;
    bool single = false;
    if (to < ages->slots) {
        const KestIrOp *by = made_by(ages->body, to);
        uint16_t kind = by == NULL ? (uint16_t)KEST_IR_OP_COUNT : by->kind;
        of_all = kind == KEST_IR_MAKE || kind == KEST_IR_LOAD;
        const KestType *type = ages->body->values[to].type;
        single = flow->kind == READ_OUT || calls_out(kind) ||
                 (type != NULL && type->tag != KEST_T_OPTIONAL &&
                  !kest_is_a_run(type));
    }
    more |= held;
    bool apart = (held != 0 && !of_all && ages->said_by[to] != at) ||
                 (single && (more & (more - 1u)) != 0);
    ages->said_by[to] = at;
    ages->whose[to] = apart || ++grew[to] > MOST_OWNERS ? KEST_ANY_SLOT : more;
    return true;
}

// Marks the slots from `at` on where the length of a text is, which is of
// nobody: its text is in the slot before. What the cases of an enum carry
// shares slots, and none of those is.
static void lengths_of(const KestType *type, uint32_t at, uint32_t end,
                       bool *length) {
    if (type == NULL || at >= end) {
        return;
    }
    if (type->tag == KEST_T_TEXT && at + 1u < end) {
        length[at + 1u] = true;
    } else if (type->tag == KEST_T_STRUCT) {
        for (uint32_t i = 0; i < type->member_count; i++) {
            const KestType *of = type->members[i].type;
            lengths_of(of, at, end, length);
            at += of == NULL ? 0 : of->slots;
        }
    } else if (type->tag == KEST_T_FIXED && type->element != NULL) {
        for (uint32_t i = 0; i < type->count && at < end; i++) {
            lengths_of(type->element, at, end, length);
            at += type->element->slots == 0 ? 1u : type->element->slots;
        }
    }
}

// Whose everything is: a parameter's slots are their own.
static bool owners(Ages *ages) {
    const KestIrBody *body = ages->body;
    KestArena *arena = ages->arena;
    ages->whose = KEST_ARENA_ARRAY(arena, uint64_t, ages->things);
    ages->whose_arrays = KEST_ARENA_ARRAY(arena, uint64_t, ages->things);
    ages->said_by = KEST_ARENA_ARRAY(arena, uint32_t, ages->things);
    uint8_t *grew = KEST_ARENA_ARRAY(arena, uint8_t, ages->things);
    if (ages->whose == NULL || ages->whose_arrays == NULL ||
        ages->said_by == NULL || grew == NULL) {
        return false;
    }
    memset(ages->whose_arrays, 0, sizeof *ages->whose_arrays * ages->things);
    memset(ages->whose, 0, sizeof *ages->whose * ages->things);
    memset(ages->said_by, 0xFF, sizeof *ages->said_by * ages->things);
    memset(grew, 0, ages->things);
    bool *length = KEST_ARENA_ARRAY(arena, bool, body->param_slots + 1u);
    if (length == NULL) {
        return false;
    }
    memset(length, 0, body->param_slots * sizeof *length);
    const KestType *takes = body->signature;
    uint32_t first = 0;
    for (uint32_t p = 0; takes != NULL && p < takes->param_count; p++) {
        lengths_of(takes->params[p], first, body->param_slots, length);
        first += takes->params[p] == NULL ? 0 : takes->params[p]->slots;
    }
    uint32_t count = 0;
    for (uint32_t t = 0; t < ages->things; t++) {
        ages->waits[t] = false;
    }
    for (uint32_t s = 0;
         s < body->param_slots && ages->slots + s < ages->depths; s++) {
        if (length[s]) {
            continue;
        }
        uint32_t of = ages->slots + root_of(ages->joined, s);
        ages->whose[of] =
            ages->whose[of] == 0 ? kest_slot_bits(s, 1) : KEST_ANY_SLOT;
        if (!ages->waits[of]) {
            ages->waits[of] = true;
            ages->work[count++] = of;
        }
    }
    while (count > 0) {
        uint32_t of = ages->work[--count];
        ages->waits[of] = false;
        for (uint32_t list = 0; list < 2; list++) {
            uint32_t at = list == 0 ? ages->out[of] : ages->waiting[of];
            while (at != KEST_IR_NONE) {
                const Flow *flow = &ages->flows[at];
                // A value of several slots says what one of them is now to the
                // slots it is put in, though all of it is whose it was.
                bool wide =
                    flow->to < ages->slots && body->values[flow->to].slots > 1;
                if ((owned(ages, at, flow, grew) || wide) &&
                    !ages->waits[flow->to]) {
                    ages->waits[flow->to] = true;
                    ages->work[count++] = flow->to;
                }
                at = list == 0 ? flow->next_from : flow->next_in;
            }
        }
    }
    return true;
}

// Whose what is inside a value is, at any depth: everything, or the arrays and
// stores alone.
static uint64_t whose_inside(const Ages *ages, KestIrRef ref, bool arrays) {
    const uint64_t *inside = arrays ? ages->whose_arrays : ages->whose;
    uint64_t whose = 0;
    KestRound round = {0};
    for (uint32_t in = ages->class_of[ref]; in != KEST_IR_NONE;
         in = ages->inner[in]) {
        in = root_of(ages->part_of, in);
        if (kest_been_round(&round, in)) {
            break;
        }
        whose |= inside[ages->classes + in];
    }
    return whose;
}

static uint64_t whose_all(const Ages *ages, KestIrRef ref, bool arrays) {
    return ages->whose[ref] | whose_inside(ages, ref, arrays);
}

// Those that hold an array or a store that was there before, by whose: one of
// nobody's is what the host kept, and may be anyone's.
static uint64_t whose_old(uint64_t whose) {
    return whose == 0 ? KEST_ANY_SLOT : whose;
}

// What an argument is to the one that is called.
static KestIrHanded handing_on(const Ages *ages, KestIrRef ref,
                               uint64_t slots) {
    KestInside held = value_holds(ages, ref);
    KestIrHanded one = {.slots = slots, .held = held};
    if (held.first != 0 && ages->old[ref] == 0) {
        one.takes |= held.itself_types;
    }
    if (held.further != 0 && contents_of(ages, ref, true).old == 0) {
        one.takes |= held.within_types;
    }
    one.from = whose_all(ages, ref, false);
    // What is written into is itself, or an array or a store inside it.
    one.into = one.takes == 0
                   ? 0
                   : whose_old(held.further != 0 ? whose_all(ages, ref, true)
                                                 : ages->whose[ref]);
    one.made = youngest(ages, ref, held.itself) > 0;
    return one;
}

// What is put anywhere may be put into those that were laid in another: two
// parameters may be one array, or one may be reached through the other.
static void joined_by(KestIrPuts *puts) {
    puts->into |= puts->into != 0 ? puts->laid : 0;
    puts->made_into |= puts->made_into != 0 ? puts->laid : 0;
}

// How many places a function is remembered to put something at.
#define MOST_PLACES 8u

// Remembers one: the first there is room for are told.
static void put_at(KestIrProgram *program, KestIrPuts *puts, KestIrPutAt one) {
    uint32_t places = 0;
    for (const KestIrPutAt *at = puts->at; at != NULL; at = at->next) {
        places++;
    }
    KestIrPutAt *kept = places >= MOST_PLACES
                            ? NULL
                            : KEST_ARENA_ARRAY(program->kept, KestIrPutAt, 1);
    if (kept != NULL) {
        *kept = one;
        kept->next = puts->at;
        puts->at = kept;
    }
}

// What a body puts into what it was handed, and the calls that do it for it.
static bool summed(Ages *ages) {
    KestIrProgram *program = ages->program;
    const KestIrBody *body = ages->body;
    KestIrPuts mine = {.known = true};
    if (!owners(ages)) {
        return false;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        const KestIrPlace *place =
            op->place == KEST_IR_NO_PLACE ? NULL : &body->places[op->place];
        uint32_t from = 0;
        KestIrRef into = written_into(body, op, place, &from);
        for (uint32_t a = from; into != KEST_IR_NONE && a < op->arg_count;
             a++) {
            KestIrRef ref = arg_of(body, op, a);
            if (ref == KEST_IR_NONE || ages->old[into] != 0) {
                continue;
            }
            uint64_t in = value_holds(ages, into).itself_types;
            unsigned kinds = itself(ages, ref);
            uint64_t whose = whose_old(ages->whose[into]);
            if (kinds == 0) {
                continue;
            }
            mine.handed |= in;
            mine.into |= whose;
            mine.from |= whose_all(ages, ref, false);
            bool made = youngest(ages, ref, kinds) > 0;
            if (made) {
                mine.made |= in;
                mine.made_into |= whose;
            }
            put_at(program, &mine,
                   (KestIrPutAt){.types = in,
                                 .from = whose_all(ages, ref, false),
                                 .into = whose,
                                 .made = made,
                                 .source = body->source,
                                 .span = op->span});
            if ((kinds & HOLDS_HANDLE) != 0) {
                mine.laid |= whose_all(ages, ref, true);
            }
        }
        KestIrRef gives_back = arg_of(body, op, 0);
        if (op->kind == KEST_IR_GIVE && gives_back != KEST_IR_NONE &&
            ages->old[gives_back] == 0) {
            mine.back |= value_holds(ages, gives_back).itself_types;
        }
        if (!calls_out(op->kind)) {
            continue;
        }
        KestIrHanded *args =
            KEST_ARENA_ARRAY(program->kept, KestIrHanded, op->arg_count + 1u);
        if (args == NULL) {
            return false;
        }
        uint32_t count = 0;
        uint32_t at = 0;
        uint64_t takes = 0;
        for (uint32_t a = 0; a < op->arg_count; a++) {
            KestIrRef ref = arg_of(body, op, a);
            uint64_t slots = arg_slots(body, ref, &at);
            KestInside held = value_holds(ages, ref);
            if (ref != KEST_IR_NONE && held.itself != 0) {
                args[count] = handing_on(ages, ref, slots);
                takes |= args[count++].takes;
            }
        }
        KestIrHanded given = {0};
        uint64_t laid = 0;
        if (op->dest != KEST_IR_NONE &&
            (value_holds(ages, op->dest).itself & HOLDS_HANDLE) != 0) {
            given.held = value_holds(ages, op->dest);
            given.from = whose_inside(ages, op->dest, false);
            laid = whose_inside(ages, op->dest, true);
        }
        // What the host kept is there before the body too, and no argument.
        bool gives = op->reaches_kept && youngest_handed(ages, op) > 0;
        if (takes == 0 && !op->reaches_kept) {
            continue;
        }
        if (op->kind != KEST_IR_CALL) {
            KestIrPuts puts = puts_of(program, op);
            put_by(&mine, &puts, args, count, &given, laid);
            if (op->reaches_kept) {
                mine.handed |= puts.handed;
                mine.made |= puts.made | (gives ? puts.handed : 0);
            }
        } else if (!hands_on(program, (KestIrHandsOn){.caller = body->function,
                                                      .callee = op->imm[0],
                                                      .next = KEST_IR_NONE,
                                                      .arg_count = count,
                                                      .args = args,
                                                      .given = given,
                                                      .laid = laid,
                                                      .kept = op->reaches_kept,
                                                      .kept_made = gives,
                                                      .source = body->source,
                                                      .span = op->span})) {
            return false;
        }
    }
    joined_by(&mine);
    program->puts[body->function] = mine;
    return true;
}

static bool puts_room(KestIrProgram *program, uint32_t function) {
    if (function < program->puts_room) {
        return true;
    }
    uint32_t room = program->puts_room == 0 ? 64 : program->puts_room;
    while (room <= function) {
        room *= 2;
    }
    KestIrPuts *grown = KEST_ARENA_ARRAY(program->kept, KestIrPuts, room);
    if (grown == NULL) {
        return false;
    }
    memset(grown, 0, sizeof *grown * room);
    if (program->puts_room > 0) {
        memcpy(grown, program->puts, sizeof *grown * program->puts_room);
    }
    program->puts = grown;
    program->puts_room = room;
    return true;
}

// Whether a body does anything the walk over it would find: puts something the
// machine keeps into an array or a store, or calls.
static bool may_put(KestIrProgram *program, const KestIrBody *body) {
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        const KestIrPlace *place =
            op->place == KEST_IR_NO_PLACE ? NULL : &body->places[op->place];
        // One that gives back what it was handed is asked for that.
        if (op->kind == KEST_IR_GIVE && op->arg_count > 0) {
            KestIrRef given = arg_of(body, op, 0);
            if (given != KEST_IR_NONE &&
                (kest_inside(&program->insides, body->values[given].type)
                     .itself &
                 HOLDS_HANDLE) != 0) {
                return true;
            }
        }
        if (op->reaches_kept) {
            return true;
        }
        uint32_t from = 0;
        bool puts = written_into(body, op, place, &from) != KEST_IR_NONE;
        bool calls = calls_out(op->kind);
        for (uint32_t a = from; (puts || calls) && a < op->arg_count; a++) {
            KestIrRef ref = arg_of(body, op, a);
            KestInside held = kest_inside(
                &program->insides,
                ref == KEST_IR_NONE ? NULL : body->values[ref].type);
            if (puts ? held.itself != 0 : (held.first | held.further) != 0) {
                return true;
            }
        }
    }
    return false;
}

void kest_ir_escapes(KestIrProgram *program, const KestIrBody *body,
                     KestIrRefused refused, void *context) {
    if (!program->scratches) {
        return;
    }
    bool blocks = false;
    for (uint32_t i = 0; i < body->op_count && !blocks; i++) {
        blocks = body->ops[i].kind == KEST_IR_REGION_OPEN;
    }
    bool puts = !program->settled && body->function != KEST_IR_NONE;
    if (puts) {
        if (!puts_room(program, body->function)) {
            program->out_of_memory = true;
            return;
        }
        puts = may_put(program, body);
        if (program->insides.starved) {
            program->out_of_memory = true;
            return;
        }
        // Not known to itself while it is read: what it gives back, where it
        // calls itself, may be anything it hands over.
        program->puts[body->function].known = !puts;
    }
    if (!blocks && !puts) {
        return;
    }
    Ages ages;
    if (!aged(&ages, program, body)) {
        program->out_of_memory = true;
        return;
    }
    bool sums = puts && ages.unsure;
    if ((puts && !sums && !summed(&ages)) ||
        (sums && !kept_waiting(program, body, true, blocks))) {
        program->out_of_memory = true;
        return;
    }
    if (!blocks || sums) {
        return;
    }
    KestIrWrong wrong = {.where = body->declared};
    bool calls = false;
    wrong.why = escapes(&ages, &wrong, &calls);
    if (wrong.why == NULL) {
        return;
    }
    if (program->settled) {
        // One that is only wrong for where it was read is told so.
        KestIrWrong other = wrong;
        ages.reads_old = true;
        carried_again(&ages);
        const char *still = escapes(&ages, &other, &calls);
        if (still == NULL || other.where.offset != wrong.where.offset) {
            wrong = (KestIrWrong){
                .where = wrong.where,
                .why = "this lets out what was read from an array or a store "
                       "the block made, which counts as the block's",
                .advice = "take it from where it was before the block put it "
                          "there, or make it outside the block"};
        }
        refused(context, body, &wrong);
    } else if (!kept_waiting(program, body, false, true)) {
        program->out_of_memory = true;
    }
}

static bool same_puts(const KestIrPuts *a, const KestIrPuts *b) {
    return a->made == b->made && a->handed == b->handed && a->from == b->from &&
           a->into == b->into && a->made_into == b->made_into &&
           a->laid == b->laid;
}

// Carries what the callees put in up to those that hand them something on.
static bool handed_on(KestIrProgram *program, KestArena *arena) {
    uint32_t room = program->puts_room;
    uint32_t *first = KEST_ARENA_ARRAY(arena, uint32_t, room + 1u);
    uint32_t *work = KEST_ARENA_ARRAY(arena, uint32_t, room + 1u);
    bool *waits = KEST_ARENA_ARRAY(arena, bool, room + 1u);
    if (first == NULL || work == NULL || waits == NULL) {
        return false;
    }
    uint32_t count = 0;
    for (uint32_t f = 0; f < room; f++) {
        first[f] = KEST_IR_NONE;
        waits[f] = true;
        work[count++] = f;
    }
    for (uint32_t h = 0; h < program->hands_on_count; h++) {
        KestIrHandsOn *one = &program->hands_on[h];
        if (one->caller == KEST_IR_NONE) {
            continue;
        }
        KestIrPuts *caller = &program->puts[one->caller];
        if (one->callee >= room || !program->puts[one->callee].known) {
            static const KestIrPuts ANYTHING = {
                .made = UINT64_MAX,
                .handed = UINT64_MAX,
                .from = KEST_ANY_SLOT,
                .into = KEST_ANY_SLOT,
                .made_into = KEST_ANY_SLOT,
            };
            put_by(caller, &ANYTHING, one->args, one->arg_count, &one->given,
                   one->laid);
            caller->made |= one->kept ? UINT64_MAX : 0;
            caller->handed |= one->kept ? UINT64_MAX : 0;
            joined_by(caller);
            continue;
        }
        one->next = first[one->callee];
        first[one->callee] = h;
    }
    while (count > 0) {
        uint32_t of = work[--count];
        waits[of] = false;
        const KestIrPuts puts = program->puts[of];
        for (uint32_t h = first[of]; h != KEST_IR_NONE;
             h = program->hands_on[h].next) {
            const KestIrHandsOn *one = &program->hands_on[h];
            KestIrPuts *caller = &program->puts[one->caller];
            KestIrPuts was = *caller;
            put_by(caller, &puts, one->args, one->arg_count, &one->given,
                   one->laid);
            if (one->kept) {
                caller->made |= puts.made | (one->kept_made ? puts.handed : 0);
                caller->handed |= puts.handed;
            }
            joined_by(caller);
            if (same_puts(&was, caller)) {
                continue;
            }
            if (!waits[one->caller]) {
                waits[one->caller] = true;
                work[count++] = one->caller;
            }
        }
    }
    return true;
}

// How often one body is read before what it calls is taken to give back
// anything. Nothing written to be read calls round so many ways; a program made
// to would have each of its bodies read once for each of the others.
#define MOST_READS 8u

// Reads one of those that wait again, and says whether it gives back more than
// it was known to.
static bool summed_again(KestIrProgram *program, KestIrWaiting *one,
                         bool *more) {
    KestIrPuts *puts = &program->puts[one->body.function];
    uint64_t before = puts->back;
    for (uint32_t h = 0; h < one->hands; h++) {
        program->hands_on[one->first_hand + h].caller = KEST_IR_NONE;
    }
    one->first_hand = program->hands_on_count;
    program->doubts = ++one->reads == MOST_READS;
    KestMark mark = kest_arena_mark(program->arena);
    Ages ages;
    bool read = aged(&ages, program, &one->body) && summed(&ages);
    kest_arena_rewind(program->arena, mark);
    program->doubts = false;
    one->hands = program->hands_on_count - one->first_hand;
    puts->back |= before;
    *more = puts->back != before;
    return read;
}

// Those that wait for what one another give back, read until none gives back
// more: each is taken to give back nothing it was handed at first, and what is
// true of every way to go round is what is left. The called come before those
// that call them, so that one that does not go round is read once.
static bool read_together(KestIrProgram *program, KestIrWaiting **all,
                          uint32_t count) {
    KestArena *arena = program->arena;
    uint32_t room = program->puts_room;
    uint32_t calls = 0;
    for (uint32_t w = 0; w < count; w++) {
        for (uint32_t i = 0; i < all[w]->body.op_count; i++) {
            calls += all[w]->body.ops[i].kind == KEST_IR_CALL;
        }
    }
    uint32_t *by = KEST_ARENA_ARRAY(arena, uint32_t, room + 1u);
    uint32_t *first = KEST_ARENA_ARRAY(arena, uint32_t, count);
    uint32_t *next = KEST_ARENA_ARRAY(arena, uint32_t, calls + 1u);
    uint32_t *caller = KEST_ARENA_ARRAY(arena, uint32_t, calls + 1u);
    uint32_t *order = KEST_ARENA_ARRAY(arena, uint32_t, count);
    uint32_t *path = KEST_ARENA_ARRAY(arena, uint32_t, count);
    uint32_t *at = KEST_ARENA_ARRAY(arena, uint32_t, count);
    bool *waits = KEST_ARENA_ARRAY(arena, bool, count);
    if (by == NULL || first == NULL || next == NULL || caller == NULL ||
        order == NULL || path == NULL || at == NULL || waits == NULL) {
        return false;
    }
    memset(by, 0xFF, sizeof *by * room);
    for (uint32_t w = 0; w < count; w++) {
        by[all[w]->body.function] = w;
        program->puts[all[w]->body.function] = (KestIrPuts){.known = true};
        first[w] = KEST_IR_NONE;
        at[w] = 0;
        waits[w] = false;
    }
    uint32_t links = 0;
    uint32_t ordered = 0;
    for (uint32_t w = 0; w < count; w++) {
        uint32_t deep = 0;
        if (!waits[w]) {
            waits[w] = true;
            path[deep++] = w;
        }
        while (deep > 0) {
            uint32_t of = path[deep - 1u];
            const KestIrBody *body = &all[of]->body;
            if (at[of] == body->op_count) {
                order[ordered++] = of;
                deep--;
                continue;
            }
            const KestIrOp *op = &body->ops[at[of]++];
            uint32_t callee = op->kind == KEST_IR_CALL && op->imm[0] < room
                                  ? by[op->imm[0]]
                                  : KEST_IR_NONE;
            if (callee == KEST_IR_NONE) {
                continue;
            }
            caller[links] = of;
            next[links] = first[callee];
            first[callee] = links++;
            if (!waits[callee]) {
                waits[callee] = true;
                path[deep++] = callee;
            }
        }
    }
    // The first in is the first out, and none is in it twice.
    uint32_t head = 0;
    uint32_t queued = count;
    while (queued > 0) {
        uint32_t of = order[head];
        head = head + 1u == count ? 0 : head + 1u;
        queued--;
        waits[of] = false;
        bool more = false;
        if (!summed_again(program, all[of], &more)) {
            return false;
        }
        for (uint32_t l = more ? first[of] : KEST_IR_NONE; l != KEST_IR_NONE;
             l = next[l]) {
            if (!waits[caller[l]] && all[caller[l]]->reads < MOST_READS) {
                waits[caller[l]] = true;
                order[(head + queued++) % count] = caller[l];
            }
        }
    }
    return true;
}

void kest_ir_settle(KestIrProgram *program, KestIrRefused refused,
                    void *context) {
    // The last kept is the first in the list, and a program is read from its
    // beginning.
    KestIrWaiting *order = NULL;
    uint32_t count = 0;
    while (program->waiting != NULL) {
        KestIrWaiting *next = program->waiting->next;
        program->waiting->next = order;
        order = program->waiting;
        count += order->sums;
        program->waiting = next;
    }
    KestMark before = kest_arena_mark(program->arena);
    if (count > 0) {
        KestIrWaiting **all =
            KEST_ARENA_ARRAY(program->arena, KestIrWaiting *, count);
        uint32_t w = 0;
        for (KestIrWaiting *one = order; all != NULL && one != NULL;
             one = one->next) {
            if (one->sums) {
                all[w++] = one;
            }
        }
        if (all == NULL || !read_together(program, all, count)) {
            program->out_of_memory = true;
            return;
        }
    }
    if (program->puts_room > 0 && !handed_on(program, program->arena)) {
        program->out_of_memory = true;
        return;
    }
    kest_arena_rewind(program->arena, before);
    program->settled = true;
    for (; order != NULL && !program->out_of_memory; order = order->next) {
        if (order->blocks) {
            kest_ir_escapes(program, &order->body, refused, context);
            kest_arena_rewind(program->arena, before);
        }
    }
}

uint64_t kest_ir_ticked(uint64_t (*now)(void *), void *context) {
    return now == NULL ? 0 : now(context);
}

bool kest_ir_asked_off(const char *name, atomic_int *decided) {
    int known = atomic_load_explicit(decided, memory_order_relaxed);
    if (known < 0) {
        known = getenv(name) == NULL ? 0 : 1;
        atomic_store_explicit(decided, known, memory_order_relaxed);
    }
    return known != 0;
}

uint32_t kest_moved_freely(void) {
    static atomic_int tight = -1;
    return kest_ir_asked_off("KEST_TIGHT", &tight) ? 2 : 64;
}

const char *kest_ir_verify(const KestIrBody *body) {
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind >= KEST_IR_OP_COUNT) {
            return "an operation this list has no name for";
        }
        if ((op->kind == KEST_IR_GO || op->kind == KEST_IR_ASK ||
             op->kind == KEST_IR_NEXT || op->kind == KEST_IR_SEEK_FROM ||
             op->kind == KEST_IR_SEEK_NEXT) &&
            op->target > body->op_count) {
            return "a branch landing on an operation this body has not got";
        }
        for (uint16_t a = 0; a < op->arg_count; a++) {
            KestIrRef ref = body->args[op->first_arg + a];
            if (ref >= body->value_count) {
                return "an operation reading a value this body has not made";
            }
            if (body->values[ref].made_by > i) {
                return "an operation reading a value made after it";
            }
        }
        if (op->place != KEST_IR_NO_PLACE && op->place >= body->place_count) {
            return "an operation naming a place this body has not got";
        }
    }
    for (uint32_t i = 0; i < body->value_count; i++) {
        if (body->values[i].read_by == KEST_IR_NONE) {
            return "a value nothing reads";
        }
    }
    return NULL;
}

// Whether an operation may go on somewhere else, which its `target` says.
static bool names_a_landing(const KestIrOp *op) {
    uint16_t kind = op->kind;
    return kind == KEST_IR_GO || kind == KEST_IR_ASK || kind == KEST_IR_NEXT ||
           kind == KEST_IR_SEEK_FROM || kind == KEST_IR_SEEK_NEXT;
}

// What a body's straight-line runs are: an operation a branch lands on starts
// one, and everything between two of those runs in a row. Kept as a bit a
// place rather than as a list of blocks, because what every pass here asks is
// "is there a landing between these two operations" and that is a scan of a
// few words.
static bool lands_between(const KestIrBody *body, uint32_t from, uint32_t to) {
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (!names_a_landing(op)) {
            continue;
        }
        if (op->target > from && op->target <= to) {
            return true;
        }
    }
    return false;
}

// Whether two places are the same run of slots in the frame. Only `SLOT` can
// be answered for: a `RUN` is an index worked out while running and an `ELEM`
// is a handle and an index, and two of either may or may not be the same
// place depending on what ran in between.
static bool same_slots(const KestIrPlace *one, const KestIrPlace *two) {
    return one->kind == KEST_IR_PLACE_SLOT && two->kind == KEST_IR_PLACE_SLOT &&
           one->slot == two->slot && one->slots == two->slots;
}

// Whether the slots of one place can be touched by the other. Two runs in the
// frame overlap or they do not, and nothing else here writes the frame.
static bool slots_overlap(const KestIrPlace *one, const KestIrPlace *two) {
    if (one->kind != KEST_IR_PLACE_SLOT || two->kind != KEST_IR_PLACE_SLOT) {
        // A `RUN` writes somewhere in a fixed run of the frame and the index
        // is not known here, so it is taken to touch everything.
        return one->kind == KEST_IR_PLACE_RUN || two->kind == KEST_IR_PLACE_RUN;
    }
    return one->slot < two->slot + two->slots &&
           two->slot < one->slot + one->slots;
}

// Whether anything between two operations wrote the slots this place names,
// or did something a read of them cannot be moved across. A call is the
// second of those: what a body does to its caller's frame is nothing, but a
// host function is handed the machine and `kest_keeps` is a door.
static bool disturbed(const KestIrBody *body, uint32_t from, uint32_t to,
                      const KestIrPlace *place) {
    for (uint32_t i = from + 1; i < to; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind == KEST_IR_CALL || op->kind == KEST_IR_CALL_VALUE ||
            op->kind == KEST_IR_CALL_HOST) {
            return true;
        }
        if (op->kind != KEST_IR_PUT && op->kind != KEST_IR_ADDR) {
            continue;
        }
        if (op->place == KEST_IR_NO_PLACE) {
            return true;
        }
        if (slots_overlap(&body->places[op->place], place)) {
            return true;
        }
    }
    return false;
}

// Whether a branch goes backwards, which is the only thing that makes a body
// run an operation more than once. `for` is written as one operation and a
// `while` as a comparison and a jump, so both of them are answered here by
// where the jump lands rather than by which keyword was written.
static bool goes_back(const KestIrOp *op, uint32_t at) {
    switch (op->kind) {
    case KEST_IR_GO:
    case KEST_IR_ASK:
    case KEST_IR_NEXT:
    case KEST_IR_SEEK_FROM:
    case KEST_IR_SEEK_NEXT:
        return op->target <= at;
    default:
        return false;
    }
}

// Which operations of a body are inside a loop. Answered for the whole body
// at once into a run the body's own arena holds, because the question is
// asked of every shape found and asking it one operation at a time is the
// same walk over and over.
//
// It is what makes a count mean anything. A shape found once in a body that
// runs once is worth nothing however many there are of it; the same shape
// between a backward branch and what it lands on is worth as many times as
// the loop goes round, and a pass is written for the second and not the
// first.
static bool *looped(KestArena *arena, const KestIrBody *body) {
    uint32_t many = body->op_count == 0 ? 1 : body->op_count;
    bool *inside = KEST_ARENA_ARRAY(arena, bool, many);
    if (inside == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        if (!goes_back(&body->ops[i], i)) {
            continue;
        }
        for (uint32_t k = body->ops[i].target; k <= i; k++) {
            inside[k] = true;
        }
    }
    return inside;
}

// Whether the address of these slots is taken anywhere in the body. A place
// reached through an address is one nothing here can follow, so slots that
// have one are left alone altogether rather than reasoned about a use at a
// time.
static bool addressed(const KestIrBody *body, const KestIrPlace *place) {
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind != KEST_IR_ADDR || op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        if (slots_overlap(&body->places[op->place], place)) {
            return true;
        }
    }
    return false;
}

// Whether a write to these slots is one nothing reads: what follows it either
// leaves them alone or writes the whole of them again, with nothing branching
// in between. A branch is where this stops rather than guesses -- one going
// backwards puts what came before the write after it as well, and one going
// forwards may step over the write that would have made it dead.
static bool never_read_again(const KestIrBody *body, uint32_t at,
                             const KestIrPlace *place) {
    for (uint32_t i = at + 1; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        switch (op->kind) {
        case KEST_IR_GO:
        case KEST_IR_ASK:
        case KEST_IR_NEXT:
        case KEST_IR_SEEK_FROM:
        case KEST_IR_SEEK_NEXT:
            return false;
        default:
            break;
        }
        if (op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *other = &body->places[op->place];
        if (!slots_overlap(other, place)) {
            continue;
        }
        // Written over whole: what was there is gone and nothing read it.
        if (op->kind == KEST_IR_PUT && other->kind == KEST_IR_PLACE_SLOT &&
            other->slot <= place->slot &&
            other->slot + other->slots >= place->slot + place->slots) {
            return true;
        }
        return false;
    }
    // The end of the body, where the frame goes. This is counted and not
    // acted on: a slot holding a handle is a root while
    // the frame stands, and a write taken away is a root taken away.
    return true;
}

// Which slots of the frame an operation names itself, rather than through a
// place. Six of them do, and nothing about a place says so: a walk's step
// carries the slot it counts in and the slot it counts to, a seek carries the
// store and the index, a byte read out of text carries the text and the
// index, and a block of working memory carries the slot its mark is kept in.
// A copy taken away from under one of these is a loop that never ends, which
// is what the first way this was written cost on `table.slotOf`.
//
// Written out in full and with nothing falling through to a default, because
// it is a list that has to be complete: an operation added to this language
// and forgotten here is a miscompilation and not a warning. A text is two
// slots and the rest are one, which is what the machine reads at each.
static bool names_slots(const KestIrOp *op, uint16_t wide[2]) {
    wide[0] = 0;
    wide[1] = 0;
    switch ((KestIrKind)op->kind) {
    case KEST_IR_CONST:
    case KEST_IR_CONST_AT:
    case KEST_IR_TRUE:
    case KEST_IR_FALSE:
    case KEST_IR_LOAD:
    case KEST_IR_PUT:
    case KEST_IR_ADDR:
    case KEST_IR_MAKE:
    case KEST_IR_PART:
    case KEST_IR_TURN:
    case KEST_IR_DROP:
    case KEST_IR_ADD:
    case KEST_IR_SUB:
    case KEST_IR_MUL:
    case KEST_IR_DIV:
    case KEST_IR_MOD:
    case KEST_IR_NEG:
    case KEST_IR_AND:
    case KEST_IR_OR:
    case KEST_IR_XOR:
    case KEST_IR_FLIP:
    case KEST_IR_SHL:
    case KEST_IR_SHR:
    case KEST_IR_NARROW:
    case KEST_IR_IN_RUN:
    case KEST_IR_TO_FLOAT:
    case KEST_IR_TO_WHOLE:
    case KEST_IR_TO_F32:
    case KEST_IR_BITS:
    case KEST_IR_LT:
    case KEST_IR_LE:
    case KEST_IR_GT:
    case KEST_IR_GE:
    case KEST_IR_EQ:
    case KEST_IR_NE:
    case KEST_IR_NOT:
    case KEST_IR_HASH:
    case KEST_IR_TEXT_LEN:
    case KEST_IR_TEXT_AT:
    case KEST_IR_TEXT_SLICE:
    case KEST_IR_TEXT_REST:
    case KEST_IR_TEXT_MATCHES:
    case KEST_IR_TEXT_FIND:
    case KEST_IR_TEXT_OF:
    case KEST_IR_TEXT_JOIN:
    case KEST_IR_TEXT_FROM:
    case KEST_IR_ARRAY:
    case KEST_IR_ARRAY_NEW:
    case KEST_IR_LEN:
    case KEST_IR_APPEND:
    case KEST_IR_FIT:
    case KEST_IR_APPEND_TEXT:
    case KEST_IR_FIT_TEXT:
    case KEST_IR_ROOM:
    case KEST_IR_POP_LAST:
    case KEST_IR_TAKE:
    case KEST_IR_CLEAR:
    case KEST_IR_STORE_NEW:
    case KEST_IR_STORE_ADD:
    case KEST_IR_STORE_GET:
    case KEST_IR_STORE_SET:
    case KEST_IR_STORE_REMOVE:
    case KEST_IR_STORE_COUNT:
    case KEST_IR_STORE_REF:
    case KEST_IR_CALL:
    case KEST_IR_CALL_VALUE:
    case KEST_IR_CALL_HOST:
    case KEST_IR_GO:
    case KEST_IR_ASK:
    case KEST_IR_GIVE:
    case KEST_IR_BROKEN:
    case KEST_IR_MEET:
    case KEST_IR_NOTHING:
    case KEST_IR_OP_COUNT:
        return false;
    case KEST_IR_NEXT:
    case KEST_IR_SEEK_FROM:
    case KEST_IR_SEEK_NEXT:
        wide[0] = 1;
        wide[1] = 1;
        return true;
    case KEST_IR_TEXT_IN:
        wide[0] = 2;
        wide[1] = 1;
        return true;
    case KEST_IR_REGION_OPEN:
    case KEST_IR_REGION_CLOSE:
        wide[0] = 1;
        return true;
    }
    return false;
}

// Copy propagation. A run of slots read straight into another run, where the
// run written is written that once and the run read is not written again
// afterwards: every read of the one is pointed back at the other and the two
// operations that moved it are taken away.
//
// It is the one of the four shapes counted above that takes bytes off what the
// machine moves rather than instructions off what it runs. A copy is a load
// and a store, and loading and storing are between half and four fifths of
// every byte this machine moves. The other three are counted and not done,
// each on its count.
//
// What it asks of the whole body is worked out in one walk of it before the
// first copy is looked at, and kept true as copies are taken, so that a body of
// many copies is read once and not once for each.
//
// It asks about the whole body rather than about what follows, because what
// follows in the list is not what follows in the run: a body is a flat list
// and a branch lands where it likes. Written once and not written again is
// true on every path or on none, so no path has to be walked. The first way
// this was written walked forwards until it met a branch and stopped, and
// what it took away was `let at = from` in `text.trim`, whose reads are all
// inside the loop underneath it.
//
// What it will not touch is a run that can hold what the machine keeps. A slot
// holding a handle is a root while the frame stands, and a write taken away is
// a root taken away; the copies the counts found in a loop are struct and
// number copies, so the restriction costs nothing that was measured and buys
// not having to reason about the walk.
//
// A call is not in the way of any of this. A body called from here is handed a
// frame that starts above this one's slots, so what it does it does elsewhere;
// and a host cannot reach a slot at all.
typedef struct {
    // Slots whose address is taken or that an operation names itself: left
    // alone altogether.
    bool *held;
    // How many operations write each slot, and the last that does.
    uint32_t *writes;
    uint32_t *last;
    // Whether a read goes over the edge in front of each slot, so that it is
    // of more than a run that begins or ends there.
    bool *split;
    // The reads that begin at each slot, one after another.
    uint32_t *reads;
    uint32_t *next;
} Copies;

static bool *all_false(KestArena *arena, uint32_t count) {
    bool *made = KEST_ARENA_ARRAY(arena, bool, count);
    if (made != NULL) {
        memset(made, 0, count * sizeof *made);
    }
    return made;
}

// Reads a body for the copies in it. `any` is whether there may be one to
// take: a run read or written at an index worked out while running touches
// every slot there is. Answers false when it ran out of room.
static bool read_for_copies(KestIrProgram *program, const KestIrBody *body,
                            Copies *of, bool *any) {
    uint32_t slots = body->slot_count + 1u;
    KestArena *arena = program->arena;
    *any = false;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->place != KEST_IR_NO_PLACE &&
            body->places[op->place].kind == KEST_IR_PLACE_RUN) {
            return true;
        }
    }
    of->held = all_false(arena, slots);
    of->split = all_false(arena, slots);
    of->writes = KEST_ARENA_ARRAY(arena, uint32_t, slots);
    of->last = KEST_ARENA_ARRAY(arena, uint32_t, slots);
    of->reads = KEST_ARENA_ARRAY(arena, uint32_t, slots);
    of->next = KEST_ARENA_ARRAY(arena, uint32_t, body->op_count);
    // How many reads there are over each edge, as what changes at each.
    int32_t *over = KEST_ARENA_ARRAY(arena, int32_t, slots);
    if (of->held == NULL || of->split == NULL || of->writes == NULL ||
        of->last == NULL || of->reads == NULL || of->next == NULL ||
        over == NULL) {
        return false;
    }
    memset(of->writes, 0, slots * sizeof *of->writes);
    memset(of->last, 0, slots * sizeof *of->last);
    memset(of->reads, 0xFF, slots * sizeof *of->reads);
    memset(over, 0, slots * sizeof *over);
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        uint16_t wide[2];
        if (names_slots(op, wide)) {
            for (int which = 0; which < 2; which++) {
                for (uint16_t k = 0; k < wide[which]; k++) {
                    of->held[op->imm[which] + k] = true;
                }
            }
        }
        if (op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *place = &body->places[op->place];
        if (place->kind != KEST_IR_PLACE_SLOT || place->slots == 0) {
            continue;
        }
        if (op->kind == KEST_IR_LOAD) {
            of->next[i] = of->reads[place->slot];
            of->reads[place->slot] = i;
            over[place->slot + 1u]++;
            over[place->slot + place->slots]--;
            continue;
        }
        for (uint16_t k = 0; k < place->slots; k++) {
            of->writes[place->slot + k]++;
            of->last[place->slot + k] = i;
            of->held[place->slot + k] =
                of->held[place->slot + k] || op->kind == KEST_IR_ADDR;
        }
    }
    int32_t across = 0;
    for (uint32_t i = 0; i < slots; i++) {
        across += over[i];
        of->split[i] = across > 0;
    }
    *any = true;
    return true;
}

static bool take_the_copy(KestIrProgram *program, KestIrBody *body, Copies *of,
                          uint32_t at) {
    KestIrPlace from = body->places[body->ops[at].place];
    KestIrPlace into = body->places[body->ops[at + 1].place];
    if (from.slots == 0 || from.slots != into.slots || from.type != into.type) {
        return false;
    }
    if (from.type == NULL || slots_overlap(&from, &into)) {
        return false;
    }
    // What a body is handed was written before its first operation, by whoever
    // called it: a parameter written once in the body holds two values.
    if (into.slot < body->param_slots) {
        return false;
    }
    // The run read may not be written again after the copy. Before it is
    // another matter: a write that comes first is what the copy copied. And the
    // run written is written once, which is what makes it the same value
    // wherever it is read.
    for (uint32_t k = 0; k < from.slots; k++) {
        if (of->held[from.slot + k] || of->last[from.slot + k] > at ||
            of->held[into.slot + k] || of->writes[into.slot + k] != 1) {
            return false;
        }
    }
    // A read of the whole of it or of a field of it. One that goes past either
    // end is a use this cannot follow.
    if (of->split[into.slot] || of->split[into.slot + into.slots]) {
        return false;
    }
    // Last, since it goes over the type, every case of an enum in it: no more
    // than its `spread`, which is counted for each copy.
    const KestType *own = NULL;
    kest_diags_looked(program->diags, from.type->spread);
    if (kest_type_holds_own(from.type, &own)) {
        return false;
    }
    // Pointing each read back at where the value came from. The two runs are
    // the same type and so the same shape, so a field is at the same offset
    // in both and the whole of the arithmetic is one subtraction.
    for (uint32_t k = 0; k < into.slots; k++) {
        uint32_t next = KEST_IR_NONE;
        for (uint32_t i = of->reads[into.slot + k]; i != KEST_IR_NONE;
             i = next) {
            next = of->next[i];
            KestIrPlace moved = body->places[body->ops[i].place];
            moved.slot = (uint16_t)(from.slot + k);
            uint32_t where = kest_ir_place_add(program, body, &moved);
            if (program->out_of_memory) {
                return false;
            }
            body->ops[i].place = where;
            of->next[i] = of->reads[moved.slot];
            of->reads[moved.slot] = i;
            for (uint32_t edge = 1; edge < moved.slots; edge++) {
                of->split[moved.slot + edge] = true;
            }
        }
        of->reads[into.slot + k] = KEST_IR_NONE;
    }
    body->ops[at].kind = KEST_IR_NOTHING;
    body->ops[at].effects = KEST_IR_EFFECT_NONE;
    body->ops[at + 1].kind = KEST_IR_NOTHING;
    body->ops[at + 1].effects = KEST_IR_EFFECT_NONE;
    if (from.slots > body->took_slots) {
        body->took_slots = from.slots;
    }
    return true;
}

// Reads one body, counts what is there, and changes what it has been told to
// change. Answers false only when it ran out of room; a body it cannot
// improve is one it leaves alone.
//
// Between two verifications, which is what the shape of this is for: what
// goes in is a body the verifier accepted and what comes out has to be one
// too.
// What there is to do in one body, which is a walk of it per operation for
// three of the four shapes. It happens when somebody asked and not otherwise:
// a compile nobody is reading the counts from should not pay for them, and
// what a release build does is the pass and nothing else. It was eight per
// cent of compiling `agents` before this sentence was true.
static bool count_what_there_is(KestIrProgram *program, const KestIrBody *body,
                                KestIrFound *found) {
    bool *inside = looped(program->arena, body);
    if (inside == NULL) {
        return false;
    }
    found->bodies++;
    found->ops += body->op_count;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind == KEST_IR_MAKE && op->dest != KEST_IR_NONE &&
            body->values[op->dest].read_by < body->op_count &&
            body->ops[body->values[op->dest].read_by].kind == KEST_IR_PUT) {
            found->materialized++;
            found->hot_materialized += inside[i] ? 1 : 0;
        }
        if (op->kind == KEST_IR_PUT && op->place != KEST_IR_NO_PLACE &&
            body->places[op->place].kind == KEST_IR_PLACE_SLOT &&
            !addressed(body, &body->places[op->place]) &&
            never_read_again(body, i, &body->places[op->place])) {
            found->dead_writes++;
            found->hot_dead += inside[i] ? 1 : 0;
        }
        if (op->kind != KEST_IR_LOAD || op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *place = &body->places[op->place];
        if (place->kind != KEST_IR_PLACE_SLOT) {
            continue;
        }
        // A read straight into a write of another run of slots, which is what
        // `b = a` is and what every argument written into a name is.
        if (op->dest != KEST_IR_NONE &&
            body->values[op->dest].read_by == i + 1 &&
            body->ops[i + 1].kind == KEST_IR_PUT &&
            body->ops[i + 1].place != KEST_IR_NO_PLACE &&
            body->places[body->ops[i + 1].place].kind == KEST_IR_PLACE_SLOT) {
            found->slot_copies++;
            found->hot_copies += inside[i] ? 1 : 0;
        }
        // And the same slots read again with nothing written to them and no
        // branch landing in between.
        for (uint32_t back = i; back-- > 0;) {
            const KestIrOp *was = &body->ops[back];
            if (was->kind != KEST_IR_LOAD || was->place == KEST_IR_NO_PLACE) {
                continue;
            }
            if (!same_slots(&body->places[was->place], place)) {
                continue;
            }
            if (!lands_between(body, back, i) &&
                !disturbed(body, back, i, place)) {
                found->reloads++;
                found->reloaded_slots += place->slots;
                found->hot_reloads += inside[i] ? 1 : 0;
            }
            break;
        }
    }
    return true;
}

// Reads one body, counts what is there when somebody asked, and changes what
// it has been told to change. Answers false only when it ran out of room; a
// body it cannot improve is one it leaves alone.
// A branch over a branch: `if` something `{ continue }` is a question whose
// answer jumps past a jump, and the way out took two of them where one asking
// the other way round goes straight there. The question is turned round where
// it is asked -- a whole number's `<` is its `>=`, and anything's `==` its
// `!=` -- so what the lowering makes one instruction of stays one, and asked
// the other way where it cannot be. Nothing may land on the jump that goes,
// because something arriving there would have had nowhere to go.
static KestIrKind turned_round(const KestIrOp *compare) {
    bool ordered = compare->type != NULL && !kest_is_float(compare->type) &&
                   !kest_is_a_run(compare->type) &&
                   compare->type->tag != KEST_T_TEXT;
    switch ((KestIrKind)compare->kind) {
    case KEST_IR_EQ:
        return KEST_IR_NE;
    case KEST_IR_NE:
        return KEST_IR_EQ;
    case KEST_IR_LT:
        return ordered ? KEST_IR_GE : KEST_IR_OP_COUNT;
    case KEST_IR_GE:
        return ordered ? KEST_IR_LT : KEST_IR_OP_COUNT;
    case KEST_IR_LE:
        return ordered ? KEST_IR_GT : KEST_IR_OP_COUNT;
    case KEST_IR_GT:
        return ordered ? KEST_IR_LE : KEST_IR_OP_COUNT;
    default:
        return KEST_IR_OP_COUNT;
    }
}

static bool jump_straight_out(KestIrProgram *program, KestIrBody *body) {
    // How many branches land on each operation.
    uint32_t *landings =
        KEST_ARENA_ARRAY(program->arena, uint32_t, body->op_count + 1u);
    if (landings == NULL) {
        return false;
    }
    memset(landings, 0, (body->op_count + 1u) * sizeof *landings);
    for (uint32_t i = 0; i < body->op_count; i++) {
        if (names_a_landing(&body->ops[i])) {
            landings[body->ops[i].target]++;
        }
    }
    for (uint32_t i = 0; i + 2 < body->op_count; i++) {
        KestIrOp *ask = &body->ops[i];
        KestIrOp *go = &body->ops[i + 1];
        if (ask->kind != KEST_IR_ASK || ask->imm[2] != 0 ||
            ask->target != i + 2 || ask->arg_count != 1 ||
            go->kind != KEST_IR_GO || go->target <= i + 2 ||
            go->target >= body->op_count) {
            continue;
        }
        if (landings[i + 1] != 0) {
            continue;
        }
        KestIrRef asked = body->args[ask->first_arg];
        uint32_t made =
            asked < body->value_count ? body->values[asked].made_by : 0;
        KestIrOp *compare =
            made > 0 && made <= i && body->ops[made - 1].dest == asked
                ? &body->ops[made - 1]
                : NULL;
        KestIrKind other =
            compare == NULL ? KEST_IR_OP_COUNT : turned_round(compare);
        if (other != KEST_IR_OP_COUNT && asked < body->value_count &&
            body->values[asked].read_by == i) {
            compare->kind = (uint16_t)other;
        } else {
            ask->imm[1] = ask->imm[1] != 0 ? 0 : 1;
        }
        landings[ask->target]--;
        ask->target = go->target;
        go->kind = KEST_IR_NOTHING;
    }
    return true;
}

// What a whole number can be, as the least and the most of it read the way
// a slot holds it: sixty-four bits as an `i64`. A `u64` past the top of an
// `i64` reads as below nought there, so a range of one says something about
// it only where it starts at nought or above; one that does not is a range
// of bits nothing is known about.
typedef struct {
    int64_t lo;
    int64_t hi;
} Range;

static const Range ANY_NUMBER = {INT64_MIN, INT64_MAX};

// How many times the walk goes over a body before it stops looking. Every
// loop head widens what grew to the end of the line after the first time
// round, so a body settles in a few; one that has not by this many is one
// the walk proves nothing in, which costs speed in C and nothing else.
#define MOST_RANGE_ROUNDS 32
// And the most numbers it follows at once, counted as the slots it follows
// times the places a branch lands, which is the memory it holds. A body past
// it is one whose questions are all asked.
#define MOST_RANGE_CELLS (1u << 16)
// What `read_from` has not yet been asked about a value.
#define UNREAD (KEST_IR_NONE - 1)

static bool empty_range(Range r) {
    return r.lo > r.hi;
}

static bool from_nought(Range r) {
    return r.lo >= 0;
}

static bool range_within(Range r, Range outer) {
    return r.lo >= outer.lo && r.hi <= outer.hi;
}

static Range range_meet(Range a, Range b) {
    Range r = {a.lo > b.lo ? a.lo : b.lo, a.hi < b.hi ? a.hi : b.hi};
    return r;
}

static Range range_join(Range a, Range b) {
    Range r = {a.lo < b.lo ? a.lo : b.lo, a.hi > b.hi ? a.hi : b.hi};
    return r;
}

// What fits in one width, false for a scalar that is not a whole number.
// The two widths of a slot hold anything; what a narrowing to `u64` asks is
// said where it is asked.
static bool scalar_range(uint16_t scalar, Range *out) {
    *out = ANY_NUMBER;
    switch (scalar) {
    case KEST_L_I8:
        *out = (Range){INT8_MIN, INT8_MAX};
        return true;
    case KEST_L_U8:
        *out = (Range){0, UINT8_MAX};
        return true;
    case KEST_L_I16:
        *out = (Range){INT16_MIN, INT16_MAX};
        return true;
    case KEST_L_U16:
        *out = (Range){0, UINT16_MAX};
        return true;
    case KEST_L_I32:
        *out = (Range){INT32_MIN, INT32_MAX};
        return true;
    case KEST_L_U32:
        *out = (Range){0, UINT32_MAX};
        return true;
    case KEST_L_I64:
    case KEST_L_U64:
        return true;
    default:
        return false;
    }
}

static bool whole_type(const KestType *type) {
    return type != NULL && type->tag == KEST_T_INT;
}

static bool wide_unsigned(const KestType *type) {
    return whole_type(type) && type->width == 64 && !type->is_signed;
}

static Range type_range(const KestType *type) {
    Range r = ANY_NUMBER;
    if (whole_type(type)) {
        scalar_range(kest_scalar_of(type), &r);
    } else if (type != NULL && type->tag == KEST_T_BOOL) {
        r = (Range){0, 1};
    }
    return r;
}

// One of `+`, `-` and `*` over the corners of two ranges, which is where
// each of them is least and most. False where a corner does not fit in
// sixty-four bits, and then nothing is said about the answer.
static bool range_corners(KestArith arith, Range a, Range b, Range *out) {
    int64_t at[4];
    if (!kest_arith_fits(KEST_L_I64, arith, a.lo, b.lo, &at[0]) ||
        !kest_arith_fits(KEST_L_I64, arith, a.lo, b.hi, &at[1]) ||
        !kest_arith_fits(KEST_L_I64, arith, a.hi, b.lo, &at[2]) ||
        !kest_arith_fits(KEST_L_I64, arith, a.hi, b.hi, &at[3])) {
        return false;
    }
    out->lo = at[0];
    out->hi = at[0];
    for (int k = 1; k < 4; k++) {
        out->lo = at[k] < out->lo ? at[k] : out->lo;
        out->hi = at[k] > out->hi ? at[k] : out->hi;
    }
    return true;
}

// Every bit below the highest one of a number at or above nought.
static int64_t bits_below(int64_t most) {
    uint64_t mask = (uint64_t)most;
    for (int shift = 1; shift < 64; shift <<= 1) {
        mask |= mask >> shift;
    }
    return (int64_t)mask;
}

// `+`, `-` and `*` at a type, and whether the question C asks of it -- the
// one only the two widths of a slot ask, the narrower ones being cut after
// -- always answers that it fits. What is said about the answer holds
// wherever the program went on past it.
static Range arith_range(KestIrKind kind, const KestType *type, Range a,
                         Range b, bool *proved) {
    KestArith arith = kind == KEST_IR_ADD   ? KEST_ARITH_ADD
                      : kind == KEST_IR_SUB ? KEST_ARITH_SUB
                                            : KEST_ARITH_MUL;
    Range r = ANY_NUMBER;
    bool fits = range_corners(arith, a, b, &r);
    *proved = false;
    if (wide_unsigned(type)) {
        if (!from_nought(a) || !from_nought(b)) {
            return ANY_NUMBER;
        }
        switch (arith) {
        case KEST_ARITH_ADD:
            // Two below the top of an `i64` add to below the top of a `u64`.
            *proved = true;
            return fits ? r : ANY_NUMBER;
        case KEST_ARITH_SUB:
            *proved = a.lo >= b.hi;
            return range_meet(r, (Range){0, INT64_MAX});
        case KEST_ARITH_MUL:
            *proved = fits;
            return fits ? r : ANY_NUMBER;
        }
        return ANY_NUMBER;
    }
    if (!fits) {
        return ANY_NUMBER;
    }
    *proved = whole_type(type) && type->width == 64;
    return r;
}

static Range negated_range(const KestType *type, Range a, bool *proved) {
    *proved = false;
    if (wide_unsigned(type)) {
        // Nought is the one `u64` with a negative to be.
        *proved = a.lo == 0 && a.hi == 0;
        return *proved ? a : ANY_NUMBER;
    }
    if (a.lo == INT64_MIN) {
        return ANY_NUMBER;
    }
    *proved = whole_type(type) && type->width == 64;
    return (Range){-a.hi, -a.lo};
}

// `/` and `%` of whole numbers, which stop on a divisor of nought and, for a
// quotient with a sign, on the least `i64` over minus one. Proved where
// neither can happen; C's `%` is undefined on that pair too, which is why
// the remainder asks it.
static Range divided_range(KestIrKind kind, const KestType *type, Range a,
                           Range b, bool *proved) {
    *proved = false;
    if (!type->is_signed) {
        *proved = from_nought(b) && b.lo > 0;
        if (kind == KEST_IR_MOD) {
            // Below the divisor and no more than what was divided.
            Range r = from_nought(a) ? (Range){0, a.hi} : ANY_NUMBER;
            if (from_nought(b) && b.hi > 0) {
                r = range_meet(r, (Range){0, b.hi - 1});
            }
            return r;
        }
        if (from_nought(a) && *proved) {
            return (Range){a.lo / b.hi, a.hi / b.lo};
        }
        if (from_nought(a)) {
            return (Range){0, a.hi};
        }
        if (from_nought(b) && b.lo > 1) {
            return (Range){0, (int64_t)(UINT64_MAX / (uint64_t)b.lo)};
        }
        return ANY_NUMBER;
    }
    bool nought = b.lo <= 0 && b.hi >= 0;
    bool edge = a.lo == INT64_MIN && b.lo <= -1 && b.hi >= -1;
    *proved = !nought && !edge;
    if (kind == KEST_IR_MOD) {
        // No further from nought than the divisor less one, on the side
        // of nought the number divided is on.
        // Compute the magnitude without signed overflow so the least `i64`
        // keeps its full reach of `INT64_MAX` after subtracting one.
        uint64_t low = b.lo < 0 ? (uint64_t)0 - (uint64_t)b.lo : (uint64_t)b.lo;
        uint64_t high =
            b.hi < 0 ? (uint64_t)0 - (uint64_t)b.hi : (uint64_t)b.hi;
        uint64_t bound = low > high ? low : high;
        if (bound == 0) {
            return ANY_NUMBER;
        }
        int64_t most = (int64_t)(bound - 1u);
        Range r;
        r.lo = from_nought(a) ? 0 : (a.lo < -most ? -most : a.lo);
        r.hi = a.hi <= 0 ? 0 : (a.hi > most ? most : a.hi);
        return r;
    }
    if (!*proved) {
        return ANY_NUMBER;
    }
    int64_t at[4] = {a.lo / b.lo, a.lo / b.hi, a.hi / b.lo, a.hi / b.hi};
    Range r = {at[0], at[0]};
    for (int k = 1; k < 4; k++) {
        r.lo = at[k] < r.lo ? at[k] : r.lo;
        r.hi = at[k] > r.hi ? at[k] : r.hi;
    }
    return r;
}

static Range shifted_range(KestIrKind kind, const KestType *type, Range a,
                           Range b, bool *proved) {
    int64_t bits = (int64_t)kest_scalar_bits(kest_scalar_of(type));
    *proved = b.lo >= 0 && b.hi < bits;
    if (!*proved) {
        return ANY_NUMBER;
    }
    if (kind == KEST_IR_SHL) {
        if (!from_nought(a) || a.hi > (INT64_MAX >> b.hi)) {
            return ANY_NUMBER;
        }
        return (Range){a.lo << b.lo, a.hi << b.hi};
    }
    if (from_nought(a)) {
        return (Range){a.lo >> b.hi, a.hi >> b.lo};
    }
    if (wide_unsigned(type) && b.lo >= 1) {
        return (Range){0, (int64_t)(UINT64_MAX >> b.lo)};
    }
    return ANY_NUMBER;
}

static Range bitwise_range(KestIrKind kind, Range a, Range b) {
    if (kind == KEST_IR_AND) {
        if (from_nought(a) && from_nought(b)) {
            return (Range){0, a.hi < b.hi ? a.hi : b.hi};
        }
        if (from_nought(a)) {
            return (Range){0, a.hi};
        }
        if (from_nought(b)) {
            return (Range){0, b.hi};
        }
        return ANY_NUMBER;
    }
    if (from_nought(a) && from_nought(b)) {
        return (Range){0, bits_below(a.hi > b.hi ? a.hi : b.hi)};
    }
    return ANY_NUMBER;
}

// A narrowing: what fits after it, and whether the value always did. A
// checking one stops where it does not, so what comes out fits; a meant one
// cuts, so what comes out is the value where it fits and anything of the
// width where it may not.
static Range narrowed_range(const KestIrOp *op, Range a, bool *proved) {
    uint16_t scalar = (uint16_t)(op->imm[0] & ~KEST_NARROW_FROM_U64);
    bool from_u64 = (op->imm[0] & KEST_NARROW_FROM_U64) != 0;
    Range fit;
    *proved = false;
    if (!scalar_range(scalar, &fit)) {
        return ANY_NUMBER;
    }
    if (op->imm[1] != 0) {
        // A cut at the width of a slot leaves the bits as they were.
        if (scalar == KEST_L_I64 || scalar == KEST_L_U64 ||
            range_within(a, fit)) {
            return a;
        }
        return fit;
    }
    if (scalar == KEST_L_U64 || from_u64) {
        fit.lo = fit.lo > 0 ? fit.lo : 0;
        fit.hi = scalar == KEST_L_U64 ? INT64_MAX : fit.hi;
    }
    *proved = range_within(a, fit);
    return range_meet(a, fit);
}

// The walk's own state: what each slot it follows holds at one place in the
// body, and whether that place is reached at all.
typedef struct {
    const KestIrProgram *program;
    const KestIrBody *body;
    // Slot to the number the walk follows it by, or `UINT16_MAX`.
    uint16_t *follows;
    uint32_t count;
    // Operation to the number of the landing it is, or `KEST_IR_NONE`, and
    // whether a branch going backwards lands there.
    uint32_t *landing;
    bool *head;
    uint32_t landings;
    // At each landing: what arrives by branches from above this time round,
    // what arrived from below last time round and this time, and what a head
    // held last time, for widening.
    Range *from_above;
    bool *above_live;
    Range *from_below;
    bool *below_live;
    Range *below_next;
    bool *next_live;
    Range *held;
    bool *held_live;
    // At each loop head this round, what arrived other than from below, and
    // whether the head was reached at all: with what came from below, what
    // the next round would find there.
    Range *entry;
    bool *entry_live;
    bool *head_live;
    // At each loop head, which slots the loop writes: only those are
    // widened there. One the loop leaves alone is what arrived from above
    // it, and widening it because the loop around this one grew it is how
    // a count's bound from the outer loop was lost in the inner one.
    bool *loop_writes;
    Range *now;
    bool now_live;
    Range *edge;
    Range *values;
    // Value to the operation that left it. What a value says it was made by
    // is where the body stood when it was made, which is after the operation
    // that made it.
    uint32_t *maker;
    // Value to the slot it was read straight out of, once asked.
    uint32_t *read;
    // Whether an operation writes a slot the walk follows other than by
    // putting a whole number into it, which is most of them not doing so.
    bool *writes;
    // What the body gives back, as the last round finds it: joined over
    // every way out that is reached, or anything where one of them gives
    // something other than one whole number.
    Range gives;
    bool gives_some;
    bool gives_any;
} Ranges;

static void state_join(Range *into, bool *into_live, const Range *from,
                       uint32_t count) {
    if (!*into_live) {
        memcpy(into, from, count * sizeof *into);
        *into_live = true;
        return;
    }
    for (uint32_t s = 0; s < count; s++) {
        into[s] = range_join(into[s], from[s]);
    }
}

static void send_state(Ranges *r, uint32_t from, uint32_t to,
                       const Range *state) {
    if (to >= r->body->op_count) {
        return;
    }
    uint32_t k = r->landing[to];
    if (k == KEST_IR_NONE) {
        return;
    }
    if (to > from) {
        state_join(&r->from_above[(size_t)k * r->count], &r->above_live[k],
                   state, r->count);
    } else {
        state_join(&r->below_next[(size_t)k * r->count], &r->next_live[k],
                   state, r->count);
    }
}

// A slot an operation reaches, either noted in `into` or forgotten in
// `forget`, whichever is given.
static void reached(bool *into, Range *forget, uint16_t at) {
    if (into != NULL) {
        into[at] = true;
    } else {
        forget[at] = ANY_NUMBER;
    }
}

// Every followed slot an operation may write, marked in `into`: through a
// place, or by naming the slot itself. A walk's step writes its count, which
// the walk follows on its own and is marked here only when `counts` says so.
static bool slots_written(const Ranges *r, const KestIrOp *op, bool counts,
                          bool *into, Range *forget) {
    const KestIrBody *body = r->body;
    bool any = false;
    uint16_t wide[2];
    if ((counts || op->kind != KEST_IR_NEXT) && names_slots(op, wide)) {
        for (int which = 0; which < 2; which++) {
            for (uint32_t k = 0; k < wide[which]; k++) {
                uint32_t slot = (uint32_t)op->imm[which] + k;
                if (slot < body->slot_count && r->follows[slot] != UINT16_MAX) {
                    reached(into, forget, r->follows[slot]);
                    any = true;
                }
            }
        }
    }
    if (op->place == KEST_IR_NO_PLACE || op->kind == KEST_IR_LOAD ||
        op->kind == KEST_IR_ADDR) {
        return any;
    }
    const KestIrPlace *place = &body->places[op->place];
    if (op->kind != KEST_IR_PUT && (op->effects & KEST_IR_EFFECT_WRITES) == 0) {
        return any;
    }
    uint32_t first = place->slot;
    uint32_t last = first + place->slots;
    if (place->kind == KEST_IR_PLACE_RUN) {
        // Somewhere in the fixed run, whose index both engines hold to its
        // count before the write: no further than the last of the run.
        last = place->count == 0
                   ? body->slot_count
                   : first + (uint32_t)(place->count - 1) * place->stride +
                         place->slots;
    } else if (place->kind != KEST_IR_PLACE_SLOT) {
        return any;
    }
    for (uint32_t slot = first; slot < last && slot < body->slot_count;
         slot++) {
        if (r->follows[slot] != UINT16_MAX) {
            reached(into, forget, r->follows[slot]);
            any = true;
        }
    }
    return any;
}

// Whether an operation writes a slot, other than by putting one whole number
// into it, which the walk follows. Every slot it might reach is let go.
static void let_go(Ranges *r, const KestIrOp *op, uint32_t at) {
    if (r->writes[at]) {
        slots_written(r, op, false, NULL, r->now);
    }
}

// The slot a value was read straight out of, where nothing wrote that slot
// and nothing landed between the read and `at`: what is learnt about the
// value at `at` is then learnt about the slot.
static uint32_t read_slot(const Ranges *r, KestIrRef value, uint32_t at) {
    const KestIrBody *body = r->body;
    uint32_t made = r->maker[value];
    if (made == KEST_IR_NONE) {
        return KEST_IR_NONE;
    }
    const KestIrOp *load = &body->ops[made];
    if (load->kind != KEST_IR_LOAD || load->place == KEST_IR_NO_PLACE) {
        return KEST_IR_NONE;
    }
    const KestIrPlace *place = &body->places[load->place];
    if (place->kind != KEST_IR_PLACE_SLOT || place->slots != 1 ||
        r->follows[place->slot] == UINT16_MAX) {
        return KEST_IR_NONE;
    }
    for (uint32_t i = made + 1; i <= at; i++) {
        const KestIrOp *op = &body->ops[i];
        if (r->landing[i] != KEST_IR_NONE) {
            return KEST_IR_NONE;
        }
        uint16_t wide[2];
        if (names_slots(op, wide)) {
            for (int which = 0; which < 2; which++) {
                if (wide[which] != 0 && op->imm[which] <= place->slot &&
                    place->slot < op->imm[which] + wide[which]) {
                    return KEST_IR_NONE;
                }
            }
        }
        if (op->place != KEST_IR_NO_PLACE && op->kind != KEST_IR_LOAD &&
            op->kind != KEST_IR_ADDR &&
            (op->kind == KEST_IR_PUT ||
             (op->effects & KEST_IR_EFFECT_WRITES) != 0) &&
            slots_overlap(&body->places[op->place], place)) {
            return KEST_IR_NONE;
        }
    }
    return r->follows[place->slot];
}

// The same, worked out once: a value is read only once, so it is asked about
// at one place, and nothing the walk learns changes the answer.
static uint32_t read_from(Ranges *r, KestIrRef value, uint32_t at) {
    if (r->read[value] == UNREAD) {
        r->read[value] = read_slot(r, value, at);
    }
    return r->read[value];
}

// Where `a` stands to `b` once a comparison answered: what each can still be.
// False where neither answer is possible, which is a way not taken.
static bool ordered(KestIrKind kind, Range *a, Range *b) {
    switch (kind) {
    case KEST_IR_LT:
        if (b->hi == INT64_MIN || a->lo == INT64_MAX) {
            return false;
        }
        a->hi = a->hi < b->hi - 1 ? a->hi : b->hi - 1;
        b->lo = b->lo > a->lo + 1 ? b->lo : a->lo + 1;
        break;
    case KEST_IR_LE:
        a->hi = a->hi < b->hi ? a->hi : b->hi;
        b->lo = b->lo > a->lo ? b->lo : a->lo;
        break;
    case KEST_IR_GT:
        return ordered(KEST_IR_LT, b, a);
    case KEST_IR_GE:
        return ordered(KEST_IR_LE, b, a);
    case KEST_IR_EQ:
        *a = range_meet(*a, *b);
        *b = *a;
        break;
    case KEST_IR_NE:
        if (b->lo == b->hi) {
            if (a->lo == b->lo) {
                if (a->lo == INT64_MAX) {
                    return false;
                }
                a->lo++;
            } else if (a->hi == b->lo) {
                if (a->hi == INT64_MIN) {
                    return false;
                }
                a->hi--;
            }
        }
        if (a->lo == a->hi) {
            if (b->lo == a->lo) {
                if (b->lo == INT64_MAX) {
                    return false;
                }
                b->lo++;
            } else if (b->hi == a->lo) {
                if (b->hi == INT64_MIN) {
                    return false;
                }
                b->hi--;
            }
        }
        break;
    default:
        return true;
    }
    return !empty_range(*a) && !empty_range(*b);
}

static KestIrKind answered_no(KestIrKind kind) {
    switch (kind) {
    case KEST_IR_LT:
        return KEST_IR_GE;
    case KEST_IR_LE:
        return KEST_IR_GT;
    case KEST_IR_GT:
        return KEST_IR_LE;
    case KEST_IR_GE:
        return KEST_IR_LT;
    case KEST_IR_EQ:
        return KEST_IR_NE;
    case KEST_IR_NE:
        return KEST_IR_EQ;
    default:
        return KEST_IR_OP_COUNT;
    }
}

// What a way out of a branch knows: `state` as it stands before it, narrowed
// by the comparison the branch read having answered `yes`. False for a way
// that cannot be taken.
static bool learn(Ranges *r, Range *state, const KestIrOp *compare, uint32_t at,
                  bool yes) {
    const KestIrBody *body = r->body;
    if (compare == NULL || compare->arg_count != 2 ||
        !whole_type(compare->type)) {
        return true;
    }
    KestIrKind kind = (KestIrKind)compare->kind;
    if (!yes) {
        kind = answered_no(kind);
    }
    if (kind == KEST_IR_OP_COUNT) {
        return true;
    }
    KestIrRef left = body->args[compare->first_arg];
    KestIrRef right = body->args[compare->first_arg + 1];
    if (body->values[left].slots != 1 || body->values[right].slots != 1) {
        return true;
    }
    Range a = r->values[left];
    Range b = r->values[right];
    // An unsigned comparison orders what reads below nought as an `i64`
    // above everything else, so it says something here only where both sides
    // read the same either way.
    if (!compare->type->is_signed && (!from_nought(a) || !from_nought(b))) {
        return true;
    }
    if (!ordered(kind, &a, &b)) {
        return false;
    }
    uint32_t slot = read_from(r, left, at);
    if (slot != KEST_IR_NONE) {
        state[slot] = range_meet(state[slot], a);
        if (empty_range(state[slot])) {
            return false;
        }
    }
    slot = read_from(r, right, at);
    if (slot != KEST_IR_NONE) {
        state[slot] = range_meet(state[slot], b);
        if (empty_range(state[slot])) {
            return false;
        }
    }
    return true;
}

static const KestIrOp *comparison_read(const Ranges *r, const KestIrOp *ask) {
    const KestIrBody *body = r->body;
    if (ask->arg_count != 1) {
        return NULL;
    }
    KestIrRef asked = body->args[ask->first_arg];
    if (body->values[asked].slots != 1) {
        return NULL;
    }
    if (r->maker[asked] == KEST_IR_NONE) {
        return NULL;
    }
    const KestIrOp *compare = &body->ops[r->maker[asked]];
    return answered_no((KestIrKind)compare->kind) == KEST_IR_OP_COUNT ? NULL
                                                                      : compare;
}

// What one operation leaves, as a range, and whether the question it asks
// was proved. Every operation is here, because a list of what the walk
// knows about has to be complete to be sound: one added to the language and
// not here is one whose answer is taken to be anything.
static Range operation_range(Ranges *r, const KestIrOp *op, bool *checks,
                             bool *proved) {
    const KestIrBody *body = r->body;
    Range a = ANY_NUMBER;
    Range b = ANY_NUMBER;
    if (op->arg_count >= 1) {
        a = r->values[body->args[op->first_arg]];
    }
    if (op->arg_count >= 2) {
        b = r->values[body->args[op->first_arg + 1]];
    }
    *checks = false;
    *proved = false;
    bool whole = whole_type(op->type);
    switch ((KestIrKind)op->kind) {
    case KEST_IR_CONST:
        if (op->imm[1] == 1 && op->imm[0] < body->constant_count &&
            body->constant_classes[op->imm[0]] == KEST_CONST_INT) {
            int64_t held = body->constants[op->imm[0]].integer;
            return (Range){held, held};
        }
        break;
    case KEST_IR_TRUE:
        return (Range){1, 1};
    case KEST_IR_FALSE:
        return (Range){0, 0};
    case KEST_IR_LOAD: {
        if (op->place == KEST_IR_NO_PLACE) {
            break;
        }
        const KestIrPlace *place = &body->places[op->place];
        if (place->kind == KEST_IR_PLACE_SLOT && place->slots == 1 &&
            r->follows[place->slot] != UINT16_MAX) {
            return range_meet(r->now[r->follows[place->slot]],
                              type_range(op->type));
        }
        if (place->kind == KEST_IR_PLACE_HELD && place->held_slots == 1 &&
            place->held != NULL && whole_type(op->type)) {
            return (Range){place->held[0].integer, place->held[0].integer};
        }
        break;
    }
    case KEST_IR_ADD:
    case KEST_IR_SUB:
    case KEST_IR_MUL:
        if (!whole) {
            break;
        }
        *checks = op->type->width == 64;
        return arith_range((KestIrKind)op->kind, op->type, a, b, proved);
    case KEST_IR_NEG:
        if (!whole) {
            break;
        }
        *checks = op->type->width == 64;
        return negated_range(op->type, a, proved);
    case KEST_IR_DIV:
    case KEST_IR_MOD:
        if (!whole) {
            break;
        }
        *checks = true;
        return divided_range((KestIrKind)op->kind, op->type, a, b, proved);
    case KEST_IR_SHL:
    case KEST_IR_SHR:
        if (!whole) {
            break;
        }
        *checks = true;
        return shifted_range((KestIrKind)op->kind, op->type, a, b, proved);
    case KEST_IR_AND:
    case KEST_IR_OR:
    case KEST_IR_XOR:
        if (!whole) {
            break;
        }
        return bitwise_range((KestIrKind)op->kind, a, b);
    case KEST_IR_FLIP:
        if (!whole) {
            break;
        }
        return (Range){~a.hi, ~a.lo};
    case KEST_IR_NARROW:
        *checks = op->imm[1] == 0;
        return narrowed_range(op, a, proved);
    case KEST_IR_LT:
    case KEST_IR_LE:
    case KEST_IR_GT:
    case KEST_IR_GE:
    case KEST_IR_EQ:
    case KEST_IR_NE:
    case KEST_IR_NOT:
        return (Range){0, 1};
    case KEST_IR_LEN:
    case KEST_IR_TEXT_LEN:
    case KEST_IR_STORE_COUNT:
        // `len` gives back an `i32`, and the machine counts nothing past
        // the top of one: an array, a store and a text stop growing there.
        return (Range){0, INT32_MAX};
    case KEST_IR_MEET: {
        if (op->dest == KEST_IR_NONE || body->values[op->dest].slots != 1 ||
            op->arg_count == 0) {
            break;
        }
        Range met = r->values[body->args[op->first_arg]];
        for (uint16_t k = 1; k < op->arg_count; k++) {
            met = range_join(met, r->values[body->args[op->first_arg + k]]);
        }
        return met;
    }
    case KEST_IR_CALL: {
        // What a function compiled before this one was proved to give back.
        const KestIrProgram *program = r->program;
        if (op->dest != KEST_IR_NONE && body->values[op->dest].slots == 1 &&
            op->imm[0] < program->function_count &&
            program->gives_known[op->imm[0]]) {
            Range gives = {program->gives_least[op->imm[0]],
                           program->gives_most[op->imm[0]]};
            return range_meet(gives, type_range(body->values[op->dest].type));
        }
        break;
    }
    case KEST_IR_CONST_AT:
    case KEST_IR_PUT:
    case KEST_IR_ADDR:
    case KEST_IR_MAKE:
    case KEST_IR_PART:
    case KEST_IR_TURN:
    case KEST_IR_DROP:
    case KEST_IR_IN_RUN:
    case KEST_IR_TO_FLOAT:
    case KEST_IR_TO_WHOLE:
    case KEST_IR_TO_F32:
    case KEST_IR_BITS:
    case KEST_IR_HASH:
    case KEST_IR_TEXT_AT:
    case KEST_IR_TEXT_IN:
    case KEST_IR_TEXT_SLICE:
    case KEST_IR_TEXT_REST:
    case KEST_IR_TEXT_MATCHES:
    case KEST_IR_TEXT_FIND:
    case KEST_IR_TEXT_OF:
    case KEST_IR_TEXT_JOIN:
    case KEST_IR_TEXT_FROM:
    case KEST_IR_ARRAY:
    case KEST_IR_ARRAY_NEW:
    case KEST_IR_APPEND:
    case KEST_IR_FIT:
    case KEST_IR_APPEND_TEXT:
    case KEST_IR_FIT_TEXT:
    case KEST_IR_ROOM:
    case KEST_IR_POP_LAST:
    case KEST_IR_TAKE:
    case KEST_IR_CLEAR:
    case KEST_IR_STORE_NEW:
    case KEST_IR_STORE_ADD:
    case KEST_IR_STORE_GET:
    case KEST_IR_STORE_SET:
    case KEST_IR_STORE_REMOVE:
    case KEST_IR_STORE_REF:
    case KEST_IR_NEXT:
    case KEST_IR_SEEK_FROM:
    case KEST_IR_SEEK_NEXT:
    case KEST_IR_CALL_VALUE:
    case KEST_IR_CALL_HOST:
    case KEST_IR_REGION_OPEN:
    case KEST_IR_REGION_CLOSE:
    case KEST_IR_GO:
    case KEST_IR_ASK:
    case KEST_IR_GIVE:
    case KEST_IR_BROKEN:
    case KEST_IR_NOTHING:
    case KEST_IR_OP_COUNT:
        break;
    }
    if (op->dest != KEST_IR_NONE && body->values[op->dest].slots == 1) {
        return type_range(body->values[op->dest].type);
    }
    return ANY_NUMBER;
}

// One time over the body, from the top: what each operation leaves and what
// each slot holds after it, sent along every branch. `widen` is for the
// rounds going up, where a loop head that grew grows to the end of the line;
// `found` is for the last round, which marks what it proved.
// What one way back out of the body gives, joined into what the others did.
// Only a body that gives back one whole number every way it gives anything
// says what it gives.
static void give_range(Ranges *r, const KestIrOp *op) {
    const KestIrBody *body = r->body;
    if (op->arg_count != 1 ||
        body->values[body->args[op->first_arg]].slots != 1 ||
        !whole_type(body->values[body->args[op->first_arg]].type)) {
        r->gives_any = true;
        return;
    }
    Range gives = r->values[body->args[op->first_arg]];
    r->gives = r->gives_some ? range_join(r->gives, gives) : gives;
    r->gives_some = true;
}

static void range_round(Ranges *r, bool widen, KestIrBody *marking,
                        KestIrFound *found) {
    const KestIrBody *body = r->body;
    memset(r->above_live, 0, r->landings * sizeof *r->above_live);
    memset(r->next_live, 0, r->landings * sizeof *r->next_live);
    for (uint32_t s = 0; s < r->count; s++) {
        r->now[s] = ANY_NUMBER;
    }
    r->now_live = true;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        uint32_t k = r->landing[i];
        if (k != KEST_IR_NONE) {
            bool live = r->now_live;
            size_t at = (size_t)k * r->count;
            if (r->above_live[k]) {
                state_join(r->now, &live, &r->from_above[at], r->count);
            }
            if (r->head[k]) {
                r->entry_live[k] = live;
                if (live) {
                    memcpy(&r->entry[at], r->now, r->count * sizeof *r->now);
                }
            }
            if (r->below_live[k]) {
                state_join(r->now, &live, &r->from_below[at], r->count);
            }
            r->now_live = live;
            if (r->head[k]) {
                r->head_live[k] = live;
            }
            if (r->head[k] && live) {
                if (widen && r->held_live[k]) {
                    for (uint32_t s = 0; s < r->count; s++) {
                        if (!r->loop_writes[at + s]) {
                            continue;
                        }
                        Range was = r->held[at + s];
                        Range grew = r->now[s];
                        r->now[s].lo = grew.lo < was.lo ? INT64_MIN : was.lo;
                        r->now[s].hi = grew.hi > was.hi ? INT64_MAX : was.hi;
                    }
                }
                memcpy(&r->held[at], r->now, r->count * sizeof *r->now);
                r->held_live[k] = true;
            }
        }
        if (!r->now_live) {
            if (op->dest != KEST_IR_NONE) {
                r->values[op->dest] = ANY_NUMBER;
            }
            continue;
        }
        bool checks;
        bool proved;
        Range left = operation_range(r, op, &checks, &proved);
        if (op->dest != KEST_IR_NONE) {
            r->values[op->dest] = left;
        }
        if (marking != NULL && checks) {
            found->checks++;
            if (proved) {
                found->proved++;
                marking->ops[i].proved = true;
            }
        }
        let_go(r, op, i);
        if (op->kind == KEST_IR_PUT && op->place != KEST_IR_NO_PLACE &&
            op->arg_count == 1) {
            const KestIrPlace *place = &body->places[op->place];
            KestIrRef put = body->args[op->first_arg];
            if (place->kind == KEST_IR_PLACE_SLOT && place->slots == 1 &&
                r->follows[place->slot] != UINT16_MAX &&
                body->values[put].slots == 1 &&
                whole_type(body->values[put].type)) {
                r->now[r->follows[place->slot]] = r->values[put];
            }
        }
        switch (op->kind) {
        case KEST_IR_GO:
            send_state(r, i, op->target, r->now);
            r->now_live = false;
            break;
        case KEST_IR_GIVE:
            if (marking != NULL) {
                give_range(r, op);
            }
            r->now_live = false;
            break;
        case KEST_IR_BROKEN:
            r->now_live = false;
            break;
        case KEST_IR_ASK: {
            const KestIrOp *compare = comparison_read(r, op);
            bool when = op->imm[1] != 0;
            memcpy(r->edge, r->now, r->count * sizeof *r->now);
            if (learn(r, r->edge, compare, i, when)) {
                send_state(r, i, op->target, r->edge);
            }
            r->now_live = learn(r, r->now, compare, i, !when);
            break;
        }
        case KEST_IR_NEXT: {
            uint32_t count = op->imm[0] < body->slot_count
                                 ? r->follows[op->imm[0]]
                                 : UINT16_MAX;
            uint32_t limit = op->imm[1] < body->slot_count
                                 ? r->follows[op->imm[1]]
                                 : UINT16_MAX;
            if (count == UINT16_MAX) {
                send_state(r, i, op->target, r->now);
                break;
            }
            // The count is below its limit whenever a walk steps it, so one
            // more is never past the top of what it counts in, which for
            // every count but a `u64` is at or below the top of an `i64`. A
            // `u64` one goes on past it, to where its reading as an `i64` is
            // below nought, so one that might get there is anything.
            Range *counted = &r->now[count];
            if (!whole_type(op->type) ||
                (wide_unsigned(op->type) &&
                 (counted->lo < 0 || counted->hi == INT64_MAX))) {
                *counted = ANY_NUMBER;
            } else {
                counted->lo =
                    counted->lo == INT64_MAX ? INT64_MAX : counted->lo + 1;
                counted->hi =
                    counted->hi == INT64_MAX ? INT64_MAX : counted->hi + 1;
            }
            Range bound = limit == UINT16_MAX ? ANY_NUMBER : r->now[limit];
            bool known = whole_type(op->type) &&
                         (op->type->is_signed ||
                          (from_nought(*counted) && from_nought(bound)));
            memcpy(r->edge, r->now, r->count * sizeof *r->now);
            bool going = true;
            bool leaving = true;
            if (known) {
                Range c = *counted;
                Range l = bound;
                going = ordered(KEST_IR_LT, &c, &l);
                if (going) {
                    r->edge[count] = c;
                    if (limit != UINT16_MAX) {
                        r->edge[limit] = l;
                    }
                }
                c = *counted;
                l = bound;
                leaving = ordered(KEST_IR_GE, &c, &l);
                if (leaving) {
                    r->now[count] = c;
                    if (limit != UINT16_MAX) {
                        r->now[limit] = l;
                    }
                }
            }
            if (going) {
                send_state(r, i, op->target, r->edge);
            }
            r->now_live = leaving;
            break;
        }
        case KEST_IR_SEEK_FROM:
        case KEST_IR_SEEK_NEXT:
            send_state(r, i, op->target, r->now);
            break;
        default:
            break;
        }
    }
}

// Whether another round going up would find every loop head as this one
// did. A round depends on nothing else from the one before, so a walk that
// would find them all the same has settled, and the round is not walked.
static bool heads_settled(Ranges *r) {
    for (uint32_t k = 0; k < r->landings; k++) {
        if (!r->head[k]) {
            continue;
        }
        size_t at = (size_t)k * r->count;
        bool live = r->entry_live[k];
        if (live) {
            memcpy(r->edge, &r->entry[at], r->count * sizeof *r->edge);
        }
        if (r->next_live[k]) {
            state_join(r->edge, &live, &r->below_next[at], r->count);
        }
        if (live != r->head_live[k]) {
            return false;
        }
        if (!live) {
            continue;
        }
        for (uint32_t s = 0; s < r->count; s++) {
            if (r->loop_writes[at + s]) {
                Range was = r->held[at + s];
                Range grew = r->edge[s];
                r->edge[s].lo = grew.lo < was.lo ? INT64_MIN : was.lo;
                r->edge[s].hi = grew.hi > was.hi ? INT64_MAX : was.hi;
            }
        }
        if (memcmp(r->edge, &r->held[at], r->count * sizeof *r->edge) != 0) {
            return false;
        }
    }
    return true;
}

// Whether a body has anything the walk could prove: a question its
// arithmetic asks, or a whole number it gives back that a later caller may
// learn from. Most of a program's bodies have neither, and cost nothing.
static bool worth_walking(const KestIrBody *body) {
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        bool whole = whole_type(op->type);
        switch (op->kind) {
        case KEST_IR_ADD:
        case KEST_IR_SUB:
        case KEST_IR_MUL:
        case KEST_IR_NEG:
            if (whole && op->type->width == 64) {
                return true;
            }
            break;
        case KEST_IR_DIV:
        case KEST_IR_MOD:
        case KEST_IR_SHL:
        case KEST_IR_SHR:
            if (whole) {
                return true;
            }
            break;
        case KEST_IR_NARROW:
            if (op->imm[1] == 0) {
                return true;
            }
            break;
        case KEST_IR_GIVE:
            if (body->function != KEST_IR_NONE && op->arg_count == 1 &&
                body->values[body->args[op->first_arg]].slots == 1 &&
                whole_type(body->values[body->args[op->first_arg]].type)) {
                return true;
            }
            break;
        default:
            break;
        }
    }
    return false;
}

// The range walk. Which questions a body's arithmetic asks always answer the
// same, worked out by following what each whole number can be: from the
// numbers written in the body, the counts walks keep and the limits they
// keep them under, the lengths of arrays, the remainders and masks that keep
// a number small, and what each comparison a branch reads has said on the
// way there. Where a question is proved, `proved` says so and the C backend
// writes the arithmetic without it.
//
// Only the C backend reads it, and the machine asks every question anyway:
// what the verifier proves of bytecode is that it stays inside its memory,
// and a number answered wrongly is a wrong number rather than a read past an
// end. Nor is it undefined behaviour in C: what the backend writes for a
// proved division or shift is defined whatever the numbers turn out to be.
// What holds the walk to being right is the gate and the fuzzer, which run
// every program compiled to C with the walk and with `KEST_NOOPT` and require
// the same answers and the same faults of both.
//
// A forward walk to a fixed point: rounds going up, a loop head widened to
// the end of the line once it has grown, then one round coming down from
// there that wins back what the widening gave away -- the bound a loop's own
// comparison sets -- and marks. A second round coming down proved nothing
// more over every example, regression and benchmark, so there is none.
static bool prove_ranges(KestIrProgram *program, KestIrBody *body,
                         KestIrFound *found) {
    if (!worth_walking(body)) {
        return true;
    }
    KestArena *arena = program->arena;
    Ranges r;
    memset(&r, 0, sizeof r);
    r.program = program;
    r.body = body;
    uint32_t slots = body->slot_count == 0 ? 1 : body->slot_count;
    uint32_t ops = body->op_count == 0 ? 1 : body->op_count;
    uint32_t values = body->value_count == 0 ? 1 : body->value_count;
    r.follows = KEST_ARENA_ARRAY(arena, uint16_t, slots);
    r.landing = KEST_ARENA_ARRAY(arena, uint32_t, ops);
    r.values = KEST_ARENA_ARRAY(arena, Range, values);
    r.maker = KEST_ARENA_ARRAY(arena, uint32_t, values);
    r.read = KEST_ARENA_ARRAY(arena, uint32_t, values);
    r.writes = KEST_ARENA_ARRAY(arena, bool, ops);
    if (r.follows == NULL || r.landing == NULL || r.values == NULL ||
        r.maker == NULL || r.read == NULL || r.writes == NULL) {
        return false;
    }
    for (uint32_t v = 0; v < values; v++) {
        r.maker[v] = KEST_IR_NONE;
        r.read[v] = UNREAD;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        if (body->ops[i].dest < body->value_count) {
            r.maker[body->ops[i].dest] = i;
        }
    }
    // The slots worth following: one whole number read by itself, whose
    // address nothing takes.
    for (uint32_t s = 0; s < slots; s++) {
        r.follows[s] = UINT16_MAX;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        r.landing[i] = KEST_IR_NONE;
        if (op->kind != KEST_IR_LOAD && op->kind != KEST_IR_PUT) {
            continue;
        }
        if (op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *place = &body->places[op->place];
        if (place->kind != KEST_IR_PLACE_SLOT || place->slots != 1 ||
            place->slot >= body->slot_count || !whole_type(op->type) ||
            r.follows[place->slot] != UINT16_MAX || addressed(body, place)) {
            continue;
        }
        if (r.count == UINT16_MAX) {
            break;
        }
        r.follows[place->slot] = (uint16_t)r.count++;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind == KEST_IR_NEXT && op->imm[0] < body->slot_count &&
            r.follows[op->imm[0]] == UINT16_MAX && r.count < UINT16_MAX) {
            r.follows[op->imm[0]] = (uint16_t)r.count++;
        }
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        switch (op->kind) {
        case KEST_IR_GO:
        case KEST_IR_ASK:
        case KEST_IR_NEXT:
        case KEST_IR_SEEK_FROM:
        case KEST_IR_SEEK_NEXT:
            if (op->target < body->op_count &&
                r.landing[op->target] == KEST_IR_NONE) {
                r.landing[op->target] = r.landings++;
            }
            break;
        default:
            break;
        }
    }
    uint32_t count = r.count == 0 ? 1 : r.count;
    uint32_t landings = r.landings == 0 ? 1 : r.landings;
    if ((uint64_t)count * landings > MOST_RANGE_CELLS) {
        return true;
    }
    size_t cells = (size_t)count * landings;
    r.head = KEST_ARENA_ARRAY(arena, bool, landings);
    r.from_above = KEST_ARENA_ARRAY(arena, Range, cells);
    r.above_live = KEST_ARENA_ARRAY(arena, bool, landings);
    r.from_below = KEST_ARENA_ARRAY(arena, Range, cells);
    r.below_live = KEST_ARENA_ARRAY(arena, bool, landings);
    r.below_next = KEST_ARENA_ARRAY(arena, Range, cells);
    r.next_live = KEST_ARENA_ARRAY(arena, bool, landings);
    r.held = KEST_ARENA_ARRAY(arena, Range, cells);
    r.held_live = KEST_ARENA_ARRAY(arena, bool, landings);
    r.entry = KEST_ARENA_ARRAY(arena, Range, cells);
    r.entry_live = KEST_ARENA_ARRAY(arena, bool, landings);
    r.head_live = KEST_ARENA_ARRAY(arena, bool, landings);
    r.loop_writes = KEST_ARENA_ARRAY(arena, bool, cells);
    r.now = KEST_ARENA_ARRAY(arena, Range, count);
    r.edge = KEST_ARENA_ARRAY(arena, Range, count);
    if (r.head == NULL || r.from_above == NULL || r.above_live == NULL ||
        r.from_below == NULL || r.below_live == NULL || r.below_next == NULL ||
        r.next_live == NULL || r.held == NULL || r.held_live == NULL ||
        r.entry == NULL || r.entry_live == NULL || r.head_live == NULL ||
        r.loop_writes == NULL || r.now == NULL || r.edge == NULL) {
        return false;
    }
    bool loops = false;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        // `edge` is only somewhere to forget into: no round has begun.
        r.writes[i] = slots_written(&r, op, false, NULL, r.edge);
        if (goes_back(op, i) && op->target < body->op_count) {
            uint32_t k = r.landing[op->target];
            r.head[k] = true;
            loops = true;
            for (uint32_t j = op->target; j <= i; j++) {
                slots_written(&r, &body->ops[j], true,
                              &r.loop_writes[(size_t)k * r.count], NULL);
            }
        }
    }
    // Going up, until what arrives from below stops changing. With nothing
    // going back, every landing has heard from every way in when the walk
    // reaches it, so the first round is the last.
    bool settled = !loops;
    for (int round = 0; round < MOST_RANGE_ROUNDS && !settled; round++) {
        range_round(&r, true, NULL, NULL);
        settled = heads_settled(&r);
        Range *swap = r.from_below;
        r.from_below = r.below_next;
        r.below_next = swap;
        bool *live = r.below_live;
        r.below_live = r.next_live;
        r.next_live = live;
    }
    if (!settled) {
        return true;
    }
    // And down, which a round from a fixed point keeps sound.
    range_round(&r, false, body, found);
    if (body->function < program->function_count && r.gives_some &&
        !r.gives_any) {
        program->gives_least[body->function] = r.gives.lo;
        program->gives_most[body->function] = r.gives.hi;
        program->gives_known[body->function] = true;
    }
    return true;
}

// What is worked out twice in a straight run and could not have changed in
// between, worked out once. A number is kept in a slot of its own the first
// time and read back the times after, so `grid[y * width + x]` written twice is
// one product and one sum.
//
// Only arithmetic on numbers, over slots of the frame that nothing wrote in
// between and what is written down. A read of an array or a store is not, since
// a write to another one may be a write to it. The first of them still asks
// whether it fits, and where it is asked the later ones cannot stop, so a
// program stops where it did.
//
// It goes by numbers: two operations have one number where they are the same
// operation on the same numbers, a slot's changing at each write to it. A jump
// that lands somewhere forgets them all.
typedef struct {
    uint16_t kind;
    uint16_t imm[3];
    const KestType *type;
    uint32_t of[2];
    // The operation that leaves it the first time, and how much arithmetic it
    // is: nought for what is read, and a cut to a width goes with the
    // arithmetic before it.
    uint32_t first;
    uint32_t weight;
    // What sharing it saves in instructions of the machine, whether it was
    // found not to be worth it, and the slot it is kept in once it is shared.
    int32_t saves;
    bool refused;
    int32_t kept;
    uint32_t next;
} Worked;

// How many numbers that fall in one place of the table are looked at, which
// bounds what a program written to fall in one can cost. One not found is
// worked out again.
#define MOST_LOOKED_AT 8
// The most numbers one straight run keeps, which bounds what it adds to a
// frame.
#define MOST_KEPT 16

typedef struct {
    KestIrProgram *program;
    KestIrBody *body;
    Worked *worked;
    uint32_t count;
    // Where a number falls in the table, and the last that did. What the run
    // began at is where a number from before it is told by.
    uint32_t *heads;
    uint32_t mask;
    uint32_t begun;
    // The number a value has, and the operations its arithmetic begins with
    // and is done at.
    uint32_t *number;
    uint32_t *begins;
    uint32_t *done;
    // How often each slot was written so far, how often one that is not said
    // was, and whether a slot's address is taken anywhere, after which a write
    // to it need not name it.
    uint32_t *writes;
    uint32_t anywhere;
    bool *addressed;
    bool *landed;
} Repeats;

static uint32_t numbered(Repeats *r, const Worked *what) {
    uint32_t mark = (what->kind * 31u + what->of[0]) * 2654435761u;
    mark = (mark ^ mark >> 15 ^ what->of[1]) * 2654435761u;
    mark = (mark ^ mark >> 15 ^ what->imm[0]) * 2654435761u;
    uint32_t *head = &r->heads[(mark ^ mark >> 15) & r->mask];
    uint32_t at = *head;
    for (int looked = 0;
         looked < MOST_LOOKED_AT && at != KEST_IR_NONE && at >= r->begun;
         looked++) {
        const Worked *one = &r->worked[at];
        if (one->kind == what->kind && one->type == what->type &&
            one->of[0] == what->of[0] && one->of[1] == what->of[1] &&
            memcmp(one->imm, what->imm, sizeof one->imm) == 0) {
            return at;
        }
        at = one->next;
    }
    r->worked[r->count] = *what;
    r->worked[r->count].kept = -1;
    r->worked[r->count].next = *head;
    *head = r->count;
    return r->count++;
}

// A number that costs nothing to have again: what is written down, or a slot.
static bool number_read(const Repeats *r, const KestIrOp *op, Worked *what) {
    const KestIrBody *body = r->body;
    KestValue held;
    if (op->kind == KEST_IR_CONST) {
        held = body->constants[op->imm[0]];
    } else if (op->kind == KEST_IR_LOAD && op->place != KEST_IR_NO_PLACE) {
        const KestIrPlace *place = &body->places[op->place];
        if (place->kind == KEST_IR_PLACE_SLOT && place->slots == 1 &&
            !r->addressed[place->slot]) {
            what->kind = KEST_IR_LOAD;
            what->of[0] = place->slot;
            what->of[1] = r->writes[place->slot] + r->anywhere;
            return true;
        }
        if (place->kind != KEST_IR_PLACE_HELD || place->held_slots != 1) {
            return false;
        }
        held = place->held[0];
    } else {
        return false;
    }
    uint64_t bits = 0;
    memcpy(&bits, &held, sizeof bits);
    what->kind = KEST_IR_CONST;
    what->of[0] = (uint32_t)bits;
    what->of[1] = (uint32_t)(bits >> 32);
    return true;
}

// Arithmetic on one or two numbers, and nothing between them and it.
static bool number_worked(const Repeats *r, const KestIrOp *op, uint32_t at,
                          Worked *what, uint32_t *begins) {
    if (op->kind < KEST_IR_ADD || op->kind > KEST_IR_BITS ||
        op->kind == KEST_IR_IN_RUN || op->arg_count == 0 || op->arg_count > 2 ||
        !kest_is_numeric(r->body->values[op->dest].type)) {
        return false;
    }
    what->kind = op->kind;
    what->type = op->type;
    memcpy(what->imm, op->imm, sizeof what->imm);
    what->of[1] = KEST_IR_NONE;
    const KestIrOp *before = at == 0 ? NULL : &r->body->ops[at - 1];
    what->weight = op->kind == KEST_IR_NARROW && before != NULL &&
                           before->kind >= KEST_IR_ADD &&
                           before->kind <= KEST_IR_NEG
                       ? 0
                       : 1;
    uint32_t after = at;
    uint32_t reads = 0;
    for (uint16_t a = op->arg_count; a > 0; a--) {
        KestIrRef arg = r->body->args[op->first_arg + a - 1];
        if (r->number[arg] == KEST_IR_NONE || r->done[arg] + 1 != after) {
            return false;
        }
        what->of[a - 1] = r->number[arg];
        what->weight += r->worked[r->number[arg]].weight;
        reads += r->worked[r->number[arg]].kind == KEST_IR_LOAD ? 1 : 0;
        after = r->begins[arg];
    }
    // A slot goes into the instruction that works on it where what is written
    // down is beside it, and two do for floats. A conversion of one and the
    // arithmetic of two whole numbers have their reads in front.
    if (reads == op->arg_count && (op->arg_count == 1 || op->type == NULL ||
                                   op->type->tag == KEST_T_INT)) {
        what->weight++;
    }
    *begins = after;
    return true;
}

static void slots_were_written(Repeats *r, const KestIrOp *op) {
    uint16_t wide[2];
    if (names_slots(op, wide)) {
        for (int which = 0; which < 2; which++) {
            for (uint16_t i = 0; i < wide[which]; i++) {
                r->writes[op->imm[which] + i]++;
            }
        }
    }
    if (op->kind != KEST_IR_PUT || op->place == KEST_IR_NO_PLACE) {
        return;
    }
    const KestIrPlace *place = &r->body->places[op->place];
    if (place->kind == KEST_IR_PLACE_SLOT) {
        for (uint16_t i = 0; i < place->slots; i++) {
            r->writes[place->slot + i]++;
        }
    } else if (place->kind == KEST_IR_PLACE_RUN) {
        // Somewhere in the frame, by an index worked out while running.
        r->anywhere++;
    }
}

// A read of, or a write to, the slot a shared number is kept in.
static KestIrOp kept_op(Repeats *r, KestIrKind kind, const KestType *type,
                        KestIrRef value, uint16_t slot, KestSpan span) {
    KestIrPlace place;
    memset(&place, 0, sizeof place);
    place.kind = KEST_IR_PLACE_SLOT;
    place.type = type;
    place.slots = 1;
    place.slot = slot;
    place.base = KEST_IR_NONE;
    place.index = KEST_IR_NONE;
    place.span = span;
    uint32_t named = kest_ir_place_add(r->program, r->body, &place);
    bool puts = kind == KEST_IR_PUT;
    uint32_t at =
        kest_ir_op(r->program, r->body, kind, type, &value, puts ? 1 : 0, span);
    KestIrOp made;
    memset(&made, 0, sizeof made);
    if (r->program->out_of_memory) {
        return made;
    }
    made = r->body->ops[at];
    r->body->op_count = at;
    made.place = named;
    made.dest = puts ? KEST_IR_NONE : value;
    return made;
}

// Whether a number is which one of an array is read or written. The machine
// reads an array and an index out of two slots in the one instruction, so a
// shared index saves the reads as well as the arithmetic.
static bool is_an_index(const KestIrBody *body, KestIrRef value) {
    uint32_t reader = body->values[value].read_by;
    if (reader >= body->op_count ||
        body->ops[reader].place == KEST_IR_NO_PLACE) {
        return false;
    }
    const KestIrPlace *place = &body->places[body->ops[reader].place];
    return place->kind == KEST_IR_PLACE_ELEM && place->index == value;
}

// Decides what is shared, from the end, so that the widest of what is there
// again is met before its parts. `taken` counts the operations that go with the
// one that becomes a read of the slot. Answers whether something chosen turned
// out not to be worth its slot, after which its parts may be and this is asked
// again.
static bool shared_out(Repeats *r, uint32_t *taken, uint32_t *most,
                       uint32_t *shared) {
    const KestIrBody *body = r->body;
    memset(taken, 0, body->op_count * sizeof *taken);
    for (uint32_t i = 0; i < r->count; i++) {
        r->worked[i].kept = -1;
        r->worked[i].saves = 0;
    }
    uint32_t kept = 0;
    *most = 0;
    *shared = 0;
    for (uint32_t i = body->op_count; i > 0; i--) {
        uint32_t at = i - 1;
        KestIrRef dest = body->ops[at].dest;
        uint32_t number = dest == KEST_IR_NONE ? KEST_IR_NONE : r->number[dest];
        Worked *one = number == KEST_IR_NONE ? NULL : &r->worked[number];
        if (one != NULL && one->weight > 0 && !one->refused) {
            bool index = is_an_index(body, dest);
            if (one->first == at) {
                // It is written to its slot and, unless the instruction that
                // reads the array reads it there, read back.
                one->saves -= index ? 0 : 2;
            } else {
                if (one->kept < 0 && kept < MOST_KEPT &&
                    (uint32_t)body->slot_count + kept < UINT16_MAX) {
                    one->kept = (int32_t)(body->slot_count + kept++);
                    *most = kept > *most ? kept : *most;
                    (*shared)++;
                }
                if (one->kept >= 0) {
                    one->saves += (int32_t)one->weight + (index ? 1 : -1);
                    taken[at] = at - r->begins[dest] + 1;
                    at = r->begins[dest];
                    i = at + 1;
                }
            }
        }
        if (r->landed[at]) {
            kept = 0;
        }
    }
    bool again = false;
    for (uint32_t i = 0; i < r->count; i++) {
        if (r->worked[i].kept >= 0 && r->worked[i].saves <= 0) {
            r->worked[i].refused = true;
            again = true;
        }
    }
    return again;
}

// A stretch of operations the other way about.
static void turned_over(KestIrOp *ops, uint32_t from, uint32_t to) {
    for (; to > from + 1; from++) {
        KestIrOp held = ops[from];
        ops[from] = ops[--to];
        ops[to] = held;
    }
}

static bool share_repeats(KestIrProgram *program, KestIrBody *body) {
    uint32_t many = body->op_count;
    if (many == 0 || body->value_count == 0) {
        return true;
    }
    KestArena *arena = program->arena;
    Repeats r;
    memset(&r, 0, sizeof r);
    r.program = program;
    r.body = body;
    uint32_t slots = body->slot_count == 0 ? 1 : body->slot_count;
    r.worked = KEST_ARENA_ARRAY(arena, Worked, many);
    r.number = KEST_ARENA_ARRAY(arena, uint32_t, body->value_count);
    r.begins = KEST_ARENA_ARRAY(arena, uint32_t, body->value_count);
    r.done = KEST_ARENA_ARRAY(arena, uint32_t, body->value_count);
    r.writes = KEST_ARENA_ARRAY(arena, uint32_t, slots);
    r.addressed = KEST_ARENA_ARRAY(arena, bool, slots);
    r.landed = KEST_ARENA_ARRAY(arena, bool, many + 1);
    r.mask = 15;
    while (r.mask < many) {
        r.mask = r.mask * 2 + 1;
    }
    r.heads = KEST_ARENA_ARRAY(arena, uint32_t, r.mask + 1u);
    if (r.heads == NULL || r.worked == NULL || r.number == NULL ||
        r.begins == NULL || r.done == NULL || r.writes == NULL ||
        r.addressed == NULL || r.landed == NULL) {
        return false;
    }
    memset(r.writes, 0, slots * sizeof *r.writes);
    memset(r.addressed, 0, slots * sizeof *r.addressed);
    memset(r.landed, 0, (many + 1) * sizeof *r.landed);
    memset(r.heads, 0xFF, (r.mask + 1u) * sizeof *r.heads);
    memset(r.number, 0xFF, body->value_count * sizeof *r.number);
    for (uint32_t i = 0; i < many; i++) {
        const KestIrOp *op = &body->ops[i];
        if (names_a_landing(op)) {
            r.landed[op->target] = true;
        }
        if (op->kind != KEST_IR_ADDR || op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *place = &body->places[op->place];
        if (place->kind == KEST_IR_PLACE_RUN) {
            return true;
        }
        for (uint16_t k = 0;
             place->kind == KEST_IR_PLACE_SLOT && k < place->slots; k++) {
            r.addressed[place->slot + k] = true;
        }
    }

    bool found = false;
    for (uint32_t i = 0; i < many; i++) {
        const KestIrOp *op = &body->ops[i];
        if (r.landed[i]) {
            r.begun = r.count;
        }
        if (op->dest != KEST_IR_NONE && body->values[op->dest].slots == 1) {
            Worked what;
            memset(&what, 0, sizeof what);
            what.first = i;
            uint32_t begins = i;
            if (number_read(&r, op, &what) ||
                number_worked(&r, op, i, &what, &begins)) {
                uint32_t number = numbered(&r, &what);
                r.number[op->dest] = number;
                r.begins[op->dest] = begins;
                r.done[op->dest] = i;
                found =
                    found || (what.weight > 0 && r.worked[number].first != i);
            }
        }
        slots_were_written(&r, op);
    }
    if (!found) {
        return true;
    }

    uint32_t *taken = KEST_ARENA_ARRAY(arena, uint32_t, many);
    if (taken == NULL) {
        return false;
    }
    memset(taken, 0, many * sizeof *taken);
    uint32_t most = 0;
    uint32_t shared = 0;
    for (uint32_t tries = 0; shared_out(&r, taken, &most, &shared); tries++) {
        if (tries == 3) {
            return true;
        }
    }
    if (shared == 0) {
        return true;
    }

    // The list again, with what is taken away left out. A number that is
    // shared is worked out in front of whatever was read to wait for it, an
    // array and its index the most often, so that these are still beside each
    // other for the instruction that takes both.
    KestIrOp *out = KEST_ARENA_ARRAY(arena, KestIrOp, many + shared * 2);
    uint32_t *moved = KEST_ARENA_ARRAY(arena, uint32_t, many + 1);
    bool *gone = KEST_ARENA_ARRAY(arena, bool, many);
    if (out == NULL || moved == NULL || gone == NULL) {
        return false;
    }
    memset(gone, 0, many * sizeof *gone);
    for (uint32_t i = 0; i < many; i++) {
        for (uint32_t k = 1; k < taken[i]; k++) {
            gone[i - k] = true;
        }
    }
    uint32_t written = 0;
    uint32_t run = 0;
    for (uint32_t i = 0; i < many; i++) {
        moved[i] = written;
        if (r.landed[i]) {
            run = written;
        }
        if (gone[i]) {
            continue;
        }
        KestIrOp op = body->ops[i];
        uint32_t number =
            op.dest == KEST_IR_NONE ? KEST_IR_NONE : r.number[op.dest];
        const Worked *one = number == KEST_IR_NONE ? NULL : &r.worked[number];
        if (one == NULL || one->kept < 0) {
            out[written++] = op;
            continue;
        }
        const KestType *type = body->values[op.dest].type;
        uint16_t slot = (uint16_t)one->kept;
        KestIrOp reads =
            kept_op(&r, KEST_IR_LOAD, type, op.dest, slot, op.span);
        if (taken[i] > 0) {
            out[written++] = reads;
            continue;
        }
        KestIrRef worked = kest_ir_value_add(program, body, type, 1);
        KestIrOp puts = kept_op(&r, KEST_IR_PUT, type, worked, slot, op.span);
        if (program->out_of_memory) {
            return false;
        }
        op.dest = worked;
        out[written++] = op;
        uint32_t begins = written;
        for (uint32_t wants = 1; wants > 0; begins--) {
            wants += out[begins - 1].arg_count;
            wants -= out[begins - 1].dest == KEST_IR_NONE ? 0 : 1;
        }
        uint32_t front = begins;
        while (front > run &&
               (out[front - 1].kind == KEST_IR_LOAD ||
                out[front - 1].kind == KEST_IR_CONST) &&
               out[front - 1].arg_count == 0) {
            front--;
        }
        out[written++] = puts;
        // The reads in front go behind it, in the order they were: each part
        // turned over, and then both.
        if (front < begins) {
            turned_over(out, front, begins);
            turned_over(out, begins, written);
            turned_over(out, front, written);
        }
        out[written++] = reads;
    }
    moved[many] = written;
    if (program->out_of_memory) {
        return false;
    }
    for (uint32_t i = 0; i < written; i++) {
        KestIrOp *op = &out[i];
        if (names_a_landing(op)) {
            op->target = moved[op->target];
        }
        if (op->dest != KEST_IR_NONE) {
            body->values[op->dest].made_by = i + 1;
        }
        for (uint16_t a = 0; a < op->arg_count; a++) {
            body->values[body->args[op->first_arg + a]].read_by = i;
        }
    }
    for (uint32_t i = 0; i < body->place_count; i++) {
        KestIrPlace *place = &body->places[i];
        if ((place->in_bounds || place->guarded) && place->guard_from <= many) {
            place->guard_from = moved[place->guard_from];
        }
    }
    body->ops = out;
    body->op_count = written;
    body->op_capacity = many + shared * 2;
    body->slot_count = (uint16_t)(body->slot_count + most);
    return true;
}

static bool optimize(KestIrProgram *program, KestIrBody *body,
                     KestIrFound *found) {
    if (found != NULL && program->say_found != NULL &&
        !count_what_there_is(program, body, found)) {
        return false;
    }
    // There is one way to turn the pass off and it is here rather than on the
    // command line, for the reason `KEST_PLAIN` is: compiling the same
    // program twice and requiring the same answer of both is how a
    // transformation is held to being one that keeps a program's meaning.
    // Every optimization is held that way.
    static atomic_int off = -1;
    if (kest_ir_asked_off("KEST_NOOPT", &off)) {
        return true;
    }
    // Counting first and changing after, over the body as it was written:
    // a walk that did both at once would be deciding about shapes it had
    // just made. What it says it found is what was there.
    Copies copies;
    bool any = false;
    if (!read_for_copies(program, body, &copies, &any)) {
        return false;
    }
    for (uint32_t i = 0; any && i + 1 < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind != KEST_IR_LOAD || op->place == KEST_IR_NO_PLACE ||
            body->places[op->place].kind != KEST_IR_PLACE_SLOT ||
            op->dest == KEST_IR_NONE ||
            body->values[op->dest].read_by != i + 1 ||
            body->ops[i + 1].kind != KEST_IR_PUT ||
            body->ops[i + 1].place == KEST_IR_NO_PLACE ||
            body->places[body->ops[i + 1].place].kind != KEST_IR_PLACE_SLOT) {
            continue;
        }
        if (take_the_copy(program, body, &copies, i) && found != NULL) {
            found->copies_taken++;
        }
        if (program->out_of_memory) {
            return false;
        }
    }
    if (!jump_straight_out(program, body) || !share_repeats(program, body)) {
        return false;
    }
    // Last, over the body as it will be written: what the walk proves is
    // about the operations that are left.
    KestIrFound unasked;
    memset(&unasked, 0, sizeof unasked);
    if (!program->proves) {
        return true;
    }
    return prove_ranges(program, body, found != NULL ? found : &unasked);
}
