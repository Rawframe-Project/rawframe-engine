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
    uint32_t grown = *capacity == 0 ? floor : *capacity * 2;
    void *moved = kest_arena_alloc(arena, kest_room(size, grown, 0), 16);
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
    body->places[body->place_count] = *place;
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
// Whether a value of this type can hold anything the machine keeps. A number
// made inside a working-memory block is a number afterwards; a piece of text
// made there is a place that is not there any more.
static bool can_hold(const KestType *type) {
    const KestType *what = NULL;
    return kest_type_holds_own(type, &what);
}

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

// Whether a call handed a value of this type could make it bigger: an array or
// a store, or a shape holding one anywhere inside it. Text cannot grow -- a
// piece of text is its bytes and how many, and a call is handed a copy of both
// -- and neither can a number.
static bool can_grow(const KestType *type, uint32_t depth) {
    if (type == NULL || depth > 8) {
        return type != NULL;
    }
    switch (type->tag) {
    case KEST_T_ARRAY:
    case KEST_T_STORE:
        return true;
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (can_grow(type->members[i].type, depth + 1)) {
                return true;
            }
        }
        return false;
    case KEST_T_ENUM:
        for (uint32_t c = 0; c < type->case_count; c++) {
            for (uint32_t p = 0; p < type->cases[c].payload_count; p++) {
                if (can_grow(type->cases[c].payload[p], depth + 1)) {
                    return true;
                }
            }
        }
        return false;
    case KEST_T_OPTIONAL:
    case KEST_T_FIXED:
        return can_grow(type->element, depth + 1);
    default:
        return false;
    }
}

// Whether something can be written into a value of this type that holds what
// the machine keeps. A run of bytes cannot: copying a piece of text into one
// copies the bytes, and what the block made is gone with the block. A run of
// text can, and so can a store of a shape with text in it, and so can a
// reference to one. This is what tells a keep from a copy.
static bool can_keep(const KestType *type) {
    if (type == NULL) {
        return false;
    }
    switch (type->tag) {
    case KEST_T_ARRAY:
    case KEST_T_STORE:
    case KEST_T_REF:
    case KEST_T_OPTIONAL:
        return can_hold(type->element) || can_keep(type->element);
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (can_keep(type->members[i].type)) {
                return true;
            }
        }
        return false;
    case KEST_T_ENUM:
        for (uint32_t c = 0; c < type->case_count; c++) {
            for (uint32_t p = 0; p < type->cases[c].payload_count; p++) {
                if (can_keep(type->cases[c].payload[p])) {
                    return true;
                }
            }
        }
        return false;
    case KEST_T_FIXED:
        return can_hold(type->element) || can_keep(type->element);
    default:
        return false;
    }
}

static bool value_kept(const bool *made, const KestIrBody *body,
                       const KestIrOp *op, uint16_t which) {
    if (which >= op->arg_count) {
        return false;
    }
    KestIrRef ref = body->args[op->first_arg + which];
    return ref < body->value_count && made[ref];
}

// Whether an operation on a container asks the heap for more room. `fit` and
// `set` write into what is already there and are what a `scratch { }` block
// does to a thing that outlives it; `push`, `room` and `add` ask for more.
static bool grows_the_heap(KestIrKind kind) {
    switch (kind) {
    case KEST_IR_APPEND:
    case KEST_IR_APPEND_TEXT:
    case KEST_IR_ROOM:
    case KEST_IR_STORE_ADD:
        return true;
    default:
        return false;
    }
}

const char *kest_ir_escapes(const KestIrBody *body, KestArena *arena,
                            KestSpan *where) {
    bool *made = KEST_ARENA_ARRAY(
        arena, bool, body->value_count == 0 ? 1 : body->value_count);
    bool *kept = KEST_ARENA_ARRAY(arena, bool,
                                  body->slot_count == 0 ? 1 : body->slot_count);
    uint16_t inside[16];
    uint32_t open = 0;
    if (made == NULL || kept == NULL) {
        return "there was no room to follow what a block keeps";
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        *where = op->span;
        if (op->kind == KEST_IR_REGION_OPEN) {
            if (open < sizeof(inside) / sizeof(inside[0])) {
                inside[open] = op->imm[1];
            }
            open++;
            continue;
        }
        if (op->kind == KEST_IR_REGION_CLOSE) {
            // A way out of the block rather than the end of it: the heap goes
            // back here and the block is still what a value made inside it
            // belongs to, so this one is not what stops the counting.
            if (op->imm[2] != 0) {
                continue;
            }
            if (open > 0) {
                open--;
                uint16_t from = open < sizeof(inside) / sizeof(inside[0])
                                    ? inside[open]
                                    : 0;
                for (uint16_t slot = from; slot < body->slot_count; slot++) {
                    kept[slot] = false;
                }
            }
            continue;
        }
        if (open == 0) {
            continue;
        }
        uint16_t nearest = inside[(open - 1) < 16 ? open - 1 : 15];
        const KestIrPlace *place =
            op->place == KEST_IR_NO_PLACE ? NULL : &body->places[op->place];

        // What a value is made of: something the block made, or something made
        // out of one. A comparison of two pieces of text is a truth and not a
        // piece of text, which is why the type is asked rather than the
        // operation.
        bool reads_one = false;
        for (uint16_t a = 0; a < op->arg_count; a++) {
            reads_one = reads_one || value_kept(made, body, op, a);
        }
        if (place != NULL && op->kind == KEST_IR_LOAD) {
            if (place->kind == KEST_IR_PLACE_SLOT) {
                for (uint16_t s = 0; s < place->slots; s++) {
                    uint32_t at = (uint32_t)place->slot + s;
                    reads_one =
                        reads_one || (at < body->slot_count && kept[at]);
                }
            } else if (place->base < body->value_count) {
                reads_one = reads_one || made[place->base];
            }
        }
        if (op->dest != KEST_IR_NONE && can_hold(body->values[op->dest].type) &&
            (reads_one || !passes_through(op->kind))) {
            made[op->dest] = true;
        }

        switch ((KestIrKind)op->kind) {
        case KEST_IR_PUT: {
            if (!value_kept(made, body, op, (uint16_t)(op->arg_count - 1))) {
                break;
            }
            if (place == NULL) {
                break;
            }
            if (place->kind == KEST_IR_PLACE_SLOT) {
                if (place->slot < nearest) {
                    return "this keeps what the block made in a name the "
                           "block does not own";
                }
                for (uint16_t s = 0; s < place->slots; s++) {
                    uint32_t at = (uint32_t)place->slot + s;
                    if (at < body->slot_count) {
                        kept[at] = true;
                    }
                }
                break;
            }
            if (place->base >= body->value_count || !made[place->base]) {
                return "this puts what the block made into something that "
                       "outlives it";
            }
            break;
        }
        // Everything a container is written through. The thing written into is
        // the first of what they read, and what goes in is the rest: a block's
        // own array may hold the block's own text, and nothing else may.
        case KEST_IR_APPEND:
        case KEST_IR_FIT:
        case KEST_IR_APPEND_TEXT:
        case KEST_IR_FIT_TEXT:
        case KEST_IR_ROOM:
        case KEST_IR_STORE_ADD:
        case KEST_IR_STORE_SET: {
            bool into = value_kept(made, body, op, 0);
            // And growing one that is older than the block. The heap goes
            // back where it was when the block ends, and a container that
            // outlives the block would go back with it -- not the bytes it
            // was given inside, which nobody could reach anyway, but the ones
            // it already had, because a bump arena hands out what is next and
            // what is next is above the mark. A world grown inside a block
            // was emptied by the end of it, and nothing said so. So this is
            // refused where it is written: `fit` and `set` write into room a
            // thing already has and are what a block does, and `push`, `room`
            // and `add` ask for more and are not.
            if (!into && grows_the_heap((KestIrKind)op->kind)) {
                return "this grows something that outlives the block, and "
                       "what a block takes it gives back";
            }
            for (uint16_t a = 1; a < op->arg_count; a++) {
                if (value_kept(made, body, op, a) && !into) {
                    return "this puts what the block made into something that "
                           "outlives it";
                }
            }
            break;
        }
        case KEST_IR_GIVE:
            if (value_kept(made, body, op, 0)) {
                return "this gives back what the block made, and the block "
                       "puts it away";
            }
            break;
        // A call that is handed what the block made and something older to put
        // it in. What a called body does with what it is given is its own, so
        // this is the one shape that cannot be followed and is refused
        // instead. A crossing into the host is not one of these: the host
        // keeps a block's rule itself.
        case KEST_IR_CALL:
        case KEST_IR_CALL_VALUE: {
            // A call inside a block, handed something older than the block
            // that can grow, and promising nothing about the heap. What it
            // grew would be grown in the block's memory and given back when
            // the block ends, which is the same thing refused when the
            // growth is written here -- and a call is the one shape that
            // cannot be followed, so it is refused rather than followed. A
            // callee that promises `no.alloc` cannot grow anything, which is
            // what leaves a lookup inside a block a thing a program may still
            // write.
            if (open > 0 && op->imm[2] == 0) {
                for (uint16_t a = 0; a < op->arg_count; a++) {
                    KestIrRef ref = body->args[op->first_arg + a];
                    if (ref >= body->value_count || made[ref]) {
                        continue;
                    }
                    if (can_grow(body->values[ref].type, 0)) {
                        return "this hands something that outlives the block "
                               "to a call that may grow it, and what a block "
                               "grows it gives back";
                    }
                }
            }
            bool any = false;
            for (uint16_t a = 0; a < op->arg_count; a++) {
                any = any || value_kept(made, body, op, a);
            }
            if (!any) {
                break;
            }
            for (uint16_t a = 0; a < op->arg_count; a++) {
                KestIrRef ref = body->args[op->first_arg + a];
                if (ref >= body->value_count || made[ref]) {
                    continue;
                }
                if (can_keep(body->values[ref].type)) {
                    return "this hands what the block made to something that "
                           "outlives it and could keep it";
                }
            }
            break;
        }
        default:
            break;
        }
    }
    return NULL;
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

// Whether any operation names these slots that way. Asked of the whole body,
// because one anywhere is enough to leave the run alone.
static bool named_by_hand(const KestIrBody *body, const KestIrPlace *place) {
    for (uint32_t i = 0; i < body->op_count; i++) {
        uint16_t wide[2];
        if (!names_slots(&body->ops[i], wide)) {
            continue;
        }
        for (int which = 0; which < 2; which++) {
            uint16_t named = body->ops[i].imm[which];
            if (wide[which] != 0 && named < place->slot + place->slots &&
                place->slot < named + wide[which]) {
                return true;
            }
        }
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
static bool take_the_copy(KestIrProgram *program, KestIrBody *body,
                          uint32_t at) {
    KestIrPlace from = body->places[body->ops[at].place];
    KestIrPlace into = body->places[body->ops[at + 1].place];
    if (from.slots == 0 || from.slots != into.slots || from.type != into.type) {
        return false;
    }
    if (can_hold(from.type) || can_hold(into.type)) {
        return false;
    }
    if (slots_overlap(&from, &into) || addressed(body, &from) ||
        addressed(body, &into)) {
        return false;
    }
    // What a body is handed was written before its first operation, by whoever
    // called it: a parameter written once in the body holds two values.
    if (into.slot < body->param_slots) {
        return false;
    }
    if (named_by_hand(body, &from) || named_by_hand(body, &into)) {
        return false;
    }
    // Which operations read what was written, found before anything is
    // changed: a walk that rewrote as it went would be one that had half done
    // the job when it met the thing that made it stop.
    uint32_t many = 0;
    uint32_t *reads = KEST_ARENA_ARRAY(
        program->arena, uint32_t, body->op_count == 0 ? 1 : body->op_count);
    if (reads == NULL) {
        program->out_of_memory = true;
        return false;
    }
    for (uint32_t i = 0; i < body->op_count; i++) {
        if (i == at || i == at + 1) {
            continue;
        }
        const KestIrOp *op = &body->ops[i];
        if (op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *other = &body->places[op->place];
        // The run read may not be written again after the copy. Before it is
        // another matter: a write that comes first is what the copy copied.
        if (i > at && slots_overlap(other, &from) &&
            (op->kind == KEST_IR_PUT || op->kind == KEST_IR_ADDR)) {
            return false;
        }
        if (!slots_overlap(other, &into)) {
            continue;
        }
        // And the run written is written once, which is what makes it the
        // same value wherever it is read.
        if (op->kind != KEST_IR_LOAD) {
            return false;
        }
        // A read of the whole of it or of a field of it. Anything else -- a
        // run indexed while running, a place somewhere else that overlaps --
        // is a use this cannot follow.
        if (other->kind != KEST_IR_PLACE_SLOT || other->slot < into.slot ||
            other->slot + other->slots > into.slot + into.slots) {
            return false;
        }
        reads[many++] = i;
    }
    // Pointing each read back at where the value came from. The two runs are
    // the same type and so the same shape, so a field is at the same offset
    // in both and the whole of the arithmetic is one subtraction.
    for (uint32_t k = 0; k < many; k++) {
        KestIrPlace moved = body->places[body->ops[reads[k]].place];
        moved.slot = (uint16_t)(from.slot + (moved.slot - into.slot));
        uint32_t where = kest_ir_place_add(program, body, &moved);
        if (program->out_of_memory) {
            return false;
        }
        body->ops[reads[k]].place = where;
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

static void jump_straight_out(KestIrBody *body) {
    for (uint32_t i = 0; i + 2 < body->op_count; i++) {
        KestIrOp *ask = &body->ops[i];
        KestIrOp *go = &body->ops[i + 1];
        if (ask->kind != KEST_IR_ASK || ask->imm[2] != 0 ||
            ask->target != i + 2 || ask->arg_count != 1 ||
            go->kind != KEST_IR_GO || go->target <= i + 2 ||
            go->target >= body->op_count) {
            continue;
        }
        bool landed = false;
        for (uint32_t k = 0; k < body->op_count && !landed; k++) {
            const KestIrOp *one = &body->ops[k];
            landed =
                (one->kind == KEST_IR_GO || one->kind == KEST_IR_ASK ||
                 one->kind == KEST_IR_NEXT || one->kind == KEST_IR_SEEK_FROM ||
                 one->kind == KEST_IR_SEEK_NEXT) &&
                one->target == i + 1;
        }
        if (landed) {
            continue;
        }
        KestIrRef asked = body->args[ask->first_arg];
        KestIrOp *compare = NULL;
        for (uint32_t k = i; k > 0; k--) {
            if (body->ops[k - 1].dest == asked) {
                compare = &body->ops[k - 1];
                break;
            }
        }
        KestIrKind other =
            compare == NULL ? KEST_IR_OP_COUNT : turned_round(compare);
        if (other != KEST_IR_OP_COUNT && asked < body->value_count &&
            body->values[asked].read_by == i) {
            compare->kind = (uint16_t)other;
        } else {
            ask->imm[1] = ask->imm[1] != 0 ? 0 : 1;
        }
        ask->target = go->target;
        go->kind = KEST_IR_NOTHING;
    }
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

#define WORKED_HEADS 64
// The most numbers one straight run keeps, which bounds what it adds to a
// frame.
#define MOST_KEPT 16

typedef struct {
    KestIrProgram *program;
    KestIrBody *body;
    Worked *worked;
    uint32_t count;
    uint32_t heads[WORKED_HEADS];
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
    uint32_t mark = (what->kind * 31u + what->of[0]) * 31u + what->of[1];
    uint32_t *head = &r->heads[(mark ^ mark >> 7) % WORKED_HEADS];
    for (uint32_t at = *head; at != KEST_IR_NONE; at = r->worked[at].next) {
        const Worked *one = &r->worked[at];
        if (one->kind == what->kind && one->type == what->type &&
            one->of[0] == what->of[0] && one->of[1] == what->of[1] &&
            memcmp(one->imm, what->imm, sizeof one->imm) == 0) {
            return at;
        }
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
    if (r.worked == NULL || r.number == NULL || r.begins == NULL ||
        r.done == NULL || r.writes == NULL || r.addressed == NULL ||
        r.landed == NULL) {
        return false;
    }
    memset(r.writes, 0, slots * sizeof *r.writes);
    memset(r.addressed, 0, slots * sizeof *r.addressed);
    memset(r.landed, 0, (many + 1) * sizeof *r.landed);
    memset(r.heads, 0xFF, sizeof r.heads);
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
            memset(r.heads, 0xFF, sizeof r.heads);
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
    for (uint32_t i = 0; i + 1 < body->op_count; i++) {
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
        if (take_the_copy(program, body, i) && found != NULL) {
            found->copies_taken++;
        }
        if (program->out_of_memory) {
            return false;
        }
    }
    jump_straight_out(body);
    if (!share_repeats(program, body)) {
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
