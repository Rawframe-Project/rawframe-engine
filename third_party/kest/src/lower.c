#include "lower.h"

#include <stdlib.h>
#include <string.h>

// A jump and a loop carry how far as two bytes, so this is how much code there
// can be between one and where it lands.
#define MAX_REACH UINT16_MAX

// The enum types that the values of a body are of, once each, up to one more
// than the verifier has numbers for.
typedef struct {
    const KestType **types;
    uint32_t count;
} Enums;

struct KestLower {
    KestProgram *program;
    KestModule *module;
    KestArena *arena;
    // Which chunk comes next. Bodies arrive in the order the module's
    // functions were registered in, which is what makes this a count rather
    // than a search.
    uint32_t next;
    KestChunk *chunk;
    const KestIrBody *body;

    // Where each operation's first byte is, so that a branch can be filled in
    // once its landing place has been written.
    uint32_t *at;
    // Whether anything branches to each operation. Two instructions written
    // one after the other can be made into one, and that moves where the
    // second of them starts -- so a jump landing between them would land inside
    // an instruction. Nothing at a place something points at may be taken back
    // into what comes after it.
    bool *landed_on;
    // The branches written and not yet filled in: where the two bytes are, and
    // which operation they lead to.
    uint32_t *waiting;
    uint32_t *leads_to;
    uint32_t wait_count;
    uint32_t wait_room;

    // The last instruction written and where it starts, so that what comes
    // next can take it into itself.
    uint8_t last_op;
    uint32_t last_at;
    // What was written before the last instruction, most recent last, so
    // that taking back two in a row -- an argument read in place and then an
    // element read into the frame -- still knows what is in front of both.
    // A body starts with none.
    uint8_t earlier_op[4];
    uint32_t earlier_at[4];
    uint8_t earlier;
    uint32_t pointed_at;

    // What the heaviest way here owes a budget, as far as the code is counted,
    // and what it owed where the last instruction went elsewhere. And for each
    // operation, what the heaviest jump to it brings. See `KEST_STEP_WEIGHS`.
    uint32_t counted_to;
    uint32_t owes;
    uint32_t passing;
    uint32_t *arrives;
    bool *reached;
    // For each operation, how many calls stand before it, and whether it is the
    // head of a loop with a call in it.
    uint32_t *calls_before;
    bool *settles;
    // Whether anything comes to what is written next by the instruction before
    // it, and whether anything came to the last jump.
    bool falls;
    bool passes;
    // The most slots the door that is called next takes or gives.
    uint32_t handed;
    // Whether what is written is a body carried here, which was counted whole.
    bool carrying;

    // The write into an element whose run and index were left in the locals
    // that hold them, and the slots those are, or no operation. How far below
    // the reckoning the stack stays while its value is worked out is `left`.
    uint32_t writes_at;
    uint16_t writes_run;
    uint16_t writes_index;
    uint16_t left;

    // The float sum whose left side is the local it is written back to, left
    // there while the right side is worked out, and that local's slot, or no
    // operation.
    uint32_t sums_at;
    uint16_t sums_in;

    bool out_of_memory;
    // What bodies carried into this one at their calls need of the frame: the
    // slots one of them takes, above the body's own, and how much deeper the
    // stack may go. Every carried body is done with before the next begins,
    // so the slots are the widest one's rather than all of them.
    uint16_t carried_slots;
    uint16_t carried_stack;
    uint16_t carried_slack;
    // Which row of the table of what a carried body may hold each instruction
    // is, one more than the row and nought for none: whether a body may be
    // carried is asked at every call to it, one instruction of it at a time,
    // and a walk down the table each was a tenth of lowering.
    uint8_t carried_row[256];
    // Whether the whole program has more enum types than one body may, which is
    // where they are counted: of the body being written, with those of what was
    // carried into it, and of each one written before.
    bool counting;
    Enums own;
    Enums *enums;
    uint32_t enums_room;
};

typedef struct KestLower Lower;

static void refuse(Lower *lower, KestSpan span, const char *code,
                   const char *format, ...) {
    va_list args;
    va_start(args, format);
    kest_diags_addv(lower->program->diags, KEST_SEVERITY_ERROR, code, span,
                    format, args);
    va_end(args);
}

// An operation with no instruction behind it. Reaching one means the body and
// this backend disagree about what a program is, which is this project's
// mistake and not the program's -- so it says so, in the words the other half
// of the compiler uses for the same kind of news.
static void fault(Lower *lower, KestSpan span, const char *what) {
    kest_diags_disagree(lower->program->diags, span, "%s", what);
}

// Counts what the instructions written since the last time weigh. What a
// carried body weighs is counted once it is written. It has to be what the
// verifier counts and not more: a turn of a loop is held to what its head owes.
static void count_owed(Lower *lower) {
    if (lower->carrying || lower->out_of_memory) {
        return;
    }
    const KestChunk *chunk = lower->chunk;
    while (lower->counted_to < chunk->code_count) {
        uint32_t at = lower->counted_to;
        uint8_t op = chunk->code[at];
        lower->counted_to = at + kest_op_wide(op);
        lower->passes = lower->falls;
        if (lower->falls) {
            lower->owes += kest_op_weight(lower->module, chunk, at);
            lower->passing = lower->owes;
            lower->owes = kest_op_still_owed(chunk, at, lower->owes);
        }
        if (op == KEST_OP_JUMP || op == KEST_OP_LOOP || op == KEST_OP_RETURN ||
            op == KEST_OP_STOP || op == KEST_OP_BROKEN) {
            lower->falls = false;
            lower->owes = 0;
        }
    }
}

// What a jump to an operation that is not written yet brings there.
static void brings(Lower *lower, uint32_t target, uint32_t owes) {
    if (target < lower->body->op_count) {
        lower->reached[target] = true;
        if (lower->arrives[target] < owes) {
            lower->arrives[target] = owes;
        }
    }
}

static void put(Lower *lower, uint8_t byte, KestSpan origin) {
    if (lower->earlier == 4) {
        for (int i = 1; i < 4; i++) {
            lower->earlier_op[i - 1] = lower->earlier_op[i];
            lower->earlier_at[i - 1] = lower->earlier_at[i];
        }
        lower->earlier = 3;
    }
    lower->earlier_op[lower->earlier] = lower->last_op;
    lower->earlier_at[lower->earlier] = lower->last_at;
    lower->earlier++;
    lower->last_op = byte;
    lower->last_at = lower->chunk->code_count;
    if (!kest_chunk_emit(lower->module, lower->chunk, byte, origin.offset)) {
        lower->out_of_memory = true;
    }
}

static void emit_u16(Lower *lower, uint16_t value, KestSpan origin);

// What is owed after a `weigh` that was counted says so many steps more.
static void paid_more(Lower *lower, uint32_t steps) {
    uint32_t paid = steps * KEST_STEP_WEIGHS;
    lower->owes = lower->owes > paid ? lower->owes - paid : 0;
}

// Writes a `weigh` for so many steps, or adds them to the one just written for
// a wide value, which has to stay in front of what moves it.
static void pay(Lower *lower, uint32_t steps, KestSpan origin) {
    uint32_t slots = steps * KEST_WEIGHS_A_STEP;
    if (lower->last_op == KEST_OP_WEIGH &&
        lower->last_at >= lower->pointed_at &&
        lower->last_at + 3 == lower->chunk->code_count) {
        uint8_t *said = lower->chunk->code + lower->last_at + 1;
        uint32_t more = (uint32_t)(said[0] | (said[1] << 8)) + slots;
        if (more <= UINT16_MAX) {
            count_owed(lower);
            said[0] = (uint8_t)more;
            said[1] = (uint8_t)(more >> 8);
            paid_more(lower, steps);
            return;
        }
    }
    put(lower, KEST_OP_WEIGH, origin);
    emit_u16(lower, (uint16_t)slots, origin);
    count_owed(lower);
}

// Pays so that no more than `most` is owed after something that weighs `more`,
// and after the payment itself.
static void pay_down_to(Lower *lower, uint32_t most, uint32_t more,
                        KestSpan origin) {
    count_owed(lower);
    if (lower->owes + more > most) {
        pay(lower,
            (lower->owes + more - most + KEST_STEP_WEIGHS) / KEST_STEP_WEIGHS,
            origin);
    }
}

static void emit(Lower *lower, uint8_t byte, KestSpan origin) {
    if (!lower->carrying && kest_op_most_owed(byte) < KEST_MOST_OWED) {
        // What a `return` gives back and a door is handed is not written yet:
        // as `kest_op_weight` has it.
        uint32_t gives = byte == KEST_OP_RETURN ? lower->chunk->result_slots
                         : byte == KEST_OP_CALL_HOST ? lower->handed
                                                     : 0;
        pay_down_to(lower, kest_op_most_owed(byte),
                    (kest_instructions[byte].weight & ~KEST_WEIGHS_WIDE) +
                        (gives > kest_moved_freely() ? 0 : gives / 2),
                    origin);
    }
    put(lower, byte, origin);
}

static void emit_u16(Lower *lower, uint16_t value, KestSpan origin) {
    if (!kest_chunk_emit_u16(lower->module, lower->chunk, value,
                             origin.offset)) {
        lower->out_of_memory = true;
    }
}

static void take_back(Lower *lower) {
    if (lower->counted_to > lower->last_at) {
        uint32_t weight =
            kest_op_weight(lower->module, lower->chunk, lower->last_at);
        lower->owes = lower->owes > weight ? lower->owes - weight : 0;
        lower->counted_to = lower->last_at;
    }
    kest_chunk_take_back(lower->chunk, lower->last_at);
    if (lower->earlier > 0) {
        lower->earlier--;
        lower->last_op = lower->earlier_op[lower->earlier];
        lower->last_at = lower->earlier_at[lower->earlier];
    } else {
        // Nothing known in front of it: an instruction no fusion looks for.
        lower->last_op = KEST_OP_STOP;
        lower->last_at = lower->chunk->code_count;
    }
}

// Where the last instruction was written. An instruction that can refuse,
// taken into the one after it, keeps its own origin: what the pair refuses
// is said where it was written and not where its follower was, as the two
// apart say it under `KEST_PLAIN` and in compiled C.
static KestSpan written_last(const Lower *lower) {
    KestSpan span = {0, 1};
    if (lower->chunk->origin_count > 0) {
        span.offset = lower->chunk->origins[lower->chunk->origin_count - 1];
    }
    return span;
}

// Whether the last thing written was `op` with one operand, nothing pointing
// between, and what the operand is. A load of one slot and a constant of one
// value are the two this is asked about: a run of slots cannot be the first
// half of a pair, because what follows it is not where it ends.
static bool one_operand_before(const Lower *lower, uint8_t op,
                               uint16_t *operand) {
    if (lower->last_op != op || lower->last_at < lower->pointed_at ||
        lower->last_at + 3 != lower->chunk->code_count) {
        return false;
    }
    const uint8_t *at = lower->chunk->code + lower->last_at;
    *operand = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
    return true;
}

// What the load just written reads, when the last thing written was a load and
// nothing points between the two. Answers how many slots it took and where they
// start, or nought for anything else.
static uint16_t load_before(const Lower *lower, uint16_t *slot) {
    uint32_t width = lower->last_op == KEST_OP_LOAD    ? 3
                     : lower->last_op == KEST_OP_LOADN ? 5
                     : lower->last_op == KEST_OP_LOAD2 ? 5
                                                       : 0;
    if (width == 0 || lower->last_at < lower->pointed_at ||
        lower->last_at + width != lower->chunk->code_count) {
        return 0;
    }
    const uint8_t *at = lower->chunk->code + lower->last_at;
    *slot = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
    if (width == 3) {
        return 1;
    }
    uint16_t second = (uint16_t)(at[3] | ((uint16_t)at[4] << 8));
    if (lower->last_op == KEST_OP_LOADN) {
        return second;
    }
    // Two that do not sit next to each other are no run.
    return (uint32_t)*slot + 1 == second ? 2 : 0;
}

// Says what moving so many slots costs, in front of the instruction that moves
// them. Few cost nothing beside the step and have nothing in front of them, so
// that only a wide value pays for the asking.
static void emit_weight(Lower *lower, uint32_t moved, KestSpan origin) {
    if (moved <= kest_moved_freely()) {
        return;
    }
    uint16_t slots = moved > UINT16_MAX ? UINT16_MAX : (uint16_t)moved;
    if (lower->last_op == KEST_OP_WEIGH &&
        lower->last_at >= lower->pointed_at &&
        lower->last_at + 3 == lower->chunk->code_count) {
        // One that nothing was written after, for what turned out to need no
        // instruction, may say less than this one moves.
        uint8_t *at = lower->chunk->code + lower->last_at + 1;
        uint32_t said = (uint32_t)(at[0] | (at[1] << 8));
        if (said < slots) {
            count_owed(lower);
            at[0] = (uint8_t)slots;
            at[1] = (uint8_t)(slots >> 8);
            paid_more(lower,
                      slots / KEST_WEIGHS_A_STEP - said / KEST_WEIGHS_A_STEP);
        }
        return;
    }
    emit(lower, KEST_OP_WEIGH, origin);
    emit_u16(lower, slots, origin);
}

// Two loads of slots that sit next to each other are one load of both. A struct
// built out of locals is written as a load for each field, and the machine
// already has an instruction that takes a run of slots in one go -- `load.n`,
// which a wide value is loaded with -- so this is a dispatch off every field
// past the first and no instruction the machine did not have.
static void emit_load(Lower *lower, uint16_t slot, uint16_t size,
                      KestSpan origin) {
    uint16_t before = 0;
    uint16_t took = load_before(lower, &before);
    if (took > 0 && (uint32_t)before + took == slot &&
        (uint32_t)took + size <= kest_moved_freely()) {
        take_back(lower);
        slot = before;
        size = (uint16_t)(took + size);
    }
    // And two that do not sit next to each other are still two pushes, which
    // is one instruction with two operands. The pair is a tenth of what the
    // frame step runs.
    uint16_t first = 0;
    if (size == 1 && one_operand_before(lower, KEST_OP_LOAD, &first)) {
        take_back(lower);
        emit(lower, KEST_OP_LOAD2, origin);
        emit_u16(lower, first, origin);
        emit_u16(lower, slot, origin);
        return;
    }
    // A run of two, a piece of text among them, is the same instruction: it
    // names both and counts nothing.
    if (size == 2) {
        emit(lower, KEST_OP_LOAD2, origin);
        emit_u16(lower, slot, origin);
        emit_u16(lower, (uint16_t)(slot + 1), origin);
        return;
    }
    emit_weight(lower, size, origin);
    emit(lower, size == 1 ? KEST_OP_LOAD : KEST_OP_LOADN, origin);
    emit_u16(lower, slot, origin);
    if (size != 1) {
        emit_u16(lower, size, origin);
    }
}

static bool fusing(void);
static bool local_and_constant_before(const Lower *lower, uint16_t *slot,
                                      uint16_t *which);

// Whether the last thing written was an index of a run whose element is this
// many slots wide, and which layout it read. An index pushes a struct onto the
// stack and the store after it copies it off again, and the store cannot begin
// until the index has finished: that is a dependency worth taking into one
// instruction. Three bytes, the same shape every other
// peephole here reads.
static bool index_before(const Lower *lower, uint16_t size, uint16_t *layout) {
    if (lower->last_op != KEST_OP_INDEX || lower->last_at < lower->pointed_at ||
        lower->last_at + 3 != lower->chunk->code_count) {
        return false;
    }
    const uint8_t *at = lower->chunk->code + lower->last_at;
    uint16_t which = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
    if (which >= lower->module->layout_count ||
        lower->module->layouts[which].slots != size) {
        return false;
    }
    *layout = which;
    return true;
}

// Whether the last thing written was the address of one of an array. A read of
// a field through that address is the same read the machine can do from the
// array and the index, in one instruction and one bounds check rather than
// two dispatches and an address round trip.
static bool elem_addr_before(const Lower *lower) {
    return lower->last_op == KEST_OP_ELEM_ADDR &&
           lower->last_at >= lower->pointed_at &&
           lower->last_at + 3 == lower->chunk->code_count;
}

// The arithmetic the store just after it is taking the answer of, when that
// arithmetic is the instruction before. Four of them: the two that carry a
// width and the two that do not, which is what the pair counts say the
// programs here run. The width is read back out of the bytes so that the
// fused instruction carries it too.
static uint8_t arithmetic_before(const Lower *lower, uint16_t *kind) {
    if (lower->last_at < lower->pointed_at) {
        return 0;
    }
    uint32_t wide = lower->chunk->code_count - lower->last_at;
    const uint8_t *at = lower->chunk->code + lower->last_at;
    if (wide == 1) {
        if (lower->last_op == KEST_OP_ADD_F) {
            return KEST_OP_ADD_F_TO;
        }
        if (lower->last_op == KEST_OP_SUB_F) {
            return KEST_OP_SUB_F_TO;
        }
        return 0;
    }
    if (wide != 3) {
        return 0;
    }
    *kind = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
    if (lower->last_op == KEST_OP_ADD_I_NARROW) {
        return KEST_OP_ADD_I_NARROW_TO;
    }
    if (lower->last_op == KEST_OP_SUB_I_NARROW) {
        return KEST_OP_SUB_I_NARROW_TO;
    }
    return 0;
}

static bool two_locals_before(const Lower *lower, uint16_t *first,
                              uint16_t *second);

// Whether this is an element read out of a run by an index, both in locals:
// `index.ll`, or what stands for it where the element is whole words.
static bool reads_element(uint8_t op) {
    switch (op) {
    case KEST_OP_INDEX_LL:
    case KEST_OP_INDEX_LL_W:
    case KEST_OP_INDEX_LL_T:
        return true;
    default:
        return false;
    }
}

// Whether the last thing written was `index.ll` of an element this many slots
// wide, and what it read. The store after it takes it whole.
static bool index_ll_before(const Lower *lower, uint16_t size, uint16_t *holds,
                            uint16_t *at, uint16_t *layout) {
    if (!reads_element(lower->last_op) || lower->last_at < lower->pointed_at ||
        lower->last_at + 7 != lower->chunk->code_count) {
        return false;
    }
    const uint8_t *code = lower->chunk->code + lower->last_at;
    uint16_t which = (uint16_t)(code[5] | ((uint16_t)code[6] << 8));
    if (which >= lower->module->layout_count ||
        lower->module->layouts[which].slots != size) {
        return false;
    }
    *holds = (uint16_t)(code[1] | ((uint16_t)code[2] << 8));
    *at = (uint16_t)(code[3] | ((uint16_t)code[4] << 8));
    *layout = which;
    return true;
}

// `index.to.ll`, or what stands for it where the element is moved without
// asking what it is.
static uint8_t reads_into(const Lower *lower, uint16_t layout) {
    return kest_moves_whole(&lower->module->layouts[layout])
               ? KEST_OP_INDEX_TO_LL_W
               : KEST_OP_INDEX_TO_LL;
}

static void emit_store(Lower *lower, uint16_t slot, uint16_t size,
                       KestSpan origin) {
    uint16_t layout = 0;
    uint16_t read_from = 0;
    uint16_t read_at = 0;
    if (fusing() &&
        index_ll_before(lower, size, &read_from, &read_at, &layout)) {
        KestSpan read = written_last(lower);
        take_back(lower);
        emit(lower, reads_into(lower, layout), read);
        emit_u16(lower, layout, read);
        emit_u16(lower, slot, read);
        emit_u16(lower, read_from, read);
        emit_u16(lower, read_at, read);
        if (size + 2u > lower->chunk->fused_slots) {
            lower->chunk->fused_slots = (uint16_t)(size + 2u);
        }
        return;
    }
    if (size != 1 && fusing() && index_before(lower, size, &layout)) {
        KestSpan read = written_last(lower);
        take_back(lower);
        // And the run and the index it was read by, where both are locals
        // nothing points between: every `let one = world[at]`.
        uint16_t holds = 0;
        uint16_t at = 0;
        if (two_locals_before(lower, &holds, &at)) {
            take_back(lower);
            emit(lower, reads_into(lower, layout), read);
            emit_u16(lower, layout, read);
            emit_u16(lower, slot, read);
            emit_u16(lower, holds, read);
            emit_u16(lower, at, read);
            if (size + 2u > lower->chunk->fused_slots) {
                lower->chunk->fused_slots = (uint16_t)(size + 2u);
            }
            return;
        }
        emit(lower, KEST_OP_INDEX_TO, read);
        emit_u16(lower, layout, read);
        emit_u16(lower, slot, read);
        if (size > lower->chunk->fused_slots) {
            lower->chunk->fused_slots = size;
        }
        return;
    }
    uint16_t kind = 0;
    uint8_t made = size != 1 || !fusing() ? 0 : arithmetic_before(lower, &kind);
    if (made != 0) {
        // Said where the arithmetic is written rather than where the store
        // is, because the arithmetic is the half that can stop: `i = i + 1`
        // fused said the column of `i` and unfused the column of `i + 1`.
        KestSpan sum = written_last(lower);
        take_back(lower);
        // And the local and the constant it was made of, when the local is
        // the one being written: `x += k` as one instruction.
        uint16_t read = 0;
        uint16_t which = 0;
        if ((made == KEST_OP_ADD_I_NARROW_TO ||
             made == KEST_OP_SUB_I_NARROW_TO) &&
            local_and_constant_before(lower, &read, &which) && read == slot) {
            if (lower->chunk->fused_slots < 2) {
                lower->chunk->fused_slots = 2;
            }
            take_back(lower);
            emit(lower,
                 made == KEST_OP_ADD_I_NARROW_TO ? KEST_OP_ADD_K_SELF
                                                 : KEST_OP_SUB_K_SELF,
                 sum);
            emit_u16(lower, kind, sum);
            emit_u16(lower, slot, sum);
            emit_u16(lower, which, sum);
            return;
        }
        // And a float sum of two locals nothing points between, read where
        // they are.
        uint16_t first = 0;
        uint16_t second = 0;
        if ((made == KEST_OP_ADD_F_TO || made == KEST_OP_SUB_F_TO) &&
            two_locals_before(lower, &first, &second)) {
            if (lower->chunk->fused_slots < 2) {
                lower->chunk->fused_slots = 2;
            }
            take_back(lower);
            emit(lower,
                 made == KEST_OP_ADD_F_TO ? KEST_OP_ADD_F_LL : KEST_OP_SUB_F_LL,
                 sum);
            emit_u16(lower, slot, sum);
            emit_u16(lower, first, sum);
            emit_u16(lower, second, sum);
            return;
        }
        emit(lower, made, sum);
        if (made == KEST_OP_ADD_I_NARROW_TO ||
            made == KEST_OP_SUB_I_NARROW_TO) {
            emit_u16(lower, kind, sum);
        }
        emit_u16(lower, slot, sum);
        return;
    }
    // A local moved by a constant and written back where it was read: made as
    // the arithmetic on a local first, and one instruction with the store.
    // The operands are the same three.
    if (size == 1 && fusing() &&
        (lower->last_op == KEST_OP_ADD_I_NARROW_K ||
         lower->last_op == KEST_OP_SUB_I_NARROW_K) &&
        lower->last_at >= lower->pointed_at &&
        lower->last_at + 7 == lower->chunk->code_count) {
        const uint8_t *at = lower->chunk->code + lower->last_at;
        uint16_t cut_to = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
        uint16_t read = (uint16_t)(at[3] | ((uint16_t)at[4] << 8));
        uint16_t which = (uint16_t)(at[5] | ((uint16_t)at[6] << 8));
        if (read == slot) {
            uint8_t self = lower->last_op == KEST_OP_ADD_I_NARROW_K
                               ? KEST_OP_ADD_K_SELF
                               : KEST_OP_SUB_K_SELF;
            KestSpan sum = written_last(lower);
            take_back(lower);
            emit(lower, self, sum);
            emit_u16(lower, cut_to, sum);
            emit_u16(lower, slot, sum);
            emit_u16(lower, which, sum);
            return;
        }
    }
    uint16_t constant = 0;
    if (size == 1 && fusing() &&
        one_operand_before(lower, KEST_OP_CONST, &constant)) {
        // The constant is never on the stack now.
        if (lower->chunk->fused_slots < 1) {
            lower->chunk->fused_slots = 1;
        }
        take_back(lower);
        emit(lower, KEST_OP_STORE_K, origin);
        emit_u16(lower, slot, origin);
        emit_u16(lower, constant, origin);
        return;
    }
    uint16_t from = 0;
    if (size == 1 && fusing() &&
        one_operand_before(lower, KEST_OP_LOAD, &from)) {
        // Nor is what is moved.
        if (lower->chunk->fused_slots < 1) {
            lower->chunk->fused_slots = 1;
        }
        take_back(lower);
        emit(lower, KEST_OP_MOVE, origin);
        emit_u16(lower, slot, origin);
        emit_u16(lower, from, origin);
        return;
    }
    emit_weight(lower, size, origin);
    emit(lower, size == 1 ? KEST_OP_STORE : KEST_OP_STOREN, origin);
    emit_u16(lower, slot, origin);
    if (size != 1) {
        emit_u16(lower, size, origin);
    }
}

// Whether the fusions this file makes are made at all. There is one way to
// turn them off and it is here rather than on the command line: what it is for
// is compiling the same program twice and requiring the same answer, which is
// how a transformation is held to being one that keeps a program's meaning.
// Every optimization is held that way.
//
// A plainer program runs the same operations in the same order; what differs
// is how many instructions they are written as. Nothing a reader sees changes
// except `kest emit`, which prints what was emitted and is where the
// difference is meant to show.
//
// Read once, because a compiler that asked the environment per body would be
// one whose answer could change half way through a program.
static bool fusing(void) {
    static atomic_int decided = -1;
    return !kest_ir_asked_off("KEST_PLAIN", &decided);
}

// Whether a run the chunk holds starts where an instruction can name it. The
// compiler refuses a body holding more than that and a body is not carried
// into one where the two would, so one past it is this file's mistake, and is
// said as one rather than written as a read of another value.
static bool named_in_two_bytes(Lower *lower, uint32_t first, uint32_t count,
                               KestSpan origin) {
    if (first + count <= KEST_MOST_CONSTANTS) {
        return true;
    }
    fault(lower, origin, "this reads a value past what an instruction names");
    return false;
}

// Where a run of values is among the chunk's constants, put there when it was
// not. Answers false when there was no room for it.
static bool constant_run(Lower *lower, const KestValue *values,
                         const uint8_t *classes, uint32_t count,
                         uint32_t *first) {
    *first = kest_chunk_constant_run(lower->module, lower->chunk, values,
                                     classes, count);
    if (lower->module->out_of_room) {
        lower->out_of_memory = true;
    }
    return !lower->module->out_of_room;
}

// A run of values the chunk holds, and the instruction that reads it. A local
// and then a constant is the commonest pair this machine runs -- every `x + 1`,
// every `i < n` against a written number -- and it is one instruction with two
// operands.
static void emit_constant(Lower *lower, uint16_t first, uint16_t count,
                          KestSpan origin) {
    const KestIrBody *body = lower->body;
    if ((uint32_t)first + count > body->constant_count) {
        fault(lower, origin, "this reads a value the body has not got");
        return;
    }
    // A body with no constants has no arrays to take an offset from, and an
    // empty run reads nothing from them.
    const KestValue *values = count == 0 ? NULL : body->constants + first;
    const uint8_t *classes = count == 0 ? NULL : body->constant_classes + first;
    uint32_t index = 0;
    if (!constant_run(lower, values, classes, count, &index)) {
        return;
    }
    if (!named_in_two_bytes(lower, index, count, origin)) {
        return;
    }
    uint16_t slot = 0;
    if (fusing() && count == 1 && index <= UINT16_MAX &&
        one_operand_before(lower, KEST_OP_LOAD, &slot)) {
        take_back(lower);
        emit(lower, KEST_OP_LOADK, origin);
        emit_u16(lower, slot, origin);
        emit_u16(lower, (uint16_t)index, origin);
        return;
    }
    emit(lower, count == 1 ? KEST_OP_CONST : KEST_OP_CONST_RUN, origin);
    emit_u16(lower, (uint16_t)index, origin);
    if (count != 1) {
        emit_u16(lower, count, origin);
    }
}

// The arithmetic a cut arrives behind, when it is the instruction just before
// it. Each of the three is one byte and carries nothing after it, so it is the
// last instruction when it is the last byte -- the same thing that lets a jump
// take back the comparison before it.
static uint8_t fused_with_narrow(uint8_t arithmetic) {
    switch (arithmetic) {
    case KEST_OP_ADD_I:
        return KEST_OP_ADD_I_NARROW;
    case KEST_OP_SUB_I:
        return KEST_OP_SUB_I_NARROW;
    case KEST_OP_MUL_I:
        return KEST_OP_MUL_I_NARROW;
    default:
        return KEST_OP_NARROW;
    }
}

// The same arithmetic with a constant for its right side, and a local for its
// left or what is on the stack.
static uint8_t by_a_constant(uint8_t narrowed, bool of_a_local) {
    if (narrowed == KEST_OP_ADD_I_NARROW) {
        return of_a_local ? KEST_OP_ADD_I_NARROW_K : KEST_OP_ADD_I_NARROW_C;
    }
    if (narrowed == KEST_OP_SUB_I_NARROW) {
        return of_a_local ? KEST_OP_SUB_I_NARROW_K : KEST_OP_SUB_I_NARROW_C;
    }
    return of_a_local ? KEST_OP_MUL_I_NARROW_K : KEST_OP_MUL_I_NARROW_C;
}

// The comparison a jump reads, when the jump is the next thing after it. Every
// one of these leaves its answer on the stack for one instruction, which then
// pops it and throws it away, so the pair is one instruction and one dispatch.
// Only whole numbers and floats: they are what a loop counts with and what an
// index is.
// `a || b` asks whether the first one is true, and `!x` asks the same question
// of one thing, so both were written as `not` and then a jump that reads what
// `not` wrote. The jump asks it directly. Where a comparison has an opposite,
// asking whether one is true is asking whether the other is false: that is
// every one of whole numbers, and equal and not equal of floats. A float that
// is not a number is neither less than another nor not less, so of the other
// four `>` has a jump of its own, and the rest stay a comparison and a jump,
// but for `<` of a local and a constant (`WEIGHED`).
static uint8_t fused_with_jump(uint8_t compare, bool asking_true) {
    switch (compare) {
    case KEST_OP_LT_I:
        return asking_true ? KEST_OP_JUMP_FALSE_GE_I : KEST_OP_JUMP_FALSE_LT_I;
    case KEST_OP_LE_I:
        return asking_true ? KEST_OP_JUMP_FALSE_GT_I : KEST_OP_JUMP_FALSE_LE_I;
    case KEST_OP_GT_I:
        return asking_true ? KEST_OP_JUMP_FALSE_LE_I : KEST_OP_JUMP_FALSE_GT_I;
    case KEST_OP_GE_I:
        return asking_true ? KEST_OP_JUMP_FALSE_LT_I : KEST_OP_JUMP_FALSE_GE_I;
    case KEST_OP_EQ_I:
        return asking_true ? KEST_OP_JUMP_FALSE_NE_I : KEST_OP_JUMP_FALSE_EQ_I;
    case KEST_OP_NE_I:
        return asking_true ? KEST_OP_JUMP_FALSE_EQ_I : KEST_OP_JUMP_FALSE_NE_I;
    case KEST_OP_LT_F:
        return asking_true ? KEST_OP_JUMP_TRUE : KEST_OP_JUMP_FALSE_LT_F;
    case KEST_OP_LE_F:
        return asking_true ? KEST_OP_JUMP_TRUE : KEST_OP_JUMP_FALSE_LE_F;
    case KEST_OP_GT_F:
        return asking_true ? KEST_OP_JUMP_TRUE_GT_F : KEST_OP_JUMP_FALSE_GT_F;
    case KEST_OP_GE_F:
        return asking_true ? KEST_OP_JUMP_TRUE : KEST_OP_JUMP_FALSE_GE_F;
    case KEST_OP_EQ_F:
        return asking_true ? KEST_OP_JUMP_FALSE_NE_F : KEST_OP_JUMP_FALSE_EQ_F;
    case KEST_OP_NE_F:
        return asking_true ? KEST_OP_JUMP_FALSE_EQ_F : KEST_OP_JUMP_FALSE_NE_F;
    default:
        return asking_true ? KEST_OP_JUMP_TRUE : KEST_OP_JUMP_FALSE;
    }
}

// Which instruction compares, by what is being compared. One row an operation,
// because the question is the same four every time -- a piece of text, a float,
// an unsigned number, or the plain one -- and it was written out six times.
// `==` and `!=` over a run of slots are the exception and are answered where
// they are written: both sides are a run rather than one.
static const struct {
    uint8_t operation;
    uint8_t whole;
    uint8_t without_sign;
    uint8_t real;
    uint8_t text;
} COMPARISONS[] = {
    {KEST_IR_LT, KEST_OP_LT_I, KEST_OP_LT_U, KEST_OP_LT_F, KEST_OP_LT_T},
    {KEST_IR_LE, KEST_OP_LE_I, KEST_OP_LE_U, KEST_OP_LE_F, KEST_OP_LE_T},
    {KEST_IR_GT, KEST_OP_GT_I, KEST_OP_GT_U, KEST_OP_GT_F, KEST_OP_GT_T},
    {KEST_IR_GE, KEST_OP_GE_I, KEST_OP_GE_U, KEST_OP_GE_F, KEST_OP_GE_T},
    // Equality does not ask whether a number has a sign: the same bits are
    // the same bits either way.
    {KEST_IR_EQ, KEST_OP_EQ_I, KEST_OP_EQ_I, KEST_OP_EQ_F, KEST_OP_EQ_T},
    {KEST_IR_NE, KEST_OP_NE_I, KEST_OP_NE_I, KEST_OP_NE_F, KEST_OP_NE_T},
};

static uint8_t compares(uint16_t operation, const KestType *type) {
    bool text = type != NULL && type->tag == KEST_T_TEXT;
    bool real = kest_is_float(type);
    bool without_sign = kest_is_unsigned(type);
    for (size_t i = 0; i < sizeof(COMPARISONS) / sizeof(COMPARISONS[0]); i++) {
        if (COMPARISONS[i].operation != operation) {
            continue;
        }
        return text           ? COMPARISONS[i].text
               : real         ? COMPARISONS[i].real
               : without_sign ? COMPARISONS[i].without_sign
                              : COMPARISONS[i].whole;
    }
    return 0;
}

// The cut to a width after arithmetic, taken into the arithmetic where it
// can be. `whole` is arithmetic at the width of a slot, where there is
// nothing to cut and the cut is the operation itself, the one place its
// overflow can be seen: it is taken in whether or not the fusions are on.
static void cut_to(Lower *lower, uint16_t scalar, KestSpan span, bool whole) {
    uint8_t does = KEST_OP_NARROW;
    if ((whole || fusing()) && (scalar & KEST_NARROW_FROM_U64) == 0 &&
        lower->last_at + 1 == lower->chunk->code_count &&
        lower->last_at >= lower->pointed_at) {
        does = fused_with_narrow(lower->last_op);
        if (does != KEST_OP_NARROW) {
            take_back(lower);
            if (!fusing()) {
                emit(lower, does, span);
                emit_u16(lower, scalar, span);
                return;
            }
            // And the constant the arithmetic had for its right side, of
            // a local or of what is on the stack.
            uint16_t slot = 0;
            uint16_t which = 0;
            if (local_and_constant_before(lower, &slot, &which)) {
                if (lower->chunk->fused_slots < 2) {
                    lower->chunk->fused_slots = 2;
                }
                take_back(lower);
                emit(lower, by_a_constant(does, true), span);
                emit_u16(lower, scalar, span);
                emit_u16(lower, slot, span);
                emit_u16(lower, which, span);
                return;
            }
            if (one_operand_before(lower, KEST_OP_CONST, &which)) {
                if (lower->chunk->fused_slots < 1) {
                    lower->chunk->fused_slots = 1;
                }
                take_back(lower);
                emit(lower, by_a_constant(does, false), span);
                emit_u16(lower, scalar, span);
                emit_u16(lower, which, span);
                return;
            }
        }
    }
    if (whole && does == KEST_OP_NARROW) {
        fault(lower, span,
              "a whole number's arithmetic with nothing to ask "
              "whether it fits");
        return;
    }
    emit(lower, does, span);
    emit_u16(lower, scalar, span);
}

// The arithmetic for an operation and what it is on. Which of the three
// families it belongs to is the type's to say, which is why the body carries
// one addition and this carries three.
static uint8_t arithmetic(uint16_t operation, const KestType *type) {
    bool real = kest_is_float(type);
    bool narrow = kest_is_narrow(type);
    bool without_sign = kest_is_unsigned(type);
    switch (operation) {
    case KEST_IR_ADD:
        return real ? (narrow ? KEST_OP_ADD_F32 : KEST_OP_ADD_F)
                    : KEST_OP_ADD_I;
    case KEST_IR_SUB:
        return real ? (narrow ? KEST_OP_SUB_F32 : KEST_OP_SUB_F)
                    : KEST_OP_SUB_I;
    case KEST_IR_MUL:
        return real ? (narrow ? KEST_OP_MUL_F32 : KEST_OP_MUL_F)
                    : KEST_OP_MUL_I;
    case KEST_IR_DIV:
        return real ? (narrow ? KEST_OP_DIV_F32 : KEST_OP_DIV_F)
                    : (without_sign ? KEST_OP_DIV_U : KEST_OP_DIV_I);
    case KEST_IR_MOD:
        return real ? (narrow ? KEST_OP_MOD_F32 : KEST_OP_MOD_F)
                    : (without_sign ? KEST_OP_MOD_U : KEST_OP_MOD_I);
    case KEST_IR_NEG:
        return real ? (narrow ? KEST_OP_NEG_F32 : KEST_OP_NEG_F)
                    : KEST_OP_NEG_I;
    case KEST_IR_AND:
        return KEST_OP_AND_I;
    case KEST_IR_OR:
        return KEST_OP_OR_I;
    case KEST_IR_XOR:
        return KEST_OP_XOR_I;
    case KEST_IR_FLIP:
        return KEST_OP_NOT_I;
    case KEST_IR_SHL:
        return KEST_OP_SHL;
    case KEST_IR_SHR:
        return without_sign ? KEST_OP_SHR_U : KEST_OP_SHR_I;
    default:
        return 0;
    }
}

// What a value of this type is written as. A number knows its own width and
// whether it has a sign, so the operation says "the text of this" and the type
// says which.
static uint8_t writes_text(const KestType *type) {
    if (type == NULL) {
        return KEST_OP_TEXT_I;
    }
    if (type->tag == KEST_T_FLAGS) {
        return KEST_OP_TEXT_FLAGS;
    }
    if (type->tag == KEST_T_ENUM || type->tag == KEST_T_OPTIONAL ||
        type->tag == KEST_T_STRUCT || type->tag == KEST_T_FIXED) {
        return KEST_OP_TEXT_VALUE;
    }
    if (type->tag == KEST_T_FLOAT) {
        return kest_is_narrow(type) ? KEST_OP_TEXT_F32 : KEST_OP_TEXT_F;
    }
    if (type->tag == KEST_T_BOOL) {
        return KEST_OP_TEXT_B;
    }
    return kest_is_unsigned(type) ? KEST_OP_TEXT_U : KEST_OP_TEXT_I;
}

// A branch whose landing place has not been written yet. Where the two bytes
// are is kept beside which operation they lead to, and both are filled in when
// the body is finished.
static void waits_for(Lower *lower, uint32_t target, KestSpan origin) {
    emit_u16(lower, 0, origin);
    if (lower->out_of_memory) {
        return;
    }
    // More of them than the body has operations, where bodies are carried into
    // it: each answer a carried one gives leads to where it ends.
    if (lower->wait_count == lower->wait_room) {
        uint32_t room = kest_more(lower->wait_room, 16, UINT32_MAX);
        uint32_t *waiting =
            room == 0 ? NULL : KEST_ARENA_ARRAY(lower->arena, uint32_t, room);
        uint32_t *leads_to =
            room == 0 ? NULL : KEST_ARENA_ARRAY(lower->arena, uint32_t, room);
        if (waiting == NULL || leads_to == NULL) {
            lower->out_of_memory = true;
            return;
        }
        if (lower->wait_count > 0) {
            memcpy(waiting, lower->waiting,
                   sizeof(uint32_t) * lower->wait_count);
            memcpy(leads_to, lower->leads_to,
                   sizeof(uint32_t) * lower->wait_count);
        }
        lower->waiting = waiting;
        lower->leads_to = leads_to;
        lower->wait_room = room;
    }
    count_owed(lower);
    if (!lower->carrying && lower->passes) {
        brings(lower, target, lower->passing);
    }
    lower->waiting[lower->wait_count] = lower->chunk->code_count - 2;
    lower->leads_to[lower->wait_count] = target;
    lower->wait_count++;
}

// A branch back to something already written, which is a distance rather than
// a place to fill in.
static void reaches_back(Lower *lower, uint32_t target, uint32_t after,
                         KestSpan origin) {
    uint32_t distance = lower->chunk->code_count + after - lower->at[target];
    if (distance > MAX_REACH) {
        refuse(lower, origin, "K0503",
               "this loop is %u bytes of code, and a loop reaches back %u",
               distance, (uint32_t)MAX_REACH);
        distance = 0;
    }
    emit_u16(lower, (uint16_t)distance, origin);
}

static void fill_in_branches(Lower *lower) {
    if (lower->out_of_memory) {
        return;
    }
    for (uint32_t i = 0; i < lower->wait_count; i++) {
        uint32_t placeholder = lower->waiting[i];
        uint32_t lands = lower->at[lower->leads_to[i]];
        uint32_t distance = lands - placeholder - 2;
        if (distance > MAX_REACH) {
            refuse(lower, lower->body->declared, "K0503",
                   "this jumps %u bytes of code, and a jump reaches %u",
                   distance, (uint32_t)MAX_REACH);
            continue;
        }
        lower->chunk->code[placeholder] = (uint8_t)(distance & 0xff);
        lower->chunk->code[placeholder + 1] = (uint8_t)(distance >> 8);
    }
}

// The branch a comparison or a `not` just before it is taken into. Twice at
// most: the jump takes back the `not` before it, and then the comparison that
// `not` was turning round. Both are one byte and both came through `emit`,
// which is what makes "the last instruction" a thing that can be known rather
// than guessed at from the bytes.
static uint8_t asks(Lower *lower, bool when_true) {
    uint8_t op = when_true ? KEST_OP_JUMP_TRUE : KEST_OP_JUMP_FALSE;
    for (uint32_t round = 0; fusing() && round < 2; round++) {
        // Only while the branch is still a plain one: one that has already
        // taken a comparison into itself is not looking for another.
        if ((op != KEST_OP_JUMP_FALSE && op != KEST_OP_JUMP_TRUE) ||
            lower->last_at + 1 != lower->chunk->code_count ||
            lower->last_at < lower->pointed_at) {
            break;
        }
        bool asking_true = op == KEST_OP_JUMP_TRUE;
        uint8_t fused =
            lower->last_op == KEST_OP_NOT
                ? (asking_true ? KEST_OP_JUMP_FALSE : KEST_OP_JUMP_TRUE)
                : fused_with_jump(lower->last_op, asking_true);
        if (fused == op) {
            break;
        }
        take_back(lower);
        op = fused;
    }
    return op;
}

// The jump a comparison was taken into, and the two it can become when what
// is before it is a `load.k` or a `const` nothing points between: a local
// weighed against a constant, or what is on the stack. One row a comparison;
// a float one has the first and not the second. The last is a comparison of
// floats a jump on true reads, which is not taken into the jump alone.
static const struct {
    uint8_t jump;
    uint8_t local;
    uint8_t top;
    // And weighing an element a run and an index read where they are, when
    // what is before the constant is that read.
    uint8_t element;
} WEIGHED[] = {
    {KEST_OP_JUMP_FALSE_LT_I, KEST_OP_JUMP_FALSE_LT_K, KEST_OP_JUMP_FALSE_LT_C,
     0},
    {KEST_OP_JUMP_FALSE_LE_I, KEST_OP_JUMP_FALSE_LE_K, KEST_OP_JUMP_FALSE_LE_C,
     KEST_OP_JUMP_FALSE_LE_E},
    {KEST_OP_JUMP_FALSE_GT_I, KEST_OP_JUMP_FALSE_GT_K, KEST_OP_JUMP_FALSE_GT_C,
     KEST_OP_JUMP_FALSE_GT_E},
    {KEST_OP_JUMP_FALSE_GE_I, KEST_OP_JUMP_FALSE_GE_K, KEST_OP_JUMP_FALSE_GE_C,
     0},
    {KEST_OP_JUMP_FALSE_EQ_I, KEST_OP_JUMP_FALSE_EQ_K, KEST_OP_JUMP_FALSE_EQ_C,
     KEST_OP_JUMP_FALSE_EQ_E},
    {KEST_OP_JUMP_FALSE_NE_I, KEST_OP_JUMP_FALSE_NE_K, KEST_OP_JUMP_FALSE_NE_C,
     KEST_OP_JUMP_FALSE_NE_E},
    {KEST_OP_JUMP_FALSE_LT_F, KEST_OP_JUMP_FALSE_LT_FK, 0, 0},
    {KEST_OP_JUMP_FALSE_LE_F, KEST_OP_JUMP_FALSE_LE_FK, 0, 0},
    {KEST_OP_JUMP_FALSE_GT_F, KEST_OP_JUMP_FALSE_GT_FK, 0, 0},
    {KEST_OP_JUMP_FALSE_GE_F, KEST_OP_JUMP_FALSE_GE_FK, 0, 0},
    {KEST_OP_JUMP_FALSE_EQ_F, KEST_OP_JUMP_FALSE_EQ_FK, 0, 0},
    {KEST_OP_JUMP_FALSE_NE_F, KEST_OP_JUMP_FALSE_NE_FK, 0, 0},
    {KEST_OP_LT_F, KEST_OP_JUMP_TRUE_LT_FK, 0, 0},
};

static uint8_t weighed(uint8_t jump, bool against_local) {
    for (size_t i = 0; i < sizeof(WEIGHED) / sizeof(WEIGHED[0]); i++) {
        if (WEIGHED[i].jump == jump) {
            return against_local ? WEIGHED[i].local : WEIGHED[i].top;
        }
    }
    return 0;
}

static uint8_t weighed_element(uint8_t jump) {
    for (size_t i = 0; i < sizeof(WEIGHED) / sizeof(WEIGHED[0]); i++) {
        if (WEIGHED[i].jump == jump) {
            return WEIGHED[i].element;
        }
    }
    return 0;
}

// What the element read just written reads, when the last thing written was
// an `index.ll` nothing points between: the run, the index and the layout.
static bool element_before(const Lower *lower, uint16_t *holds, uint16_t *at,
                           uint16_t *layout) {
    if (!reads_element(lower->last_op) || lower->last_at < lower->pointed_at ||
        lower->last_at + 7 != lower->chunk->code_count) {
        return false;
    }
    const uint8_t *code = lower->chunk->code + lower->last_at;
    *holds = (uint16_t)(code[1] | ((uint16_t)code[2] << 8));
    *at = (uint16_t)(code[3] | ((uint16_t)code[4] << 8));
    *layout = (uint16_t)(code[5] | ((uint16_t)code[6] << 8));
    return true;
}

static bool local_and_constant_before(const Lower *lower, uint16_t *slot,
                                      uint16_t *which) {
    if (lower->last_op != KEST_OP_LOADK || lower->last_at < lower->pointed_at ||
        lower->last_at + 5 != lower->chunk->code_count) {
        return false;
    }
    const uint8_t *at = lower->chunk->code + lower->last_at;
    *slot = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
    *which = (uint16_t)(at[3] | ((uint16_t)at[4] << 8));
    return true;
}

// A small body carried to where it is called rather than called: its
// instructions written into the caller with its slots moved above the
// caller's own and its constants added to the caller's, the arguments stored
// into those slots where a call would have handed them over, and every
// `return` a jump to the end, which is the same three bytes -- so the jumps
// inside it land where they landed. What `rules` measured by writing three of
// them out by hand was 8.8 per cent.
//
// What a carried body may hold is what cannot loop or call: arithmetic,
// comparisons, constants, locals and jumps forward. Nothing in one spends a
// step of a budget, so what a budget bounds is what it bounded less the
// calls. Everything else is the kind of operand a call site cannot know how
// to move, and a body with one in it is called as it always was.
//
// Some of it can stop the program: a whole number that does not fit where
// it is cut. Where one of those is carried, the body it is written into
// keeps where, and a stop inside it is said the way the call would have said
// it -- in the carried body's own words and place, with the call as one more
// place on the way in -- so what a program prints does not depend on whether
// a body was carried. `rules` and `agents` call five small bodies that work
// a number out of a case's payload, and calling rather than carrying them
// was eight per cent of what each runs.
// A distance is how far forward a jump lands, counted from the end of the
// jump, which is the one number the carrying can change: what a body ends
// with is left out of it.
typedef enum { NO_OPERAND, A_SLOT, A_CONSTANT, A_NUMBER, A_DISTANCE } Operand;

static const struct {
    uint8_t op;
    Operand operands[3];
} CARRIED[] = {
    {KEST_OP_CONST, {A_CONSTANT}},
    {KEST_OP_WRAP, {A_NUMBER}},
    {KEST_OP_NARROW, {A_NUMBER}},
    {KEST_OP_ADD_I_NARROW, {A_NUMBER}},
    {KEST_OP_SUB_I_NARROW, {A_NUMBER}},
    {KEST_OP_MUL_I_NARROW, {A_NUMBER}},
    {KEST_OP_NEG_I_NARROW, {A_NUMBER}},
    {KEST_OP_ADD_I_NARROW_TO, {A_NUMBER, A_SLOT}},
    {KEST_OP_SUB_I_NARROW_TO, {A_NUMBER, A_SLOT}},
    {KEST_OP_ADD_I_NARROW_C, {A_NUMBER, A_CONSTANT}},
    {KEST_OP_SUB_I_NARROW_C, {A_NUMBER, A_CONSTANT}},
    {KEST_OP_MUL_I_NARROW_C, {A_NUMBER, A_CONSTANT}},
    {KEST_OP_ADD_I_NARROW_K, {A_NUMBER, A_SLOT, A_CONSTANT}},
    {KEST_OP_SUB_I_NARROW_K, {A_NUMBER, A_SLOT, A_CONSTANT}},
    {KEST_OP_MUL_I_NARROW_K, {A_NUMBER, A_SLOT, A_CONSTANT}},
    {KEST_OP_ADD_K_SELF, {A_NUMBER, A_SLOT, A_CONSTANT}},
    {KEST_OP_SUB_K_SELF, {A_NUMBER, A_SLOT, A_CONSTANT}},
    {KEST_OP_CONST_RUN, {A_CONSTANT, A_NUMBER}},
    {KEST_OP_LOAD, {A_SLOT}},
    {KEST_OP_STORE, {A_SLOT}},
    {KEST_OP_LOADN, {A_SLOT, A_NUMBER}},
    {KEST_OP_STOREN, {A_SLOT, A_NUMBER}},
    {KEST_OP_LOAD2, {A_SLOT, A_SLOT}},
    {KEST_OP_LOADK, {A_SLOT, A_CONSTANT}},
    {KEST_OP_STORE_K, {A_SLOT, A_CONSTANT}},
    {KEST_OP_ADD_F_TO, {A_SLOT}},
    {KEST_OP_ADD_F_LL, {A_SLOT, A_SLOT, A_SLOT}},
    {KEST_OP_SUB_F_LL, {A_SLOT, A_SLOT, A_SLOT}},
    {KEST_OP_MUL_F_LL, {A_SLOT, A_SLOT}},
    {KEST_OP_MOVE, {A_SLOT, A_SLOT}},
    {KEST_OP_SUB_F_TO, {A_SLOT}},
    {KEST_OP_ADD_F_SELF, {A_SLOT}},
    {KEST_OP_SUB_F_SELF, {A_SLOT}},
    {KEST_OP_ADD_MUL_F_SELF, {A_SLOT}},
    {KEST_OP_SUB_MUL_F_SELF, {A_SLOT}},
    {KEST_OP_ADD_F32_SELF, {A_SLOT}},
    {KEST_OP_SUB_F32_SELF, {A_SLOT}},
    {KEST_OP_ADD_MUL_F32_SELF, {A_SLOT}},
    {KEST_OP_SUB_MUL_F32_SELF, {A_SLOT}},
    {KEST_OP_ROTATE, {A_NUMBER}},
    {KEST_OP_POPN, {A_NUMBER}},
    {KEST_OP_WEIGH, {A_NUMBER}},
    {KEST_OP_POP, {NO_OPERAND}},
    {KEST_OP_TRUE, {NO_OPERAND}},
    {KEST_OP_FALSE, {NO_OPERAND}},
    {KEST_OP_ADD_I, {NO_OPERAND}},
    {KEST_OP_SUB_I, {NO_OPERAND}},
    {KEST_OP_MUL_I, {NO_OPERAND}},
    {KEST_OP_NEG_I, {NO_OPERAND}},
    {KEST_OP_AND_I, {NO_OPERAND}},
    {KEST_OP_OR_I, {NO_OPERAND}},
    {KEST_OP_XOR_I, {NO_OPERAND}},
    {KEST_OP_NOT_I, {NO_OPERAND}},
    {KEST_OP_NOT, {NO_OPERAND}},
    {KEST_OP_I2F, {NO_OPERAND}},
    {KEST_OP_U2F, {NO_OPERAND}},
    {KEST_OP_F2I, {A_NUMBER}},
    {KEST_OP_TO_F32, {NO_OPERAND}},
    {KEST_OP_I2F32, {A_NUMBER}},
    {KEST_OP_FLOAT_BITS, {A_NUMBER}},
    {KEST_OP_BITS_F32, {NO_OPERAND}},
    {KEST_OP_ADD_F, {NO_OPERAND}},
    {KEST_OP_SUB_F, {NO_OPERAND}},
    {KEST_OP_MUL_F, {NO_OPERAND}},
    {KEST_OP_DIV_F, {NO_OPERAND}},
    {KEST_OP_NEG_F, {NO_OPERAND}},
    {KEST_OP_ADD_F32, {NO_OPERAND}},
    {KEST_OP_SUB_F32, {NO_OPERAND}},
    {KEST_OP_MUL_F32, {NO_OPERAND}},
    {KEST_OP_DIV_F32, {NO_OPERAND}},
    {KEST_OP_NEG_F32, {NO_OPERAND}},
    {KEST_OP_SIN_F, {NO_OPERAND}},
    {KEST_OP_COS_F, {NO_OPERAND}},
    {KEST_OP_EXACT_F, {A_NUMBER}},
    {KEST_OP_LT_I, {NO_OPERAND}},
    {KEST_OP_LE_I, {NO_OPERAND}},
    {KEST_OP_GT_I, {NO_OPERAND}},
    {KEST_OP_GE_I, {NO_OPERAND}},
    {KEST_OP_LT_U, {NO_OPERAND}},
    {KEST_OP_LE_U, {NO_OPERAND}},
    {KEST_OP_GT_U, {NO_OPERAND}},
    {KEST_OP_GE_U, {NO_OPERAND}},
    {KEST_OP_LT_F, {NO_OPERAND}},
    {KEST_OP_LE_F, {NO_OPERAND}},
    {KEST_OP_GT_F, {NO_OPERAND}},
    {KEST_OP_GE_F, {NO_OPERAND}},
    {KEST_OP_EQ_I, {NO_OPERAND}},
    {KEST_OP_NE_I, {NO_OPERAND}},
    {KEST_OP_EQ_F, {NO_OPERAND}},
    {KEST_OP_NE_F, {NO_OPERAND}},
    // Forward jumps carry a distance, which is the same inside the caller as
    // inside the body because the body is written whole and in order.
    {KEST_OP_JUMP, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE, {A_DISTANCE}},
    {KEST_OP_JUMP_TRUE, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LT_I, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LE_I, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GT_I, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GE_I, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_EQ_I, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_NE_I, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LT_F, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LE_F, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GT_F, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GE_F, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_EQ_F, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_NE_F, {A_DISTANCE}},
    {KEST_OP_JUMP_TRUE_GT_F, {A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LT_K, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LE_K, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GT_K, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GE_K, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_EQ_K, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_NE_K, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LT_LL, {A_SLOT, A_SLOT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LE_LL, {A_SLOT, A_SLOT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LT_C, {A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LE_C, {A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GT_C, {A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GE_C, {A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_EQ_C, {A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_NE_C, {A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LT_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_LE_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GT_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_GE_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_EQ_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_FALSE_NE_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_JUMP_TRUE_LT_FK, {A_SLOT, A_CONSTANT, A_DISTANCE}},
    {KEST_OP_EQ_T, {NO_OPERAND}},
    {KEST_OP_NE_T, {NO_OPERAND}},
    {KEST_OP_LT_T, {NO_OPERAND}},
    {KEST_OP_LE_T, {NO_OPERAND}},
    {KEST_OP_GT_T, {NO_OPERAND}},
    {KEST_OP_GE_T, {NO_OPERAND}},
    // Carried as a jump to the end, which is the one thing about it that
    // changes.
    {KEST_OP_RETURN, {A_DISTANCE}},
};

// Which of those can stop the program: every one that cuts a whole number
// and asks whether it fit.
static const uint8_t STOPS[] = {
    KEST_OP_NARROW,
    KEST_OP_ADD_I_NARROW,
    KEST_OP_SUB_I_NARROW,
    KEST_OP_MUL_I_NARROW,
    KEST_OP_NEG_I_NARROW,
    KEST_OP_ADD_I_NARROW_TO,
    KEST_OP_SUB_I_NARROW_TO,
    KEST_OP_ADD_I_NARROW_C,
    KEST_OP_SUB_I_NARROW_C,
    KEST_OP_MUL_I_NARROW_C,
    KEST_OP_ADD_I_NARROW_K,
    KEST_OP_SUB_I_NARROW_K,
    KEST_OP_MUL_I_NARROW_K,
    KEST_OP_ADD_K_SELF,
    KEST_OP_SUB_K_SELF,
    // The two pieces are read against the budget a run was given.
    KEST_OP_EQ_T,
    KEST_OP_NE_T,
    KEST_OP_LT_T,
    KEST_OP_LE_T,
    KEST_OP_GT_T,
    KEST_OP_GE_T,
};

static bool among(const uint8_t *ops, size_t count, uint8_t op) {
    for (size_t i = 0; i < count; i++) {
        if (ops[i] == op) {
            return true;
        }
    }
    return false;
}

// The operands of one of those, or NULL for an instruction a body carrying it
// could not be moved with.
static const Operand *carried_operands(const Lower *lower, uint8_t op) {
    uint8_t row = lower->carried_row[op];
    return row == 0 ? NULL : CARRIED[row - 1].operands;
}

// The most bytes of code a carried body may be. A body is carried to every
// place it is called from, so what a program grows by is this times the
// calls; what a call costs is paid once a call whatever the body's size, so
// past a few dozen instructions there is nothing left to buy. A
// rule deciding between five states is forty instructions in 185 bytes, and
// carried it is eight per cent of `bench/control`, so the few dozen is forty
// or so rather than thirty.
#define MOST_CARRIED 256

KestAnswered kest_lower_answers(const KestModule *module, uint32_t index) {
    static const struct {
        const char *name;
        KestAnswered answered;
    } ANSWERED[] = {
        {"std.math.sqrt#f64", {KEST_OP_EXACT_F, KEST_EXACT_ROOT, false}},
        {"std.math.sqrt#f32", {KEST_OP_EXACT_F, KEST_EXACT_ROOT, true}},
        {"std.math.floor#f64", {KEST_OP_EXACT_F, KEST_EXACT_FLOOR, false}},
        {"std.math.floor#f32", {KEST_OP_EXACT_F, KEST_EXACT_FLOOR, true}},
        {"std.math.ceil#f64", {KEST_OP_EXACT_F, KEST_EXACT_CEIL, false}},
        {"std.math.ceil#f32", {KEST_OP_EXACT_F, KEST_EXACT_CEIL, true}},
        {"std.fdlibm.sqrt#f64", {KEST_OP_EXACT_F, KEST_EXACT_ROOT, false}},
        {"std.fdlibm.floor#f64", {KEST_OP_EXACT_F, KEST_EXACT_FLOOR, false}},
        {"std.math.sin#f64", {KEST_OP_SIN_F, 0, false}},
        {"std.math.cos#f64", {KEST_OP_COS_F, 0, false}},
        {"std.fdlibm.sin#f64", {KEST_OP_SIN_F, 0, false}},
        {"std.fdlibm.cos#f64", {KEST_OP_COS_F, 0, false}},
    };
    const KestAnswered called = {0, 0, false};
    if (!fusing() || module == NULL || module->carrying_off ||
        index >= module->count) {
        return called;
    }
    const char *name = module->functions[index]->name;
    if (strncmp(name, "std.", 4) != 0) {
        return called;
    }
    for (size_t i = 0; i < sizeof ANSWERED / sizeof ANSWERED[0]; i++) {
        if (strcmp(name, ANSWERED[i].name) == 0) {
            return ANSWERED[i].answered;
        }
    }
    return called;
}

static bool has_enum(const Enums *held, const KestType *type) {
    for (uint32_t i = 0; i < held->count; i++) {
        if (held->types[i] == type) {
            return true;
        }
    }
    return false;
}

// Adds an enum, those its cases carry and those a run of slots of a type has in
// it. What is in an array or a store is counted where it is read.
static void enums_in(Enums *held, const KestType *type) {
    if (type == NULL || held->count > KEST_MOST_ENUMS) {
        return;
    }
    if (type->tag == KEST_T_STRUCT) {
        for (uint32_t m = 0; m < type->member_count; m++) {
            enums_in(held, type->members[m].type);
        }
    } else if (type->tag == KEST_T_FIXED || type->tag == KEST_T_OPTIONAL) {
        enums_in(held, type->element);
    } else if (type->tag == KEST_T_ENUM && !has_enum(held, type)) {
        held->types[held->count++] = type;
        for (uint32_t c = 0; c < type->case_count; c++) {
            for (uint32_t p = 0; p < type->cases[c].payload_count; p++) {
                enums_in(held, type->cases[c].payload[p]);
            }
        }
    }
}

// Begins to count them, where the program has more than one body may.
static void begin_enums(Lower *lower) {
    uint32_t enums = 0;
    for (uint32_t i = 0; i < lower->program->type_count; i++) {
        enums += lower->program->types[i]->tag == KEST_T_ENUM ? 1u : 0u;
    }
    if (enums <= KEST_MOST_ENUMS) {
        return;
    }
    lower->own.types = KEST_ARENA_ARRAY(lower->module->arena, const KestType *,
                                        KEST_MOST_ENUMS + 1u);
    lower->counting = lower->own.types != NULL;
    lower->out_of_memory = lower->out_of_memory || !lower->counting;
}

// Counts those of a body before it is written.
static void enums_of(Lower *lower, const KestIrBody *body) {
    lower->own.count = 0;
    const KestType *last = NULL;
    for (uint32_t v = 0; v < body->value_count; v++) {
        if (body->values[v].type != last) {
            last = body->values[v].type;
            enums_in(&lower->own, last);
        }
    }
    for (uint32_t n = 0; n < body->name_count; n++) {
        enums_in(&lower->own, body->names[n].type);
    }
}

// Keeps them for the bodies that this one is carried to. One with too many to
// be carried anywhere says so by its count alone.
static void keep_enums(Lower *lower) {
    if (lower->next > lower->enums_room) {
        // More functions than there are now may come while bodies are read.
        uint32_t room = lower->module->count > lower->next
                            ? lower->module->count
                            : lower->next * 2u;
        Enums *grown = KEST_ARENA_ARRAY(lower->module->arena, Enums, room);
        if (grown == NULL) {
            lower->out_of_memory = true;
            return;
        }
        memset(grown, 0, sizeof *grown * room);
        if (lower->enums_room > 0) {
            memcpy(grown, lower->enums, sizeof *grown * lower->enums_room);
        }
        lower->enums = grown;
        lower->enums_room = room;
    }
    Enums *kept = &lower->enums[lower->next - 1];
    kept->count = lower->own.count;
    if (kept->count == 0 || kept->count > KEST_MOST_ENUMS) {
        return;
    }
    kept->types =
        KEST_ARENA_ARRAY(lower->module->arena, const KestType *, kept->count);
    if (kept->types == NULL) {
        lower->out_of_memory = true;
        return;
    }
    memcpy(kept->types, lower->own.types, sizeof *kept->types * kept->count);
}

// Whether the values of both bodies are of no more enum types than one may be.
static bool enums_fit(const Lower *lower, const Enums *callee) {
    uint32_t both = lower->own.count;
    if (callee->count > KEST_MOST_ENUMS) {
        return false;
    }
    for (uint32_t i = 0; i < callee->count; i++) {
        both += has_enum(&lower->own, callee->types[i]) ? 0u : 1u;
    }
    return callee->count == 0 || both <= KEST_MOST_ENUMS;
}

// Whether the function at `index` may be carried to a call of it from the
// body being written: written already, by the same file, small, and made of
// nothing but what `CARRIED` names.
static uint16_t operand_at(const uint8_t *code, uint32_t at);

static bool may_carry(const Lower *lower, uint16_t index) {
    if (!fusing() || lower->module->carrying_off || index >= lower->next - 1 ||
        index >= lower->module->count) {
        return false;
    }
    const KestChunk *callee = lower->module->functions[index];
    if (callee == NULL || callee->native != NULL || callee->code_count == 0 ||
        callee->code_count > MOST_CARRIED ||
        callee->source != lower->chunk->source || callee->origin_count == 0) {
        return false;
    }
    // Nor one that something which can stop the program was carried into:
    // a stop there would be two calls deep in a body that stands for one,
    // and what is kept says one.
    if (callee->stopping_count > 0) {
        return false;
    }
    // Nor one whose values would take this body's past what an instruction
    // names: it is called instead, which is the same answer.
    if (lower->chunk->constant_count + callee->constant_count >
        KEST_MOST_CONSTANTS) {
        return false;
    }
    if (lower->counting && !enums_fit(lower, &lower->enums[index])) {
        return false;
    }
    // Nor one whose slots or stack, above this body's own, would take the
    // frame past what a chunk counts in two bytes: the sum was cut to them,
    // and a body that fits was refused for naming slots past a frame it had
    // been given too few of.
    if ((uint32_t)lower->body->slot_count + callee->slot_count > UINT16_MAX ||
        (uint32_t)lower->body->stack_needed + callee->stack_needed >
            UINT16_MAX) {
        return false;
    }
    uint32_t weighs = 0;
    for (uint32_t at = 0; at < callee->code_count;) {
        const Operand *operands = carried_operands(lower, callee->code[at]);
        if (operands == NULL) {
            return false;
        }
        // Nor one that weighs more than a part of what may be owed, since it
        // is written in one piece.
        weighs += kest_op_weight(lower->module, callee, at);
        if (weighs > KEST_MOST_OWED / 3) {
            return false;
        }
        // And the row held to the instruction's own width, so that a row
        // written wrong is a body called as it always was rather than one
        // carried a byte out: `f2i` was written with no operand the first
        // time, and the body it was in answered another case.
        uint32_t said = 1;
        for (int o = 0; o < 3 && operands[o] != NO_OPERAND; o++) {
            said += 2;
        }
        if (said != kest_op_wide(callee->code[at])) {
            return false;
        }
        at += said;
    }
    // And every jump in it landing where an instruction starts. A carried
    // body is laid out again before it is written, and where a jump
    // lands is found by where its instruction moved to: one landing inside an
    // instruction lands nowhere that moved, and was carried as a jump off the
    // end of the code rather than the body run as the machine would run it.
    // Nothing this compiler writes lands inside an instruction; a fold that
    // took one back across a landing would, and the machine is what says so.
    bool starts[MOST_CARRIED + 1] = {false};
    for (uint32_t at = 0; at < callee->code_count;
         at += kest_op_wide(callee->code[at])) {
        starts[at] = true;
    }
    starts[callee->code_count] = true;
    for (uint32_t at = 0; at < callee->code_count;) {
        const Operand *operands = carried_operands(lower, callee->code[at]);
        uint32_t wide = kest_op_wide(callee->code[at]);
        uint32_t read = at + 1;
        for (int o = 0; o < 3 && operands[o] != NO_OPERAND; o++) {
            uint32_t lands = at + wide + operand_at(callee->code, read);
            if (operands[o] == A_DISTANCE &&
                callee->code[at] != KEST_OP_RETURN &&
                (lands > callee->code_count || !starts[lands])) {
                return false;
            }
            read += 2;
        }
        at += wide;
    }
    return true;
}

static uint16_t operand_at(const uint8_t *code, uint32_t at) {
    return (uint16_t)(code[at] | ((uint16_t)code[at + 1] << 8));
}

// Whether an instruction a body may be carried with writes a slot it names.
static bool writes_a_slot(uint8_t op) {
    switch (op) {
    case KEST_OP_STORE:
    case KEST_OP_STOREN:
    case KEST_OP_STORE_K:
    case KEST_OP_ADD_K_SELF:
    case KEST_OP_SUB_K_SELF:
    case KEST_OP_ADD_I_NARROW_TO:
    case KEST_OP_SUB_I_NARROW_TO:
    case KEST_OP_ADD_F_TO:
    case KEST_OP_SUB_F_TO:
    case KEST_OP_ADD_F_LL:
    case KEST_OP_SUB_F_LL:
    case KEST_OP_ADD_F_SELF:
    case KEST_OP_SUB_F_SELF:
    case KEST_OP_ADD_MUL_F_SELF:
    case KEST_OP_SUB_MUL_F_SELF:
    case KEST_OP_ADD_F32_SELF:
    case KEST_OP_SUB_F32_SELF:
    case KEST_OP_ADD_MUL_F32_SELF:
    case KEST_OP_SUB_MUL_F32_SELF:
    case KEST_OP_MOVE:
        return true;
    default:
        return false;
    }
}

// Whether a carried body writes any of its parameters. One that does not can
// read them where the caller's locals are, which is what a call that pushed
// them out of a local and a carry that stored them back into a slot was two
// copies of the same thing for.
static bool writes_a_parameter(const Lower *lower, const KestChunk *callee) {
    for (uint32_t at = 0; at < callee->code_count;) {
        uint8_t op = callee->code[at];
        const Operand *operands = carried_operands(lower, op);
        bool writes = writes_a_slot(op);
        // Of a move's two slots the first is the one written.
        int most = op == KEST_OP_MOVE ? 1 : 3;
        uint32_t read = at + 1;
        for (int o = 0; writes && o < most && operands[o] != NO_OPERAND; o++) {
            if (operands[o] == A_SLOT &&
                operand_at(callee->code, read) < callee->param_slots) {
                return true;
            }
            read += 2;
        }
        at += kest_op_wide(op);
    }
    return false;
}

// The caller's slots the last of the arguments were just loaded out of, one a
// parameter slot, when the last thing written was one load of them nothing
// points between. Answers how many, or nought: a call `f(xs[i], dt)` loads
// `dt` last, and the body can read it where it is while `xs[i]` is stored.
#define MOST_ALIASED 16
static uint16_t loaded_just_now(const Lower *lower, uint16_t wanted,
                                uint16_t from[MOST_ALIASED]) {
    if (wanted == 0 || lower->last_at < lower->pointed_at) {
        return 0;
    }
    const uint8_t *at = lower->chunk->code + lower->last_at;
    uint32_t wide = lower->chunk->code_count - lower->last_at;
    if (lower->last_op == KEST_OP_LOAD && wide == 3) {
        from[0] = operand_at(at, 1);
        return 1;
    }
    if (lower->last_op == KEST_OP_LOADN && wide == 5 &&
        operand_at(at, 3) <= wanted && operand_at(at, 3) <= MOST_ALIASED) {
        uint16_t many = operand_at(at, 3);
        for (uint16_t i = 0; i < many; i++) {
            from[i] = (uint16_t)(operand_at(at, 1) + i);
        }
        return many;
    }
    if (lower->last_op == KEST_OP_LOAD2 && wide == 5 && wanted >= 2) {
        from[0] = operand_at(at, 1);
        from[1] = operand_at(at, 3);
        return 2;
    }
    return 0;
}

// Where a carried body's slot is in its caller: the parameters stored before
// the base, the ones read where the caller has them in `from`, and the body's
// other slots after the stored ones.
static uint16_t carried_slot(uint16_t value, uint16_t stored, uint16_t aliased,
                             const uint16_t *from, uint16_t base) {
    return value < stored             ? (uint16_t)(value + base)
           : value < stored + aliased ? from[value - stored]
                                      : (uint16_t)(value - aliased + base);
}

// Whether every run of slots the body reads or writes as one is still one run
// where the slots land. A parameter read where the caller has it is wherever
// the caller had it, and `load.n` over two of them reads the two slots after
// the first: a body with such a run is carried with its arguments stored.
static bool runs_hold(const KestChunk *callee, uint16_t stored,
                      uint16_t aliased, const uint16_t *from, uint16_t base) {
    for (uint32_t at = 0; at < callee->code_count;) {
        uint8_t op = callee->code[at];
        if (op == KEST_OP_LOADN || op == KEST_OP_STOREN) {
            uint16_t first = operand_at(callee->code, at + 1);
            uint16_t many = operand_at(callee->code, at + 3);
            uint16_t landed = carried_slot(first, stored, aliased, from, base);
            for (uint16_t i = 1; i < many; i++) {
                if (carried_slot((uint16_t)(first + i), stored, aliased, from,
                                 base) != landed + i) {
                    return false;
                }
            }
        }
        at += kest_op_wide(op);
    }
    return true;
}

// Whether the operation at `at` writes what is on the stack into one slot,
// and which. A carried body whose answer goes there writes a constant it
// answers with there itself.
static bool puts_one_slot(const KestIrBody *body, uint32_t at, uint16_t *slot) {
    if (at >= body->op_count || body->ops[at].kind != KEST_IR_PUT ||
        body->ops[at].place == KEST_IR_NO_PLACE) {
        return false;
    }
    const KestIrPlace *place = &body->places[body->ops[at].place];
    if (place->kind != KEST_IR_PLACE_SLOT || place->slots != 1) {
        return false;
    }
    *slot = place->slot;
    return true;
}

// Where a carried body that can stop the program was written into this one.
static void keep_stopping(Lower *lower, uint32_t from, uint16_t index,
                          KestSpan call) {
    KestChunk *into = lower->chunk;
    if (into->stopping_count == into->stopping_room) {
        uint32_t room = kest_more(into->stopping_room, 4, UINT32_MAX);
        KestCarriedRange *grown =
            room == 0 ? NULL
                      : KEST_ARENA_ARRAY(lower->module->arena, KestCarriedRange,
                                         room);
        if (grown == NULL) {
            lower->out_of_memory = true;
            return;
        }
        for (uint32_t i = 0; i < into->stopping_count; i++) {
            grown[i] = into->stopping[i];
        }
        into->stopping = grown;
        into->stopping_room = room;
    }
    KestCarriedRange *kept = &into->stopping[into->stopping_count++];
    kept->from = from;
    kept->to = into->code_count;
    kept->at = call.offset;
    kept->callee = index;
}

// How far into a carried body the loads go that put every argument on the
// stack in the order the caller pushed them, where nothing after them reads or
// writes a parameter: nought for a body that starts any other way. The caller
// left the arguments there, so storing them for the body to load again was two
// copies of each, and `a < b` over two pieces of text spent more on those than
// on the reading.
static uint32_t arguments_as_pushed(const Lower *lower, const KestChunk *callee,
                                    uint16_t argument_slots) {
    if (argument_slots == 0 || argument_slots != callee->param_slots) {
        return 0;
    }
    uint32_t at = 0;
    uint16_t loaded = 0;
    while (loaded < argument_slots && at < callee->code_count) {
        uint8_t op = callee->code[at];
        if (op != KEST_OP_LOAD && op != KEST_OP_LOAD2 && op != KEST_OP_LOADN) {
            return 0;
        }
        uint16_t slot = operand_at(callee->code, at + 1);
        uint16_t many = op == KEST_OP_LOAD ? 1
                        : op == KEST_OP_LOAD2
                            ? 2
                            : operand_at(callee->code, at + 3);
        if (slot != loaded || many > argument_slots - loaded ||
            (op == KEST_OP_LOAD2 &&
             operand_at(callee->code, at + 3) != loaded + 1)) {
            return 0;
        }
        loaded = (uint16_t)(loaded + many);
        at += kest_op_wide(op);
    }
    if (loaded != argument_slots) {
        return 0;
    }
    for (uint32_t rest = at; rest < callee->code_count;) {
        const Operand *operands = carried_operands(lower, callee->code[rest]);
        uint32_t read = rest + 1;
        for (int o = 0; o < 3 && operands[o] != NO_OPERAND; o++) {
            if (operands[o] == A_SLOT &&
                operand_at(callee->code, read) < argument_slots) {
                return 0;
            }
            read += 2;
        }
        rest += kest_op_wide(callee->code[rest]);
    }
    return at;
}

// Counts a body that was carried here, from where it begins: its jumps go
// forward, to a place in it or to its end, but for those that wait for an
// operation after it, the first of which is `waited`.
static void count_carried(Lower *lower, uint32_t began, uint32_t waited) {
    const KestChunk *chunk = lower->chunk;
    // A constant a `return` gives back grows by two bytes of its three.
    uint32_t owed[2 * MOST_CARRIED + 1] = {0};
    bool reached[2 * MOST_CARRIED + 1] = {false};
    uint32_t end = chunk->code_count;
    if (lower->out_of_memory) {
        return;
    }
    owed[0] = lower->owes;
    reached[0] = lower->falls;
    for (uint32_t at = began; at < end;) {
        uint8_t op = chunk->code[at];
        uint32_t next = at + kest_op_wide(op);
        uint32_t owes = kest_op_still_owed(
            chunk, at,
            owed[at - began] + kest_op_weight(lower->module, chunk, at));
        bool comes = reached[at - began];
        if (waited < lower->wait_count && lower->waiting[waited] < next) {
            if (comes) {
                brings(lower, lower->leads_to[waited], owes);
            }
            waited++;
            at = next;
            continue;
        }
        for (uint32_t k = 0; comes && k < (next - at - 1) / 2; k++) {
            if (kest_instructions[op].is[k] == KEST_OPERAND_FORWARD) {
                uint32_t lands =
                    next + kest_chunk_u16(chunk, at + 1 + 2 * k) - began;
                reached[lands] = true;
                owed[lands] = owed[lands] > owes ? owed[lands] : owes;
            }
        }
        if (comes && op != KEST_OP_JUMP && op != KEST_OP_RETURN) {
            reached[next - began] = true;
            owed[next - began] =
                owed[next - began] > owes ? owed[next - began] : owes;
        }
        at = next;
    }
    lower->owes = owed[end - began];
    lower->falls = reached[end - began];
    lower->counted_to = end;
}

// The function at `index`, written where it is called. The arguments are on
// the stack where the call would have handed them over, so they are stored
// into the slots the body calls its parameters, and the body runs above the
// caller's own slots.
static void carry(Lower *lower, uint16_t index, uint16_t argument_slots,
                  int32_t answer_to, uint32_t after, KestSpan span) {
    const KestChunk *callee = lower->module->functions[index];
    uint16_t base = lower->body->slot_count;
    // Written down on the body it was carried into, so that what the body is
    // said to need still counts the call the other backend makes.
    KestChunk *into = lower->chunk;
    if (into->carried_count == into->carried_room) {
        uint32_t room = kest_more(into->carried_room, 4, UINT32_MAX);
        uint16_t *grown =
            room == 0 ? NULL
                      : KEST_ARENA_ARRAY(lower->module->arena, uint16_t, room);
        if (grown == NULL) {
            lower->out_of_memory = true;
            return;
        }
        for (uint32_t i = 0; i < into->carried_count; i++) {
            grown[i] = into->carried[i];
        }
        into->carried = grown;
        into->carried_room = room;
    }
    into->carried[into->carried_count++] = index;
    for (uint32_t i = 0; lower->counting && i < lower->enums[index].count;
         i++) {
        enums_in(&lower->own, lower->enums[index].types[i]);
    }
    uint16_t from[MOST_ALIASED];
    uint16_t aliased = 0;
    uint32_t begins = arguments_as_pushed(lower, callee, argument_slots);
    if (begins == 0 && argument_slots == callee->param_slots &&
        !writes_a_parameter(lower, callee)) {
        aliased = loaded_just_now(lower, argument_slots, from);
        if (aliased > 0 &&
            !runs_hold(callee, (uint16_t)(argument_slots - aliased), aliased,
                       from, base)) {
            aliased = 0;
        }
    }
    // The parameters loaded last are read where they are, and the ones
    // before them are stored the way any local is, so an element read
    // straight into them is one instruction.
    uint16_t stored = (uint16_t)(argument_slots - aliased);
    if (aliased > 0) {
        take_back(lower);
    }
    if (stored > 0 && begins == 0) {
        emit_store(lower, base, stored, span);
    }
    // What is written from here on is the body, whose jumps are followed once
    // it is there.
    count_owed(lower);
    uint32_t waited = lower->wait_count;
    lower->carrying = true;
    uint32_t first = 0;
    if (callee->constant_count > 0 &&
        !constant_run(lower, callee->constants, callee->constant_classes,
                      callee->constant_count, &first)) {
        return;
    }
    // The returns a body ends with land where they are, so they are left out
    // and everything that went to one goes to where they were: a body that
    // answers on its last line ends with that return and then the one a body
    // with no answer would have.
    uint32_t end = callee->code_count;
    for (uint32_t at = 0; at < callee->code_count;
         at += kest_op_wide(callee->code[at])) {
        if (callee->code[at] != KEST_OP_RETURN) {
            end = callee->code_count;
        } else if (end == callee->code_count) {
            end = at;
        }
    }
    // Where the value is going, when the call's answer is one slot written
    // straight into a local: a `return` of a constant is then the constant
    // written there and a jump past the write, and not a push, a jump to the
    // end and the write. Which returns those are is decided before anything
    // is written, because it moves every instruction after them and the
    // body's jumps are distances. Nothing in a carried body jumps backwards.
    bool lands[MOST_CARRIED + 1] = {false};
    bool fused[MOST_CARRIED + 1] = {false};
    uint16_t moved_to[MOST_CARRIED + 1] = {0};
    for (uint32_t at = 0; at < end; at += kest_op_wide(callee->code[at])) {
        const Operand *operands = carried_operands(lower, callee->code[at]);
        uint32_t wide = kest_op_wide(callee->code[at]);
        uint32_t read = at + 1;
        for (int o = 0; o < 3 && operands[o] != NO_OPERAND; o++) {
            uint32_t lands_at = at + wide + operand_at(callee->code, read);
            if (operands[o] == A_DISTANCE &&
                callee->code[at] != KEST_OP_RETURN && lands_at < end) {
                lands[lands_at] = true;
            }
            read += 2;
        }
    }
    uint32_t before = end;
    for (uint32_t at = 0; at < end; at += kest_op_wide(callee->code[at])) {
        fused[at] = answer_to >= 0 && callee->code[at] == KEST_OP_RETURN &&
                    operand_at(callee->code, at + 1) == 1 && before < at &&
                    callee->code[before] == KEST_OP_CONST && !lands[at];
        before = at;
    }
    uint32_t written = 0;
    for (uint32_t at = begins; at < end;) {
        uint32_t wide = kest_op_wide(callee->code[at]);
        moved_to[at] = (uint16_t)written;
        written += callee->code[at] == KEST_OP_CONST && at + wide < end &&
                           fused[at + wide]
                       ? 5
                       : wide;
        at += wide;
    }
    uint32_t moved_end = written;
    uint32_t began = lower->chunk->code_count;
    bool stopping = false;
    uint32_t which = 0;
    for (uint32_t at = 0; at < begins; at += kest_op_wide(callee->code[at])) {
        which++;
    }
    uint32_t made = 0;
    for (uint32_t at = begins; at < end; which++) {
        uint8_t op = callee->code[at];
        uint32_t wide = kest_op_wide(op);
        KestSpan where = {which < callee->origin_count ? callee->origins[which]
                                                       : span.offset,
                          1};
        const Operand *operands = carried_operands(lower, op);
        if (op == KEST_OP_CONST && at + wide < end && fused[at + wide]) {
            if (lower->chunk->fused_slots < 1) {
                lower->chunk->fused_slots = 1;
            }
            emit(lower, KEST_OP_STORE_K, where);
            emit_u16(lower, (uint16_t)answer_to, where);
            emit_u16(lower,
                     (uint16_t)(operand_at(callee->code, at + 1) + first),
                     where);
            at += wide;
            continue;
        }
        if (op == KEST_OP_RETURN) {
            emit(lower, KEST_OP_JUMP, where);
            if (fused[at]) {
                waits_for(lower, after, where);
            } else {
                emit_u16(lower, (uint16_t)(moved_end - moved_to[at] - wide),
                         where);
            }
            at += wide;
            continue;
        }
        stopping = stopping || among(STOPS, sizeof STOPS, op);
        // What the callee said it made here, it makes here too.
        while (made < callee->made_count && callee->made[made].at < at) {
            made++;
        }
        if (made < callee->made_count && callee->made[made].at == at &&
            !kest_chunk_made(lower->module, lower->chunk,
                             lower->chunk->code_count,
                             callee->made[made].layout)) {
            lower->out_of_memory = true;
            return;
        }
        emit(lower, op, where);
        uint32_t read = at + 1;
        for (int o = 0; o < 3 && operands[o] != NO_OPERAND; o++) {
            uint16_t value = operand_at(callee->code, read);
            read += 2;
            if (operands[o] == A_SLOT) {
                value = carried_slot(value, stored, aliased, from, base);
            } else if (operands[o] == A_CONSTANT) {
                value = (uint16_t)(value + first);
            } else if (operands[o] == A_DISTANCE) {
                // Into the returns the body ends with, none of which is
                // written: where they were is the end.
                uint32_t lands_at = at + wide + value;
                uint32_t moved =
                    lands_at >= end ? moved_end : moved_to[lands_at];
                value = (uint16_t)(moved - moved_to[at] - wide);
            }
            emit_u16(lower, value, where);
        }
        at += wide;
    }
    // Nothing written after the carried body may be taken back into it: its
    // end is where every one of its returns lands. So where it ends is
    // where it ends, and a stop from anywhere in it is a stop in it.
    lower->pointed_at = lower->chunk->code_count;
    lower->carrying = false;
    count_carried(lower, began, waited);
    if (stopping) {
        keep_stopping(lower, began, index, span);
    }
    uint16_t taken = (uint16_t)(callee->slot_count - aliased);
    if (taken > lower->carried_slots) {
        lower->carried_slots = taken;
    }
    // The C calls it above this body's operands, where the arguments read in
    // place are held once more, and it calls there what it carries itself.
    uint32_t past = kest_needs_both(callee->past_its_own, aliased);
    if (past > lower->chunk->past_its_own) {
        lower->chunk->past_its_own = past;
    }
    // Where the body's stack starts is where the arguments were, and the
    // compiler's reckoning of this body already counted them there: what the
    // carried body can add to the deepest moment is how much deeper it goes
    // than the arguments it took off.
    uint16_t deeper = callee->stack_needed > argument_slots
                          ? (uint16_t)(callee->stack_needed - argument_slots)
                          : 0;
    if (deeper > lower->carried_stack) {
        lower->carried_stack = deeper;
    }
    // And by how much the reckoning may now be more than enough: what the
    // carried body adds, and the arguments too where they were never pushed
    // because the body reads them where the caller has them.
    uint16_t slack = (uint16_t)(deeper + aliased);
    if (slack > lower->carried_slack) {
        lower->carried_slack = slack;
    }
}

// Whether the last thing written was `load2`, or `load.n` of two, nothing
// points between, and the two slots it read.
static bool two_locals_before(const Lower *lower, uint16_t *first,
                              uint16_t *second) {
    if ((lower->last_op != KEST_OP_LOAD2 && lower->last_op != KEST_OP_LOADN) ||
        lower->last_at < lower->pointed_at ||
        lower->last_at + 5 != lower->chunk->code_count) {
        return false;
    }
    const uint8_t *at = lower->chunk->code + lower->last_at;
    *first = (uint16_t)(at[1] | ((uint16_t)at[2] << 8));
    *second = (uint16_t)(at[3] | ((uint16_t)at[4] << 8));
    // Two locals side by side are loaded as a run of two, which is the same
    // two values: what the second operand says there is how many, and the
    // second is the slot after the first.
    if (lower->last_op == KEST_OP_LOADN) {
        if (*second != 2) {
            return false;
        }
        *second = (uint16_t)(*first + 1);
    }
    return true;
}

// Whether what was written last reads a row out of a grid, both the grid and
// the row's index in locals, and if so the element read at the slot `at` out of
// that row written as one instruction with it. A grid loaded beside something
// else, as `sum + cells[y][x]` loads it, leaves the other loaded alone. What
// either refuses is said at one place, so the two are only taken together where
// they were written at one, which is where the grid is named.
static bool row_read_before(Lower *lower, uint16_t at, uint16_t layout,
                            KestSpan origin) {
    uint16_t holds = 0;
    uint16_t row_at = 0;
    uint16_t rows = 0;
    if (written_last(lower).offset != origin.offset) {
        return false;
    }
    if (index_ll_before(lower, 1, &holds, &row_at, &rows)) {
        take_back(lower);
    } else {
        const uint8_t *code = lower->chunk->code + lower->last_at;
        if (lower->last_op != KEST_OP_INDEX_L ||
            lower->last_at < lower->pointed_at ||
            lower->last_at + 5 != lower->chunk->code_count ||
            lower->earlier == 0 ||
            lower->earlier_op[lower->earlier - 1] != KEST_OP_LOAD2 ||
            lower->earlier_at[lower->earlier - 1] < lower->pointed_at ||
            lower->earlier_at[lower->earlier - 1] + 5 != lower->last_at) {
            return false;
        }
        row_at = (uint16_t)(code[1] | ((uint16_t)code[2] << 8));
        rows = (uint16_t)(code[3] | ((uint16_t)code[4] << 8));
        take_back(lower);
        uint16_t beside = 0;
        KestSpan loaded = written_last(lower);
        (void)two_locals_before(lower, &beside, &holds);
        take_back(lower);
        emit(lower, KEST_OP_LOAD, loaded);
        emit_u16(lower, beside, loaded);
    }
    if (lower->chunk->fused_slots < 2) {
        lower->chunk->fused_slots = 2;
    }
    emit(lower,
         kest_word_or_i32(&lower->module->layouts[layout])
             ? KEST_OP_INDEX_LLL
             : KEST_OP_INDEX_LLL_S,
         origin);
    emit_u16(lower, holds, origin);
    emit_u16(lower, row_at, origin);
    emit_u16(lower, at, origin);
    emit_u16(lower, rows, origin);
    emit_u16(lower, layout, origin);
    return true;
}

// Reading a place into what is on the stack, and writing what is on the stack
// into one.
static void read_place(Lower *lower, const KestIrOp *op) {
    const KestIrPlace *place = &lower->body->places[op->place];
    switch (place->kind) {
    case KEST_IR_PLACE_SLOT:
        emit_load(lower, place->slot, place->slots, op->span);
        return;
    case KEST_IR_PLACE_RUN:
        emit(lower, KEST_OP_LOAD_SLOTS, op->span);
        emit_u16(lower, place->slot, op->span);
        emit_u16(lower, place->stride, op->span);
        emit_u16(lower, place->count, op->span);
        emit_u16(lower, place->slots, op->span);
        return;
    case KEST_IR_PLACE_ELEM:
        // One of a run inside the element is only ever a place a write is
        // coming to: a read of one is an address stepped into the run.
        if (place->count > 0) {
            if (op->arg_count != 0) {
                break;
            }
            emit(lower, KEST_OP_LOAD_ELEM_RUN, op->span);
            emit_u16(lower, place->offset, op->span);
            emit_u16(lower, place->layout, op->span);
            emit_u16(lower, place->stride, op->span);
            emit_u16(lower, place->count, op->span);
            return;
        }
        // Whether the handle and the index are read or left where they are is
        // what says which of the two this is: a read that consumes them is an
        // index, and one that does not is a place a write is coming to.
        if (op->arg_count == 0) {
            emit(lower, KEST_OP_LOAD_ELEM, op->span);
            emit_u16(lower, place->offset, op->span);
            emit_u16(lower, place->layout, op->span);
            return;
        }
        {
            uint16_t holds = 0;
            uint16_t at = 0;
            // An element of any width: one of more than a slot that is
            // stored next is taken into the store as `index.to.ll` there,
            // which is what this used to stand aside for, and one
            // that is not -- a piece of text handed to a call, as every
            // comparison a sort makes is -- was `load2` and `index`.
            if (fusing() && place->layout < lower->module->layout_count &&
                two_locals_before(lower, &holds, &at)) {
                // The two slots `load2` pushed are never on the stack now.
                if (lower->chunk->fused_slots < 2) {
                    lower->chunk->fused_slots = 2;
                }
                take_back(lower);
                const KestLaid *element =
                    &lower->module->layouts[place->layout];
                emit(lower,
                     kest_word_or_i32(element)        ? KEST_OP_INDEX_LL_W
                     : kest_words_whole(element) == 2 ? KEST_OP_INDEX_LL_T
                                                      : KEST_OP_INDEX_LL,
                     op->span);
                emit_u16(lower, holds, op->span);
                emit_u16(lower, at, op->span);
                emit_u16(lower, place->layout, op->span);
                return;
            }
            // And by a local alone, where the run is what came before it:
            // the second half of every `cells[y][x]`.
            if (fusing() && place->layout < lower->module->layout_count &&
                lower->module->layouts[place->layout].slots == 1 &&
                one_operand_before(lower, KEST_OP_LOAD, &at)) {
                if (lower->chunk->fused_slots < 1) {
                    lower->chunk->fused_slots = 1;
                }
                take_back(lower);
                if (row_read_before(lower, at, place->layout, op->span)) {
                    return;
                }
                emit(lower, KEST_OP_INDEX_L, op->span);
                emit_u16(lower, at, op->span);
                emit_u16(lower, place->layout, op->span);
                return;
            }
        }
        emit(lower, KEST_OP_INDEX, op->span);
        emit_u16(lower, place->layout, op->span);
        return;
    case KEST_IR_PLACE_AT:
        if (fusing() && elem_addr_before(lower)) {
            take_back(lower);
            emit(lower, KEST_OP_ELEM_AT, op->span);
            emit_u16(lower, place->offset, op->span);
            emit_u16(lower, place->layout, op->span);
            return;
        }
        emit(lower, KEST_OP_LOAD_AT, op->span);
        emit_u16(lower, place->offset, op->span);
        emit_u16(lower, place->layout, op->span);
        return;
    case KEST_IR_PLACE_HELD:
        break;
    }
    fault(lower, op->span, "this reads a kind of place with no instruction");
}

// Whether this is the write whose run and index were left in their locals.
static bool writes_here(const Lower *lower, const KestIrOp *op) {
    return (size_t)(op - lower->body->ops) == lower->writes_at;
}

// Whether a write of this place writes all of an element of an array, and the
// element is moved without asking what it is.
static bool writes_whole(const Lower *lower, const KestIrPlace *place) {
    const KestType *run = lower->body->values[place->base].type;
    const KestLaid *layout = &lower->module->layouts[place->layout];
    return place->offset == 0 && run != NULL && run->tag == KEST_T_ARRAY &&
           run->element != NULL && run->element->byte_size == layout->size &&
           kest_moves_whole(layout);
}

static void write_place(Lower *lower, const KestIrOp *op) {
    const KestIrPlace *place = &lower->body->places[op->place];
    switch (place->kind) {
    case KEST_IR_PLACE_SLOT:
        emit_store(lower, place->slot, place->slots, op->span);
        return;
    case KEST_IR_PLACE_RUN:
        emit(lower, KEST_OP_STORE_SLOTS, op->span);
        emit_u16(lower, place->slot, op->span);
        emit_u16(lower, place->stride, op->span);
        emit_u16(lower, place->count, op->span);
        emit_u16(lower, place->slots, op->span);
        return;
    case KEST_IR_PLACE_ELEM: {
        if (place->count > 0) {
            emit(lower, KEST_OP_STORE_ELEM_RUN, op->span);
            emit_u16(lower, place->offset, op->span);
            emit_u16(lower, place->layout, op->span);
            emit_u16(lower, place->stride, op->span);
            emit_u16(lower, place->count, op->span);
            return;
        }
        // And the same the other way round: a run of slots pushed and then
        // packed into the element. The push and the pack are the same slots.
        // One slot as well as many: `state[at] = next` is a whole number
        // read out of a local and written, which is the same pair.
        uint16_t from = 0;
        if (fusing() && place->layout < lower->module->layout_count &&
            load_before(lower, &from) ==
                lower->module->layouts[place->layout].slots) {
            take_back(lower);
            uint16_t wide = lower->module->layouts[place->layout].slots;
            // And the run and the index, where both are locals nothing
            // points between: every `world[at] = one`.
            uint16_t holds = lower->writes_run;
            uint16_t at = lower->writes_index;
            bool left = writes_here(lower, op);
            if (left || two_locals_before(lower, &holds, &at)) {
                if (!left) {
                    take_back(lower);
                }
                if (writes_whole(lower, place)) {
                    emit(lower, KEST_OP_ELEM_FROM_LL_W, op->span);
                } else {
                    emit(lower, KEST_OP_ELEM_FROM_LL, op->span);
                    emit_u16(lower, place->offset, op->span);
                }
                emit_u16(lower, place->layout, op->span);
                emit_u16(lower, from, op->span);
                emit_u16(lower, holds, op->span);
                emit_u16(lower, at, op->span);
                if (wide + 2u > lower->chunk->fused_slots) {
                    lower->chunk->fused_slots = (uint16_t)(wide + 2u);
                }
                return;
            }
            emit(lower, KEST_OP_ELEM_FROM, op->span);
            emit_u16(lower, place->offset, op->span);
            emit_u16(lower, place->layout, op->span);
            emit_u16(lower, from, op->span);
            if (wide > lower->chunk->fused_slots) {
                lower->chunk->fused_slots = wide;
            }
            return;
        }
        if (writes_here(lower, op)) {
            if (writes_whole(lower, place)) {
                emit(lower, KEST_OP_STORE_ELEM_LL_W, op->span);
            } else {
                emit(lower, KEST_OP_STORE_ELEM_LL, op->span);
                emit_u16(lower, place->offset, op->span);
            }
            emit_u16(lower, place->layout, op->span);
            emit_u16(lower, lower->writes_run, op->span);
            emit_u16(lower, lower->writes_index, op->span);
            return;
        }
        emit(lower, KEST_OP_STORE_ELEM, op->span);
        emit_u16(lower, place->offset, op->span);
        emit_u16(lower, place->layout, op->span);
        return;
    }
    case KEST_IR_PLACE_AT:
    case KEST_IR_PLACE_HELD:
        break;
    }
    fault(lower, op->span, "this writes a kind of place with no instruction");
}

static void take_address(Lower *lower, const KestIrOp *op) {
    const KestIrPlace *place = &lower->body->places[op->place];
    if (place->kind == KEST_IR_PLACE_ELEM && place->count == 0) {
        emit(lower, KEST_OP_ELEM_ADDR, op->span);
        emit_u16(lower, place->layout, op->span);
        return;
    }
    if (place->kind == KEST_IR_PLACE_AT) {
        emit(lower, KEST_OP_OFFSET_ADDR, op->span);
        emit_u16(lower, place->stride, op->span);
        emit_u16(lower, place->count, op->span);
        return;
    }
    fault(lower, op->span, "this takes the address of a place that has none");
}

// How wide the value an operation leaves is, which is what says whether a
// `drop` is one instruction or two.
static uint16_t leaves(const Lower *lower, KestIrRef ref) {
    return ref < lower->body->value_count ? lower->body->values[ref].slots : 0;
}

// Whether a value of a type is an enum whose cases carry something, or holds
// one in place.
static bool holds_an_enum(const KestType *type) {
    if (type == NULL) {
        return false;
    }
    if (type->tag == KEST_T_STRUCT) {
        for (uint32_t i = 0; i < type->member_count; i++) {
            if (holds_an_enum(type->members[i].type)) {
                return true;
            }
        }
        return false;
    }
    return type->tag == KEST_T_ENUM
               ? type->slots > 1
               : (type->tag == KEST_T_FIXED || type->tag == KEST_T_OPTIONAL) &&
                     holds_an_enum(type->element);
}

// That the instruction written at `at` finished making a value of `type`,
// when it is an enum or holds one and the instruction is all of the value: the
// verifier is told which layout, which nothing in the instruction says. Said
// only of a `rotate` or constants as wide as the value, which is what the
// verifier holds a claim to.
static void made_here(Lower *lower, const KestType *type, uint16_t wide,
                      uint32_t at) {
    if (at >= lower->chunk->code_count || !holds_an_enum(type) ||
        wide != type->slots) {
        return;
    }
    uint8_t written = lower->chunk->code[at];
    // A `rotate` puts the tag of a case first, and orders the fields of a
    // struct too, which is not made until the last of those.
    if (written == KEST_OP_ROTATE
            ? type->tag != KEST_T_ENUM
            : written != KEST_OP_CONST_RUN && written != KEST_OP_CONST_AT) {
        return;
    }
    // One past what sixteen bits name is written as it comes, here and where a
    // call through a value is: the program is refused for how many types it has
    // when all of it is lowered.
    int32_t layout = kest_module_layout(lower->module, type);
    if (layout < 0 ||
        !kest_chunk_made(lower->module, lower->chunk, at, (uint16_t)layout)) {
        lower->out_of_memory = true;
    }
}

// The most operations working out what is written into an element, for the
// run and the index it goes to to be looked for from where they are read.
#define MOST_VALUED 32u

// Whether an operation only works something out: it writes no slot and no
// memory, calls nothing, and reads nothing that was left on the stack for
// something after it.
static bool only_works_out(const KestIrBody *body, const KestIrOp *op) {
    switch ((KestIrKind)op->kind) {
    case KEST_IR_CONST:
    case KEST_IR_TRUE:
    case KEST_IR_FALSE:
    case KEST_IR_MAKE:
    case KEST_IR_PART:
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
    case KEST_IR_TEXT_LEN:
    case KEST_IR_LEN:
        return true;
    case KEST_IR_LOAD: {
        const KestIrPlace *place = &body->places[op->place];
        return place->kind == KEST_IR_PLACE_SLOT ||
               (place->kind == KEST_IR_PLACE_ELEM && place->count == 0 &&
                op->arg_count == 2);
    }
    default:
        return false;
    }
}

// Whether the operation at `at` and the one after it read, out of a local each,
// the run and the index a write further on goes to, with nothing between that
// could change either local or be arrived at from elsewhere. The write then
// reads the two where they are, and neither is put on the stack.
static bool place_left_in_locals(Lower *lower, uint32_t at) {
    const KestIrBody *body = lower->body;
    if (!fusing() || at + 2 >= body->op_count || lower->landed_on[at + 1]) {
        return false;
    }
    const KestIrPlace *read[2];
    for (uint32_t k = 0; k < 2; k++) {
        const KestIrOp *op = &body->ops[at + k];
        if (op->kind != KEST_IR_LOAD) {
            return false;
        }
        read[k] = &body->places[op->place];
        if (read[k]->kind != KEST_IR_PLACE_SLOT || read[k]->slots != 1) {
            return false;
        }
    }
    const KestType *run = body->ops[at].type;
    if (run == NULL || run->tag != KEST_T_ARRAY) {
        return false;
    }
    for (uint32_t i = at + 2; i < body->op_count && i < at + 2 + MOST_VALUED;
         i++) {
        const KestIrOp *op = &body->ops[i];
        if (lower->landed_on[i]) {
            return false;
        }
        if (op->kind == KEST_IR_PUT) {
            const KestIrPlace *into = &body->places[op->place];
            if (into->kind != KEST_IR_PLACE_ELEM || into->count > 0 ||
                op->arg_count != 3 ||
                into->layout >= lower->module->layout_count ||
                body->args[op->first_arg] != body->ops[at].dest ||
                body->args[op->first_arg + 1] != body->ops[at + 1].dest) {
                return false;
            }
            lower->writes_at = i;
            lower->writes_run = read[0]->slot;
            lower->writes_index = read[1]->slot;
            lower->left = 2;
            return true;
        }
        if (!only_works_out(body, op)) {
            return false;
        }
    }
    return false;
}

// Whether the operation at `at` reads a float local that a sum further on adds
// to and writes back, `sum = sum + e`, with nothing in `e` that could change it
// or be arrived at from elsewhere. The sum then changes the local where it is.
// A call is one more thing that cannot: a body writes no slots but its own.
static bool sum_left_in_local(Lower *lower, uint32_t at) {
    const KestIrBody *body = lower->body;
    const KestIrOp *read = &body->ops[at];
    if (!fusing() || read->kind != KEST_IR_LOAD ||
        lower->sums_at != UINT32_MAX || read->type == NULL ||
        read->type->tag != KEST_T_FLOAT) {
        return false;
    }
    const KestIrPlace *from = &body->places[read->place];
    if (from->kind != KEST_IR_PLACE_SLOT || from->slots != 1) {
        return false;
    }
    for (uint32_t i = at + 1; i + 1 < body->op_count && i < at + MOST_VALUED;
         i++) {
        const KestIrOp *op = &body->ops[i];
        if (lower->landed_on[i]) {
            return false;
        }
        if ((op->kind == KEST_IR_ADD || op->kind == KEST_IR_SUB) &&
            body->args[op->first_arg] == read->dest) {
            const KestIrOp *put = &body->ops[i + 1];
            const KestIrPlace *into = &body->places[put->place];
            // Two locals are read where they are by an instruction of their
            // own.
            const KestIrOp *right = &body->ops[at + 1];
            bool local = i == at + 2 && right->kind == KEST_IR_LOAD &&
                         body->places[right->place].kind == KEST_IR_PLACE_SLOT;
            if (local || put->kind != KEST_IR_PUT || lower->landed_on[i + 1] ||
                into->kind != KEST_IR_PLACE_SLOT || into->slots != 1 ||
                into->slot != from->slot) {
                return false;
            }
            lower->sums_at = i;
            lower->sums_in = from->slot;
            if (lower->left < 1) {
                lower->left = 1;
            }
            return true;
        }
        if (op->kind != KEST_IR_CALL && !only_works_out(body, op)) {
            return false;
        }
    }
    return false;
}

// The sum itself, and the store after it, with the product it adds where that
// is what was written last.
static void sum_in_place(Lower *lower, const KestIrOp *op) {
    static const struct {
        uint8_t alone;
        uint8_t product;
    } SUMS[2][2] = {
        {{KEST_OP_ADD_F_SELF, KEST_OP_ADD_MUL_F_SELF},
         {KEST_OP_SUB_F_SELF, KEST_OP_SUB_MUL_F_SELF}},
        {{KEST_OP_ADD_F32_SELF, KEST_OP_ADD_MUL_F32_SELF},
         {KEST_OP_SUB_F32_SELF, KEST_OP_SUB_MUL_F32_SELF}},
    };
    bool narrow = kest_is_narrow(op->type);
    bool takes = op->kind == KEST_IR_SUB;
    uint8_t does = SUMS[narrow][takes].alone;
    if (lower->last_op == (narrow ? KEST_OP_MUL_F32 : KEST_OP_MUL_F) &&
        lower->last_at >= lower->pointed_at &&
        lower->last_at + 1 == lower->chunk->code_count) {
        take_back(lower);
        does = SUMS[narrow][takes].product;
    }
    emit(lower, does, op->span);
    emit_u16(lower, lower->sums_in, op->span);
    lower->sums_at = UINT32_MAX;
}

// Says what an operation costs that moves a wide value.
static void weigh(Lower *lower, const KestIrOp *op) {
    switch ((KestIrKind)op->kind) {
    // Nothing is written for these, or nothing is moved: what a call takes and
    // gives stays where it is, and its `return` is what moves the answer.
    case KEST_IR_MAKE:
    case KEST_IR_MEET:
    case KEST_IR_NOTHING:
    case KEST_IR_DROP:
    case KEST_IR_CALL:
    case KEST_IR_CALL_VALUE:
    // And these pay for the slots with the texts in them.
    case KEST_IR_EQ:
    case KEST_IR_NE:
    case KEST_IR_HASH:
    case KEST_IR_TEXT_OF:
        return;
    default:
        break;
    }
    const KestIrBody *body = lower->body;
    uint32_t takes = 0;
    for (uint32_t i = 0; i < op->arg_count; i++) {
        takes += body->values[body->args[op->first_arg + i]].slots;
    }
    uint32_t leaves =
        op->dest == KEST_IR_NONE ? 0 : body->values[op->dest].slots;
    emit_weight(lower, takes > leaves ? takes : leaves, op->span);
}

static void lower_op(Lower *lower, uint32_t index, const KestIrOp *op) {
    KestSpan span = op->span;
    (void)index;
    switch ((KestIrKind)op->kind) {
    case KEST_IR_CONST: {
        // A case worked out where it is written is made here too.
        uint32_t at = lower->chunk->code_count;
        emit_constant(lower, op->imm[0], op->imm[1], span);
        made_here(lower, op->type, op->imm[1], at);
        return;
    }
    case KEST_IR_CONST_AT: {
        // As in emit_constant: an empty run takes no offset from arrays a
        // body with no constants does not have.
        uint32_t many = (uint32_t)op->imm[2] * op->imm[1];
        const KestValue *values =
            many == 0 ? NULL : lower->body->constants + op->imm[0];
        const uint8_t *classes =
            many == 0 ? NULL : lower->body->constant_classes + op->imm[0];
        uint32_t first = 0;
        if (!constant_run(lower, values, classes, many, &first)) {
            return;
        }
        if (!named_in_two_bytes(lower, first, many, span)) {
            return;
        }
        uint32_t at = lower->chunk->code_count;
        emit(lower, KEST_OP_CONST_AT, span);
        emit_u16(lower, (uint16_t)first, span);
        emit_u16(lower, op->imm[1], span);
        emit_u16(lower, op->imm[2], span);
        made_here(lower, op->type, op->imm[1], at);
        return;
    }
    case KEST_IR_TRUE:
        emit(lower, KEST_OP_TRUE, span);
        return;
    case KEST_IR_FALSE:
        emit(lower, KEST_OP_FALSE, span);
        return;
    case KEST_IR_LOAD:
        read_place(lower, op);
        return;
    case KEST_IR_PUT:
        write_place(lower, op);
        return;
    case KEST_IR_ADDR:
        take_address(lower, op);
        return;
    // A value out of its parts is already its parts, laid out where they were
    // made, and two ways of arriving at one value are one value. Neither is
    // an instruction here.
    case KEST_IR_MAKE:
    case KEST_IR_MEET:
    case KEST_IR_NOTHING:
        return;
    case KEST_IR_PART:
        // The front of a run is the run with what is above it dropped, which
        // is cheaper than reaching into it and is the same answer.
        if (op->imm[0] == 0) {
            if (op->imm[2] > op->imm[1]) {
                emit(lower, KEST_OP_POPN, span);
                emit_u16(lower, (uint16_t)(op->imm[2] - op->imm[1]), span);
            }
            return;
        }
        emit(lower, KEST_OP_FIELD, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        emit_u16(lower, op->imm[2], span);
        return;
    case KEST_IR_TURN: {
        // A case being made is finished here, with its tag turned to the
        // front.
        uint32_t at = lower->chunk->code_count;
        emit(lower, KEST_OP_ROTATE, span);
        emit_u16(lower, op->imm[0], span);
        made_here(lower, op->type, op->imm[0], at);
        return;
    }
    case KEST_IR_DROP: {
        uint16_t wide = leaves(lower, lower->body->args[op->first_arg]);
        if (wide == 1) {
            emit(lower, KEST_OP_POP, span);
            return;
        }
        emit(lower, KEST_OP_POPN, span);
        emit_u16(lower, wide, span);
        return;
    }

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
    case KEST_IR_SHR: {
        uint8_t does = arithmetic(op->kind, op->type);
        if (does == 0) {
            fault(lower, span, "this is arithmetic with no instruction");
            return;
        }
        uint16_t first = 0;
        uint16_t second = 0;
        if (fusing() && does == KEST_OP_MUL_F &&
            two_locals_before(lower, &first, &second)) {
            // One of the two is never on the stack now.
            if (lower->chunk->fused_slots < 1) {
                lower->chunk->fused_slots = 1;
            }
            take_back(lower);
            emit(lower, KEST_OP_MUL_F_LL, span);
            emit_u16(lower, first, span);
            emit_u16(lower, second, span);
            return;
        }
        // A division by a constant, of a local or of what is on the stack.
        // What it refuses it still refuses: the machine asks of the constant
        // what it asked of the operand.
        if (fusing() && (does == KEST_OP_MOD_I || does == KEST_OP_DIV_I)) {
            uint16_t slot = 0;
            uint16_t which = 0;
            if (local_and_constant_before(lower, &slot, &which)) {
                if (lower->chunk->fused_slots < 2) {
                    lower->chunk->fused_slots = 2;
                }
                take_back(lower);
                emit(lower,
                     does == KEST_OP_MOD_I ? KEST_OP_MOD_I_K : KEST_OP_DIV_I_K,
                     span);
                emit_u16(lower, slot, span);
                emit_u16(lower, which, span);
                return;
            }
            if (one_operand_before(lower, KEST_OP_CONST, &which)) {
                if (lower->chunk->fused_slots < 1) {
                    lower->chunk->fused_slots = 1;
                }
                take_back(lower);
                emit(lower,
                     does == KEST_OP_MOD_I ? KEST_OP_MOD_I_C : KEST_OP_DIV_I_C,
                     span);
                emit_u16(lower, which, span);
                return;
            }
        }
        // A shift says the width it shifts within, which is as far as it
        // may go.
        if (does == KEST_OP_SHL || does == KEST_OP_SHR_I ||
            does == KEST_OP_SHR_U) {
            emit(lower, does, span);
            emit_u16(lower, kest_scalar_of(op->type), span);
            return;
        }
        // A whole number as wide as a slot has no cut after it to see an
        // overflow in, so its arithmetic is written as the cut at its own
        // width, which works it out and asks.
        if (op->type != NULL && op->type->tag == KEST_T_INT &&
            op->type->width == 64) {
            uint16_t whole = kest_scalar_of(op->type);
            if (does == KEST_OP_NEG_I) {
                emit(lower, KEST_OP_NEG_I_NARROW, span);
                emit_u16(lower, whole, span);
                return;
            }
            if (does == KEST_OP_ADD_I || does == KEST_OP_SUB_I ||
                does == KEST_OP_MUL_I) {
                emit(lower, does, span);
                cut_to(lower, whole, span, true);
                return;
            }
        }
        emit(lower, does, span);
        return;
    }
    case KEST_IR_NARROW:
        if (op->imm[1] != 0) {
            emit(lower, KEST_OP_WRAP, span);
            emit_u16(lower, op->imm[0], span);
            return;
        }
        cut_to(lower, op->imm[0], span, false);
        return;
    case KEST_IR_IN_RUN:
        emit(lower, KEST_OP_IN_RUN, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_TO_FLOAT:
        emit(lower, kest_is_unsigned(op->type) ? KEST_OP_U2F : KEST_OP_I2F,
             span);
        return;
    case KEST_IR_TO_WHOLE:
        emit(lower, KEST_OP_F2I, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_TO_F32:
        if (op->type->tag == KEST_T_INT) {
            emit(lower, KEST_OP_I2F32, span);
            emit_u16(lower, kest_scalar_of(op->type), span);
            return;
        }
        emit(lower, KEST_OP_TO_F32, span);
        return;
    case KEST_IR_BITS:
        // A slot holds an `f64` as the sixty-four bits it is, so an `f64` and
        // its bits are the same slot read two ways and there is nothing to
        // do. An `f32` is held widened, so it is narrowed and read as its
        // thirty-two bits, and the other way.
        //
        // And the way to the bits is always an instruction, whatever the
        // width, because what is not a number is one such value there: the
        // sign and the payload the processor gave it are the processor's.
        if (op->imm[0] == 0) {
            emit(lower, KEST_OP_FLOAT_BITS, span);
            emit_u16(lower, kest_is_narrow(op->type) ? 32 : 64, span);
        } else if (kest_is_narrow(op->type)) {
            emit(lower, KEST_OP_BITS_F32, span);
        }
        return;

    case KEST_IR_LT:
    case KEST_IR_LE:
    case KEST_IR_GT:
    case KEST_IR_GE:
    case KEST_IR_EQ:
    case KEST_IR_NE:
        if (kest_is_a_run(op->type)) {
            emit(lower,
                 op->kind == KEST_IR_EQ ? KEST_OP_EQ_VALUE : KEST_OP_NE_VALUE,
                 span);
            emit_u16(lower, op->imm[0], span);
            return;
        }
        {
            uint8_t does = compares(op->kind, op->type);
            if (does == 0) {
                fault(lower, span, "this compares with no instruction");
                return;
            }
            emit(lower, does, span);
        }
        return;
    case KEST_IR_NOT:
        emit(lower, KEST_OP_NOT, span);
        return;
    case KEST_IR_HASH:
        // A reference is one slot and goes through the walk that knows what a
        // value is made of, because only part of it may be hashed: the place
        // is the program's and the number above it is the process's.
        if (kest_is_a_run(op->type) ||
            (op->type != NULL && op->type->tag == KEST_T_REF)) {
            emit(lower, KEST_OP_HASH_VALUE, span);
            emit_u16(lower, op->imm[0], span);
            return;
        }
        emit(lower,
             op->type != NULL && op->type->tag == KEST_T_TEXT ? KEST_OP_HASH_T
             : kest_is_float(op->type)                        ? KEST_OP_HASH_F
                                                              : KEST_OP_HASH_I,
             span);
        return;

    case KEST_IR_TEXT_LEN:
        emit(lower, KEST_OP_TEXT_LEN, span);
        return;
    case KEST_IR_TEXT_AT:
        emit(lower, KEST_OP_TEXT_AT, span);
        return;
    case KEST_IR_TEXT_IN:
        emit(lower, KEST_OP_TEXT_IN, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        return;
    case KEST_IR_TEXT_SLICE:
        emit(lower, KEST_OP_TEXT_SLICE, span);
        return;
    case KEST_IR_TEXT_REST:
        emit(lower, KEST_OP_TEXT_REST, span);
        return;
    case KEST_IR_TEXT_MATCHES:
        emit(lower, KEST_OP_TEXT_MATCHES, span);
        return;
    case KEST_IR_TEXT_FIND:
        emit(lower, KEST_OP_TEXT_FIND, span);
        return;
    case KEST_IR_TEXT_OF: {
        uint8_t does = writes_text(op->type);
        emit(lower, does, span);
        if (does == KEST_OP_TEXT_FLAGS || does == KEST_OP_TEXT_VALUE) {
            emit_u16(lower, op->imm[0], span);
        }
        return;
    }
    case KEST_IR_TEXT_JOIN:
        if (op->imm[1] != 0) {
            emit(lower, KEST_OP_CONCAT_I, span);
            emit_u16(lower, op->imm[0], span);
            emit_u16(lower, op->imm[1], span);
            return;
        }
        emit(lower, KEST_OP_CONCAT, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_TEXT_FROM:
        emit(lower, KEST_OP_TEXT_FROM, span);
        return;

    case KEST_IR_ARRAY:
        emit(lower, KEST_OP_ARRAY, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        return;
    case KEST_IR_ARRAY_NEW:
        emit(lower, KEST_OP_MAKE_ARRAY, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_LEN:
        emit(lower, KEST_OP_LEN, span);
        return;
    case KEST_IR_APPEND:
        emit(lower, KEST_OP_PUSH, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_FIT:
        emit(lower, KEST_OP_FIT, span);
        emit_u16(lower, op->imm[0], span);
        return;
    // A whole piece of text onto a run of bytes. No layout goes with it: the
    // element is a byte and the stride is one, which is the whole reason this
    // can be one move instead of a loop.
    case KEST_IR_APPEND_TEXT:
        emit(lower, KEST_OP_PUSH_TEXT, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_FIT_TEXT:
        emit(lower, KEST_OP_FIT_TEXT, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_ROOM:
        emit(lower, KEST_OP_ROOM, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_POP_LAST:
        emit(lower, KEST_OP_POP_LAST, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_TAKE:
        emit(lower, KEST_OP_TAKE, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_CLEAR:
        emit(lower, KEST_OP_CLEAR, span);
        return;

    case KEST_IR_STORE_NEW:
        emit(lower, KEST_OP_NEW_STORE, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        return;
    case KEST_IR_STORE_ADD:
        emit(lower, KEST_OP_ADD, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_STORE_GET:
        emit(lower, KEST_OP_GET, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_STORE_SET:
        emit(lower, KEST_OP_SET, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_STORE_REMOVE:
        emit(lower, KEST_OP_REMOVE, span);
        return;
    case KEST_IR_STORE_COUNT:
        emit(lower, KEST_OP_COUNT, span);
        return;
    case KEST_IR_STORE_REF:
        emit(lower, KEST_OP_STORE_REF, span);
        return;
    case KEST_IR_NEXT:
        emit(lower,
             kest_is_unsigned(op->type) ? KEST_OP_NEXT_LESS_U
                                        : KEST_OP_NEXT_LESS_I,
             span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        reaches_back(lower, op->target, 2, span);
        return;
    case KEST_IR_SEEK_FROM:
        emit(lower, KEST_OP_SEEK_FROM, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        waits_for(lower, op->target, span);
        return;
    case KEST_IR_SEEK_NEXT:
        emit(lower, KEST_OP_SEEK_NEXT, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        reaches_back(lower, op->target, 2, span);
        return;

    case KEST_IR_CALL: {
        KestAnswered answers = kest_lower_answers(lower->module, op->imm[0]);
        if (answers.op != 0) {
            emit(lower, answers.op, span);
            if (answers.op == KEST_OP_EXACT_F) {
                emit_u16(lower, answers.which, span);
            }
            if (answers.narrows) {
                emit(lower, KEST_OP_TO_F32, span);
            }
            return;
        }
        if (may_carry(lower, op->imm[0])) {
            uint16_t slot = 0;
            bool one = index + 2 < lower->body->op_count &&
                       puts_one_slot(lower->body, index + 1, &slot);
            carry(lower, op->imm[0], op->imm[1], one ? (int32_t)slot : -1,
                  index + 2, span);
            return;
        }
        emit(lower, KEST_OP_CALL, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        return;
    }
    // With the type it is called as, which is what the machine holds the
    // function it finds to.
    case KEST_IR_CALL_VALUE: {
        int32_t as = kest_module_layout(lower->module, op->type);
        if (as < 0) {
            lower->out_of_memory = true;
            return;
        }
        emit(lower, KEST_OP_CALL_VALUE, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        emit_u16(lower, (uint16_t)as, span);
        return;
    }
    case KEST_IR_CALL_HOST:
        lower->handed = op->imm[1] > op->imm[2] ? op->imm[1] : op->imm[2];
        emit(lower, KEST_OP_CALL_HOST, span);
        emit_u16(lower, op->imm[0], span);
        emit_u16(lower, op->imm[1], span);
        emit_u16(lower, op->imm[2], span);
        return;

    case KEST_IR_REGION_OPEN:
        emit(lower, KEST_OP_SCRATCH, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_REGION_CLOSE:
        emit(lower, KEST_OP_UNSCRATCH, span);
        emit_u16(lower, op->imm[0], span);
        return;

    case KEST_IR_GO:
        // Back to where a loop began, or on to somewhere not written yet.
        // Which of the two it is is which way it goes.
        if (op->target <= index) {
            emit(lower, KEST_OP_LOOP, span);
            reaches_back(lower, op->target, 2, span);
            return;
        }
        emit(lower, KEST_OP_JUMP, span);
        waits_for(lower, op->target, span);
        return;
    case KEST_IR_ASK: {
        uint8_t jump = asks(lower, op->imm[1] != 0);
        // A float comparison the jump asks to be true, taken back for what it
        // compares to be looked at, and written again where that is not a
        // local and a constant.
        uint8_t compares_first = 0;
        KestSpan compared = span;
        if (fusing() && jump == KEST_OP_JUMP_TRUE &&
            weighed(lower->last_op, true) != 0 &&
            lower->last_at + 1 == lower->chunk->code_count &&
            lower->last_at >= lower->pointed_at) {
            compares_first = lower->last_op;
            compared = written_last(lower);
            take_back(lower);
        }
        uint8_t against =
            !fusing()
                ? 0
                : weighed(compares_first != 0 ? compares_first : jump, true);
        uint16_t slot = 0;
        uint16_t which = 0;
        // Two locals: every `while i < n`, and every `<=`.
        uint8_t locals =
            !fusing()                         ? 0
            : jump == KEST_OP_JUMP_FALSE_LT_I ? KEST_OP_JUMP_FALSE_LT_LL
            : jump == KEST_OP_JUMP_FALSE_LE_I ? KEST_OP_JUMP_FALSE_LE_LL
                                              : 0;
        if (locals != 0 && two_locals_before(lower, &slot, &which)) {
            if (lower->chunk->fused_slots < 2) {
                lower->chunk->fused_slots = 2;
            }
            take_back(lower);
            emit(lower, locals, span);
            emit_u16(lower, slot, span);
            emit_u16(lower, which, span);
        } else if (against != 0 &&
                   local_and_constant_before(lower, &slot, &which)) {
            // The two values `load.k` pushed are never on the stack now, so
            // the compiler's reckoning may be two more than this body goes:
            // said as slack rather than taken off a
            // number whose deepest moment may be somewhere else.
            if (lower->chunk->fused_slots < 2) {
                lower->chunk->fused_slots = 2;
            }
            take_back(lower);
            emit(lower, against, span);
            emit_u16(lower, slot, span);
            emit_u16(lower, which, span);
        } else if (fusing() && weighed(jump, false) != 0 &&
                   one_operand_before(lower, KEST_OP_CONST, &which)) {
            // The constant is never on the stack now, so the reckoning may be
            // one more than this body goes; said as slack, as above.
            if (lower->chunk->fused_slots < 1) {
                lower->chunk->fused_slots = 1;
            }
            take_back(lower);
            uint16_t holds = 0;
            uint16_t at = 0;
            uint16_t layout = 0;
            uint8_t element = weighed_element(jump);
            if (element != 0 && element_before(lower, &holds, &at, &layout)) {
                // Nor is the element: `index.ll` said as slack the two
                // slots it read in place, and this is fewer than that.
                take_back(lower);
                if (lower->chunk->fused_slots < 2) {
                    lower->chunk->fused_slots = 2;
                }
                emit(lower, element, span);
                emit_u16(lower, holds, span);
                emit_u16(lower, at, span);
                emit_u16(lower, layout, span);
                emit_u16(lower, which, span);
            } else {
                emit(lower, weighed(jump, false), span);
                emit_u16(lower, which, span);
            }
        } else {
            if (compares_first != 0) {
                emit(lower, compares_first, compared);
            }
            emit(lower, jump, span);
        }
        waits_for(lower, op->target, span);
        return;
    }
    case KEST_IR_GIVE:
        emit(lower, KEST_OP_RETURN, span);
        emit_u16(lower, op->imm[0], span);
        return;
    case KEST_IR_BROKEN:
        emit(lower, KEST_OP_BROKEN, span);
        emit_u16(lower, op->imm[0], span);
        return;

    case KEST_IR_OP_COUNT:
        break;
    }
    kest_diags_disagree(lower->program->diags, span,
                        "`%s` is an operation with no instruction",
                        kest_ir_word((KestIrKind)op->kind));
}

// How wide each argument is, kept beside how wide they are together: a host
// filling a frame asks where the second one starts rather than working it out
// from the first one's fields.
static bool remember_takes(Lower *lower, const KestType *signature) {
    if (signature == NULL) {
        return true;
    }
    if (signature->result != NULL && signature->result->tag != KEST_T_VOID) {
        int32_t gives = kest_module_layout(lower->module, signature->result);
        if (gives < 0) {
            return false;
        }
        lower->chunk->gives = (uint16_t)gives;
    }
    if (signature->param_count == 0) {
        return true;
    }
    uint16_t *widths = KEST_ARENA_ARRAY(lower->module->arena, uint16_t,
                                        signature->param_count);
    if (widths == NULL) {
        return false;
    }
    for (uint32_t p = 0; p < signature->param_count; p++) {
        int32_t wide = kest_module_layout(lower->module, signature->params[p]);
        if (wide < 0) {
            return false;
        }
        widths[p] = (uint16_t)wide;
    }
    lower->chunk->takes = widths;
    lower->chunk->takes_count = (uint16_t)signature->param_count;
    return true;
}

// The most an instruction weighs that jumps back: a walk over a store.
#define HEAVIEST_BACK 20u

// Whether an operation jumps back, which pays a step.
static bool goes_back(const KestIrOp *op, uint32_t at) {
    return op->kind == KEST_IR_NEXT || op->kind == KEST_IR_SEEK_NEXT ||
           (op->kind == KEST_IR_GO && op->target <= at);
}

// Whether a payment may stand in front of an operation. Not between a local and
// the branch on what it equals, which the verifier reads as one: what it knows
// of an enum's tag from there on comes of that.
static bool may_pay(const KestIrBody *body, uint32_t at) {
    KestIrKind comes = (KestIrKind)body->ops[at].kind;
    return comes != KEST_IR_EQ && comes != KEST_IR_NE && comes != KEST_IR_ASK &&
           (comes != KEST_IR_CONST || at == 0 ||
            body->ops[at - 1].kind != KEST_IR_LOAD);
}

static bool lower_body(Lower *lower, const KestIrBody *body, KestChunk *chunk) {
    lower->body = body;
    lower->chunk = chunk;
    lower->waiting = NULL;
    lower->leads_to = NULL;
    lower->wait_room = 0;
    lower->wait_count = 0;
    lower->earlier = 0;
    lower->last_op = 0;
    lower->last_at = 0;
    lower->pointed_at = 0;
    lower->counted_to = 0;
    lower->owes = 0;
    lower->passing = 0;
    lower->falls = true;
    lower->passes = true;
    lower->carrying = false;
    lower->writes_at = UINT32_MAX;
    lower->left = 0;
    lower->sums_at = UINT32_MAX;
    lower->carried_slots = 0;
    lower->carried_stack = 0;
    lower->carried_slack = 0;

    // In the bodies' own arena: what is worked out here is read while this one
    // body is written and by nothing after it.
    KestArena *arena = lower->arena;
    uint32_t count = body->op_count == 0 ? 1 : body->op_count;
    lower->at = KEST_ARENA_ARRAY(arena, uint32_t, count);
    lower->landed_on = KEST_ARENA_ARRAY(arena, bool, count);
    lower->arrives = KEST_ARENA_ARRAY(arena, uint32_t, count);
    lower->reached = KEST_ARENA_ARRAY(arena, bool, count);
    lower->calls_before = KEST_ARENA_ARRAY(arena, uint32_t, count);
    lower->settles = KEST_ARENA_ARRAY(arena, bool, count);
    if (lower->at == NULL || lower->landed_on == NULL ||
        lower->arrives == NULL || lower->reached == NULL ||
        lower->calls_before == NULL || lower->settles == NULL) {
        lower->out_of_memory = true;
        return false;
    }

    if (lower->counting) {
        enums_of(lower, body);
    }

    // Where anything branches to, read before anything is written: two
    // instructions are only made into one where nothing lands between them.
    uint32_t calls = 0;
    for (uint32_t i = 0; i < body->op_count; i++) {
        const KestIrOp *op = &body->ops[i];
        lower->calls_before[i] = calls;
        calls += op->kind == KEST_IR_CALL_VALUE ||
                 op->kind == KEST_IR_CALL_HOST ||
                 (op->kind == KEST_IR_CALL && !may_carry(lower, op->imm[0]));
        if (goes_back(op, i) && calls > lower->calls_before[op->target]) {
            lower->settles[op->target] = true;
        }
        if ((op->kind == KEST_IR_GO || op->kind == KEST_IR_ASK ||
             op->kind == KEST_IR_NEXT || op->kind == KEST_IR_SEEK_FROM ||
             op->kind == KEST_IR_SEEK_NEXT) &&
            op->target < body->op_count) {
            lower->landed_on[op->target] = true;
        }
        // And past the write a carried body's answer goes to, which is where
        // one of its returns can land.
        uint16_t slot = 0;
        if (op->kind == KEST_IR_CALL && i + 2 < body->op_count &&
            may_carry(lower, op->imm[0]) && puts_one_slot(body, i + 1, &slot)) {
            lower->landed_on[i + 2] = true;
        }
    }

    chunk->param_slots = body->param_slots;
    if (!remember_takes(lower, body->signature)) {
        lower->out_of_memory = true;
        return false;
    }

    for (uint32_t i = 0; i < body->op_count; i++) {
        count_owed(lower);
        // What is owed before a loop with calls in it is paid before it: a call
        // may owe no more than a step, and would be paid for it at every turn.
        if (lower->settles[i] && lower->owes > KEST_STEP_WEIGHS / 4 &&
            may_pay(body, i)) {
            pay_down_to(lower, KEST_STEP_WEIGHS / 4, 0, body->ops[i].span);
        }
        lower->at[i] = chunk->code_count;
        if (lower->landed_on[i]) {
            lower->pointed_at = chunk->code_count;
            if (lower->arrives[i] > lower->owes) {
                lower->owes = lower->arrives[i];
            }
            lower->arrives[i] = lower->owes;
            lower->falls = lower->falls || lower->reached[i];
        }
        const KestIrOp *comes = &body->ops[i];
        if (goes_back(comes, i)) {
            pay_down_to(lower, lower->arrives[comes->target] + KEST_STEP_WEIGHS,
                        HEAVIEST_BACK, comes->span);
        } else if (lower->owes > KEST_MOST_OWED / 2 && may_pay(body, i)) {
            // Half is left for what one operation is written as, which is
            // counted after it is.
            pay(lower, lower->owes / KEST_STEP_WEIGHS, comes->span);
        }
        weigh(lower, &body->ops[i]);
        if (place_left_in_locals(lower, i)) {
            i++;
            lower->at[i] = chunk->code_count;
            continue;
        }
        if (sum_left_in_local(lower, i)) {
            continue;
        }
        if (i == lower->sums_at) {
            sum_in_place(lower, &body->ops[i]);
            i++;
            lower->at[i] = chunk->code_count;
            continue;
        }
        lower_op(lower, i, &body->ops[i]);
        if (lower->out_of_memory) {
            return false;
        }
    }
    fill_in_branches(lower);

    // What the bodies carried here need of the frame: their slots above this
    // body's own, and their stack said as slack beside the reckoning, because
    // where a carried body runs is below the deepest moment of this one or
    // above it and nothing here says which.
    chunk->slot_count = (uint16_t)(body->slot_count + lower->carried_slots);
    chunk->stack_needed = (uint16_t)(body->stack_needed + lower->carried_stack);
    if (lower->carried_slack > chunk->fused_slots) {
        chunk->fused_slots = lower->carried_slack;
    }
    // And the run and the index left in their locals, which were below
    // whatever else was: the deepest there was is short of the reckoning by
    // them and by what was fused above them both.
    chunk->fused_slots = (uint16_t)(chunk->fused_slots + lower->left);
    chunk->folded = body->folded;
    chunk->folded_slots = body->folded_slots;
    if (lower->counting) {
        keep_enums(lower);
    }
    return !lower->out_of_memory;
}

KestLower *kest_lower_new(KestProgram *program, KestModule *module,
                          KestArena *arena) {
    KestLower *lower = KEST_ARENA_NEW(arena, KestLower);
    if (lower == NULL) {
        return NULL;
    }
    lower->program = program;
    lower->module = module;
    lower->arena = arena;
    _Static_assert(sizeof(CARRIED) / sizeof(CARRIED[0]) < 255,
                   "a row of what is carried is named in a byte");
    // The first row for an instruction is the one a walk down the table found.
    for (size_t i = sizeof(CARRIED) / sizeof(CARRIED[0]); i > 0; i--) {
        lower->carried_row[CARRIED[i - 1].op] = (uint8_t)i;
    }
    return lower;
}

bool kest_lower_body(void *reading, const KestIrBody *body) {
    Lower *lower = reading;
    if (lower->next >= lower->module->count) {
        return false;
    }
    kest_diags_in(lower->program->diags, body->source);
    // A body that is not what a body is would be written as instructions that
    // mean something else, so it is refused rather than written.
    const char *wrong = kest_ir_verify(body);
    if (wrong != NULL) {
        kest_diags_disagree(lower->program->diags, body->declared, "%s", wrong);
        return false;
    }
    if (lower->next == 0) {
        begin_enums(lower);
    }
    KestChunk *into = lower->module->functions[lower->next++];
    // What the optimizer took out before this read the body, which the
    // compiler's reckoning of how deep the stack goes still counts. It sits
    // beside what this file's own fusions save and is held the same way.
    if (body->took_slots > into->fused_slots) {
        into->fused_slots = body->took_slots;
    }
    // What the body called its slots, carried through so a stopped machine can
    // say `hungry` rather than `slot 4`. The IR keeps them for the escape
    // pass; this is the second reader.
    for (uint32_t i = 0; i < body->name_count; i++) {
        const KestIrName *one = &body->names[i];
        kest_chunk_names(lower->module, into, one->name, one->slot, one->slots,
                         one->type == NULL ? (uint8_t)KEST_L_WORD
                                           : kest_scalar_of(one->type),
                         one->by_address);
    }
    return lower_body(lower, body, into);
}
