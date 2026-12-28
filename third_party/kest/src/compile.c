#include "compile.h"

#include "check.h"
#include "ir.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// What there is a most of, in one place, because a number a program can run
// into belongs where somebody can read it and not only where it is enforced.
// Every one of them is a message with the number in it, never a wrap or a
// quiet truncation, and `docs/language.md` says the same numbers.
// How many names a program may ask the host for. An extern is named in the
// instruction that calls it, in two bytes, so the sixty-five-thousand-and-
// thirty-seventh would be called as whichever one that number wraps to: the
// host's, with the program's arguments, and nothing said.
#define MAX_EXTERNS 65536
_Static_assert(MAX_EXTERNS <= (uint32_t)UINT16_MAX + 1,
               "an extern is named in an instruction in two bytes");

// How many functions a program has and how many types its values are laid out
// as, for the same reason: an instruction names either in two bytes.
#define MOST_FUNCTIONS 65536
#define MOST_LAYOUTS 65536

#define MAX_LOCALS 256
#define MAX_LOOPS 16
#define MAX_BREAKS 32
// How many places one body can wait at. A case of an enum each, and an enum
// with more than this many places to be in is a machine nobody can read.
#define MOST_WAITS 64
#define MAX_DEFERS 32
// How many working-memory blocks may be open at once in one body. Nesting is
// lexical, so this is a number a program can be refused for where it is
// written rather than one it can meet while running.
#define MAX_REGIONS 8
// How many slots a body's names hold at once, and how many slots of values it
// works on at once: an instruction names a slot, and a body says how big its
// frame and its stack are, in two bytes. Each value is held to that on its
// own, but a body holds several. Both are counted wider than this, so a body
// past it is told so with the number rather than counted round to a small one
// and refused as the compiler's mistake.
#define MOST_SLOTS UINT16_MAX
// A jump and a loop carry how far as two bytes, so this is how much code there
// can be between one and where it lands.
#define MAX_REACH UINT16_MAX

typedef struct {
    const char *name;
    // What it holds. A place says what is in it, so that a walk over the body
    // can answer that without going back to the file.
    const KestType *type;
    uint16_t slot;
    // A struct value occupies a run of slots, so a name is a place and a
    // width rather than a single index.
    uint16_t size;
    uint32_t depth;
    // The slot holds where the value is rather than the value. A walk binds
    // its name this way when the body only ever reads fields of it, so
    // reading one field of a wide struct does not copy the rest.
    bool is_address;
    // Where the name this body wrote down for it is, so that a thing known
    // after the name was written -- whether the slot holds an address -- can
    // be written into it rather than lost.
    uint32_t name_at;
    // The name is a value the chunk holds rather than a place in the frame: a
    // `let` worked out where it was written whose name the body never assigns
    // to. The frame neither builds it nor keeps it, and every reading of the
    // name is a constant. NULL for every other name.
    const KestValue *folded;
    const KestType *holds;
    // Where it was written, which is what a body says about a name when it is
    // asked which one a place belongs to.
    KestSpan span;
    // Not a name here: a function written into where it was called sees its
    // own names and no others, and a block run inside one sees the names
    // where it was written and not the function's.
    bool hidden;
    // Which function a parameter is, one more than its number, in a body
    // written for calls that hand it that one. Nought where only a run knows.
    uint32_t known;
} Local;

// How many of a function's parameters a copy of it is made for, and how many
// such copies a program is given. Past either, the call goes to the function
// as it is written, which is the same answer in more instructions.
#define MOST_KNOWN 4
#define MOST_KNOWN_COPIES 64

// A function to write again with the functions it is handed known.
typedef struct {
    // The one it is a copy of, and which function each of the first of its
    // parameters is: one more than its number, and nought for one that is
    // not known.
    uint32_t of;
    uint32_t known[MOST_KNOWN];
} KnownCopy;

// What a function of the module was written from.
typedef struct {
    const KestDecl *decl;
    const KestType *type;
    uint32_t unit;
    // The copy of a generic it is, or NULL.
    KestInstance *instance;
} Origin;

typedef struct {
    uint32_t start;
    // How many deferred statements were outstanding when the loop opened, so
    // a `break` knows which of them it is leaving.
    uint16_t deferred;
    // And how many working-memory blocks, for the same reason.
    uint16_t regions;
    uint32_t breaks[MAX_BREAKS];
    uint32_t break_count;
    // `continue` jumps forward to a pad placed after the body, because in a
    // `for` the step comes after the body and jumping to the top would skip
    // it.
    uint32_t continues[MAX_BREAKS];
    uint32_t continue_count;
} Loop;

typedef struct {
    KestProgram *program;
    KestModule *module;
    // What is being written, and where in it. A body is one concrete function:
    // one declaration, or one copy of a generic.
    KestIrProgram *ir;
    KestIrBody *body;
    // The function whose body is being compiled, which is told when it is
    // finished whether it keeps runs.
    KestChunk *compiling;
    // The values this walk has made and not yet read, innermost last. It is
    // the shape the tree has: what an expression makes is read by the
    // expression it is written inside.
    KestIrRef *values;
    uint32_t value_count;
    uint32_t value_capacity;
    // Where what is filled in goes when there is no body to fill it into.
    KestIrOp nowhere;
    // The files, so a name that is not a local can be looked up rather than
    // becoming a load from somewhere.
    const KestUnits *units;

    // Every function a program declares, by its number, and the copies of
    // them asked for so far, whose numbers follow.
    Origin *origins;
    uint32_t origin_count;
    KnownCopy copies[MOST_KNOWN_COPIES];
    uint32_t copy_count;

    Local locals[MAX_LOCALS];
    uint16_t local_count;
    uint32_t next_slot;
    uint32_t slot_high_water;
    uint32_t depth;

    Loop loops[MAX_LOOPS];
    uint32_t loop_count;
    uint32_t unit;

    // What has been deferred and not yet run, innermost last. A block runs
    // what it added when it ends; a `return` runs everything; a `break` runs
    // what the loop it is leaving added.
    const KestExpr *deferred[MAX_DEFERS];
    uint16_t defer_count;

    // The working-memory blocks this walk is inside, innermost last, each
    // with the slot holding which one it is. A `return`, a `break` or a
    // `continue` out of one closes it on the way; every other way out is the
    // machine's, because a body that is refused has no code left to run.
    uint16_t regions[MAX_REGIONS];
    uint16_t region_count;

    // Compiling an expression always leaves one value behind and compiling a
    // statement leaves none, so following the emit sites gives the exact
    // depth rather than a bound. That is held rather than said:
    // `hold_width` at every expression, and `hold_empty` at every statement.
    uint32_t stack_depth;
    uint32_t stack_high_water;
    // Whether the count was taken below nothing since the last statement.
    // Taking more off than was put on used to stop at nought and carry on,
    // which is a count that is wrong and looks right again by the end of the
    // statement -- the one way either of the two above could be kept by a
    // compiler that had lost track.
    bool lost_count;
    // One more than the last operation of the body that stored into each slot,
    // as far as `stored_to`; see `stored_into`.
    uint32_t *stored;
    uint32_t stored_room;
    // Room for what a wide value folds to, taken again for the next one in the
    // body: what a body took is given back when it ends.
    KestValue *folds;
    uint32_t folds_room;
    uint32_t stored_to;
    // Whether this body has been told it holds more than `MOST_SLOTS`, which
    // is said once, where it first did.
    bool slots_said;
    // Whether this body has been refused for going past one of the limits
    // above. What is compiled after that counts past what an instruction
    // holds, or reads a name that could not be taken, so it is no count of
    // anything the compiler got wrong: nothing more is said as the compiler's
    // fault, and the body is handed on as nothing but its end. One name too
    // many in a `match` arm was told so and then four times that the compiler
    // had lost track of it.
    bool past_a_limit;
    // Whether this body has been told it holds more than
    // `KEST_MOST_CONSTANTS`, which is said once, where it first did.
    bool constants_said;

    // A reported problem does not stop the walk, so one run reports the
    // whole file. Only running out of memory stops it, because after that
    // nothing further is true, and that is what this says.
    bool out_of_memory;

    // Whether a place in an array is wanted as what it is made of rather than
    // as an address. A statement that writes through a place and evaluates
    // something in between asks for this; everything else takes the address,
    // which is a slot fewer and is safe where nothing runs in between.
    bool place_apart;

    // How many walks written out once a turn this is inside. A name such a
    // walk counts with is a value the body holds, so a question about it has
    // an answer where it is asked.
    uint16_t unrolling;

    // The function taking a block that is being written into where it was
    // called, innermost, and how many deep that is; how deep this body goes
    // with every one of those bodies in it, by the count of `KEST_MOST_DEPTH`;
    // the lowest name that is this body's to see; and the place every
    // instruction is said to come from while what is written comes from
    // another file.
    struct Expanding *expanding;
    uint32_t expansion_depth;
    uint32_t written_depth;
    uint16_t visible_floor;
    KestSpan span_here;

    // A body that resumes: the declaration, where what it resumes from is in
    // the frame and how wide, the slot that says where it is waiting, and the
    // branch the start of the body takes to each `wait`, by the order they
    // are written in.
    // The body being compiled when it has an `ensures`, which every `return`
    // in it is held to. A function written into where it is called is held
    // to its own where it ends instead, so this is the outermost body's.
    const KestDecl *ensured;
    const KestDecl *resuming;
    uint16_t resume_slot;
    uint16_t resume_size;
    const KestType *resume_type;
    // What the body being compiled gives back, which a `try` that leaves
    // makes one of.
    const KestType *gives;
    uint16_t resume_tag_slot;
    uint32_t resume_jumps[MOST_WAITS + 1];
} Compiler;

static void refuse(Compiler *compiler, KestSpan span, const char *code,
                   const char *format, ...) {
    va_list args;
    va_start(args, format);
    kest_diags_addv(compiler->program->diags, KEST_SEVERITY_ERROR, code, span,
                    format, args);
    va_end(args);
}

// What the checker allowed and this cannot emit. Reaching one of these means
// the two halves of this compiler disagree about what a program is, which is
// this project's mistake and not the program's -- so it says so, in the words
// the emitted-code proof uses for the same kind of news. A diagnostic rather
// than an assert, because a program that trips it should be told rather than
// stopped.
static void fault(Compiler *compiler, KestSpan span, const char *what) {
    if (compiler->past_a_limit) {
        return;
    }
    kest_diags_disagree(compiler->program->diags, span, "%s", what);
}

// A limit of this file's, which is the program's to change and refuses the
// body it is met in.
static void refuse_limit(Compiler *compiler, KestSpan span, const char *format,
                         ...) {
    compiler->past_a_limit = true;
    va_list args;
    va_start(args, format);
    kest_diags_addv(compiler->program->diags, KEST_SEVERITY_ERROR, "K0502",
                    span, format, args);
    va_end(args);
}

static void stack_push(Compiler *compiler, uint32_t count) {
    compiler->stack_depth += count;
    if (compiler->stack_depth > compiler->stack_high_water) {
        compiler->stack_high_water = compiler->stack_depth;
    }
}

static void stack_pop(Compiler *compiler, uint32_t count) {
    // Stopping at nought rather than going under it, and remembering that it
    // had to: what is under nothing is not a depth, and a count that clamps
    // is one that comes back to the right answer by the end of the statement
    // whatever it did in the middle. `hold_empty` reads this.
    if (compiler->stack_depth < count) {
        compiler->lost_count = true;
    }
    compiler->stack_depth =
        compiler->stack_depth >= count ? compiler->stack_depth - count : 0;
}

// What this walk writes is a body: values, places, and operations that read
// values and leave one behind them. Nothing here writes an instruction. What a
// machine is and what a program means used to be the one file, which is why a
// second machine would have had to ask the tree again; now both read the body
// this writes. See `ir.h`.

// Where an operation is now. The list moves when it grows, so nothing holds a
// pointer into it across a write. A body that ran out of memory has nowhere to
// write, and what is filled in afterwards goes into a scrap nothing reads: the
// body is abandoned either way, and a walk that has to ask whether it is still
// writing at every place it fills something in is a walk with the question in
// forty places instead of one.
static KestIrOp *ir_at(Compiler *compiler, uint32_t at) {
    if (compiler->body == NULL || at >= compiler->body->op_count) {
        return &compiler->nowhere;
    }
    return &compiler->body->ops[at];
}

static void ir_leaves(Compiler *compiler, KestIrRef ref) {
    if (compiler->value_count == compiler->value_capacity) {
        uint32_t grown =
            compiler->value_capacity == 0 ? 16 : compiler->value_capacity * 2;
        KestIrRef *moved =
            KEST_ARENA_ARRAY(compiler->ir->arena, KestIrRef, grown);
        if (moved == NULL) {
            compiler->out_of_memory = true;
            return;
        }
        if (compiler->value_count > 0) {
            memcpy(moved, compiler->values,
                   sizeof(KestIrRef) * compiler->value_count);
        }
        compiler->values = moved;
        compiler->value_capacity = grown;
    }
    compiler->values[compiler->value_count++] = ref;
}

// One operation. It reads the top `takes` values and leaves one of `gives`
// that is `slots` wide, or leaves nothing when `slots` is nought. Answers
// where it is, so that what it carries can be filled in and a branch can be
// told where it lands.
static uint32_t ir_emit(Compiler *compiler, KestIrKind kind,
                        const KestType *type, uint16_t takes,
                        const KestType *gives, uint16_t slots, KestSpan span) {
    kest_diags_work(compiler->program->diags, 1);
    kest_diags_slots(compiler->program->diags, slots);
    // A body written in from another file is said to be where it was
    // called: its own places are in a file this chunk does not point at.
    if (compiler->span_here.length > 0) {
        span = compiler->span_here;
    }
    if (takes > compiler->value_count) {
        // Reading more than the body has made. The walk and this are out of
        // step, which is this project's mistake rather than the program's.
        fault(compiler, span, "an operation reads more than the body has made");
        takes = (uint16_t)compiler->value_count;
    }
    compiler->value_count -= takes;
    // An operation that reads nothing may come before anything was made, when
    // there is no stack yet, and an offset from a null pointer is undefined
    // even when it is nought.
    const KestIrRef *reads =
        takes == 0 ? NULL : compiler->values + compiler->value_count;
    uint32_t at = kest_ir_op(compiler->ir, compiler->body, kind, type, reads,
                             takes, span);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
        return at;
    }
    if (slots > 0) {
        KestIrRef ref =
            kest_ir_value_add(compiler->ir, compiler->body, gives, slots);
        if (compiler->ir->out_of_memory) {
            compiler->out_of_memory = true;
            return at;
        }
        ir_at(compiler, at)->dest = ref;
        ir_leaves(compiler, ref);
    }
    return at;
}

static void ir_carries(Compiler *compiler, uint32_t at, uint16_t first,
                       uint16_t second, uint16_t third) {
    KestIrOp *op = ir_at(compiler, at);
    op->imm[0] = first;
    op->imm[1] = second;
    op->imm[2] = third;
}

// A branch, with where it lands left until the walk gets there. Answers where
// the branch is, which is what `ir_lands` is given.
static uint32_t ir_go(Compiler *compiler, KestSpan span) {
    return ir_emit(compiler, KEST_IR_GO, NULL, 0, NULL, 0, span);
}

// A branch taken when the answer on top is the one named. It reads that
// answer, which is why which answer is a number the operation carries rather
// than two operations.
static uint32_t ir_ask(Compiler *compiler, bool when_true, KestSpan span) {
    uint32_t at = ir_emit(compiler, KEST_IR_ASK, NULL, 1, NULL, 0, span);
    ir_carries(compiler, at, 0, when_true ? 1 : 0, 0);
    return at;
}

// A branch that reads the top slot of a value wider than one: an `if let`
// asks the tag an optional carries and what it holds stays where it is. What
// comes back is the branch, and the value it left is on top.
static uint32_t ir_ask_leaving(Compiler *compiler, bool when_true,
                               const KestType *held, uint16_t slots,
                               KestSpan span) {
    if (slots == 0) {
        return ir_ask(compiler, when_true, span);
    }
    uint32_t at = ir_emit(compiler, KEST_IR_ASK, held, 1, held, slots, span);
    ir_carries(compiler, at, 0, when_true ? 1 : 0, slots);
    return at;
}

static void ir_lands(Compiler *compiler, uint32_t branch) {
    kest_ir_lands_here(compiler->body, branch);
}

// A branch back to where a loop began.
static void ir_go_back(Compiler *compiler, uint32_t to, KestSpan span) {
    uint32_t at = ir_go(compiler, span);
    ir_at(compiler, at)->target = to;
}

// Where the branches that leave a condition are, so that whatever the
// condition is in can send all of them to the same place. There is one per
// `&&` and `||` in it and one at the end, and no most: a condition is written
// as long as somebody writes it, and a number here would be a number that
// changes what is written without refusing anything, which is the one kind
// nobody can see.
typedef struct {
    uint32_t *at;
    uint32_t count;
    uint32_t capacity;
} Exits;

static void take_exit(Compiler *compiler, Exits *exits, uint32_t at) {
    if (exits->count == exits->capacity) {
        uint32_t grown = exits->capacity == 0 ? 8 : exits->capacity * 2;
        uint32_t *moved =
            KEST_ARENA_ARRAY(compiler->ir->arena, uint32_t, grown);
        if (moved == NULL) {
            compiler->out_of_memory = true;
            return;
        }
        if (exits->count > 0) {
            memcpy(moved, exits->at, sizeof(uint32_t) * exits->count);
        }
        exits->at = moved;
        exits->capacity = grown;
    }
    exits->at[exits->count++] = at;
}

static Exits one_exit(Compiler *compiler, uint32_t at) {
    Exits exits = {NULL, 0, 0};
    take_exit(compiler, &exits, at);
    return exits;
}

// Telling a list of branches where they land. There are two lists -- the ones
// a condition left and the ones a `continue` left -- and one walk over them.
static void land_each(Compiler *compiler, const uint32_t *at, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        ir_lands(compiler, at[i]);
    }
}

static void land_exits(Compiler *compiler, const Exits *exits) {
    land_each(compiler, exits->at, exits->count);
}

static const char *span_text(Compiler *compiler, KestSpan span) {
    return kest_span_text(compiler->program->source, span);
}

static Local *local_called(Compiler *compiler, const char *name,
                           size_t length) {
    Local *found = NULL;
    uint16_t i = compiler->local_count;
    for (; i > compiler->visible_floor && found == NULL; i--) {
        Local *local = &compiler->locals[i - 1];
        if (!local->hidden && kest_word_same(local->name, name, length)) {
            found = local;
        }
    }
    kest_diags_looked(compiler->program->diags,
                      (uint32_t)(compiler->local_count - i));
    return found;
}

static Local *find_local(Compiler *compiler, KestSpan span) {
    return local_called(compiler, span_text(compiler, span), span.length);
}

// Locals are a stack, so a slot is the position and a scope is dropped by
// rewinding the count. The high water mark is the frame size.
static uint16_t type_slots(const KestType *type) {
    return type == NULL || type->slots == 0 ? 1 : type->slots;
}

// Tells the body that some of its slots are taken for something from here on.
static void slots_named(Compiler *compiler, uint32_t slot, uint32_t slots) {
    if (compiler->body != NULL && !compiler->past_a_limit &&
        slot + slots <= UINT16_MAX) {
        kest_diags_slots(compiler->program->diags, slots);
        kest_ir_slots_named(compiler->ir, compiler->body, slot, slots);
    }
}

// A slot with no name, for what `for` needs to keep between iterations.
static uint16_t reserve_slot(Compiler *compiler, uint16_t size) {
    uint32_t slot = compiler->next_slot;
    compiler->next_slot += size;
    if (compiler->next_slot > compiler->slot_high_water) {
        compiler->slot_high_water = compiler->next_slot;
    }
    slots_named(compiler, slot, size);
    // Cut to what an instruction holds only in a body `hold_slots` refuses,
    // which never runs.
    return (uint16_t)slot;
}

// A body past `MOST_SLOTS`, said where it first went past: at the name that
// took its names past it, or at the value that took what it works on past
// it. One that went past where nothing is named, a slot a `for`, a `match` or
// a call written in place keeps, is said at the next value or name after it,
// or where the function is declared when nothing comes after.
static void hold_slots(Compiler *compiler, KestSpan span) {
    if (compiler->slots_said) {
        return;
    }
    if (compiler->slot_high_water > MOST_SLOTS) {
        compiler->slots_said = true;
        refuse_limit(
            compiler, span,
            "a function's names hold at most %u slots at once, and here "
            "they hold %u",
            MOST_SLOTS, compiler->slot_high_water);
    } else if (compiler->stack_high_water > MOST_SLOTS) {
        compiler->slots_said = true;
        refuse_limit(
            compiler, span,
            "a function works on at most %u slots of values at once, and "
            "here it works on %u",
            MOST_SLOTS, compiler->stack_high_water);
    } else {
        return;
    }
    kest_diags_suggest(compiler->program->diags,
                       "`[T]` holds that many on the heap and is a handle");
}

static uint16_t value_slots(const KestType *type);

// A name for slots that are already somewhere, which is what a match arm
// gives what the case it answered was carrying.
static void bind_local(Compiler *compiler, KestSpan span, uint16_t slot,
                       const KestType *type) {
    if (compiler->local_count == MAX_LOCALS) {
        refuse_limit(compiler, span, "a function holds at most %d names",
                     MAX_LOCALS);
        return;
    }
    Local *local = &compiler->locals[compiler->local_count];
    memset(local, 0, sizeof *local);
    local->name = kest_arena_strndup(compiler->program->arena,
                                     span_text(compiler, span), span.length);
    if (local->name == NULL) {
        // A local is found by its name, so one without a name is a slot
        // nothing can reach and a pointer everything that looks for it would
        // read. So a local is counted only once it has its name, here and in
        // the two below: one counted first was left in the list nameless when
        // the copy was refused, and the next lookup read through it.
        compiler->out_of_memory = true;
        return;
    }
    compiler->local_count++;
    local->slot = slot;
    local->type = type;
    local->size = value_slots(type);
    local->depth = compiler->depth;
}

// A name for a value the chunk holds. It takes no slot, so the frame is the
// size it would be if the name had not been written -- which is the point:
// nothing builds it and nothing keeps it.
static void hold_local(Compiler *compiler, KestSpan span, const KestType *type,
                       const KestValue *values, uint16_t slots) {
    if (compiler->local_count == MAX_LOCALS) {
        refuse_limit(compiler, span, "a function holds at most %d names",
                     MAX_LOCALS);
        return;
    }
    Local *local = &compiler->locals[compiler->local_count];
    memset(local, 0, sizeof *local);
    local->name = kest_arena_strndup(compiler->program->arena,
                                     span_text(compiler, span), span.length);
    if (local->name == NULL) {
        compiler->out_of_memory = true;
        return;
    }
    compiler->local_count++;
    local->size = slots;
    local->depth = compiler->depth;
    local->folded = values;
    local->holds = type;
}

// A name the body declared, written down beside the places that reach it, so
// that a walk over a body can say which name a slot belongs to without going
// back to the file. Nothing lowering does reads them; what reads them is
// anything asking a body about itself.
static uint32_t remember_name(Compiler *compiler, const Local *local) {
    KestIrName name = {0};
    name.name = local->name;
    name.type = local->type != NULL ? local->type : local->holds;
    name.slot = local->slot;
    name.slots = local->size;
    name.by_address = local->is_address;
    name.span = local->span;
    uint32_t at = kest_ir_name_add(compiler->ir, compiler->body, &name);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
    }
    return at;
}

static uint16_t declare_local(Compiler *compiler, KestSpan span,
                              const KestType *type) {
    if (compiler->local_count == MAX_LOCALS) {
        refuse_limit(compiler, span, "a function holds at most %d names",
                     MAX_LOCALS);
        return 0;
    }
    // Slots are reused between scopes and between functions, so everything a
    // name holds is written here rather than left over from the last one.
    Local *local = &compiler->locals[compiler->local_count];
    memset(local, 0, sizeof *local);
    local->name = kest_arena_strndup(compiler->program->arena,
                                     span_text(compiler, span), span.length);
    if (local->name == NULL) {
        compiler->out_of_memory = true;
        return 0;
    }
    compiler->local_count++;
    // Cut only in a body `hold_slots` refuses below.
    local->slot = (uint16_t)compiler->next_slot;
    local->type = type;
    local->size = type_slots(type);
    local->depth = compiler->depth;

    slots_named(compiler, compiler->next_slot, local->size);
    compiler->next_slot += local->size;
    if (compiler->next_slot > compiler->slot_high_water) {
        compiler->slot_high_water = compiler->next_slot;
    }
    hold_slots(compiler, span);
    local->span = span;
    local->name_at = remember_name(compiler, local);
    return local->slot;
}

// How many slots a value of this type occupies on the stack. Nothing is zero
// except a call that returns nothing.
static uint16_t value_slots(const KestType *type) {
    if (type == NULL || type->tag == KEST_T_VOID) {
        return 0;
    }
    return type->slots == 0 ? 1 : type->slots;
}

// Where the module keeps this type's memory layout, which is what an array
// element is and what a write through an address writes.
static uint16_t layout_of(Compiler *compiler, const KestType *type) {
    int32_t index = kest_module_layout(compiler->module, type);
    if (index < 0) {
        compiler->out_of_memory = true;
        return 0;
    }
    return (uint16_t)index;
}

// The type a slot the walk made for itself holds: a count, an index, how many
// there are. Every place says what it holds, and one the program did not write
// still holds something.
static const KestType *whole_type(Compiler *compiler) {
    return kest_find_type(compiler->program, "i64", 3);
}

static const KestType *truth_type(Compiler *compiler) {
    return kest_find_type(compiler->program, "bool", 4);
}

// A run of slots in the frame. A name is one, and so is a field of one,
// because a struct is laid out flat.
static uint32_t slot_place(Compiler *compiler, uint16_t slot, uint16_t size,
                           const KestType *type, KestSpan span) {
    KestIrPlace place = {0};
    place.kind = KEST_IR_PLACE_SLOT;
    place.type = type;
    place.slots = size;
    place.slot = slot;
    place.span = span;
    uint32_t at = kest_ir_place_add(compiler->ir, compiler->body, &place);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
    }
    return at;
}

static void ir_place_of(Compiler *compiler, uint32_t at, uint32_t place) {
    ir_at(compiler, at)->place = place;
    if (place < compiler->body->place_count) {
        kest_diags_slots(compiler->program->diags,
                         compiler->body->places[place].slots);
    }
}

// How many values, or slots, are under the one on top of `values` of them. None
// where there is none on top either: a body whose memory or whose work ran out
// is walked to its end with nothing more put on the stack.
static uint32_t ir_under(uint32_t values) {
    return values == 0 ? 0 : values - 1;
}

// A value this walk has made and not yet read, counted from the top.
static KestIrRef ir_top(Compiler *compiler, uint32_t back) {
    if (back >= compiler->value_count) {
        return KEST_IR_NONE;
    }
    return compiler->values[compiler->value_count - 1 - back];
}

// One of a fixed run in the frame, at an index worked out while running, or
// `slots` of one from `slot` on: a field of one is fewer than the stride.
static uint32_t run_place(Compiler *compiler, uint16_t slot, uint16_t stride,
                          uint16_t count, uint16_t slots,
                          const KestType *element, KestSpan span) {
    KestIrPlace place = {0};
    place.kind = KEST_IR_PLACE_RUN;
    place.type = element;
    place.slots = slots;
    place.slot = slot;
    place.stride = stride;
    place.count = count;
    // A run in the frame is slots rather than bytes, so there is no layout to
    // name: what a layout says is how a host lays a value out in memory.
    place.layout = 0;
    place.index = ir_top(compiler, 0);
    place.base = KEST_IR_NONE;
    place.span = span;
    uint32_t at = kest_ir_place_add(compiler->ir, compiler->body, &place);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
    }
    return at;
}

// Inside memory the host laid out: an address, how far into it, and what is
// there. `index` is a value when one of a run is wanted and nothing when the
// address is already the one.
static uint32_t at_place(Compiler *compiler, KestIrRef base, KestIrRef index,
                         uint16_t offset, uint16_t stride, uint16_t count,
                         uint16_t layout, const KestType *type, KestSpan span) {
    KestIrPlace place = {0};
    place.kind = KEST_IR_PLACE_AT;
    place.type = type;
    place.slots = value_slots(type);
    place.layout = layout;
    place.offset = offset;
    place.stride = stride;
    place.count = count;
    place.base = base;
    place.index = index;
    place.span = span;
    uint32_t at = kest_ir_place_add(compiler->ir, compiler->body, &place);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
    }
    return at;
}

// One of an array or of a store, as the handle and which one. What reaches it
// is worked out where it is read or written and not before.
static uint32_t elem_place(Compiler *compiler, KestIrRef base, KestIrRef index,
                           uint16_t offset, const KestType *element,
                           KestSpan span) {
    KestIrPlace place = {0};
    place.kind = KEST_IR_PLACE_ELEM;
    place.type = element;
    place.slots = value_slots(element);
    place.layout = layout_of(compiler, element);
    place.offset = offset;
    place.base = base;
    place.index = index;
    place.span = span;
    uint32_t at = kest_ir_place_add(compiler->ir, compiler->body, &place);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
    }
    return at;
}

// An element place made one of a run inside the element, at the index above
// the element's: how far apart the run's are and how many, and the place
// `bytes` into one of them.
static void in_the_run(Compiler *compiler, uint32_t place, uint16_t stride,
                       uint16_t count, uint16_t bytes) {
    if (count == 0 || compiler->out_of_memory) {
        return;
    }
    KestIrPlace *at = &compiler->body->places[place];
    at->offset = (uint16_t)(at->offset + bytes);
    at->stride = stride;
    at->count = count;
}

// Reading what is at an address, which is one value made of what was there.
static void load_at(Compiler *compiler, uint16_t offset, const KestType *type,
                    KestSpan span) {
    uint32_t held =
        at_place(compiler, ir_top(compiler, 0), KEST_IR_NONE, offset, 0, 0,
                 layout_of(compiler, type), type, span);
    uint32_t at =
        ir_emit(compiler, KEST_IR_LOAD, type, 1, type, value_slots(type), span);
    ir_place_of(compiler, at, held);
}

// The address of one of a run at an address: a step of that many bytes, with
// how many there are so that stepping past the end is a refusal rather than a
// read.
static void offset_addr(Compiler *compiler, uint16_t stride, uint16_t count,
                        const KestType *element, KestSpan span) {
    // A step to one of a run is a stride and how many there are; nothing is
    // read here, so no layout is asked for.
    uint32_t held = at_place(compiler, ir_top(compiler, 1), ir_top(compiler, 0),
                             0, stride, count, 0, element, span);
    uint32_t at = ir_emit(compiler, KEST_IR_ADDR, element, 2, NULL, 1, span);
    ir_place_of(compiler, at, held);
}

// Reading a run of slots into a value, and writing a value into one. What the
// machine does about a run of one and a run of many, and about two runs that
// sit next to each other, is the backend's: here a read is a read.
static void load_slots(Compiler *compiler, uint16_t slot, uint16_t size,
                       const KestType *type, KestSpan origin) {
    uint32_t place = slot_place(compiler, slot, size, type, origin);
    uint32_t at = ir_emit(compiler, KEST_IR_LOAD, type, 0, type, size, origin);
    ir_place_of(compiler, at, place);
}

static void store_slots(Compiler *compiler, uint16_t slot, uint16_t size,
                        const KestType *type, KestSpan origin) {
    uint32_t place = slot_place(compiler, slot, size, type, origin);
    uint32_t at = ir_emit(compiler, KEST_IR_PUT, type, 1, NULL, 0, origin);
    ir_place_of(compiler, at, place);
}

// A place is a run of slots that a name reaches by arithmetic. `v` is one and
// so is `v.a.b`, because a struct is laid out flat, so reading a field costs
// an addition rather than a load.
// An index written down, or -1 when it was not. How many of them is known, so
// one of them at a written place is a slot like a field is.
static int64_t written_index(Compiler *compiler, const KestExpr *expr) {
    if (expr->kind != KEST_EXPR_INT) {
        return -1;
    }
    const char *digits = span_text(compiler, expr->span);
    int64_t at = 0;
    for (uint32_t i = 0; i < expr->span.length; i++) {
        at = at * 10 + (digits[i] - '0');
        if (at > 65535) {
            return -1;
        }
    }
    return at;
}

static bool resolve_place(Compiler *compiler, const KestExpr *expr,
                          uint16_t *slot, uint16_t *size) {
    // One of that many, at a place written down, is where the run is plus how
    // far in: the same arithmetic a field of a struct is.
    if (expr->kind == KEST_EXPR_INDEX && expr->index.object->type != NULL &&
        expr->index.object->type->tag == KEST_T_FIXED) {
        const KestType *run = expr->index.object->type;
        int64_t at = written_index(compiler, expr->index.index);
        uint16_t base = 0;
        uint16_t run_size = 0;
        if (at >= 0 && (uint64_t)at < run->count &&
            resolve_place(compiler, expr->index.object, &base, &run_size)) {
            uint16_t stride = value_slots(run->element);
            *slot = (uint16_t)(base + at * stride);
            *size = stride;
            return true;
        }
        return false;
    }
    if (expr->kind == KEST_EXPR_NAME) {
        Local *local = find_local(compiler, expr->span);
        if (local == NULL || local->is_address || local->folded != NULL) {
            return false;
        }
        *slot = local->slot;
        *size = local->size;
        return true;
    }
    if (expr->kind != KEST_EXPR_FIELD) {
        return false;
    }

    uint16_t base = 0;
    uint16_t base_size = 0;
    if (!resolve_place(compiler, expr->field.object, &base, &base_size)) {
        return false;
    }
    const KestMember *member = kest_member_called(
        compiler->program, expr->field.object->type,
        span_text(compiler, expr->field.name), expr->field.name.length);
    if (member == NULL) {
        return false;
    }
    *slot = base + member->offset;
    *size = value_slots(member->type);
    return true;
}

// Which operation an operator that compares is. What instruction that becomes
// is the backend's question, because the answer depends on what is being
// compared rather than on what was written.
static KestIrKind compare_kind(KestTokenKind op) {
    switch (op) {
    case KEST_TOK_LT:
        return KEST_IR_LT;
    case KEST_TOK_LTEQ:
        return KEST_IR_LE;
    case KEST_TOK_GT:
        return KEST_IR_GT;
    case KEST_TOK_GTEQ:
        return KEST_IR_GE;
    case KEST_TOK_EQEQ:
        return KEST_IR_EQ;
    case KEST_TOK_BANGEQ:
        return KEST_IR_NE;
    default:
        return KEST_IR_OP_COUNT;
    }
}

static bool dividing_can_leave(const KestType *type) {
    return type != NULL && type->tag == KEST_T_INT && type->is_signed;
}

// Whether every value of one type is a value of another, which is what says a
// cast between them has nothing to cut. A `bool` is nought or one and fits in
// all of them. An unsigned value is nought upwards, so it fits an unsigned type
// of at least its width and a signed one wider than it; a signed value can be
// under nought, which no unsigned type holds.
static bool every_value_fits(const KestType *from, const KestType *to) {
    if (from == NULL || to == NULL || to->tag != KEST_T_INT) {
        return false;
    }
    if (from->tag == KEST_T_BOOL) {
        return true;
    }
    if (from->tag != KEST_T_INT) {
        return false;
    }
    if (!from->is_signed) {
        return to->is_signed ? from->width < to->width
                             : from->width <= to->width;
    }
    return to->is_signed && from->width <= to->width;
}

// A result wider than its type is not the answer the type describes, so the
// program stops there: it overflowed. Sixty-four bits is the slot, so nothing
// is cut there, and arithmetic that wide asks the question itself. Whether
// the arithmetic before it takes it into itself is the backend's question and
// is asked there.
static void ir_narrow(Compiler *compiler, const KestType *type, KestSpan span) {
    if (type == NULL || type->width == 64 ||
        (type->tag != KEST_T_INT && type->tag != KEST_T_FLAGS)) {
        return;
    }
    uint32_t at = ir_emit(compiler, KEST_IR_NARROW, type, 1, type, 1, span);
    ir_carries(compiler, at, kest_scalar_of(type), 0, 0);
}

// The same cut where what is past the width is meant to go: the bits a `<<`
// moves out, and `~` of a number narrower than a slot.
static void ir_wrap(Compiler *compiler, const KestType *type, KestSpan span) {
    if (type == NULL || type->width == 64 ||
        (type->tag != KEST_T_INT && type->tag != KEST_T_FLAGS)) {
        return;
    }
    uint32_t at = ir_emit(compiler, KEST_IR_NARROW, type, 1, type, 1, span);
    ir_carries(compiler, at, kest_scalar_of(type), 1, 0);
}

// Copies the content of a string, resolving escapes. The span is the
// characters between the quotes, or one run of them when the string was
// written with holes in it.
// What a string literal holds, and what a number literal is worth. Both are
// the lexer's to know, because both are about how a thing is spelled.
static const char *literal_text(Compiler *compiler, KestSpan span,
                                size_t *length) {
    const char *text = kest_literal_text(
        compiler->program->arena, compiler->program->source, span, length);
    if (text == NULL) {
        compiler->out_of_memory = true;
        return "";
    }
    return text;
}

static void emit_constant(Compiler *compiler, KestValue value,
                          KestConstClass class, const KestType *type,
                          KestSpan span);
static void close_regions(Compiler *compiler, uint16_t from, bool leaving,
                          KestSpan span);
static void compile_expr(Compiler *compiler, const KestExpr *expr);
static void compile_block(Compiler *compiler, const KestBlock *block);
static void run_deferred(Compiler *compiler, uint16_t from, KestSpan span);
static uint16_t reserve_slot(Compiler *compiler, uint16_t size);

// A set is the bits it has names for, and nothing else: its text names those,
// a walk of it visits those, and a host that hands one in with any other bit
// set is refused. So what is on the stack is put through them with `kind`:
// `&` keeps the named bits of a number made into a set, and `^` flips the
// named bits of one, where flipping the whole width set bits no name covers
// and made a set that wrote itself as one it did not equal.
static void through_named(Compiler *compiler, const KestType *set,
                          KestIrKind kind, KestSpan span) {
    KestValue named = {0};
    named.integer =
        (int64_t)(set->case_count >= 64 ? ~(uint64_t)0
                                        : ((uint64_t)1 << set->case_count) - 1);
    emit_constant(compiler, named, KEST_CONST_INT, set, span);
    stack_pop(compiler, 1);
    ir_emit(compiler, kind, set, 2, set, 1, span);
}

// A constant is written into every use of it rather than loaded, which is
// what makes it a constant rather than a variable nobody assigns to.
// A function named where a value is wanted is which function it is. The
// checker settled which one, and its symbol is what it was compiled under, so
// nothing is chosen twice.
static bool compile_function_value(Compiler *compiler, const KestExpr *expr) {
    const KestType *type = expr->type;
    if (type == NULL || type->tag != KEST_T_FN || type->symbol == NULL) {
        return false;
    }
    int32_t index = kest_module_find(compiler->module, type->symbol);
    if (index < 0) {
        fault(compiler, expr->span,
              "this names a function that was never "
              "compiled");
        return true;
    }
    // Written down as one that a call through a value may enter. What such a
    // call costs is the worst of these and nothing else, because this is the
    // only place a function becomes a value.
    compiler->module->functions[index]->as_value = true;
    KestValue which = {0};
    which.integer = index;
    emit_constant(compiler, which, KEST_CONST_FN, type, expr->span);
    return true;
}

// A value is laid out flat, so a constant that is a struct is a push a scalar,
// each with what its bits mean beside it. The machine never reads that; the
// disassembler does, the other backend does -- it writes a piece of text as
// text only where this says one is, and every other slot as the bits it holds
// -- and so will the verifier. So it says one wherever one is: inside an
// optional, and inside the case of an enum the value's own tag names. And it
// writes exactly as many as the type takes, a struct with nothing in it being
// one, because a description one short puts every field after it one out.
static void value_classes(const KestType *type, const KestValue *values,
                          uint8_t *classes, uint32_t *at) {
    if (type != NULL && type->tag == KEST_T_STRUCT && type->member_count > 0) {
        for (uint32_t i = 0; i < type->member_count; i++) {
            value_classes(type->members[i].type, values, classes, at);
        }
        return;
    }
    if (type != NULL && type->tag == KEST_T_FIXED) {
        for (uint32_t i = 0; i < type->count; i++) {
            value_classes(type->element, values, classes, at);
        }
        return;
    }
    // A piece of text is two slots: what it is made of, and how many bytes
    // that is.
    if (type != NULL && type->tag == KEST_T_TEXT) {
        classes[(*at)++] = KEST_CONST_TEXT;
        classes[(*at)++] = KEST_CONST_INT;
        return;
    }
    if (type != NULL && type->tag == KEST_T_OPTIONAL) {
        value_classes(type->element, values, classes, at);
        classes[(*at)++] = KEST_CONST_INT;
        return;
    }
    if (type != NULL && type->tag == KEST_T_ENUM && type->slots > 1) {
        uint32_t tag_at = *at;
        for (uint32_t s = 0; s < type->slots; s++) {
            classes[tag_at + s] = KEST_CONST_INT;
        }
        int64_t tag = values[tag_at].integer;
        if (tag >= 0 && (uint64_t)tag < type->case_count) {
            const KestVariantType *variant = &type->cases[tag];
            for (uint32_t p = 0; p < variant->payload_count; p++) {
                uint32_t piece = tag_at + variant->offsets[p];
                value_classes(variant->payload[p], values, classes, &piece);
            }
        }
        *at = tag_at + type->slots;
        return;
    }
    classes[(*at)++] = type == NULL                ? KEST_CONST_INT
                       : type->tag == KEST_T_FLOAT ? KEST_CONST_FLOAT
                       : type->tag == KEST_T_FN    ? KEST_CONST_FN
                                                   : KEST_CONST_INT;
}

// The run put in the chunk beside the code, with what each of its slots means
// beside it, and where it starts.
// A body's values past `KEST_MOST_CONSTANTS`, said at the one that took it
// past. An instruction names a value in two bytes, and one past them named
// another from the start of the body's: a function reading two tables of
// 32768 answered with a number out of the first where it wrote `7`. Added all
// the same, so what is counted there is what was written.
static void hold_constants(Compiler *compiler, uint32_t count, KestSpan span) {
    uint32_t holds = compiler->body->constant_count + count;
    if (holds <= KEST_MOST_CONSTANTS || compiler->constants_said) {
        return;
    }
    compiler->constants_said = true;
    refuse_limit(compiler, span,
                 "a function holds at most %u constant values, counting every "
                 "element of a table it reads, and here it holds %u",
                 KEST_MOST_CONSTANTS, holds);
    kest_diags_suggest(compiler->program->diags,
                       "read the tables from more than one function, or hold "
                       "one in a `[T]`");
}

static bool constant_run(Compiler *compiler, const KestType *type,
                         const KestValue *values, uint16_t slots, KestSpan span,
                         uint32_t *first) {
    hold_constants(compiler, slots, span);
    // Worked out into this rather than into a block of the arena:
    // `kest_chunk_constant_run` copies what it is handed into the
    // chunk, so nothing here outlives the call, and a block taken for it is a
    // block nobody reads and nothing gives back. Sixteen for the same reason
    // the values take sixteen, which is that a run wider than that is a table
    // rather than a value.
    // Nought to start with, because that is what a block of the arena arrives
    // as and what `value_classes` leaves the slots it does not reach: a
    // description read past what was written into it is a constant whose kind
    // is whatever the stack held, and two builds of one program would mark
    // differently.
    uint8_t held[16] = {0};
    uint8_t *classes = held;
    if (slots > (uint16_t)(sizeof(held) / sizeof(held[0]))) {
        classes = KEST_ARENA_ARRAY(compiler->ir->arena, uint8_t, slots);
        if (classes == NULL) {
            compiler->out_of_memory = true;
            return false;
        }
    }
    uint32_t at = 0;
    value_classes(type, values, classes, &at);
    *first = kest_ir_constants_add(compiler->ir, compiler->body, values,
                                   classes, slots);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
        return false;
    }
    return true;
}

// What was worked out, counted where it is put into the chunk. Three places
// give a chunk a value it did not have to build -- an expression written where
// it stands, one of a run read at a position, and a name the frame does not
// hold -- and a count kept in three places is three answers the day one of
// them moves.
static void counted_fold(Compiler *compiler, uint16_t slots) {
    if (compiler->body == NULL) {
        return;
    }
    compiler->body->folded++;
    compiler->body->folded_slots += slots;
}

static void emit_value_slots(Compiler *compiler, const KestType *type,
                             const KestValue *values, uint16_t slots,
                             KestSpan span) {
    // One of them is one push. A run of them is one instruction and one copy,
    // because a table of sixty-four numbers should not cost sixty-four
    // instructions every time it is read.
    uint32_t first = 0;
    if (!constant_run(compiler, type, values, slots, span, &first)) {
        return;
    }
    stack_push(compiler, slots);
    uint32_t at = ir_emit(compiler, KEST_IR_CONST, type, 0, type, slots, span);
    ir_carries(compiler, at, (uint16_t)first, slots, 0);
}

// A piece of text the body holds, which is two values: what it is made of and
// how many bytes that is.
static void emit_text_constant(Compiler *compiler, const char *bytes,
                               size_t length, const KestType *type,
                               KestSpan span) {
    KestValue held[2] = {{0}, {0}};
    held[0].text = bytes == NULL ? "" : bytes;
    held[1].integer = bytes == NULL ? 0 : (int64_t)length;
    emit_value_slots(compiler, type, held, 2, span);
}

// One value the body holds. The same operation as a run of them, because one
// is a run of one and a backend that writes a shorter instruction for it is
// the one that knows that.
static void emit_constant(Compiler *compiler, KestValue value,
                          KestConstClass class, const KestType *type,
                          KestSpan span) {
    uint8_t held = (uint8_t)class;
    hold_constants(compiler, 1, span);
    uint32_t first =
        kest_ir_constants_add(compiler->ir, compiler->body, &value, &held, 1);
    if (compiler->ir->out_of_memory) {
        compiler->out_of_memory = true;
        return;
    }
    stack_push(compiler, 1);
    uint32_t at = ir_emit(compiler, KEST_IR_CONST, type, 0, type, 1, span);
    ir_carries(compiler, at, (uint16_t)first, 1, 0);
}

// A value of the right width and nothing in it, for a place a value belongs
// and the program was already refused for what is there. Every stage after the
// one that refused counts slots, so a hole left where a value goes is the
// compiler telling a reader about its own arithmetic rather than about their
// program.
static void emit_nothing_wide(Compiler *compiler, const KestType *type,
                              KestSpan span) {
    uint16_t slots = value_slots(type);
    if (slots == 0) {
        slots = 1;
    }
    KestValue nothing[16] = {{0}};
    if (slots > (uint16_t)(sizeof(nothing) / sizeof(nothing[0]))) {
        stack_push(compiler, slots);
        return;
    }
    emit_value_slots(compiler, type, nothing, slots, span);
}

// Where a value of so many slots is worked out to see whether it is a constant.
// What comes of it is copied out, and the next to ask is given the same room:
// most are no constant, and a frame of a wide array is asked about at every
// place that reads it.
static KestValue *folding_room(Compiler *compiler, uint16_t slots) {
    if (slots > compiler->folds_room) {
        compiler->folds =
            KEST_ARENA_ARRAY(compiler->ir->arena, KestValue, slots);
        compiler->folds_room = compiler->folds == NULL ? 0 : slots;
    }
    return compiler->folds;
}

// Anything that is a constant when it is written down: a name, a field of one,
// an element of one. Nothing is copied into slots to be read back out.
static bool compile_folded(Compiler *compiler, const KestExpr *expr) {
    uint16_t slots = value_slots(expr->type);
    if (expr->type == NULL || slots == 0) {
        return false;
    }
    // A name that is a constant was worked out where it was declared, so this
    // reads what came of that rather than working it out again. Without it a
    // wide constant read forty times was folded forty times, which the count
    // of folds says out loud.
    if ((expr->kind == KEST_EXPR_NAME || expr->kind == KEST_EXPR_FIELD) &&
        !kest_begins_in_body(expr)) {
        const KestSymbol *named = kest_lookup_global(
            compiler->program, span_text(compiler, expr->span),
            expr->span.length);
        if (named != NULL && named->is_const && named->folded != NULL &&
            named->folded_slots == slots) {
            emit_value_slots(compiler, expr->type, named->folded, slots,
                             expr->span);
            return true;
        }
    }
    // Worked out into this rather than into a block of the arena. Most of what
    // reaches here is not a constant at all -- ninety-one askings to nineteen
    // answers in one example -- and a block taken for each of those is a block
    // nobody reads and nothing gives back. What comes of a fold is written
    // into the chunk, so nothing needs to outlive this.
    KestValue held[16];
    KestValue *values = held;
    if (slots > (uint16_t)(sizeof(held) / sizeof(held[0]))) {
        values = folding_room(compiler, slots);
        if (values == NULL) {
            return false;
        }
    }
    const char *why = NULL;
    if (kest_fold_const(compiler->program, expr, values, slots, &why, NULL) !=
        slots) {
        return false;
    }
    counted_fold(compiler, slots);
    emit_value_slots(compiler, expr->type, values, slots, expr->span);
    return true;
}

static void compile_constant(Compiler *compiler, const KestExpr *expr) {
    const char *name = span_text(compiler, expr->span);

    if (compile_function_value(compiler, expr)) {
        return;
    }

    const KestSymbol *symbol =
        kest_lookup_global(compiler->program, name, expr->span.length);
    // Worked out where it was declared, so every use of it reads what is
    // already there: a constant read five times is folded once, and what is
    // wrong with one is said once.
    if (symbol != NULL && symbol->is_const && symbol->folded != NULL) {
        emit_value_slots(compiler, symbol->type, symbol->folded,
                         (uint16_t)symbol->folded_slots, expr->span);
        return;
    }
    if (symbol != NULL && symbol->is_const && symbol->would_not_fold) {
        // Said once, at the declaration. A use of a constant that could not be
        // worked out is not a second thing wrong with the program -- but it is
        // still a value where a value is wanted, and leaving nothing behind
        // left the stage after this one disagreeing with itself and saying so
        // in the words it keeps for a fault of its own, about a program
        // somebody had merely written wrongly. What goes there is nothing of
        // the right width: the program is refused, so nothing runs it, and
        // what it is worth is that everything after it counts.
        emit_nothing_wide(compiler, symbol->type, expr->span);
        return;
    }
    if (symbol != NULL && symbol->is_const) {
        uint16_t slots = value_slots(symbol->type);
        KestValue *values = KEST_ARENA_ARRAY(compiler->ir->arena, KestValue,
                                             slots == 0 ? 1 : slots);
        const char *why = NULL;
        if (values == NULL) {
            compiler->out_of_memory = true;
            return;
        }
        // Worked out in the file it was written in. What a literal is worth is
        // read out of the source at the span it stands at, and a constant from
        // another module has spans into that module's file -- read against this
        // one they name whatever bytes happen to be at those offsets, which is
        // a number nobody wrote.
        const KestSource *reading = compiler->program->source;
        if (symbol->source != NULL) {
            compiler->program->source = symbol->source;
        }
        bool never = false;
        uint32_t filled = kest_fold_const(compiler->program, symbol->value,
                                          values, slots, &why, &never);
        compiler->program->source = reading;
        if (filled != slots) {
            // Two refusals rather than one. A constant made of itself or
            // divided by nought is a mistake in what was written, and one that
            // asks for a choice or a call is a rule of this language -- the
            // first is fixed where it is and the second is written another way
            // altogether. A reader is told either way; a tool sorting refusals
            // could not tell them apart while both were `K0504`.
            if (never) {
                refuse(compiler, expr->span, "K0510",
                       "`%.*s` is made while running, so it is not a constant",
                       (int)expr->span.length, name);
            } else {
                refuse(compiler, expr->span, "K0504",
                       "`%.*s` is not worked out where it is written",
                       (int)expr->span.length, name);
            }
            kest_diags_suggest(compiler->program->diags, "%s",
                               why != NULL
                                   ? why
                                   : "a constant is a number, a truth or a "
                                     "piece of text, and arithmetic on those "
                                     "and on other constants");
            return;
        }
        emit_value_slots(compiler, symbol->type, values, slots, expr->span);
        return;
    }

    fault(compiler, expr->span,
          "this is a name that is not a local, a constant or a function");
}

// Whether a name is used for nothing but reading fields of it. A walk binds
// its name to where the element is when that holds, so a body that wants one
// field of a wide struct does not copy the rest of it.
//
// It is the whole body or nothing: one use of the name on its own -- passed,
// returned, compared, assigned to -- and the name has to be a value.
static bool reads_only_fields(Compiler *compiler, const KestBlock *block,
                              const char *name, size_t length,
                              bool fields_are_fine);

// Both sides here are runs of the source with no nought at either end, which
// is why this is written out rather than asking `kest_word_same`: that one
// takes a name this compiler holds against a word a file wrote, and the walk
// this serves is comparing one word a file wrote against another.
static bool name_is(Compiler *compiler, const KestExpr *expr, const char *name,
                    size_t length) {
    return expr != NULL && expr->kind == KEST_EXPR_NAME &&
           expr->span.length == length &&
           memcmp(span_text(compiler, expr->span), name, length) == 0;
}

static bool expr_reads_only_fields(Compiler *compiler, const KestExpr *expr,
                                   const char *name, size_t length,
                                   bool fields_are_fine) {
    if (expr == NULL) {
        return true;
    }
    if (name_is(compiler, expr, name, length)) {
        return false;
    }
    switch (expr->kind) {
    case KEST_EXPR_FIELD:
        // The one shape that is allowed: the name, and a field of it. Asked
        // the other way, with `fields_are_fine` off, no shape is allowed and
        // the answer is whether the name is mentioned at all.
        if (name_is(compiler, expr->field.object, name, length)) {
            return fields_are_fine;
        }
        return expr_reads_only_fields(compiler, expr->field.object, name,
                                      length, fields_are_fine);
    case KEST_EXPR_UNARY:
        return expr_reads_only_fields(compiler, expr->unary.operand, name,
                                      length, fields_are_fine);
    case KEST_EXPR_BINARY:
        return expr_reads_only_fields(compiler, expr->binary.left, name, length,
                                      fields_are_fine) &&
               expr_reads_only_fields(compiler, expr->binary.right, name,
                                      length, fields_are_fine);
    case KEST_EXPR_CALL:
        if (!expr_reads_only_fields(compiler, expr->call.callee, name, length,
                                    fields_are_fine)) {
            return false;
        }
        for (uint32_t i = 0; i < expr->call.arg_count; i++) {
            if (!expr_reads_only_fields(compiler, expr->call.args[i], name,
                                        length, fields_are_fine)) {
                return false;
            }
        }
        return true;
    case KEST_EXPR_INDEX:
        return expr_reads_only_fields(compiler, expr->index.object, name,
                                      length, fields_are_fine) &&
               expr_reads_only_fields(compiler, expr->index.index, name, length,
                                      fields_are_fine);
    case KEST_EXPR_ARRAY:
        for (uint32_t i = 0; i < expr->array.count; i++) {
            if (!expr_reads_only_fields(compiler, expr->array.items[i], name,
                                        length, fields_are_fine)) {
                return false;
            }
        }
        return true;
    case KEST_EXPR_TEXT:
        for (uint32_t i = 0; i < expr->text.count; i++) {
            if (!expr_reads_only_fields(compiler, expr->text.parts[i].value,
                                        name, length, fields_are_fine)) {
                return false;
            }
        }
        return true;
    case KEST_EXPR_MATCH: {
        for (uint32_t i = 0; i < expr->choose->subject_count; i++) {
            if (!expr_reads_only_fields(compiler, expr->choose->subjects[i],
                                        name, length, fields_are_fine)) {
                return false;
            }
        }
        for (uint32_t a = 0; a < expr->choose->arm_count; a++) {
            const KestArm *arm = &expr->choose->arms[a];
            if (!expr_reads_only_fields(compiler, arm->value, name, length,
                                        fields_are_fine) ||
                !reads_only_fields(compiler, &arm->body, name, length,
                                   fields_are_fine)) {
                return false;
            }
        }
        return true;
    }
    case KEST_EXPR_IF: {
        const KestBranch *branch = expr->branch;
        return expr_reads_only_fields(compiler, branch->condition, name, length,
                                      fields_are_fine) &&
               expr_reads_only_fields(compiler, branch->then_value, name,
                                      length, fields_are_fine) &&
               reads_only_fields(compiler, &branch->then_body, name, length,
                                 fields_are_fine) &&
               expr_reads_only_fields(compiler, branch->otherwise, name, length,
                                      fields_are_fine) &&
               expr_reads_only_fields(compiler, branch->else_value, name,
                                      length, fields_are_fine) &&
               reads_only_fields(compiler, &branch->else_body, name, length,
                                 fields_are_fine);
    }
    // What a block does is done where it is written, by names of its own.
    case KEST_EXPR_BLOCK:
        for (uint32_t i = 0; i < expr->lambda->param_count; i++) {
            KestSpan named = expr->lambda->params[i];
            if (named.length == length &&
                memcmp(span_text(compiler, named), name, length) == 0) {
                return false;
            }
        }
        return expr_reads_only_fields(compiler, expr->lambda->value, name,
                                      length, fields_are_fine) &&
               reads_only_fields(compiler, &expr->lambda->body, name, length,
                                 fields_are_fine);
    case KEST_EXPR_TRY:
        return expr_reads_only_fields(compiler, expr->unary.operand, name,
                                      length, fields_are_fine);
    case KEST_EXPR_NAME:
    case KEST_EXPR_INT:
    case KEST_EXPR_FLOAT:
    case KEST_EXPR_STRING:
    case KEST_EXPR_BYTE:
    case KEST_EXPR_BOOL:
    case KEST_EXPR_NONE:
        return true;
    }
    return true;
}

static bool reads_only_fields(Compiler *compiler, const KestBlock *block,
                              const char *name, size_t length,
                              bool fields_are_fine) {
    for (uint32_t i = 0; i < block->count; i++) {
        const KestStmt *stmt = block->items[i];
        switch (stmt->kind) {
        case KEST_STMT_LET:
            // A name declared over the top of it makes what follows about
            // something else, which this does not try to tell apart.
            if (stmt->let.name.length == length &&
                memcmp(span_text(compiler, stmt->let.name), name, length) ==
                    0) {
                return false;
            }
            if (!expr_reads_only_fields(compiler, stmt->let.value, name, length,
                                        fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_ASSIGN:
            // Writing a field of it is writing, not reading.
            if (stmt->assign.target != NULL &&
                stmt->assign.target->kind == KEST_EXPR_FIELD &&
                name_is(compiler, stmt->assign.target->field.object, name,
                        length)) {
                return false;
            }
            if (!expr_reads_only_fields(compiler, stmt->assign.target, name,
                                        length, fields_are_fine) ||
                !expr_reads_only_fields(compiler, stmt->assign.value, name,
                                        length, fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_EXPR:
            if (!expr_reads_only_fields(compiler, stmt->value, name, length,
                                        fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_WHILE:
            if (!expr_reads_only_fields(compiler, stmt->loop.condition, name,
                                        length, fields_are_fine) ||
                !reads_only_fields(compiler, &stmt->loop.body, name, length,
                                   fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_FOR:
            if (!expr_reads_only_fields(compiler, stmt->each->sequence, name,
                                        length, fields_are_fine) ||
                !expr_reads_only_fields(compiler, stmt->each->until, name,
                                        length, fields_are_fine) ||
                !reads_only_fields(compiler, &stmt->each->body, name, length,
                                   fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_RETURN:
            if (!expr_reads_only_fields(compiler, stmt->result, name, length,
                                        fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_BLOCK:
        // A block of working memory is a block: what is written inside one is
        // written. It fell into a `default` here, so a body that named the
        // thing being walked inside a `scratch { }` was read as naming
        // nothing and the loop bound its element by address. Written out with
        // no `default` now, the way every list here that has to be complete
        // is, so a statement added to the language stops the build rather
        // than going quietly missing from two walks.
        case KEST_STMT_SCRATCH:
            if (!reads_only_fields(compiler, &stmt->block, name, length,
                                   fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_WAIT:
            break;
        case KEST_STMT_DEFER:
            if (!expr_reads_only_fields(compiler, stmt->value, name, length,
                                        fields_are_fine)) {
                return false;
            }
            break;
        case KEST_STMT_BREAK:
        case KEST_STMT_CONTINUE:
            break;
        }
    }
    return true;
}

// Whether anything in here could write into an array. There is no global
// mutable state in this language (the implementation's rule is the
// language's rule too), so a write reaches an array only through a name in
// scope or through a call that was handed one. Both are refused rather than
// told apart, because telling two handles apart is a question this compiler
// does not ask.
static bool writes_no_arrays(Compiler *compiler, const KestBlock *block);

// Whether a value of this type can reach an array, a store or a reference --
// anywhere inside it, not only at the top. A call handed one of those can write
// what the loop above is walking, and a call handed a struct that holds one can
// do exactly the same thing: `Holder { items: [Item] }` is a handle wearing a
// struct. The walk used to stop at the top, so a body that passed the holder
// was read as touching nothing and the loop bound its element by address. The
// element then changed under the body's copy, which is the one thing a value
// is promised not to do.
static bool holds_a_handle(const KestType *type, uint32_t depth) {
    // A shape can name itself through a reference, so the walk is bounded.
    // Anything that deep holds one of these long before it gets here.
    if (type == NULL || depth > 8) {
        return type != NULL;
    }
    switch (type->tag) {
    case KEST_T_ARRAY:
    case KEST_T_STORE:
    case KEST_T_REF:
        return true;
    case KEST_T_STRUCT:
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (holds_a_handle(type->members[i].type, depth + 1)) {
                return true;
            }
        }
        return false;
    case KEST_T_ENUM:
        for (uint32_t c = 0; c < type->case_count; c++) {
            for (uint32_t p = 0; p < type->cases[c].payload_count; p++) {
                if (holds_a_handle(type->cases[c].payload[p], depth + 1)) {
                    return true;
                }
            }
        }
        return false;
    case KEST_T_OPTIONAL:
    case KEST_T_FIXED:
        return holds_a_handle(type->element, depth + 1);
    default:
        return false;
    }
}

static bool expr_writes_no_arrays(Compiler *compiler, const KestExpr *expr) {
    if (expr == NULL) {
        return true;
    }
    switch (expr->kind) {
    case KEST_EXPR_CALL:
        // A block, and a function that takes one, are written in here: what
        // they do to an array they see is done by this body.
        if (kest_takes_a_block(expr->call.callee->type) ||
            (expr->call.callee->type != NULL &&
             expr->call.callee->type->tag == KEST_T_FN &&
             expr->call.callee->type->block)) {
            return false;
        }
        for (uint32_t i = 0; i < expr->call.arg_count; i++) {
            if (holds_a_handle(expr->call.args[i]->type, 0)) {
                return false;
            }
            if (!expr_writes_no_arrays(compiler, expr->call.args[i])) {
                return false;
            }
        }
        return expr_writes_no_arrays(compiler, expr->call.callee);
    case KEST_EXPR_UNARY:
        return expr_writes_no_arrays(compiler, expr->unary.operand);
    case KEST_EXPR_BINARY:
        return expr_writes_no_arrays(compiler, expr->binary.left) &&
               expr_writes_no_arrays(compiler, expr->binary.right);
    case KEST_EXPR_FIELD:
        return expr_writes_no_arrays(compiler, expr->field.object);
    case KEST_EXPR_INDEX:
        return expr_writes_no_arrays(compiler, expr->index.object) &&
               expr_writes_no_arrays(compiler, expr->index.index);
    case KEST_EXPR_ARRAY:
        for (uint32_t i = 0; i < expr->array.count; i++) {
            if (!expr_writes_no_arrays(compiler, expr->array.items[i])) {
                return false;
            }
        }
        return true;
    case KEST_EXPR_TEXT:
        for (uint32_t i = 0; i < expr->text.count; i++) {
            if (!expr_writes_no_arrays(compiler, expr->text.parts[i].value)) {
                return false;
            }
        }
        return true;
    case KEST_EXPR_MATCH:
        for (uint32_t i = 0; i < expr->choose->subject_count; i++) {
            if (!expr_writes_no_arrays(compiler, expr->choose->subjects[i])) {
                return false;
            }
        }
        for (uint32_t a = 0; a < expr->choose->arm_count; a++) {
            if (!expr_writes_no_arrays(compiler, expr->choose->arms[a].value) ||
                !writes_no_arrays(compiler, &expr->choose->arms[a].body)) {
                return false;
            }
        }
        return true;
    case KEST_EXPR_IF: {
        const KestBranch *branch = expr->branch;
        return expr_writes_no_arrays(compiler, branch->condition) &&
               expr_writes_no_arrays(compiler, branch->then_value) &&
               writes_no_arrays(compiler, &branch->then_body) &&
               expr_writes_no_arrays(compiler, branch->otherwise) &&
               expr_writes_no_arrays(compiler, branch->else_value) &&
               writes_no_arrays(compiler, &branch->else_body);
    }
    case KEST_EXPR_BLOCK:
        return expr_writes_no_arrays(compiler, expr->lambda->value) &&
               writes_no_arrays(compiler, &expr->lambda->body);
    case KEST_EXPR_TRY:
        return expr_writes_no_arrays(compiler, expr->unary.operand);
    case KEST_EXPR_NAME:
    case KEST_EXPR_INT:
    case KEST_EXPR_FLOAT:
    case KEST_EXPR_STRING:
    case KEST_EXPR_BYTE:
    case KEST_EXPR_BOOL:
    case KEST_EXPR_NONE:
        return true;
    }
    return true;
}

static bool writes_no_arrays(Compiler *compiler, const KestBlock *block) {
    for (uint32_t i = 0; i < block->count; i++) {
        const KestStmt *stmt = block->items[i];
        switch (stmt->kind) {
        case KEST_STMT_LET:
            if (!expr_writes_no_arrays(compiler, stmt->let.value)) {
                return false;
            }
            break;
        case KEST_STMT_ASSIGN:
            // Only a plain name can be written, because anything with an
            // index in it is a write into memory something else may be
            // walking.
            if (stmt->assign.target == NULL ||
                stmt->assign.target->kind != KEST_EXPR_NAME) {
                return false;
            }
            if (!expr_writes_no_arrays(compiler, stmt->assign.value)) {
                return false;
            }
            break;
        case KEST_STMT_EXPR:
            if (!expr_writes_no_arrays(compiler, stmt->value)) {
                return false;
            }
            break;
        case KEST_STMT_WHILE:
            if (!expr_writes_no_arrays(compiler, stmt->loop.condition) ||
                !writes_no_arrays(compiler, &stmt->loop.body)) {
                return false;
            }
            break;
        case KEST_STMT_FOR:
            if (!expr_writes_no_arrays(compiler, stmt->each->sequence) ||
                !expr_writes_no_arrays(compiler, stmt->each->until) ||
                !writes_no_arrays(compiler, &stmt->each->body)) {
                return false;
            }
            break;
        case KEST_STMT_RETURN:
            if (!expr_writes_no_arrays(compiler, stmt->result)) {
                return false;
            }
            break;
        case KEST_STMT_BLOCK:
            if (!writes_no_arrays(compiler, &stmt->block)) {
                return false;
            }
            break;
        // Memory is given back where it ends, and no address is held through
        // that.
        case KEST_STMT_SCRATCH:
            return false;
        case KEST_STMT_DEFER:
            if (!expr_writes_no_arrays(compiler, stmt->value)) {
                return false;
            }
            break;
        case KEST_STMT_BREAK:
        case KEST_STMT_CONTINUE:
        case KEST_STMT_WAIT:
            break;
        }
    }
    return true;
}

// The array a place is in an element of, going out through fields and runs, or
// NULL where the place is reached from a name that holds an address.
static const KestType *array_reached(const KestExpr *expr) {
    while (expr->kind == KEST_EXPR_FIELD || expr->kind == KEST_EXPR_INDEX) {
        if (expr->kind == KEST_EXPR_FIELD) {
            expr = expr->field.object;
            continue;
        }
        const KestType *in = expr->index.object->type;
        if (in == NULL || in->tag == KEST_T_ARRAY) {
            return in;
        }
        expr = expr->index.object;
    }
    return NULL;
}

// Whether an address can be worked out for this, asked before anything is
// emitted. `compile_address` emits as it goes, so a caller that has somewhere
// else to fall back to has to know beforehand rather than find out halfway.
static bool can_address(Compiler *compiler, const KestExpr *expr) {
    if (expr->kind == KEST_EXPR_INDEX && expr->index.object->type != NULL &&
        expr->index.object->type->tag == KEST_T_FIXED) {
        int64_t at = written_index(compiler, expr->index.index);
        return at >= 0 && (uint64_t)at < expr->index.object->type->count &&
               can_address(compiler, expr->index.object);
    }
    if (expr->kind == KEST_EXPR_FIELD) {
        return can_address(compiler, expr->field.object) &&
               kest_member_called(compiler->program, expr->field.object->type,
                                  span_text(compiler, expr->field.name),
                                  expr->field.name.length) != NULL;
    }
    // A name that holds where something is rather than the thing itself.
    if (expr->kind == KEST_EXPR_NAME) {
        Local *local = find_local(compiler, expr->span);
        return local != NULL && local->is_address;
    }
    if (expr->kind != KEST_EXPR_INDEX) {
        return false;
    }
    const KestType *sequence = expr->index.object->type;
    return sequence != NULL && sequence->tag == KEST_T_ARRAY;
}

// Whether an address of this is one held apart as an array and an index:
// fields and runs at an index written down, all the way to an element.
static bool in_an_element(Compiler *compiler, const KestExpr *expr) {
    while (expr->kind == KEST_EXPR_FIELD ||
           (expr->kind == KEST_EXPR_INDEX && expr->index.object->type != NULL &&
            expr->index.object->type->tag == KEST_T_FIXED)) {
        expr = expr->kind == KEST_EXPR_FIELD ? expr->field.object
                                             : expr->index.object;
    }
    return expr->kind == KEST_EXPR_INDEX && can_address(compiler, expr);
}

// One of a fixed run, or of a run of runs, at an index worked out while
// running, or a field of one: the place a write reaches without its own
// slot or address. What holds the outermost run is a local's slots or an
// element's bytes, and the runs from there in are read as one run of what
// the innermost holds, `count` of them, with the place `bytes` (or `slots`)
// into one of them.
typedef struct {
    const KestExpr *holder;
    const KestExpr *inner;
    const KestType *one;
    uint32_t count;
    uint32_t bytes;
    uint32_t slots;
    // More than one index is worked out while running, so the run read as
    // one cannot say which of them was outside: each is held to its own.
    bool checked;
} RunWay;

static bool fixed_index(const KestExpr *expr) {
    return expr->kind == KEST_EXPR_INDEX && expr->index.object->type != NULL &&
           expr->index.object->type->tag == KEST_T_FIXED &&
           expr->index.object->type->element != NULL;
}

// Whether an index worked out while running is still to come, going out
// from here through runs of runs.
static bool runs_further(Compiler *compiler, const KestExpr *expr) {
    for (; fixed_index(expr); expr = expr->index.object) {
        if (written_index(compiler, expr->index.index) < 0) {
            return true;
        }
    }
    return false;
}

static bool run_way(Compiler *compiler, const KestExpr *target, RunWay *way) {
    uint32_t bytes = 0;
    uint32_t slots = 0;
    const KestExpr *at = target;
    for (;;) {
        if (at->kind == KEST_EXPR_FIELD) {
            const KestMember *member = kest_member_called(
                compiler->program, at->field.object->type,
                span_text(compiler, at->field.name), at->field.name.length);
            if (member == NULL) {
                return false;
            }
            bytes += member->byte_offset;
            slots += member->offset;
            at = at->field.object;
            continue;
        }
        int64_t written =
            fixed_index(at) ? written_index(compiler, at->index.index) : -1;
        if (written < 0) {
            break;
        }
        const KestType *run = at->index.object->type;
        if ((uint64_t)written >= run->count) {
            return false;
        }
        bytes += (uint32_t)written * run->element->byte_size;
        slots += (uint32_t)written * value_slots(run->element);
        at = at->index.object;
    }
    if (!fixed_index(at)) {
        return false;
    }
    way->inner = at;
    way->one = at->index.object->type->element;
    uint32_t count = at->index.object->type->count;
    uint32_t indexes = 1;
    const KestExpr *holder = at->index.object;
    while (fixed_index(holder) && runs_further(compiler, holder)) {
        count *= holder->index.object->type->count;
        if (count > UINT16_MAX) {
            return false;
        }
        if (written_index(compiler, holder->index.index) < 0) {
            indexes++;
        }
        holder = holder->index.object;
    }
    if (count == 0 || count > UINT16_MAX || bytes > UINT16_MAX ||
        slots > UINT16_MAX) {
        return false;
    }
    way->holder = holder;
    way->count = count;
    way->bytes = bytes;
    way->slots = slots;
    way->checked = indexes > 1;
    return true;
}

// How many of what the innermost run holds one of this holds.
static uint32_t ones_in(const KestType *type, const KestType *one) {
    uint32_t many = 1;
    while (type != one && type != NULL && type->tag == KEST_T_FIXED) {
        many *= type->count;
        type = type->element;
    }
    return many;
}

// The index into the runs read as one run, outermost first, which is the
// order they were written in: each index times how many of the innermost
// run's are in one of what it indexes, an index worked out while running held
// to its own count first when there is more than one, and the indexes
// written down added once at the end.
static void flat_index(Compiler *compiler, const RunWay *way,
                       const KestExpr *at, uint32_t *written, bool *any,
                       KestSpan span) {
    if (at->index.object != way->holder) {
        flat_index(compiler, way, at->index.object, written, any, span);
    }
    const KestType *run = at->index.object->type;
    uint32_t many = ones_in(run->element, way->one);
    int64_t known = written_index(compiler, at->index.index);
    if (known >= 0) {
        *written += (uint32_t)known * many;
        return;
    }
    const KestType *whole = whole_type(compiler);
    compile_expr(compiler, at->index.index);
    if (way->checked) {
        uint32_t held = ir_emit(compiler, KEST_IR_IN_RUN, whole, 1, whole, 1,
                                at->index.index->span);
        ir_carries(compiler, held, (uint16_t)run->count, 0, 0);
    }
    if (many > 1) {
        KestValue by = {.integer = many};
        emit_constant(compiler, by, KEST_CONST_INT, whole, span);
        stack_pop(compiler, 1);
        ir_emit(compiler, KEST_IR_MUL, whole, 2, whole, 1, span);
    }
    if (*any) {
        stack_pop(compiler, 1);
        ir_emit(compiler, KEST_IR_ADD, whole, 2, whole, 1, span);
    }
    *any = true;
}

static void compile_run_index(Compiler *compiler, const RunWay *way,
                              KestSpan span) {
    uint32_t written = 0;
    bool any = false;
    flat_index(compiler, way, way->inner, &written, &any, span);
    if (written > 0) {
        const KestType *whole = whole_type(compiler);
        KestValue by = {.integer = written};
        emit_constant(compiler, by, KEST_CONST_INT, whole, span);
        stack_pop(compiler, 1);
        ir_emit(compiler, KEST_IR_ADD, whole, 2, whole, 1, span);
    }
}

static bool compile_address(Compiler *compiler, const KestExpr *expr,
                            uint16_t *offset) {
    if (expr->kind == KEST_EXPR_FIELD) {
        if (!compile_address(compiler, expr->field.object, offset)) {
            return false;
        }
        const KestMember *member = kest_member_called(
            compiler->program, expr->field.object->type,
            span_text(compiler, expr->field.name), expr->field.name.length);
        if (member == NULL) {
            return false;
        }
        // Bytes, because an address points into memory laid out the way the
        // host lays it out, not into slots.
        *offset = (uint16_t)(*offset + member->byte_offset);
        return true;
    }

    if (expr->kind == KEST_EXPR_NAME) {
        Local *local = find_local(compiler, expr->span);
        if (local == NULL || !local->is_address) {
            return false;
        }
        stack_push(compiler, 1);
        load_slots(compiler, local->slot, 1, NULL, expr->span);
        *offset = 0;
        return true;
    }

    // One of that many, at a place written down, is a byte offset into the
    // run rather than a step worked out while running.
    if (expr->kind == KEST_EXPR_INDEX && expr->index.object->type != NULL &&
        expr->index.object->type->tag == KEST_T_FIXED) {
        const KestType *run = expr->index.object->type;
        int64_t at = written_index(compiler, expr->index.index);
        if (at < 0 || (uint64_t)at >= run->count ||
            !compile_address(compiler, expr->index.object, offset)) {
            return false;
        }
        *offset = (uint16_t)(*offset + at * run->element->byte_size);
        return true;
    }

    if (expr->kind != KEST_EXPR_INDEX) {
        return false;
    }

    const KestType *sequence = expr->index.object->type;
    if (sequence == NULL || sequence->tag != KEST_T_ARRAY) {
        return false;
    }

    // What is being indexed and where is read as a value, even while the place
    // this is working out is being held apart: `held[0].cools[1] = 7` is a
    // place inside a value inside a place, and the value in the middle has to
    // be one. Held apart all the way down, the element read left the array and
    // the index on the stack instead of the handle, and the statement ended
    // two slots deep -- which the build that checks itself called a fault in
    // the compiler, because that is what it is.
    bool apart = compiler->place_apart;
    compiler->place_apart = false;
    compile_expr(compiler, expr->index.object);
    compile_expr(compiler, expr->index.index);
    compiler->place_apart = apart;
    if (compiler->place_apart) {
        // Left as the array and the index. What reads or writes it works the
        // address out at that moment, so anything the program does in between
        // -- growing that very array, most of all -- cannot leave this holding
        // a block nothing will read again.
        *offset = 0;
        return true;
    }
    stack_pop(compiler, 1);
    uint32_t where =
        elem_place(compiler, ir_top(compiler, 1), ir_top(compiler, 0), 0,
                   sequence->element, expr->span);
    uint32_t at = ir_emit(compiler, KEST_IR_ADDR, sequence->element, 2, NULL, 1,
                          expr->span);
    ir_place_of(compiler, at, where);
    *offset = 0;
    return true;
}

// What the folder asks about a name while a walk is written out once a turn:
// the innermost name the body declared by that spelling, and the value it
// holds, if it holds one.
static bool held_by_body(void *context, const char *name, uint32_t length,
                         const KestValue **value, uint32_t *slots) {
    const Local *local = local_called(context, name, length);
    if (local == NULL) {
        return false;
    }
    *value = local->folded;
    *slots = local->size;
    return true;
}

// A fold asked for what it answers rather than as a value a body is given:
// the counts the costs are read from are left as they were.
static bool fold_quietly(Compiler *compiler, const KestExpr *expr,
                         KestValue *out) {
    KestProgram *program = compiler->program;
    uint32_t folds = program->folds;
    uint32_t nothing = program->asked_for_nothing;
    bool never = program->fold_never;
    const char *why = NULL;
    bool worked = kest_fold_const(program, expr, out, 1, &why, NULL) == 1;
    program->folds = folds;
    program->asked_for_nothing = nothing;
    program->fold_never = never;
    return worked;
}

// Whether a truth is settled where it is written, inside a walk written out
// once a turn and nowhere else: `way == 0` in the turn where `way` is two.
// `a && b` and `a || b` are settled by the half that settles them, and by the
// other half where the first does not.
static bool known_truth(Compiler *compiler, const KestExpr *expr, bool *truth) {
    if (compiler->unrolling == 0 || expr == NULL || expr->type == NULL ||
        expr->type->tag != KEST_T_BOOL) {
        return false;
    }
    if (expr->kind == KEST_EXPR_UNARY && expr->unary.op == KEST_TOK_BANG) {
        bool turned;
        if (!known_truth(compiler, expr->unary.operand, &turned)) {
            return false;
        }
        *truth = !turned;
        return true;
    }
    if (expr->kind == KEST_EXPR_BINARY &&
        (expr->binary.op == KEST_TOK_AMPAMP ||
         expr->binary.op == KEST_TOK_PIPEPIPE)) {
        bool either = expr->binary.op == KEST_TOK_PIPEPIPE;
        bool left;
        if (!known_truth(compiler, expr->binary.left, &left)) {
            return false;
        }
        if (left == either) {
            *truth = left;
            return true;
        }
        return known_truth(compiler, expr->binary.right, truth);
    }
    KestValue value = {0};
    if (!fold_quietly(compiler, expr, &value)) {
        return false;
    }
    *truth = value.integer != 0;
    return true;
}

// A condition compiled for where it goes rather than for what it is. The
// answer to `a || b` in the place a jump reads is never built: each half
// jumps, so the `true` that was pushed and the jump over it are not there at
// all, and the comparison at the end of each half goes into its own jump.
//
// `when_true` says which way the jumps this leaves are taken. What falls
// through is the other answer.
static void branch_when(Compiler *compiler, const KestExpr *expr,
                        bool when_true, Exits *out) {
    // Settled where it is written: a jump that is always taken, or none.
    bool known;
    if (known_truth(compiler, expr, &known)) {
        if (known == when_true) {
            take_exit(compiler, out, ir_go(compiler, expr->span));
        }
        return;
    }
    if (expr != NULL && expr->kind == KEST_EXPR_UNARY &&
        expr->unary.op == KEST_TOK_BANG) {
        // Turning the question round is not an instruction here: it is asking
        // the other one.
        branch_when(compiler, expr->unary.operand, !when_true, out);
        return;
    }
    if (expr != NULL && expr->kind == KEST_EXPR_BINARY &&
        (expr->binary.op == KEST_TOK_PIPEPIPE ||
         expr->binary.op == KEST_TOK_AMPAMP)) {
        bool either = expr->binary.op == KEST_TOK_PIPEPIPE;
        // A first half settled where it is written and not settling the
        // whole leaves the whole to the second.
        bool first;
        if (known_truth(compiler, expr->binary.left, &first)) {
            branch_when(compiler, expr->binary.right, when_true, out);
            return;
        }
        if (either == when_true) {
            // `a || b` leaving when true, or `a && b` leaving when false:
            // either half decides it on its own, so both leave the same way.
            branch_when(compiler, expr->binary.left, when_true, out);
            branch_when(compiler, expr->binary.right, when_true, out);
            return;
        }
        // The other way round: the left side can only settle it by going the
        // other way, and that lands where the whole thing falls through.
        Exits settled = {0};
        branch_when(compiler, expr->binary.left, !when_true, &settled);
        branch_when(compiler, expr->binary.right, when_true, out);
        land_exits(compiler, &settled);
        return;
    }

    compile_expr(compiler, expr);
    stack_pop(compiler, 1);
    take_exit(compiler, out, ir_ask(compiler, when_true, expr->span));
}

// A name for slots the source does not spell where they are bound, which is
// `result` while an `ensures` is worked out.
static void bind_named(Compiler *compiler, const char *name, uint16_t slot,
                       uint16_t size, const KestType *type, KestSpan span) {
    if (compiler->local_count == MAX_LOCALS) {
        refuse_limit(compiler, span, "a function holds at most %d names",
                     MAX_LOCALS);
        return;
    }
    Local *local = &compiler->locals[compiler->local_count];
    memset(local, 0, sizeof *local);
    local->name = name;
    local->type = type;
    local->slot = slot;
    local->size = size;
    local->depth = compiler->depth;
    local->span = span;
    compiler->local_count++;
}

// Each `requires` of a body, or each `ensures`, worked out where it stands:
// one that holds goes on past the stop, and one that does not stops the
// machine there.
static void hold_contracts(Compiler *compiler, const KestDecl *decl,
                           bool ensures) {
    KestContracts contracts = kest_contracts(decl);
    uint32_t from = ensures ? contracts.requires_count : 0;
    uint32_t to = ensures ? contracts.count : contracts.requires_count;
    for (uint32_t c = from; c < to; c++) {
        const KestExpr *condition = contracts.items[c];
        Exits held = {NULL, 0, 0};
        branch_when(compiler, condition, true, &held);
        uint32_t at = ir_emit(compiler, KEST_IR_BROKEN, NULL, 0, NULL, 0,
                              condition->span);
        if (!compiler->out_of_memory) {
            ir_carries(compiler, at, ensures ? 1 : 0, 0, 0);
        }
        land_exits(compiler, &held);
    }
}

// The same for an `ensures` with what the body gives back on top of the
// stack, which it reads as `result` and leaves where it was.
static void hold_ensures(Compiler *compiler, const KestDecl *decl,
                         const KestType *gives, uint16_t size, KestSpan span) {
    if (size == 0) {
        hold_contracts(compiler, decl, true);
        return;
    }
    uint32_t slots = compiler->next_slot;
    uint16_t names = compiler->local_count;
    uint16_t slot = reserve_slot(compiler, size);
    stack_pop(compiler, size);
    store_slots(compiler, slot, size, gives, span);
    bind_named(compiler, "result", slot, size, gives, span);
    hold_contracts(compiler, decl, true);
    compiler->local_count = names;
    stack_push(compiler, size);
    load_slots(compiler, slot, size, gives, span);
    compiler->next_slot = slots;
}

// The condition of an `if` or a `while`, which is the only place a boolean is
// wanted for where it goes rather than for what it is. An `if let` is not one
// of these: what it leaves on the stack is the value it bound.
static Exits compile_condition(Compiler *compiler, const KestExpr *expr,
                               bool binding) {
    Exits out = {NULL, 0, 0};
    if (!binding) {
        branch_when(compiler, expr, false, &out);
        return out;
    }
    // What an `if let` leaves on the stack is the value it bound, so the
    // branch that reads the tag is the one way out and the binding is under
    // it.
    compile_expr(compiler, expr);
    stack_pop(compiler, 1);
    const KestType *optional = expr->type;
    uint16_t held =
        optional == NULL ? 0 : (uint16_t)(value_slots(optional) - 1);
    take_exit(compiler, &out,
              ir_ask_leaving(compiler, false,
                             optional == NULL ? NULL : optional->element, held,
                             expr->span));
    return out;
}

// Where one side of a vector's arithmetic is read from: the slots it is
// already in, or slots of its own it was put in. Either a vector of the width
// worked out, or one `f32` that stands for every component.
typedef struct {
    uint16_t slot;
    const KestType *type;
} VectorSide;

// The value on top of the stack, put into slots of its own.
static VectorSide vector_kept(Compiler *compiler, const KestType *type,
                              KestSpan span) {
    VectorSide kept = {0, type};
    uint16_t wide = value_slots(type);
    kept.slot = reserve_slot(compiler, wide);
    stack_pop(compiler, wide);
    store_slots(compiler, kept.slot, wide, type, span);
    return kept;
}

// One side, read where it is when it is a name's -- the copy a vector's
// arithmetic would make is most of what it would cost the machine -- and
// worked out into slots of its own when it is not. A name read where it is is
// read after the other side is worked out, and that is the same value: an
// expression cannot write a name, because assigning is a statement, an arm
// that gives a value gives an expression, and a call reaches nothing of the
// caller's frame.
static VectorSide vector_side(Compiler *compiler, const KestExpr *side) {
    VectorSide found = {0, side->type};
    uint16_t size = 0;
    if (resolve_place(compiler, side, &found.slot, &size)) {
        return found;
    }
    compile_expr(compiler, side);
    return vector_kept(compiler, side->type, side->span);
}

// Arithmetic on a vector, a component at a time: each component is one `f32`
// operation on what the two sides hold there, the same instruction the same
// two numbers get anywhere else -- so a vector rounds where its components
// would, in the machine and in C alike, and nothing proves it but what proves
// the rest. What is left is one value of `whole`.
static void vector_arith(Compiler *compiler, KestIrKind does, VectorSide left,
                         VectorSide right, const KestType *whole,
                         KestSpan span) {
    const VectorSide sides[2] = {left, right};
    const KestType *number = whole->members[0].type;
    uint16_t count = (uint16_t)whole->member_count;
    for (uint16_t i = 0; i < count; i++) {
        for (int side = 0; side < 2; side++) {
            uint16_t which = kest_is_vector(sides[side].type) ? i : 0;
            stack_push(compiler, 1);
            load_slots(compiler, (uint16_t)(sides[side].slot + which), 1,
                       number, span);
        }
        stack_pop(compiler, 1);
        ir_emit(compiler, does, number, 2, number, 1, span);
    }
    ir_emit(compiler, KEST_IR_MAKE, whole, count, whole, count, span);
}

// And turned round, which is each component turned round.
static void vector_negated(Compiler *compiler, const KestExpr *operand,
                           const KestType *whole, KestSpan span) {
    VectorSide at = vector_side(compiler, operand);
    uint16_t count = (uint16_t)whole->member_count;
    const KestType *number = whole->members[0].type;
    for (uint16_t i = 0; i < count; i++) {
        stack_push(compiler, 1);
        load_slots(compiler, (uint16_t)(at.slot + i), 1, number, span);
        ir_emit(compiler, KEST_IR_NEG, number, 1, number, 1, span);
    }
    ir_emit(compiler, KEST_IR_MAKE, whole, count, whole, count, span);
}

static KestIrKind arithmetic_of(KestTokenKind op) {
    switch (op) {
    case KEST_TOK_PLUS:
    case KEST_TOK_PLUSEQ:
        return KEST_IR_ADD;
    case KEST_TOK_MINUS:
    case KEST_TOK_MINUSEQ:
        return KEST_IR_SUB;
    case KEST_TOK_STAR:
    case KEST_TOK_STAREQ:
        return KEST_IR_MUL;
    default:
        return KEST_IR_DIV;
    }
}

static void compile_binary(Compiler *compiler, const KestExpr *expr) {
    KestTokenKind op = expr->binary.op;
    KestSpan span = expr->span;

    // Read off the sides rather than off the answer: an answer standing where
    // an optional is wanted has been widened to one by the checker, and the
    // tag goes on after it the way it does after a call.
    const KestType *left_type = expr->binary.left->type;
    const KestType *right_type = expr->binary.right->type;
    if ((kest_is_vector(left_type) || kest_is_vector(right_type)) &&
        op != KEST_TOK_EQEQ && op != KEST_TOK_BANGEQ) {
        VectorSide left = vector_side(compiler, expr->binary.left);
        VectorSide right = vector_side(compiler, expr->binary.right);
        vector_arith(compiler, arithmetic_of(op), left, right,
                     kest_is_vector(left_type) ? left_type : right_type, span);
        return;
    }

    // Short circuiting is control flow, not an operator: the right side is
    // only reached when the left did not already decide the answer.
    if (op == KEST_TOK_AMPAMP || op == KEST_TOK_PIPEPIPE) {
        // A first half settled where it is written that did not settle the
        // whole -- `compile_expr` answers the whole where it did -- leaves the
        // answer to the second.
        bool first;
        if (known_truth(compiler, expr->binary.left, &first)) {
            compile_expr(compiler, expr->binary.right);
            return;
        }
        compile_expr(compiler, expr->binary.left);
        if (op == KEST_TOK_PIPEPIPE) {
            ir_emit(compiler, KEST_IR_NOT, expr->type, 1, expr->type, 1, span);
        }
        stack_pop(compiler, 1);
        uint32_t skip = ir_ask(compiler, false, span);
        compile_expr(compiler, expr->binary.right);
        uint32_t done = ir_go(compiler, span);
        ir_lands(compiler, skip);
        // The branch arrives here having discarded the left side, and this
        // makes the answer in its place, so the depth is unchanged.
        ir_emit(compiler,
                op == KEST_TOK_PIPEPIPE ? KEST_IR_TRUE : KEST_IR_FALSE,
                expr->type, 0, expr->type, 1, span);
        ir_lands(compiler, done);
        // Whichever way it went, one value is here.
        ir_emit(compiler, KEST_IR_MEET, expr->type, 2, expr->type, 1, span);
        return;
    }

    // An optional against `none`, which asks the flag beside the value and
    // nothing else: the other side is not compiled at all, because what it
    // holds is not part of the question. What is left of the one that is
    // compiled is its last slot, which is the flag -- rotated to the bottom of
    // the run and the rest dropped.
    if ((op == KEST_TOK_EQEQ || op == KEST_TOK_BANGEQ) &&
        (expr->binary.left->kind == KEST_EXPR_NONE) !=
            (expr->binary.right->kind == KEST_EXPR_NONE)) {
        const KestExpr *held = expr->binary.left->kind == KEST_EXPR_NONE
                                   ? expr->binary.right
                                   : expr->binary.left;
        if (held->type != NULL && held->type->tag == KEST_T_OPTIONAL) {
            uint16_t wide = value_slots(held->type);
            compile_expr(compiler, held);
            if (wide > 1) {
                uint32_t turned = ir_emit(compiler, KEST_IR_TURN, held->type, 1,
                                          held->type, wide, span);
                ir_carries(compiler, turned, wide, 0, 0);
                uint32_t kept = ir_emit(compiler, KEST_IR_PART, expr->type, 1,
                                        expr->type, 1, span);
                ir_carries(compiler, kept, 0, 1, wide);
                stack_pop(compiler, (uint32_t)(wide - 1));
            }
            // The flag says it holds something, which is what `!= none` asks.
            if (op == KEST_TOK_EQEQ) {
                ir_emit(compiler, KEST_IR_NOT, expr->type, 1, expr->type, 1,
                        span);
            }
            return;
        }
    }

    compile_expr(compiler, expr->binary.left);
    compile_expr(compiler, expr->binary.right);
    stack_pop(compiler, 1);

    // The operands decide what the operation is about, not the result: a
    // comparison answers `bool` whatever it compared.
    const KestType *operand = expr->binary.left->type;

    // One list of operators, and what each does to the width beside what it
    // does. It was two lists -- which operation, and then which of them leave
    // the width -- and the second had a `default` under it, so an operator
    // added to the first would leave the width without anybody deciding it
    // should. `&`, `|`, `^` and `>>` need no narrowing: every bit they
    // produce was already in range. Which of `f32`, `f64` and a whole
    // number the arithmetic is on is the type's to say and the backend's to
    // read, so there is one addition here and not three.
    switch (op) {
    case KEST_TOK_PLUS:
        ir_emit(compiler, KEST_IR_ADD, operand, 2, operand, 1, span);
        ir_narrow(compiler, operand, span);
        break;
    case KEST_TOK_MINUS:
        ir_emit(compiler, KEST_IR_SUB, operand, 2, operand, 1, span);
        ir_narrow(compiler, operand, span);
        break;
    case KEST_TOK_STAR:
        ir_emit(compiler, KEST_IR_MUL, operand, 2, operand, 1, span);
        ir_narrow(compiler, operand, span);
        break;
    case KEST_TOK_SLASH:
        ir_emit(compiler, KEST_IR_DIV, operand, 2, operand, 1, span);
        // Once, and only for the pair at the end of the range: the least
        // number over minus one is one past the top of the width.
        if (dividing_can_leave(operand)) {
            ir_narrow(compiler, operand, span);
        }
        break;
    case KEST_TOK_PERCENT:
        ir_emit(compiler, KEST_IR_MOD, operand, 2, operand, 1, span);
        break;
    case KEST_TOK_AMP:
        ir_emit(compiler, KEST_IR_AND, operand, 2, operand, 1, span);
        break;
    case KEST_TOK_PIPE:
        ir_emit(compiler, KEST_IR_OR, operand, 2, operand, 1, span);
        break;
    case KEST_TOK_CARET:
        ir_emit(compiler, KEST_IR_XOR, operand, 2, operand, 1, span);
        break;
    case KEST_TOK_LTLT:
        ir_emit(compiler, KEST_IR_SHL, operand, 2, operand, 1, span);
        ir_wrap(compiler, operand, span);
        break;
    case KEST_TOK_GTGT:
        // What shifts in on the right is the sign when there is one, and
        // nought when there is not, which is what the two types mean, and is
        // read off the type rather than chosen here.
        ir_emit(compiler, KEST_IR_SHR, operand, 2, operand, 1, span);
        break;
    // Both are a run of slots and the answer is one, so the depth after is
    // one below where a scalar compare would leave it.
    case KEST_TOK_EQEQ:
    case KEST_TOK_BANGEQ:
    case KEST_TOK_LT:
    case KEST_TOK_LTEQ:
    case KEST_TOK_GT:
    case KEST_TOK_GTEQ: {
        KestIrKind how = compare_kind(op);
        if (how == KEST_IR_OP_COUNT) {
            fault(compiler, span, "this is an operator with no instruction");
            return;
        }
        // Two values of one width come off and one truth goes on, whatever
        // the width is: a piece of text is two slots now and an enum is as
        // many as its widest case.
        uint16_t wide = value_slots(operand);
        if (wide > 1) {
            stack_pop(compiler, (uint32_t)((wide - 1) * 2));
        }
        bool whole = operand != NULL && (operand->tag == KEST_T_ENUM ||
                                         operand->tag == KEST_T_STRUCT ||
                                         operand->tag == KEST_T_FIXED);
        uint32_t at = ir_emit(compiler, how, operand, 2, expr->type, 1, span);
        if (whole) {
            ir_carries(compiler, at, layout_of(compiler, operand), 0, 0);
        }
        break;
    }
    default:
        fault(compiler, span, "this is an operator with no instruction");
        return;
    }
}

// Whether what is being put on a run is a whole piece of text rather than one
// of what the run holds. It is a run of bytes taking a piece of text and
// nothing else: a run of *text* taking a piece of text is one element going
// on the end the ordinary way, and asking only whether what was handed over
// was text made `push(words, "alpha")` on a `[text]` copy the bytes of the
// piece into the run of handles.
static bool appends_text(const KestExpr *expr) {
    if (expr->call.arg_count != 2 || expr->call.args[1]->type == NULL ||
        expr->call.args[1]->type->tag != KEST_T_TEXT) {
        return false;
    }
    const KestType *array = expr->call.args[0]->type;
    return array != NULL && array->tag == KEST_T_ARRAY &&
           array->element != NULL && array->element->tag == KEST_T_INT &&
           array->element->width == 8 && !array->element->is_signed;
}

// The arguments are already on the stack in the order they were written, so
// each of these is one instruction over them.
static bool compile_builtin(Compiler *compiler, const KestExpr *expr,
                            const char *name, size_t length) {
    if (kest_word_same("len", name, length)) {
        const KestType *subject =
            expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
        // How many of them is written in the type, so the answer is a
        // constant and what was counted is dropped.
        if (subject != NULL && subject->tag == KEST_T_FIXED) {
            uint16_t held = value_slots(subject);
            stack_pop(compiler, held);
            ir_emit(compiler, KEST_IR_DROP, subject, 1, NULL, 0, expr->span);
            KestValue how_many = {0};
            how_many.integer = subject->count;
            emit_constant(compiler, how_many, KEST_CONST_INT,
                          whole_type(compiler), expr->span);
            return true;
        }
        KestIrKind counts = KEST_IR_LEN;
        if (subject != NULL && subject->tag == KEST_T_STORE) {
            counts = KEST_IR_STORE_COUNT;
        } else if (subject != NULL && subject->tag == KEST_T_TEXT) {
            counts = KEST_IR_TEXT_LEN;
        }
        stack_pop(compiler, value_slots(subject));
        stack_push(compiler, 1);
        ir_emit(compiler, counts, subject, 1, expr->type, 1, expr->span);
        return true;
    }

    // A piece of text is two slots, so what these take and leave is counted
    // rather than written down as one each.
    if (kest_word_same("slice", name, length)) {
        stack_pop(compiler, 4);
        stack_push(compiler, 2);
        ir_emit(compiler, KEST_IR_TEXT_SLICE, expr->type, 3, expr->type, 2,
                expr->span);
        return true;
    }

    if (kest_word_same("matches", name, length)) {
        stack_pop(compiler, 5);
        stack_push(compiler, 1);
        ir_emit(compiler, KEST_IR_TEXT_MATCHES, expr->type, 3, expr->type, 1,
                expr->span);
        return true;
    }

    if (kest_word_same("rest", name, length)) {
        stack_pop(compiler, 3);
        stack_push(compiler, 2);
        ir_emit(compiler, KEST_IR_TEXT_REST, expr->type, 2, expr->type, 2,
                expr->span);
        return true;
    }

    if (kest_word_same("find", name, length)) {
        // Where to look from, which is the beginning when it was not said.
        // The operation takes three either way, so there is one of it.
        if (expr->call.arg_count < 3) {
            KestValue zero = {0};
            emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                          expr->span);
        }
        stack_pop(compiler, 5);
        stack_push(compiler, 2);
        ir_emit(compiler, KEST_IR_TEXT_FIND, expr->type, 3, expr->type, 2,
                expr->span);
        return true;
    }

    if (kest_word_same("array", name, length)) {
        const KestType *element =
            expr->type == NULL ? NULL : expr->type->element;
        // An empty one has nothing to fill it with, and the operation reads a
        // fill whether it uses it or not, so it gets a nought of the right
        // width and never looks at it.
        if (expr->call.arg_count == 0) {
            KestValue zero = {0};
            emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                          expr->span);
            for (uint16_t i = 0; i < value_slots(element); i++) {
                emit_constant(compiler, zero, KEST_CONST_INT,
                              whole_type(compiler), expr->span);
            }
        }
        stack_pop(compiler, (uint32_t)(1 + value_slots(element)));
        stack_push(compiler, 1);
        // The fill was written as a value a slot at a time when it was not
        // written at all, so it is made one value here before it is read.
        uint16_t parts = expr->call.arg_count == 0 ? value_slots(element) : 1;
        if (parts != 1) {
            ir_emit(compiler, KEST_IR_MAKE, element, parts, element,
                    value_slots(element), expr->span);
        }
        uint32_t at = ir_emit(compiler, KEST_IR_ARRAY_NEW, expr->type, 2,
                              expr->type, 1, expr->span);
        ir_carries(compiler, at, layout_of(compiler, element), 0, 0);
        return true;
    }

    const KestType *shrinking =
        expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
    // `remove` answers for a store too, further down, so this asks what it was
    // handed rather than only what it was called.
    if ((kest_word_same("pop", name, length) ||
         kest_word_same("remove", name, length) ||
         kest_word_same("clear", name, length)) &&
        shrinking != NULL && shrinking->tag == KEST_T_ARRAY) {
        const KestType *array = shrinking;
        const KestType *element = array->element;
        if (kest_word_same("clear", name, length)) {
            stack_pop(compiler, 1);
            ir_emit(compiler, KEST_IR_CLEAR, array, 1, NULL, 0, expr->span);
            return true;
        }
        bool taking = kest_word_same("remove", name, length);
        stack_pop(compiler, taking ? 2 : 1);
        uint16_t gives = (uint16_t)(value_slots(element) + (taking ? 0 : 1));
        stack_push(compiler, gives);
        uint32_t at =
            ir_emit(compiler, taking ? KEST_IR_TAKE : KEST_IR_POP_LAST, array,
                    taking ? 2 : 1, expr->type, gives, expr->span);
        ir_carries(compiler, at, layout_of(compiler, element), 0, 0);
        return true;
    }

    // A float as its bits and back. The operation is typed by the float at
    // either end, and carries which way it goes.
    if (kest_word_same("bits", name, length) ||
        kest_word_same("float", name, length)) {
        bool to_bits = kest_word_same("bits", name, length);
        const KestType *real =
            to_bits
                ? (expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL)
                : expr->type;
        stack_pop(compiler, 1);
        stack_push(compiler, 1);
        uint32_t at =
            ir_emit(compiler, KEST_IR_BITS, real, 1, expr->type, 1, expr->span);
        ir_carries(compiler, at, to_bits ? 0 : 1, 0, 0);
        return true;
    }

    if (kest_word_same("hash", name, length)) {
        const KestType *of =
            expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
        // A reference goes the same way, though it is one slot: what it is
        // made of is a place and the number the process handed out, and only
        // the place may be hashed -- so the walk that knows what a value is
        // made of does it rather than the instruction that hashes a whole
        // number.
        bool whole =
            of != NULL && (of->tag == KEST_T_ENUM || of->tag == KEST_T_STRUCT ||
                           of->tag == KEST_T_FIXED || of->tag == KEST_T_REF);
        stack_pop(compiler, value_slots(of));
        stack_push(compiler, 1);
        uint32_t at =
            ir_emit(compiler, KEST_IR_HASH, of, 1, expr->type, 1, expr->span);
        if (whole) {
            ir_carries(compiler, at, layout_of(compiler, of), 0, 0);
        }
        return true;
    }

    if (kest_word_same("push", name, length)) {
        const KestType *array =
            expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
        const KestType *element = array == NULL ? NULL : array->element;
        // A whole piece of text onto a run of bytes is one move rather than
        // the loop a program would write. Which it is comes from what was
        // handed over, because the checker has already said the two are the
        // only shapes there are.
        if (appends_text(expr)) {
            stack_pop(compiler, 3);
            uint32_t whole = ir_emit(compiler, KEST_IR_APPEND_TEXT, array, 2,
                                     NULL, 0, expr->span);
            ir_carries(compiler, whole, layout_of(compiler, element), 0, 0);
            return true;
        }
        stack_pop(compiler, (uint32_t)(1 + value_slots(element)));
        uint32_t at =
            ir_emit(compiler, KEST_IR_APPEND, array, 2, NULL, 0, expr->span);
        ir_carries(compiler, at, layout_of(compiler, element), 0, 0);
        return true;
    }

    if (kest_word_same("fit", name, length)) {
        const KestType *array =
            expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
        const KestType *element = array == NULL ? NULL : array->element;
        if (appends_text(expr)) {
            stack_pop(compiler, 3);
            stack_push(compiler, 1);
            uint32_t whole = ir_emit(compiler, KEST_IR_FIT_TEXT, array, 2,
                                     expr->type, 1, expr->span);
            ir_carries(compiler, whole, layout_of(compiler, element), 0, 0);
            return true;
        }
        stack_pop(compiler, (uint32_t)(1 + value_slots(element)));
        stack_push(compiler, 1);
        uint32_t at =
            ir_emit(compiler, KEST_IR_FIT, array, 2, expr->type, 1, expr->span);
        ir_carries(compiler, at, layout_of(compiler, element), 0, 0);
        return true;
    }

    if (kest_word_same("room", name, length)) {
        const KestType *array =
            expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
        const KestType *element = array == NULL ? NULL : array->element;
        stack_pop(compiler, 2);
        uint32_t at =
            ir_emit(compiler, KEST_IR_ROOM, array, 2, NULL, 0, expr->span);
        ir_carries(compiler, at, layout_of(compiler, element), 0, 0);
        return true;
    }

    if (kest_word_same("store", name, length)) {
        uint16_t stride = expr->type == NULL || expr->type->element == NULL
                              ? 1
                              : value_slots(expr->type->element);
        // And which type a place in it holds, written beside the stride so the
        // machine can say what a handle is of. A stride says how far apart two
        // places are and nothing about what is in one.
        uint16_t holds = layout_of(
            compiler, expr->type == NULL ? NULL : expr->type->element);
        // The operation reads how much room to make either way, so one that
        // was not asked for gets a nought, the way an empty `array()` gets a
        // fill it never looks at.
        if (expr->call.arg_count == 0) {
            KestValue zero = {0};
            emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                          expr->span);
        }
        stack_pop(compiler, 1);
        stack_push(compiler, 1);
        uint32_t at = ir_emit(compiler, KEST_IR_STORE_NEW, expr->type, 1,
                              expr->type, 1, expr->span);
        ir_carries(compiler, at, stride, holds, 0);
        return true;
    }

    bool adding = kest_word_same("add", name, length);
    bool getting = kest_word_same("get", name, length);
    bool setting = kest_word_same("set", name, length);
    bool removing = kest_word_same("remove", name, length);
    if (!adding && !getting && !setting && !removing) {
        return false;
    }

    const KestType *store =
        expr->call.arg_count > 0 ? expr->call.args[0]->type : NULL;
    uint16_t stride = store == NULL || store->element == NULL
                          ? 1
                          : value_slots(store->element);

    if (adding) {
        stack_pop(compiler, (uint32_t)(1 + stride));
        stack_push(compiler, 1);
        uint32_t at = ir_emit(compiler, KEST_IR_STORE_ADD, store, 2, expr->type,
                              1, expr->span);
        ir_carries(compiler, at, stride, 0, 0);
    } else if (getting) {
        stack_pop(compiler, 2);
        stack_push(compiler, (uint32_t)(stride + 1));
        uint32_t at = ir_emit(compiler, KEST_IR_STORE_GET, store, 2, expr->type,
                              (uint16_t)(stride + 1), expr->span);
        ir_carries(compiler, at, stride, 0, 0);
    } else if (setting) {
        stack_pop(compiler, (uint32_t)(2 + stride));
        stack_push(compiler, 1);
        uint32_t at = ir_emit(compiler, KEST_IR_STORE_SET, store, 3, expr->type,
                              1, expr->span);
        ir_carries(compiler, at, stride, 0, 0);
    } else {
        stack_pop(compiler, 2);
        stack_push(compiler, 1);
        ir_emit(compiler, KEST_IR_STORE_REMOVE, store, 2, expr->type, 1,
                expr->span);
    }
    return true;
}

// The argument is already on the stack, so a conversion is what has to happen
// to it and nothing else.
static void compile_conversion(Compiler *compiler, const KestExpr *expr,
                               const KestType *to) {
    if (expr->call.arg_count != 1) {
        return;
    }
    const KestType *from = expr->call.args[0]->type;
    if (from == NULL) {
        return;
    }
    bool from_real = from->tag == KEST_T_FLOAT;

    if (to->tag == KEST_T_INT) {
        if (from_real) {
            uint32_t at =
                ir_emit(compiler, KEST_IR_TO_WHOLE, to, 1, to, 1, expr->span);
            ir_carries(compiler, at, kest_scalar_of(to), 0, 0);
        } else {
            // A `bool` is already nought or one, and an integer only has to
            // be cut to the width it is going into -- and not even that where
            // that width already holds every value it has.
            // A `u64` past the top of an `i64` has its top bit set, which
            // read as written is a negative number, and so is asked of
            // before the width is; and at sixty-four bits, where nothing is
            // cut, a negative number into a `u64` is the one that does not
            // fit.
            bool from_u64 = from->tag == KEST_T_INT && !from->is_signed &&
                            from->width == 64;
            bool signed_into_u64 = from->tag == KEST_T_INT && from->is_signed &&
                                   !to->is_signed && to->width == 64;
            if ((from_u64 && to->is_signed) || signed_into_u64) {
                uint32_t at =
                    ir_emit(compiler, KEST_IR_NARROW, to, 1, to, 1, expr->span);
                ir_carries(compiler, at,
                           (uint16_t)(kest_scalar_of(to) |
                                      (from_u64 ? KEST_NARROW_FROM_U64 : 0u)),
                           0, 0);
            } else if (!every_value_fits(from, to)) {
                ir_narrow(compiler, to, expr->span);
            }
        }
        return;
    }

    // An `f64` holds every narrower whole number, so only one of sixty-four
    // bits would be rounded on the way through it and once more after.
    if (from->tag == KEST_T_INT && from->width == 64 && to->width == 32) {
        ir_emit(compiler, KEST_IR_TO_F32, from, 1, to, 1, expr->span);
        return;
    }
    if (!from_real) {
        // Whether what it came from had a sign is the type's to say.
        ir_emit(compiler, KEST_IR_TO_FLOAT, from, 1, to, 1, expr->span);
    }
    // A slot holds a double either way, so widening is nothing and narrowing
    // is a rounding.
    if (to->width == 32) {
        ir_emit(compiler, KEST_IR_TO_F32, to, 1, to, 1, expr->span);
    }
}

// A case is its tag and its payload, padded out to whatever the widest case
// needs, because every case of one enum is the same size.
static void compile_case_tail(Compiler *compiler, const KestExpr *expr,
                              const KestType *choice, KestSpan name) {
    const KestVariantType *variant = kest_case_called(
        compiler->program, choice, span_text(compiler, name), name.length);
    if (variant == NULL) {
        return;
    }

    uint16_t carried = 0;
    for (uint32_t i = 0; i < variant->payload_count; i++) {
        carried += value_slots(variant->payload[i]);
    }
    uint16_t slack = (uint16_t)(choice->slots - 1 - carried);
    KestValue zero = {0};
    for (uint16_t i = 0; i < slack; i++) {
        emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                      expr->span);
    }

    KestValue tag = {0};
    tag.integer = (int64_t)(variant - choice->cases);
    emit_constant(compiler, tag, KEST_CONST_INT, whole_type(compiler),
                  expr->span);

    // The tag was made last and belongs first, so the whole value is turned
    // over: what was made is payload then tag, and what a slot run is is tag
    // then payload.
    stack_pop(compiler, (uint32_t)(carried + slack + 1));
    stack_push(compiler, choice->slots);
    uint16_t parts = (uint16_t)(variant->payload_count + slack + 1);
    ir_emit(compiler, KEST_IR_MAKE, choice, parts, choice, choice->slots,
            expr->span);
    uint32_t turned = ir_emit(compiler, KEST_IR_TURN, choice, 1, choice,
                              choice->slots, expr->span);
    ir_carries(compiler, turned, choice->slots, 0, 0);
}

// Through a value: the arguments are on the stack, then which function it is,
// which the instruction takes off the top. What it promises is in its type, so
// a cost contract holds without knowing which function it will be.
// Which function an expression is, one more than its number, or nought where
// only a run knows: a function named where it stands, a name bound to one, and
// a parameter this body was written for. The checker keeps a name bound to one
// function on that one, and its type says which. What may be any of several has
// a type that names none.
static uint32_t known_function(Compiler *compiler, const KestExpr *expr) {
    const KestType *type = expr->type;
    if (type == NULL || type->tag != KEST_T_FN || expr->wrapped) {
        return 0;
    }
    if (expr->kind == KEST_EXPR_NAME) {
        const Local *local = find_local(compiler, expr->span);
        // A name for one function is never set to another, and its type says
        // which.
        if (local != NULL && (local->known != 0 || type->symbol == NULL)) {
            return local->known;
        }
    } else if (expr->kind != KEST_EXPR_FIELD) {
        return 0;
    }
    if (type->symbol == NULL) {
        return 0;
    }
    int32_t index = kest_module_find(compiler->module, type->symbol);
    return index < 0 ? 0 : (uint32_t)index + 1u;
}

// The function a call goes to where it hands over functions it knows: a copy
// of `index` written for those, or `index` where there is none to write. A
// call through a value finds which function it is, holds it to its type and
// opens a frame for a body as short as `a < b`; known, it is a call like any
// other, and one that short is written where it is called.
static uint32_t copy_for_known(Compiler *compiler, uint32_t index,
                               const KestExpr *expr) {
    static atomic_int plain = -1;
    if (compiler->module->carrying_off ||
        kest_ir_asked_off("KEST_NOOPT", &plain) ||
        index >= compiler->origin_count) {
        return index;
    }
    const Origin *from = &compiler->origins[index];
    if (from->decl == NULL || from->type == NULL ||
        from->decl->function.resumes > 0 ||
        from->type->param_count != expr->call.arg_count ||
        from->decl->function.param_count != expr->call.arg_count) {
        return index;
    }
    KnownCopy wanted = {.of = index};
    bool any = false;
    for (uint32_t p = 0; p < expr->call.arg_count && p < MOST_KNOWN; p++) {
        const KestType *type = from->type->params[p];
        if (type != NULL && type->tag == KEST_T_FN && !type->block &&
            !from->decl->function.params[p]->written) {
            wanted.known[p] = known_function(compiler, expr->call.args[p]);
            any = any || wanted.known[p] != 0;
        }
    }
    if (!any) {
        return index;
    }
    for (uint32_t c = 0; c < compiler->copy_count; c++) {
        if (compiler->copies[c].of == wanted.of &&
            memcmp(compiler->copies[c].known, wanted.known,
                   sizeof wanted.known) == 0) {
            return compiler->origin_count + c;
        }
    }
    if (compiler->copy_count == MOST_KNOWN_COPIES ||
        compiler->module->count >= MOST_FUNCTIONS) {
        return index;
    }
    // Called what the function is called and then which copy of it, after the
    // `#` that ends what a program calls it.
    KestModule *module = compiler->module;
    const KestChunk *one = module->functions[index];
    size_t room = strlen(one->name) + 24;
    char *name = kest_arena_alloc(module->arena, room, 1);
    if (name == NULL) {
        compiler->out_of_memory = true;
        return index;
    }
    kest_put(name, room, 0, "%s known %u", one->name,
             compiler->copy_count + 1u);
    KestChunk *made = kest_module_add(module, name);
    if (made == NULL) {
        compiler->out_of_memory = true;
        return index;
    }
    made->source = one->source;
    made->declared = one->declared;
    made->returns_value = one->returns_value;
    made->result_slots = one->result_slots;
    made->no_alloc = one->no_alloc;
    made->no_host = one->no_host;
    made->deterministic = one->deterministic;
    // It does what the one it is a copy of does.
    made->keeps_runs = one->keeps_runs;
    made->of_known = true;
    compiler->copies[compiler->copy_count++] = wanted;
    return compiler->origin_count + compiler->copy_count - 1u;
}

// Whether a function of the program may reach an array or a store that the host
// kept and that could hold what a block made.
static bool reaches_kept(const Compiler *compiler, uint32_t function) {
    if (!compiler->ir->host_keeps) {
        return false;
    }
    if (function >= compiler->origin_count &&
        function - compiler->origin_count < compiler->copy_count) {
        function = compiler->copies[function - compiler->origin_count].of;
    }
    return function >= compiler->origin_count ||
           compiler->origins[function].decl == NULL ||
           compiler->origins[function].decl->function.reaches_host;
}

// Whether the host is asked for anything that may hand one over: something with
// one in it, or something handed that one could be put into.
static bool host_keeps(const KestProgram *program, KestIrProgram *ir) {
    for (uint32_t i = 0; i < program->global_count; i++) {
        const KestType *type = program->globals[i].type;
        if (type == NULL || type->tag != KEST_T_FN || !type->is_foreign) {
            continue;
        }
        KestInside gives = {0};
        if (type->result != NULL) {
            gives = kest_inside(&ir->insides, type->result);
        }
        bool keeps = (gives.first | gives.further) != 0;
        for (uint32_t p = 0; p < type->param_count && !keeps; p++) {
            keeps = kest_inside(&ir->insides, type->params[p]).further != 0;
        }
        if (keeps) {
            return true;
        }
    }
    return false;
}

static void compile_value_call(Compiler *compiler, const KestExpr *expr) {
    uint16_t through = 0;
    for (uint32_t i = 0; i < expr->call.arg_count; i++) {
        through += value_slots(expr->call.args[i]->type);
    }
    const KestType *shape = expr->call.callee->type;
    uint32_t known = known_function(compiler, expr->call.callee);
    if (known != 0) {
        const KestChunk *callee = compiler->module->functions[known - 1u];
        stack_pop(compiler, through);
        stack_push(compiler, callee->result_slots);
        uint32_t at = ir_emit(compiler, KEST_IR_CALL, shape,
                              (uint16_t)expr->call.arg_count, expr->type,
                              callee->result_slots, expr->span);
        ir_carries(compiler, at, (uint16_t)(known - 1u), through,
                   callee->no_alloc ? 1 : 0);
        ir_at(compiler, at)->reaches_kept = reaches_kept(compiler, known - 1u);
        return;
    }
    compile_expr(compiler, expr->call.callee);
    stack_pop(compiler, (uint32_t)(through + 1));
    // What it gives rather than what the expression is, for the reason above.
    uint16_t coming_back = shape != NULL && shape->tag == KEST_T_FN
                               ? value_slots(shape->result)
                               : value_slots(expr->type);
    stack_push(compiler, coming_back);
    uint32_t at = ir_emit(compiler, KEST_IR_CALL_VALUE, shape,
                          (uint16_t)(expr->call.arg_count + 1), expr->type,
                          coming_back, expr->span);
    // How wide what it takes is, and what this call is expecting back, which
    // the machine has no other way to know: which function it enters is a
    // number, and a number a host wrote may name one of another shape.
    //
    // And whether what it enters promises to reach no heap, which is what
    // says a call inside a working-memory block cannot grow what it was
    // handed. A promise is part of a function's type, so reading it off the
    // shape here is reading it off the type.
    ir_carries(compiler, at, through, coming_back,
               shape != NULL && shape->no_alloc ? 1 : 0);
    ir_at(compiler, at)->reaches_kept =
        compiler->ir->host_keeps && (shape == NULL || !shape->no_host);
}

// A function that takes a block is written into every place it is called,
// and the block into every place that function calls it: the function's
// names are its own, the block's are the ones where it was written, and
// nothing is a value or reaches the heap. What makes that true is which
// names each can see, which file a span is read from, and which types a
// generic's names stand for, so each of those is kept for the place a block
// was written and put back while it runs.
#define MOST_BLOCKS 8
#define DEEPEST_EXPANSION 16

static uint32_t unit_index(const KestUnits *units, const KestUnitInfo *unit);

typedef struct Expanding Expanding;

typedef struct {
    // The name the function calls it by.
    const char *name;
    size_t length;
    const KestType *type;
    // What was written, and everything about where.
    const KestExpr *lambda;
    const KestUnitInfo *unit;
    uint32_t unit_index;
    uint16_t floor;
    uint16_t top;
    const char **bound_names;
    KestType **bound_types;
    uint32_t bound_count;
    Expanding *expanding;
    KestSpan span_here;
} BlockBinding;

struct Expanding {
    Expanding *outer;
    BlockBinding blocks[MOST_BLOCKS];
    uint32_t block_count;
    // The first name that is the function's own, and what was outstanding
    // when it began, which a `return` in it runs down to and no further.
    uint16_t base;
    uint16_t deferred;
    uint16_t regions;
    uint16_t result_slot;
    uint16_t result_size;
    const KestType *result;
    uint32_t returns[MAX_BREAKS];
    uint32_t return_count;
};

// The block a name in the function being written in is: a parameter of the
// innermost function that takes one.
static BlockBinding *block_named(Compiler *compiler, KestSpan span) {
    if (compiler->expanding == NULL) {
        return NULL;
    }
    const char *name = span_text(compiler, span);
    Expanding *here = compiler->expanding;
    for (uint32_t i = 0; i < here->block_count; i++) {
        // The name is where it was written, which ends where the word does
        // rather than at a nought.
        if (here->blocks[i].length == span.length &&
            memcmp(here->blocks[i].name, name, span.length) == 0) {
            return &here->blocks[i];
        }
    }
    return NULL;
}

// What a generic's names stand for now, kept to be put back.
static void bindings_kept(Compiler *compiler, const char ***names,
                          KestType ***types, uint32_t *count) {
    KestProgram *program = compiler->program;
    *count = program->bound_count;
    *names = KEST_ARENA_ARRAY(program->arena, const char *,
                              *count == 0 ? 1 : *count);
    *types =
        KEST_ARENA_ARRAY(program->arena, KestType *, *count == 0 ? 1 : *count);
    if (*names == NULL || *types == NULL) {
        compiler->out_of_memory = true;
        *count = 0;
        return;
    }
    for (uint32_t i = 0; i < *count; i++) {
        (*names)[i] = program->bound_names[i];
        (*types)[i] = program->bound_types[i];
    }
}

// Where a function is declared, and the copy of it a call names when it is a
// generic's.
static const KestDecl *declared_as(Compiler *compiler, const KestType *callee,
                                   const KestUnitInfo **unit,
                                   KestInstance **instance) {
    KestProgram *program = compiler->program;
    kest_diags_looked(program->diags,
                      program->instance_count + program->global_count);
    *instance = NULL;
    for (uint32_t i = 0; i < program->instance_count; i++) {
        KestInstance *one = &program->instances[i];
        if (one->symbol != NULL && callee->symbol != NULL &&
            strcmp(one->symbol, callee->symbol) == 0) {
            *instance = one;
            *unit = one->unit;
            return one->decl;
        }
    }
    for (uint32_t i = 0; i < program->global_count; i++) {
        const KestSymbol *symbol = &program->globals[i];
        if (symbol->type == NULL || symbol->type->symbol == NULL ||
            callee->symbol == NULL || symbol->decl == NULL ||
            strcmp(symbol->type->symbol, callee->symbol) != 0) {
            continue;
        }
        for (uint32_t u = 0; u < compiler->units->count; u++) {
            if (compiler->units->items[u].source == symbol->source) {
                *unit = &compiler->units->items[u];
                return symbol->decl;
            }
        }
    }
    return NULL;
}

// A call of a function that takes a block, written where it is. What it is
// handed goes into slots of its own first, in the order written and where it
// was written; then its body is compiled with its names bound to those slots
// and nothing else in sight, and its `return` is a jump to the end with the
// answer in slots kept for it.
// How deep the trees of a function go, what it asks and promises included.
static uint32_t function_depth(const KestDecl *decl) {
    uint32_t most = decl->function.body.depth;
    KestContracts held = kest_contracts(decl);
    for (uint32_t i = 0; i < held.count; i++) {
        most = held.items[i]->depth > most ? held.items[i]->depth : most;
    }
    return most;
}

// Which slots so many arguments go into: a list on the stack for the few that
// most calls have, and one of its own where there are more. NULL where there
// is no room for that.
#define FEW_ARGUMENTS 16u
static uint16_t *argument_slots(Compiler *compiler, uint16_t *few,
                                uint32_t count) {
    if (count <= FEW_ARGUMENTS) {
        return few;
    }
    uint16_t *slots = KEST_ARENA_ARRAY(compiler->ir->arena, uint16_t, count);
    if (slots == NULL) {
        compiler->out_of_memory = true;
    }
    return slots;
}

static void compile_expansion(Compiler *compiler, const KestExpr *expr) {
    KestProgram *program = compiler->program;
    const KestType *callee = expr->call.callee->type;
    uint16_t answer_slots = value_slots(callee->result);
    const KestUnitInfo *unit = NULL;
    KestInstance *instance = NULL;
    const KestDecl *decl = declared_as(compiler, callee, &unit, &instance);
    uint32_t added = decl == NULL ? 0 : function_depth(decl);
    // Every one of them is on the stack at once, so what the parser held each
    // to holds for them together.
    bool deep = compiler->written_depth + added > KEST_MOST_DEPTH;
    if (decl == NULL || deep ||
        compiler->expansion_depth >= DEEPEST_EXPANSION) {
        if (decl != NULL && deep) {
            refuse(compiler, expr->span, "K0215",
                   "a function that takes a block is written into where it is "
                   "called, and with this one the body is more than %u deep",
                   KEST_MOST_DEPTH);
            kest_diags_suggest(compiler->program->diags,
                               "give a piece of either a function of its own");
        } else if (decl != NULL) {
            refuse(compiler, expr->span, "K0367",
                   "a function that takes a block is written into where it "
                   "is called, and this one is written into itself more "
                   "than %d deep",
                   DEEPEST_EXPANSION);
        } else {
            fault(compiler, expr->span,
                  "this calls a function that takes a "
                  "block and has no body");
        }
        KestValue nothing = {0};
        for (uint16_t i = 0; i < answer_slots; i++) {
            emit_constant(compiler, nothing, KEST_CONST_INT,
                          whole_type(compiler), expr->span);
        }
        return;
    }
    Expanding here;
    memset(&here, 0, sizeof here);
    here.outer = compiler->expanding;
    uint16_t few[FEW_ARGUMENTS] = {0};
    uint16_t *slots = argument_slots(compiler, few, callee->param_count);
    if (slots == NULL) {
        return;
    }
    for (uint32_t i = 0; i < expr->call.arg_count && i < callee->param_count &&
                         i < decl->function.param_count;
         i++) {
        const KestType *wanted = callee->params[i];
        const KestExpr *argument = expr->call.args[i];
        KestSpan named = decl->function.params[i]->name;
        const char *name = kest_span_text(unit->source, named);
        if (wanted != NULL && wanted->block) {
            if (here.block_count == MOST_BLOCKS) {
                refuse_limit(compiler, argument->span,
                             "a function takes at most %d blocks", MOST_BLOCKS);
                continue;
            }
            BlockBinding *bound = &here.blocks[here.block_count++];
            if (argument->kind == KEST_EXPR_BLOCK) {
                memset(bound, 0, sizeof *bound);
                bound->lambda = argument;
                bound->unit = program->unit;
                bound->unit_index = compiler->unit;
                bound->floor = compiler->visible_floor;
                bound->top = compiler->local_count;
                bindings_kept(compiler, &bound->bound_names,
                              &bound->bound_types, &bound->bound_count);
                bound->expanding = compiler->expanding;
                bound->span_here = compiler->span_here;
            } else {
                const BlockBinding *from =
                    block_named(compiler, argument->span);
                if (from == NULL) {
                    fault(compiler, argument->span,
                          "this hands on a block there is none of");
                    here.block_count--;
                    continue;
                }
                *bound = *from;
            }
            bound->name = name;
            bound->length = named.length;
            bound->type = wanted;
            continue;
        }
        uint16_t size = value_slots(wanted);
        compile_expr(compiler, argument);
        slots[i] = reserve_slot(compiler, size);
        stack_pop(compiler, size);
        store_slots(compiler, slots[i], size, wanted, argument->span);
    }
    if (answer_slots > 0) {
        here.result_slot = reserve_slot(compiler, answer_slots);
        here.result_size = answer_slots;
        here.result = callee->result;
    }

    // Into the function: its file, its generic's types, its names only.
    const KestUnitInfo *was_unit = program->unit;
    uint32_t was_index = compiler->unit;
    uint16_t was_floor = compiler->visible_floor;
    KestSpan was_here = compiler->span_here;
    const char **was_names = NULL;
    KestType **was_types = NULL;
    uint32_t was_count = 0;
    bindings_kept(compiler, &was_names, &was_types, &was_count);
    if (unit->source != program->source && compiler->span_here.length == 0) {
        compiler->span_here = expr->span;
    }
    kest_program_in(program, unit);
    compiler->unit = unit_index(compiler->units, unit);
    if (!(instance != NULL ? instance->whole : decl->function.whole)) {
        compiler->out_of_memory = true;
    }
    if (instance != NULL) {
        if (!kest_retype_instance(program, instance)) {
            compiler->out_of_memory = true;
        }
        kest_bind_types(program, instance->names, instance->bindings,
                        instance->count);
    }
    here.base = compiler->local_count;
    here.deferred = compiler->defer_count;
    here.regions = compiler->region_count;
    compiler->visible_floor = here.base;
    compiler->expanding = &here;
    compiler->expansion_depth++;
    compiler->written_depth += added;
    for (uint32_t i = 0;
         i < decl->function.param_count && i < callee->param_count; i++) {
        if (callee->params[i] != NULL && callee->params[i]->block) {
            continue;
        }
        bind_local(compiler, decl->function.params[i]->name, slots[i],
                   callee->params[i]);
    }
    hold_contracts(compiler, decl, false);
    compile_block(compiler, &decl->function.body);
    for (uint32_t i = 0; i < here.return_count; i++) {
        ir_lands(compiler, here.returns[i]);
    }
    // Every way out of it arrives here, with what it gives where the call
    // reads it, so here is where what it ensures is asked: once, in its own
    // file and under its own names.
    if (kest_contracts(decl).count > kest_contracts(decl).requires_count) {
        uint16_t names = compiler->local_count;
        if (answer_slots > 0) {
            bind_named(compiler, "result", here.result_slot, answer_slots,
                       callee->result, expr->span);
        }
        hold_contracts(compiler, decl, true);
        compiler->local_count = names;
    }

    // And back out to where it was called.
    compiler->expansion_depth--;
    compiler->written_depth -= added;
    compiler->expanding = here.outer;
    compiler->local_count = here.base;
    compiler->visible_floor = was_floor;
    compiler->span_here = was_here;
    kest_program_in(program, was_unit);
    compiler->unit = was_index;
    kest_bind_types(program, was_names, was_types, was_count);
    if (answer_slots > 0) {
        stack_push(compiler, answer_slots);
        load_slots(compiler, here.result_slot, answer_slots, callee->result,
                   expr->span);
    }
}

// A block called inside the function it was handed to: what it is called
// with goes into slots of its own where the function is, and then its body
// is compiled where it was written -- that file, those types, those names and
// none of the function's -- with its own names bound to those slots.
static void compile_block_call(Compiler *compiler, const KestExpr *expr,
                               const BlockBinding *bound) {
    KestProgram *program = compiler->program;
    const KestLambda *lambda = bound->lambda->lambda;
    const KestType *block = bound->type;
    uint16_t few[FEW_ARGUMENTS] = {0};
    uint16_t *slots = argument_slots(compiler, few, block->param_count);
    if (slots == NULL) {
        return;
    }
    for (uint32_t i = 0; i < expr->call.arg_count && i < block->param_count;
         i++) {
        uint16_t size = value_slots(block->params[i]);
        compile_expr(compiler, expr->call.args[i]);
        slots[i] = reserve_slot(compiler, size);
        stack_pop(compiler, size);
        store_slots(compiler, slots[i], size, block->params[i],
                    expr->call.args[i]->span);
    }

    // What the function sees is out of sight while the block runs.
    uint16_t top = compiler->local_count;
    bool was_hidden[MAX_LOCALS];
    for (uint16_t i = bound->top; i < top; i++) {
        was_hidden[i] = compiler->locals[i].hidden;
        compiler->locals[i].hidden = true;
    }
    const KestUnitInfo *was_unit = program->unit;
    uint32_t was_index = compiler->unit;
    uint16_t was_floor = compiler->visible_floor;
    KestSpan was_here = compiler->span_here;
    Expanding *was_expanding = compiler->expanding;
    const char **was_names = NULL;
    KestType **was_types = NULL;
    uint32_t was_count = 0;
    bindings_kept(compiler, &was_names, &was_types, &was_count);

    kest_program_in(program, bound->unit);
    compiler->unit = bound->unit_index;
    compiler->visible_floor = bound->floor;
    compiler->span_here = bound->span_here;
    compiler->expanding = bound->expanding;
    kest_bind_types(program, bound->bound_names, bound->bound_types,
                    bound->bound_count);
    for (uint32_t i = 0; i < lambda->param_count && i < block->param_count;
         i++) {
        bind_local(compiler, lambda->params[i], slots[i], block->params[i]);
    }
    bool gives = block->result != NULL && block->result->tag != KEST_T_VOID;
    if (lambda->value != NULL) {
        compile_expr(compiler, lambda->value);
        // What a block that gives nothing works out is dropped, the way a
        // statement that is only an expression drops what it made.
        uint16_t made = value_slots(lambda->value->type);
        if (!gives && made > 0) {
            stack_pop(compiler, made);
            ir_emit(compiler, KEST_IR_DROP, lambda->value->type, 1, NULL, 0,
                    lambda->value->span);
        }
    } else {
        compile_block(compiler, &lambda->body);
    }

    compiler->local_count = top;
    for (uint16_t i = bound->top; i < top; i++) {
        compiler->locals[i].hidden = was_hidden[i];
    }
    kest_program_in(program, was_unit);
    compiler->unit = was_index;
    compiler->visible_floor = was_floor;
    compiler->span_here = was_here;
    compiler->expanding = was_expanding;
    kest_bind_types(program, was_names, was_types, was_count);
}

static void compile_call(Compiler *compiler, const KestExpr *expr) {
    const KestExpr *callee = expr->call.callee;
    // A block this function was handed, called; and a function that takes
    // one, written in.
    if (callee->kind == KEST_EXPR_NAME && !expr->call.method &&
        find_local(compiler, callee->span) == NULL) {
        const BlockBinding *bound = block_named(compiler, callee->span);
        if (bound != NULL) {
            compile_block_call(compiler, expr, bound);
            return;
        }
    }
    if (kest_takes_a_block(callee->type)) {
        compile_expansion(compiler, expr);
        return;
    }

    // A call whose answer cannot be anything else is a value rather than work.
    // The folder has always known three of them -- `hash` over something
    // written down, `len` of a run whose size the type says, and a conversion
    // of a number -- which is what makes `const H: u64 = hash("abc")` a number
    // before the program starts. Nothing asked it about the same call written
    // in a body, so a program that hashed a name of three letters hashed them
    // again on every frame that went past. The reference says a hash of a
    // piece of text is a value a frame does not pay for; it is one now.
    //
    // Asked only where the answer is a number, which is what all three of
    // them give back. The folder can also work out a shape built from values
    // written down -- `Vec3(0.0, 1.0, 0.0)` is as settled as a hash is -- and
    // that is a wider change than this one: it makes a struct with nothing in
    // it a constant, which is the one thing that reaches the branch below
    // holding what an empty one is built as.
    if (expr->type != NULL &&
        (expr->type->tag == KEST_T_INT || expr->type->tag == KEST_T_FLOAT) &&
        compile_folded(compiler, expr)) {
        return;
    }

    // A function is a value, so it is reached the way a value is: out of an
    // array, out of a store, out of whatever holds it. Only a name and a
    // dotted name are looked up as names, and what is left is called through
    // what it is.
    if (callee->kind != KEST_EXPR_NAME && callee->kind != KEST_EXPR_FIELD &&
        callee->type != NULL && callee->type->tag == KEST_T_FN &&
        !callee->type->is_foreign) {
        for (uint32_t i = 0; i < expr->call.arg_count; i++) {
            compile_expr(compiler, expr->call.args[i]);
        }
        compile_value_call(compiler, expr);
        return;
    }

    // A dotted callee is a function in another module, or an extern named for
    // its host type. Both are one name with a dot in it.
    if (callee->kind != KEST_EXPR_NAME && callee->kind != KEST_EXPR_FIELD) {
        fault(compiler, callee->span,
              "this calls something that is not a "
              "function");
        return;
    }

    // `len` of a `[T; N]` is a number in the type, and what it was given is
    // dropped. A name has nothing to do but be loaded, so a run of two
    // hundred and fifty-six slots was copied onto the stack to be thrown
    // away. Anything else is still worked out: a call in there is the point
    // of the line as often as not.
    const KestExpr *only =
        expr->call.arg_count == 1 ? expr->call.args[0] : NULL;
    bool is_a_function = callee->type != NULL && callee->type->tag == KEST_T_FN;
    if (!is_a_function && only != NULL && only->kind == KEST_EXPR_NAME &&
        only->type != NULL && only->type->tag == KEST_T_FIXED &&
        callee->kind == KEST_EXPR_NAME &&
        kest_word_same("len", span_text(compiler, callee->span),
                       callee->span.length)) {
        KestValue how_many = {0};
        how_many.integer = only->type->count;
        emit_constant(compiler, how_many, KEST_CONST_INT, whole_type(compiler),
                      expr->span);
        return;
    }

    for (uint32_t i = 0; i < expr->call.arg_count; i++) {
        compile_expr(compiler, expr->call.args[i]);
    }

    // Building a struct costs nothing. Its fields were made in declaration
    // order, which is the layout, so the value is what they are together.
    //
    // Except one with no fields, which is a slot all the same: a struct is at
    // least one slot wide so that a value of one is a value, and every other
    // place in this compiler believes that width -- the frame it is passed in,
    // the slots it is stored to, what a constant of one has to fill. Pushing
    // nothing here left every argument after it a slot low, so
    // `takes(Empty(), 3, 4)` read its numbers out of whatever the stack was
    // holding.
    if (callee->type != NULL && callee->type->tag == KEST_T_STRUCT) {
        if (callee->type->member_count == 0) {
            KestValue nothing = {0};
            emit_constant(compiler, nothing, KEST_CONST_INT, callee->type,
                          expr->span);
        } else if (expr->call.arg_count != 1) {
            ir_emit(compiler, KEST_IR_MAKE, callee->type,
                    (uint16_t)expr->call.arg_count, callee->type,
                    value_slots(callee->type), expr->span);
        }
        return;
    }
    if (callee->type != NULL && callee->type->tag == KEST_T_ENUM) {
        // The arguments are already on the stack where the payload goes; the
        // rest of the value is the tag under them and nothing above.
        compile_case_tail(compiler, expr, callee->type,
                          callee->kind == KEST_EXPR_FIELD ? callee->field.name
                                                          : callee->span);
        return;
    }
    if (callee->type != NULL && (callee->type->tag == KEST_T_INT ||
                                 callee->type->tag == KEST_T_FLOAT)) {
        compile_conversion(compiler, expr, callee->type);
        return;
    }
    if (callee->type != NULL && callee->type->tag == KEST_T_FLAGS) {
        if (expr->call.arg_count == 0) {
            KestValue empty = {0};
            emit_constant(compiler, empty, KEST_CONST_INT, callee->type,
                          expr->span);
            return;
        }
        // A set made from a number of the same width is the bits of it that
        // have names, as `u8(300)` is the bits of 300 a `u8` holds.
        through_named(compiler, callee->type, KEST_IR_AND, expr->span);
        return;
    }
    if (callee->type != NULL && callee->type->tag == KEST_T_TEXT &&
        expr->call.arg_count == 1) {
        stack_pop(compiler, 1);
        stack_push(compiler, 2);
        ir_emit(compiler, KEST_IR_TEXT_FROM, callee->type, 1, callee->type, 2,
                expr->span);
        return;
    }

    // Through a value: the arguments are on the stack, then which function it
    // is, which the instruction takes off the top.
    // A local holds a function rather than being one, and a function type
    // with no symbol is a value rather than a declaration. `io.print` is a
    // declaration with a dot in its name and goes the other way.
    bool through_value =
        callee->type != NULL && callee->type->tag == KEST_T_FN &&
        !callee->type->is_foreign &&
        (callee->type->symbol == NULL ||
         (callee->kind == KEST_EXPR_NAME && callee->name.of_body));
    if (through_value) {
        compile_value_call(compiler, expr);
        return;
    }

    const char *name = span_text(compiler, callee->span);
    // Counted wide, since the arguments are several values: a call handed
    // more than `MOST_SLOTS` is in a body `hold_slots` refuses, and the two
    // bytes the call carries are cut only there.
    uint32_t argument_slots = 0;
    for (uint32_t i = 0; i < expr->call.arg_count; i++) {
        argument_slots += value_slots(expr->call.args[i]->type);
    }
    // What the function gives, which is not always what the expression is: a
    // value standing where an optional is wanted is widened by the checker and
    // the tag is emitted after the call, so asking the expression here would
    // count the tag twice -- and a host call carries this number, so it would
    // write over the slot beside its answer.
    uint16_t result_slots =
        callee->type != NULL && callee->type->tag == KEST_T_FN
            ? value_slots(callee->type->result)
            : value_slots(expr->type);

    // The checker already settled which function this is, and its symbol is
    // what it was compiled under, so nothing is chosen twice. A file that
    // declares its own `find` gets that one here for the same reason it got
    // it there.
    int32_t index = -1;
    if (callee->type != NULL && callee->type->tag == KEST_T_FN &&
        callee->type->symbol != NULL) {
        index = kest_module_find(compiler->module, callee->type->symbol);
    }
    if (index < 0 &&
        compile_builtin(compiler, expr, name, callee->span.length)) {
        return;
    }
    if (index >= 0) {
        stack_pop(compiler, argument_slots);
        stack_push(compiler, result_slots);
        uint32_t at = ir_emit(compiler, KEST_IR_CALL, callee->type,
                              (uint16_t)expr->call.arg_count, expr->type,
                              result_slots, expr->span);
        // And whether it promises to reach no heap, which is what says a
        // call inside a working-memory block cannot grow what it was handed.
        ir_carries(compiler, at,
                   (uint16_t)copy_for_known(compiler, (uint32_t)index, expr),
                   (uint16_t)argument_slots,
                   callee->type != NULL && callee->type->no_alloc ? 1 : 0);
        ir_at(compiler, at)->reaches_kept =
            reaches_kept(compiler, (uint32_t)index);
        return;
    }

    // Not defined here, so it is declared: the host provides it, and which
    // one it is is settled by name before the program runs.
    const KestType *foreign = callee->type;
    if (foreign == NULL || foreign->tag != KEST_T_FN || !foreign->is_foreign) {
        fault(compiler, callee->span,
              "this calls a function with no body and no host to provide it");
        return;
    }

    const KestSymbol *declared =
        kest_lookup_global(compiler->program, name, callee->span.length);
    int32_t slot = kest_module_extern(
        compiler->module, foreign->foreign_name,
        declared == NULL ? callee->span : declared->span,
        declared == NULL ? compiler->program->source : declared->source,
        foreign->no_alloc, foreign->deterministic);
    if (slot < 0) {
        compiler->out_of_memory = true;
        return;
    }
    if (slot >= MAX_EXTERNS) {
        // The one below is written into the call in two bytes, so this is the
        // last one there is room to name.
        refuse_limit(compiler, callee->span,
                     "a program asks the host for at most %d names",
                     MAX_EXTERNS);
        return;
    }
    // What the program expects to cross, written down where a host can read
    // it: the same layouts a function of the program's own carries, because a
    // crossing is the same shape whichever way it goes.
    if (foreign->param_count > 0 || foreign->result != NULL) {
        uint16_t *widths = NULL;
        if (foreign->param_count > 0) {
            widths = KEST_ARENA_ARRAY(compiler->module->arena, uint16_t,
                                      foreign->param_count);
            if (widths == NULL) {
                compiler->out_of_memory = true;
                return;
            }
            for (uint32_t p = 0; p < foreign->param_count; p++) {
                widths[p] = layout_of(compiler, foreign->params[p]);
            }
        }
        bool gives_value =
            foreign->result != NULL && foreign->result->tag != KEST_T_VOID;
        kest_module_extern_shape(
            compiler->module, (uint32_t)slot, widths,
            (uint16_t)foreign->param_count,
            gives_value ? layout_of(compiler, foreign->result) : 0,
            gives_value);
    }
    stack_pop(compiler, argument_slots);
    stack_push(compiler, result_slots);
    uint32_t at = ir_emit(compiler, KEST_IR_CALL_HOST, foreign,
                          (uint16_t)expr->call.arg_count, expr->type,
                          result_slots, expr->span);
    ir_carries(compiler, at, (uint16_t)slot, (uint16_t)argument_slots,
               result_slots);
}

// An optional is what it holds with a tag after it, so the missing case is
// that many slots of nothing and a tag that says so.
static void push_none(Compiler *compiler, const KestType *type, KestSpan span) {
    uint16_t size = value_slots(type);
    KestValue zero = {0};
    for (uint16_t i = 1; i < size; i++) {
        emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                      span);
    }
    stack_push(compiler, 1);
    ir_emit(compiler, KEST_IR_FALSE, type, 0, type, 1, span);
    if (size != 1) {
        ir_emit(compiler, KEST_IR_MAKE, type, size, type, size, span);
    }
}

// What `return` does once its answer, of `type` or none when NULL, is on
// the stack. `try` leaves through here too.
static void give_back(Compiler *compiler, const KestType *type, KestSpan span) {
    uint16_t size = type == NULL ? 0 : value_slots(type);
    // Inside a function written into where it was called, `return` is the
    // end of that function: the answer goes where the call reads it, what the
    // function opened is closed, and the rest of it is jumped over.
    Expanding *here = compiler->expanding;
    if (here != NULL && compiler->local_count >= here->base &&
        compiler->visible_floor == here->base) {
        if (type != NULL) {
            if (here->result_size > 0) {
                stack_pop(compiler, here->result_size);
                store_slots(compiler, here->result_slot, here->result_size,
                            here->result, span);
            } else if (size > 0) {
                stack_pop(compiler, size);
                ir_emit(compiler, KEST_IR_DROP, type, 1, NULL, 0, span);
            }
        }
        run_deferred(compiler, here->deferred, span);
        close_regions(compiler, here->regions, true, span);
        if (here->return_count == MAX_BREAKS) {
            refuse_limit(compiler, span,
                         "a function that takes a block returns in at most %d "
                         "places",
                         MAX_BREAKS);
            return;
        }
        here->returns[here->return_count++] = ir_go(compiler, span);
        return;
    }
    // The answer is worked out first and then everything outstanding is
    // run, so what a deferred call sees is what the function decided -- and
    // it works itself out above that answer, which is still on the stack for
    // the `return` to take. Counted the other way round, a body that defers
    // asked for its answer's width less room than it uses.
    run_deferred(compiler, 0, span);
    close_regions(compiler, 0, true, span);
    // And held to what it ensures, after everything it deferred: what the
    // caller is handed is what the body is in once it has gone.
    if (compiler->ensured != NULL) {
        hold_ensures(compiler, compiler->ensured, type, size, span);
    }
    stack_pop(compiler, size);
    uint32_t at =
        ir_emit(compiler, KEST_IR_GIVE, type, size > 0 ? 1 : 0, NULL, 0, span);
    ir_carries(compiler, at, size, 0, 0);
}

// Whether the case left once every other was asked is asked too. What a tag
// can be is a set the verifier keeps in 24 bits, the last of them for case 23
// and every one after it, so in an enum of more cases asking the others never
// takes that bit off: the way into the last arm could still be any late case,
// and what the arm reads out of its own case could be what one of those
// carries. Asked, it is exactly its own.
static bool asks_the_last(const KestType *choice) {
    return choice->case_count > 24;
}

// Reached only if a value held a tag outside the cases of its enum.
static void emit_unreachable_case(Compiler *compiler, KestSpan span) {
    uint32_t at = ir_emit(compiler, KEST_IR_BROKEN, NULL, 0, NULL, 0, span);
    if (!compiler->out_of_memory) {
        ir_carries(compiler, at, 2, 0, 0);
    }
}

// The tag of the value in `slot` against one case, asked: the branch is taken
// when it is that case or, with `when` false, when it is not.
static uint32_t ask_case(Compiler *compiler, uint16_t slot, uint32_t which,
                         bool when, KestSpan span) {
    stack_push(compiler, 1);
    load_slots(compiler, slot, 1, whole_type(compiler), span);
    KestValue tag = {0};
    tag.integer = (int64_t)which;
    emit_constant(compiler, tag, KEST_CONST_INT, whole_type(compiler), span);
    stack_pop(compiler, 1);
    ir_emit(compiler, KEST_IR_EQ, whole_type(compiler), 2, truth_type(compiler),
            1, span);
    stack_pop(compiler, 1);
    return ir_ask(compiler, when, span);
}

// `try` on a `failure` enum, whose value is on the stack. The `ok` case's one
// value goes on; any other leaves. Given back as the same type it is the value
// as it is. Given back as another copy of the shape it is built again, a case
// at a time, the way a case is built where it is written: what a failure
// carries is not one of the shape's types, so it is the same in both copies,
// and only the room the `ok` case needs differs.
static void try_failure(Compiler *compiler, const KestExpr *expr,
                        const KestType *made, const KestType *gives) {
    uint32_t ok = made->case_count;
    for (uint32_t c = 0; c < made->case_count; c++) {
        if (made->cases[c].ok) {
            ok = c;
        }
    }
    if (ok == made->case_count || made->cases[ok].payload_count != 1 ||
        gives->tag != KEST_T_ENUM || gives->case_count != made->case_count) {
        fault(compiler, expr->span, "`try` on an enum with no `ok` case");
        return;
    }
    kest_diags_looked(compiler->program->diags, made->case_count);
    // Kept for the rest of the body rather than given back after the value
    // is read out: what a case carries is known by the tag beside it, and a
    // name put where the tag was reads as any of the cases.
    uint16_t held = reserve_slot(compiler, made->slots);
    stack_pop(compiler, made->slots);
    store_slots(compiler, held, made->slots, made, expr->span);
    // The `ok` case falls through and the failures are where the branch
    // goes, the way a `match` is laid out: a branch taken when the tag is
    // not the case is the one the verifier reads the case off.
    uint32_t failed = ask_case(compiler, held, ok, false, expr->span);
    const KestType *value = made->cases[ok].payload[0];
    uint16_t wide = value_slots(value);
    stack_push(compiler, wide);
    load_slots(compiler, (uint16_t)(held + made->cases[ok].offsets[0]), wide,
               value, expr->span);
    KestIrRef opened = ir_top(compiler, 0);
    uint32_t depth = compiler->stack_depth;
    uint32_t values = compiler->value_count;
    uint32_t done = ir_go(compiler, expr->span);
    ir_lands(compiler, failed);
    stack_pop(compiler, wide);
    compiler->value_count = ir_under(values);
    if (kest_type_equal(made, gives)) {
        stack_push(compiler, made->slots);
        load_slots(compiler, held, made->slots, made, expr->span);
        give_back(compiler, gives, expr->span);
    } else {
        // The last failure is the one left once the others were asked.
        uint32_t left = made->case_count - (ok + 1 == made->case_count ? 2 : 1);
        for (uint32_t c = 0; c < made->case_count; c++) {
            if (c == ok) {
                continue;
            }
            const KestVariantType *from = &made->cases[c];
            const KestVariantType *to = &gives->cases[c];
            bool test = c != left || asks_the_last(made);
            uint32_t other = 0;
            if (test) {
                other = ask_case(compiler, held, c, false, expr->span);
            }
            uint16_t carried = 0;
            for (uint32_t p = 0; p < from->payload_count; p++) {
                uint16_t piece = value_slots(from->payload[p]);
                stack_push(compiler, piece);
                load_slots(compiler, (uint16_t)(held + from->offsets[p]), piece,
                           from->payload[p], expr->span);
                carried = (uint16_t)(carried + piece);
            }
            uint16_t slack = (uint16_t)(gives->slots - 1 - carried);
            KestValue zero = {0};
            for (uint16_t i = 0; i < slack; i++) {
                emit_constant(compiler, zero, KEST_CONST_INT,
                              whole_type(compiler), expr->span);
            }
            KestValue tag = {0};
            tag.integer = (int64_t)c;
            emit_constant(compiler, tag, KEST_CONST_INT, whole_type(compiler),
                          expr->span);
            stack_pop(compiler, (uint32_t)(carried + slack + 1));
            stack_push(compiler, gives->slots);
            ir_emit(compiler, KEST_IR_MAKE, gives,
                    (uint16_t)(to->payload_count + slack + 1), gives,
                    gives->slots, expr->span);
            uint32_t turned = ir_emit(compiler, KEST_IR_TURN, gives, 1, gives,
                                      gives->slots, expr->span);
            ir_carries(compiler, turned, gives->slots, 0, 0);
            give_back(compiler, gives, expr->span);
            if (test) {
                ir_lands(compiler, other);
                if (c == left) {
                    emit_unreachable_case(compiler, expr->span);
                }
            }
        }
    }
    ir_lands(compiler, done);
    compiler->stack_depth = depth;
    compiler->value_count = ir_under(values);
    ir_leaves(compiler, opened);
}

// `try e`. The checker lets it stand only as the whole of what a statement
// works out, so nothing is under it here that the way out would have to
// carry. The way on is the branch: the failure falls through to a `return`
// of the function's own, and that is what a reader of the body would have
// written by hand.
static void compile_try(Compiler *compiler, const KestExpr *expr) {
    const KestExpr *operand = expr->unary.operand;
    const KestType *made = operand->type;
    compile_expr(compiler, operand);
    if (made == NULL) {
        return;
    }
    // The function a `return` written here would leave, which inside one
    // written into where it was called is that one.
    const KestType *gives = compiler->gives;
    Expanding *here = compiler->expanding;
    if (here != NULL && compiler->local_count >= here->base &&
        compiler->visible_floor == here->base) {
        gives = here->result;
    }
    if (gives == NULL) {
        fault(compiler, expr->span, "`try` in a body that gives nothing back");
        return;
    }
    uint32_t depth = compiler->stack_depth;
    uint32_t values = compiler->value_count;
    if (made->tag == KEST_T_OPTIONAL) {
        // What the optional holds stays on the stack either way; the tag is
        // what is asked.
        uint16_t held = (uint16_t)(value_slots(made) - 1);
        stack_pop(compiler, 1);
        uint32_t has =
            ir_ask_leaving(compiler, true, made->element, held, expr->span);
        KestIrRef bound = held > 0 ? ir_top(compiler, 0) : KEST_IR_NONE;
        uint32_t holding = compiler->stack_depth;
        if (held > 0) {
            stack_pop(compiler, held);
            ir_emit(compiler, KEST_IR_DROP, NULL, 1, NULL, 0, expr->span);
        }
        push_none(compiler, gives, expr->span);
        give_back(compiler, gives, expr->span);
        ir_lands(compiler, has);
        compiler->stack_depth = holding;
        compiler->value_count = ir_under(values);
        if (held > 0) {
            ir_leaves(compiler, bound);
        }
        return;
    }
    if (made->tag == KEST_T_ENUM) {
        try_failure(compiler, expr, made, gives);
        return;
    }
    // A `bool` saying whether a call worked, in a function whose own `bool`
    // says that: `false` is handed on as it is.
    stack_pop(compiler, 1);
    uint32_t worked = ir_ask(compiler, true, expr->span);
    stack_push(compiler, 1);
    ir_emit(compiler, KEST_IR_FALSE, gives, 0, gives, 1, expr->span);
    give_back(compiler, gives, expr->span);
    ir_lands(compiler, worked);
    compiler->stack_depth = ir_under(depth);
    compiler->value_count = ir_under(values);
}

static void compile_name(Compiler *compiler, const KestExpr *expr) {
    Local *local = find_local(compiler, expr->span);
    if (local == NULL) {
        compile_constant(compiler, expr);
        return;
    }
    if (local->folded != NULL) {
        emit_value_slots(compiler, local->holds, local->folded, local->size,
                         expr->span);
        return;
    }
    stack_push(compiler, local->size);
    load_slots(compiler, local->slot, local->size, local->type, expr->span);
}

static void compile_field(Compiler *compiler, const KestExpr *expr) {
    if (compile_folded(compiler, expr)) {
        return;
    }
    // `sort.ascending` is one name with a dot in it, not a field of a
    // `sort`, and where a value is wanted it is which function it is.
    if (compile_function_value(compiler, expr)) {
        return;
    }
    // `box.CELLS` is one name with a dot in it, the same way
    // `sort.ascending` is: a constant another module declared, which
    // crosses out of the file it is in.
    const KestSymbol *elsewhere =
        kest_begins_in_body(expr)
            ? NULL
            : kest_lookup_global(compiler->program,
                                 span_text(compiler, expr->span),
                                 expr->span.length);
    if (elsewhere != NULL && elsewhere->is_const) {
        compile_constant(compiler, expr);
        return;
    }
    // A named bit is a constant: which bit it is, is where it was
    // written, so nothing is stored and nothing can drift.
    if (expr->field.object->type != NULL &&
        expr->field.object->type->tag == KEST_T_FLAGS) {
        const KestType *set = expr->field.object->type;
        const KestVariantType *bit = kest_case_called(
            compiler->program, set, span_text(compiler, expr->field.name),
            expr->field.name.length);
        KestValue value = {0};
        if (bit != NULL) {
            value.integer = (int64_t)1 << (bit - set->cases);
        }
        emit_constant(compiler, value, KEST_CONST_INT, expr->type, expr->span);
        return;
    }
    if (expr->field.object->type != NULL &&
        expr->field.object->type->tag == KEST_T_ENUM) {
        compile_case_tail(compiler, expr, expr->field.object->type,
                          expr->field.name);
        return;
    }
    uint16_t slot = 0;
    uint16_t size = 0;
    if (resolve_place(compiler, expr, &slot, &size)) {
        stack_push(compiler, size);
        load_slots(compiler, slot, size, expr->type, expr->span);
        return;
    }
    const KestMember *member = kest_member_called(
        compiler->program, expr->field.object->type,
        span_text(compiler, expr->field.name), expr->field.name.length);
    if (member == NULL) {
        fault(compiler, expr->span,
              "this reads a field the type does not have");
        return;
    }
    // A field of something that has an address is read from that address.
    // Otherwise the whole value would be unpacked out of the host's bytes
    // to keep one piece of it, which is what a frame reads most.
    //
    // What comes off is the member, which is what the struct holds and
    // not what the expression is: a value standing where an optional is
    // wanted is widened by the checker, and read at the width of the
    // widened type this took the member and the bytes after it out of a
    // struct that has no tag in it. The tag goes on afterwards, the same
    // as it does after a call and after one of a run.
    uint16_t offset = 0;
    if (can_address(compiler, expr) &&
        compile_address(compiler, expr, &offset)) {
        stack_pop(compiler, 1);
        stack_push(compiler, value_slots(member->type));
        load_at(compiler, offset, member->type, expr->span);
        return;
    }
    // The struct is not in a slot, so it has to be built on the stack and
    // the member kept out of it.
    uint16_t total = value_slots(expr->field.object->type);
    uint16_t kept = value_slots(member->type);
    compile_expr(compiler, expr->field.object);
    stack_pop(compiler, (uint32_t)(total - kept));
    uint32_t part = ir_emit(compiler, KEST_IR_PART, expr->type, 1, expr->type,
                            kept, expr->span);
    ir_carries(compiler, part, member->offset, kept, total);
}

static bool read_through_runs(Compiler *compiler, const KestExpr *expr);

static void compile_index(Compiler *compiler, const KestExpr *expr) {
    if (compile_folded(compiler, expr)) {
        return;
    }
    const KestType *object = expr->index.object->type;
    // That many of something is a value, so one of them is at a slot the
    // index works out rather than behind a handle.
    if (object != NULL && object->tag == KEST_T_FIXED) {
        uint16_t stride = value_slots(object->element);
        uint16_t slot = 0;
        uint16_t size = 0;
        // One of a run the chunk holds. The folder cannot see a local, so
        // what says the run is settled is the name rather than another
        // fold -- and a position written down is one value rather than a
        // reach into the run.
        Local *by_name = expr->index.object->kind == KEST_EXPR_NAME
                             ? find_local(compiler, expr->index.object->span)
                             : NULL;
        if (by_name != NULL && by_name->folded != NULL) {
            int64_t at = written_index(compiler, expr->index.index);
            if (at >= 0 && (uint64_t)at < object->count) {
                emit_value_slots(compiler, object->element,
                                 by_name->folded + at * stride, stride,
                                 expr->span);
                return;
            }
            uint32_t first = 0;
            if (!constant_run(compiler, object, by_name->folded, by_name->size,
                              expr->span, &first)) {
                return;
            }
            compile_expr(compiler, expr->index.index);
            stack_pop(compiler, 1);
            stack_push(compiler, stride);
            uint32_t one = ir_emit(compiler, KEST_IR_CONST_AT, object->element,
                                   1, object->element, stride, expr->span);
            ir_carries(compiler, one, (uint16_t)first, stride,
                       (uint16_t)object->count);
            return;
        }
        // An index written down is a slot, the same way a field is, or a
        // byte offset where the run is memory the host laid out.
        if (resolve_place(compiler, expr, &slot, &size)) {
            stack_push(compiler, size);
            load_slots(compiler, slot, size, expr->type, expr->span);
            return;
        }
        uint16_t written = 0;
        if (can_address(compiler, expr) &&
            compile_address(compiler, expr, &written)) {
            stack_pop(compiler, 1);
            stack_push(compiler, stride);
            load_at(compiler, written, object->element, expr->span);
            return;
        }
        if (resolve_place(compiler, expr->index.object, &slot, &size)) {
            compile_expr(compiler, expr->index.index);
            stack_pop(compiler, 1);
            stack_push(compiler, stride);
            uint32_t held =
                run_place(compiler, slot, stride, (uint16_t)object->count,
                          stride, object->element, expr->span);
            uint32_t one = ir_emit(compiler, KEST_IR_LOAD, object->element, 1,
                                   object->element, stride, expr->span);
            ir_place_of(compiler, one, held);
            return;
        }
        uint16_t offset = 0;
        // What works the index out may change what holds the run, or move it.
        if (!expr_writes_no_arrays(compiler, expr->index.index) &&
            read_through_runs(compiler, expr)) {
            return;
        }
        if (can_address(compiler, expr->index.object) &&
            compile_address(compiler, expr->index.object, &offset)) {
            // One step from the address of what holds the run, and the
            // run's own place in it read with the element: the address
            // is still the holder's, which is what the step is checked
            // against.
            compile_expr(compiler, expr->index.index);
            stack_pop(compiler, 1);
            offset_addr(compiler, object->element->byte_size,
                        (uint16_t)object->count, object->element, expr->span);
            stack_pop(compiler, 1);
            stack_push(compiler, stride);
            load_at(compiler, offset, object->element, expr->span);
            return;
        }
        // The run is a constant, so it is in the chunk already: one of
        // it is read there rather than copied into slots to be read back.
        uint16_t wide = object->slots;
        KestValue *held = folding_room(compiler, wide == 0 ? 1 : wide);
        const char *why = NULL;
        if (held != NULL && wide > 0 &&
            kest_fold_const(compiler->program, expr->index.object, held, wide,
                            &why, NULL) == wide) {
            uint32_t first = 0;
            if (!constant_run(compiler, object, held, wide, expr->span,
                              &first)) {
                return;
            }
            counted_fold(compiler, wide);
            compile_expr(compiler, expr->index.index);
            stack_pop(compiler, 1);
            stack_push(compiler, stride);
            uint32_t one = ir_emit(compiler, KEST_IR_CONST_AT, object->element,
                                   1, object->element, stride, expr->span);
            ir_carries(compiler, one, (uint16_t)first, stride,
                       (uint16_t)object->count);
            return;
        }

        // Not a place and not an address, which is what a value where
        // it stands is: what a call gave back. It goes into slots of its
        // own and is indexed there, the same way a walk of one copies it
        // before walking it.
        if (object->slots > 0) {
            uint16_t kept = reserve_slot(compiler, object->slots);
            compile_expr(compiler, expr->index.object);
            stack_pop(compiler, object->slots);
            store_slots(compiler, kept, object->slots, object, expr->span);
            compile_expr(compiler, expr->index.index);
            stack_pop(compiler, 1);
            stack_push(compiler, stride);
            uint32_t where =
                run_place(compiler, kept, stride, (uint16_t)object->count,
                          stride, object->element, expr->span);
            uint32_t one = ir_emit(compiler, KEST_IR_LOAD, object->element, 1,
                                   object->element, stride, expr->span);
            ir_place_of(compiler, one, where);
            return;
        }
        fault(compiler, expr->span, "this indexes a run of nothing");
        return;
    }
    compile_expr(compiler, expr->index.object);
    compile_expr(compiler, expr->index.index);
    // What comes off is one element, which is what the run holds and not
    // what the expression is: a value standing where an optional is
    // wanted is widened by the checker, and read at the width of the
    // widened type this took the element and the bytes after it out of a
    // run that has no tag in it. The tag goes on afterwards, the same as
    // it does after a call.
    const KestType *one = object == NULL || object->element == NULL
                              ? expr->type
                              : object->element;
    stack_pop(compiler, (uint32_t)(value_slots(object) + 1));
    if (object != NULL && object->tag == KEST_T_TEXT) {
        stack_push(compiler, 1);
        ir_emit(compiler, KEST_IR_TEXT_AT, object, 2, expr->type, 1,
                expr->span);
        return;
    }
    stack_push(compiler, value_slots(one));
    uint32_t held = elem_place(compiler, ir_top(compiler, 1),
                               ir_top(compiler, 0), 0, one, expr->span);
    uint32_t read = ir_emit(compiler, KEST_IR_LOAD, one, 2, one,
                            value_slots(one), expr->span);
    ir_place_of(compiler, read, held);
}

static void compile_text(Compiler *compiler, const KestExpr *expr) {
    // A signed whole number is handed to the join as it is and written
    // into the text being made, rather than made into a text of its own
    // first and copied: three numbers in one line of a log were four
    // pieces of text made and three thrown away. Sixteen pieces is as
    // many as the join can say this about. `KEST_NOOPT` makes every
    // number a text first, which is what the gate holds this to.
    //
    // A number on its own is `text.i` and nothing after it: joining one
    // piece is a copy of a text nobody else holds.
    static atomic_int plain = -1;
    bool optimizing = !kest_ir_asked_off("KEST_NOOPT", &plain);
    bool numbers_in = optimizing && expr->text.count > 1 &&
                      expr->text.count <= KEST_NUMBERED_MOST;
    uint16_t which = 0;
    uint16_t numbered = 0;
    for (uint32_t i = 0; i < expr->text.count; i++) {
        const KestTextPart *part = &expr->text.parts[i];
        if (part->value == NULL) {
            KestValue value = {0};
            size_t length = 0;
            value.text = literal_text(compiler, part->text, &length);
            emit_text_constant(compiler, value.text, length, expr->type,
                               expr->span);
            continue;
        }
        compile_expr(compiler, part->value);
        const KestType *type = part->value->type;
        if (type == NULL || type->tag == KEST_T_TEXT) {
            continue;
        }
        if (numbers_in && type->tag == KEST_T_INT && !kest_is_unsigned(type) &&
            value_slots(type) == 1) {
            which |= (uint16_t)(1u << i);
            numbered++;
            continue;
        }
        // A set of bits is written the way it is built, so the names it
        // holds have to come with it. The layout already carries the
        // type, so nothing new is stored for it.
        // A run of slots whose text is a piece of text, so what the
        // walk of the parts counts has to come back to the two slots one
        // is. An optional is the same shape: what it holds, and a tag
        // after it.
        bool laid_out = type->tag == KEST_T_FLAGS || type->tag == KEST_T_ENUM ||
                        type->tag == KEST_T_OPTIONAL ||
                        type->tag == KEST_T_STRUCT || type->tag == KEST_T_FIXED;
        stack_pop(compiler, value_slots(type));
        stack_push(compiler, 2);
        uint32_t written = ir_emit(compiler, KEST_IR_TEXT_OF, type, 1,
                                   expr->type, 2, expr->span);
        if (laid_out) {
            ir_carries(compiler, written, layout_of(compiler, type), 0, 0);
        }
    }
    if (optimizing && expr->text.count == 1 &&
        expr->text.parts[0].value != NULL &&
        expr->text.parts[0].value->type != NULL &&
        expr->text.parts[0].value->type->tag != KEST_T_TEXT) {
        return;
    }
    stack_pop(compiler, (uint32_t)(expr->text.count * 2 - numbered));
    stack_push(compiler, 2);
    uint32_t joined =
        ir_emit(compiler, KEST_IR_TEXT_JOIN, expr->type,
                (uint16_t)expr->text.count, expr->type, 2, expr->span);
    ir_carries(compiler, joined, (uint16_t)expr->text.count, which, 0);
}

static void compile_if(Compiler *compiler, const KestExpr *expr) {
    const KestBranch *branch = expr->branch;
    uint16_t gives = branch->gives ? value_slots(expr->type) : 0;

    // A condition settled where it is written: the arm that runs is the
    // only one compiled, and it leaves what the `if` would.
    bool settled;
    if (branch->binding.length == 0 &&
        known_truth(compiler, branch->condition, &settled)) {
        if (settled) {
            if (branch->then_value != NULL) {
                compile_expr(compiler, branch->then_value);
            } else {
                compile_block(compiler, &branch->then_body);
            }
        } else if (branch->otherwise != NULL) {
            compile_expr(compiler, branch->otherwise);
        } else if (branch->else_value != NULL) {
            compile_expr(compiler, branch->else_value);
        } else if (branch->has_else) {
            compile_block(compiler, &branch->else_body);
        }
        return;
    }

    Exits otherwise = compile_condition(compiler, branch->condition,
                                        branch->binding.length > 0);

    // `if let` leaves what the optional held below the tag the jump
    // consumed. The taken arm binds it; the other arm drops it.
    uint16_t held = 0;
    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    // What the condition left, which the arm that runs binds and the one
    // that does not drops. It is one value read on either way out.
    KestIrRef bound = KEST_IR_NONE;
    if (branch->binding.length > 0) {
        const KestType *optional = branch->condition->type;
        held = (uint16_t)(value_slots(optional) - 1);
        compiler->depth++;
        uint16_t slot =
            declare_local(compiler, branch->binding,
                          optional == NULL ? NULL : optional->element);
        bound = ir_top(compiler, 0);
        stack_pop(compiler, held);
        store_slots(compiler, slot, held,
                    optional == NULL ? NULL : optional->element, expr->span);
    }

    uint16_t ways = 0;
    if (branch->then_value != NULL) {
        compile_expr(compiler, branch->then_value);
        // Both ways leave the same thing, so the depth after the `if` is
        // the depth after either one of them.
        stack_pop(compiler, gives);
        ways = (uint16_t)(ways + (gives > 0 ? 1 : 0));
    } else {
        compile_block(compiler, &branch->then_body);
    }

    if (branch->binding.length > 0) {
        compiler->depth--;
        compiler->local_count = names;
        compiler->next_slot = slots;
    }

    if (!branch->has_else && held == 0) {
        land_exits(compiler, &otherwise);
        return;
    }
    uint32_t done = ir_go(compiler, expr->span);
    land_exits(compiler, &otherwise);
    if (held > 0) {
        ir_leaves(compiler, bound);
        ir_emit(compiler, KEST_IR_DROP, NULL, 1, NULL, 0, expr->span);
    }
    if (branch->otherwise != NULL) {
        compile_expr(compiler, branch->otherwise);
        stack_pop(compiler, gives);
        ways = (uint16_t)(ways + (gives > 0 ? 1 : 0));
    } else if (branch->else_value != NULL) {
        compile_expr(compiler, branch->else_value);
        stack_pop(compiler, gives);
        ways = (uint16_t)(ways + (gives > 0 ? 1 : 0));
    } else if (branch->has_else) {
        compile_block(compiler, &branch->else_body);
    }
    ir_lands(compiler, done);
    stack_push(compiler, gives);
    if (ways > 0) {
        ir_emit(compiler, KEST_IR_MEET, expr->type, ways, expr->type, gives,
                expr->span);
    }
}

static void compile_match(Compiler *compiler, const KestExpr *expr) {
    const KestChoose *choose = expr->choose;
    uint32_t count = choose->subject_count;
    if (count > 8) {
        fault(compiler, expr->span,
              "this matches more things at once than there are "
              "instructions for");
        return;
    }
    const KestType *chosen[8];
    uint16_t subject[8];
    for (uint32_t i = 0; i < count; i++) {
        chosen[i] = choose->subjects[i]->type;
        if (chosen[i] == NULL || chosen[i]->tag != KEST_T_ENUM) {
            fault(compiler, expr->span,
                  "this matches something that is "
                  "not an enum");
            return;
        }
    }
    uint16_t gives = value_slots(expr->type);

    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    compiler->depth++;

    // Each subject goes into slots of its own, so an arm can name what a
    // case was carrying without moving anything.
    for (uint32_t i = 0; i < count; i++) {
        subject[i] = reserve_slot(compiler, chosen[i]->slots);
        compile_expr(compiler, choose->subjects[i]);
        stack_pop(compiler, chosen[i]->slots);
        store_slots(compiler, subject[i], chosen[i]->slots, chosen[i],
                    expr->span);
    }

    // Where the arms leave it, as many as there are.
    Exits leaves = {NULL, 0, 0};
    // How many arms left a value behind them, which is how many ways
    // there are of arriving at what the match is worth.
    uint16_t ways = 0;
    for (uint32_t a = 0; a < choose->arm_count; a++) {
        const KestArm *arm = &choose->arms[a];
        bool blanket = arm->part_count == 1 && arm->parts[0].name.length == 0;

        // One test per position that names a case. A position that says
        // `else` tests nothing, so an arm of them tests nothing at all.
        // Nor does the last arm: the checker refuses a `match` that does
        // not answer every combination, and a tag is a case of its type
        // wherever it came from -- a host's is asked at the crossing and
        // one read out of memory where it is read -- so a run that got
        // past every other arm is in this one.
        bool last = a + 1 == choose->arm_count;
        uint32_t nexts[8];
        uint32_t next_count = 0;
        bool unknown = false;
        for (uint32_t p = 0; !blanket && p < arm->part_count && p < count;
             p++) {
            const KestArmPart *part = &arm->parts[p];
            if (part->name.length == 0) {
                continue;
            }
            const KestVariantType *variant = kest_case_called(
                compiler->program, chosen[p], span_text(compiler, part->name),
                part->name.length);
            if (variant == NULL) {
                unknown = true;
                break;
            }
            uint32_t index = (uint32_t)(variant - chosen[p]->cases);
            if (last && !asks_the_last(chosen[p])) {
                continue;
            }
            stack_push(compiler, 1);
            load_slots(compiler, subject[p], 1, whole_type(compiler),
                       expr->span);
            KestValue tag = {0};
            tag.integer = (int64_t)index;
            emit_constant(compiler, tag, KEST_CONST_INT, whole_type(compiler),
                          expr->span);
            stack_pop(compiler, 1);
            ir_emit(compiler, KEST_IR_EQ, whole_type(compiler), 2,
                    truth_type(compiler), 1, expr->span);
            stack_pop(compiler, 1);
            nexts[next_count++] = ir_ask(compiler, false, expr->span);
        }
        if (unknown) {
            continue;
        }

        uint16_t arm_names = compiler->local_count;
        compiler->depth++;
        for (uint32_t p = 0; !blanket && p < arm->part_count && p < count;
             p++) {
            const KestArmPart *part = &arm->parts[p];
            if (part->name.length == 0) {
                continue;
            }
            const KestVariantType *variant = kest_case_called(
                compiler->program, chosen[p], span_text(compiler, part->name),
                part->name.length);
            for (uint32_t b = 0; b < part->binding_count && variant != NULL &&
                                 b < variant->payload_count;
                 b++) {
                bind_local(compiler, part->bindings[b],
                           (uint16_t)(subject[p] + variant->offsets[b]),
                           variant->payload[b]);
            }
        }
        if (arm->value != NULL) {
            compile_expr(compiler, arm->value);
            // Every arm leaves the same thing, so the depth after the
            // match is the depth after any one of them.
            stack_pop(compiler, gives);
            ways = (uint16_t)(ways + (gives > 0 ? 1 : 0));
        } else {
            compile_block(compiler, &arm->body);
        }
        compiler->depth--;
        compiler->local_count = arm_names;

        // And the last arm falls through to where the others meet, the
        // way an `if`'s second arm does: a branch from it would land on
        // the operation after itself.
        if (!last) {
            take_exit(compiler, &leaves, ir_go(compiler, expr->span));
        } else if (next_count > 0) {
            uint32_t past = ir_go(compiler, expr->span);
            for (uint32_t i = 0; i < next_count; i++) {
                ir_lands(compiler, nexts[i]);
            }
            emit_unreachable_case(compiler, expr->span);
            ir_lands(compiler, past);
            next_count = 0;
        }
        for (uint32_t i = 0; i < next_count; i++) {
            ir_lands(compiler, nexts[i]);
        }
    }
    land_exits(compiler, &leaves);
    stack_push(compiler, gives);
    if (ways > 0) {
        ir_emit(compiler, KEST_IR_MEET, expr->type, ways, expr->type, gives,
                expr->span);
    }

    compiler->depth--;
    compiler->local_count = names;
    compiler->next_slot = slots;
}

static void compile_array(Compiler *compiler, const KestExpr *expr) {
    const KestType *element = expr->type == NULL ? NULL : expr->type->element;
    // That many of something is the values themselves, one after another,
    // and nothing is built: they are already where they belong.
    if (expr->type != NULL && expr->type->tag == KEST_T_FIXED) {
        for (uint32_t i = 0; i < expr->array.count; i++) {
            compile_expr(compiler, expr->array.items[i]);
        }
        if (expr->array.count != 1) {
            ir_emit(compiler, KEST_IR_MAKE, expr->type,
                    (uint16_t)expr->array.count, expr->type,
                    value_slots(expr->type), expr->span);
        }
        return;
    }
    uint16_t slots = value_slots(element);
    for (uint32_t i = 0; i < expr->array.count; i++) {
        compile_expr(compiler, expr->array.items[i]);
    }
    stack_pop(compiler, (uint32_t)(expr->array.count * slots));
    stack_push(compiler, 1);
    uint32_t made =
        ir_emit(compiler, KEST_IR_ARRAY, expr->type,
                (uint16_t)expr->array.count, expr->type, 1, expr->span);
    ir_carries(compiler, made, (uint16_t)expr->array.count,
               layout_of(compiler, element), 0);
}

static void compile_expr_kind(Compiler *compiler, const KestExpr *expr) {
    switch (expr->kind) {
    // Compiled where the function it is handed to calls it, and nowhere
    // else: the checker lets one be written as an argument and nothing more.
    case KEST_EXPR_BLOCK:
        fault(compiler, expr->span, "a block is compiled where it is called");
        return;
    case KEST_EXPR_INT: {
        KestValue value = {0};
        // The lexer's reader, which the checker also uses, because a `u64`
        // literal does not fit in the signed accumulator this used to have.
        bool overflow = false;
        value.integer = (int64_t)kest_token_integer(
            span_text(compiler, expr->span), expr->span.length, &overflow);
        emit_constant(compiler, value, KEST_CONST_INT, expr->type, expr->span);
        break;
    }
    case KEST_EXPR_FLOAT: {
        KestValue value = {0};
        // An `f32` literal is the nearest `f32`, and not the one nearest to the
        // nearest `f64`.
        value.real = kest_literal_real(compiler->program->source, expr->span,
                                       kest_is_narrow(expr->type));
        emit_constant(compiler, value, KEST_CONST_FLOAT, expr->type,
                      expr->span);
        break;
    }
    case KEST_EXPR_STRING: {
        KestValue value = {0};
        KestSpan content = {expr->span.offset + 1, expr->span.length - 2};
        size_t length = 0;
        value.text = literal_text(compiler, content, &length);
        emit_text_constant(compiler, value.text, length, expr->type,
                           expr->span);
        break;
    }
    case KEST_EXPR_BYTE: {
        // The same escapes a string has, read the same way, so a byte written
        // in one and a byte written on its own are one spelling.
        KestSpan content = {expr->span.offset + 1, expr->span.length - 2};
        const char *held = literal_text(compiler, content, NULL);
        KestValue value = {0};
        value.integer = (unsigned char)held[0];
        emit_constant(compiler, value, KEST_CONST_INT, expr->type, expr->span);
        break;
    }
    case KEST_EXPR_BOOL:
        stack_push(compiler, 1);
        ir_emit(compiler, expr->boolean ? KEST_IR_TRUE : KEST_IR_FALSE,
                expr->type, 0, expr->type, 1, expr->span);
        break;

    case KEST_EXPR_NONE:
        push_none(compiler, expr->type, expr->span);
        break;
    case KEST_EXPR_TRY:
        compile_try(compiler, expr);
        break;
    case KEST_EXPR_NAME:
        compile_name(compiler, expr);
        break;
    case KEST_EXPR_UNARY:
        if (kest_is_vector(expr->unary.operand->type)) {
            vector_negated(compiler, expr->unary.operand,
                           expr->unary.operand->type, expr->span);
            break;
        }
        compile_expr(compiler, expr->unary.operand);
        if (expr->unary.op == KEST_TOK_BANG) {
            ir_emit(compiler, KEST_IR_NOT, expr->type, 1, expr->type, 1,
                    expr->span);
        } else if (expr->unary.op == KEST_TOK_TILDE && expr->type != NULL &&
                   expr->type->tag == KEST_T_FLAGS) {
            through_named(compiler, expr->type, KEST_IR_XOR, expr->span);
        } else if (expr->unary.op == KEST_TOK_TILDE) {
            ir_emit(compiler, KEST_IR_FLIP, expr->type, 1, expr->type, 1,
                    expr->span);
            // `~0` is every bit of the width it is declared at, so a `u8` one
            // is 255 rather than the slot's -1.
            ir_wrap(compiler, expr->type, expr->span);
        } else {
            ir_emit(compiler, KEST_IR_NEG, expr->type, 1, expr->type, 1,
                    expr->span);
            ir_narrow(compiler, expr->type, expr->span);
        }
        break;
    case KEST_EXPR_BINARY:
        // Arithmetic on what is written down is worked out here rather than
        // on every run: there is no negative literal, so every `0 - 1` in a
        // body was two constants and a subtraction each time it ran. The
        // folder answers what the machine answers, wrapping included, and
        // does not work out a division by nought, so that stays a refusal
        // where it runs.
        if (expr->type != NULL &&
            (expr->type->tag == KEST_T_INT ||
             expr->type->tag == KEST_T_FLOAT) &&
            compile_folded(compiler, expr)) {
            break;
        }
        compile_binary(compiler, expr);
        break;
    case KEST_EXPR_CALL:
        compile_call(compiler, expr);
        break;
    case KEST_EXPR_FIELD:
        compile_field(compiler, expr);
        break;
    case KEST_EXPR_INDEX:
        compile_index(compiler, expr);
        break;

    case KEST_EXPR_TEXT:
        compile_text(compiler, expr);
        break;

    case KEST_EXPR_IF:
        compile_if(compiler, expr);
        break;

    case KEST_EXPR_MATCH:
        compile_match(compiler, expr);
        break;

    case KEST_EXPR_ARRAY:
        compile_array(compiler, expr);
        break;
    }
}

// What an expression left on the stack against what its type says it is. The
// compiler adds this up as it goes and reads it once, as `stack_high_water`,
// to say how much operand stack a body needs -- and it is the same count the
// machine moves by, so the two parting company is either a body sized for a
// stack it does not use or a value read at the wrong width: a byte literal
// counted twice is the first, and an element read at the width of the optional
// it is about to become is the second. Held at every
// expression rather than measured afterwards, because the expression is what
// names it.
static void hold_width(Compiler *compiler, const KestExpr *expr,
                       uint32_t before) {
    if (compiler->out_of_memory) {
        return;
    }
    hold_slots(compiler, expr->span);
    if (compiler->past_a_limit) {
        return;
    }
    int32_t grew = (int32_t)compiler->stack_depth - (int32_t)before;
    uint16_t want = value_slots(expr->type);
    if (grew == (int32_t)want) {
        return;
    }
    refuse(compiler, expr->span, "K0505",
           "this leaves %d slot(s) of stack and is %u wide", grew, want);
    kest_diags_fault(compiler->program->diags,
                     "the compiler's count of the stack and the width of a "
                     "value disagree");
}

static void compile_expr(Compiler *compiler, const KestExpr *expr) {
    if (expr == NULL || compiler->out_of_memory) {
        return;
    }
    uint32_t before = compiler->stack_depth;
    // A truth settled where it is written, which is a question about the
    // count of a walk written out once a turn, is that truth.
    bool settled;
    if (known_truth(compiler, expr, &settled)) {
        stack_push(compiler, 1);
        ir_emit(compiler, settled ? KEST_IR_TRUE : KEST_IR_FALSE, expr->type, 0,
                expr->type, 1, expr->span);
    } else if (expr->wrapped) {
        // Worked out as what the optional holds: which width a number is made
        // in, and whether it is a float at all, is read off the type.
        KestExpr held = *expr;
        held.wrapped = false;
        held.type = expr->type->element;
        compile_expr_kind(compiler, &held);
    } else {
        compile_expr_kind(compiler, expr);
    }
    // The checker decided this value stands where an optional is wanted, so
    // the tag goes after it.
    if (expr->wrapped) {
        stack_push(compiler, 1);
        ir_emit(compiler, KEST_IR_TRUE, truth_type(compiler), 0,
                truth_type(compiler), 1, expr->span);
        ir_emit(compiler, KEST_IR_MAKE, expr->type, 2, expr->type,
                value_slots(expr->type), expr->span);
    }
    hold_width(compiler, expr, before);
}

static void compile_block(Compiler *compiler, const KestBlock *block);

// The operation that left `value` behind, or NULL.
static const KestIrOp *made_by(const KestIrBody *body, KestIrRef value) {
    if (value == KEST_IR_NONE || value >= body->value_count) {
        return NULL;
    }
    // A value is written down with the operations there were once it was made.
    uint32_t after = body->values[value].made_by;
    return after > 0 && after <= body->op_count &&
                   body->ops[after - 1].dest == value
               ? &body->ops[after - 1]
               : NULL;
}

// The slot a value was read out of, when it is one slot read from the frame,
// or -1.
static int32_t read_out_of(const KestIrBody *body, KestIrRef value) {
    const KestIrOp *op = made_by(body, value);
    if (op == NULL || op->kind != KEST_IR_LOAD ||
        op->place == KEST_IR_NO_PLACE) {
        return -1;
    }
    const KestIrPlace *place = &body->places[op->place];
    if (place->kind != KEST_IR_PLACE_SLOT || place->slots != 1) {
        return -1;
    }
    return place->slot;
}

// Whether a call is to a body that keeps runs: compiled already, and doing
// nothing that could make an array shorter. A body compiled later, and the
// body being compiled, are not known yet and are taken as not.
static bool calls_a_keeper(const Compiler *compiler, const KestIrOp *op) {
    const KestModule *module = compiler->module;
    if (module == NULL || op->imm[0] >= module->count) {
        return false;
    }
    const KestChunk *callee = module->functions[op->imm[0]];
    return callee != NULL && callee != compiler->compiling &&
           callee->keeps_runs;
}

// Whether the body just written keeps runs, for the calls of it written
// after it.
static bool keeps_runs(const Compiler *compiler) {
    const KestIrBody *body = compiler->body;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        switch ((KestIrKind)op->kind) {
        case KEST_IR_CALL:
            if (!calls_a_keeper(compiler, op)) {
                return false;
            }
            break;
        case KEST_IR_CALL_VALUE:
        case KEST_IR_CALL_HOST:
        case KEST_IR_FIT:
        case KEST_IR_FIT_TEXT:
        case KEST_IR_POP_LAST:
        case KEST_IR_TAKE:
        case KEST_IR_CLEAR:
        case KEST_IR_REGION_CLOSE:
            return false;
        default:
            break;
        }
    }
    return true;
}

// Whether nothing in the operations from `from` on can make an array shorter
// or take one away, or store into the slot `counter` is in: no call but to a
// body that keeps its arrays, since a body handed one may take from it; no
// taking, emptying or resizing; and no working memory closed. Growing an
// array is not among them: the bytes may move, and every read asks the
// handle where they are.
static bool walk_keeps(const Compiler *compiler, uint32_t from,
                       uint16_t counter) {
    const KestIrBody *body = compiler->body;
    for (uint32_t i = from; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind == KEST_IR_CALL && !calls_a_keeper(compiler, op)) {
            return false;
        }
        switch ((KestIrKind)op->kind) {
        case KEST_IR_CALL_VALUE:
        case KEST_IR_CALL_HOST:
        case KEST_IR_FIT:
        case KEST_IR_FIT_TEXT:
        case KEST_IR_POP_LAST:
        case KEST_IR_TAKE:
        case KEST_IR_CLEAR:
        case KEST_IR_REGION_CLOSE:
            return false;
        default:
            break;
        }
        if (op->kind == KEST_IR_PUT && op->place != KEST_IR_NO_PLACE) {
            const KestIrPlace *place = &body->places[op->place];
            if (place->kind == KEST_IR_PLACE_RUN ||
                (place->kind == KEST_IR_PLACE_SLOT && counter >= place->slot &&
                 counter < place->slot + place->slots)) {
                return false;
            }
        }
    }
    return true;
}

// Whether anything from `from` on stores into `slot`. What the last to store
// into each slot was is kept up as the body grows, so that a walk with many
// reads in it goes over its operations once. Without room to keep it the answer
// is yes, and the read asks.
static bool stored_into(Compiler *compiler, uint32_t from, uint16_t slot) {
    const KestIrBody *body = compiler->body;
    if (compiler->slot_high_water > compiler->stored_room) {
        uint32_t room = compiler->stored_room == 0 ? 32 : compiler->stored_room;
        while (room < compiler->slot_high_water) {
            room *= 2;
        }
        uint32_t *stored =
            KEST_ARENA_ARRAY(compiler->ir->arena, uint32_t, room);
        if (stored == NULL) {
            return true;
        }
        memset(stored, 0, room * sizeof *stored);
        if (compiler->stored_room > 0) {
            memcpy(stored, compiler->stored,
                   compiler->stored_room * sizeof *stored);
        }
        compiler->stored = stored;
        compiler->stored_room = room;
    }
    for (; compiler->stored_to < body->op_count; compiler->stored_to++) {
        const KestIrOp *op = &body->ops[compiler->stored_to];
        if (op->kind != KEST_IR_PUT || op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        const KestIrPlace *place = &body->places[op->place];
        for (uint32_t k = 0;
             place->kind == KEST_IR_PLACE_SLOT && k < place->slots; k++) {
            if (place->slot + k < compiler->stored_room) {
                // One more than which it was, so that nought is none.
                compiler->stored[place->slot + k] = compiler->stored_to + 1;
            }
        }
    }
    return slot >= compiler->stored_room || compiler->stored[slot] > from;
}

// A small whole number the body holds and nothing below nought: `k` in
// `i * k` and `c` in `i + c`.
static bool small_constant(const KestIrBody *body, KestIrRef value,
                           uint32_t *into) {
    const KestIrOp *op = made_by(body, value);
    if (op == NULL || op->kind != KEST_IR_CONST || op->imm[1] != 1 ||
        op->imm[0] >= body->constant_count ||
        body->constant_classes[op->imm[0]] != KEST_CONST_INT) {
        return false;
    }
    int64_t held = body->constants[op->imm[0]].integer;
    if (held < 0 || held > UINT16_MAX) {
        return false;
    }
    *into = (uint32_t)held;
    return true;
}

// Whether a whole number is thirty-two bits wide or more, which is what a
// count times a small number and plus another is cut to without changing
// when the guard has asked that the largest of them fits in thirty-one.
static bool wide_whole(const KestType *type) {
    return type != NULL && type->tag == KEST_T_INT && type->width >= 32;
}

// The index an element is read at, when it is the count in `counter` times a
// small number and plus another -- `i * 2 + 1` -- with nothing between but
// cutting to a width it fits in: the scale and what is added. The largest the
// index is, is then the last turn's, and one question asked where the walk
// begins says it is inside the array.
static bool counted_at(const KestIrBody *body, KestIrRef value,
                       uint16_t counter, uint32_t *scale, uint32_t *plus,
                       int depth) {
    const KestIrOp *op = made_by(body, value);
    if (op == NULL || depth > 6) {
        return false;
    }
    if (op->kind == KEST_IR_LOAD) {
        *scale = 1;
        *plus = 0;
        return read_out_of(body, value) == (int32_t)counter;
    }
    if (op->kind == KEST_IR_NARROW && op->arg_count == 1 &&
        wide_whole(op->type)) {
        return counted_at(body, body->args[op->first_arg], counter, scale, plus,
                          depth + 1);
    }
    if ((op->kind != KEST_IR_MUL && op->kind != KEST_IR_ADD) ||
        op->arg_count != 2 || !wide_whole(op->type)) {
        return false;
    }
    for (int side = 0; side < 2; side++) {
        uint32_t k = 0;
        if (!small_constant(body, body->args[op->first_arg + (uint32_t)side],
                            &k) ||
            !counted_at(body, body->args[op->first_arg + 1u - (uint32_t)side],
                        counter, scale, plus, depth + 1)) {
            continue;
        }
        if (op->kind == KEST_IR_MUL) {
            if (k == 0) {
                return false;
            }
            *scale *= k;
            *plus *= k;
        } else {
            *plus += k;
        }
        return *scale <= UINT16_MAX && *plus <= UINT16_MAX;
    }
    return false;
}

// Whether nothing from `from` on calls anything, reaches the heap or moves
// what a handle points at: where the elements of an array held there are,
// and how far apart, stay what they were where the walk began.
static bool walk_still(const Compiler *compiler, uint32_t from) {
    const KestIrBody *body = compiler->body;
    for (uint32_t i = from; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if (op->kind == KEST_IR_CALL || op->kind == KEST_IR_CALL_VALUE ||
            op->kind == KEST_IR_CALL_HOST ||
            (op->effects & (KEST_IR_EFFECT_ALLOCATES | KEST_IR_EFFECT_MOVES |
                            KEST_IR_EFFECT_HOST)) != 0) {
            return false;
        }
    }
    return true;
}

// Every element read or written from `from` on at the count in `counter`, of
// an array held in a slot nothing from there on stores into, in a walk that
// counts from nought or more up to what `limit` holds and keeps its arrays:
// inside the array outright when the array is the one in `measured`, whose
// length the limit is, and inside it whenever that array is at least
// as long as the limit otherwise, which is asked once where the walk begins
//. `limit` is -1 for a walk whose limit is the length of `measured`
// by construction.
static void prove_walk(Compiler *compiler, uint32_t from, int32_t measured,
                       uint16_t counter, int32_t limit) {
    KestIrBody *body = compiler->body;
    if (body == NULL || compiler->ir->out_of_memory ||
        !walk_keeps(compiler, from, counter)) {
        return;
    }
    bool still = walk_still(compiler, from);
    for (uint32_t i = from; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        if ((op->kind != KEST_IR_LOAD && op->kind != KEST_IR_PUT &&
             op->kind != KEST_IR_ADDR) ||
            op->place == KEST_IR_NO_PLACE) {
            continue;
        }
        KestIrPlace *place = &body->places[op->place];
        uint32_t scale = 1;
        uint32_t plus = 0;
        if (place->kind != KEST_IR_PLACE_ELEM || place->type == NULL ||
            place->in_bounds || place->guarded ||
            !counted_at(body, place->index, counter, &scale, &plus, 0)) {
            continue;
        }
        int32_t held = read_out_of(body, place->base);
        if (held < 0 || stored_into(compiler, from, (uint16_t)held)) {
            continue;
        }
        if (held == measured && scale == 1 && plus == 0) {
            place->in_bounds = true;
            place->guard_held = (uint16_t)held;
            place->guard_counter = counter;
            place->still = still;
            place->guard_from = from;
        } else if (limit >= 0) {
            place->guarded = true;
            place->guard_held = (uint16_t)held;
            place->guard_counter = counter;
            place->guard_limit = (uint16_t)limit;
            place->guard_scale = (uint16_t)scale;
            place->guard_plus = (uint16_t)plus;
            place->still = still;
            place->guard_from = from;
        }
    }
}

static Loop *open_loop(Compiler *compiler, KestSpan span) {
    if (compiler->loop_count == MAX_LOOPS) {
        refuse_limit(compiler, span, "loops nest more than %d deep", MAX_LOOPS);
        return NULL;
    }
    Loop *loop = &compiler->loops[compiler->loop_count++];
    loop->start = compiler->body->op_count;
    loop->deferred = compiler->defer_count;
    loop->regions = compiler->region_count;
    loop->break_count = 0;
    loop->continue_count = 0;
    return loop;
}

// The pad every `continue` lands on sits between the body and the step, which
// is why continuing runs the step rather than skipping it.
static void land_continues(Compiler *compiler, Loop *loop) {
    land_each(compiler, loop->continues, loop->continue_count);
}

// Where the loop ends: the test that let it be skipped and every `break` land
// here, whatever went back at the bottom.
static void land_exit(Compiler *compiler, Loop *loop, const Exits *exits) {
    land_exits(compiler, exits);
    for (uint32_t i = 0; i < loop->break_count; i++) {
        ir_lands(compiler, loop->breaks[i]);
    }
    compiler->loop_count--;
}

static void finish_loop(Compiler *compiler, Loop *loop, const Exits *exits,
                        KestSpan span) {
    ir_go_back(compiler, loop->start, span);
    land_exit(compiler, loop, exits);
}

static void close_loop(Compiler *compiler, Loop *loop, const Exits *exits,
                       KestSpan span) {
    land_continues(compiler, loop);
    finish_loop(compiler, loop, exits, span);
}

// What a walk keeps its place with. Every `for` in the language is this: a
// count in a slot, and either a limit beside it to count to or a store to look
// through. Which of the two is the only thing that differs between the five
// things a `for` can walk, so it is a field rather than four functions that
// agree because they were written in the same week.
typedef struct {
    uint16_t count;
    // Counting. The slot holding what the count is compared with.
    uint16_t limit;
    // What the count is, which says whether it has a sign.
    const KestType *counts;
    bool unsigned_count;
    // Looking. A store hands out slots that go dead, so there is no limit to
    // count to and the next live one is searched for.
    bool searching;
    uint16_t searched;
} Walk;

// The test that decides whether there is a first turn, written above the loop
// because every turn after it is decided at the bottom. Gives back where the
// way out is written, for `land_exit` to fill in.
static uint32_t open_walk(Compiler *compiler, Walk walk, KestSpan span) {
    if (walk.searching) {
        uint32_t at =
            ir_emit(compiler, KEST_IR_SEEK_FROM, NULL, 0, NULL, 0, span);
        ir_carries(compiler, at, walk.searched, walk.count, 0);
        return at;
    }

    stack_push(compiler, 1);
    load_slots(compiler, walk.count, 1, walk.counts, span);
    stack_push(compiler, 1);
    load_slots(compiler, walk.limit, 1, walk.counts, span);
    stack_pop(compiler, 1);
    ir_emit(compiler, KEST_IR_LT, walk.counts, 2, truth_type(compiler), 1,
            span);
    stack_pop(compiler, 1);
    return ir_ask(compiler, false, span);
}

// The turn: one instruction that counts or looks, decides, and goes back while
// there is another. `continue` lands on it, which is why continuing takes a
// turn rather than skipping one.
static void close_walk(Compiler *compiler, Loop *loop, uint32_t exit, Walk walk,
                       KestSpan span) {
    land_continues(compiler, loop);

    uint32_t at;
    if (walk.searching) {
        at = ir_emit(compiler, KEST_IR_SEEK_NEXT, NULL, 0, NULL, 0, span);
        ir_carries(compiler, at, walk.searched, walk.count, 0);
    } else {
        at = ir_emit(compiler, KEST_IR_NEXT, walk.counts, 0, NULL, 0, span);
        ir_carries(compiler, at, walk.count, walk.limit, 0);
    }
    ir_at(compiler, at)->target = loop->start;

    Exits exits = one_exit(compiler, exit);
    land_exit(compiler, loop, &exits);
}

// And what a statement leaves, which is nothing. A statement is where a value
// is dropped, stored or handed back, so the stack it stands on is the stack the
// next one stands on -- every statement in this tree and in the library is
// compiled from nothing and leaves nothing. The count going under nothing on
// the way is the same fault seen earlier: what clamped at nought is a depth
// that is wrong and right again by the end.
static void hold_empty(Compiler *compiler, const KestStmt *stmt,
                       uint32_t before) {
    if (compiler->out_of_memory) {
        return;
    }
    if (compiler->past_a_limit) {
        compiler->lost_count = false;
        return;
    }
    if (compiler->lost_count) {
        compiler->lost_count = false;
        refuse(compiler, stmt->span, "K0505",
               "this takes more off the stack than it put on");
        kest_diags_fault(compiler->program->diags,
                         "the compiler's count of the stack went under "
                         "nothing");
        return;
    }
    if (compiler->stack_depth == before) {
        return;
    }
    refuse(compiler, stmt->span, "K0505",
           "this leaves the stack %u deep and a statement leaves it as it "
           "found it",
           compiler->stack_depth);
    kest_diags_fault(compiler->program->diags,
                     "the compiler's count of the stack and what a statement "
                     "is disagree");
}

// `for i in from..to`, counted in a slot nobody can name, turn by turn.
static void compile_count(Compiler *compiler, const KestStmt *stmt) {
    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    compiler->depth++;

    uint16_t end_slot = reserve_slot(compiler, 1);
    compile_expr(compiler, stmt->each->until);
    // Whether the end is how long an array held in a slot is, and
    // which slot: `0..len(xs)` counts through `xs`.
    int32_t measured = -1;
    if (compiler->body != NULL && compiler->body->op_count >= 2 &&
        compiler->body->ops[compiler->body->op_count - 1].kind == KEST_IR_LEN &&
        compiler->body->ops[compiler->body->op_count - 1].arg_count == 1) {
        const KestIrOp *len =
            &compiler->body->ops[compiler->body->op_count - 1];
        measured =
            read_out_of(compiler->body, compiler->body->args[len->first_arg]);
    }
    stack_pop(compiler, 1);
    store_slots(compiler, end_slot, 1, stmt->each->until->type, stmt->span);

    // The loop's own count stays where nobody can reach it and the
    // name is a copy of it, the same way a walk of an array works, so
    // assigning to that name cannot make the count go wrong.
    uint16_t index_slot = reserve_slot(compiler, 1);
    compile_expr(compiler, stmt->each->sequence);
    stack_pop(compiler, 1);
    store_slots(compiler, index_slot, 1, whole_type(compiler), stmt->span);

    Walk walk = {index_slot,
                 end_slot,
                 stmt->each->sequence->type,
                 kest_is_unsigned(stmt->each->sequence->type),
                 false,
                 0};
    uint32_t exit = open_walk(compiler, walk, stmt->span);

    Loop *loop = open_loop(compiler, stmt->span);
    if (loop == NULL) {
        return;
    }

    // Where nothing assigns to it there is nothing to go wrong, and
    // the name is the count rather than a copy of it: a load and a
    // store off every turn, which for a loop whose body is small is
    // most of what the turn was. The checker is what knows, because
    // it is what resolved the name.
    if (stmt->each->name_written) {
        uint16_t counter = declare_local(compiler, stmt->each->name,
                                         stmt->each->sequence->type);
        stack_push(compiler, 1);
        load_slots(compiler, index_slot, 1, NULL, stmt->span);
        stack_pop(compiler, 1);
        store_slots(compiler, counter, 1, NULL, stmt->span);
    } else {
        bind_local(compiler, stmt->each->name, index_slot,
                   whole_type(compiler));
    }

    compile_block(compiler, &stmt->each->body);
    // Counting from nought or more to a limit, by a count nothing names
    // but the loop: every element read at it is inside its array when
    // the array is as long as the limit -- which it is outright where
    // the limit is its length -- if nothing in the walk made it
    // shorter.
    if (!stmt->each->name_written &&
        written_index(compiler, stmt->each->sequence) >= 0) {
        prove_walk(compiler, loop->start, measured, index_slot, end_slot);
    }
    close_walk(compiler, loop, exit, walk, stmt->span);

    compiler->depth--;
    compiler->local_count = names;
    compiler->next_slot = slots;
}

// A walk written out once a turn is at most this many turns. Four is the
// neighbours of a cell, which is the walk this is for.
#define MOST_UNROLLED 4
// And its body at most this many operations as a walk, so what is written
// out stays a small part of what the body around it is.
#define MOST_UNROLLED_OPS 400

// Where a body's writing stood, so that a walk compiled one way can be taken
// back and compiled the other: everything in a body is a list written onto the
// end, so taking back is setting the counts back.
typedef struct {
    uint32_t ops;
    uint32_t args;
    uint32_t values;
    uint32_t places;
    uint32_t names;
    uint32_t constants;
    uint32_t folded;
    uint32_t folded_slots;
    uint32_t stack_values;
    uint32_t diags;
    uint32_t errors;
    uint16_t local_count;
    uint32_t next_slot;
    uint32_t stack_depth;
    uint32_t depth;
    uint32_t loop_count;
    bool slots_said;
    bool past_a_limit;
    bool constants_said;
} Written;

static Written written_so_far(const Compiler *compiler) {
    const KestIrBody *body = compiler->body;
    return (Written){body->op_count,
                     body->arg_count,
                     body->value_count,
                     body->place_count,
                     body->name_count,
                     body->constant_count,
                     body->folded,
                     body->folded_slots,
                     compiler->value_count,
                     compiler->program->diags->count,
                     compiler->program->diags->error_count,
                     compiler->local_count,
                     compiler->next_slot,
                     compiler->stack_depth,
                     compiler->depth,
                     compiler->loop_count,
                     compiler->slots_said,
                     compiler->past_a_limit,
                     compiler->constants_said};
}

static void take_back(Compiler *compiler, const Written *to) {
    KestIrBody *body = compiler->body;
    body->op_count = to->ops;
    if (compiler->stored_to > to->ops) {
        // What was read of the part taken back is forgotten with it.
        kest_diags_looked(compiler->program->diags, compiler->stored_to);
        memset(compiler->stored, 0,
               compiler->stored_room * sizeof *compiler->stored);
        compiler->stored_to = 0;
    }
    body->arg_count = to->args;
    body->value_count = to->values;
    body->place_count = to->places;
    body->name_count = to->names;
    body->constant_count = to->constants;
    body->folded = to->folded;
    body->folded_slots = to->folded_slots;
    compiler->value_count = to->stack_values;
    compiler->local_count = to->local_count;
    compiler->next_slot = to->next_slot;
    compiler->stack_depth = to->stack_depth;
    compiler->depth = to->depth;
    compiler->loop_count = to->loop_count;
    // What a form taken back was told goes with it, the limit with the rest:
    // a body told it was past one by a form it does not keep is refused with
    // nothing said, and is handed on as nothing but its end.
    compiler->slots_said = to->slots_said;
    compiler->past_a_limit = to->past_a_limit;
    // Taken back with what it said, so a loop whose unrolled form would hold
    // too many values is told nothing and is not unrolled.
    compiler->constants_said = to->constants_said;
}

// What a promise about a body reads of a run of its operations: every effect
// any of them has, and every body and door any of them calls. Two runs that
// read the same here are the same to every promise, so a walk written out
// once a turn is kept only where it reads the same as the walk it was.
typedef struct {
    uint16_t effects;
    uint32_t count;
    bool overflowed;
    uint32_t called[64];
} Reaches;

static void reaches_of(const KestIrBody *body, uint32_t from, uint32_t to,
                       Reaches *out) {
    memset(out, 0, sizeof *out);
    for (uint32_t i = from; i < to; i++) {
        const KestIrOp *op = &body->ops[i];
        out->effects |= op->effects;
        if (op->kind != KEST_IR_CALL && op->kind != KEST_IR_CALL_VALUE &&
            op->kind != KEST_IR_CALL_HOST) {
            continue;
        }
        uint32_t named = ((uint32_t)op->kind << 16) |
                         (op->kind == KEST_IR_CALL_VALUE ? 0 : op->imm[0]);
        bool had = false;
        for (uint32_t c = 0; c < out->count; c++) {
            had = had || out->called[c] == named;
        }
        if (had) {
            continue;
        }
        if (out->count == sizeof out->called / sizeof out->called[0]) {
            out->overflowed = true;
            continue;
        }
        out->called[out->count++] = named;
    }
}

static bool reach_alike(const Reaches *one, const Reaches *two) {
    if (one->overflowed || two->overflowed || one->effects != two->effects ||
        one->count != two->count) {
        return false;
    }
    for (uint32_t i = 0; i < one->count; i++) {
        bool found = false;
        for (uint32_t j = 0; j < two->count; j++) {
            found = found || one->called[i] == two->called[j];
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

// The count's first value and how many turns there are, when both are
// written where the walk is and the turns are few.
static bool counted_turns(Compiler *compiler, const KestStmt *stmt,
                          int64_t *first, uint32_t *turns) {
    const KestType *counts = stmt->each->sequence->type;
    if (compiler->body == NULL || stmt->each->name_written || counts == NULL ||
        counts->tag != KEST_T_INT || counts->slots > 1) {
        return false;
    }
    bool (*was)(void *, const char *, uint32_t, const KestValue **,
                uint32_t *) = compiler->program->held_name;
    void *was_context = compiler->program->held_context;
    compiler->program->held_name = held_by_body;
    compiler->program->held_context = compiler;
    KestValue from = {0};
    KestValue to = {0};
    bool known = fold_quietly(compiler, stmt->each->sequence, &from) &&
                 fold_quietly(compiler, stmt->each->until, &to);
    compiler->program->held_name = was;
    compiler->program->held_context = was_context;
    if (!known) {
        return false;
    }
    // Compared as the count's own kind of number, which is what the walk's
    // test does.
    if (kest_is_unsigned(counts)) {
        uint64_t low = (uint64_t)from.integer;
        uint64_t high = (uint64_t)to.integer;
        if (high <= low || high - low > MOST_UNROLLED) {
            return false;
        }
        *turns = (uint32_t)(high - low);
    } else {
        if (to.integer <= from.integer ||
            (uint64_t)to.integer - (uint64_t)from.integer > MOST_UNROLLED) {
            return false;
        }
        *turns = (uint32_t)((uint64_t)to.integer - (uint64_t)from.integer);
    }
    *first = from.integer;
    return true;
}

// The walk written out once a turn: the body as many times as there are
// turns, the count in each a value the body holds, a `continue` the end of
// its own turn and a `break` the end of the last. Nothing goes round, so
// nothing counts, tests or spends a step of a budget.
static void compile_unrolled(Compiler *compiler, const KestStmt *stmt,
                             int64_t first, uint32_t turns) {
    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    compiler->depth++;
    bool (*was)(void *, const char *, uint32_t, const KestValue **,
                uint32_t *) = compiler->program->held_name;
    void *was_context = compiler->program->held_context;
    compiler->program->held_name = held_by_body;
    compiler->program->held_context = compiler;
    compiler->unrolling++;

    Loop *loop = open_loop(compiler, stmt->span);
    if (loop != NULL) {
        for (uint32_t turn = 0; turn < turns; turn++) {
            KestValue *count =
                KEST_ARENA_ARRAY(compiler->ir->arena, KestValue, 1);
            if (count == NULL) {
                compiler->out_of_memory = true;
                break;
            }
            count->integer = (int64_t)((uint64_t)first + turn);
            uint16_t turn_names = compiler->local_count;
            compiler->depth++;
            hold_local(compiler, stmt->each->name, stmt->each->sequence->type,
                       count, 1);
            compile_block(compiler, &stmt->each->body);
            compiler->depth--;
            compiler->local_count = turn_names;
            land_continues(compiler, loop);
            loop->continue_count = 0;
        }
        for (uint32_t i = 0; i < loop->break_count; i++) {
            ir_lands(compiler, loop->breaks[i]);
        }
        compiler->loop_count--;
    }

    compiler->unrolling--;
    compiler->program->held_name = was;
    compiler->program->held_context = was_context;
    compiler->depth--;
    compiler->local_count = names;
    compiler->next_slot = slots;
}

// `for i in from..to`. Compiled as a walk, and where the turns are few and
// written where the walk is, compiled again written out once a turn and kept
// that way if it says nothing the walk did not and reads the same to every
// promise. `KEST_NOOPT` keeps every walk a walk, which is what the gate and
// the fuzzer hold the written-out one to.
static void compile_counting(Compiler *compiler, const KestStmt *stmt) {
    static atomic_int off = -1;
    int64_t first = 0;
    uint32_t turns = 0;
    if (kest_ir_asked_off("KEST_NOOPT", &off) ||
        !counted_turns(compiler, stmt, &first, &turns)) {
        compile_count(compiler, stmt);
        return;
    }
    Written before = written_so_far(compiler);
    compile_count(compiler, stmt);
    uint32_t walked_to = compiler->body->op_count;
    // A build that has run out keeps the walk, and what the walk was told: the
    // other form could only end, and take that back.
    if (compiler->out_of_memory || compiler->program->diags->starved ||
        compiler->program->diags->count != before.diags ||
        walked_to - before.ops > MOST_UNROLLED_OPS) {
        return;
    }
    Reaches walked;
    reaches_of(compiler->body, before.ops, walked_to, &walked);
    uint32_t high_water = compiler->slot_high_water;

    take_back(compiler, &before);
    compile_unrolled(compiler, stmt, first, turns);
    Reaches unrolled;
    reaches_of(compiler->body, before.ops, compiler->body->op_count, &unrolled);
    if (!compiler->out_of_memory &&
        compiler->program->diags->count == before.diags &&
        reach_alike(&walked, &unrolled)) {
        return;
    }
    take_back(compiler, &before);
    // What the unrolled form said is taken back with it.
    kest_diags_take_back(compiler->program->diags, before.diags, before.errors);
    compile_count(compiler, stmt);
    if (compiler->slot_high_water < high_water) {
        compiler->slot_high_water = high_water;
    }
}

// What an assignment writes: the value, worked out with what the target held
// when there is an operator, which was read onto the stack above anything the
// place keeps there, or is read where it is.
static void assigned_value(Compiler *compiler, const KestStmt *stmt,
                           uint16_t slot, bool read_in_place) {
    const KestType *type = stmt->assign.target->type;
    // A vector is read whole and worked out a component at a time, which is
    // what its operators are anywhere.
    if (stmt->assign.op != KEST_TOK_EQ && kest_is_vector(type)) {
        VectorSide was = {slot, type};
        if (!read_in_place) {
            was = vector_kept(compiler, type, stmt->span);
        }
        VectorSide by = vector_side(compiler, stmt->assign.value);
        vector_arith(compiler, arithmetic_of(stmt->assign.op), was, by, type,
                     stmt->span);
        return;
    }
    compile_expr(compiler, stmt->assign.value);
    if (stmt->assign.op == KEST_TOK_EQ) {
        return;
    }
    stack_pop(compiler, 1);
    KestIrKind does = KEST_IR_DIV;
    switch (stmt->assign.op) {
    case KEST_TOK_PLUSEQ:
        does = KEST_IR_ADD;
        break;
    case KEST_TOK_MINUSEQ:
        does = KEST_IR_SUB;
        break;
    case KEST_TOK_STAREQ:
        does = KEST_IR_MUL;
        break;
    default:
        break;
    }
    ir_emit(compiler, does, type, 2, type, 1, stmt->span);
    if (stmt->assign.op != KEST_TOK_SLASHEQ || dividing_can_leave(type)) {
        ir_narrow(compiler, type, stmt->span);
    }
}

// Whether a write can start from what a way's runs are in: a local's slots,
// or an element's bytes held apart as the array and the index.
static bool way_starts(Compiler *compiler, const RunWay *way) {
    uint16_t base = 0;
    uint16_t size = 0;
    return resolve_place(compiler, way->holder, &base, &size) ||
           (can_address(compiler, way->holder) &&
            in_an_element(compiler, way->holder));
}

// The ways a write goes through to its target, innermost first, written into
// `ways` when it is not NULL, and how many: nought when there is no such way
// out to a local or an element. More than one is a run inside one of a run,
// each at an index worked out while running, with a field or an index written
// down between them (`ss[i].xs[j]`): one of the outer run holds more than the
// inner run, so the two cannot be read as one run.
static uint32_t run_ways(Compiler *compiler, const KestExpr *target,
                         RunWay *ways) {
    uint32_t count = 0;
    RunWay way = {0};
    for (const KestExpr *at = target; run_way(compiler, at, &way);
         at = way.holder) {
        if (ways != NULL) {
            ways[count] = way;
        }
        count++;
        if (way_starts(compiler, &way)) {
            return count;
        }
    }
    return 0;
}

// A write through more than one way: each way past the innermost reaches a
// run that is copied out of the copy of the next way out, or of what holds the
// outermost, and written back into it once the target in it is written.
typedef struct {
    const RunWay *ways;
    uint32_t count;
    // The slot each way's index is kept in, and each way's copy of what it
    // reaches. Inside an element, the outermost's index is not kept in a slot:
    // it stays on the stack above the array and the element's index.
    uint16_t *index;
    uint16_t *copy;
    bool element;
    uint16_t base;
    uint16_t offset;
} Through;

// One of a way's run in the frame, read onto the stack, or written from the
// slots at `from`.
static void way_in_slots(Compiler *compiler, const RunWay *way, uint16_t index,
                         uint16_t at, const KestType *type, uint16_t wide,
                         bool reading, uint16_t from, KestSpan span) {
    const KestType *whole = whole_type(compiler);
    stack_push(compiler, 1);
    load_slots(compiler, index, 1, whole, span);
    if (reading) {
        stack_pop(compiler, 1);
        stack_push(compiler, wide);
        uint32_t where = run_place(compiler, at, value_slots(way->one),
                                   (uint16_t)way->count, wide, type, span);
        uint32_t read =
            ir_emit(compiler, KEST_IR_LOAD, type, 1, type, wide, span);
        ir_place_of(compiler, read, where);
        return;
    }
    stack_push(compiler, wide);
    load_slots(compiler, from, wide, type, span);
    stack_pop(compiler, (uint32_t)(wide + 1));
    uint32_t where = run_place(compiler, at, value_slots(way->one),
                               (uint16_t)way->count, wide, type, span);
    uint32_t put = ir_emit(compiler, KEST_IR_PUT, type, 2, NULL, 0, span);
    ir_place_of(compiler, put, where);
}

// Way `m`'s copy, taken out of what holds it or written back into it.
static void through_one(Compiler *compiler, const Through *through, uint32_t m,
                        bool out, KestSpan span) {
    const RunWay *way = &through->ways[m];
    const KestType *type = through->ways[m - 1].holder->type;
    uint16_t wide = value_slots(type);
    uint16_t copy = through->copy[m];
    bool outermost = m + 1 == through->count;
    if (!outermost || !through->element) {
        uint16_t at = outermost ? through->base : through->copy[m + 1];
        if (out) {
            way_in_slots(compiler, way, through->index[m],
                         (uint16_t)(at + way->slots), type, wide, true, 0,
                         span);
            stack_pop(compiler, wide);
            store_slots(compiler, copy, wide, type, span);
        } else {
            way_in_slots(compiler, way, through->index[m],
                         (uint16_t)(at + way->slots), type, wide, false, copy,
                         span);
        }
        return;
    }
    // The array, the element's index and the run's are the top three, and a
    // read leaves them there for the write.
    uint16_t stride = (uint16_t)way->one->byte_size;
    if (out) {
        stack_push(compiler, wide);
        uint32_t where =
            elem_place(compiler, ir_top(compiler, 2), ir_top(compiler, 1),
                       through->offset, type, span);
        in_the_run(compiler, where, stride, (uint16_t)way->count,
                   (uint16_t)way->bytes);
        uint32_t read =
            ir_emit(compiler, KEST_IR_LOAD, type, 0, type, wide, span);
        ir_place_of(compiler, read, where);
        stack_pop(compiler, wide);
        store_slots(compiler, copy, wide, type, span);
        return;
    }
    stack_push(compiler, wide);
    load_slots(compiler, copy, wide, type, span);
    stack_pop(compiler, (uint32_t)(wide + 3));
    uint32_t where =
        elem_place(compiler, ir_top(compiler, 3), ir_top(compiler, 2),
                   through->offset, type, span);
    in_the_run(compiler, where, stride, (uint16_t)way->count,
               (uint16_t)way->bytes);
    uint32_t put = ir_emit(compiler, KEST_IR_PUT, type, 4, NULL, 0, span);
    ir_place_of(compiler, put, where);
}

// One of the outermost way's run inside an element, read onto the stack from
// the array and the element's index, which are on top of it.
static void way_in_element(Compiler *compiler, const Through *through,
                           const KestType *type, KestSpan span) {
    const RunWay *way = &through->ways[through->count - 1];
    const KestType *in = array_reached(way->holder);
    stack_pop(compiler, 1);
    uint32_t where = elem_place(compiler, ir_top(compiler, 1),
                                ir_top(compiler, 0), 0, in->element, span);
    uint32_t at =
        ir_emit(compiler, KEST_IR_ADDR, in->element, 2, NULL, 1, span);
    ir_place_of(compiler, at, where);
    stack_push(compiler, 1);
    load_slots(compiler, through->index[through->count - 1], 1,
               whole_type(compiler), span);
    stack_pop(compiler, 1);
    offset_addr(compiler, (uint16_t)way->one->byte_size, (uint16_t)way->count,
                way->one, span);
    stack_pop(compiler, 1);
    stack_push(compiler, value_slots(type));
    load_at(compiler, (uint16_t)(through->offset + way->bytes), type, span);
}

static void copies_out(Compiler *compiler, const Through *through,
                       KestSpan span) {
    for (uint32_t m = through->count - 1; m > 0; m--) {
        through_one(compiler, through, m, true, span);
    }
}

// A write to one of a run that is inside one of another run, each at an index
// worked out while running, with a field or an index written down between
// them. The indexes are worked out in the order they were written, the
// copies are taken, the target is written in the innermost copy and the
// copies are written back, innermost first. A call reaches nothing in the
// frame, so in a local the copies can be taken before the value is worked out;
// inside an element they are taken again after it, because what works it out
// may have written the element. False when the target is not one of these.
static bool assign_through_runs(Compiler *compiler, const KestStmt *stmt) {
    const KestExpr *target = stmt->assign.target;
    uint32_t count = run_ways(compiler, target, NULL);
    if (count < 2) {
        return false;
    }
    RunWay *ways = KEST_ARENA_ARRAY(compiler->ir->arena, RunWay, count);
    uint16_t *index = KEST_ARENA_ARRAY(compiler->ir->arena, uint16_t, count);
    uint16_t *copy = KEST_ARENA_ARRAY(compiler->ir->arena, uint16_t, count);
    if (ways == NULL || index == NULL || copy == NULL) {
        compiler->out_of_memory = true;
        return true;
    }
    run_ways(compiler, target, ways);
    Through through = {ways, count, index, copy, false, 0, 0};
    const RunWay *outer = &ways[count - 1];
    uint16_t size = 0;
    through.element =
        !resolve_place(compiler, outer->holder, &through.base, &size);

    uint32_t slots_before = compiler->next_slot;
    const KestType *whole = whole_type(compiler);
    if (through.element) {
        compiler->place_apart = true;
        bool made = compile_address(compiler, outer->holder, &through.offset);
        compiler->place_apart = false;
        if (!made) {
            fault(compiler, target->span,
                  "this assigns to something that is not a place");
            return true;
        }
        compile_run_index(compiler, outer, stmt->span);
    }
    for (uint32_t m = through.element ? count - 1 : count; m-- > 0;) {
        compile_run_index(compiler, &ways[m], stmt->span);
        index[m] = reserve_slot(compiler, 1);
        hold_slots(compiler, stmt->span);
        stack_pop(compiler, 1);
        store_slots(compiler, index[m], 1, whole, stmt->span);
    }
    for (uint32_t m = 1; m < count; m++) {
        copy[m] = reserve_slot(compiler, value_slots(ways[m - 1].holder->type));
    }
    hold_slots(compiler, stmt->span);

    const KestType *type = target->type;
    uint16_t wide = value_slots(type);
    uint16_t at = (uint16_t)(copy[1] + ways[0].slots);
    bool operating = stmt->assign.op != KEST_TOK_EQ;
    if (operating) {
        copies_out(compiler, &through, stmt->span);
        uint16_t read = kest_is_vector(type) ? wide : 1;
        way_in_slots(compiler, &ways[0], index[0], at, type, read, true, 0,
                     stmt->span);
    }
    assigned_value(compiler, stmt, 0, false);
    uint16_t value = reserve_slot(compiler, wide);
    hold_slots(compiler, stmt->span);
    stack_pop(compiler, wide);
    store_slots(compiler, value, wide, type, stmt->span);
    if (!operating || through.element) {
        copies_out(compiler, &through, stmt->span);
    }
    way_in_slots(compiler, &ways[0], index[0], at, type, wide, false, value,
                 stmt->span);
    for (uint32_t m = 1; m < count; m++) {
        through_one(compiler, &through, m, false, stmt->span);
    }
    compiler->next_slot = slots_before;
    return true;
}

// One of a run in a local or in an array's element, or of a run inside one of
// another, at indexes that may change what holds them. The indexes are worked
// out in the order they were written, and what they index is read after the
// last of them, the way a write reaches it. False when it is in neither.
static bool read_through_runs(Compiler *compiler, const KestExpr *expr) {
    uint32_t count = run_ways(compiler, expr, NULL);
    if (count == 0) {
        return false;
    }
    RunWay *ways = KEST_ARENA_ARRAY(compiler->ir->arena, RunWay, count);
    uint16_t *index = KEST_ARENA_ARRAY(compiler->ir->arena, uint16_t, count);
    uint16_t *copy = KEST_ARENA_ARRAY(compiler->ir->arena, uint16_t, count);
    if (ways == NULL || index == NULL || copy == NULL) {
        compiler->out_of_memory = true;
        return true;
    }
    run_ways(compiler, expr, ways);
    Through through = {ways, count, index, copy, false, 0, 0};
    const RunWay *outer = &ways[count - 1];
    uint16_t size = 0;
    through.element =
        !resolve_place(compiler, outer->holder, &through.base, &size);

    uint32_t slots_before = compiler->next_slot;
    if (through.element) {
        compiler->place_apart = true;
        bool made = compile_address(compiler, outer->holder, &through.offset);
        compiler->place_apart = false;
        if (!made) {
            fault(compiler, expr->span,
                  "this reads one of a run that is not in a place");
            return true;
        }
    }
    for (uint32_t m = count; m-- > 0;) {
        compile_run_index(compiler, &ways[m], expr->span);
        index[m] = reserve_slot(compiler, 1);
        hold_slots(compiler, expr->span);
        stack_pop(compiler, 1);
        store_slots(compiler, index[m], 1, whole_type(compiler), expr->span);
    }
    for (uint32_t m = 1; m < count; m++) {
        copy[m] = reserve_slot(compiler, value_slots(ways[m - 1].holder->type));
    }
    hold_slots(compiler, expr->span);

    const KestType *type = expr->index.object->type->element;
    uint32_t left = count;
    if (through.element) {
        left--;
        const KestType *held = left == 0 ? type : ways[left - 1].holder->type;
        way_in_element(compiler, &through, held, expr->span);
        if (left > 0) {
            stack_pop(compiler, value_slots(held));
            store_slots(compiler, copy[left], value_slots(held), held,
                        expr->span);
        }
    }
    while (left > 1) {
        through_one(compiler, &through, --left, true, expr->span);
    }
    if (left == 1) {
        uint16_t at = count == 1 ? through.base : copy[1];
        way_in_slots(compiler, &ways[0], index[0],
                     (uint16_t)(at + ways[0].slots), type, value_slots(type),
                     true, 0, expr->span);
    }
    compiler->next_slot = slots_before;
    return true;
}

static void compile_stmt_kind(Compiler *compiler, const KestStmt *stmt);

static void compile_stmt(Compiler *compiler, const KestStmt *stmt) {
    if (compiler->out_of_memory) {
        return;
    }
    uint32_t before = compiler->stack_depth;
    compile_stmt_kind(compiler, stmt);
    hold_empty(compiler, stmt, before);
}

// Where the struct a walk over fields walks is in the frame: a name, or a field
// of one, which is the name's slot and the offsets on the way down. False for
// a name the frame does not hold as itself.
static bool walked_place(Compiler *compiler, const KestExpr *expr,
                         uint16_t *slot) {
    if (expr->kind == KEST_EXPR_NAME) {
        Local *local = find_local(compiler, expr->span);
        if (local == NULL || local->folded != NULL || local->is_address) {
            return false;
        }
        *slot = local->slot;
        return true;
    }
    if (expr->kind != KEST_EXPR_FIELD ||
        !walked_place(compiler, expr->field.object, slot)) {
        return false;
    }
    const KestMember *member = kest_member_called(
        compiler->program, expr->field.object->type,
        span_text(compiler, expr->field.name), expr->field.name.length);
    if (member == NULL) {
        return false;
    }
    *slot = (uint16_t)(*slot + member->offset);
    return true;
}

// `for name, value in fields(x)`, written out once a field: in each copy the
// value is that field of `x` where it stands, so writing it writes `x`, and
// the name is the field's name as text. `continue` goes on to the next field
// and `break` leaves the walk.
static void compile_fields_walk(Compiler *compiler, const KestStmt *stmt) {
    const KestEach *each = stmt->each;
    const KestType *held = each->sequence->type;
    uint16_t base = 0;
    if (held == NULL || held->tag != KEST_T_STRUCT ||
        each->body.count != held->member_count ||
        !walked_place(compiler, each->sequence->call.args[0], &base)) {
        fault(compiler, stmt->span,
              "this walks the fields of something the frame does not hold");
        return;
    }
    Loop *loop = open_loop(compiler, stmt->span);
    if (loop == NULL) {
        return;
    }
    for (uint32_t m = 0; m < held->member_count; m++) {
        const KestMember *member = &held->members[m];
        uint16_t names = compiler->local_count;
        uint32_t slots = compiler->next_slot;
        uint32_t depth = compiler->depth++;
        if (each->index.length > 0) {
            const KestType *text = kest_find_type(compiler->program, "text", 4);
            uint16_t width = value_slots(text);
            emit_text_constant(compiler, member->name, strlen(member->name),
                               text, stmt->span);
            uint16_t at = reserve_slot(compiler, width);
            stack_pop(compiler, width);
            store_slots(compiler, at, width, text, stmt->span);
            bind_local(compiler, each->index, at, text);
        }
        bind_local(compiler, each->name, (uint16_t)(base + member->offset),
                   member->type);
        loop->continue_count = 0;
        compile_block(compiler, &each->body.items[m]->block);
        land_continues(compiler, loop);
        compiler->depth = depth;
        compiler->local_count = names;
        compiler->next_slot = slots;
    }
    for (uint32_t i = 0; i < loop->break_count; i++) {
        ir_lands(compiler, loop->breaks[i]);
    }
    compiler->loop_count--;
}

static void compile_let(Compiler *compiler, const KestStmt *stmt) {
    const KestType *type =
        stmt->let.value == NULL ? NULL : stmt->let.value->type;
    uint16_t size = value_slots(type);
    // `let _` names nothing, so its value is worked out and dropped the
    // way a call written on its own is.
    if (stmt->let.name.length == 1 &&
        span_text(compiler, stmt->let.name)[0] == '_') {
        compile_expr(compiler, stmt->let.value);
        if (size > 0) {
            stack_pop(compiler, size);
            ir_emit(compiler, KEST_IR_DROP, type, 1, NULL, 0, stmt->span);
        }
        return;
    }
    // A value worked out where it is written whose name nothing assigns
    // to is a value the chunk holds. A run of four numbers in a body was
    // four pushes and a store on every call, and the same run written as
    // a `const` was read where it stood: the reference says a run of
    // numbers indexed by one is a value a frame does not pay for, and
    // where it was written decided whether that was true. Sixteen for the
    // reason every other fold stops there, which is that a value wider
    // than that is a table rather than a value.
    if (!stmt->let.name_written && stmt->let.value != NULL &&
        compiler->body != NULL && size > 0 && size <= 16) {
        KestValue held[16];
        const char *why = NULL;
        if (kest_fold_const(compiler->program, stmt->let.value, held, size,
                            &why, NULL) == size) {
            KestValue *kept =
                KEST_ARENA_ARRAY(compiler->ir->arena, KestValue, size);
            if (kept == NULL) {
                compiler->out_of_memory = true;
                return;
            }
            memcpy(kept, held, sizeof(KestValue) * size);
            counted_fold(compiler, size);
            hold_local(compiler, stmt->let.name, type, kept, size);
            return;
        }
    }
    compile_expr(compiler, stmt->let.value);
    uint16_t slot = declare_local(compiler, stmt->let.name, type);
    stack_pop(compiler, size);
    store_slots(compiler, slot, size == 0 ? 1 : size, type, stmt->span);
}

static void compile_assign(Compiler *compiler, const KestStmt *stmt) {
    const KestExpr *target = stmt->assign.target;
    uint16_t size = value_slots(target->type);

    uint16_t slot = 0;
    uint16_t place_size = 0;
    bool in_slots = resolve_place(compiler, target, &slot, &place_size);

    // One of a run, or of a run of runs, at an index worked out while
    // running, or a field of one. In a local, the index goes on the
    // stack under the value. Inside an element, it is held apart too,
    // above the element's.
    RunWay way = {0};
    bool stepped = !in_slots && run_way(compiler, target, &way);
    uint16_t base = 0;
    uint16_t holder_size = 0;
    bool in_a_run =
        stepped && resolve_place(compiler, way.holder, &base, &holder_size);
    bool in_an_elements_run = stepped && !in_a_run &&
                              can_address(compiler, way.holder) &&
                              in_an_element(compiler, way.holder);
    if (stepped && !in_a_run && !in_an_elements_run &&
        assign_through_runs(compiler, stmt)) {
        return;
    }
    uint16_t stride = 0;
    uint16_t count = 0;
    if (in_a_run || in_an_elements_run) {
        stride = in_a_run ? value_slots(way.one) : (uint16_t)way.one->byte_size;
        count = (uint16_t)way.count;
    }
    uint32_t slots_before = compiler->next_slot;
    uint16_t kept = 0;
    if (in_a_run) {
        compile_run_index(compiler, &way, stmt->span);
        if (stmt->assign.op != KEST_TOK_EQ) {
            // Read and then written, and each takes the index, so it is
            // kept where both can have it.
            const KestType *whole = whole_type(compiler);
            kept = reserve_slot(compiler, 1);
            hold_slots(compiler, stmt->span);
            stack_pop(compiler, 1);
            store_slots(compiler, kept, 1, whole, stmt->span);
            stack_push(compiler, 1);
            load_slots(compiler, kept, 1, whole, stmt->span);
        }
    }

    uint16_t offset = 0;
    uint16_t held = in_an_elements_run ? 3 : 2;
    if (!in_slots && !in_a_run) {
        // Held apart: the array and the index rather than an address
        // worked out from them, because what is between here and the
        // store may move the block.
        compiler->place_apart = true;
        bool made = compile_address(
            compiler, in_an_elements_run ? way.holder : target, &offset);
        compiler->place_apart = false;
        if (made && in_an_elements_run) {
            compile_run_index(compiler, &way, stmt->span);
        }
        if (!made) {
            fault(compiler, target->span,
                  "this assigns to something that is not a place");
            return;
        }
    }
    // A vector is read whole and worked out a component at a time, which
    // is what its operators are anywhere.
    bool stepping_vector =
        stmt->assign.op != KEST_TOK_EQ && kest_is_vector(target->type);
    uint16_t read = stepping_vector ? size : 1;
    // In slots, it is read where it is.
    bool read_in_place = stepping_vector && in_slots;
    if (stmt->assign.op != KEST_TOK_EQ && !read_in_place) {
        // The operator applies to what is there, so the target is read
        // before it is written. Through an address that means keeping a
        // second copy of it, because storing consumes one.
        if (in_slots) {
            stack_push(compiler, read);
            load_slots(compiler, slot, read, target->type, stmt->span);
        } else if (in_a_run) {
            stack_push(compiler, 1);
            load_slots(compiler, kept, 1, whole_type(compiler), stmt->span);
            stack_pop(compiler, 1);
            stack_push(compiler, read);
            uint32_t where =
                run_place(compiler, (uint16_t)(base + way.slots), stride, count,
                          size, target->type, stmt->span);
            uint32_t at = ir_emit(compiler, KEST_IR_LOAD, target->type, 1,
                                  target->type, read, stmt->span);
            ir_place_of(compiler, at, where);
        } else {
            // The place stays where it is and the read is made from it,
            // because the write below wants it again.
            stack_push(compiler, read);
            uint32_t where = elem_place(compiler, ir_top(compiler, held - 1),
                                        ir_top(compiler, held - 2), offset,
                                        target->type, stmt->span);
            if (in_an_elements_run) {
                in_the_run(compiler, where, stride, count, (uint16_t)way.bytes);
            }
            uint32_t at = ir_emit(compiler, KEST_IR_LOAD, target->type, 0,
                                  target->type, read, stmt->span);
            ir_place_of(compiler, at, where);
        }
    }

    assigned_value(compiler, stmt, slot, read_in_place);

    if (in_slots) {
        stack_pop(compiler, size);
        store_slots(compiler, slot, size, target->type, stmt->span);
    } else if (in_a_run) {
        stack_pop(compiler, (uint32_t)(size + 1));
        uint32_t where =
            run_place(compiler, (uint16_t)(base + way.slots), stride, count,
                      size, target->type, stmt->span);
        uint32_t at = ir_emit(compiler, KEST_IR_PUT, target->type, 2, NULL, 0,
                              stmt->span);
        ir_place_of(compiler, at, where);
        compiler->next_slot = slots_before;
    } else {
        stack_pop(compiler, (uint32_t)(size + held));
        uint32_t where = elem_place(compiler, ir_top(compiler, held),
                                    ir_top(compiler, held - 1), offset,
                                    target->type, stmt->span);
        if (in_an_elements_run) {
            in_the_run(compiler, where, stride, count, (uint16_t)way.bytes);
        }
        uint32_t at = ir_emit(compiler, KEST_IR_PUT, target->type,
                              (uint16_t)(held + 1), NULL, 0, stmt->span);
        ir_place_of(compiler, at, where);
    }
}

static void compile_while(Compiler *compiler, const KestStmt *stmt) {
    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    bool opening = stmt->loop.binding.length > 0;
    if (opening) {
        compiler->depth++;
    }
    Loop *loop = open_loop(compiler, stmt->span);
    if (loop == NULL) {
        return;
    }
    // `while true` asks nothing: a loop written to be left by a `return`
    // or a `break` is one whose condition is not a way out, and asking it
    // anyway wrote a way out to the end of the body -- a `return` of
    // nothing in a function that gives something, which no run reaches
    // and the verifier, walking every path, cannot tell from one that
    // does.
    Exits exit = {NULL, 0, 0};
    if (opening || stmt->loop.condition == NULL ||
        stmt->loop.condition->kind != KEST_EXPR_BOOL ||
        !stmt->loop.condition->boolean) {
        exit = compile_condition(compiler, stmt->loop.condition, opening);
    }

    // `while let` leaves what the optional held below the tag the jump
    // consumed. The turn that ran binds it; the turn that stopped drops
    // it, which is why the way out is not where a `break` lands.
    uint16_t held = 0;
    KestIrRef bound = KEST_IR_NONE;
    if (opening) {
        const KestType *optional = stmt->loop.condition->type;
        held = (uint16_t)(value_slots(optional) - 1);
        uint16_t slot =
            declare_local(compiler, stmt->loop.binding,
                          optional == NULL ? NULL : optional->element);
        bound = ir_top(compiler, 0);
        stack_pop(compiler, held);
        store_slots(compiler, slot, held,
                    optional == NULL ? NULL : optional->element, stmt->span);
    }

    compile_block(compiler, &stmt->loop.body);

    if (held == 0) {
        close_loop(compiler, loop, &exit, stmt->span);
    } else {
        land_continues(compiler, loop);
        ir_go_back(compiler, loop->start, stmt->span);
        land_exits(compiler, &exit);
        ir_leaves(compiler, bound);
        ir_emit(compiler, KEST_IR_DROP, NULL, 1, NULL, 0, stmt->span);
        for (uint32_t i = 0; i < loop->break_count; i++) {
            ir_lands(compiler, loop->breaks[i]);
        }
        compiler->loop_count--;
    }

    if (opening) {
        compiler->depth--;
        compiler->local_count = names;
        compiler->next_slot = slots;
    }
}

static void compile_for(Compiler *compiler, const KestStmt *stmt) {
    if (stmt->each->fields) {
        compile_fields_walk(compiler, stmt);
        return;
    }
    // `for x in a` is a walk written here rather than in the parser, so
    // the counter and the thing being walked sit in slots nobody can name
    // or assign to.
    // `for i in from..to` counts. The end is worked out once and kept in
    // a slot nobody can name, so a call in it happens once rather than
    // every turn.
    if (stmt->each->until != NULL) {
        compile_counting(compiler, stmt);
        return;
    }

    const KestType *sequence = stmt->each->sequence->type;
    bool over_store = sequence != NULL && sequence->tag == KEST_T_STORE;
    bool over_bits = sequence != NULL && sequence->tag == KEST_T_FLAGS;
    bool over_run = sequence != NULL && sequence->tag == KEST_T_FIXED;
    bool over_text = sequence != NULL && sequence->tag == KEST_T_TEXT;
    if (sequence == NULL || (sequence->tag != KEST_T_ARRAY && !over_store &&
                             !over_bits && !over_run && !over_text)) {
        fault(compiler, stmt->span,
              "this walks something there is no walk for");
        return;
    }

    // That many of something is a value, so the walk is over a copy of
    // it. Walking it where it stands would let a write to it in the body
    // change what the walk reads, and the name is what the element was
    // when the turn began.
    if (over_run) {
        uint16_t stride = value_slots(sequence->element);
        uint16_t names = compiler->local_count;
        uint32_t slots = compiler->next_slot;
        compiler->depth++;

        uint16_t run_slot = reserve_slot(compiler, sequence->slots);
        compile_expr(compiler, stmt->each->sequence);
        stack_pop(compiler, sequence->slots);
        store_slots(compiler, run_slot, sequence->slots, NULL, stmt->span);

        uint16_t index_slot = reserve_slot(compiler, 1);
        KestValue zero = {0};
        emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                      stmt->span);
        stack_pop(compiler, 1);
        store_slots(compiler, index_slot, 1, whole_type(compiler), stmt->span);

        // How many there are is written in the program, and it goes in a
        // slot beside the count anyway: a turn is then the one
        // instruction that counts and tests, the same as every other walk.
        uint16_t limit_slot = reserve_slot(compiler, 1);
        KestValue how_many = {0};
        how_many.integer = sequence->count;
        emit_constant(compiler, how_many, KEST_CONST_INT, whole_type(compiler),
                      stmt->span);
        stack_pop(compiler, 1);
        store_slots(compiler, limit_slot, 1, whole_type(compiler), stmt->span);

        Walk walk = {index_slot, limit_slot, whole_type(compiler),
                     false,      false,      0};
        uint32_t exit = open_walk(compiler, walk, stmt->span);

        Loop *loop = open_loop(compiler, stmt->span);
        if (loop == NULL) {
            return;
        }

        if (stmt->each->index.length > 0) {
            if (stmt->each->index_written) {
                uint16_t named =
                    declare_local(compiler, stmt->each->index, NULL);
                stack_push(compiler, 1);
                load_slots(compiler, index_slot, 1, whole_type(compiler),
                           stmt->span);
                stack_pop(compiler, 1);
                store_slots(compiler, named, 1, whole_type(compiler),
                            stmt->span);
            } else {
                bind_local(compiler, stmt->each->index, index_slot,
                           whole_type(compiler));
            }
        }

        stack_push(compiler, 1);
        load_slots(compiler, index_slot, 1, whole_type(compiler), stmt->span);
        stack_pop(compiler, 1);
        stack_push(compiler, stride);
        uint32_t where =
            run_place(compiler, run_slot, stride, (uint16_t)sequence->count,
                      stride, sequence->element, stmt->span);
        uint32_t one = ir_emit(compiler, KEST_IR_LOAD, sequence->element, 1,
                               sequence->element, stride, stmt->span);
        ir_place_of(compiler, one, where);

        uint16_t held =
            declare_local(compiler, stmt->each->name, sequence->element);
        stack_pop(compiler, stride);
        store_slots(compiler, held, stride, sequence->element, stmt->span);

        compile_block(compiler, &stmt->each->body);
        close_walk(compiler, loop, exit, walk, stmt->span);

        compiler->depth--;
        compiler->local_count = names;
        compiler->next_slot = slots;
        return;
    }
    uint16_t stride = over_store || over_bits || over_text
                          ? 1
                          : value_slots(sequence->element);

    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    compiler->depth++;

    // How wide the thing being walked is: a piece of text is two slots
    // and everything else a walk goes over is one.
    uint16_t walked = value_slots(sequence);
    uint16_t walked_slot = reserve_slot(compiler, walked);
    uint16_t index_slot = reserve_slot(compiler, 1);

    compile_expr(compiler, stmt->each->sequence);
    stack_pop(compiler, walked);
    store_slots(compiler, walked_slot, walked, sequence, stmt->span);

    KestValue zero = {0};
    emit_constant(compiler, zero, KEST_CONST_INT, whole_type(compiler),
                  stmt->span);
    stack_pop(compiler, 1);
    store_slots(compiler, index_slot, 1, whole_type(compiler), stmt->span);

    // What there is to walk, once. For an array that is how long it is:
    // a walk is over what it held when it began, so the body cannot
    // lengthen what it is walking by pushing to it. For a set of bits it
    // is how many names the set declares, which is known here. Either way
    // the limit is a slot beside the count, which is what makes a turn one
    // instruction.
    bool counted = !over_store;
    uint16_t limit_slot = 0;
    if (counted) {
        limit_slot = reserve_slot(compiler, 1);
        if (over_bits) {
            KestValue names_count = {0};
            names_count.integer = (int64_t)sequence->case_count;
            emit_constant(compiler, names_count, KEST_CONST_INT,
                          whole_type(compiler), stmt->span);
        } else {
            stack_push(compiler, walked);
            load_slots(compiler, walked_slot, walked, sequence, stmt->span);
            stack_pop(compiler, walked);
            stack_push(compiler, 1);
            ir_emit(compiler, over_text ? KEST_IR_TEXT_LEN : KEST_IR_LEN,
                    sequence, 1, whole_type(compiler), 1, stmt->span);
        }
        stack_pop(compiler, 1);
        store_slots(compiler, limit_slot, 1, whole_type(compiler), stmt->span);
    }

    Walk walk = {index_slot, limit_slot, whole_type(compiler),
                 false,      !counted,   walked_slot};
    uint32_t before = open_walk(compiler, walk, stmt->span);

    Loop *loop = open_loop(compiler, stmt->span);
    if (loop == NULL) {
        return;
    }

    uint32_t exit = before;

    // The loop's own counter stays where nobody can reach it, and the
    // name the author asked for is a copy of it, so assigning to that
    // name cannot make the walk go wrong -- unless nothing assigns to it,
    // when the name is the counter.
    if (stmt->each->index.length > 0) {
        if (stmt->each->index_written) {
            uint16_t named = declare_local(compiler, stmt->each->index, NULL);
            stack_push(compiler, 1);
            load_slots(compiler, index_slot, 1, whole_type(compiler),
                       stmt->span);
            stack_pop(compiler, 1);
            store_slots(compiler, named, 1, whole_type(compiler), stmt->span);
        } else {
            bind_local(compiler, stmt->each->index, index_slot,
                       whole_type(compiler));
        }
    }

    uint32_t absent = 0;
    if (over_bits) {
        // The flag this turn is about, which is the bit at the counter.
        KestValue one = {0};
        one.integer = 1;
        emit_constant(compiler, one, KEST_CONST_INT, whole_type(compiler),
                      stmt->span);
        stack_push(compiler, 1);
        load_slots(compiler, index_slot, 1, whole_type(compiler), stmt->span);
        stack_pop(compiler, 1);
        ir_emit(compiler, KEST_IR_SHL, whole_type(compiler), 2,
                whole_type(compiler), 1, stmt->span);

        // It goes into the name first, so a bit that is not there leaves
        // nothing on the stack to clean up on the way past.
        uint16_t held = declare_local(compiler, stmt->each->name, sequence);
        stack_pop(compiler, 1);
        store_slots(compiler, held, 1, sequence, stmt->span);

        stack_push(compiler, 1);
        load_slots(compiler, held, 1, sequence, stmt->span);
        stack_push(compiler, 1);
        load_slots(compiler, walked_slot, 1, sequence, stmt->span);
        stack_pop(compiler, 1);
        ir_emit(compiler, KEST_IR_AND, sequence, 2, sequence, 1, stmt->span);
        stack_pop(compiler, 1);
        absent = ir_ask(compiler, false, stmt->span);

        compile_block(compiler, &stmt->each->body);

        // A bit that is not set skips the body and lands on the step,
        // which is where `continue` lands too.
        ir_lands(compiler, absent);
        close_walk(compiler, loop, exit, walk, stmt->span);

        compiler->depth--;
        compiler->local_count = names;
        compiler->next_slot = slots;
        return;
    }

    // A body that only ever reads fields of the element does not need the
    // element: where it is, is enough, and the fields it does not read are
    // never touched.
    //
    // And it must not be able to write what it is walking. A copy is what
    // the element was when the turn began; an address is what it is now,
    // and the two differ the moment the body writes the array. Nothing
    // here can tell whether a call would write it, so the rule is that
    // the body does not name the thing being walked at all.
    const KestExpr *root = stmt->each->sequence;
    while (root != NULL &&
           (root->kind == KEST_EXPR_FIELD || root->kind == KEST_EXPR_INDEX)) {
        root = root->kind == KEST_EXPR_FIELD ? root->field.object
                                             : root->index.object;
    }
    bool untouched = root != NULL && root->kind == KEST_EXPR_NAME &&
                     reads_only_fields(compiler, &stmt->each->body,
                                       span_text(compiler, root->span),
                                       root->span.length, false) &&
                     writes_no_arrays(compiler, &stmt->each->body);
    bool by_address = !over_store && untouched && sequence->element != NULL &&
                      sequence->element->tag == KEST_T_STRUCT &&
                      reads_only_fields(compiler, &stmt->each->body,
                                        span_text(compiler, stmt->each->name),
                                        stmt->each->name.length, true);

    // The byte the walk is on. It reads the two slots itself rather than
    // taking them off the stack, because the walk measured the text when
    // it began and nothing it does can move a byte.
    if (over_text) {
        stack_push(compiler, 1);
        uint32_t byte = ir_emit(compiler, KEST_IR_TEXT_IN, sequence, 0,
                                whole_type(compiler), 1, stmt->span);
        ir_carries(compiler, byte, walked_slot, index_slot, 0);
    } else {
        stack_push(compiler, 1);
        load_slots(compiler, walked_slot, 1, sequence, stmt->span);
        stack_push(compiler, 1);
        load_slots(compiler, index_slot, 1, whole_type(compiler), stmt->span);
        stack_pop(compiler, 2);
        stack_push(compiler, by_address ? 1 : stride);
    }
    if (over_text) {
        // Read already.
    } else if (over_store) {
        ir_emit(compiler, KEST_IR_STORE_REF, sequence, 2, NULL, 1, stmt->span);
    } else if (by_address) {
        uint32_t where =
            elem_place(compiler, ir_top(compiler, 1), ir_top(compiler, 0), 0,
                       sequence->element, stmt->span);
        uint32_t at = ir_emit(compiler, KEST_IR_ADDR, sequence->element, 2,
                              NULL, 1, stmt->span);
        ir_place_of(compiler, at, where);
    } else {
        uint32_t where =
            elem_place(compiler, ir_top(compiler, 1), ir_top(compiler, 0), 0,
                       sequence->element, stmt->span);
        uint32_t at = ir_emit(compiler, KEST_IR_LOAD, sequence->element, 2,
                              sequence->element, stride, stmt->span);
        ir_place_of(compiler, at, where);
    }

    const KestType *bound = over_store || over_text ? NULL : sequence->element;
    uint32_t declared = compiler->local_count;
    uint16_t element_slot =
        declare_local(compiler, stmt->each->name, by_address ? NULL : bound);
    // Where the memory ran out, or the body has as many names as it may,
    // there is no such local: the one on top is another's, or there is none.
    if (by_address && compiler->local_count > declared &&
        !compiler->out_of_memory) {
        Local *held = &compiler->locals[compiler->local_count - 1];
        held->is_address = true;
        // The name was written down as the local was declared, which is
        // before this was known. A slot that holds where the element is
        // says so to whatever asks the body about itself -- and what asks
        // is a host reading a stopped machine, which would otherwise be
        // handed an address as though it were a `Body`.
        compiler->body->names[held->name_at].by_address = true;
    }
    stack_pop(compiler, by_address ? 1 : stride);
    store_slots(compiler, element_slot, by_address ? 1 : stride,
                by_address ? NULL : bound, stmt->span);

    compile_block(compiler, &stmt->each->body);
    // The element the walk reads each turn is inside the array it is
    // walking, which is held where nothing can name it, if nothing in
    // the walk made it shorter.
    if (!over_store && !over_text && sequence->tag == KEST_T_ARRAY) {
        prove_walk(compiler, loop->start, walked_slot, index_slot, -1);
    }

    close_walk(compiler, loop, exit, walk, stmt->span);

    compiler->depth--;
    compiler->local_count = names;
    compiler->next_slot = slots;
}

static void compile_wait(Compiler *compiler, const KestStmt *stmt) {
    // Where it is waiting written into what it resumes from, that given
    // back, and the next call's way in landed after it. Nothing else is
    // in reach here -- the checker saw to that -- so nothing else has to
    // be kept.
    if (compiler->resuming == NULL || stmt->wait.ordinal == 0 ||
        stmt->wait.ordinal > MOST_WAITS) {
        fault(compiler, stmt->span,
              "this waits in a body that does not "
              "resume");
        return;
    }
    KestValue tag = {0};
    tag.integer = (int64_t)stmt->wait.tag;
    emit_constant(compiler, tag, KEST_CONST_INT, whole_type(compiler),
                  stmt->span);
    stack_pop(compiler, 1);
    store_slots(compiler, compiler->resume_tag_slot, 1, whole_type(compiler),
                stmt->span);
    // A wait gives the caller what it resumes from as surely as a
    // `return` does, so what is promised about that is asked here too,
    // of the value where it already is.
    if (compiler->ensured != NULL) {
        uint16_t names = compiler->local_count;
        bind_named(compiler, "result", compiler->resume_slot,
                   compiler->resume_size, compiler->resume_type, stmt->span);
        hold_contracts(compiler, compiler->ensured, true);
        compiler->local_count = names;
    }
    stack_push(compiler, compiler->resume_size);
    load_slots(compiler, compiler->resume_slot, compiler->resume_size,
               compiler->resume_type, stmt->span);
    stack_pop(compiler, compiler->resume_size);
    uint32_t at = ir_emit(compiler, KEST_IR_GIVE, compiler->resume_type, 1,
                          NULL, 0, stmt->span);
    ir_carries(compiler, at, compiler->resume_size, 0, 0);
    ir_lands(compiler, compiler->resume_jumps[stmt->wait.ordinal]);
}

static void compile_scratch(Compiler *compiler, const KestStmt *stmt) {
    if (compiler->region_count == MAX_REGIONS) {
        refuse_limit(compiler, stmt->span,
                     "working-memory blocks nest more than %d deep",
                     MAX_REGIONS);
        return;
    }
    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    uint16_t which = reserve_slot(compiler, 1);
    uint32_t opened =
        ir_emit(compiler, KEST_IR_REGION_OPEN, NULL, 0, NULL, 0, stmt->span);
    // Which slot holds it, and where the names declared inside it start:
    // a value written into a name below that is a value kept past the
    // block, and the walk over the body reads both.
    ir_carries(compiler, opened, which, (uint16_t)compiler->next_slot, 0);
    compiler->regions[compiler->region_count++] = which;
    compile_block(compiler, &stmt->block);
    close_regions(compiler, (uint16_t)(compiler->region_count - 1), false,
                  stmt->span);
    compiler->region_count--;
    compiler->local_count = names;
    compiler->next_slot = slots;
}

static void compile_stmt_kind(Compiler *compiler, const KestStmt *stmt) {
    switch (stmt->kind) {
    case KEST_STMT_LET:
        compile_let(compiler, stmt);
        break;

    case KEST_STMT_ASSIGN:
        compile_assign(compiler, stmt);
        break;

    case KEST_STMT_EXPR:
        compile_expr(compiler, stmt->value);
        // A call that returns nothing left nothing behind to discard.
        {
            uint16_t size =
                stmt->value == NULL ? 0 : value_slots(stmt->value->type);
            if (size > 0) {
                stack_pop(compiler, size);
                ir_emit(compiler, KEST_IR_DROP,
                        stmt->value == NULL ? NULL : stmt->value->type, 1, NULL,
                        0, stmt->span);
            }
        }
        break;

    case KEST_STMT_WHILE:
        compile_while(compiler, stmt);
        break;

    case KEST_STMT_FOR:
        compile_for(compiler, stmt);
        break;

    case KEST_STMT_RETURN:
        if (stmt->result != NULL) {
            compile_expr(compiler, stmt->result);
        }
        give_back(compiler, stmt->result == NULL ? NULL : stmt->result->type,
                  stmt->span);
        break;

    case KEST_STMT_WAIT:
        compile_wait(compiler, stmt);
        break;

    case KEST_STMT_CONTINUE: {
        if (compiler->loop_count == 0) {
            break;
        }
        Loop *loop = &compiler->loops[compiler->loop_count - 1];
        run_deferred(compiler, loop->deferred, stmt->span);
        close_regions(compiler, loop->regions, true, stmt->span);
        if (loop->continue_count == MAX_BREAKS) {
            refuse_limit(compiler, stmt->span,
                         "a loop holds at most %d continues", MAX_BREAKS);
            break;
        }
        loop->continues[loop->continue_count++] = ir_go(compiler, stmt->span);
        break;
    }

    case KEST_STMT_BREAK: {
        if (compiler->loop_count == 0) {
            break;
        }
        Loop *loop = &compiler->loops[compiler->loop_count - 1];
        run_deferred(compiler, loop->deferred, stmt->span);
        close_regions(compiler, loop->regions, true, stmt->span);
        if (loop->break_count == MAX_BREAKS) {
            refuse_limit(compiler, stmt->span, "a loop holds at most %d breaks",
                         MAX_BREAKS);
            break;
        }
        loop->breaks[loop->break_count++] = ir_go(compiler, stmt->span);
        break;
    }

    case KEST_STMT_SCRATCH:
        compile_scratch(compiler, stmt);
        break;

    case KEST_STMT_BLOCK:
        compile_block(compiler, &stmt->block);
        break;

    case KEST_STMT_DEFER:
        if (compiler->defer_count == MAX_DEFERS) {
            refuse_limit(compiler, stmt->span,
                         "a function defers at most %d things", MAX_DEFERS);
            break;
        }
        compiler->deferred[compiler->defer_count++] = stmt->value;
        break;
    }
}

// What was deferred since `from`, in reverse: the last thing deferred is the
// first thing undone, which is what everyone means by it.
// Whether a statement leaves the block rather than falling off the end of it.
static bool leaves_early(const KestStmt *stmt) {
    return stmt->kind == KEST_STMT_RETURN || stmt->kind == KEST_STMT_BREAK ||
           stmt->kind == KEST_STMT_CONTINUE;
}

// Closing the working-memory blocks this leaves, innermost first. What is put
// back is the heap; what is not put back is anything the body worked out into
// a slot, which is why the answer is worked out before this runs.
static void close_regions(Compiler *compiler, uint16_t from, bool leaving,
                          KestSpan span) {
    for (uint16_t i = compiler->region_count; i > from; i--) {
        uint32_t at =
            ir_emit(compiler, KEST_IR_REGION_CLOSE, NULL, 0, NULL, 0, span);
        // Whether this is the block ending or a way out of it. The one that
        // ends it is where the walk over the body stops counting; the ones a
        // `return`, a `break` or a `continue` write are the machine putting
        // the heap back on the way past, and the block is still open as far as
        // what may be kept goes.
        ir_carries(compiler, at, compiler->regions[i - 1], 0, leaving ? 1 : 0);
    }
}

static void run_deferred(Compiler *compiler, uint16_t from, KestSpan span) {
    for (uint16_t i = compiler->defer_count; i > from; i--) {
        const KestExpr *call = compiler->deferred[i - 1];
        compile_expr(compiler, call);
        uint16_t left = value_slots(call->type);
        if (left > 0) {
            stack_pop(compiler, left);
            ir_emit(compiler, KEST_IR_DROP, call->type, 1, NULL, 0, span);
        }
    }
}

static void compile_block(Compiler *compiler, const KestBlock *block) {
    uint16_t names = compiler->local_count;
    uint32_t slots = compiler->next_slot;
    uint16_t defers = compiler->defer_count;
    compiler->depth++;
    // A body refused for how many constants it holds is written no further:
    // nothing runs it, and each statement after may hold as many again.
    for (uint32_t i = 0; i < block->count && !compiler->constants_said; i++) {
        compile_stmt(compiler, block->items[i]);
    }
    // On the way out of the block, unless the block already left through a
    // `return`, a `break` or a `continue`, each of which ran them itself.
    if (block->count == 0 || !leaves_early(block->items[block->count - 1])) {
        run_deferred(compiler, defers,
                     block->count > 0 ? block->items[block->count - 1]->span
                                      : (KestSpan){0, 0});
    }
    compiler->defer_count = defers;
    compiler->depth--;
    // Dropping the scope frees its slots for the next one, which is why two
    // sibling blocks do not each widen the frame.
    compiler->local_count = names;
    compiler->next_slot = slots;
}

static uint32_t unit_index(const KestUnits *units, const KestUnitInfo *unit) {
    for (uint32_t i = 0; i < units->count; i++) {
        if (&units->items[i] == unit) {
            return i;
        }
    }
    return 0;
}

// Starting a body, and finishing one. Everything a body keeps is set here
// rather than left over from the last one: slots are reused between functions,
// and a field nobody wrote is a field holding what the function before it had.
static bool open_body(Compiler *compiler, KestChunk *chunk, uint32_t function,
                      const KestType *signature) {
    KestIrBody *body = kest_ir_body_begin(compiler->ir);
    body->function = function;
    body->symbol = chunk->name;
    body->source = chunk->source;
    body->declared = chunk->declared;
    body->signature = signature;
    // What the declaration crosses the boundary with, laid out here rather
    // than wherever a body first reached one: what a host can be handed is
    // what the program says it takes, and that is written in the declaration.
    if (signature != NULL) {
        if (signature->result != NULL &&
            signature->result->tag != KEST_T_VOID) {
            layout_of(compiler, signature->result);
        }
        for (uint32_t p = 0; p < signature->param_count; p++) {
            layout_of(compiler, signature->params[p]);
        }
    }
    body->returns_value = chunk->returns_value;
    body->result_slots = chunk->result_slots;
    body->no_alloc = chunk->no_alloc;
    body->no_host = chunk->no_host;
    body->deterministic = chunk->deterministic;
    compiler->body = body;
    compiler->compiling = chunk;
    compiler->gives = signature == NULL ? NULL : signature->result;
    // The stack of values this walk keeps is in the bodies' arena too, so a
    // body that has been let go takes it with it: what is left over from the
    // last one is a pointer into memory that has been handed back.
    compiler->values = NULL;
    compiler->value_capacity = 0;
    compiler->value_count = 0;
    compiler->local_count = 0;
    compiler->stored = NULL;
    compiler->stored_room = 0;
    compiler->folds_room = 0;
    compiler->stored_to = 0;
    compiler->next_slot = 0;
    compiler->slot_high_water = 0;
    compiler->stack_depth = 0;
    compiler->stack_high_water = 0;
    compiler->slots_said = false;
    compiler->past_a_limit = false;
    compiler->constants_said = false;
    compiler->depth = 0;
    compiler->loop_count = 0;
    compiler->region_count = 0;
    return true;
}

// Every `wait` in a body, by the order it was written in: what each is waiting
// at, put where its number says. Nothing but a statement holds one, and the
// statements are inside blocks, loops and the arms of an `if` or a `match`.
static void waits_in_block(const KestBlock *block, uint32_t *tags,
                           uint32_t *count);

static void waits_in_expr(const KestExpr *expr, uint32_t *tags,
                          uint32_t *count) {
    if (expr == NULL) {
        return;
    }
    if (expr->kind == KEST_EXPR_IF && expr->branch != NULL) {
        waits_in_block(&expr->branch->then_body, tags, count);
        waits_in_expr(expr->branch->otherwise, tags, count);
        waits_in_block(&expr->branch->else_body, tags, count);
    } else if (expr->kind == KEST_EXPR_MATCH && expr->choose != NULL) {
        for (uint32_t a = 0; a < expr->choose->arm_count; a++) {
            waits_in_block(&expr->choose->arms[a].body, tags, count);
        }
    }
}

static void waits_in_block(const KestBlock *block, uint32_t *tags,
                           uint32_t *count) {
    for (uint32_t i = 0; i < block->count; i++) {
        const KestStmt *stmt = block->items[i];
        switch (stmt->kind) {
        case KEST_STMT_WAIT:
            if (stmt->wait.ordinal > 0 && stmt->wait.ordinal <= MOST_WAITS) {
                tags[stmt->wait.ordinal] = stmt->wait.tag;
                if (stmt->wait.ordinal > *count) {
                    *count = stmt->wait.ordinal;
                }
            }
            break;
        case KEST_STMT_WHILE:
            waits_in_block(&stmt->loop.body, tags, count);
            break;
        case KEST_STMT_BLOCK:
        case KEST_STMT_SCRATCH:
            waits_in_block(&stmt->block, tags, count);
            break;
        case KEST_STMT_EXPR:
            waits_in_expr(stmt->value, tags, count);
            break;
        case KEST_STMT_LET:
        case KEST_STMT_ASSIGN:
        case KEST_STMT_FOR:
        case KEST_STMT_RETURN:
        case KEST_STMT_BREAK:
        case KEST_STMT_CONTINUE:
        case KEST_STMT_DEFER:
            break;
        }
    }
}

#if KEST_CHECKED
// Takes away one thing of all that the bodies say they do with what they are
// handed, the one that `KEST_LESS` numbers from nought, for the verifier to
// find that it is missing. Says which on the standard error: of what kind and
// which bit, or 64 for all of the kind.
static void says_less(KestModule *module) {
    static const char *const CALLED[] = {"made", "handed",    "from",
                                         "into", "made_into", "back"};
    const char *asked = getenv("KEST_LESS");
    if (asked == NULL) {
        return;
    }
    unsigned long left = strtoul(asked, NULL, 10);
    for (uint32_t i = 0; i < module->count; i++) {
        KestChunk *one = module->functions[i];
        uint64_t *says[] = {&one->puts_made,      &one->puts_handed,
                            &one->puts_from,      &one->puts_into,
                            &one->puts_made_into, &one->puts_back};
        for (size_t s = 0; s < sizeof says / sizeof says[0]; s++) {
            // One at a time, and then all of them.
            for (uint32_t bit = 0; *says[s] != 0 && bit <= 64; bit++) {
                uint64_t only = bit == 64 ? *says[s] : (uint64_t)1 << bit;
                if ((*says[s] & only) != 0 && left-- == 0) {
                    *says[s] &= ~only;
                    fprintf(stderr, "less: %s %s %u\n", one->name, CALLED[s],
                            bit);
                    return;
                }
            }
        }
        if (one->reaches_kept && left-- == 0) {
            one->reaches_kept = false;
            fprintf(stderr, "less: %s kept 64\n", one->name);
            return;
        }
    }
    fprintf(stderr, "less: no more\n");
}
#endif

static void escaped(void *context, const KestIrBody *body,
                    const KestIrWrong *wrong) {
    Compiler *compiler = context;
#if KEST_CHECKED
    // Left to the verifier, which has to refuse it by itself.
    static atomic_int left = -1;
    if (kest_ir_asked_off("KEST_NOBLOCKS", &left)) {
        return;
    }
#endif
    KestDiags *diags = compiler->program->diags;
    kest_diags_in(diags, body->source);
    refuse(compiler, wrong->where, "K0507", "%s", wrong->why);
    kest_diags_suggest(diags, "%s", wrong->advice);
    if (wrong->older.length > 0) {
        kest_diags_note(diags, body->source, wrong->older,
                        "this is, or holds, what was there before the block");
    }
    if (wrong->put_in != NULL) {
        kest_diags_note(diags, wrong->put_in, wrong->put,
                        wrong->makes ? "what the call makes is put into it here"
                                     : "what the call is handed is put into it "
                                       "here");
    }
}

// The way into a body that resumes: what it resumes from says where it is
// waiting, and each case a `wait` names is a branch to the line after that
// `wait`. Any other case starts at the top.
static void resume_where_waiting(Compiler *compiler, const KestBlock *block) {
    const KestDecl *decl = compiler->resuming;
    KestSpan param = {0, 0};
    KestSpan named = {0, 0};
    kest_resumes_spans(compiler->program->source, decl, &param, &named);
    Local *held = find_local(compiler, param);
    if (held == NULL || held->type == NULL) {
        fault(compiler, decl->name,
              "this resumes from something the body was not handed");
        return;
    }
    const KestMember *field =
        kest_member_called(compiler->program, held->type,
                           span_text(compiler, named), named.length);
    if (field == NULL) {
        fault(compiler, decl->name,
              "this resumes from a field the struct has not got");
        return;
    }
    compiler->resume_slot = held->slot;
    compiler->resume_size = held->size;
    compiler->resume_type = held->type;
    compiler->resume_tag_slot = (uint16_t)(held->slot + field->offset);
    uint32_t tags[MOST_WAITS + 1] = {0};
    uint32_t count = 0;
    waits_in_block(block, tags, &count);
    for (uint32_t w = 1; w <= count; w++) {
        stack_push(compiler, 1);
        load_slots(compiler, compiler->resume_tag_slot, 1, whole_type(compiler),
                   named);
        KestValue tag = {0};
        tag.integer = (int64_t)tags[w];
        emit_constant(compiler, tag, KEST_CONST_INT, whole_type(compiler),
                      named);
        stack_pop(compiler, 1);
        ir_emit(compiler, KEST_IR_EQ, whole_type(compiler), 2,
                truth_type(compiler), 1, named);
        stack_pop(compiler, 1);
        compiler->resume_jumps[w] = ir_ask(compiler, true, named);
    }
}

static bool close_body(Compiler *compiler, const KestDecl *decl,
                       const KestBlock *block, KestSpan declared) {
    compiler->written_depth = function_depth(decl);
    // Cut to two bytes only in a body `hold_slots` refuses, below or before.
    compiler->body->param_slots = (uint16_t)compiler->next_slot;
    Written opened = written_so_far(compiler);
    // What a caller has to hand over is asked before anything else, a body
    // that resumes included: every call is a call.
    hold_contracts(compiler, decl, false);
    compiler->ensured =
        kest_contracts(decl).count > kest_contracts(decl).requires_count ? decl
                                                                         : NULL;
    if (compiler->resuming != NULL) {
        resume_where_waiting(compiler, block);
    }
    compile_block(compiler, block);
    // A body that gives nothing may end by running off its end, which is a
    // `return` like any other. One that gives something cannot: the checker
    // saw to that.
    if (compiler->ensured != NULL && decl->function.result == NULL) {
        hold_ensures(compiler, decl, NULL, 0, declared);
    }
    compiler->ensured = NULL;
    hold_slots(compiler, declared);
    // A body past a limit has been refused, and what was written for it
    // names slots or constant values an instruction cannot hold, reads more
    // values than one can, or reads a name that could not be taken. Handed on
    // as it is, the backend refused it as the compiler's own mistake and the
    // build stopped there, as though it had run out of memory, so nothing after
    // it was said. It is put back to nothing but its end, which is a body.
    if (compiler->past_a_limit) {
        take_back(compiler, &opened);
        compiler->slot_high_water = compiler->next_slot;
        compiler->stack_high_water = 0;
    }
    // Every body ends by giving something back, so that nothing runs off the
    // end of one.
    uint32_t at = ir_emit(compiler, KEST_IR_GIVE, NULL, 0, NULL, 0, declared);
    ir_carries(compiler, at, 0, 0, 0);
    compiler->body->slot_count = (uint16_t)compiler->slot_high_water;
    compiler->body->stack_needed = (uint16_t)compiler->stack_high_water;
    // What a working-memory block keeps, followed over the whole body rather
    // than watched while it was written: the block is what says a value is
    // shorter-lived, and what it reaches is a question about the body.
    kest_ir_escapes(compiler->ir, compiler->body, escaped, compiler);
    if (compiler->compiling != NULL && !compiler->ir->out_of_memory) {
        compiler->compiling->keeps_runs = keeps_runs(compiler);
    }
    // Handed to the backend and let go. Nothing in it is read again, which is
    // what keeps one body's worth of memory alive rather than a program's.
    bool went = kest_ir_body_end(compiler->ir);
    compiler->body = NULL;
    if (!went) {
        compiler->out_of_memory =
            compiler->out_of_memory || compiler->ir->out_of_memory;
    }
    return went;
}

// Two functions compiled under one name. Not a `fault` -- that one takes a
// compiler, and this happens while the functions are being registered, before
// there is one -- but the same kind of news, in the same words.
static void two_of_one_name(KestProgram *program, const char *symbol,
                            KestSpan where) {
    kest_diags_in(program->diags, program->source);
    kest_diags_add(program->diags, KEST_SEVERITY_ERROR, "K0505", where,
                   "two functions are compiled under `%s`, which the checker "
                   "allowed",
                   symbol);
    kest_diags_fault(program->diags,
                     "the two halves of the compiler disagree about what a "
                     "program is");
}

// What every function of the module was written from, in the order they were
// registered, which is the order their bodies are written in.
static bool origins_found(Compiler *compiler) {
    KestProgram *program = compiler->program;
    uint32_t index = 0;
    for (uint32_t u = 0; u < compiler->units->count; u++) {
        const KestUnit *unit = &compiler->units->items[u].unit;
        kest_program_in(program, &compiler->units->items[u]);
        for (uint32_t i = 0; i < unit->count; i++) {
            const KestDecl *decl = unit->items[i];
            if (decl->kind != KEST_DECL_FN || decl->function.is_extern) {
                continue;
            }
            KestSymbol *symbol =
                kest_symbol_at(program, program->source, decl->name);
            if (symbol == NULL || symbol->type->symbol == NULL ||
                symbol->type->type_param_count > 0 ||
                kest_takes_a_block(symbol->type)) {
                continue;
            }
            if (index < compiler->origin_count) {
                compiler->origins[index] =
                    (Origin){decl, symbol->type, u, NULL};
            }
            index++;
        }
    }
    for (uint32_t i = 0; i < program->instance_count; i++) {
        KestInstance *instance = &program->instances[i];
        if (instance->symbol == NULL || kest_takes_a_block(instance->type)) {
            continue;
        }
        if (index < compiler->origin_count) {
            compiler->origins[index] =
                (Origin){instance->decl, instance->type,
                         unit_index(compiler->units, instance->unit), instance};
        }
        index++;
    }
    return index == compiler->origin_count;
}

bool kest_compile(KestProgram *program, const KestUnits *units,
                  KestModule *module, KestIrProgram *ir) {
    Compiler compiler = {0};
    compiler.program = program;
    compiler.module = module;
    compiler.units = units;
    compiler.ir = ir;
    // The file that was named is the first one, and the whole of what it calls
    // itself is what a host has to be able to leave off: a name lives under
    // `a.math` and a host writes `twice`. The last part alone was enough while
    // that was where a name lived; it is not now.
    if (units->count > 0) {
        module->alias = units->items[0].module;
    }

    // Every function in every file is registered before any body is emitted,
    // so a call can name one declared below it or in a file read later.
    for (uint32_t u = 0; u < units->count; u++) {
        kest_program_in(program, &units->items[u]);
        const KestUnit *unit = &units->items[u].unit;
        for (uint32_t i = 0; i < unit->count; i++) {
            const KestDecl *decl = unit->items[i];
            if (decl->kind != KEST_DECL_FN || decl->function.is_extern) {
                continue;
            }
            // Compiled under the symbol the checker gave it, which includes
            // what it takes, because two functions may share a name.
            KestSymbol *symbol =
                kest_symbol_at(program, program->source, decl->name);
            if (symbol == NULL || symbol->type->symbol == NULL) {
                continue;
            }
            // A generic function has no body of its own. Its copies are
            // registered below, one per set of types it was called with. And
            // one that takes a block has none either: it is written into
            // every place it is called.
            if (symbol->type->type_param_count > 0 ||
                kest_takes_a_block(symbol->type)) {
                continue;
            }
            KestChunk *chunk = kest_module_add(module, symbol->type->symbol);
            if (chunk == NULL) {
                if (module->out_of_room) {
                    return false;
                }
                two_of_one_name(program, symbol->type->symbol, decl->name);
                return false;
            }
            chunk->source = program->source;
            chunk->declared = symbol->span;
            chunk->returns_value = decl->function.result != NULL;
            chunk->result_slots =
                symbol->type->result == NULL ? 0 : symbol->type->result->slots;
            chunk->no_alloc = symbol->type->no_alloc;
            chunk->no_host = symbol->type->no_host;
            chunk->deterministic = symbol->type->deterministic;
            chunk->param_slots = 0;
        }
    }

    for (uint32_t i = 0; i < program->instance_count; i++) {
        const KestInstance *instance = &program->instances[i];
        if (instance->symbol == NULL || kest_takes_a_block(instance->type)) {
            continue;
        }
        KestChunk *chunk = kest_module_add(module, instance->symbol);
        if (chunk == NULL) {
            if (module->out_of_room) {
                return false;
            }
            kest_program_in(program, instance->unit);
            two_of_one_name(program, instance->symbol, instance->decl->name);
            return false;
        }
        chunk->source = instance->unit->source;
        // The generic's own declaration, which every copy of it shares: that
        // is what says the copies are copies rather than two functions of a
        // name.
        chunk->declared = instance->decl->name;
        // The copy's own answer: a type name it gives may stand for nothing.
        chunk->returns_value = instance->type->result != NULL &&
                               instance->type->result->tag != KEST_T_VOID;
        chunk->result_slots =
            instance->type->result == NULL ? 0 : instance->type->result->slots;
        chunk->no_alloc = instance->type->no_alloc;
        chunk->no_host = instance->type->no_host;
        chunk->deterministic = instance->type->deterministic;
    }
    if (module->count > MOST_FUNCTIONS) {
        const KestChunk *past = module->functions[MOST_FUNCTIONS];
        kest_diags_in(program->diags, past->source);
        refuse_limit(&compiler, past->declared,
                     "a program has at most %d functions, counting each copy "
                     "of a generic",
                     MOST_FUNCTIONS);
        return true;
    }

    // Every constant is worked out here, where it is declared, rather than at
    // each use of it. Three things come of that: a constant read five times is
    // folded once, a constant read no times is still worked out -- a program
    // could carry one that divides by nought and nothing said so -- and what is
    // wrong with one is said at the declaration, which is where a reader looks
    // for what a name is.
    //
    // Walked a file at a time, because what a constant is written as is read
    // out of the file it is written in and a name in it may leave off the
    // module it is under.
    for (uint32_t u = 0; u < units->count; u++) {
        kest_program_in(program, &units->items[u]);
        kest_diags_in(program->diags, program->source);
        for (uint32_t i = 0; i < program->global_count; i++) {
            KestSymbol *symbol = &program->globals[i];
            if (!symbol->is_const || symbol->value == NULL ||
                symbol->type == NULL || symbol->source != program->source) {
                continue;
            }
            uint32_t slots = value_slots(symbol->type);
            KestValue *values = KEST_ARENA_ARRAY(program->arena, KestValue,
                                                 slots == 0 ? 1 : slots);
            if (values == NULL) {
                compiler.out_of_memory = true;
                return false;
            }
            const char *why = NULL;
            bool never = false;
            if (kest_fold_const(program, symbol->value, values, slots, &why,
                                &never) == slots) {
                symbol->folded = values;
                symbol->folded_slots = slots;
                continue;
            }
            symbol->would_not_fold = true;
            // Two refusals written out rather than one with a choice in it:
            // what a code can say is read out of this file, and a message
            // written under two codes at once is a wording neither of them
            // owns.
            if (never) {
                kest_diags_add(program->diags, KEST_SEVERITY_ERROR, "K0510",
                               symbol->span,
                               "`%s` is made while running, so it is not a "
                               "constant",
                               symbol->name);
            } else {
                kest_diags_add(
                    program->diags, KEST_SEVERITY_ERROR, "K0504", symbol->span,
                    "`%s` is not worked out where it is written", symbol->name);
            }
            kest_diags_suggest(program->diags, "%s",
                               why != NULL
                                   ? why
                                   : "a constant is a number, a truth or a "
                                     "piece of text, and arithmetic on those "
                                     "and on other constants");
        }
    }

    // One body per concrete function: every declaration with a body, and then
    // every copy of a generic. What comes out of this is what a backend reads,
    // and the walk below writes no instruction at all.
    uint32_t index = 0;
    if (!kest_ir_program_functions(ir, module->count)) {
        return false;
    }
    ir->scratches = program->scratches;
    ir->diags = program->diags;
    ir->host_keeps = program->scratches && host_keeps(program, ir);
    // What each was written from, for a call that wants one written again.
    compiler.origin_count = module->count;
    compiler.origins =
        KEST_ARENA_ARRAY(program->arena, Origin, module->count + 1u);
    if (compiler.origins == NULL) {
        return false;
    }
    memset(compiler.origins, 0, sizeof(Origin) * (module->count + 1u));
    if (!origins_found(&compiler)) {
        return false;
    }
    for (uint32_t u = 0; u < units->count; u++) {
        kest_program_in(program, &units->items[u]);
        kest_diags_in(program->diags, program->source);
        const KestUnit *unit = &units->items[u].unit;

        for (uint32_t i = 0; i < unit->count; i++) {
            const KestDecl *decl = unit->items[i];
            if (decl->kind != KEST_DECL_FN || decl->function.is_extern) {
                continue;
            }
            KestSymbol *declared =
                kest_symbol_at(program, program->source, decl->name);
            if (declared != NULL && (declared->type->type_param_count > 0 ||
                                     kest_takes_a_block(declared->type))) {
                continue;
            }

            // Only the memory running out leaves a body the checker has not
            // been over, so that is what this answers.
            if (!decl->function.whole) {
                return false;
            }
            KestSymbol *symbol =
                kest_symbol_at(program, program->source, decl->name);
            KestChunk *chunk = module->functions[index];
            if (!open_body(&compiler, chunk, index++,
                           symbol == NULL ? NULL : symbol->type)) {
                return false;
            }
            compiler.unit = u;

            for (uint32_t p = 0; p < decl->function.param_count; p++) {
                const KestType *type =
                    symbol != NULL && p < symbol->type->param_count
                        ? symbol->type->params[p]
                        : NULL;
                declare_local(&compiler, decl->function.params[p]->name, type);
            }
            compiler.resuming = decl->function.resumes > 0 ? decl : NULL;
            bool closed =
                close_body(&compiler, decl, &decl->function.body, decl->name);
            compiler.resuming = NULL;
            if (!closed) {
                return false;
            }
        }
    }

    // Each copy of a generic function, written from the same body with its
    // type names bound. Nothing about it is a special case except that -- and
    // the clock around it, which is what says what the rule costs in time
    // rather than in bytes.
    uint64_t copying = kest_ir_ticked(ir->now, ir->now_context);
    for (uint32_t i = 0; i < program->instance_count; i++) {
        const KestInstance *instance = &program->instances[i];
        if (instance->symbol == NULL || kest_takes_a_block(instance->type)) {
            continue;
        }
        kest_program_in(program, (KestUnitInfo *)instance->unit);
        kest_diags_in(program->diags, program->source);
        KestInstance *made = &program->instances[i];
        if (!made->whole || !kest_retype_instance(program, made)) {
            return false;
        }
        kest_bind_types(program, made->names, made->bindings, made->count);

        const KestDecl *decl = instance->decl;
        if (!open_body(&compiler, module->functions[index], index,
                       instance->type)) {
            return false;
        }
        index++;
        compiler.unit = unit_index(units, instance->unit);

        for (uint32_t p = 0; p < decl->function.param_count; p++) {
            declare_local(&compiler, decl->function.params[p]->name,
                          p < instance->type->param_count
                              ? instance->type->params[p]
                              : NULL);
        }
        bool went =
            close_body(&compiler, decl, &decl->function.body, decl->name);
        kest_unbind_types(program);
        if (!went) {
            return false;
        }
    }
    // And each function asked for with the functions it is handed known. One
    // of these may ask for another, whose number is after the last.
    for (uint32_t c = 0; c < compiler.copy_count; c++) {
        const KnownCopy copy = compiler.copies[c];
        const Origin *from = &compiler.origins[copy.of];
        kest_program_in(program, (KestUnitInfo *)&units->items[from->unit]);
        kest_diags_in(program->diags, program->source);
        if (!(from->instance != NULL ? from->instance->whole
                                     : from->decl->function.whole)) {
            return false;
        }
        if (from->instance != NULL) {
            if (!kest_retype_instance(program, from->instance)) {
                return false;
            }
            kest_bind_types(program, from->instance->names,
                            from->instance->bindings, from->instance->count);
        }
        if (!open_body(&compiler, module->functions[index], index,
                       from->type)) {
            return false;
        }
        index++;
        compiler.unit = from->unit;
        const KestDecl *decl = from->decl;
        for (uint32_t p = 0; p < decl->function.param_count; p++) {
            declare_local(&compiler, decl->function.params[p]->name,
                          p < from->type->param_count ? from->type->params[p]
                                                      : NULL);
            if (p < MOST_KNOWN && compiler.local_count == p + 1u) {
                compiler.locals[p].known = copy.known[p];
            }
        }
        bool went =
            close_body(&compiler, decl, &decl->function.body, decl->name);
        if (from->instance != NULL) {
            kest_unbind_types(program);
        }
        if (!went) {
            return false;
        }
    }
    ir->copies += kest_ir_ticked(ir->now, ir->now_context) - copying;

    // Every body is read, so what each does with what it is handed is known.
    kest_ir_settle(ir, escaped, &compiler);
    // Nothing asks where no block is, and nothing was read.
    for (uint32_t i = 0; i < module->count; i++) {
        KestChunk *one = module->functions[i];
        bool known = i < ir->puts_room && ir->puts[i].known;
        one->puts_made = known ? ir->puts[i].made : UINT64_MAX;
        one->puts_handed = known ? ir->puts[i].handed : UINT64_MAX;
        one->puts_from = known ? ir->puts[i].from : KEST_ANY_SLOT;
        one->puts_into = known ? ir->puts[i].into : KEST_ANY_SLOT;
        one->puts_made_into = known ? ir->puts[i].made_into : KEST_ANY_SLOT;
        one->puts_back = known ? ir->puts[i].back : UINT64_MAX;
        one->puts_itself =
            known && kest_chunk_puts_itself(module, one, &ir->insides);
        one->reaches_kept = !known || reaches_kept(&compiler, i);
    }
#if KEST_CHECKED
    says_less(module);
#endif

    // Every element type a signature mentions gets a layout, whether or not a
    // body ever reached one. What a host can be handed is what the program
    // says it takes, and that is written in the declarations rather than in
    // what the bodies happened to compile to.
    for (uint32_t i = 0; i < program->global_count; i++) {
        const KestType *type = program->globals[i].type;
        if (type == NULL || type->tag != KEST_T_FN) {
            continue;
        }
        for (uint32_t p = 0; p <= type->param_count; p++) {
            const KestType *held =
                p == type->param_count ? type->result : type->params[p];
            // An array only. A store is a slot map with generations and a
            // free list, so nothing a host has is one, and saying its element
            // could be lent would be offering something with nowhere to go.
            if (held == NULL || held->tag != KEST_T_ARRAY) {
                continue;
            }
            if (kest_module_layout(module, held->element) < 0) {
                return false;
            }
        }
    }

    if (compiler.out_of_memory || ir->out_of_memory) {
        return false;
    }
    // Said here and not where one is asked for, which is while a body is
    // written: no body of a program that is refused is run.
    if (module->layout_count > MOST_LAYOUTS) {
        KestSpan nowhere = {0, 0};
        kest_diags_in(program->diags, NULL);
        refuse_limit(&compiler, nowhere,
                     "a program holds values of at most %d types",
                     MOST_LAYOUTS);
    }
    return true;
}
