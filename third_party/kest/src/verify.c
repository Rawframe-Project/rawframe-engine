#include "verify.h"

#include <stdio.h>
#include <string.h>

// What a walk says when there was no room to take it in, which is a thing
// about the machine and not about the chunk.
#define WANTED_ROOM "could not be checked for want of memory"

// Which chunk first reaches the heap, following calls, or -1. `where` is left
// at the instruction that does it.
// Where a promise is broken in what was emitted, and which chunk it is in. The
// same walk for both promises, because the thing that differs is one
// instruction: what reaches the heap is a list of them, and what reaches the
// host is `KEST_OP_CALL_HOST` and nothing else.
//
// `inside` is the bodies the walk is in, outermost first, with how far each has
// been read, and has a place for every one: a list and not a call for each,
// since how deep the calls of a program go is the program's to choose and the
// stack of the thread that builds it is not.
typedef struct {
    uint32_t which;
    uint32_t at;
} Reading;

static int32_t breaks_in(const KestModule *module, uint32_t from,
                         uint8_t *state, Reading *inside, uint32_t *where,
                         int about) {
    if (state[from] != 0) {
        return -1;
    }
    uint32_t depth = 0;
    state[from] = 1;
    inside[depth++] = (Reading){from, 0};
    while (depth > 0) {
        Reading *in = &inside[depth - 1];
        const KestChunk *chunk = module->functions[in->which];
        if (in->at >= chunk->code_count) {
            depth--;
            continue;
        }
        uint8_t op = chunk->code[in->at];
        bool breaks = about == 0   ? kest_op_allocates(op)
                      : about == 1 ? op == KEST_OP_CALL_HOST
                                   : false;
        // And a crossing out of the simulation profile, which is a crossing to
        // a door that does not promise it is inside one. `no.host` refuses
        // every crossing; this refuses the ones nobody has vouched for.
        if (about == 2 && op == KEST_OP_CALL_HOST) {
            uint16_t door = kest_chunk_u16(chunk, in->at + 1);
            breaks = door >= module->extern_count ||
                     !module->externs[door].deterministic;
        }
        if (breaks) {
            *where = in->at;
            return (int32_t)in->which;
        }
        uint32_t callee =
            op == KEST_OP_CALL ? kest_chunk_u16(chunk, in->at + 1) : UINT32_MAX;
        in->at += kest_op_wide(op);
        if (callee < module->count && state[callee] == 0) {
            state[callee] = 1;
            inside[depth++] = (Reading){callee, 0};
        }
    }
    return -1;
}

static bool starts_at(const uint8_t *starts, uint32_t where) {
    return ((unsigned)starts[where / 8] >> (where % 8)) & 1u;
}

// What the `k`th number an instruction carries is: nought counts from the
// first. A number past the last it carries is a number.
static KestOperand operand_of(uint8_t op, uint32_t k) {
    return op <= KEST_OP_STOP && k < 5
               ? (KestOperand)kest_instructions[op].is[k]
               : KEST_OPERAND_NUMBER;
}

// Whether every number every instruction of a body carries is one the body or
// the module has, and every jump lands where an instruction starts: what the
// machine reads without asking, proved before it runs. Answers the code and
// says what was wrong into `said`, or answers NULL. A body whose instructions
// cannot be told apart has already been refused by the walk above this, which
// is what makes the table of where each one starts worth building.
static const char *names_only_what_is_there(const KestModule *module,
                                            const KestChunk *chunk,
                                            uint8_t *starts, char *said,
                                            size_t room) {
    memset(starts, 0, ((size_t)chunk->code_count + 8) / 8);
    for (uint32_t at = 0; at < chunk->code_count;
         at += kest_op_wide(chunk->code[at])) {
        starts[at / 8] = (uint8_t)(starts[at / 8] | (1u << (at % 8)));
    }
    // A call through a value costs the worst of the functions marked as one,
    // so one that is made a value of and not marked costs more than was said.
    for (uint32_t c = 0; c < chunk->constant_count; c++) {
        uint64_t which = (uint64_t)chunk->constants[c].integer;
        if (chunk->constant_classes[c] == KEST_CONST_FN &&
            (which >= module->count || !module->functions[which]->as_value)) {
            snprintf(said, room,
                     "constant %u makes a value of function %llu, which is "
                     "not marked as one",
                     c, (unsigned long long)which);
            return "K0408";
        }
    }
    for (uint32_t at = 0; at < chunk->code_count;) {
        uint8_t op = chunk->code[at];
        uint32_t wide = kest_op_wide(op);
        const char *name = kest_op_name(op);
        uint32_t previous = 0;
        for (uint32_t k = 0; k < (wide - 1) / 2; k++) {
            uint32_t value = kest_chunk_u16(chunk, at + 1 + 2 * k);
            const char *wrong = NULL;
            uint32_t has = 0;
            switch (operand_of(op, k)) {
            case KEST_OPERAND_NUMBER:
                break;
            case KEST_OPERAND_SLOT:
                has = chunk->slot_count;
                wrong = value < has ? NULL : "slot";
                break;
            case KEST_OPERAND_SLOT_RUN:
                has = chunk->slot_count;
                wrong = previous + value <= has ? NULL : "run of slots";
                break;
            case KEST_OPERAND_CONSTANT:
                has = chunk->constant_count;
                wrong = value < has ? NULL : "constant";
                break;
            case KEST_OPERAND_CONSTANT_RUN:
                has = chunk->constant_count;
                wrong = previous + value <= has ? NULL : "run of constants";
                break;
            case KEST_OPERAND_FUNCTION:
                has = module->count;
                wrong = value < has ? NULL : "function";
                break;
            case KEST_OPERAND_EXTERN:
                has = module->extern_count;
                wrong = value < has ? NULL : "door of the host";
                break;
            case KEST_OPERAND_LAYOUT:
                has = module->layout_count;
                wrong = value < has ? NULL : "layout";
                break;
            case KEST_OPERAND_FORWARD: {
                uint32_t lands = at + wide + value;
                if (lands >= chunk->code_count || !starts_at(starts, lands)) {
                    snprintf(said, room,
                             "`%s` at %u jumps to %u, where no instruction "
                             "starts",
                             name, at, lands);
                    return "K0409";
                }
                break;
            }
            case KEST_OPERAND_BACKWARD:
                if (value > at + wide ||
                    !starts_at(starts, at + wide - value)) {
                    snprintf(said, room,
                             "`%s` at %u jumps back %u, to where no "
                             "instruction starts",
                             name, at, value);
                    return "K0409";
                }
                break;
            }
            if (wrong != NULL) {
                snprintf(said, room,
                         "`%s` at %u names %s %u of the %u there are", name, at,
                         wrong,
                         operand_of(op, k) == KEST_OPERAND_SLOT_RUN ||
                                 operand_of(op, k) == KEST_OPERAND_CONSTANT_RUN
                             ? previous + value
                             : value,
                         has);
                return "K0408";
            }
            previous = value;
        }
        // Three read a run with a stride between its pieces, and what they
        // read last is the first plus the stride times the count, or, of the
        // two in the frame, as far into the last as they read of each.
        if (op == KEST_OP_CONST_AT || op == KEST_OP_LOAD_SLOTS ||
            op == KEST_OP_STORE_SLOTS) {
            uint32_t first = kest_chunk_u16(chunk, at + 1);
            uint32_t stride = kest_chunk_u16(chunk, at + 3);
            uint32_t count = kest_chunk_u16(chunk, at + 5);
            uint32_t reach = first + stride * count;
            if (op != KEST_OP_CONST_AT && count > 0) {
                reach = first + stride * (count - 1) +
                        kest_chunk_u16(chunk, at + 7);
            }
            uint32_t has = op == KEST_OP_CONST_AT ? chunk->constant_count
                                                  : chunk->slot_count;
            // A run of no rows has nothing an index can name, so the machine
            // refuses every index into one; and what the walk of kinds reads
            // for it is the first row's width all the same. Nothing compiles
            // to one, since a `[T; N]` holds at least one.
            if (op != KEST_OP_CONST_AT && count == 0) {
                snprintf(said, room, "`%s` at %u reads a run of no rows", name,
                         at);
                return "K0408";
            }
            if (reach > has) {
                snprintf(said, room,
                         "`%s` at %u reads to %u of the %u there are", name, at,
                         reach, has);
                return "K0408";
            }
        }
        // Two read an element into the frame at a slot, two write one out of
        // the frame from a slot, and one reads a piece of text, which is two:
        // what they reach is the slot and the width. The machine's own guard
        // asks this only in the build that checks itself.
        uint32_t into = UINT32_MAX;
        uint32_t width = 0;
        if (op == KEST_OP_INDEX_TO || op == KEST_OP_INDEX_TO_LL ||
            op == KEST_OP_INDEX_TO_LL_W || op == KEST_OP_ELEM_FROM_LL_W) {
            into = kest_chunk_u16(chunk, at + 3);
            width = module->layouts[kest_chunk_u16(chunk, at + 1)].slots;
        } else if (op == KEST_OP_ELEM_FROM || op == KEST_OP_ELEM_FROM_LL) {
            into = kest_chunk_u16(chunk, at + 5);
            width = module->layouts[kest_chunk_u16(chunk, at + 3)].slots;
        } else if (op == KEST_OP_TEXT_IN) {
            into = kest_chunk_u16(chunk, at + 1);
            width = 2;
        }
        if (into != UINT32_MAX && into + width > chunk->slot_count) {
            snprintf(said, room,
                     "`%s` at %u reaches to slot %u of the %u there are", name,
                     at, into + width, chunk->slot_count);
            return "K0408";
        }
        // And two that move what is on the stack by counts the machine does
        // not ask about: turning a run of none rolls one fewer than none,
        // which is every value there could be, and a piece taken past the
        // end of the value it is taken out of is whatever is above the top.
        // Found by changing instructions nobody's compiler wrote.
        if (op == KEST_OP_ROTATE && kest_chunk_u16(chunk, at + 1) == 0) {
            snprintf(said, room, "`%s` at %u turns a run of none", name, at);
            return "K0410";
        }
        if (op == KEST_OP_FIELD &&
            kest_chunk_u16(chunk, at + 1) + kest_chunk_u16(chunk, at + 3) >
                kest_chunk_u16(chunk, at + 5)) {
            snprintf(
                said, room, "`%s` at %u takes %u from %u of a value %u wide",
                name, at, kest_chunk_u16(chunk, at + 3),
                kest_chunk_u16(chunk, at + 1), kest_chunk_u16(chunk, at + 5));
            return "K0410";
        }
        at += wide;
    }
    return NULL;
}

// How many slots the instruction at `at` moves that no budget would hear of, or
// nought: more than a step is worth, and paid for neither by itself nor by a
// `weigh` in front of it.
static uint32_t moves_unpaid(const KestModule *module, const KestChunk *chunk,
                             uint32_t at, uint32_t weighed) {
    if ((kest_instructions[chunk->code[at]].weight & KEST_WEIGHS_WIDE) == 0) {
        return 0;
    }
    uint32_t moved = kest_op_moves(module, chunk, at);
    return moved > kest_moved_freely() && moved > weighed ? moved : 0;
}

// Where the operand stack stands at every instruction a body can reach, by
// walking every path from the first: an instruction is reached at one depth
// or it is refused, never takes more than is there, never leaves more than the
// body was given room for, and a `return` hands back exactly what the
// declaration says with nothing under it. The machine moves `top` without
// asking any of that, so this is what makes an operand an operand. What cannot
// be reached is not walked, because nothing runs it.
static const char *stack_on_every_path(const KestModule *module,
                                       const KestChunk *chunk, uint32_t *depth,
                                       uint32_t *work, char *said,
                                       size_t room) {
    // Wider than any depth: a body may be given room for 65535 slots and
    // reach every one of them, and a place reached at the depth that meant
    // not yet reached was walked again every time a way arrived at it, with
    // nothing held against the depth it arrived with.
    const uint32_t unknown = UINT32_MAX;
    for (uint32_t at = 0; at < chunk->code_count; at++) {
        depth[at] = unknown;
    }
    uint32_t waiting = 0;
    if (chunk->code_count > 0) {
        uint32_t unpaid = moves_unpaid(module, chunk, 0, 0);
        if (unpaid > 0) {
            snprintf(said, room, "the first instruction moves %u slots unpaid",
                     unpaid);
            return "K0410";
        }
        depth[0] = 0;
        work[waiting++] = 0;
    }
    while (waiting > 0) {
        uint32_t at = work[--waiting];
        while (true) {
            uint8_t op = chunk->code[at];
            uint32_t wide = kest_op_wide(op);
            const char *name = kest_op_name(op);
            uint32_t here = depth[at];
            uint32_t takes = 0;
            uint32_t gives = 0;
            const char *why = kest_op_stack(module, chunk, at, &takes, &gives);
            if (why != NULL) {
                snprintf(said, room, "`%s` at %u %s", name, at, why);
                return "K0410";
            }
            if (takes > here) {
                snprintf(said, room,
                         "`%s` at %u takes %u slot(s) and %u are there", name,
                         at, takes, here);
                return "K0410";
            }
            uint32_t after = here - takes + gives;
            if (after > chunk->stack_needed) {
                snprintf(said, room,
                         "`%s` at %u leaves %u slot(s) where the body was "
                         "given room for %u",
                         name, at, after, chunk->stack_needed);
                return "K0410";
            }
            if (op == KEST_OP_RETURN) {
                if (here != takes || takes != chunk->result_slots) {
                    snprintf(said, room,
                             "`return` at %u gives back %u slot(s) of %u "
                             "where the declaration gives %u",
                             at, takes, here, chunk->result_slots);
                    return "K0410";
                }
                break;
            }
            if (op == KEST_OP_STOP || op == KEST_OP_BROKEN) {
                break;
            }
            // Where it may go besides the next instruction, and whether the
            // next is one of the places at all.
            uint32_t lands = UINT32_MAX;
            bool falls = op != KEST_OP_JUMP && op != KEST_OP_LOOP;
            for (uint32_t k = 0; k < (wide - 1) / 2; k++) {
                uint32_t value = kest_chunk_u16(chunk, at + 1 + 2 * k);
                if (operand_of(op, k) == KEST_OPERAND_FORWARD) {
                    lands = at + wide + value;
                } else if (operand_of(op, k) == KEST_OPERAND_BACKWARD) {
                    lands = at + wide - value;
                }
            }
            if (lands != UINT32_MAX) {
                uint32_t unpaid = moves_unpaid(module, chunk, lands, 0);
                if (unpaid > 0) {
                    snprintf(said, room,
                             "`%s` at %u goes past what the %u slots moved at "
                             "%u cost",
                             name, at, unpaid, lands);
                    return "K0410";
                }
                if (depth[lands] == unknown) {
                    depth[lands] = after;
                    work[waiting++] = lands;
                } else if (depth[lands] != after) {
                    snprintf(said, room,
                             "`%s` at %u arrives at %u with %u slot(s) where "
                             "another way arrives with %u",
                             name, at, lands, after, depth[lands]);
                    return "K0410";
                }
            }
            if (!falls) {
                break;
            }
            uint32_t next = at + wide;
            if (next >= chunk->code_count) {
                snprintf(said, room, "`%s` at %u runs off the end", name, at);
                return "K0410";
            }
            uint32_t unpaid = moves_unpaid(
                module, chunk, next,
                op == KEST_OP_WEIGH ? kest_chunk_u16(chunk, at + 1) : 0);
            if (unpaid > 0) {
                snprintf(said, room,
                         "`%s` at %u moves %u slots and nothing in front of it "
                         "says what that costs",
                         kest_op_name(chunk->code[next]), next, unpaid);
                return "K0410";
            }
            if (depth[next] != unknown) {
                if (depth[next] != after) {
                    snprintf(said, room,
                             "`%s` at %u arrives at %u with %u slot(s) where "
                             "another way arrives with %u",
                             name, at, next, after, depth[next]);
                    return "K0410";
                }
                break;
            }
            depth[next] = after;
            at = next;
        }
    }
    return NULL;
}

// That a budget hears of every way through a body: see `KEST_STEP_WEIGHS`.
// Every jump goes forward but those back, so the instructions read in the order
// they stand in have every way to each of them read before it.
static const char *paid_on_every_path(const KestModule *module,
                                      const KestChunk *chunk,
                                      const uint32_t *depth, uint32_t *owed,
                                      char *said, size_t room) {
    memset(owed, 0, sizeof(uint32_t) * chunk->code_count);
    for (uint32_t at = 0; at < chunk->code_count;) {
        uint8_t op = chunk->code[at];
        uint32_t next = at + kest_op_wide(op);
        // What nothing reaches does not run.
        if (depth[at] != UINT32_MAX) {
            uint32_t weighs = owed[at] + kest_op_weight(module, chunk, at);
            uint32_t most = kest_op_most_owed(op);
            uint32_t owes = kest_op_still_owed(chunk, at, weighs);
            for (uint32_t k = 0; k < (next - at - 1) / 2; k++) {
                uint32_t goes = kest_chunk_u16(chunk, at + 1 + 2 * k);
                if (operand_of(op, k) == KEST_OPERAND_FORWARD &&
                    owed[next + goes] < owes) {
                    owed[next + goes] = owes;
                } else if (operand_of(op, k) == KEST_OPERAND_BACKWARD) {
                    most = owed[next - goes] + KEST_STEP_WEIGHS;
                }
            }
            if (weighs > most) {
                snprintf(said, room,
                         "the way to `%s` at %u owes %u for what it weighs, "
                         "and %u is the most",
                         kest_op_name(op), at, weighs, most);
                return "K0410";
            }
            if (op != KEST_OP_JUMP && op != KEST_OP_LOOP &&
                op != KEST_OP_RETURN && op != KEST_OP_STOP &&
                op != KEST_OP_BROKEN) {
                owed[next] = owed[next] > owes ? owed[next] : owes;
            }
        }
        at = next;
    }
    return NULL;
}

// What a slot can be holding, as far as a walk of the code can say. The
// machine keeps nothing beside a value that says what it is: a slot is eight
// bytes read as a number, as where a piece of text is, or as a handle, by
// whichever instruction reads it. So what one holds is proved here, before
// anything runs, for every slot at every instruction a body can reach.
typedef enum {
    // Nothing this body wrote: what the frame before it left there, which may
    // be an address, and reading one is a value made out of the machine.
    HOLDS_JUNK,
    // Nought, which every kind below but an address reads safely: an empty
    // piece of text, a handle to nothing that every door refuses, the number.
    HOLDS_ZERO,
    HOLDS_NUMBER,
    // Where a piece of text is. The slot after it says how long it is, and
    // the two are read as one by every instruction that reads text.
    HOLDS_TEXT,
    HOLDS_LENGTH,
    // An array or a store the machine made, or nought, and what it holds.
    HOLDS_ARRAY,
    HOLDS_STORE,
    // Where an element is inside an array, and what is there.
    HOLDS_ADDRESS,
    // Which function of the program this is, and the type it is called as.
    HOLDS_FUNCTION,
    // The tag of an enum, with which of its cases it can be, and a slot of
    // what the case carries, which is what the tag that many slots before it
    // says it is.
    HOLDS_TAG,
    HOLDS_PAYLOAD,
    // One of several of those: moved and kept, never read as any of them.
    HOLDS_ANY,
} Holds;

// What a slot holds and, for an array, a store, an address or a function, one
// more than the layout of what is in it, at it or what it is called as, nought
// where that is not known. A function known to be exactly one of the
// program's says which with `EXACTLY` beside its number instead. An address
// stepped along a run of things inside what it was at says the step and how
// many in the top half.
typedef uint64_t Kind;
#define KIND(holds, of) ((Kind)(holds) | ((Kind)(of) << 8))
#define HOLDS_OF(kind) ((Holds)((kind) & 0xFFu))
#define LAID_OF(kind) ((uint32_t)(((kind) >> 8) & 0xFFFFFFu))
#define STEPPED(kind) ((uint32_t)((kind) >> 32))
// What the body made holds, in the top byte of the top half, how deep it was
// made: one, and one more for each block of working memory open there. What was
// there before the body says out of which slot it was handed it came, from
// `HANDED` on, or `NOBODYS` where it is written in the program; nought is
// anyone's. It is said of text, its length, an array, a store, and an enum's
// tag and what its cases carry, whose own counts -- the cases a tag can be,
// which slot of a case -- are in the three bytes below.
#define CAME_FROM(kind) ((uint32_t)((kind) >> 56))
#define HANDED 0x40u
#define NOBODYS 0x7Fu
#define THE_HOSTS 0x3Fu
#define MADE(came) ((came) >= THE_HOSTS ? 0u : (came))
#define DEPTH_OF(kind) MADE(CAME_FROM(kind))
#define BELOW_DEPTH(kind) (STEPPED(kind) & 0xFFFFFFu)
// The cases a tag can be, one bit each up to the last, which stands for that
// case and every case after it: a set is never narrowed past what it knows.
#define ALL_CASES 0xFFFFFFu
#define LAST_CASE 23u
// A tag is laid as which enum it is, in the low nine bits (the verifier keeps
// at most `KEST_MOST_ENUMS` of them), and above that one more than the case it
// is exactly, or nought: what a test against a case past the last bit says on
// the way it was equal, and what a value made with that case is, which the
// set alone cannot say.
_Static_assert(KEST_MOST_ENUMS < 0x200u, "an enum's number fits in nine bits");
#define ENUM_OF(kind) (LAID_OF(kind) & 0x1FFu)
#define EXACT_OF(kind) (LAID_OF(kind) >> 9)
#define MOST_EXACT 0x7FFEu

// The bit that says a tag can be case `c`.
static uint32_t case_bit(uint32_t c) {
    return 1u << (c < LAST_CASE ? c : LAST_CASE);
}

// A tag of the same enum as `tag`, as deep, that can be `cases` and is
// exactly `exact`.
static Kind tag_as(Kind tag, uint32_t cases, uint32_t exact) {
    Kind kept = tag & ~((Kind)ALL_CASES << 32) & ~((Kind)0x7FFFu << 17);
    return kept | ((Kind)(cases & ALL_CASES) << 32) |
           ((Kind)(exact & 0x7FFFu) << 17);
}
// Where a piece of text is and how long it is, with `PAIRED` beside each where
// the two are one piece's: the length in the slot after the text, both marked,
// and marked only where both were made or moved together. A slot moved on its
// own, or a run cut between the two, is no longer marked.
#define PAIRED 1u
#define TEXT_KIND KIND(HOLDS_TEXT, PAIRED)
#define LENGTH_KIND KIND(HOLDS_LENGTH, PAIRED)
#define EXACTLY 0x800000u
// And an address says where the array came from that it points into, above the
// layout of what it is at.
#define AT_BITS 17u
#define AT_OF(kind) (LAID_OF(kind) & ((1u << AT_BITS) - 1u))
#define AT_CAME_FROM(kind) (LAID_OF(kind) >> AT_BITS)
#define MOST_REGIONS 0x3Du
#define ADDRESS(of, came)                                                      \
    KIND(HOLDS_ADDRESS, ((of) & ((1u << AT_BITS) - 1u)) | (came) << AT_BITS)
// What was said of one slot is the deepest something in it was made. An array
// or a store has to be asked the other way round too, when something is put
// into it: how old the oldest is that it may be, in the same seven bits, with
// `THE_HOSTS` for one that the host kept. It says which place it is of, and
// what is read out of it is found by that. All of it is a word, and a slot
// says the number of one: a text does, an array, a store, and what a case
// carries, which says it of all that is in it.
#define MOST_PLACES 0xFFFFu
#define MOST_WORDS 0x7FFFFFu
// The place of anything, and that of nothing: what is no array and no store.
#define ANY_PLACE 0u
#define NO_PLACE 1u
// The words that are there before a body says any: of what may be anything, of
// what is nobody's, and of a text that may be anyone's.
#define ANY_WORD 0u
#define NO_WORD 1u
#define ANY_TEXT 2u
// How many ways may have met in a place that is not used yet. One more makes
// them one.
#define MOST_EITHER 16u
// Which slot of a case, for what one carries.
#define CASE_SLOT(kind) (STEPPED(kind) & 0xFFFFu)
// And a function type nothing laid out says which with `NAMED` beside its
// number among the types the walk has named.
#define NAMED 0x400000u

// All the arrays and stores of a body that may be one are of one place, which
// `joined` leads to. It says what is in them, and nothing of what they are
// themselves: `inside` is the place of those in them, or nought before any is
// asked for, `oldest` the oldest of those, and `whose` of whose slots those are
// that were there before. `texts` is the same of the pieces of text in them,
// and `newest` the newest of each kind that went in. `read` where something was
// read out by it: more of any of these after that has the body walked again.
//
// One that is `either` of two is where two ways met, and is made one with both
// as soon as it is used. A slot that serves another name after that never is.
typedef struct {
    uint32_t either[2];
    // How many ways met in it, and the next to be made one, for one that waits.
    uint32_t met;
    uint32_t next;
    uint32_t joined;
    uint32_t inside;
    uint64_t whose;
    uint64_t texts;
    uint8_t oldest;
    uint8_t newest[2];
    bool read;
} Place;

// What a slot says of its own value: of whose slots it is, all that it may be,
// and of an array or a store the place and how old the oldest is that it may
// be. A word never changes and is there once, so no place that it names, and
// nothing that lies beside the value there, has a part in whose it is.
typedef struct {
    uint64_t of;
    uint32_t place;
    uint32_t oldest;
} Word;

// What an address says beside where the array came from: which run it steps
// over, and the number of the array's word. It does not change either: `next`
// is one more than the one before it that the instruction at `at` made, or
// nought.
typedef struct {
    uint32_t stepped;
    uint32_t word;
    uint32_t at;
    uint32_t next;
} Address;

// One slot of what a call is handed, with something of the heap's in it, and
// what its parameter holds.
typedef struct {
    KestInside held;
    uint64_t slot;
    Word word;
    unsigned kinds;
    uint32_t came;
} Held;

typedef struct {
    // Whether any body of the module has a block of working memory. Nothing
    // here is asked for, or kept, where none has.
    bool asked;
    // Whether the host may hand over an array or a store it kept.
    bool host_keeps;
    bool again;
    bool starved;
    KestArena *scratch;
    // The first few are here, which is all of most bodies.
    Place few[8];
    Place *all;
    uint32_t count;
    uint32_t room;
    // The words, and by what each says one more than its number, or nought.
    Word few_words[16];
    Word *words;
    uint32_t word_count;
    uint32_t word_room;
    uint32_t *by_word;
    uint32_t by_word_room;
    Address *addresses;
    uint32_t address_count;
    uint32_t address_room;
    // One more than which of either each instruction makes, or nought, and
    // what the call that is asked about is handed. Neither is there before a
    // body wants it.
    uint32_t *by_at;
    uint32_t places;
    Held *handed;
    uint32_t wide;
    // The places of those that the host may have kept: see `ByType`.
    uint32_t kept[64];
} Origins;

// What the walk of what every slot holds keeps between bodies: the module,
// and every enum a tag has named, by number -- an enum inside a struct has no
// layout of its own, and a tag names the type it is of.
typedef struct {
    const KestModule *module;
    const KestType **enums;
    uint32_t enum_count;
    uint32_t enum_room;
    // Whether the body asked for one more than there is room for.
    bool enums_full;
    // The function types met that the program lays out no layout for, in the
    // same arena as what is inside a type.
    const KestType **functions;
    uint32_t function_count;
    uint32_t function_room;
    // What proving is counted against, beside everything else compiling
    // does: a walk goes over a place once for every way into it that says
    // something new, which is more than once.
    KestDiags *diags;
    // What the types hold that a call hands over.
    KestInsides insides;
    Origins origins;
} Verifying;

// Whether two types are one type. `kest_type_equal` asks whether the first
// fits where the second is wanted, which is not the same thing for a function
// type: one that promises more fits where one that promises less is wanted.
// Where a type is the type of what a place holds -- the element of an array
// or a store, an enum read by its cases, a layout found for a type -- it is
// read and written both, as the checker holds element and type arguments, so
// it is asked both ways round.
static bool one_type(const KestType *a, const KestType *b) {
    return a == b || (a != NULL && b != NULL && kest_type_equal(a, b) &&
                      kest_type_equal(b, a));
}

// One more than the number of a type among the ones named so far, naming it
// if it is new; nought when there is no more room, which reads what it holds
// as one of several things.
static uint32_t enum_number(Verifying *v, const KestType *type) {
    for (uint32_t i = 0; i < v->enum_count; i++) {
        if (v->enums[i] == type) {
            return i + 1;
        }
    }
    for (uint32_t i = 0; i < v->enum_count; i++) {
        if (one_type(v->enums[i], type)) {
            return i + 1;
        }
    }
    if (v->enums == NULL || v->enum_count == v->enum_room) {
        v->enums_full = v->enums != NULL;
        return 0;
    }
    v->enums[v->enum_count++] = type;
    return v->enum_count;
}

// What a slot says of a function type that nothing laid out, or nought where
// there is no room for it.
static uint32_t function_named(Verifying *v, const KestType *type) {
    kest_diags_looked(v->diags, v->function_count);
    for (uint32_t i = 0; i < v->function_count; i++) {
        if (one_type(v->functions[i], type)) {
            return NAMED | (i + 1);
        }
    }
    if (v->function_count == v->function_room) {
        uint32_t room = v->function_room == 0 ? 16 : v->function_room * 2;
        const KestType **grown =
            room >= NAMED
                ? NULL
                : KEST_ARENA_ARRAY(v->insides.arena, const KestType *, room);
        if (grown == NULL) {
            return 0;
        }
        if (v->function_count > 0) {
            memcpy(grown, v->functions, sizeof *grown * v->function_count);
        }
        v->functions = grown;
        v->function_room = room;
    }
    v->functions[v->function_count++] = type;
    return NAMED | v->function_count;
}

// Whether a kind holds something the heap was asked for, which a block of
// working memory gives back when it closes.
static bool made_on_the_heap(Holds holds) {
    return holds == HOLDS_TEXT || holds == HOLDS_LENGTH ||
           holds == HOLDS_ARRAY || holds == HOLDS_STORE || holds == HOLDS_TAG ||
           holds == HOLDS_PAYLOAD;
}

// A kind made at least `depth` blocks deep.
static Kind deeper_of(Kind kind, uint32_t came) {
    if (!made_on_the_heap(HOLDS_OF(kind)) || DEPTH_OF(kind) > MADE(came)) {
        return kind;
    }
    return (kind & ~((Kind)0xFFu << 56)) | ((Kind)(came & 0xFFu) << 56);
}

// Where something came from that came from either: where the deeper was made,
// and of two that were there before, the one, or anyone's.
static uint32_t came_from_either(uint32_t a, uint32_t b) {
    if (MADE(a) != MADE(b)) {
        return MADE(a) > MADE(b) ? a : b;
    }
    if (a == b || b == NOBODYS) {
        return a;
    }
    return a == NOBODYS ? b : 0u;
}

static uint32_t came_from(Kind a, Kind b) {
    return came_from_either(CAME_FROM(a), CAME_FROM(b));
}

static bool same_enum(const Verifying *v, uint32_t a, uint32_t b) {
    return a == b ||
           (a != 0 && b != 0 && one_type(v->enums[a - 1], v->enums[b - 1]));
}

static const char *const HOLDS_NAMES[] = {
    "nothing this body wrote",
    "nought",
    "a number",
    "text",
    "the length of text",
    "an array",
    "a store",
    "an address",
    "a function",
    "a tag",
    "what a case carries",
    "one of several things",
};

typedef struct {
    const KestModule *module;
    Verifying *v;
    const KestChunk *chunk;
    // The body's own slots and then the operand stack, as far down as it is.
    // Read here, and written by `lay` alone.
    const Kind *now;
    Kind *written;
    uint32_t depth;
    // Room for what a value holds, as wide as the widest layout, and for a
    // run of slots being moved, as wide as a frame.
    Kind *laid;
    uint32_t laid_room;
    Kind *spare;
    // What the cases of an enum being asked about carry, each slot at the
    // place in the frame it is asked of.
    Kind *carried;
    // A row of a run, while it is held to another.
    Kind *row;
    // How many blocks of working memory are open here.
    uint32_t region;
    // One more than the layout of the value the instruction finishes making,
    // or nought.
    uint32_t made;
    uint32_t at;
    const char *name;
    char *said;
    size_t room;
    // Whose arrays and stores, of the slots the body was handed, went into
    // another's.
    uint64_t laid_in;
} Kinds;

// Whether two layouts are one type. The same type is one layout; two copies of
// a shape the compiler made separately are the same shape. Asked both ways
// round, as `one_type` says: an array of functions promising `deterministic`
// is not an array of plain ones, or a body handed it could push a plain one
// in.
static bool same_laid(const KestModule *module, uint32_t a, uint32_t b) {
    if (a == b) {
        return true;
    }
    if (a == 0 || b == 0) {
        return false;
    }
    const KestType *one = module->layout_types[a - 1];
    const KestType *two = module->layout_types[b - 1];
    return one_type(one, two);
}

// Whether a value of one function type may be held as another: called alike,
// and promising at least what the other promises. It is the checker's own
// question (`kest_type_equal` asks whether the first fits where the second is
// wanted), so a slot is held to what the source was. A call through a value
// is proved to keep its body's promises by the type it is called as, which
// is only true if no function became a value of that type without them.
static bool function_fits(const KestType *given, const KestType *wanted) {
    return given != NULL && wanted != NULL && given->tag == KEST_T_FN &&
           wanted->tag == KEST_T_FN && kest_type_equal(given, wanted);
}

// Whether a function of the program is called as a function type, and keeps
// every promise the type makes.
static bool chunk_called_as(const KestModule *module, const KestChunk *callee,
                            const KestType *type) {
    if (type == NULL || type->tag != KEST_T_FN ||
        type->param_count != callee->takes_count) {
        return false;
    }
    if ((type->no_alloc && !callee->no_alloc) ||
        (type->no_host && !callee->no_host) ||
        (type->deterministic && !callee->deterministic)) {
        return false;
    }
    for (uint32_t p = 0; p < type->param_count; p++) {
        const KestType *taken = module->layout_types[callee->takes[p]];
        if (taken == NULL || !kest_type_equal(type->params[p], taken)) {
            return false;
        }
    }
    if (callee->result_slots > 0) {
        const KestType *given = module->layout_types[callee->gives];
        return type->result != NULL && given != NULL &&
               kest_type_equal(given, type->result);
    }
    return type->result == NULL || type->result->tag == KEST_T_VOID;
}

// The function type a slot holding a function says it is called as, or NULL
// where it says exactly which function instead, or nothing.
static const KestType *function_type(const Verifying *v, uint32_t of) {
    if (of == 0 || (of & EXACTLY)) {
        return NULL;
    }
    if (of & NAMED) {
        uint32_t which = of & ~NAMED;
        return which == 0 || which > v->function_count
                   ? NULL
                   : v->functions[which - 1];
    }
    return v->module->layout_types[of - 1];
}

// Whether what a slot holding a function says it is is called as `type`.
static bool function_as(const Verifying *v, uint32_t of, const KestType *type) {
    const KestModule *module = v->module;
    if (of == 0) {
        return false;
    }
    if (of & EXACTLY) {
        uint32_t which = of & ~EXACTLY;
        return which < module->count &&
               chunk_called_as(module, module->functions[which], type);
    }
    return function_fits(function_type(v, of), type);
}

// Whether a value of a function type may be held as one function of the
// program: called alike, and promising at least what that function does. It is
// `chunk_called_as` the other way round.
static bool type_fits_chunk(const KestModule *module, const KestType *type,
                            const KestChunk *callee) {
    if (type == NULL || type->tag != KEST_T_FN ||
        type->param_count != callee->takes_count) {
        return false;
    }
    if ((callee->no_alloc && !type->no_alloc) ||
        (callee->no_host && !type->no_host) ||
        (callee->deterministic && !type->deterministic)) {
        return false;
    }
    for (uint32_t p = 0; p < type->param_count; p++) {
        const KestType *taken = module->layout_types[callee->takes[p]];
        if (taken == NULL || !kest_type_equal(taken, type->params[p])) {
            return false;
        }
    }
    if (callee->result_slots > 0) {
        const KestType *given = module->layout_types[callee->gives];
        return type->result != NULL && given != NULL &&
               kest_type_equal(type->result, given);
    }
    return type->result == NULL || type->result->tag == KEST_T_VOID;
}

// Whether one function of the program may be held as another: it keeps every
// promise the other does, takes whatever the other takes, and gives what the
// other gives. It is `function_fits` between two functions of the program, so
// what a join of two of them is said to be is what the checker typed it as.
// What fits differs only in the promises of a function type inside it, which
// is a handle either way, so a call laid out for one is laid out for both.
static bool chunk_fits(const KestModule *module, const KestChunk *one,
                       const KestChunk *two) {
    if (one->takes_count != two->takes_count ||
        one->result_slots != two->result_slots) {
        return false;
    }
    if ((two->no_alloc && !one->no_alloc) || (two->no_host && !one->no_host) ||
        (two->deterministic && !one->deterministic)) {
        return false;
    }
    for (uint32_t p = 0; p < one->takes_count; p++) {
        const KestType *wanted = module->layout_types[two->takes[p]];
        const KestType *taken = module->layout_types[one->takes[p]];
        if (wanted == NULL || taken == NULL ||
            !kest_type_equal(wanted, taken)) {
            return false;
        }
    }
    if (one->result_slots == 0) {
        return true;
    }
    const KestType *given = module->layout_types[one->gives];
    const KestType *wanted = module->layout_types[two->gives];
    return given != NULL && wanted != NULL && kest_type_equal(given, wanted);
}

static uint32_t laid_for(const Verifying *v, const KestType *type);

// What a function that gives nothing gives, as a type.
static const KestType GIVES_NOTHING = {.tag = KEST_T_VOID};

// Whether a type says all of itself. `kest_type_equal` lets one that is not
// there, one that is a mistake and a name standing for one be anything, which
// the checker says once and goes on from, and which proves nothing here.
static bool says_all(const KestType *type) {
    if (type == NULL || type->tag == KEST_T_ERROR ||
        type->tag == KEST_T_PARAM) {
        return false;
    }
    switch (type->tag) {
    case KEST_T_ARRAY:
    case KEST_T_FIXED:
    case KEST_T_REF:
    case KEST_T_STORE:
    case KEST_T_OPTIONAL:
        return says_all(type->element);
    case KEST_T_FN:
        for (uint32_t i = 0; i < type->param_count; i++) {
            if (!says_all(type->params[i])) {
                return false;
            }
        }
        return says_all(type->result);
    case KEST_T_ERROR:
    case KEST_T_VOID:
    case KEST_T_BOOL:
    case KEST_T_INT:
    case KEST_T_FLOAT:
    case KEST_T_TEXT:
    case KEST_T_STRUCT:
    case KEST_T_ENUM:
    case KEST_T_FLAGS:
    case KEST_T_MODULE:
    case KEST_T_PARAM:
        return true;
    }
    return false;
}

// What a slot holding a function is as a type, made where it says which
// function it is, or NULL.
static KestType *type_held(Verifying *v, uint32_t of) {
    const KestModule *module = v->module;
    if (!(of & EXACTLY)) {
        return (KestType *)function_type(v, of);
    }
    uint32_t which = of & ~EXACTLY;
    if (which >= module->count) {
        return NULL;
    }
    const KestChunk *chunk = module->functions[which];
    KestArena *arena = v->insides.arena;
    KestType *type = KEST_ARENA_NEW(arena, KestType);
    KestType **params = KEST_ARENA_ARRAY(
        arena, KestType *, chunk->takes_count == 0 ? 1 : chunk->takes_count);
    if (type == NULL || params == NULL) {
        return NULL;
    }
    for (uint32_t p = 0; p < chunk->takes_count; p++) {
        params[p] = (KestType *)module->layout_types[chunk->takes[p]];
    }
    type->tag = KEST_T_FN;
    type->params = params;
    type->param_count = chunk->takes_count;
    type->result = (KestType *)(chunk->result_slots == 0
                                    ? &GIVES_NOTHING
                                    : module->layout_types[chunk->gives]);
    type->no_alloc = chunk->no_alloc;
    type->no_host = chunk->no_host;
    type->deterministic = chunk->deterministic;
    type->slots = 1;
    return type;
}

// What two slots holding functions are where neither fits the other: of the
// type the checker gives a value that is one of the two, or nothing a call can
// be made through.
static uint32_t both_as(Verifying *v, uint32_t a, uint32_t b) {
    KestType *one = type_held(v, a);
    KestType *two = type_held(v, b);
    if (!says_all(one) || !says_all(two)) {
        return 0;
    }
    const KestType *both = kest_either_of(v->insides.arena, one, two);
    if (both == NULL || !function_fits(one, both) ||
        !function_fits(two, both)) {
        return 0;
    }
    uint32_t laid = laid_for(v, both);
    return laid == 0 ? function_named(v, both) : laid;
}

// What two slots holding functions are between them: the one both are called
// as, or nothing a call can be made through.
static uint32_t functions_joined(Verifying *v, uint32_t a, uint32_t b) {
    const KestModule *module = v->module;
    if (a == b || a == 0 || b == 0) {
        return a == b ? a : 0;
    }
    // Two functions where either may arrive are said to be the one that
    // promises less, because a call is proved by what is said here: said to
    // be the one that promises more, a call through the other was proved
    // against promises it does not make. Two that each promise what the
    // other does not are of the type that promises what both do.
    // Two functions of the program are the one the other fits, which is the
    // one that promises less and takes the least: a call proved for that one
    // is proved for the other.
    if ((a & EXACTLY) && (b & EXACTLY)) {
        uint32_t one = a & ~EXACTLY;
        uint32_t two = b & ~EXACTLY;
        if (one >= module->count || two >= module->count) {
            return 0;
        }
        if (chunk_fits(module, module->functions[two],
                       module->functions[one])) {
            return a;
        }
        return chunk_fits(module, module->functions[one],
                          module->functions[two])
                   ? b
                   : both_as(v, a, b);
    }
    // One function and a value of a type: the type, where the function
    // fits it; and where the type fits the function instead, which is where
    // the function promises less, the function. A call proved against that
    // function's promises is proved for anything of the type, which makes
    // all of them; and anything the function fits, a value that fits the
    // function fits too. That is the checker's `if` again, typed as the arm
    // that promises less.
    if ((a & EXACTLY) || (b & EXACTLY)) {
        uint32_t exact = (a & EXACTLY) ? a : b;
        uint32_t typed = (a & EXACTLY) ? b : a;
        uint32_t which = exact & ~EXACTLY;
        if (function_as(v, exact, function_type(v, typed))) {
            return typed;
        }
        return which < module->count &&
                       type_fits_chunk(module, function_type(v, typed),
                                       module->functions[which])
                   ? exact
                   : both_as(v, a, b);
    }
    // Two types, the same way: the one the other fits, which is the one
    // that promises less, as the checker types an `if` whose other arm fits
    // the first.
    if (function_fits(function_type(v, a), function_type(v, b))) {
        return b;
    }
    return function_fits(function_type(v, b), function_type(v, a))
               ? a
               : both_as(v, a, b);
}

// One more than the layout of a type, or nought where the program laid none.
static uint32_t laid_for(const Verifying *v, const KestType *type) {
    const KestModule *module = v->module;
    if (type == NULL) {
        return 0;
    }
    int32_t laid = kest_module_laid_out(module, type);
    if (laid >= 0) {
        return (uint32_t)laid + 1u;
    }
    kest_diags_looked(v->diags, module->layout_count);
    for (uint32_t i = 0; i < module->layout_count; i++) {
        const KestType *known = module->layout_types[i];
        if (known != NULL && one_type(known, type)) {
            return i + 1;
        }
    }
    return 0;
}

static Kind case_holds(Verifying *v, const KestType *type, uint32_t c,
                       uint32_t k, bool flat);

// Whether nought in slot `k` of an enum is what that slot is read as through
// any case: a number, text, a length, an array, a store, a function value or
// a tag of an enum inside it are each nought; an address is none. Nought as a
// function is the first function, which a call enters only if it is of the
// type the call names.
static bool zero_carried(Verifying *v, uint32_t laid, uint32_t k,
                         uint32_t deep) {
    const KestType *type =
        laid == 0 || laid > v->enum_count ? NULL : v->enums[laid - 1];
    if (type == NULL || deep == 0) {
        return false;
    }
    for (uint32_t c = 0; c < type->case_count; c++) {
        Kind one = case_holds(v, type, c, k, false);
        Holds is = HOLDS_OF(one);
        if (is == HOLDS_ADDRESS ||
            (is == HOLDS_PAYLOAD &&
             !zero_carried(v, ENUM_OF(one), CASE_SLOT(one), deep - 1))) {
            return false;
        }
    }
    return true;
}

// Whether the oldest that something may be was there before the body.
static bool before_it(uint32_t oldest) {
    return oldest != NOBODYS && MADE(oldest) == 0;
}

// How deep the oldest was made, for asking what goes into it: past all that is
// made where there is none.
static uint32_t oldest_deep(uint32_t oldest) {
    return oldest == NOBODYS ? NOBODYS : MADE(oldest);
}

// The oldest of two that something may be. Nothing is no older than any.
static uint32_t older_of(uint32_t a, uint32_t b) {
    if (a == b || b == NOBODYS) {
        return a;
    }
    if (a == NOBODYS) {
        return b;
    }
    if (a == THE_HOSTS || b == THE_HOSTS) {
        return THE_HOSTS;
    }
    if (MADE(a) == 0 && MADE(b) == 0) {
        return 0;
    }
    return MADE(a) < MADE(b) ? a : b;
}

// Which of the slots a body was handed something came out of.
static uint64_t whose(uint32_t came) {
    if (came == 0) {
        return KEST_ANY_SLOT;
    }
    return came < HANDED || came == NOBODYS ? 0
                                            : (uint64_t)1 << (came - HANDED);
}

static uint32_t root_of(Origins *o, uint32_t node) {
    while (o->all[node].joined != node) {
        o->all[node].joined = o->all[o->all[node].joined].joined;
        node = o->all[node].joined;
    }
    return node;
}

// Whether a place is one, or either of several of which one is.
static bool may_be(Origins *o, uint32_t node, uint32_t which) {
    which = root_of(o, which);
    node = root_of(o, node);
    while (node != which) {
        const Place *one = &o->all[node];
        // The second is what the first of them met last.
        if (one->either[0] == 0 || root_of(o, one->either[1]) == which) {
            return one->either[0] != 0;
        }
        node = root_of(o, one->either[0]);
    }
    return true;
}

// Room for one more of `size` bytes after `count` of them.
static void *grown(Origins *o, void *all, uint32_t count, uint32_t *room,
                   size_t size, size_t align) {
    if (count < *room) {
        return all;
    }
    uint32_t wide = *room == 0 ? 64 : *room * 2;
    void *made = kest_arena_alloc(o->scratch, size * wide, align);
    if (made == NULL) {
        o->starved = true;
        return NULL;
    }
    if (count > 0) {
        memcpy(made, all, size * count);
    }
    *room = wide;
    return made;
}

// What each instruction made, which a body that makes nothing never asks for.
static bool has_places(Origins *o) {
    if (o->by_at == NULL) {
        o->by_at = KEST_ARENA_ARRAY(o->scratch, uint32_t, o->places + 1);
        if (o->by_at == NULL) {
            o->starved = true;
            return false;
        }
        memset(o->by_at, 0, sizeof(uint32_t) * (o->places + 1));
    }
    return true;
}

// A new place, or nought, which is that of anything: what goes into one of
// those may have gone into any, and what comes out may be the oldest there is.
static uint32_t new_place(Origins *o) {
    if (o->count > MOST_PLACES || o->starved) {
        return 0;
    }
    Place *all =
        grown(o, o->all, o->count, &o->room, sizeof(Place), _Alignof(Place));
    if (all == NULL) {
        return 0;
    }
    o->all = all;
    all[o->count] = (Place){.joined = o->count, .oldest = NOBODYS};
    return o->count++;
}

// Two origins that may be one are one from here on, and so is what is inside.
static uint32_t made_one(Origins *o, uint32_t a, uint32_t b) {
    uint32_t first = UINT32_MAX;
    for (;;) {
        a = root_of(o, a);
        b = root_of(o, b);
        if (first == UINT32_MAX) {
            first = a < b ? a : b;
        }
        if (a == b) {
            return root_of(o, first);
        }
        // That of nothing is no other's.
        if (a == NO_PLACE || b == NO_PLACE) {
            return a == NO_PLACE ? b : a;
        }
        uint32_t keep = a < b ? a : b;
        Place *kept = &o->all[keep];
        Place *gone = &o->all[a < b ? b : a];
        Place was[2] = {*kept, *gone};
        kept->whose |= gone->whose;
        kept->texts |= gone->texts;
        kept->oldest = (uint8_t)older_of(kept->oldest, gone->oldest);
        for (unsigned k = 0; k < 2; k++) {
            if (gone->newest[k] > kept->newest[k]) {
                kept->newest[k] = gone->newest[k];
            }
        }
        for (unsigned k = 0; k < 2; k++) {
            bool same = kept->oldest == was[k].oldest &&
                        kept->whose == was[k].whose &&
                        kept->texts == was[k].texts &&
                        kept->newest[0] == was[k].newest[0] &&
                        kept->newest[1] == was[k].newest[1];
            o->again = o->again || (was[k].read && !same);
        }
        kept->read = kept->read || gone->read;
        gone->joined = keep;
        a = kept->inside;
        b = gone->inside;
        kept->inside = keep == 0 ? 0 : a != 0 ? a : b;
        if (b == 0 || (a == 0 && keep != 0)) {
            return root_of(o, first);
        }
    }
}

// The place that something used is of.
static uint32_t used(Origins *o, uint32_t node) {
    node = root_of(o, node);
    if (o->all[node].either[0] == 0) {
        return node;
    }
    uint32_t waiting = node;
    o->all[node].next = UINT32_MAX;
    while (waiting != UINT32_MAX) {
        Place *one = &o->all[waiting];
        uint32_t two[2] = {one->either[0], one->either[1]};
        waiting = one->next;
        one->next = 0;
        one->either[0] = 0;
        one->either[1] = 0;
        for (unsigned k = 0; k < 2; k++) {
            uint32_t part = root_of(o, two[k]);
            if (o->all[part].either[0] != 0 && o->all[part].next == 0) {
                o->all[part].next = waiting;
                waiting = part;
            }
            node = made_one(o, node, part);
        }
    }
    return node;
}

static uint32_t inside_of(Origins *o, uint32_t node) {
    node = used(o, node);
    if (node == NO_PLACE) {
        return NO_PLACE;
    }
    if (node != ANY_PLACE && o->all[node].inside == 0) {
        uint32_t made = new_place(o);
        o->all[node].inside = made;
        o->all[made].read = o->all[made].read || o->all[node].read;
    }
    return root_of(o, o->all[node].inside);
}

// Something as old as `oldest`, out of `whose`, may be in those of a place,
// and something as new as `newest` of each kind.
static void put_in(Origins *o, uint32_t node, uint32_t oldest, uint64_t of,
                   const uint32_t newest[2]) {
    node = used(o, node);
    if (node == NO_PLACE) {
        return;
    }
    Place *one = &o->all[node];
    Place was = *one;
    one->oldest = (uint8_t)older_of(one->oldest, oldest);
    one->whose |= of;
    bool newer = false;
    for (unsigned k = 0; k < 2; k++) {
        if (newest[k] > one->newest[k]) {
            one->newest[k] = (uint8_t)newest[k];
            newer = true;
        }
    }
    if (newer || one->oldest != was.oldest || one->whose != was.whose) {
        o->again = o->again || one->read;
    }
}

static uint32_t one_place(Origins *o, uint32_t a, uint32_t b) {
    return made_one(o, used(o, a), used(o, b));
}

// A piece of text out of `whose` may be in those of a place.
static void put_text(Origins *o, uint32_t node, uint64_t of) {
    node = used(o, node);
    if (node != NO_PLACE && (of & ~o->all[node].texts) != 0) {
        o->all[node].texts |= of;
        o->again = o->again || o->all[node].read;
    }
}

// Where two ways meet, of either.
static uint32_t either_of(Origins *o, uint32_t a, uint32_t b) {
    if (may_be(o, a, b)) {
        return root_of(o, a);
    }
    if (may_be(o, b, a)) {
        return root_of(o, b);
    }
    a = root_of(o, a);
    b = root_of(o, b);
    uint32_t met =
        o->all[a].met > o->all[b].met ? o->all[a].met : o->all[b].met;
    uint32_t made = a == 0 || b == 0 || met >= MOST_EITHER ? 0 : new_place(o);
    if (made == 0) {
        return one_place(o, a, b);
    }
    o->all[made].either[0] = a;
    o->all[made].either[1] = b;
    o->all[made].met = met + 1u;
    return made;
}

static bool same_word(Word a, Word b) {
    return a.of == b.of && a.place == b.place && a.oldest == b.oldest;
}

static uint32_t word_begins(Word word, uint32_t room) {
    uint64_t mixed = (word.of ^ ((uint64_t)word.place << 32 | word.oldest)) *
                     0x9E3779B97F4A7C15u;
    return (uint32_t)(mixed >> 32) & (room - 1u);
}

// The number of a word, or that of anything where there is no room for it.
static uint32_t word_number(Origins *o, Word word) {
    for (uint32_t i = 0; i < 2; i++) {
        if (same_word(o->words[i], word)) {
            return i;
        }
    }
    if (o->starved || o->word_count > MOST_WORDS) {
        return ANY_WORD;
    }
    if (o->word_count * 2u >= o->by_word_room) {
        uint32_t room = o->by_word_room == 0 ? 64u : o->by_word_room * 2u;
        uint32_t *by = KEST_ARENA_ARRAY(o->scratch, uint32_t, room);
        if (by == NULL) {
            o->starved = true;
            return ANY_WORD;
        }
        memset(by, 0, sizeof(uint32_t) * room);
        for (uint32_t i = 0; i < o->word_count; i++) {
            uint32_t at = word_begins(o->words[i], room);
            while (by[at] != 0) {
                at = (at + 1u) & (room - 1u);
            }
            by[at] = i + 1u;
        }
        o->by_word = by;
        o->by_word_room = room;
    }
    uint32_t at = word_begins(word, o->by_word_room);
    while (o->by_word[at] != 0) {
        if (same_word(o->words[o->by_word[at] - 1u], word)) {
            return o->by_word[at] - 1u;
        }
        at = (at + 1u) & (o->by_word_room - 1u);
    }
    Word *all = grown(o, o->words, o->word_count, &o->word_room, sizeof(Word),
                      _Alignof(Word));
    if (all == NULL) {
        return ANY_WORD;
    }
    o->words = all;
    all[o->word_count] = word;
    o->by_word[at] = o->word_count + 1u;
    return o->word_count++;
}

// The number of the word a slot says. A text that says none is of whom its
// depth says.
static uint32_t says_word(Kind kind) {
    if (HOLDS_OF(kind) == HOLDS_PAYLOAD) {
        return (LAID_OF(kind) >> 9) << 8 | (STEPPED(kind) >> 16 & 0xFFu);
    }
    return STEPPED(kind) & 0x7FFFFFu;
}

// What a slot says of what is in it.
static Word word_of(const Origins *o, Kind kind) {
    if (!o->asked) {
        return (Word){0};
    }
    switch (HOLDS_OF(kind)) {
    case HOLDS_TEXT:
        if (says_word(kind) == 0) {
            return (Word){whose(CAME_FROM(kind)), NO_PLACE, NOBODYS};
        }
        return o->words[says_word(kind)];
    case HOLDS_ARRAY:
    case HOLDS_STORE:
    case HOLDS_PAYLOAD:
        return o->words[says_word(kind)];
    // Nought is an empty array or store, or an empty piece of text.
    case HOLDS_ZERO:
    case HOLDS_NUMBER:
    case HOLDS_LENGTH:
    case HOLDS_FUNCTION:
    case HOLDS_TAG:
        return o->words[NO_WORD];
    case HOLDS_JUNK:
    case HOLDS_ADDRESS:
    case HOLDS_ANY:
        break;
    }
    return o->words[ANY_WORD];
}

// `kind` with the word of a number.
static Kind with_number(Kind kind, uint32_t number) {
    switch (HOLDS_OF(kind)) {
    case HOLDS_TEXT:
        number = number == ANY_WORD ? ANY_TEXT : number;
        return (kind & ~((Kind)0x7FFFFFu << 32)) | ((Kind)number << 32);
    case HOLDS_ARRAY:
    case HOLDS_STORE:
        return (kind & ~((Kind)0x7FFFFFu << 32)) | ((Kind)number << 32);
    case HOLDS_PAYLOAD:
        kind &= ~((Kind)0xFFu << 48) & ~((Kind)0x7FFFu << 17);
        return kind | ((Kind)(number & 0xFFu) << 48) |
               ((Kind)(number >> 8) << 17);
    case HOLDS_JUNK:
    case HOLDS_ZERO:
    case HOLDS_NUMBER:
    case HOLDS_LENGTH:
    case HOLDS_ADDRESS:
    case HOLDS_FUNCTION:
    case HOLDS_TAG:
    case HOLDS_ANY:
        break;
    }
    return kind;
}

static Kind with_word(Origins *o, Kind kind, Word word) {
    if (!o->asked) {
        return kind;
    }
    if (HOLDS_OF(kind) == HOLDS_TEXT) {
        word.place = NO_PLACE;
        word.oldest = NOBODYS;
        if (word.of == whose(CAME_FROM(kind))) {
            return kind & ~((Kind)0x7FFFFFu << 32);
        }
    }
    return with_number(kind, word_number(o, word));
}

// Of what may be either of two where two ways meet.
static Word either_of_words(Origins *o, Word a, Word b) {
    if (same_word(a, b)) {
        return a;
    }
    uint32_t place = a.place == NO_PLACE   ? b.place
                     : b.place == NO_PLACE ? a.place
                                           : either_of(o, a.place, b.place);
    return (Word){a.of | b.of, place, older_of(a.oldest, b.oldest)};
}

// `kind` is what either of two is, which where two ways meet says what both do.
static Kind either_word(Verifying *v, Kind kind, Kind a, Kind b) {
    Origins *o = &v->origins;
    if (!o->asked) {
        return kind;
    }
    Word x = word_of(o, a);
    Word y = word_of(o, b);
    return with_word(o, kind, either_of_words(o, x, y));
}

// Nought on one way and `other` on the other. Nought is case 0, the number
// 0, a length of 0, an empty piece of text, array or store, and the first
// function, so what `other` says beyond its kind is kept only where nought is
// that too: a tag can be case 0 as well and is no case exactly, and a number
// or a length keeps its value only where that is 0. A function keeps its
// type, because a call enters the first function only if it is of the type
// the call names, which is what an optional holding no function holds.
static Kind joined_with_zero(Verifying *v, Kind other) {
    switch (HOLDS_OF(other)) {
    case HOLDS_ZERO:
    case HOLDS_TEXT:
    case HOLDS_ARRAY:
    case HOLDS_STORE:
    case HOLDS_FUNCTION:
    case HOLDS_JUNK:
        return other;
    case HOLDS_TAG:
        return tag_as(other, BELOW_DEPTH(other) | case_bit(0), 0);
    case HOLDS_NUMBER:
        return STEPPED(other) <= 1 ? other : HOLDS_NUMBER;
    case HOLDS_LENGTH:
        return BELOW_DEPTH(other) <= 1 ? other
                                       : other & ~((Kind)ALL_CASES << 32);
    case HOLDS_PAYLOAD:
        return zero_carried(v, ENUM_OF(other), CASE_SLOT(other), 8)
                   ? other
                   : KIND(HOLDS_ANY, 0);
    // Nought is nowhere near an address.
    case HOLDS_ADDRESS:
    case HOLDS_ANY:
        return KIND(HOLDS_ANY, 0);
    }
    return KIND(HOLDS_ANY, 0);
}

// The address of a run and a word that the instruction at `at` makes, by one
// more than its number, or nought where there is no room for it.
static uint32_t address_number(Origins *o, uint32_t at, uint32_t stepped,
                               Word word) {
    if (!has_places(o)) {
        return 0;
    }
    uint32_t number = word_number(o, word);
    for (uint32_t i = o->by_at[at]; i != 0; i = o->addresses[i - 1u].next) {
        const Address *one = &o->addresses[i - 1u];
        if (one->stepped == stepped && one->word == number) {
            return i;
        }
    }
    Address *all = grown(o, o->addresses, o->address_count, &o->address_room,
                         sizeof(Address), _Alignof(Address));
    if (all == NULL) {
        return 0;
    }
    o->addresses = all;
    all[o->address_count] = (Address){stepped, number, at, o->by_at[at]};
    o->by_at[at] = ++o->address_count;
    return o->address_count;
}

// An address into an array that says `word`.
static Kind address_at(Verifying *v, uint32_t at, uint32_t of, uint32_t came,
                       uint32_t stepped, Word word) {
    if (!v->origins.asked) {
        return ADDRESS(of, came) | ((Kind)stepped << 32);
    }
    uint32_t number = address_number(&v->origins, at, stepped, word);
    return number == 0 ? HOLDS_ANY : ADDRESS(of, came) | ((Kind)number << 32);
}

static uint32_t stepped_of(const Verifying *v, Kind at) {
    uint32_t says = STEPPED(at);
    return !v->origins.asked || says == 0
               ? says
               : v->origins.addresses[says - 1u].stepped;
}

static Word address_word(const Verifying *v, Kind at) {
    const Origins *o = &v->origins;
    return !o->asked          ? (Word){0}
           : STEPPED(at) == 0 ? o->words[ANY_WORD]
                              : o->words[o->addresses[STEPPED(at) - 1u].word];
}

// Two addresses that meet, into the one's array and into the other's.
static Kind one_address(Verifying *v, Kind a, Kind b, uint32_t came) {
    if (STEPPED(a) == 0 || STEPPED(b) == 0) {
        return ADDRESS(0u, came);
    }
    Origins *o = &v->origins;
    Address one = o->addresses[STEPPED(a) - 1u];
    Address two = o->addresses[STEPPED(b) - 1u];
    bool same = AT_OF(a) == AT_OF(b) && one.stepped == two.stepped;
    uint32_t number = address_number(
        o, one.at < two.at ? one.at : two.at, same ? one.stepped : 0,
        either_of_words(o, o->words[one.word], o->words[two.word]));
    return ADDRESS(same && number != 0 ? AT_OF(a) : 0u, came) |
           ((Kind)number << 32);
}

static Kind joined(Verifying *v, Kind a, Kind b) {
    const KestModule *module = v->module;
    if (a == b) {
        return a;
    }
    Holds x = HOLDS_OF(a);
    Holds y = HOLDS_OF(b);
    if (x == HOLDS_JUNK || y == HOLDS_JUNK) {
        return HOLDS_JUNK;
    }
    if (x == HOLDS_ZERO || y == HOLDS_ZERO) {
        return joined_with_zero(v, x == HOLDS_ZERO ? b : a);
    }
    if ((x == HOLDS_NUMBER && y == HOLDS_LENGTH) ||
        (x == HOLDS_LENGTH && y == HOLDS_NUMBER) ||
        (x == HOLDS_NUMBER && y == HOLDS_NUMBER)) {
        return HOLDS_NUMBER;
    }
    if (x == HOLDS_TAG && y == HOLDS_TAG &&
        same_enum(v, ENUM_OF(a), ENUM_OF(b))) {
        uint32_t exact = EXACT_OF(a) == EXACT_OF(b) ? EXACT_OF(a) : 0u;
        return deeper_of(tag_as(KIND(HOLDS_TAG, ENUM_OF(a)),
                                BELOW_DEPTH(a) | BELOW_DEPTH(b), exact),
                         came_from(a, b));
    }
    // The same thing made at two depths is what was made deeper, and text
    // is one piece only where it was one piece on both ways.
    if (x == y && (x == HOLDS_TEXT || x == HOLDS_LENGTH)) {
        Kind both = deeper_of(KIND(x, LAID_OF(a) & LAID_OF(b) & PAIRED),
                              came_from(a, b));
        return x == HOLDS_TEXT ? either_word(v, both, a, b) : both;
    }
    if (x == y && x == HOLDS_PAYLOAD && ENUM_OF(a) == ENUM_OF(b) &&
        CASE_SLOT(a) == CASE_SLOT(b)) {
        return either_word(v, deeper_of(a, came_from(a, b)), a, b);
    }
    if ((x == HOLDS_TAG && y == HOLDS_NUMBER) ||
        (x == HOLDS_NUMBER && y == HOLDS_TAG)) {
        return HOLDS_NUMBER;
    }
    if (x == y && (x == HOLDS_ARRAY || x == HOLDS_STORE)) {
        Kind both = same_laid(module, LAID_OF(a), LAID_OF(b)) ? a : KIND(x, 0);
        return either_word(v, deeper_of(both, came_from(a, b)), a, b);
    }
    if (x == HOLDS_ADDRESS && y == HOLDS_ADDRESS) {
        uint32_t deep = came_from_either(AT_CAME_FROM(a), AT_CAME_FROM(b));
        if (v->origins.asked) {
            return one_address(v, a, b, deep);
        }
        bool same = AT_OF(a) == AT_OF(b) && STEPPED(a) == STEPPED(b);
        return same ? ADDRESS(AT_OF(a), deep) | ((Kind)STEPPED(a) << 32)
                    : ADDRESS(0u, deep);
    }
    if (x == HOLDS_FUNCTION && y == HOLDS_FUNCTION) {
        return KIND(HOLDS_FUNCTION,
                    functions_joined(v, LAID_OF(a), LAID_OF(b)));
    }
    // A function value read as the number it is says nothing it should not.
    if ((x == HOLDS_FUNCTION || x == HOLDS_LENGTH || x == HOLDS_NUMBER) &&
        (y == HOLDS_FUNCTION || y == HOLDS_LENGTH || y == HOLDS_NUMBER)) {
        return HOLDS_NUMBER;
    }
    return HOLDS_ANY;
}

static Kind resolved_as(Verifying *v, const Kind *now, uint32_t region,
                        uint32_t pos, Kind kind, uint32_t deep,
                        uint32_t within);

// The tag of an enum numbered `laid`, which may be any of its cases.
static Kind any_case(const KestType *type, uint32_t laid) {
    uint32_t cases = type->case_count >= 24
                         ? ALL_CASES
                         : (uint32_t)((1u << type->case_count) - 1u);
    return KIND(HOLDS_TAG, laid) | ((Kind)cases << 32);
}

static Kind typed_at(Verifying *v, const KestType *type, uint32_t k, bool flat);

// Which of a struct's members slot `k` of it is in, or byte `k` where `bytes`:
// the last that begins no later, since they stand in order.
static uint32_t member_at(const KestType *type, uint32_t k, bool bytes) {
    uint32_t from = 0;
    uint32_t to = type->member_count;
    while (to - from > 1) {
        uint32_t half = from + (to - from) / 2;
        const KestMember *member = &type->members[half];
        uint32_t begins_at = bytes ? member->byte_offset : member->offset;
        if (begins_at <= k) {
            from = half;
        } else {
            to = half;
        }
    }
    return from;
}

// What a value of a type holds, a slot at a time, from where `at` stands.
static void typed(Verifying *v, const KestType *type, Kind *into, uint32_t *at,
                  bool flat) {
    if (type == NULL) {
        into[(*at)++] = HOLDS_ANY;
        return;
    }
    switch (type->tag) {
    case KEST_T_STRUCT:
        if (type->member_count == 0) {
            into[(*at)++] = HOLDS_ZERO;
            return;
        }
        for (uint32_t i = 0; i < type->member_count; i++) {
            typed(v, type->members[i].type, into, at, flat);
        }
        return;
    case KEST_T_FIXED:
        // Each of a run holds what the first does.
        for (uint32_t i = 0, first = *at, many = 0; i < type->count; i++) {
            if (i == 0) {
                typed(v, type->element, into, at, flat);
                many = *at - first;
                continue;
            }
            memcpy(into + *at, into + first, sizeof(Kind) * many);
            *at += many;
        }
        return;
    case KEST_T_TEXT:
        into[(*at)++] = TEXT_KIND;
        into[(*at)++] = LENGTH_KIND;
        return;
    case KEST_T_ARRAY:
        into[(*at)++] = KIND(HOLDS_ARRAY, laid_for(v, type->element));
        return;
    case KEST_T_STORE:
        into[(*at)++] = KIND(HOLDS_STORE, laid_for(v, type->element));
        return;
    case KEST_T_OPTIONAL:
        // What is not there is nought, which text, a handle and a function
        // value read safely, so the value's slots are what the value's type
        // says.
        typed(v, type->element, into, at, flat);
        into[(*at)++] = HOLDS_NUMBER;
        return;
    case KEST_T_FN: {
        uint32_t laid = laid_for(v, type);
        if (laid == 0) {
            laid = function_named(v, type);
        }
        into[(*at)++] = KIND(HOLDS_FUNCTION, laid);
        return;
    }
    case KEST_T_ENUM: {
        // The tag, which may be any of the cases, and what they carry, which
        // is read through it: see `resolved`. Inside what a case carries, and
        // for an enum the program laid no layout for, what the cases carry is
        // a slot every case that carries anything there agrees about, and
        // nought where a case does not reach it.
        uint32_t laid = flat ? 0u : enum_number(v, type);
        if (laid != 0 && type->slots > 1) {
            into[*at] = any_case(type, laid);
            for (uint32_t k = 1; k < type->slots; k++) {
                into[*at + k] = KIND(HOLDS_PAYLOAD, laid) | ((Kind)k << 32);
            }
            *at += type->slots;
            return;
        }
        for (uint32_t k = 0; k < type->slots; k++) {
            into[*at + k] = typed_at(v, type, k, flat);
        }
        *at += type->slots;
        return;
    }
    case KEST_T_VOID:
    case KEST_T_BOOL:
    case KEST_T_INT:
    case KEST_T_FLOAT:
    case KEST_T_FLAGS:
    case KEST_T_REF:
    case KEST_T_MODULE:
    case KEST_T_PARAM:
    case KEST_T_ERROR:
        into[(*at)++] = HOLDS_NUMBER;
        return;
    }
}

// What slot `k` of an enum holds where its tag says case `c`: what the case
// carries is laid out as it would be anywhere, an enum inside it read through
// its own tag, and a slot the case carries nothing in is a number -- nought
// where the machine made it, and never a piece of text or a handle, because
// every value of the enum made anywhere is held to that, and a reader of the
// case would read one as its address.
static Kind case_holds(Verifying *v, const KestType *type, uint32_t c,
                       uint32_t k, bool flat) {
    if (k == 0 || k >= type->slots || c >= type->case_count) {
        return HOLDS_ANY;
    }
    const KestVariantType *variant = &type->cases[c];
    uint32_t p = 0;
    for (uint32_t to = variant->payload_count; p + 1 < to;) {
        uint32_t half = p + (to - p) / 2;
        if (variant->offsets[half] <= k) {
            p = half;
        } else {
            to = half;
        }
    }
    if (p < variant->payload_count && variant->offsets[p] <= k) {
        const KestType *piece = variant->payload[p];
        uint32_t in = k - variant->offsets[p];
        if (in < (piece == NULL ? 1u : piece->slots)) {
            return typed_at(v, piece, in, flat);
        }
    }
    return HOLDS_NUMBER;
}

// What slot `k` of a value of a type holds, which is what `typed` writes
// there.
static Kind typed_at(Verifying *v, const KestType *type, uint32_t k,
                     bool flat) {
    while (type != NULL) {
        if (type->tag == KEST_T_STRUCT && type->member_count > 0) {
            const KestMember *member =
                &type->members[member_at(type, k, false)];
            k -= member->offset;
            type = member->type;
        } else if (type->tag == KEST_T_FIXED && type->element != NULL) {
            k %= type->element->slots;
            type = type->element;
        } else if (type->tag == KEST_T_OPTIONAL && type->element != NULL &&
                   k < type->element->slots) {
            type = type->element;
        } else {
            break;
        }
    }
    if (type != NULL && type->tag == KEST_T_OPTIONAL) {
        return HOLDS_NUMBER;
    }
    if (type == NULL || type->tag != KEST_T_ENUM) {
        Kind leaf[2] = {HOLDS_ANY, HOLDS_ANY};
        uint32_t at = 0;
        typed(v, type, leaf, &at, flat);
        return leaf[k < 2 ? k : 1];
    }
    uint32_t laid = flat || type->slots == 1 ? 0u : enum_number(v, type);
    if (laid != 0) {
        return k == 0 ? any_case(type, laid)
                      : KIND(HOLDS_PAYLOAD, laid) | ((Kind)k << 32);
    }
    if (k == 0) {
        return HOLDS_NUMBER;
    }
    Kind all = HOLDS_JUNK;
    for (uint32_t c = 0; c < type->case_count; c++) {
        Kind one = case_holds(v, type, c, k, true);
        all = c == 0 ? one : joined(v, all, one);
    }
    return all;
}

// What a value of a layout holds. A layout with no type is one slot nothing
// can say anything about.
static uint32_t laid_out(Verifying *v, uint32_t which, Kind *into) {
    const KestModule *module = v->module;
    const KestLaid *layout = &module->layouts[which];
    const KestType *type = module->layout_types[which];
    uint32_t at = 0;
    kest_diags_slots(v->diags, layout->slots);
    typed(v, type, into, &at, false);
    for (uint32_t s = at; s < layout->slots; s++) {
        into[s] = HOLDS_ZERO;
    }
    return layout->slots;
}

// Whether a value of layout `field` sits at `offset` bytes into a value of
// layout `whole`, which is what an instruction reading or writing a field of an
// element in place takes for granted. The two ask it opposite ways round: what
// is read has to be what the memory holds, and what is written has to be
// something the memory may hold. They differ for a function, whose type may
// promise more than another it is called alike with: a read may take it as
// promising less, and a write may not put one promising less where more was
// promised.
static bool field_of(const KestModule *module, const KestType *whole,
                     uint32_t offset, const KestType *field, bool writing) {
    if (whole == NULL || field == NULL) {
        return false;
    }
    if (offset == 0 && (writing ? kest_type_equal(field, whole)
                                : kest_type_equal(whole, field))) {
        return true;
    }
    if (whole->tag == KEST_T_STRUCT) {
        if (whole->member_count == 0) {
            return false;
        }
        const KestMember *member =
            &whole->members[member_at(whole, offset, true)];
        uint32_t size = member->type == NULL ? 0 : member->type->byte_size;
        return offset >= member->byte_offset &&
               offset < member->byte_offset + (size > 0 ? size : 1u) &&
               field_of(module, member->type, offset - member->byte_offset,
                        field, writing);
    }
    if (whole->tag == KEST_T_FIXED && whole->element != NULL &&
        whole->element->byte_size > 0) {
        return field_of(module, whole->element,
                        offset % whole->element->byte_size, field, writing);
    }
    return false;
}

// Whether a tag that can be any of `cases` can be case `c`.
static bool case_in(uint32_t cases, uint32_t c) {
    return (cases & case_bit(c)) != 0;
}

// The same, of a tag that may also say exactly which case it is.
static bool can_be(uint32_t cases, uint32_t exact, uint32_t c) {
    return exact != 0 ? c + 1u == exact : case_in(cases, c);
}

// What `exact` is for case `c`: nought where the set says it already, or it
// is past what the bits beside the enum's number hold.
static uint32_t exact_case(uint32_t c) {
    return c >= LAST_CASE && c < MOST_EXACT ? c + 1u : 0u;
}

// What the slots of an enum after its tag hold where the tag says case `c`,
// all of them, as `case_holds` says of one.
static void case_payload(Verifying *v, const KestType *type, uint32_t c,
                         Kind *carried) {
    kest_diags_slots(v->diags, type->slots);
    for (uint32_t s = 0; s + 1 < type->slots; s++) {
        carried[s] = HOLDS_NUMBER;
    }
    const KestVariantType *variant = &type->cases[c];
    for (uint32_t p = 0; p < variant->payload_count; p++) {
        uint32_t piece = variant->offsets[p] - 1u;
        typed(v, variant->payload[p], carried, &piece, false);
    }
}

// What a slot of what a case carries is, read through the tag that many slots
// before it: what every case the tag can be carries there. A slot whose tag
// is not where it should be is any of them.
static Kind read_once(Verifying *v, const Kind *now, uint32_t region,
                      uint32_t pos, Kind kind, uint32_t deep) {
    uint32_t laid = ENUM_OF(kind);
    uint32_t k = CASE_SLOT(kind);
    const KestType *type = laid == 0 ? NULL : v->enums[laid - 1];
    if (deep == 0 || type == NULL || type->tag != KEST_T_ENUM ||
        type->case_count == 0) {
        return HOLDS_ANY;
    }
    uint32_t cases = ALL_CASES;
    uint32_t exact = 0;
    if (pos >= region + k) {
        Kind tag =
            resolved_as(v, now, region, pos - k, now[pos - k], deep - 1, 0);
        if (HOLDS_OF(tag) == HOLDS_TAG && same_enum(v, ENUM_OF(tag), laid)) {
            cases = BELOW_DEPTH(tag);
            exact = EXACT_OF(tag);
        }
    }
    // One slot asked of every case is an instruction's worth by itself.
    kest_diags_work(v->diags, 1u + type->case_count / 8u);
    Kind all = HOLDS_JUNK;
    bool first = true;
    for (uint32_t c = 0; c < type->case_count; c++) {
        if (!can_be(cases, exact, c)) {
            continue;
        }
        Kind one = case_holds(v, type, c, k, false);
        all = first ? one : joined(v, all, one);
        first = false;
    }
    // What a case carries was made where the value it is part of was.
    return first ? HOLDS_ANY
                 : with_word(&v->origins, deeper_of(all, CAME_FROM(kind)),
                             word_of(&v->origins, kind));
}

// What a slot is, read through its tag. What a case carries may be an enum of
// its own, whose tag is read the same way, as deep as they go. When `within`
// is non-zero, resolution stops once it reaches a payload slot whose own tag
// lies within that many slots before `pos`, keeping an inner enum tied to the
// tag that moved with it.
static Kind resolved_as(Verifying *v, const Kind *now, uint32_t region,
                        uint32_t pos, Kind kind, uint32_t deep,
                        uint32_t within) {
    while (HOLDS_OF(kind) == HOLDS_PAYLOAD &&
           (within == 0 || CASE_SLOT(kind) > within)) {
        kind = read_once(v, now, region, pos, kind, deep);
        deep = deep == 0 ? 0 : deep - 1;
    }
    return kind;
}

static Kind resolved(Verifying *v, const Kind *now, uint32_t region,
                     uint32_t pos) {
    return resolved_as(v, now, region, pos, now[pos], 8, 0);
}

// What a use asks of a slot.
typedef enum {
    NEEDS_NUMBER,
    NEEDS_TEXT,
    NEEDS_LENGTH,
    NEEDS_ARRAY,
    NEEDS_STORE,
    NEEDS_ADDRESS,
    NEEDS_FUNCTION,
    NEEDS_ZERO,
    NEEDS_ANYTHING,
} Needs;

static const char *const NEEDS_NAMES[] = {
    "a number",   "text",    "the length of text",
    "an array",   "a store", "an address",
    "a function", "nought",  "a value",
};

// Whether a slot holding `has` is read safely as `wants`, of layout `of` where
// that is asked (one more than it; nought for any).
static bool will_do(const Verifying *v, Kind has, Needs wants, uint32_t of) {
    const KestModule *module = v->module;
    Holds is = HOLDS_OF(has);
    switch (wants) {
    case NEEDS_NUMBER:
        return is == HOLDS_ZERO || is == HOLDS_NUMBER || is == HOLDS_LENGTH ||
               is == HOLDS_FUNCTION || is == HOLDS_TAG;
    case NEEDS_ZERO:
        return is == HOLDS_ZERO;
    case NEEDS_TEXT:
        return is == HOLDS_ZERO || is == HOLDS_TEXT;
    case NEEDS_LENGTH:
        return is == HOLDS_ZERO || is == HOLDS_LENGTH;
    case NEEDS_ARRAY:
        return is == HOLDS_ZERO ||
               (is == HOLDS_ARRAY &&
                (of == 0 || same_laid(module, LAID_OF(has), of)));
    case NEEDS_STORE:
        return is == HOLDS_ZERO ||
               (is == HOLDS_STORE &&
                (of == 0 || same_laid(module, LAID_OF(has), of)));
    case NEEDS_ADDRESS:
        return is == HOLDS_ADDRESS &&
               (of == 0 || same_laid(module, AT_OF(has), of));
    // Nought where a function is written is the first function, which a
    // call enters only as its own type.
    case NEEDS_FUNCTION:
        return is == HOLDS_ZERO ||
               (is == HOLDS_FUNCTION && LAID_OF(has) != 0 &&
                (of == 0 ||
                 function_as(v, LAID_OF(has), function_type(v, of))));
    case NEEDS_ANYTHING:
        return is != HOLDS_JUNK;
    }
    return false;
}

#define SLOT(w, s) ((w)->now[(s)])
#define FROM_TOP(w, n) ((w)->now[(w)->chunk->slot_count + (w)->depth - (n)])

static const char *wrong_kind(Kinds *w, const char *where, uint32_t which,
                              Kind has, Needs wants) {
    snprintf(w->said, w->room, "`%s` at %u reads %s %u as %s and it holds %s",
             w->name, w->at, where, which, NEEDS_NAMES[wants],
             HOLDS_NAMES[HOLDS_OF(has)]);
    return "K0411";
}

// Whether a slot holding text and the slot after it are one piece of text:
// made or moved together, or a length of nought, which reads nothing wherever
// the text is.
static bool one_piece(Kind text, Kind length) {
    Holds t = HOLDS_OF(text);
    Holds l = HOLDS_OF(length);
    if (l == HOLDS_ZERO) {
        return t == HOLDS_ZERO || t == HOLDS_TEXT;
    }
    return t == HOLDS_TEXT && l == HOLDS_LENGTH && (LAID_OF(text) & PAIRED) &&
           (LAID_OF(length) & PAIRED);
}

static const char *not_one_piece(Kinds *w, uint32_t where) {
    snprintf(w->said, w->room,
             "`%s` at %u reads text and a length at %u that are not one "
             "piece's",
             w->name, w->at, where);
    return "K0411";
}

// A slot moved on its own is not half of a piece any more. A tag moved on
// its own is a number: what its cases carry is read through it by where it
// stands, so a tag landing beside what another value of its enum carries
// would say what that value is, and a test of it would read the other
// value's text out of two numbers.
static Kind alone(Kind kind) {
    Holds is = HOLDS_OF(kind);
    if (is == HOLDS_TEXT || is == HOLDS_LENGTH) {
        return kind & ~((Kind)PAIRED << 8);
    }
    if (is == HOLDS_TAG) {
        return HOLDS_NUMBER;
    }
    return kind;
}

static const KestType *enum_of(const Verifying *v, uint32_t laid) {
    return laid == 0 || laid > v->enum_count ? NULL : v->enums[laid - 1];
}

// The tag that slot `s` is read through in the end, which is the first slot of
// the whole value it is part of, or `s` itself.
static uint32_t begins(const Kind *held, uint32_t region, uint32_t s) {
    while (HOLDS_OF(held[s]) == HOLDS_PAYLOAD &&
           s >= region + CASE_SLOT(held[s])) {
        s -= CASE_SLOT(held[s]);
    }
    return s;
}

// Where the value whose tag is at `tag` ends, or `tag` itself where none
// begins there.
static uint32_t ends(const Verifying *v, const Kind *held, uint32_t tag) {
    const KestType *type = HOLDS_OF(held[tag]) == HOLDS_TAG
                               ? enum_of(v, ENUM_OF(held[tag]))
                               : NULL;
    return type == NULL ? tag : tag + type->slots;
}

// Reads each slot of the value at `tag` through it for good, as far as `live`.
// From the last, since each is read by what stands before it.
static void parted(Verifying *v, Kind *held, uint32_t region, uint32_t tag,
                   uint32_t live) {
    uint32_t end = ends(v, held, tag);
    kest_diags_slots(v->diags, end - tag);
    for (uint32_t s = end < live ? end : live; s > tag + 1; s--) {
        if (HOLDS_OF(held[s - 1]) == HOLDS_PAYLOAD &&
            begins(held, region, s - 1) == tag) {
            held[s - 1] = resolved(v, held, region, s - 1);
        }
    }
}

// What has to be said of the slots around `[from, to)`, as far as `live`,
// before those are written over or taken away. The value of an enum is read
// through its tag as a whole or not at all: where any of it goes, every slot
// of it says from then on what the tag said of it. What comes in the place is
// another value's, and nought there, where two ways meet, may be a tag or the
// bytes of a text again.
static void settle(Verifying *v, Kind *held, uint32_t region, uint32_t from,
                   uint32_t to, uint32_t live) {
    if (from >= to) {
        return;
    }
    // Only one that begins before the first of them or ends after the last can
    // be a value that not all of goes.
    if (from > region) {
        uint32_t tag = begins(held, region, from - 1);
        if (ends(v, held, tag) > from) {
            parted(v, held, region, tag, live);
        }
    }
    if (to >= live) {
        return;
    }
    uint32_t tag = begins(held, region, to);
    if (tag >= from && tag < to) {
        parted(v, held, region, tag, live);
    }
    // And the length of a text whose bytes go is a length of nothing.
    if (HOLDS_OF(held[to]) == HOLDS_LENGTH || HOLDS_OF(held[to]) == HOLDS_ANY) {
        held[to] = alone(held[to]);
    }
}

// Slots that leave the value they were in, or stand where nothing before or
// after them is theirs: a tag that not all of its value came along with, and
// read through it, is a number, and halves of a text are halves of nothing.
static void severed(Verifying *v, Kind *run, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        if (HOLDS_OF(run[i]) != HOLDS_TAG) {
            continue;
        }
        const KestType *type = enum_of(v, ENUM_OF(run[i]));
        uint32_t slots = type == NULL ? 0 : type->slots;
        bool whole = slots > 0 && slots <= count - i;
        for (uint32_t k = 1; whole && k < slots; k++) {
            whole = HOLDS_OF(run[i + k]) == HOLDS_PAYLOAD &&
                    CASE_SLOT(run[i + k]) == k;
        }
        if (whole) {
            i += slots - 1;
            continue;
        }
        parted(v, run, 0, i, count);
        run[i] = HOLDS_NUMBER;
    }
    if (count > 0 && HOLDS_OF(run[0]) == HOLDS_LENGTH) {
        run[0] = alone(run[0]);
    }
    if (count > 0 && HOLDS_OF(run[count - 1]) == HOLDS_TEXT) {
        run[count - 1] = alone(run[count - 1]);
    }
}

// Takes `count` slots from `from` into `run`, which then says all there is to
// say of them by itself: what a case carries is read through its tag where the
// tag came along whole, and is what the tag said where it did not.
static void lift(Kinds *w, uint32_t from, uint32_t count, Kind *run) {
    uint32_t region = from < w->chunk->slot_count ? 0 : w->chunk->slot_count;
    kest_diags_slots(w->v->diags, count);
    for (uint32_t i = 0; i < count; i++) {
        run[i] =
            resolved_as(w->v, w->now, region, from + i, w->now[from + i], 8, i);
    }
    severed(w->v, run, count);
}

// Writes `count` slots at `to`. Every write into a frame is this one: what
// stood there may be what something after it is read by.
static void lay(Kinds *w, uint32_t to, const Kind *run, uint32_t count) {
    uint32_t slots = w->chunk->slot_count;
    uint32_t region = to >= slots ? slots : 0;
    uint32_t live = to >= slots ? slots + w->depth : slots;
    // Most writes stand beside nothing that is read through anything.
    Holds before = to > region ? HOLDS_OF(w->now[to - 1]) : HOLDS_NUMBER;
    Holds after =
        to + count < live ? HOLDS_OF(w->now[to + count]) : HOLDS_NUMBER;
    if (before == HOLDS_TAG || before == HOLDS_PAYLOAD ||
        after == HOLDS_PAYLOAD || after == HOLDS_LENGTH || after == HOLDS_ANY) {
        settle(w->v, w->written, region, to, to + count, live);
    }
    kest_diags_slots(w->v->diags, count);
    for (uint32_t s = 0; s < count; s++) {
        w->written[to + s] = run[s];
    }
}

static void put(Kinds *w, uint32_t slot, Kind kind) {
    lay(w, slot, &kind, 1);
}

// What a slot holds where two ways meet, or whichever of two rows it is: slot
// `at` of `a`, and slot `of` of `b`. The same slot of the same enum on both is
// that slot still, read through whichever tag is there. Anything else is what
// each says it is, read through its own tag.
static Kind met(Verifying *v, const Kind *a, uint32_t a_region, uint32_t at,
                const Kind *b, uint32_t b_region, uint32_t of) {
    Kind was = a[at];
    Kind is = b[of];
    if (was == is) {
        return was;
    }
    // What was not written on one way is not to be read, whatever the other
    // wrote.
    if (HOLDS_OF(was) == HOLDS_JUNK || HOLDS_OF(is) == HOLDS_JUNK) {
        return HOLDS_JUNK;
    }
    if (HOLDS_OF(was) != HOLDS_PAYLOAD || HOLDS_OF(is) != HOLDS_PAYLOAD ||
        ENUM_OF(was) != ENUM_OF(is) || CASE_SLOT(was) != CASE_SLOT(is)) {
        was = resolved(v, a, a_region, at);
        is = resolved(v, b, b_region, of);
    }
    return joined(v, was, is);
}

// What a use that wants a slot for `wants` is asked of. One that moves it and
// reads nothing asks only that it was written, which what a case carries was,
// whichever case it is.
static Kind asked_as(Kinds *w, uint32_t region, uint32_t s, Needs wants) {
    return wants == NEEDS_ANYTHING ? w->now[s]
                                   : resolved(w->v, w->now, region, s);
}

static const char *needs_top_of(Kinds *w, uint32_t n, Needs wants,
                                uint32_t of) {
    Kind has = asked_as(w, w->chunk->slot_count,
                        w->chunk->slot_count + w->depth - n, wants);
    return will_do(w->v, has, wants, of)
               ? NULL
               : wrong_kind(w, "the slot from the top", n, has, wants);
}

static const char *needs_top(Kinds *w, uint32_t n, Needs wants) {
    return needs_top_of(w, n, wants, 0);
}

static const char *needs_slot_of(Kinds *w, uint32_t s, Needs wants,
                                 uint32_t of) {
    Kind has = asked_as(w, 0, s, wants);
    return will_do(w->v, has, wants, of) ? NULL
                                         : wrong_kind(w, "slot", s, has, wants);
}

static const char *needs_slot(Kinds *w, uint32_t s, Needs wants) {
    return needs_slot_of(w, s, wants, 0);
}

#ifdef KEST_ASKS_THE_RULE
#include <stdlib.h>

// Whether the rule `settle` keeps does hold of a whole frame, asked after every
// step and wherever a way begins by `tools/fuzz-forge.c`'s build and by no
// other: a body that breaks it may need two changes more before anything reads
// what it should not.
static void ask_the_rule(Verifying *v, const Kind *held, uint32_t slots,
                         uint32_t live) {
    for (uint32_t s = 0; s < live; s++) {
        uint32_t region = s < slots ? 0 : slots;
        if (HOLDS_OF(held[s]) == HOLDS_PAYLOAD) {
            uint32_t k = CASE_SLOT(held[s]);
            Kind tag =
                s < region + k ? HOLDS_JUNK : resolved(v, held, region, s - k);
            if (HOLDS_OF(tag) != HOLDS_TAG ||
                !same_enum(v, ENUM_OF(tag), ENUM_OF(held[s]))) {
                fprintf(stderr, "a slot is read through a tag that went\n");
                abort();
            }
            // The slots of a value beside this one, which ask the same of the
            // ones beside them, so that all of it is asked and each slot once
            // or twice.
            const KestType *type = enum_of(v, ENUM_OF(held[s]));
            for (uint32_t of = k == 1 ? k + 1 : k - 1;
                 type != NULL && of < type->slots && of <= k + 1; of += 2) {
                uint32_t at = s - k + of;
                if (at < live && (at < slots) == (s < slots) &&
                    (HOLDS_OF(held[at]) != HOLDS_PAYLOAD ||
                     CASE_SLOT(held[at]) != of)) {
                    fprintf(stderr,
                            "a value is read through its tag in part\n");
                    abort();
                }
            }
        }
        // Nought is the bytes of an empty text where it meets a text.
        Kind is = resolved(v, held, region, s);
        if (HOLDS_OF(is) == HOLDS_LENGTH && (LAID_OF(is) & PAIRED) &&
            s > region && HOLDS_OF(held[s - 1]) == HOLDS_ZERO) {
            fprintf(stderr, "a length is a text's whose bytes went\n");
            abort();
        }
    }
}
#else
#define ask_the_rule(v, held, slots, live) ((void)0)
#endif

static void push(Kinds *w, Kind kind) {
    put(w, w->chunk->slot_count + w->depth, kind);
    w->depth++;
}

static void push_run(Kinds *w, const Kind *run, uint32_t count) {
    lay(w, w->chunk->slot_count + w->depth, run, count);
    w->depth += count;
}

static Needs wanted_by(Kind laid, uint32_t *of) {
    *of = LAID_OF(laid);
    switch (HOLDS_OF(laid)) {
    case HOLDS_TEXT:
        return NEEDS_TEXT;
    case HOLDS_LENGTH:
        return NEEDS_LENGTH;
    case HOLDS_ARRAY:
        return NEEDS_ARRAY;
    case HOLDS_STORE:
        return NEEDS_STORE;
    case HOLDS_ANY:
        return NEEDS_ANYTHING;
    case HOLDS_ADDRESS:
        return NEEDS_ADDRESS;
    case HOLDS_FUNCTION:
        return NEEDS_FUNCTION;
    case HOLDS_ZERO:
        return NEEDS_ZERO;
    case HOLDS_TAG:
    case HOLDS_PAYLOAD:
    case HOLDS_JUNK:
    case HOLDS_NUMBER:
        break;
    }
    return NEEDS_NUMBER;
}

// Whether the enum of layout `laid` whose tag is at `pos` of the stack is one:
// what its tag can be, and what each of those cases carries in every slot --
// or what a case carries still read through the tag it came with. A case
// carries nought where it carries nothing, because the next reader reads
// that slot as nought.
static const char *fits_enum(Kinds *w, uint32_t laid, uint32_t pos) {
    Verifying *v = w->v;
    const KestType *type = v->enums[laid - 1];
    uint32_t region = w->chunk->slot_count;
    Kind tag = resolved(v, w->now, region, pos);
    Holds is = HOLDS_OF(tag);
    uint32_t cases = ALL_CASES;
    uint32_t exact = 0;
    bool whole = false;
    if (is == HOLDS_TAG && same_enum(v, ENUM_OF(tag), laid)) {
        cases = BELOW_DEPTH(tag);
        exact = EXACT_OF(tag);
        whole = true;
    } else if (is == HOLDS_ZERO) {
        cases = 1u;
    } else if ((is == HOLDS_NUMBER && STEPPED(tag) != 0) ||
               (is == HOLDS_LENGTH && BELOW_DEPTH(tag) != 0)) {
        // A number keeps all of what it is in the top half; a length keeps
        // it under the byte that says how deep it was made, and is never
        // given one that does not fit there.
        uint32_t value =
            (is == HOLDS_NUMBER ? STEPPED(tag) : BELOW_DEPTH(tag)) - 1u;
        if (value >= type->case_count) {
            snprintf(w->said, w->room,
                     "`%s` at %u makes a value of an enum with case %u, "
                     "which it has not got",
                     w->name, w->at, value);
            return "K0411";
        }
        cases = case_bit(value);
        exact = exact_case(value);
    } else if (!will_do(v, tag, NEEDS_NUMBER, 0)) {
        return wrong_kind(w, "the tag at", pos, tag, NEEDS_NUMBER);
    }
    // Moved as a whole with the tag it came with: read through it as it is,
    // peeling an outer payload slot down to this enum when nested inside one.
    bool as_it_was = whole;
    for (uint32_t k = 1; as_it_was && k < type->slots; k++) {
        Kind raw =
            resolved_as(v, w->now, region, pos + k, w->now[pos + k], 8, k);
        as_it_was = HOLDS_OF(raw) == HOLDS_PAYLOAD && CASE_SLOT(raw) == k &&
                    same_enum(v, ENUM_OF(raw), laid);
    }
    if (as_it_was) {
        return NULL;
    }
    for (uint32_t c = 0; c < type->case_count; c++) {
        if (!can_be(cases, exact, c)) {
            continue;
        }
        // An enum inside this one is asked about over its own slots, which are
        // the ones passed over when it has been.
        Kind *carried = w->carried + pos + 1;
        case_payload(v, type, c, carried);
        for (uint32_t k = 1; k < type->slots; k++) {
            Kind want = carried[k - 1];
            if (HOLDS_OF(want) == HOLDS_TAG) {
                const char *wrong = fits_enum(w, ENUM_OF(want), pos + k);
                if (wrong != NULL) {
                    return wrong;
                }
                k += v->enums[ENUM_OF(want) - 1]->slots - 1u;
                continue;
            }
            Kind has = resolved(v, w->now, region, pos + k);
            uint32_t of = 0;
            Needs wants = wanted_by(want, &of);
            if (!will_do(v, has, wants, of)) {
                return wrong_kind(w, "what a case carries at", pos + k, has,
                                  wants);
            }
            if (HOLDS_OF(want) == HOLDS_TEXT && k + 1 < type->slots &&
                !one_piece(has, resolved(v, w->now, region, pos + k + 1))) {
                return not_one_piece(w, pos + k);
            }
        }
    }
    return NULL;
}

// Whether the slots from `n_from_top` down to the top match the `slots` kinds
// already written into `w->laid`.
static const char *fits_laid(Kinds *w, uint32_t slots, uint32_t n_from_top) {
    uint32_t base = w->chunk->slot_count + w->depth - n_from_top;
    kest_diags_slots(w->v->diags, slots);
    for (uint32_t s = 0; s < slots; s++) {
        Kind laid = w->laid[s];
        if (HOLDS_OF(laid) == HOLDS_TAG) {
            uint32_t of = ENUM_OF(laid);
            const char *wrong = fits_enum(w, of, base + s);
            if (wrong != NULL) {
                return wrong;
            }
            // `fits_enum` does not touch `laid`, so what is left of it is
            // still this layout's.
            s += w->v->enums[of - 1]->slots - 1u;
            continue;
        }
        uint32_t of = 0;
        Needs wants = wanted_by(laid, &of);
        const char *wrong = needs_top_of(w, n_from_top - s, wants, of);
        if (wrong != NULL) {
            return wrong;
        }
        if (HOLDS_OF(laid) == HOLDS_TEXT && s + 1 < slots &&
            !one_piece(
                resolved(w->v, w->now, w->chunk->slot_count, base + s),
                resolved(w->v, w->now, w->chunk->slot_count, base + s + 1))) {
            return not_one_piece(w, base + s);
        }
    }
    return NULL;
}

// Whether the slots from `n_from_top` down to the top are a value of this
// layout, which is what writing one into memory or handing it over asks.
static const char *fits_top(Kinds *w, uint32_t which, uint32_t n_from_top) {
    uint32_t slots = laid_out(w->v, which, w->laid);
    return fits_laid(w, slots, n_from_top);
}

// Pushes `count` slots of the frame or the stack.
static void push_from(Kinds *w, uint32_t from, uint32_t count) {
    lift(w, from, count, w->spare);
    push_run(w, w->spare, count);
}

#define HELD_KINDS (KEST_INSIDE_TEXT | KEST_INSIDE_HANDLE)

// Which of the kinds in `KEST_INSIDE_` that the heap hands out a slot may hold,
// which says `raw` and is `has` read through its tag. What a case carries that
// is one of several things is one of those that its enum has, and no array and
// no store where it says that neither went in.
static unsigned heap_kinds(Kinds *w, Kind raw, Kind has) {
    has = HOLDS_OF(has) == HOLDS_ANY ? raw : has;
    switch (HOLDS_OF(has)) {
    case HOLDS_TEXT:
        return KEST_INSIDE_TEXT;
    case HOLDS_ARRAY:
    case HOLDS_STORE:
        return KEST_INSIDE_HANDLE;
    case HOLDS_PAYLOAD: {
        uint32_t laid = ENUM_OF(has);
        const KestType *type =
            laid == 0 || laid > w->v->enum_count ? NULL : w->v->enums[laid - 1];
        unsigned kinds = kest_inside(&w->v->insides, type).itself & HELD_KINDS;
        return w->v->origins.asked &&
                       word_of(&w->v->origins, has).place == NO_PLACE
                   ? kinds & ~KEST_INSIDE_HANDLE
                   : kinds;
    }
    case HOLDS_ANY:
        return HELD_KINDS;
    // A length is a number, and may be one that is no text's: what the heap
    // hands out is in the slot before it.
    case HOLDS_LENGTH:
    case HOLDS_JUNK:
    case HOLDS_ZERO:
    case HOLDS_NUMBER:
    case HOLDS_ADDRESS:
    case HOLDS_FUNCTION:
    case HOLDS_TAG:
        return 0;
    }
    return HELD_KINDS;
}

// Where what is read out of an array or a store came from: how deep, what an
// array says, and of whose slots a text is.
typedef struct {
    uint32_t came;
    Word word;
    uint64_t texts;
} Out;

// What is read out is as deep as what it is read out of, since nothing deeper
// goes in, and as old as the oldest that did. What is in something that was
// handed over was handed over too.
static Out out_of(Kinds *w, Kind container) {
    Origins *o = &w->v->origins;
    bool address = HOLDS_OF(container) == HOLDS_ADDRESS;
    uint32_t came = address ? AT_CAME_FROM(container) : CAME_FROM(container);
    if (!o->asked) {
        return (Out){came, {0}, 0};
    }
    Word word = address ? address_word(w->v, container) : word_of(o, container);
    uint32_t place = used(o, word.place);
    if (place == NO_PLACE) {
        return (Out){came, o->words[NO_WORD], 0};
    }
    uint32_t inside = inside_of(o, place);
    Place *one = &o->all[place];
    one->read = true;
    uint32_t oldest = older_of(word.oldest, one->oldest);
    return (Out){
        came,
        {word.of | one->whose, inside, oldest == NOBODYS ? came : oldest},
        word.of | one->texts};
}

static Kind read_from(Kinds *w, Kind kind, Out out) {
    Origins *o = &w->v->origins;
    kind = deeper_of(kind, out.came);
    Word word = out.word;
    if (HOLDS_OF(kind) == HOLDS_TEXT) {
        word.of = out.texts;
    } else if (o->asked && HOLDS_OF(kind) == HOLDS_PAYLOAD) {
        unsigned kinds = heap_kinds(w, kind, kind);
        word = (kinds & KEST_INSIDE_HANDLE) != 0 ? word : o->words[NO_WORD];
        word.of |= (kinds & KEST_INSIDE_TEXT) != 0 ? out.texts : 0;
    }
    return with_word(o, kind, word);
}

static void push_laid_at(Kinds *w, uint32_t which, Out out) {
    uint32_t slots = laid_out(w->v, which, w->laid);
    for (uint32_t s = 0; s < slots; s++) {
        w->laid[s] = read_from(w, w->laid[s], out);
    }
    push_run(w, w->laid, slots);
}

static void set_laid_at(Kinds *w, uint32_t which, uint32_t first, Out out) {
    uint32_t slots = laid_out(w->v, which, w->laid);
    for (uint32_t s = 0; s < slots; s++) {
        w->laid[s] = read_from(w, w->laid[s], out);
    }
    lay(w, first, w->laid, slots);
}

// What is said by `laid` of a slot that holds what stands at `pos`: as deep and
// of the place that is said there, read as it is and through its tag. The top
// byte of a number is part of the number.
static Kind put_as(Kinds *w, Kind laid, uint32_t pos) {
    Kind raw = w->now[pos];
    Kind one = resolved(w->v, w->now, w->chunk->slot_count, pos);
    uint32_t came = made_on_the_heap(HOLDS_OF(raw)) ? CAME_FROM(raw) : NOBODYS;
    if (made_on_the_heap(HOLDS_OF(one))) {
        came = came_from_either(came, CAME_FROM(one));
    }
    // A length is of nobody: its text is in the slot before.
    if (HOLDS_OF(one) == HOLDS_LENGTH) {
        came = NOBODYS;
    }
    Origins *o = &w->v->origins;
    laid = deeper_of(laid, came);
    if (!o->asked) {
        return laid;
    }
    Word word = word_of(o, HOLDS_OF(raw) == HOLDS_PAYLOAD ? raw : one);
    // One enum may hold no array where the one around it does.
    if (HOLDS_OF(raw) == HOLDS_PAYLOAD &&
        (heap_kinds(w, raw, raw) & KEST_INSIDE_HANDLE) == 0) {
        word.place = NO_PLACE;
        word.oldest = NOBODYS;
    }
    return with_word(o, laid, word);
}

// A value of the layout `which`, just made on top of the stack, which is an
// enum or holds one. It is held to the layout as a `return` of it would be,
// and from here on an enum in it is read as one read out of memory is: its tag
// the cases it can be, which is the one it was made as, and what the cases
// carry read through the tag. Made where it is written it was what each of its
// slots held, and two ways that made two different cases met as a number and a
// slot that could be anything.
static const char *made_case(Kinds *w, uint32_t which) {
    uint32_t slots = w->module->layouts[which].slots;
    if (slots == 0 || slots > w->depth) {
        return wrong_kind(w, "the value made at", w->chunk->slot_count,
                          HOLDS_ANY, NEEDS_ANYTHING);
    }
    const char *wrong = fits_top(w, which, slots);
    if (wrong != NULL) {
        return wrong;
    }
    uint32_t region = w->chunk->slot_count;
    uint32_t base = region + w->depth - slots;
    lift(w, base, slots, w->spare);
    laid_out(w->v, which, w->laid);
    for (uint32_t s = 0; s < slots; s++) {
        if (HOLDS_OF(w->laid[s]) != HOLDS_TAG) {
            continue;
        }
        Kind tag = resolved(w->v, w->spare, 0, s);
        Holds is = HOLDS_OF(tag);
        uint32_t cases = ALL_CASES;
        uint32_t exact = 0;
        uint32_t value = UINT32_MAX;
        if (is == HOLDS_ZERO) {
            value = 0;
        } else if (is == HOLDS_NUMBER && STEPPED(tag) != 0) {
            value = STEPPED(tag) - 1u;
        } else if (is == HOLDS_LENGTH && BELOW_DEPTH(tag) != 0) {
            value = BELOW_DEPTH(tag) - 1u;
        } else if (is == HOLDS_TAG) {
            cases = BELOW_DEPTH(tag);
            exact = EXACT_OF(tag);
        }
        if (value != UINT32_MAX) {
            cases = case_bit(value);
            exact = exact_case(value);
        }
        const KestType *type = enum_of(w->v, ENUM_OF(w->laid[s]));
        uint32_t ends = s + (type == NULL ? 1u : type->slots);
        w->laid[s] = tag_as(w->laid[s], cases, exact);
        // What stands beside it may have been read through what goes.
        settle(w->v, w->spare, 0, s, ends < slots ? ends : slots, slots);
        for (; s < ends && s < slots; s++) {
            // Each slot is as deep as what was put in it.
            w->spare[s] = put_as(w, w->laid[s], base + s);
        }
        s--;
    }
    w->depth -= slots;
    push_run(w, w->spare, slots);
    return NULL;
}

// How deep what is made here is: the body and the blocks of working memory open
// around it.
static uint32_t made_here(const Kinds *w) {
    return w->region + 1u;
}

// What the heap hands out here.
static void push_made(Kinds *w, Kind kind) {
    push(w, deeper_of(kind, made_here(w)));
}

// The place of what the instruction here makes.
static uint32_t place_here(Kinds *w) {
    Origins *o = &w->v->origins;
    if (!o->asked || !has_places(o)) {
        return 0;
    }
    if (o->by_at[w->at] == 0) {
        o->by_at[w->at] = new_place(o) + 1u;
    }
    return root_of(o, o->by_at[w->at] - 1u);
}

// An array or a store that the heap hands out here, with what is in the
// `count` slots below the top `n` in it.
static void push_holding(Kinds *w, Kind kind, uint32_t n, uint32_t count);

// The oldest that an array or a store in a slot may be.
static uint32_t oldest_in(const Kinds *w, Kind container) {
    return w->v->origins.asked ? word_of(&w->v->origins, container).oldest
                               : CAME_FROM(container);
}

// What is inside those of a place: the oldest at any depth, and of whose
// slots any of it is; and the newest of each kind right in them, and further
// in. What is in one is no newer than it.
typedef struct {
    uint32_t oldest;
    uint64_t whose;
    uint64_t texts;
    uint32_t first[2];
    uint32_t further[2];
} Within;

static void newest_of(uint32_t *newest, uint32_t made) {
    if (made > *newest) {
        *newest = made;
    }
}

static Within inside_it(Kinds *w, Word word, uint32_t made, bool deep) {
    Origins *o = &w->v->origins;
    Within all = {word.oldest, 0, 0, {0, 0}, {0, 0}};
    if (before_it(word.oldest)) {
        all.whose = word.of;
    }
    uint32_t start = used(o, word.place);
    uint32_t node = start;
    uint32_t most = made;
    KestRound round = {0};
    for (bool first = true;; first = false) {
        if (kest_been_round(&round, node)) {
            // One that holds itself is further in too.
            for (unsigned k = 0; node == start && k < 2; k++) {
                newest_of(&all.further[k], all.first[k]);
            }
            break;
        }
        Place *one = &o->all[node];
        one->read = true;
        all.oldest = older_of(all.oldest, one->oldest);
        all.whose |= one->whose;
        all.texts |= one->texts;
        for (unsigned k = 0; k < 2; k++) {
            uint32_t newest = one->newest[k] < most ? one->newest[k] : most;
            uint32_t *held = first ? all.first : all.further;
            newest_of(&held[k], newest);
        }
        most = one->newest[1] < most ? one->newest[1] : most;
        if (one->inside == 0 || !deep || !kest_diags_work(w->v->diags, 1)) {
            break;
        }
        node = root_of(o, one->inside);
    }
    return all;
}

// What is in one slot goes into those of a place: an array or a store, or
// something with one in it, that says `word`, as new as `newest` of each kind.
static void goes_inside(Origins *o, uint32_t node, Word word,
                        const uint32_t newest[2]) {
    if (word.place != NO_PLACE) {
        one_place(o, inside_of(o, node), word.place);
    }
    put_in(o, node, word.oldest, before_it(word.oldest) ? word.of : 0, newest);
}

// What says where a slot's value came from: a payload does itself, as what
// its case is may be of any age.
static Kind says_whence(Kind raw, Kind has) {
    return HOLDS_OF(raw) == HOLDS_PAYLOAD ? raw : has;
}

// How deep what is in a slot was made, or which slot it was handed in. One of
// several things does not say it, and may be as new as where it stands.
static uint32_t slot_came(const Kinds *w, Kind raw, Kind has) {
    return HOLDS_OF(raw) == HOLDS_ANY ? made_here(w)
                                      : CAME_FROM(says_whence(raw, has));
}

// Whether something made `young` deep outlives none that was made `old` deep.
// What the body makes outside its blocks may go into what it was handed.
static bool outlived(uint32_t young, uint32_t old) {
    return young > (old == 0 ? 1u : old);
}

// How many blocks of working memory were open where something was made.
static uint32_t blocks_deep(uint32_t made) {
    return made == 0 ? 0 : made - 1u;
}

// What a body does to what it was handed, in one place of it: as a chunk says
// it of the whole.
typedef struct {
    uint64_t made;
    uint64_t handed;
    uint64_t from;
    uint64_t into;
    uint64_t made_into;
} Puts;

// A body that puts something the heap hands out into an array or a store it was
// handed has to say so.
static const char *puts_said(Kinds *w, const Puts *puts) {
    const KestChunk *says = w->chunk;
    if (((puts->made & ~says->puts_made) | (puts->handed & ~says->puts_handed) |
         (puts->from & ~says->puts_from) | (puts->into & ~says->puts_into) |
         (puts->made_into & ~says->puts_made_into)) == 0) {
        return NULL;
    }
    snprintf(w->said, w->room,
             "`%s` at %u puts into what it was handed what it does not say it "
             "does",
             w->name, w->at);
    return "K0411";
}

// What is put anywhere may be put into those that were laid in another, since
// two parameters may be one array, or one may be reached through the other. A
// body has to say that too.
static const char *joined_said(Kinds *w) {
    const KestChunk *says = w->chunk;
    if (w->v->origins.asked && says->puts_itself &&
        !kest_chunk_puts_itself(w->module, says, &w->v->insides)) {
        snprintf(w->said, w->room,
                 "`%s` at %u may put into something inside what it was handed, "
                 "which it says it does not",
                 w->name, w->at);
        return "K0411";
    }
    Puts all = {.into = says->puts_into != 0 ? w->laid_in : 0,
                .made_into = says->puts_made_into != 0 ? w->laid_in : 0};
    return puts_said(w, &all);
}

// The bit the type of an array or a store in a slot goes by, or every one where
// that is not known.
static uint64_t bit_of(const Kinds *w, Kind container) {
    uint32_t of = LAID_OF(container);
    if (of == 0 || of > w->module->layout_count) {
        return UINT64_MAX;
    }
    return kest_inside_bit(HOLDS_OF(container) == HOLDS_STORE ? KEST_T_STORE
                                                              : KEST_T_ARRAY,
                           w->module->layout_types[of - 1]);
}

// What a slot holds goes into those of a place.
static void goes_in_slot(Kinds *w, uint32_t node, Kind raw, Kind has) {
    unsigned kinds = heap_kinds(w, raw, has);
    uint32_t made = MADE(slot_came(w, raw, has));
    bool handle = (kinds & KEST_INSIDE_HANDLE) != 0;
    uint32_t newest[2] = {(kinds & KEST_INSIDE_TEXT) != 0 ? made : 0,
                          (kinds & KEST_INSIDE_HANDLE) != 0 ? made : 0};
    if (kinds != 0) {
        Origins *o = &w->v->origins;
        Word word = word_of(o, says_whence(raw, has));
        if ((kinds & KEST_INSIDE_TEXT) != 0) {
            put_text(o, node, word.of);
        }
        goes_inside(o, node, handle ? word : o->words[NO_WORD], newest);
    }
}

static void push_holding(Kinds *w, Kind kind, uint32_t n, uint32_t count) {
    Origins *o = &w->v->origins;
    uint32_t node = place_here(w);
    for (uint32_t k = 0; o->asked && k < count; k++) {
        uint32_t pos = w->chunk->slot_count + w->depth - (n - k);
        Kind has = resolved(w->v, w->now, w->chunk->slot_count, pos);
        goes_in_slot(w, node, w->now[pos], has);
    }
    w->depth -= n;
    push_made(w, with_word(o, kind, (Word){0, node, made_here(w)}));
}

// Of whose slots anything is that a slot holds or leads to.
static uint64_t whose_slot(Kinds *w, Kind raw, Kind has) {
    Kind says = says_whence(raw, has);
    unsigned kinds = heap_kinds(w, raw, has);
    if (!w->v->origins.asked) {
        return whose(CAME_FROM(says));
    }
    Word word = word_of(&w->v->origins, says);
    uint64_t of = (kinds & KEST_INSIDE_TEXT) == 0 ? 0 : word.of;
    if ((kinds & KEST_INSIDE_HANDLE) != 0) {
        Within in = inside_it(w, word, 0, true);
        of |= in.whose | in.texts;
    }
    return of;
}

// Whether the `count` slots below the top `n` hold nothing made deeper than
// what they are written into, which outlives what was made inside it.
static const char *kept_in(Kinds *w, Kind container, uint32_t n,
                           uint32_t count) {
    if (HOLDS_OF(container) == HOLDS_ZERO) {
        return NULL;
    }
    Origins *o = &w->v->origins;
    uint32_t oldest = oldest_in(w, container);
    kest_diags_slots(w->v->diags, count);
    for (uint32_t k = 0; k < count; k++) {
        uint32_t pos = w->chunk->slot_count + w->depth - (n - k);
        Kind has = resolved(w->v, w->now, w->chunk->slot_count, pos);
        uint32_t came = slot_came(w, w->now[pos], has);
        unsigned kinds = heap_kinds(w, w->now[pos], has);
        if (kinds == 0) {
            continue;
        }
        bool handle = (kinds & KEST_INSIDE_HANDLE) != 0;
        if (before_it(oldest)) {
            uint64_t in = bit_of(w, container);
            uint64_t into = o->asked ? word_of(o, container).of : whose(oldest);
            bool made = MADE(came) > 0;
            Puts puts = {made ? in : 0, in, whose_slot(w, w->now[pos], has),
                         into, made ? into : 0};
            const char *wrong = puts_said(w, &puts);
            if (wrong != NULL) {
                return wrong;
            }
            if (handle) {
                Word word = word_of(o, says_whence(w->now[pos], has));
                w->laid_in |=
                    o->asked ? inside_it(w, word, 0, true).whose : whose(came);
            }
        }
        if (outlived(MADE(came), oldest_deep(oldest))) {
            snprintf(w->said, w->room,
                     "`%s` at %u keeps what a block of working memory %u deep "
                     "made in something made %u deep, which outlives it",
                     w->name, w->at, blocks_deep(MADE(came)),
                     blocks_deep(MADE(oldest)));
            return "K0411";
        }
        if (o->asked) {
            goes_in_slot(w, word_of(o, container).place, w->now[pos], has);
        }
    }
    return NULL;
}

// What a call is handed: how deep the deepest of each kind was made, and, of
// the arrays and stores of the types in `into`, how deep the shallowest that
// takes the kind or leads to one that does. Only the slots in `out_of` are
// asked for the first, and those in `into_slots` for the second. `takes` is
// which of them were there before the body, `own` out of whose slots what is
// handed came and `own_into` out of whose those that take it did, `lays` the
// same where that is an array or a store and goes into one, and `back` where
// what of each kind may come back came from.
typedef struct {
    KestInside given;
    uint32_t slots;
    uint64_t taken;
    uint64_t into;
    uint64_t out_of;
    uint64_t into_slots;
    uint64_t takes;
    uint64_t own;
    uint64_t own_into;
    uint64_t lays;
    bool lays_into;
    uint32_t young[2];
    uint32_t inner[2];
    uint32_t old[2];
    uint32_t old_within[2];
    uint32_t back[2];
} Handing;

// Adds the `slots` slots below the top `n`, a parameter that `held` says what
// holds.
static void hand(Kinds *w, Handing *all, KestInside held, uint32_t n,
                 uint32_t slots) {
    unsigned within = held.first | held.further;
    unsigned first = (held.itself_types & all->into) != 0 ? held.first : 0u;
    unsigned further = (held.within_types & all->into) != 0 ? held.further : 0u;
    for (uint32_t s = 0; s < slots; s++) {
        uint32_t pos = w->chunk->slot_count + w->depth - (n - s);
        uint64_t slot = kest_slot_bits(all->slots - n + s, 1);
        bool out = (slot & all->out_of) != 0;
        bool into = (slot & all->into_slots) != 0;
        Kind raw = w->now[pos];
        Kind has = resolved(w->v, w->now, w->chunk->slot_count, pos);
        unsigned kinds = heap_kinds(w, raw, has) & held.itself;
        if (kinds == 0) {
            continue;
        }
        uint32_t came = slot_came(w, raw, has);
        uint32_t deep = MADE(came);
        bool leads = (kinds & KEST_INSIDE_HANDLE) != 0;
        // Given back as it is, or as something out of it.
        unsigned back = kinds & all->given.itself & ~KEST_INSIDE_HANDLE;
        if (leads) {
            uint64_t types = held.itself_types | held.within_types;
            back |= within & all->given.itself & ~KEST_INSIDE_HANDLE;
            back |= (types & all->given.itself_types) != 0 ? KEST_INSIDE_HANDLE
                                                           : 0u;
        }
        // The oldest it may be, and what is inside it.
        uint32_t oldest = came;
        uint64_t self = whose(came);
        Within in = {came, self, 0, {deep, deep}, {deep, deep}};
        if (leads && w->v->origins.asked) {
            Word word = word_of(&w->v->origins, says_whence(raw, has));
            oldest = word.oldest;
            self = word.of;
            in = inside_it(w, word, deep, held.further != 0);
        }
        bool old_itself = leads && into && first != 0 && before_it(oldest);
        bool old_within = leads && into && further != 0 && before_it(in.oldest);
        if (old_itself) {
            all->takes |= held.itself_types;
            all->own_into |= self;
            all->lays_into =
                all->lays_into || (first & KEST_INSIDE_HANDLE) != 0;
        }
        if (old_within) {
            all->takes |= held.within_types;
            all->own_into |= in.whose;
            all->lays_into =
                all->lays_into || (further & KEST_INSIDE_HANDLE) != 0;
        }
        if (out) {
            all->own |= whose_slot(w, raw, has);
            all->lays |= leads ? in.whose : 0;
        }
        for (unsigned k = 0; k < 2; k++) {
            unsigned bit = 1u << k;
            if ((back & bit) != 0) {
                all->back[k] = came_from_either(all->back[k], came);
            }
            bool typed = bit != KEST_INSIDE_HANDLE;
            bool itself = (kinds & bit) != 0 &&
                          (typed || (held.itself_types & all->taken) != 0);
            bool inner = leads && (within & bit) != 0 &&
                         (typed || (held.within_types & all->taken) != 0);
            if (out && (itself || inner) && deep > all->young[k]) {
                all->young[k] = deep;
            }
            uint32_t newest = itself ? deep : 0;
            if (inner && (held.first & bit) != 0) {
                newest_of(&newest, in.first[k]);
            }
            if (inner && (held.further & bit) != 0) {
                newest_of(&newest, in.further[k]);
            }
            if (out && newest > all->inner[k]) {
                all->inner[k] = newest;
            }
            if (leads && into && (first & bit) != 0 &&
                oldest_deep(oldest) < all->old[k]) {
                all->old[k] = oldest_deep(oldest);
            }
            if (leads && into && (further & bit) != 0 &&
                oldest_deep(in.oldest) < all->old_within[k]) {
                all->old_within[k] = oldest_deep(in.oldest);
            }
        }
    }
}

// A call as the walk sees it: the parameters are the types laid out in `takes`,
// or, where that is NULL, those of the function type; `slots` of them on top;
// and what the body called says it puts where.
typedef struct {
    const uint16_t *takes;
    const KestType *shape;
    uint32_t count;
    uint32_t slots;
    const KestType *gives;
    Puts puts;
    // Which of the types of what it was handed it may give back; whether it
    // may make something; and whether it may reach what the host kept.
    uint64_t back;
    bool makes;
    bool kept;
} Calling;

static const KestType *param_of(const KestModule *module, const Calling *call,
                                uint32_t p) {
    return call->takes != NULL ? module->layout_types[call->takes[p]]
                               : call->shape->params[p];
}

static uint32_t param_slots(const KestModule *module, const Calling *call,
                            uint32_t p) {
    if (call->takes != NULL) {
        return module->layouts[call->takes[p]].slots;
    }
    return call->shape->params[p] == NULL ? 0 : call->shape->params[p]->slots;
}

static Handing handing(Kinds *w, const Calling *call, uint64_t into,
                       uint64_t out_of, uint64_t into_slots) {
    const KestModule *module = w->module;
    KestInsides *insides = &w->v->insides;
    Handing all = {.slots = call->slots,
                   .into = into,
                   .out_of = out_of,
                   .into_slots = into_slots,
                   .old = {UINT32_MAX, UINT32_MAX},
                   .old_within = {UINT32_MAX, UINT32_MAX},
                   .back = {NOBODYS, NOBODYS}};
    if (call->gives != NULL) {
        all.given = kest_inside(insides, call->gives);
    }
    uint32_t left = call->slots;
    for (uint32_t p = 0; p < call->count && left > 0; p++) {
        const KestType *type = param_of(module, call, p);
        uint32_t slots = param_slots(module, call, p);
        slots = slots > left ? left : slots;
        if ((kest_slot_bits(call->slots - left, slots) & into_slots) != 0) {
            all.taken |= kest_inside(insides, type).within_types;
        }
        left -= slots;
    }
    left = call->slots;
    for (uint32_t p = 0; p < call->count; p++) {
        const KestType *type = param_of(module, call, p);
        uint32_t slots = param_slots(module, call, p);
        if (slots > left) {
            break;
        }
        hand(w, &all, kest_inside(insides, type), left, slots);
        left -= slots;
    }
    return all;
}

static const char *hands_older(Kinds *w, uint32_t old, uint32_t young) {
    snprintf(w->said, w->room,
             "`%s` at %u hands a call something made %u deep that could keep "
             "what a block of working memory %u deep made",
             w->name, w->at, blocks_deep(old), blocks_deep(young));
    return "K0411";
}

// How deep the newest of anything a call is handed was made.
static uint32_t newest_handed(Kinds *w, uint32_t slots) {
    uint32_t newest = 0;
    for (uint32_t s = 0; s < slots; s++) {
        uint32_t pos = w->chunk->slot_count + w->depth - (slots - s);
        Kind has = resolved(w->v, w->now, w->chunk->slot_count, pos);
        uint32_t deep = MADE(slot_came(w, w->now[pos], has));
        if (heap_kinds(w, w->now[pos], has) != 0 && deep > newest) {
            newest = deep;
        }
    }
    return newest;
}

// Whether a call may put what it is handed, or what it makes, into something
// handed to it that is older, and what this body does to what it was handed
// itself, by calling it. A host keeps a block's rule itself.
static const char *called_with(Kinds *w, const Calling *call, bool host,
                               uint32_t back[2]) {
    const Puts *puts = &call->puts;
    Handing gone = handing(w, call, puts->handed, puts->from, puts->into);
    Handing made = handing(w, call, puts->made, 0, puts->made_into);
    memcpy(back, gone.back, sizeof gone.back);
    Puts mine = {puts->made & made.takes, puts->handed & gone.takes, 0, 0, 0};
    if (mine.handed != 0) {
        mine.from = gone.own;
        mine.into = gone.own_into;
        w->laid_in |= gone.lays_into ? gone.lays : 0;
    }
    if (mine.made != 0) {
        mine.made_into = made.own_into;
    }
    for (unsigned k = 0; k < 2; k++) {
        if ((gone.old[k] == 0 || gone.old_within[k] == 0) &&
            gone.young[k] > 0) {
            mine.made |= mine.handed;
            mine.made_into |= mine.into;
        }
        uint32_t old =
            made.old[k] < made.old_within[k] ? made.old[k] : made.old_within[k];
        if (!host && outlived(made_here(w), old)) {
            return hands_older(w, old, made_here(w));
        }
        if (!host && outlived(gone.young[k], gone.old[k])) {
            return hands_older(w, gone.old[k], gone.young[k]);
        }
        if (!host && outlived(gone.inner[k], gone.old_within[k])) {
            return hands_older(w, gone.old_within[k], gone.inner[k]);
        }
    }
    if (w->v->origins.asked && call->kept) {
        if (!w->chunk->reaches_kept) {
            snprintf(w->said, w->room,
                     "`%s` at %u may reach what the host kept, and `%s` does "
                     "not say that it does",
                     w->name, w->at, w->chunk->name);
            return "K0411";
        }
        // What the host kept is not among what the call is handed, and what
        // goes into it is said all the same.
        uint32_t newest = newest_handed(w, call->slots);
        if (!host) {
            mine.handed |= puts->handed;
            mine.made |= (call->makes ? puts->made : 0) |
                         (newest > 0 ? puts->handed : 0);
        }
        if (!host && call->makes && puts->made != 0 && made_here(w) > 1u) {
            return hands_older(w, 0, made_here(w));
        }
        if (!host && puts->handed != 0 && newest > 1u) {
            return hands_older(w, 0, newest);
        }
    }
    return puts_said(w, &mine);
}

// Every slot of what a call is handed that holds something of the heap's.
static uint32_t held_by(Kinds *w, const Calling *call) {
    uint32_t count = 0;
    uint32_t left = call->slots;
    for (uint32_t p = 0; p < call->count; p++) {
        KestInside held =
            kest_inside(&w->v->insides, param_of(w->module, call, p));
        uint32_t slots = param_slots(w->module, call, p);
        for (uint32_t s = 0; s < slots && left > 0; s++, left--) {
            uint32_t pos = w->chunk->slot_count + w->depth - left;
            Kind raw = w->now[pos];
            Kind has = resolved(w->v, w->now, w->chunk->slot_count, pos);
            unsigned kinds = heap_kinds(w, raw, has) & held.itself;
            if (kinds != 0) {
                Origins *o = &w->v->origins;
                o->handed[count++] =
                    (Held){held, kest_slot_bits(call->slots - left, 1),
                           word_of(o, says_whence(raw, has)), kinds,
                           slot_came(w, raw, has)};
            }
        }
    }
    return count;
}

// Of whose slots the texts are that something handed is or holds, at any depth.
static uint64_t texts_held(Kinds *w, const Held *one) {
    unsigned inner = one->held.first | one->held.further;
    uint64_t of = (one->kinds & KEST_INSIDE_TEXT) != 0 ? one->word.of : 0;
    if ((one->kinds & KEST_INSIDE_HANDLE) == 0 ||
        (inner & KEST_INSIDE_TEXT) == 0) {
        return of;
    }
    Within in = inside_it(w, one->word, 0, one->held.further != 0);
    return of | in.whose | in.texts;
}

// What a call gives back: what an array says, and of whose slots a text is.
typedef struct {
    Word word;
    uint64_t texts;
} Given;

#define LAST_LEVEL (KEST_INSIDE_LEVELS - 1u)

// The place of those `level` in from those of one, three being as far in as
// that and further.
static uint32_t place_at(Origins *o, uint32_t node, uint32_t level) {
    for (uint32_t i = 0; i < level; i++) {
        node = inside_of(o, node);
    }
    return level == LAST_LEVEL ? one_place(o, node, inside_of(o, node)) : node;
}

// What of one kind is in those `level` in from something handed: how old, of
// whose slots and how new. It is no newer than any on the way there, and may be
// as old as any of those and whose that is.
typedef struct {
    uint32_t oldest;
    uint64_t of;
    uint32_t newest;
} Right;

static Right right_in(Origins *o, const Held *one, uint32_t level, bool text) {
    Right what = {one->word.oldest,
                  before_it(one->word.oldest) ? one->word.of : 0,
                  MADE(one->came)};
    for (uint32_t i = 0; i <= level; i++) {
        uint32_t node = used(o, place_at(o, one->word.place, i));
        Place *place = &o->all[node];
        bool last = text && i == level;
        uint32_t newest = place->newest[last ? 0 : 1];
        place->read = true;
        what.oldest = older_of(what.oldest, place->oldest);
        what.of |= last ? place->texts : place->whose;
        what.newest = newest < what.newest ? newest : what.newest;
    }
    return what;
}

static void right_goes(Origins *o, uint32_t node, Right what, bool text) {
    uint32_t newest[2] = {text ? what.newest : 0, text ? 0 : what.newest};
    if (text) {
        put_text(o, node, what.of);
        put_in(o, node, NOBODYS, 0, newest);
    } else {
        put_in(o, node, what.oldest, what.of, newest);
    }
}

// The places of what a call has in hand, one for each type: one more than its
// number, by the bit that the type goes by, or nought before there is any.
typedef uint32_t ByType[64];

// What is `level` in from a place, of `types`, is one with all in `by` that is
// of the same type.
static void same_type(Origins *o, ByType by, uint32_t node, uint32_t level,
                      uint64_t types) {
    for (uint32_t bit = 0; types != 0; bit++, types >>= 1) {
        if ((types & 1u) == 0) {
            continue;
        }
        uint32_t place = place_at(o, node, level);
        by[bit] =
            1u + (by[bit] == 0 ? place : one_place(o, by[bit] - 1u, place));
    }
}

// All that a call may move: for each type what of it there is, together, and
// the same of the texts.
typedef struct {
    ByType place;
    Right of[64];
    Right texts;
} Load;

static void also(Right *all, Right one) {
    all->oldest = older_of(all->oldest, one.oldest);
    all->of |= one.of;
    newest_of(&all->newest, one.newest);
}

// The arrays and stores `level` in something handed, or itself. Those three in
// are in what is two in, and those further in are in what is three in.
static Right arrays_at(Origins *o, const Held *one, uint32_t level) {
    if (level == 0) {
        return (Right){one->word.oldest,
                       before_it(one->word.oldest) ? one->word.of : 0,
                       MADE(one->came)};
    }
    Right all = right_in(o, one, level - 1u, false);
    if (level == LAST_LEVEL) {
        also(&all, right_in(o, one, level, false));
    }
    return all;
}

// Takes what of `types` is in something handed, and its texts.
static void load(Origins *o, Load *all, const Held *one, uint64_t types) {
    if ((one->kinds & KEST_INSIDE_TEXT) != 0) {
        also(&all->texts, (Right){NOBODYS, one->word.of, MADE(one->came)});
    }
    for (uint32_t level = 0;
         (one->kinds & KEST_INSIDE_HANDLE) != 0 && level < KEST_INSIDE_LEVELS;
         level++) {
        if ((kest_inside_holds(&one->held, UINT64_MAX, level) &
             KEST_INSIDE_TEXT) != 0) {
            also(&all->texts, right_in(o, one, level, true));
        }
        uint64_t left = kest_inside_types(&one->held, level) & types;
        if (left == 0) {
            continue;
        }
        same_type(o, all->place, one->word.place, level, left);
        Right there = arrays_at(o, one, level);
        for (uint32_t bit = 0; left != 0; bit++, left >>= 1) {
            if ((left & 1u) != 0) {
                also(&all->of[bit], there);
            }
        }
    }
}

// Lays it inside those of a place, which hold what `takes` says: into one of a
// type in `into`, or into what the call makes and puts there.
static void unload(Origins *o, Load *all, uint32_t node,
                   const KestInside *takes, uint64_t into) {
    for (uint32_t level = 0; level < KEST_INSIDE_LEVELS; level++) {
        if ((kest_inside_holds(takes, into, level) & KEST_INSIDE_TEXT) != 0) {
            right_goes(o, place_at(o, node, level), all->texts, true);
        }
        uint64_t left = level == 0 ? 0 : kest_inside_put(takes, into, level);
        for (uint32_t bit = 0; left != 0; bit++, left >>= 1) {
            if ((left & 1u) == 0 || all->place[bit] == 0) {
                continue;
            }
            same_type(o, all->place, node, level, (uint64_t)1 << bit);
            right_goes(o, place_at(o, node, level - 1u), all->of[bit], false);
            if (level == LAST_LEVEL) {
                right_goes(o, place_at(o, node, level), all->of[bit], false);
            }
        }
    }
}

static Load nothing_loaded(void) {
    Load all = {.texts = {NOBODYS, 0, 0}};
    for (uint32_t bit = 0; bit < 64; bit++) {
        all.of[bit] = (Right){NOBODYS, 0, 0};
    }
    return all;
}

// Which types may be put inside what holds `takes`.
static uint64_t put_inside(const KestInside *takes, uint64_t into) {
    uint64_t types = 0;
    for (uint32_t level = 1; level < KEST_INSIDE_LEVELS; level++) {
        types |= kest_inside_put(takes, into, level);
    }
    return types;
}

// What a call makes may be put into those of a place too, and hold more of
// what it makes; and what the host kept may, with `kept`.
static void made_by_depth(Kinds *w, uint32_t node, const KestInside *takes,
                          uint64_t made, uint64_t kept) {
    Origins *o = &w->v->origins;
    for (uint32_t in = 0; in < KEST_INSIDE_LEVELS; in++) {
        unsigned kinds = kest_inside_holds(takes, made, in);
        if ((kinds & HELD_KINDS) != 0) {
            bool leads = (kinds & KEST_INSIDE_HANDLE) != 0;
            uint32_t here[2] = {(kinds & KEST_INSIDE_TEXT) != 0 ? made_here(w)
                                                                : 0,
                                leads ? made_here(w) : 0};
            put_in(o, place_at(o, node, in), leads ? made_here(w) : NOBODYS, 0,
                   here);
        }
        if ((kest_inside_holds(takes, kept, in) & KEST_INSIDE_HANDLE) != 0) {
            const uint32_t none[2] = {0, 0};
            put_in(o, place_at(o, node, in), THE_HOSTS, 0, none);
        }
    }
}

// Into which types of array and store that something handed over holds a call
// puts what it makes.
static uint64_t made_in(const Calling *call, const Held *one) {
    return call->makes && (one->kinds & KEST_INSIDE_HANDLE) != 0 &&
                   (one->slot & call->puts.made_into) != 0
               ? call->puts.made
               : 0;
}

// One that a call makes is in every place it puts one of that type: in another
// argument, in another slot or further in. So what is read out of any of them
// is as old, and whose, as what is in the others.
static void made_in_all(Origins *o, const Calling *call, uint32_t count) {
    Load all = nothing_loaded();
    for (unsigned lays = 0; lays < 2; lays++) {
        for (uint32_t h = 0; h < count; h++) {
            const Held *one = &o->handed[h];
            uint64_t made = made_in(call, one);
            for (uint32_t level = 1; made != 0 && level < KEST_INSIDE_LEVELS;
                 level++) {
                uint64_t left = kest_inside_put(&one->held, made, level);
                Right there = {NOBODYS, 0, 0};
                if (lays == 0 && left != 0) {
                    there = arrays_at(o, one, level);
                }
                for (uint32_t bit = 0; left != 0; bit++, left >>= 1) {
                    if ((left & 1u) == 0) {
                        continue;
                    }
                    if (lays == 0) {
                        also(&all.of[bit], there);
                        continue;
                    }
                    right_goes(o, place_at(o, one->word.place, level - 1u),
                               all.of[bit], false);
                    if (level == LAST_LEVEL) {
                        right_goes(o, place_at(o, one->word.place, level),
                                   all.of[bit], false);
                    }
                }
            }
        }
    }
}

// What a call does to the arrays and stores it is handed, and where what it
// gives back came from. `shares` is what goes into those that were there before
// by way of that: it may be what the call made and put there.
static Given call_does(Kinds *w, const Calling *call, Puts *shares) {
    Origins *o = &w->v->origins;
    if (!o->asked) {
        return (Given){{0}, 0};
    }
    const Puts *puts = &call->puts;
    KestInside given = {0};
    if (call->gives != NULL) {
        given = kest_inside(&w->v->insides, call->gives);
    }
    bool gives = (given.itself & KEST_INSIDE_HANDLE) != 0;
    bool text =
        ((given.itself | given.first | given.further) & KEST_INSIDE_TEXT) != 0;
    if (o->handed == NULL) {
        o->handed = KEST_ARENA_ARRAY(o->scratch, Held, o->wide);
        if (o->handed == NULL) {
            o->starved = true;
            return (Given){o->words[ANY_WORD], KEST_ANY_SLOT};
        }
    }
    uint32_t count = held_by(w, call);
    if (!kest_diags_work(w->v->diags, count)) {
        return (Given){o->words[ANY_WORD], KEST_ANY_SLOT};
    }
    uint64_t gives_types = given.itself_types | given.within_types;
    // All that it makes of one type is one, wherever that stands.
    ByType new_ones = {0};
    uint64_t moves = 0;
    for (uint32_t h = 0; h < count; h++) {
        const Held *one = &o->handed[h];
        uint64_t handed = (one->slot & puts->into) != 0 ? puts->handed : 0;
        uint64_t made = made_in(call, one);
        // A text alone has no arrays that anything goes into.
        if ((one->kinds & KEST_INSIDE_HANDLE) == 0) {
            continue;
        }
        moves |= put_inside(&one->held, handed);
        made_by_depth(w, one->word.place, &one->held, made,
                      call->kept ? handed | made : 0);
        for (uint32_t level = 0; level < KEST_INSIDE_LEVELS; level++) {
            // What it made is inside what it was handed, and never that.
            uint64_t new_there =
                level == 0 ? 0 : kest_inside_put(&one->held, made, level);
            same_type(o, new_ones, one->word.place, level, new_there);
            if (call->kept) {
                same_type(o, o->kept, one->word.place, level,
                          kest_inside_types(&one->held, level) &
                              (handed | made));
            }
        }
        // What it puts into something that was there before may be what it
        // gives back, or in that: it is further in than what takes it.
        uint64_t further = 0;
        for (uint32_t level = KEST_INSIDE_LEVELS; level-- > 0;) {
            uint64_t there = kest_inside_types(&one->held, level);
            further |= level == LAST_LEVEL ? there : 0;
            uint64_t takes = there & made;
            if (takes != 0 && (further & gives_types) != 0) {
                Right old = arrays_at(o, one, level);
                if (before_it(old.oldest)) {
                    shares->handed |= takes;
                    shares->into |= old.of;
                }
            }
            further |= there;
        }
    }
    made_in_all(o, call, count);
    Load moved = nothing_loaded();
    for (uint32_t h = 0; h < count; h++) {
        if ((o->handed[h].slot & puts->from) != 0) {
            load(o, &moved, &o->handed[h], moves);
        }
    }
    for (uint32_t h = 0; h < count; h++) {
        const Held *one = &o->handed[h];
        if ((one->slot & puts->into) != 0 &&
            (one->kinds & KEST_INSIDE_HANDLE) != 0) {
            unload(o, &moved, one->word.place, &one->held, puts->handed);
        }
    }
    // A text it gives back may be any that it was handed.
    uint64_t texts = 0;
    for (uint32_t h = 0; text && h < count; h++) {
        texts |= texts_held(w, &o->handed[h]);
    }
    if (!gives) {
        return (Given){o->words[NO_WORD], texts};
    }
    uint32_t node = place_here(w);
    uint32_t oldest = call->kept ? THE_HOSTS : NOBODYS;
    uint64_t of = 0;
    uint64_t back = given.itself_types & call->back;
    for (uint32_t h = 0; h < count; h++) {
        const Held *one = &o->handed[h];
        if ((one->kinds & KEST_INSIDE_HANDLE) == 0) {
            continue;
        }
        // Given back as it is, or as something out of it.
        if ((back & one->held.itself_types) != 0) {
            of |= before_it(one->word.oldest) ? one->word.of : 0;
            node = one_place(o, node, one->word.place);
            oldest = older_of(oldest, one->word.oldest);
        }
        for (uint32_t in = 0; in < KEST_INSIDE_LEVELS; in++) {
            uint32_t next = in == LAST_LEVEL ? in : in + 1u;
            if ((kest_inside_types(&one->held, next) & back) != 0 &&
                kest_inside_types(&one->held, in) != 0) {
                node = one_place(o, node, place_at(o, one->word.place, next));
                Right held = right_in(o, one, in, false);
                of |= held.of;
                oldest = older_of(oldest, held.oldest);
            }
        }
    }
    if (call->makes) {
        oldest = older_of(oldest, made_here(w));
        // Or in something new.
        Load all = nothing_loaded();
        uint64_t inside = put_inside(&given, UINT64_MAX);
        for (uint32_t h = 0; h < count; h++) {
            load(o, &all, &o->handed[h], inside);
        }
        unload(o, &all, node, &given, UINT64_MAX);
        made_by_depth(w, node, &given, UINT64_MAX, call->kept ? UINT64_MAX : 0);
    }
    for (uint32_t level = 0; level < KEST_INSIDE_LEVELS; level++) {
        uint64_t there = kest_inside_types(&given, level);
        same_type(o, new_ones, node, level, call->makes ? there : 0);
        same_type(o, o->kept, node, level, call->kept ? there : 0);
    }
    if (shares->into != 0) {
        Within in = inside_it(w, (Word){0, node, NOBODYS}, 0, true);
        shares->from = in.whose | in.texts;
        w->laid_in |= in.whose;
    }
    return (Given){
        {of, root_of(o, node), oldest == NOBODYS ? made_here(w) : oldest},
        texts};
}

// Whether what is handed back at a `return` is what the body says it may be of
// what it was handed.
static const char *back_said(Kinds *w, uint32_t count) {
    for (uint32_t k = 0; w->v->origins.asked && k < count; k++) {
        uint32_t pos = w->chunk->slot_count + w->depth - (count - k);
        Kind raw = w->now[pos];
        Kind has = resolved(w->v, w->now, w->chunk->slot_count, pos);
        if ((heap_kinds(w, raw, has) & KEST_INSIDE_HANDLE) == 0 ||
            !before_it(word_of(&w->v->origins, says_whence(raw, has)).oldest)) {
            continue;
        }
        uint64_t types =
            HOLDS_OF(has) == HOLDS_ARRAY || HOLDS_OF(has) == HOLDS_STORE
                ? bit_of(w, has)
                : kest_inside(&w->v->insides,
                              w->module->layout_types[w->chunk->gives])
                      .itself_types;
        if ((types & ~w->chunk->puts_back) != 0) {
            snprintf(w->said, w->room,
                     "`%s` at %u gives back what the body was handed, which "
                     "it does not say it does",
                     w->name, w->at);
            return "K0411";
        }
    }
    return NULL;
}

// Pushes what a call gave back, laid out in `w->laid`: made here where the body
// called makes anything, and otherwise as deep as what it was handed.
static void push_back(Kinds *w, uint32_t slots, bool makes,
                      const uint32_t back[2], Given given) {
    for (uint32_t s = 0; s < slots; s++) {
        Kind one = w->laid[s];
        unsigned kinds = heap_kinds(w, one, one);
        uint32_t deep = NOBODYS;
        for (unsigned k = 0; k < 2; k++) {
            if ((kinds & 1u << k) != 0) {
                deep = came_from_either(deep, back[k]);
            }
        }
        w->laid[s] = read_from(
            w, one,
            (Out){makes ? made_here(w) : deep, given.word, given.texts});
    }
    push_run(w, w->laid, slots);
}

// A layout whose values are bytes and nothing else, which is what text is
// read out of and written into as it is.
static bool just_bytes(Kinds *w, uint32_t which) {
    uint32_t slots = laid_out(w->v, which, w->laid);
    return w->module->layouts[which].size == 1 && slots == 1 &&
           HOLDS_OF(w->laid[0]) == HOLDS_NUMBER;
}

// Whether an element of the array a slot holds has a field of layout `field`
// at `offset` bytes.
static const char *element_field(Kinds *w, Kind array, uint32_t offset,
                                 uint32_t field, bool writing) {
    uint32_t of = LAID_OF(array);
    if (HOLDS_OF(array) == HOLDS_ZERO) {
        return NULL;
    }
    if (of == 0 || !field_of(w->module, w->module->layout_types[of - 1], offset,
                             w->module->layout_types[field], writing)) {
        snprintf(w->said, w->room,
                 "`%s` at %u %s layout %u at %u bytes into an element that "
                 "has no such field there",
                 w->name, w->at, writing ? "writes" : "reads", field, offset);
        return "K0411";
    }
    return NULL;
}

// Whether the slots of the frame from `from` are a value of layout `field` that
// may be written `offset` bytes into an element of the array a slot holds:
// what a load of them and a write of what it left on the stack would ask.
static const char *written_from(Kinds *w, Kind array, uint32_t offset,
                                uint32_t field, uint32_t from) {
    uint32_t slots = w->module->layouts[field].slots;
    const char *wrong = NULL;
    for (uint32_t s = 0; s < slots; s++) {
        if ((wrong = needs_slot(w, from + s, NEEDS_ANYTHING)) != NULL) {
            return wrong;
        }
    }
    lift(w, from, slots, w->spare);
    lay(w, w->chunk->slot_count + w->depth, w->spare, slots);
    w->depth += slots;
    if ((wrong = fits_top(w, field, slots)) == NULL &&
        (wrong = element_field(w, array, offset, field, true)) == NULL) {
        wrong = kept_in(w, array, slots, slots);
    }
    w->depth -= slots;
    return wrong;
}

// Whether all of `whole` is a run of `count` things each `step` bytes wide
// with a value of type `field` at `offset` bytes into the first of them: a
// fixed run of them, or a run of runs read as one run of what the innermost
// holds, which is how a place at more than one index worked out while running
// is reached. Each of the outer run's has to be all of a run of the inner, and
// nothing less: a run found inside one of them would be stepped along past its
// end into the next.
static bool all_a_run(const KestType *whole, uint32_t step, uint32_t count,
                      uint32_t offset, const KestType *field, bool writing) {
    if (whole == NULL || whole->tag != KEST_T_FIXED || whole->element == NULL) {
        return false;
    }
    if (whole->count == count && whole->element->byte_size == step &&
        offset < step &&
        field_of(NULL, whole->element, offset, field, writing)) {
        return true;
    }
    return whole->count > 0 && count % whole->count == 0 &&
           all_a_run(whole->element, step, count / whole->count, offset, field,
                     writing);
}

// Whether `whole` holds, somewhere inside it, such a run: what an address
// stepped along that run reads.
static bool run_holds(const KestType *whole, uint32_t step, uint32_t count,
                      uint32_t offset, const KestType *field, bool writing) {
    if (whole == NULL) {
        return false;
    }
    if (all_a_run(whole, step, count, offset, field, writing)) {
        return true;
    }
    if (whole->tag == KEST_T_STRUCT && whole->member_count > 0) {
        const KestMember *member =
            &whole->members[member_at(whole, offset, true)];
        return offset >= member->byte_offset &&
               run_holds(member->type, step, count,
                         offset - member->byte_offset, field, writing);
    }
    // Inside one of a run at an index written down: each of them is laid out
    // alike, so the one the offset falls in is asked, as `field_of` does.
    if (whole->tag == KEST_T_FIXED && whole->element != NULL &&
        whole->element->byte_size > 0 && offset < whole->byte_size &&
        run_holds(whole->element, step, count,
                  offset % whole->element->byte_size, field, writing)) {
        return true;
    }
    return false;
}

// The same of one of a run inside an element, read or written at an index
// worked out while running: `count` of them `step` bytes apart, with the
// field `offset` bytes into the first.
static const char *element_run(Kinds *w, Kind array, uint32_t offset,
                               uint32_t field, uint32_t step, uint32_t count,
                               bool writing) {
    uint32_t of = LAID_OF(array);
    if (HOLDS_OF(array) == HOLDS_ZERO) {
        return NULL;
    }
    if (of == 0 || count == 0 ||
        !run_holds(w->module->layout_types[of - 1], step, count, offset,
                   w->module->layout_types[field], writing)) {
        snprintf(w->said, w->room,
                 "`%s` at %u %s %u of layout %u at %u bytes into an "
                 "element that has no such run there",
                 w->name, w->at, writing ? "writes" : "reads", count, field,
                 offset);
        return "K0411";
    }
    return NULL;
}

// Every address this body holds, once something may have moved what they
// point into: an array that grew, one a call was handed, a block of working
// memory given back.
static void forget_addresses(Kinds *w) {
    uint32_t live = w->chunk->slot_count + w->depth;
    kest_diags_slots(w->v->diags, live);
    for (uint32_t s = 0; s < live; s++) {
        if (HOLDS_OF(w->now[s]) == HOLDS_ADDRESS) {
            put(w, s, HOLDS_JUNK);
        }
    }
}

// Whether any of the top `n` slots may be a way to an array: a call handed
// one can grow it. One that a case carries is as much a way there as one by
// itself, so a slot is asked for what it is read as.
static bool hands_over_a_handle(Kinds *w, uint32_t n) {
    for (uint32_t k = 1; k <= n; k++) {
        Holds is = HOLDS_OF(resolved(w->v, w->now, w->chunk->slot_count,
                                     w->chunk->slot_count + w->depth - k));
        if (is == HOLDS_ARRAY || is == HOLDS_STORE || is == HOLDS_ANY ||
            is == HOLDS_ADDRESS || is == HOLDS_PAYLOAD) {
            return true;
        }
    }
    return false;
}

static Kind constant_holds(const KestModule *module, const KestChunk *chunk,
                           uint32_t which) {
    // What the walk before this one refuses, read as nothing rather than past
    // the end: the verifier is what the machine trusts, and it does not read
    // what it has not asked about either.
    if (which >= chunk->constant_count) {
        return HOLDS_ANY;
    }
    uint8_t class = chunk->constant_classes[which];
    if (class == KEST_CONST_TEXT) {
        return deeper_of(HOLDS_TEXT, NOBODYS);
    }
    if (class == KEST_CONST_FN) {
        uint64_t function = (uint64_t)chunk->constants[which].integer;
        return function < module->count && function < EXACTLY
                   ? KIND(HOLDS_FUNCTION, EXACTLY | (uint32_t)function)
                   : KIND(HOLDS_FUNCTION, 0);
    }
    // A constant is kept once however many places use it, so the nought
    // after an empty piece of text is the nought every other use reads too.
    if (chunk->constants[which].integer == 0) {
        return HOLDS_ZERO;
    }
    // A small whole number keeps what it is, which is what says which case a
    // value being made is.
    int64_t value = chunk->constants[which].integer;
    // The length of the text before it -- or a number of the same value,
    // which is kept in the same place: a case's tag of two after `"hi"` is
    // that one constant. Read as a length and nothing else, the tag said
    // every case, and a value of the third case was held to carrying what
    // the first one does.
    if (class == KEST_CONST_INT && which > 0 &&
        chunk->constant_classes[which - 1] == KEST_CONST_TEXT) {
        return value > 0 && value < (int64_t)ALL_CASES
                   ? HOLDS_LENGTH | ((Kind)(value + 1) << 32)
                   : HOLDS_LENGTH;
    }
    if (class == KEST_CONST_INT && value > 0 && value < 0x7FFFFFFE) {
        return KIND(HOLDS_NUMBER, 0) | ((Kind)(value + 1) << 32);
    }
    return HOLDS_NUMBER;
}

// What slot `i` of a run of `count` constants from `first` holds: a piece of
// text beside its own length, which the constant after it is, is one piece.
static Kind constant_run_holds(const KestModule *module, const KestChunk *chunk,
                               uint32_t first, uint32_t count, uint32_t i) {
    Kind kind = constant_holds(module, chunk, first + i);
    uint32_t at = first + i;
    if (HOLDS_OF(kind) == HOLDS_TEXT && i + 1 < count &&
        at + 1 < chunk->constant_count &&
        chunk->constant_classes[at + 1] == KEST_CONST_INT) {
        return kind | ((Kind)PAIRED << 8);
    }
    if (i > 0 && at < chunk->constant_count &&
        chunk->constant_classes[at] == KEST_CONST_INT &&
        chunk->constant_classes[at - 1] == KEST_CONST_TEXT &&
        HOLDS_OF(kind) == HOLDS_LENGTH) {
        return kind | ((Kind)PAIRED << 8);
    }
    return kind;
}

// Simple instructions, as what they read from the top down and what they
// leave from the bottom up, one letter a slot: `n` a number, `t` text and its
// length (two slots), `h` an array, `s` a store, `a` an address.
static const char *simply(Kinds *w, const char *reads, const char *leaves) {
    uint32_t n = 1;
    for (const char *r = reads; *r != '\0'; r++) {
        const char *wrong = NULL;
        switch (*r) {
        case 'n':
            wrong = needs_top(w, n++, NEEDS_NUMBER);
            break;
        case 'h':
            wrong = needs_top(w, n++, NEEDS_ARRAY);
            break;
        case 's':
            wrong = needs_top(w, n++, NEEDS_STORE);
            break;
        case 't':
            wrong = needs_top(w, n++, NEEDS_LENGTH);
            if (wrong == NULL) {
                wrong = needs_top(w, n++, NEEDS_TEXT);
            }
            if (wrong == NULL) {
                uint32_t at = w->chunk->slot_count + w->depth - n + 1;
                if (!one_piece(
                        resolved(w->v, w->now, w->chunk->slot_count, at),
                        resolved(w->v, w->now, w->chunk->slot_count, at + 1))) {
                    wrong = not_one_piece(w, at);
                }
            }
            break;
        default:
            break;
        }
        if (wrong != NULL) {
            return wrong;
        }
    }
    w->depth -= n - 1;
    for (const char *l = leaves; *l != '\0'; l++) {
        switch (*l) {
        case 'n':
            push(w, HOLDS_NUMBER);
            break;
        case 't':
            push_made(w, TEXT_KIND);
            push_made(w, LENGTH_KIND);
            break;
        default:
            break;
        }
    }
    return NULL;
}

// Whether a function value is called as keeping every promise of the body
// that calls it. The proof over what each body reaches follows `call` and
// cannot follow this: which function it enters is a number only a run knows.
// What a walk does know is the type it is called as, and every function that
// becomes a value of that type was held to it where it did, so a promise the
// type carries is one the function keeps; or which function it is exactly,
// whose own promises are proved on their own. `K0623` asks the same at the
// call, of a number a host wrote.
static const char *called_as_promised(Kinds *w, uint32_t of) {
    const KestChunk *mine = w->chunk;
    if (!mine->no_alloc && !mine->no_host && !mine->deterministic) {
        return NULL;
    }
    bool no_alloc = false;
    bool no_host = false;
    bool deterministic = false;
    if (of & EXACTLY) {
        const KestChunk *callee = w->module->functions[of & ~EXACTLY];
        no_alloc = callee->no_alloc;
        no_host = callee->no_host;
        deterministic = callee->deterministic;
    } else {
        const KestType *type = function_type(w->v, of);
        if (type != NULL && type->tag == KEST_T_FN) {
            no_alloc = type->no_alloc;
            no_host = type->no_host;
            deterministic = type->deterministic;
        }
    }
    const char *broken = mine->no_alloc && !no_alloc ? "no.alloc"
                         : mine->no_host && !no_host ? "no.host"
                         : mine->deterministic && !deterministic
                             ? "deterministic"
                             : NULL;
    if (broken == NULL) {
        return NULL;
    }
    snprintf(w->said, w->room,
             "`%s` at %u calls a function value that does not promise `%s`, "
             "and `%s` promises it",
             w->name, w->at, broken, w->name);
    return "K0405";
}

// An element read by an instruction that knows what it is, and is not that.
static const char *misread(Kinds *w) {
    snprintf(w->said, w->room,
             "`%s` at %u reads an element that is not one it can", w->name,
             w->at);
    return "K0411";
}

// An element written whole by an instruction that goes by how far apart the
// elements stand: a value moved without asking what it is, and as wide as an
// element rather than a field of one.
static const char *whole_of(Kinds *w, Kind array, uint32_t which) {
    const KestLaid *layout = &w->module->layouts[which];
    uint32_t of = LAID_OF(array);
    return kest_moves_whole(layout) &&
                   (of == 0 || w->module->layouts[of - 1].size == layout->size)
               ? NULL
               : misread(w);
}

// Every row of a run that an index worked out while running may be at.
static void rows_gone_over(Verifying *v, uint32_t rows, uint32_t slots) {
    kest_diags_looked(v->diags, rows);
    kest_diags_slots(v->diags, rows * slots);
}

// What one instruction does to what every slot holds, read off the machine's
// handler for it the way `kest_op_stack` reads what it does to the depth.
// Answers the refusal's code, with what was wrong in `said`, or NULL.
static const char *kinds_step(Kinds *w) {
    const KestChunk *chunk = w->chunk;
    const KestModule *module = w->module;
    Verifying *v = w->v;
    uint8_t op = chunk->code[w->at];
    uint32_t u[5] = {0, 0, 0, 0, 0};
    for (uint32_t k = 0; k < (kest_op_wide(op) - 1) / 2 && k < 5; k++) {
        u[k] = kest_chunk_u16(chunk, w->at + 1 + 2 * k);
    }
    const char *wrong = NULL;
    switch ((KestOp)op) {
    case KEST_OP_CONST:
        push(w, constant_holds(module, chunk, u[0]));
        return NULL;
    case KEST_OP_CONST_RUN:
        kest_diags_slots(v->diags, u[1]);
        for (uint32_t i = 0; i < u[1]; i++) {
            push(w, constant_run_holds(module, chunk, u[0], u[1], i));
        }
        return NULL;
    case KEST_OP_CONST_AT: {
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        w->depth--;
        // A row of a table that holds enums is one by itself, and is any of
        // them after.
        rows_gone_over(v, u[2], u[1]);
        for (uint32_t row = 0; w->made != 0 && row < u[2]; row++) {
            for (uint32_t k = 0; k < u[1]; k++) {
                push(w, constant_run_holds(module, chunk, u[0] + row * u[1],
                                           u[1], k));
            }
            if ((wrong = made_case(w, w->made - 1u)) != NULL) {
                return wrong;
            }
            w->depth -= u[1];
            lift(w, chunk->slot_count + w->depth, u[1], w->spare);
            for (uint32_t k = 0; k < u[1]; k++) {
                w->row[k] = row == 0 ? w->spare[k]
                                     : met(v, w->row, 0, k, w->spare, 0, k);
            }
        }
        if (w->made != 0) {
            push_run(w, w->row, u[1]);
            return NULL;
        }
        for (uint32_t k = 0; k < u[1]; k++) {
            Kind all = constant_run_holds(module, chunk, u[0], u[1], k);
            for (uint32_t row = 1; row < u[2]; row++) {
                all = joined(v, all,
                             constant_run_holds(module, chunk,
                                                u[0] + row * u[1], u[1], k));
            }
            push(w, all);
        }
        return NULL;
    }
    case KEST_OP_LOAD:
        if ((wrong = needs_slot(w, u[0], NEEDS_ANYTHING)) != NULL) {
            return wrong;
        }
        push_from(w, u[0], 1);
        return NULL;
    case KEST_OP_LOAD2:
        if ((wrong = needs_slot(w, u[0], NEEDS_ANYTHING)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_ANYTHING)) != NULL) {
            return wrong;
        }
        // Two slots side by side are a run of two, as `load.n` loads one.
        if (u[1] == u[0] + 1) {
            push_from(w, u[0], 2);
        } else {
            push_from(w, u[0], 1);
            push_from(w, u[1], 1);
        }
        return NULL;
    case KEST_OP_LOADK:
        if ((wrong = needs_slot(w, u[0], NEEDS_ANYTHING)) != NULL) {
            return wrong;
        }
        push_from(w, u[0], 1);
        push(w, constant_holds(module, chunk, u[1]));
        return NULL;
    case KEST_OP_LOADN:
        for (uint32_t i = 0; i < u[1]; i++) {
            if ((wrong = needs_slot(w, u[0] + i, NEEDS_ANYTHING)) != NULL) {
                return wrong;
            }
        }
        push_from(w, u[0], u[1]);
        return NULL;
    case KEST_OP_STORE:
        if ((wrong = needs_top(w, 1, NEEDS_ANYTHING)) != NULL) {
            return wrong;
        }
        lift(w, chunk->slot_count + w->depth - 1, 1, w->spare);
        lay(w, u[0], w->spare, 1);
        w->depth--;
        return NULL;
    case KEST_OP_MOVE:
        if ((wrong = needs_slot(w, u[1], NEEDS_ANYTHING)) != NULL) {
            return wrong;
        }
        lift(w, u[1], 1, w->spare);
        lay(w, u[0], w->spare, 1);
        return NULL;
    case KEST_OP_STOREN:
        for (uint32_t i = 0; i < u[1]; i++) {
            if ((wrong = needs_top(w, u[1] - i, NEEDS_ANYTHING)) != NULL) {
                return wrong;
            }
        }
        lift(w, chunk->slot_count + w->depth - u[1], u[1], w->spare);
        lay(w, u[0], w->spare, u[1]);
        w->depth -= u[1];
        return NULL;
    case KEST_OP_STORE_K:
        put(w, u[0], constant_holds(module, chunk, u[1]));
        return NULL;
    case KEST_OP_FIELD: {
        // `offset`, `size`, `total`: the `size` slots at `offset` of the
        // `total` on top are what is left. One past the end of its value was
        // refused before this walk and is not followed here.
        if (u[0] + u[1] > u[2]) {
            return NULL;
        }
        uint32_t base = chunk->slot_count + w->depth - u[2];
        lift(w, base + u[0], u[1], w->spare);
        w->depth -= u[2];
        push_run(w, w->spare, u[1]);
        return NULL;
    }
    case KEST_OP_ROTATE: {
        // The top one moved under the rest, which move up together. A rotation
        // of none was refused before this walk, and moves nothing here.
        if (u[0] == 0) {
            return NULL;
        }
        uint32_t base = chunk->slot_count + w->depth - u[0];
        lift(w, base + u[0] - 1, 1, w->spare);
        lift(w, base, u[0] - 1, w->spare + 1);
        lay(w, base, w->spare, u[0]);
        return NULL;
    }
    case KEST_OP_POP:
        w->depth--;
        return NULL;
    case KEST_OP_POPN:
        w->depth -= u[0];
        return NULL;
    case KEST_OP_TRUE:
        push(w, KIND(HOLDS_NUMBER, 0) | ((Kind)2 << 32));
        return NULL;
    case KEST_OP_FALSE:
        push(w, HOLDS_ZERO);
        return NULL;

    case KEST_OP_ARRAY: {
        uint32_t slots = module->layouts[u[1]].slots;
        for (uint32_t e = 0; e < u[0]; e++) {
            if ((wrong = fits_top(w, u[1], (u[0] - e) * slots)) != NULL) {
                return wrong;
            }
        }
        push_holding(w, KIND(HOLDS_ARRAY, u[1] + 1), u[0] * slots,
                     u[0] * slots);
        return NULL;
    }
    case KEST_OP_MAKE_ARRAY: {
        // What fills none is never written, which is what `array()` is.
        uint32_t slots = module->layouts[u[0]].slots;
        if ((wrong = needs_top(w, slots + 1, NEEDS_NUMBER)) != NULL ||
            (HOLDS_OF(FROM_TOP(w, slots + 1)) != HOLDS_ZERO &&
             (wrong = fits_top(w, u[0], slots)) != NULL)) {
            return wrong;
        }
        bool filled = HOLDS_OF(FROM_TOP(w, slots + 1)) != HOLDS_ZERO;
        push_holding(w, KIND(HOLDS_ARRAY, u[0] + 1), slots + 1,
                     filled ? slots : 0);
        return NULL;
    }
    case KEST_OP_PUSH:
    case KEST_OP_FIT: {
        uint32_t slots = module->layouts[u[0]].slots;
        if ((wrong = fits_top(w, u[0], slots)) != NULL ||
            (wrong = needs_top_of(w, slots + 1, NEEDS_ARRAY, u[0] + 1)) !=
                NULL ||
            (wrong = kept_in(w, FROM_TOP(w, slots + 1), slots, slots)) !=
                NULL) {
            return wrong;
        }
        w->depth -= slots + 1;
        forget_addresses(w);
        if ((KestOp)op == KEST_OP_FIT) {
            push(w, HOLDS_NUMBER);
        }
        return NULL;
    }
    case KEST_OP_PUSH_TEXT:
    case KEST_OP_FIT_TEXT:
        // Text written into an array as its bytes, so an array of bytes.
        if (!just_bytes(w, u[0])) {
            snprintf(w->said, w->room,
                     "`%s` at %u writes text into an array of layout %u, "
                     "which is not bytes",
                     w->name, w->at, u[0]);
            return "K0411";
        }
        if ((wrong = needs_top(w, 1, NEEDS_LENGTH)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_TEXT)) != NULL ||
            (wrong = needs_top_of(w, 3, NEEDS_ARRAY, u[0] + 1)) != NULL) {
            return wrong;
        }
        w->depth -= 3;
        forget_addresses(w);
        if ((KestOp)op == KEST_OP_FIT_TEXT) {
            push(w, HOLDS_NUMBER);
        }
        return NULL;
    case KEST_OP_ROOM:
        // Room in an array of this layout, or in a store of anything.
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        if (!will_do(v, FROM_TOP(w, 2), NEEDS_STORE, 0) &&
            (wrong = needs_top_of(w, 2, NEEDS_ARRAY, u[0] + 1)) != NULL) {
            return wrong;
        }
        w->depth -= 2;
        forget_addresses(w);
        return NULL;
    case KEST_OP_INDEX:
    case KEST_OP_TAKE: {
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top_of(w, 2, NEEDS_ARRAY, u[0] + 1)) != NULL) {
            return wrong;
        }
        Out made = out_of(w, FROM_TOP(w, 2));
        w->depth -= 2;
        if ((KestOp)op == KEST_OP_TAKE) {
            forget_addresses(w);
        }
        push_laid_at(w, u[0], made);
        return NULL;
    }
    case KEST_OP_ELEM_AT: {
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_ARRAY)) != NULL ||
            (wrong = element_field(w, FROM_TOP(w, 2), u[0], u[1], false)) !=
                NULL) {
            return wrong;
        }
        Out made = out_of(w, FROM_TOP(w, 2));
        w->depth -= 2;
        push_laid_at(w, u[1], made);
        return NULL;
    }
    case KEST_OP_INDEX_LL_W:
    case KEST_OP_INDEX_LL_T:
        if (op == KEST_OP_INDEX_LL_W
                ? !kest_word_or_i32(&module->layouts[u[2]])
                : kest_words_whole(&module->layouts[u[2]]) != 2) {
            return misread(w);
        }
        // fallthrough
    case KEST_OP_INDEX_LL:
        if ((wrong = needs_slot_of(w, u[0], NEEDS_ARRAY, u[2] + 1)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        push_laid_at(w, u[2], out_of(w, SLOT(w, u[0])));
        return NULL;
    case KEST_OP_INDEX_L: {
        if ((wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top_of(w, 1, NEEDS_ARRAY, u[1] + 1)) != NULL) {
            return wrong;
        }
        Out made = out_of(w, FROM_TOP(w, 1));
        w->depth -= 1;
        push_laid_at(w, u[1], made);
        return NULL;
    }
    // The two above, one after the other: the row the first leaves is what the
    // second reads, so it is held to being an array of what is read out of it.
    case KEST_OP_INDEX_LLL:
    case KEST_OP_INDEX_LLL_S: {
        if (op == KEST_OP_INDEX_LLL &&
            !kest_word_or_i32(&module->layouts[u[4]])) {
            return misread(w);
        }
        if ((wrong = needs_slot_of(w, u[0], NEEDS_ARRAY, u[3] + 1)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL ||
            (wrong = needs_slot(w, u[2], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        push_laid_at(w, u[3], out_of(w, SLOT(w, u[0])));
        if ((wrong = needs_top_of(w, 1, NEEDS_ARRAY, u[4] + 1)) != NULL) {
            return wrong;
        }
        Out made = out_of(w, FROM_TOP(w, 1));
        w->depth -= 1;
        push_laid_at(w, u[4], made);
        return NULL;
    }
    case KEST_OP_INDEX_TO:
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top_of(w, 2, NEEDS_ARRAY, u[0] + 1)) != NULL) {
            return wrong;
        }
        {
            Out made = out_of(w, FROM_TOP(w, 2));
            w->depth -= 2;
            set_laid_at(w, u[0], u[1], made);
        }
        return NULL;
    case KEST_OP_INDEX_TO_LL_W:
        if (!kest_moves_whole(&module->layouts[u[0]])) {
            return misread(w);
        }
        // fallthrough
    case KEST_OP_INDEX_TO_LL:
        if ((wrong = needs_slot_of(w, u[2], NEEDS_ARRAY, u[0] + 1)) != NULL ||
            (wrong = needs_slot(w, u[3], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        set_laid_at(w, u[0], u[1], out_of(w, SLOT(w, u[2])));
        return NULL;
    case KEST_OP_ELEM_FROM:
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_ARRAY)) != NULL ||
            (wrong = written_from(w, FROM_TOP(w, 2), u[0], u[1], u[2])) !=
                NULL) {
            return wrong;
        }
        w->depth -= 2;
        return NULL;
    case KEST_OP_ELEM_FROM_LL:
        if ((wrong = needs_slot(w, u[3], NEEDS_ARRAY)) != NULL ||
            (wrong = needs_slot(w, u[4], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        return written_from(w, SLOT(w, u[3]), u[0], u[1], u[2]);
    case KEST_OP_ELEM_FROM_LL_W:
        if ((wrong = needs_slot(w, u[2], NEEDS_ARRAY)) != NULL ||
            (wrong = needs_slot(w, u[3], NEEDS_NUMBER)) != NULL ||
            (wrong = whole_of(w, SLOT(w, u[2]), u[0])) != NULL) {
            return wrong;
        }
        return written_from(w, SLOT(w, u[2]), 0, u[0], u[1]);
    case KEST_OP_POP_LAST: {
        if ((wrong = needs_top_of(w, 1, NEEDS_ARRAY, u[0] + 1)) != NULL) {
            return wrong;
        }
        Out made = out_of(w, FROM_TOP(w, 1));
        w->depth--;
        forget_addresses(w);
        push_laid_at(w, u[0], made);
        push(w, HOLDS_NUMBER);
        return NULL;
    }
    case KEST_OP_CLEAR:
        if ((wrong = simply(w, "h", "")) != NULL) {
            return wrong;
        }
        forget_addresses(w);
        return NULL;
    case KEST_OP_ELEM_ADDR: {
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_ARRAY)) != NULL) {
            return wrong;
        }
        Kind array = FROM_TOP(w, 2);
        w->depth -= 2;
        push(w, address_at(v, w->at, LAID_OF(array), CAME_FROM(array), 0,
                           word_of(&v->origins, array)));
        return NULL;
    }
    case KEST_OP_OFFSET_ADDR: {
        // One of `count` things each `stride` bytes wide inside what the
        // address was at: the address says so, and what is read at it has to
        // be inside such a run.
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_ADDRESS)) != NULL) {
            return wrong;
        }
        Kind at = FROM_TOP(w, 2);
        w->depth -= 2;
        bool one_run = stepped_of(v, at) == 0 && u[0] != 0 && u[1] != 0;
        push(w,
             address_at(v, w->at, one_run ? AT_OF(at) : 0u, AT_CAME_FROM(at),
                        one_run ? u[0] << 16 | u[1] : 0u, address_word(v, at)));
        return NULL;
    }
    case KEST_OP_LOAD_AT: {
        if ((wrong = needs_top(w, 1, NEEDS_ADDRESS)) != NULL) {
            return wrong;
        }
        uint32_t of = AT_OF(FROM_TOP(w, 1));
        Out deep = out_of(w, FROM_TOP(w, 1));
        uint32_t stepped = stepped_of(v, FROM_TOP(w, 1));
        if (of == 0 ||
            !(stepped == 0 ? field_of(module, module->layout_types[of - 1],
                                      u[0], module->layout_types[u[1]], false)
                           : run_holds(module->layout_types[of - 1],
                                       stepped >> 16, stepped & 0xFFFFu, u[0],
                                       module->layout_types[u[1]], false))) {
            snprintf(w->said, w->room,
                     "`%s` at %u reads layout %u at %u bytes into what an "
                     "address is at, which has no such field there",
                     w->name, w->at, u[1], u[0]);
            return "K0411";
        }
        w->depth--;
        push_laid_at(w, u[1], deep);
        return NULL;
    }
    case KEST_OP_LOAD_ELEM:
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_ARRAY)) != NULL ||
            (wrong = element_field(w, FROM_TOP(w, 2), u[0], u[1], false)) !=
                NULL) {
            return wrong;
        }
        push_laid_at(w, u[1], out_of(w, FROM_TOP(w, 2)));
        return NULL;
    case KEST_OP_LOAD_ELEM_RUN:
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 3, NEEDS_ARRAY)) != NULL ||
            (wrong = element_run(w, FROM_TOP(w, 3), u[0], u[1], u[2], u[3],
                                 false)) != NULL) {
            return wrong;
        }
        push_laid_at(w, u[1], out_of(w, FROM_TOP(w, 3)));
        return NULL;
    case KEST_OP_STORE_ELEM_RUN: {
        uint32_t slots = module->layouts[u[1]].slots;
        if ((wrong = fits_top(w, u[1], slots)) != NULL ||
            (wrong = needs_top(w, slots + 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, slots + 2, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, slots + 3, NEEDS_ARRAY)) != NULL ||
            (wrong = element_run(w, FROM_TOP(w, slots + 3), u[0], u[1], u[2],
                                 u[3], true)) != NULL ||
            (wrong = kept_in(w, FROM_TOP(w, slots + 3), slots, slots)) !=
                NULL) {
            return wrong;
        }
        w->depth -= slots + 3;
        return NULL;
    }
    case KEST_OP_STORE_ELEM: {
        uint32_t slots = module->layouts[u[1]].slots;
        if ((wrong = fits_top(w, u[1], slots)) != NULL ||
            (wrong = needs_top(w, slots + 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, slots + 2, NEEDS_ARRAY)) != NULL ||
            (wrong = element_field(w, FROM_TOP(w, slots + 2), u[0], u[1],
                                   true)) != NULL ||
            (wrong = kept_in(w, FROM_TOP(w, slots + 2), slots, slots)) !=
                NULL) {
            return wrong;
        }
        w->depth -= slots + 2;
        return NULL;
    }
    case KEST_OP_STORE_ELEM_LL: {
        uint32_t slots = module->layouts[u[1]].slots;
        if ((wrong = needs_slot(w, u[2], NEEDS_ARRAY)) != NULL ||
            (wrong = needs_slot(w, u[3], NEEDS_NUMBER)) != NULL ||
            (wrong = fits_top(w, u[1], slots)) != NULL ||
            (wrong = element_field(w, SLOT(w, u[2]), u[0], u[1], true)) !=
                NULL ||
            (wrong = kept_in(w, SLOT(w, u[2]), slots, slots)) != NULL) {
            return wrong;
        }
        w->depth -= slots;
        return NULL;
    }
    case KEST_OP_STORE_ELEM_LL_W: {
        uint32_t slots = module->layouts[u[0]].slots;
        if ((wrong = needs_slot(w, u[1], NEEDS_ARRAY)) != NULL ||
            (wrong = needs_slot(w, u[2], NEEDS_NUMBER)) != NULL ||
            (wrong = whole_of(w, SLOT(w, u[1]), u[0])) != NULL ||
            (wrong = fits_top(w, u[0], slots)) != NULL ||
            (wrong = element_field(w, SLOT(w, u[1]), 0, u[0], true)) != NULL ||
            (wrong = kept_in(w, SLOT(w, u[1]), slots, slots)) != NULL) {
            return wrong;
        }
        w->depth -= slots;
        return NULL;
    }
    case KEST_OP_LOAD_SLOTS: {
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        w->depth--;
        rows_gone_over(v, u[2], u[3]);
        lift(w, u[0], u[3], w->spare);
        for (uint32_t row = 1; row < u[2]; row++) {
            lift(w, u[0] + row * u[1], u[3], w->row);
            for (uint32_t k = 0; k < u[3]; k++) {
                w->spare[k] = met(v, w->spare, 0, k, w->row, 0, k);
            }
        }
        for (uint32_t k = 0; k < u[3]; k++) {
            if (!will_do(v, w->spare[k], NEEDS_ANYTHING, 0)) {
                return wrong_kind(w, "slot", u[0] + k, w->spare[k],
                                  NEEDS_ANYTHING);
            }
        }
        push_run(w, w->spare, u[3]);
        return NULL;
    }
    case KEST_OP_STORE_SLOTS: {
        // A row a run chooses is any of them, so each is what it held or what
        // is written, whichever it turns out to be.
        for (uint32_t k = 0; k < u[3]; k++) {
            if ((wrong = needs_top(w, u[3] - k, NEEDS_ANYTHING)) != NULL) {
                return wrong;
            }
        }
        if ((wrong = needs_top(w, u[3] + 1, NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        lift(w, chunk->slot_count + w->depth - u[3], u[3], w->spare);
        rows_gone_over(v, u[2], u[3]);
        for (uint32_t row = 0; row < u[2]; row++) {
            uint32_t first = u[0] + row * u[1];
            lift(w, first, u[3], w->row);
            for (uint32_t k = 0; k < u[3]; k++) {
                w->row[k] = met(v, w->row, 0, k, w->spare, 0, k);
            }
            lay(w, first, w->row, u[3]);
        }
        w->depth -= u[3] + 1;
        return NULL;
    }
    case KEST_OP_IN_RUN:
        return needs_top(w, 1, NEEDS_NUMBER);

    case KEST_OP_LEN:
        return simply(w, "h", "n");
    case KEST_OP_TEXT_LEN:
    case KEST_OP_HASH_T:
        return simply(w, "t", "n");
    case KEST_OP_TEXT_AT:
        return simply(w, "nt", "n");
    case KEST_OP_TEXT_IN:
        if ((wrong = needs_slot(w, u[0], NEEDS_TEXT)) != NULL ||
            (wrong = needs_slot(w, u[0] + 1, NEEDS_LENGTH)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        if (!one_piece(resolved(v, w->now, 0, u[0]),
                       resolved(v, w->now, 0, u[0] + 1))) {
            return not_one_piece(w, u[0]);
        }
        push(w, HOLDS_NUMBER);
        return NULL;
    case KEST_OP_TEXT_SLICE:
    case KEST_OP_TEXT_REST: {
        // A cut of text is where the text was: as deep as what it cut.
        bool slicing = (KestOp)op == KEST_OP_TEXT_SLICE;
        uint32_t from = chunk->slot_count + w->depth - (slicing ? 4u : 3u);
        Kind whole = resolved(v, w->now, chunk->slot_count, from);
        uint32_t made = CAME_FROM(whole);
        if ((wrong = simply(w, slicing ? "nnt" : "nt", "t")) != NULL) {
            return wrong;
        }
        w->depth -= 2;
        push(w, with_word(&v->origins, deeper_of(TEXT_KIND, made),
                          word_of(&v->origins, whole)));
        push(w, deeper_of(LENGTH_KIND, made));
        return NULL;
    }
    case KEST_OP_TEXT_MATCHES:
        return simply(w, "tnt", "n");
    case KEST_OP_TEXT_FIND:
        return simply(w, "ntt", "nn");
    case KEST_OP_TEXT_I:
    case KEST_OP_TEXT_U:
    case KEST_OP_TEXT_F:
    case KEST_OP_TEXT_F32:
    case KEST_OP_TEXT_B:
        return simply(w, "n", "t");
    case KEST_OP_TEXT_FLAGS:
    case KEST_OP_TEXT_VALUE: {
        uint32_t slots = module->layouts[u[0]].slots;
        if ((wrong = fits_top(w, u[0], slots)) != NULL) {
            return wrong;
        }
        w->depth -= slots;
        push_made(w, TEXT_KIND);
        push_made(w, LENGTH_KIND);
        return NULL;
    }
    case KEST_OP_CONCAT:
        for (uint32_t i = 0; i < u[0]; i++) {
            if ((wrong = needs_top(w, 2 * i + 1, NEEDS_LENGTH)) != NULL ||
                (wrong = needs_top(w, 2 * i + 2, NEEDS_TEXT)) != NULL) {
                return wrong;
            }
            uint32_t at = chunk->slot_count + w->depth - (2 * i + 2);
            if (!one_piece(resolved(v, w->now, chunk->slot_count, at),
                           resolved(v, w->now, chunk->slot_count, at + 1))) {
                return not_one_piece(w, at);
            }
        }
        w->depth -= 2 * u[0];
        push_made(w, TEXT_KIND);
        push_made(w, LENGTH_KIND);
        return NULL;
    // The same, with a piece a number in one slot where its bit is set; the
    // top of the stack is the last piece.
    case KEST_OP_CONCAT_I: {
        if (u[0] > KEST_NUMBERED_MOST || (u[1] >> u[0]) != 0) {
            snprintf(w->said, w->room,
                     "`%s` at %u says which of %u pieces are numbers in %u",
                     w->name, w->at, u[0], u[1]);
            return "K0411";
        }
        uint32_t down = 0;
        for (uint32_t i = u[0]; i-- > 0;) {
            if ((u[1] >> i) & 1u) {
                if ((wrong = needs_top(w, down + 1, NEEDS_NUMBER)) != NULL) {
                    return wrong;
                }
                down += 1;
                continue;
            }
            if ((wrong = needs_top(w, down + 1, NEEDS_LENGTH)) != NULL ||
                (wrong = needs_top(w, down + 2, NEEDS_TEXT)) != NULL) {
                return wrong;
            }
            uint32_t at = chunk->slot_count + w->depth - (down + 2);
            if (!one_piece(resolved(v, w->now, chunk->slot_count, at),
                           resolved(v, w->now, chunk->slot_count, at + 1))) {
                return not_one_piece(w, at);
            }
            down += 2;
        }
        w->depth -= down;
        push_made(w, TEXT_KIND);
        push_made(w, LENGTH_KIND);
        return NULL;
    }
    case KEST_OP_HASH_VALUE: {
        uint32_t slots = module->layouts[u[0]].slots;
        if ((wrong = fits_top(w, u[0], slots)) != NULL) {
            return wrong;
        }
        w->depth -= slots;
        push(w, HOLDS_NUMBER);
        return NULL;
    }
    case KEST_OP_EQ_VALUE:
    case KEST_OP_NE_VALUE: {
        uint32_t slots = module->layouts[u[0]].slots;
        if ((wrong = fits_top(w, u[0], slots)) != NULL ||
            (wrong = fits_top(w, u[0], 2 * slots)) != NULL) {
            return wrong;
        }
        w->depth -= 2 * slots;
        push(w, HOLDS_NUMBER);
        return NULL;
    }
    case KEST_OP_TEXT_FROM: {
        // An array's bytes read as text, so an array of bytes.
        if ((wrong = needs_top(w, 1, NEEDS_ARRAY)) != NULL) {
            return wrong;
        }
        uint32_t of = LAID_OF(FROM_TOP(w, 1));
        if (HOLDS_OF(FROM_TOP(w, 1)) != HOLDS_ZERO &&
            (of == 0 || !just_bytes(w, of - 1))) {
            snprintf(w->said, w->room,
                     "`%s` at %u reads text out of an array that is not bytes",
                     w->name, w->at);
            return "K0411";
        }
        w->depth--;
        push_made(w, TEXT_KIND);
        push_made(w, LENGTH_KIND);
        return NULL;
    }

    case KEST_OP_NEW_STORE:
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        push_holding(w, KIND(HOLDS_STORE, u[1] + 1), 1, 0);
        return NULL;
    case KEST_OP_ADD:
    case KEST_OP_SET: {
        // What goes into a store is a value of what the store holds, which
        // the handle says.
        bool adding = (KestOp)op == KEST_OP_ADD;
        uint32_t under = adding ? u[0] + 1 : u[0] + 2;
        Kind store = FROM_TOP(w, under);
        uint32_t of = LAID_OF(store);
        if ((wrong = needs_top(w, under, NEEDS_STORE)) != NULL) {
            return wrong;
        }
        if (HOLDS_OF(store) != HOLDS_ZERO &&
            (of == 0 || module->layouts[of - 1].slots != u[0])) {
            snprintf(w->said, w->room,
                     "`%s` at %u writes %u slot(s) into a store of what it "
                     "cannot say is that wide",
                     w->name, w->at, u[0]);
            return "K0411";
        }
        if ((of != 0 && (wrong = fits_top(w, of - 1, u[0])) != NULL) ||
            (wrong = kept_in(w, store, u[0], u[0])) != NULL) {
            return wrong;
        }
        if (!adding && (wrong = needs_top(w, u[0] + 1, NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        w->depth -= under;
        push(w, HOLDS_NUMBER);
        return NULL;
    }
    case KEST_OP_GET: {
        if ((wrong = needs_top(w, 1, NEEDS_NUMBER)) != NULL ||
            (wrong = needs_top(w, 2, NEEDS_STORE)) != NULL) {
            return wrong;
        }
        uint32_t of = LAID_OF(FROM_TOP(w, 2));
        Out made = out_of(w, FROM_TOP(w, 2));
        w->depth -= 2;
        if (of != 0 && module->layouts[of - 1].slots == u[0]) {
            push_laid_at(w, of - 1, made);
        } else {
            for (uint32_t k = 0; k < u[0]; k++) {
                push(w, HOLDS_ANY);
            }
        }
        push(w, HOLDS_NUMBER);
        return NULL;
    }
    case KEST_OP_REMOVE:
    case KEST_OP_STORE_REF:
        return simply(w, "ns", "n");
    case KEST_OP_COUNT:
        return simply(w, "s", "n");
    case KEST_OP_SEEK_FROM:
    case KEST_OP_SEEK_NEXT:
        if ((wrong = needs_slot(w, u[0], NEEDS_STORE)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        put(w, u[1], HOLDS_NUMBER);
        return NULL;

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
        return simply(w, "nn", "n");
    case KEST_OP_NEG_I:
    case KEST_OP_NEG_I_NARROW:
    case KEST_OP_NOT_I:
    case KEST_OP_NARROW:
    case KEST_OP_WRAP:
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
    case KEST_OP_HASH_I:
    case KEST_OP_HASH_F:
    case KEST_OP_FLOAT_BITS:
    case KEST_OP_BITS_F32:
    case KEST_OP_MOD_I_C:
    case KEST_OP_DIV_I_C:
    case KEST_OP_ADD_I_NARROW_C:
    case KEST_OP_SUB_I_NARROW_C:
    case KEST_OP_MUL_I_NARROW_C:
        return simply(w, "n", "n");
    case KEST_OP_EQ_T:
    case KEST_OP_NE_T:
    case KEST_OP_LT_T:
    case KEST_OP_LE_T:
    case KEST_OP_GT_T:
    case KEST_OP_GE_T:
        return simply(w, "tt", "n");
    case KEST_OP_MOD_I_K:
    case KEST_OP_DIV_I_K:
        if ((wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        push(w, HOLDS_NUMBER);
        return NULL;
    case KEST_OP_ADD_I_NARROW_K:
    case KEST_OP_SUB_I_NARROW_K:
    case KEST_OP_MUL_I_NARROW_K:
        if ((wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        push(w, HOLDS_NUMBER);
        return NULL;
    case KEST_OP_ADD_I_NARROW_TO:
    case KEST_OP_SUB_I_NARROW_TO:
        if ((wrong = simply(w, "nn", "")) != NULL) {
            return wrong;
        }
        put(w, u[1], HOLDS_NUMBER);
        return NULL;
    case KEST_OP_ADD_F_TO:
    case KEST_OP_SUB_F_TO:
        if ((wrong = simply(w, "nn", "")) != NULL) {
            return wrong;
        }
        put(w, u[0], HOLDS_NUMBER);
        return NULL;
    case KEST_OP_ADD_F_SELF:
    case KEST_OP_ADD_F32_SELF:
    case KEST_OP_SUB_F_SELF:
    case KEST_OP_SUB_F32_SELF:
        if ((wrong = simply(w, "n", "")) != NULL ||
            (wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        put(w, u[0], HOLDS_NUMBER);
        return NULL;
    case KEST_OP_ADD_MUL_F_SELF:
    case KEST_OP_ADD_MUL_F32_SELF:
    case KEST_OP_SUB_MUL_F_SELF:
    case KEST_OP_SUB_MUL_F32_SELF:
        if ((wrong = simply(w, "nn", "")) != NULL ||
            (wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        put(w, u[0], HOLDS_NUMBER);
        return NULL;
    case KEST_OP_ADD_F_LL:
    case KEST_OP_SUB_F_LL:
        if ((wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL ||
            (wrong = needs_slot(w, u[2], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        put(w, u[0], HOLDS_NUMBER);
        return NULL;
    case KEST_OP_MUL_F_LL:
        if ((wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        push(w, alone(HOLDS_NUMBER));
        return NULL;
    case KEST_OP_ADD_K_SELF:
    case KEST_OP_SUB_K_SELF:
        if ((wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        put(w, u[1], HOLDS_NUMBER);
        return NULL;

    case KEST_OP_JUMP:
    case KEST_OP_LOOP:
    case KEST_OP_STOP:
    // Which kind of contract it says is a number it prints and nothing more.
    case KEST_OP_BROKEN:
        return NULL;
    case KEST_OP_JUMP_FALSE:
    case KEST_OP_JUMP_TRUE:
    case KEST_OP_JUMP_FALSE_LT_C:
    case KEST_OP_JUMP_FALSE_LE_C:
    case KEST_OP_JUMP_FALSE_GT_C:
    case KEST_OP_JUMP_FALSE_GE_C:
    case KEST_OP_JUMP_FALSE_EQ_C:
    case KEST_OP_JUMP_FALSE_NE_C:
        return simply(w, "n", "");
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
        return simply(w, "nn", "");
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
        return needs_slot(w, u[0], NEEDS_NUMBER);
    case KEST_OP_JUMP_FALSE_LT_LL:
    case KEST_OP_JUMP_FALSE_LE_LL:
        if ((wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        return needs_slot(w, u[1], NEEDS_NUMBER);
    case KEST_OP_JUMP_FALSE_LE_E:
    case KEST_OP_JUMP_FALSE_GT_E:
    case KEST_OP_JUMP_FALSE_EQ_E:
    case KEST_OP_JUMP_FALSE_NE_E: {
        // An element read as the number it is weighed as: a layout that is
        // anything else is its bits read as a number.
        if ((wrong = needs_slot_of(w, u[0], NEEDS_ARRAY, u[2] + 1)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        uint32_t slots = laid_out(v, u[2], w->laid);
        if (slots != 1 || HOLDS_OF(w->laid[0]) != HOLDS_NUMBER) {
            snprintf(w->said, w->room,
                     "`%s` at %u weighs an element of a layout that is not "
                     "a number",
                     w->name, w->at);
            return "K0411";
        }
        return NULL;
    }
    case KEST_OP_NEXT_LESS_I:
    case KEST_OP_NEXT_LESS_U:
        if ((wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL ||
            (wrong = needs_slot(w, u[1], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        put(w, u[0], HOLDS_NUMBER);
        return NULL;
    case KEST_OP_WEIGH:
        return NULL;
    case KEST_OP_SCRATCH:
        if (w->region == MOST_REGIONS) {
            snprintf(w->said, w->room,
                     "`%s` at %u opens more blocks of working memory than "
                     "this can count",
                     w->name, w->at);
            return "K0411";
        }
        put(w, u[0], HOLDS_NUMBER);
        w->region++;
        return NULL;
    case KEST_OP_UNSCRATCH: {
        // What the block made is given back: every slot holding any of it,
        // or holding what cannot be told apart from it, holds nothing now.
        if ((wrong = needs_slot(w, u[0], NEEDS_NUMBER)) != NULL) {
            return wrong;
        }
        if (w->region == 0) {
            snprintf(w->said, w->room,
                     "`%s` at %u closes a block of working memory nothing "
                     "opened",
                     w->name, w->at);
            return "K0411";
        }
        forget_addresses(w);
        uint32_t live = chunk->slot_count + w->depth;
        kest_diags_slots(v->diags, live);
        for (uint32_t s = 0; s < live; s++) {
            Holds is = HOLDS_OF(w->now[s]);
            if (is == HOLDS_ANY ||
                (made_on_the_heap(is) && DEPTH_OF(w->now[s]) >= made_here(w))) {
                put(w, s, HOLDS_JUNK);
            }
        }
        w->region--;
        return NULL;
    }

    case KEST_OP_CALL: {
        const KestChunk *callee = module->functions[u[0]];
        uint32_t n = u[1];
        for (uint32_t p = 0; p < callee->takes_count; p++) {
            uint32_t slots = module->layouts[callee->takes[p]].slots;
            if ((wrong = fits_top(w, callee->takes[p], n)) != NULL) {
                return wrong;
            }
            n -= slots;
        }
        uint32_t back[2] = {0, 0};
        Calling call = {
            callee->takes,
            NULL,
            callee->takes_count,
            u[1],
            callee->result_slots > 0 ? module->layout_types[callee->gives]
                                     : NULL,
            {callee->puts_made, callee->puts_handed, callee->puts_from,
             callee->puts_into, callee->puts_made_into},
            callee->puts_back,
            !callee->no_alloc,
            callee->reaches_kept && v->origins.host_keeps};
        if ((wrong = called_with(w, &call, false, back)) != NULL) {
            return wrong;
        }
        bool handed = hands_over_a_handle(w, u[1]);
        Puts shares = {0};
        Given given = call_does(w, &call, &shares);
        if ((wrong = puts_said(w, &shares)) != NULL) {
            return wrong;
        }
        w->depth -= u[1];
        if (handed) {
            forget_addresses(w);
        }
        if (callee->result_slots > 0) {
            push_back(w, laid_out(v, callee->gives, w->laid), !callee->no_alloc,
                      back, given);
        }
        return NULL;
    }
    case KEST_OP_CALL_VALUE: {
        // Which function is a number a run knows, and the type it is called
        // as is the one the instruction names: the machine enters nothing
        // whose type is not that one, so what is handed over and what comes
        // back are that type's. That holds where the slot says exactly which
        // function it is too, since it may hold nought beside that one.
        const KestType *type = module->layout_types[u[2]];
        if (type == NULL || type->tag != KEST_T_FN || type->block ||
            module->called_as == NULL || module->called_as[u[2]] == 0) {
            snprintf(w->said, w->room,
                     "`%s` at %u calls a function value as something that is "
                     "not a function type",
                     w->name, w->at);
            return "K0411";
        }
        if ((wrong = needs_top(w, 1, NEEDS_FUNCTION)) != NULL) {
            return wrong;
        }
        // Nought is whichever function is first, which the machine enters as
        // the type named here or not at all.
        Kind held = FROM_TOP(w, 1);
        uint32_t of = HOLDS_OF(held) == HOLDS_ZERO ? u[2] + 1u : LAID_OF(held);
        if ((wrong = called_as_promised(w, of)) != NULL) {
            return wrong;
        }
        uint32_t n = u[0] + 1;
        if (!function_as(v, of, type)) {
            snprintf(w->said, w->room,
                     "`%s` at %u calls a function value as a type it is not",
                     w->name, w->at);
            return "K0411";
        }
        // What a function type takes and gives is written into room as wide
        // as the widest layout, and a type nothing laid out may be wider.
        for (uint32_t p = 0; p <= type->param_count; p++) {
            const KestType *one =
                p < type->param_count ? type->params[p] : type->result;
            if (one != NULL && one->slots > w->laid_room) {
                snprintf(w->said, w->room,
                         "`%s` at %u calls a function of a type wider than "
                         "anything this program laid out",
                         w->name, w->at);
                return "K0411";
            }
        }
        for (uint32_t p = 0; p < type->param_count; p++) {
            uint32_t at = 0;
            typed(v, type->params[p], w->laid, &at, false);
            if (at >= n) {
                snprintf(w->said, w->room,
                         "`%s` at %u hands over %u slot(s) to a function that "
                         "takes more",
                         w->name, w->at, u[0]);
                return "K0411";
            }
            if ((wrong = fits_laid(w, at, n)) != NULL) {
                return wrong;
            }
            n -= at;
        }
        if (n != 1) {
            snprintf(w->said, w->room,
                     "`%s` at %u hands over %u slot(s) to a function that "
                     "takes %u",
                     w->name, w->at, u[0], u[0] + 1 - n);
            return "K0411";
        }
        uint32_t back[2] = {0, 0};
        Calling call = {NULL,
                        type,
                        type->param_count,
                        u[0] + 1,
                        type->result,
                        {type->no_alloc ? 0 : UINT64_MAX, UINT64_MAX,
                         KEST_ANY_SLOT, KEST_ANY_SLOT,
                         type->no_alloc ? 0 : KEST_ANY_SLOT},
                        UINT64_MAX,
                        !type->no_alloc,
                        v->origins.host_keeps && !type->no_host};
        if ((wrong = called_with(w, &call, false, back)) != NULL) {
            return wrong;
        }
        bool handed = hands_over_a_handle(w, u[0] + 1);
        // The function itself is on top of what it is handed.
        w->depth--;
        call.slots--;
        Puts shares = {0};
        Given given = call_does(w, &call, &shares);
        if ((wrong = puts_said(w, &shares)) != NULL) {
            return wrong;
        }
        w->depth -= u[0];
        if (handed) {
            forget_addresses(w);
        }
        if (u[1] > 0) {
            uint32_t at = 0;
            typed(v, type->result, w->laid, &at, false);
            if (at != u[1]) {
                snprintf(w->said, w->room,
                         "`%s` at %u takes back %u slot(s) from a function "
                         "that gives %u",
                         w->name, w->at, u[1], at);
                return "K0411";
            }
            push_back(w, at, !type->no_alloc, back, given);
        }
        return NULL;
    }
    case KEST_OP_CALL_HOST: {
        const KestExtern *door = &module->externs[u[0]];
        uint32_t n = u[1];
        for (uint32_t p = 0; p < door->takes_count; p++) {
            uint32_t slots = module->layouts[door->takes[p]].slots;
            if ((wrong = fits_top(w, door->takes[p], n)) != NULL) {
                return wrong;
            }
            n -= slots;
        }
        uint32_t back[2] = {0, 0};
        Calling call = {door->takes,
                        NULL,
                        door->takes_count,
                        u[1],
                        u[2] > 0 && door->gives_value
                            ? module->layout_types[door->gives]
                            : NULL,
                        {UINT64_MAX, UINT64_MAX, KEST_ANY_SLOT, KEST_ANY_SLOT,
                         KEST_ANY_SLOT},
                        UINT64_MAX,
                        true,
                        v->origins.host_keeps};
        if ((wrong = called_with(w, &call, true, back)) != NULL) {
            return wrong;
        }
        bool handed = hands_over_a_handle(w, u[1]);
        Puts shares = {0};
        Given given = call_does(w, &call, &shares);
        if ((wrong = puts_said(w, &shares)) != NULL) {
            return wrong;
        }
        w->depth -= u[1];
        if (handed) {
            forget_addresses(w);
        }
        if (u[2] > 0 && door->gives_value) {
            push_laid_at(w, door->gives,
                         (Out){made_here(w), given.word, given.texts});
        } else {
            for (uint32_t k = 0; k < u[2]; k++) {
                push(w, HOLDS_ANY);
            }
        }
        return NULL;
    }
    case KEST_OP_RETURN:
        if (w->region != 0) {
            snprintf(w->said, w->room,
                     "`%s` at %u leaves with %u block(s) of working memory "
                     "open",
                     w->name, w->at, w->region);
            return "K0411";
        }
        if (u[0] > 0) {
            wrong = fits_top(w, chunk->gives, u[0]);
            return wrong != NULL ? wrong : back_said(w, u[0]);
        }
        return NULL;
    }
    return NULL;
}

// What a frame holds at each place two ways meet, a page at a time. Most of a
// wide frame is the same at one of them as at the one before it, which then
// hold one page between them. A place that is changed copies it first, and
// writes over its own copy from then on, so there are never more pages than
// two whole frames a place would take, and mostly one frame and a few pages.
#define PAGE_KINDS 256u
typedef struct {
    // Whether another place holds it too, and it is copied before it changes.
    bool shared;
    Kind kinds[];
} Page;

typedef struct {
    // The pages of each place, NULL where nothing has arrived yet.
    Page ***at;
    // How far up each place's frame goes over what the body declares.
    const uint32_t *depth;
    uint32_t slots;
    uint32_t wide;
    // The place that was arrived at last, whose pages the next most likely
    // holds too.
    uint32_t last;
    // One frame in one piece, for the pages of two ways that differ.
    Kind *whole;
    KestArena *scratch;
    bool starved;
} Kept;

// How many slots of the page that starts at `from` are below `live`.
static uint32_t page_holds(uint32_t from, uint32_t live) {
    return live - from < PAGE_KINDS ? live - from : PAGE_KINDS;
}

static Page *page_of(Kept *kept, uint32_t from, const Kind *kinds,
                     uint32_t many) {
    Page *page = kest_arena_alloc(
        kept->scratch,
        sizeof(Page) + sizeof(Kind) * page_holds(from, kept->wide),
        _Alignof(Page));
    if (page == NULL) {
        kept->starved = true;
        return NULL;
    }
    page->shared = false;
    memcpy(page->kinds, kinds + from, sizeof(Kind) * many);
    return page;
}

// How many slots are moved or held to one another in the time that one is gone
// over by itself.
#define AT_ONCE 8u

static void frame_at(Verifying *v, const Kept *kept, uint32_t place,
                     Kind *into) {
    uint32_t live = kept->slots + kept->depth[place];
    kest_diags_slots(v->diags, live / AT_ONCE);
    for (uint32_t from = 0; from < live; from += PAGE_KINDS) {
        memcpy(into + from, kept->at[place][from / PAGE_KINDS]->kinds,
               sizeof(Kind) * page_holds(from, live));
    }
}

// The first way into a place, which it holds as it came.
static bool first_there(Kept *kept, uint32_t place, const Kind *now) {
    uint32_t live = kept->slots + kept->depth[place];
    Page **pages =
        KEST_ARENA_ARRAY(kept->scratch, Page *, kept->wide / PAGE_KINDS + 1);
    if (pages == NULL) {
        kept->starved = true;
        return false;
    }
    Page **beside = kept->last == UINT32_MAX ? NULL : kept->at[kept->last];
    uint32_t beside_live =
        beside == NULL ? 0 : kept->slots + kept->depth[kept->last];
    for (uint32_t from = 0; from < live; from += PAGE_KINDS) {
        uint32_t many = page_holds(from, live);
        Page *page = NULL;
        if (from + many <= beside_live) {
            page = beside[from / PAGE_KINDS];
            if (memcmp(page->kinds, now + from, sizeof(Kind) * many) != 0) {
                page = NULL;
            } else {
                page->shared = true;
            }
        }
        if (page == NULL) {
            page = page_of(kept, from, now, many);
            if (page == NULL) {
                return false;
            }
        }
        pages[from / PAGE_KINDS] = page;
    }
    kept->at[place] = pages;
    kept->last = place;
    return true;
}

// Folds what one way into a place holds into what the others did, as far up
// as the stack is there. Answers whether anything changed.
static bool fold_into(Verifying *v, Kept *kept, uint32_t place,
                      const Kind *now) {
    // Nothing is asked of a proof that has run out of room.
    if (kept->starved) {
        return false;
    }
    uint32_t live = kept->slots + kept->depth[place];
    kest_diags_slots(v->diags, live / AT_ONCE);
    if (kept->at[place] == NULL) {
        return first_there(kept, place, now);
    }
    Page **pages = kept->at[place];
    bool gathered = false;
    bool changed = false;
    for (uint32_t from = 0; from < live; from += PAGE_KINDS) {
        uint32_t many = page_holds(from, live);
        Page *page = pages[from / PAGE_KINDS];
        // Most of a frame is what it was the last time this place was met.
        if (memcmp(page->kinds, now + from, sizeof(Kind) * many) == 0) {
            continue;
        }
        if (!gathered) {
            frame_at(v, kept, place, kept->whole);
            gathered = true;
        }
        kest_diags_slots(v->diags, many);
        bool page_changed = false;
        for (uint32_t s = from; s < from + many; s++) {
            uint32_t region = s < kept->slots ? 0 : kept->slots;
            if (kept->whole[s] == now[s]) {
                continue;
            }
            Kind both = met(v, kept->whole, region, s, now, region, s);
            if (both != kept->whole[s]) {
                kept->whole[s] = both;
                page_changed = true;
            }
        }
        if (!page_changed) {
            continue;
        }
        changed = true;
        if (page->shared) {
            page = page_of(kept, from, kept->whole, many);
            if (page == NULL) {
                return false;
            }
            pages[from / PAGE_KINDS] = page;
        } else {
            memcpy(page->kinds, kept->whole + from, sizeof(Kind) * many);
        }
    }
    return changed;
}

// Which slot of the frame a straight run of instructions just before `at`
// left on top of the stack, if it was loaded there by the instruction before
// and nothing can arrive between the two; UINT32_MAX otherwise.
static uint32_t loaded_from(const KestChunk *chunk, const uint8_t *lands,
                            uint32_t before, uint32_t at) {
    if (before == UINT32_MAX || lands[at] ||
        before + kest_op_wide(chunk->code[before]) != at) {
        return UINT32_MAX;
    }
    uint8_t op = chunk->code[before];
    if (op == KEST_OP_LOAD) {
        return kest_chunk_u16(chunk, before + 1);
    }
    if (op == KEST_OP_LOAD2) {
        return kest_chunk_u16(chunk, before + 3);
    }
    return UINT32_MAX;
}

// Whether the branch at `at` weighs a slot of the frame against a whole
// number written in the code: which slot, which number, and whether the jump
// is taken when the two are equal. Read off the instruction itself where one
// instruction does all of it, and off the straight run before it where
// fusing was not done -- `load`, `const`, `eq.i` and `jump.false`, or the
// load that `jump.false.eq.c` weighs -- where nothing can arrive in between.
static bool weighs_a_slot(const KestChunk *chunk, const uint8_t *lands,
                          const uint32_t *before, uint32_t at, uint32_t *slot,
                          int64_t *value, bool *jumps_on_equal) {
    uint8_t op = chunk->code[at];
    if (op == KEST_OP_JUMP_FALSE_EQ_K || op == KEST_OP_JUMP_FALSE_NE_K) {
        uint32_t which = kest_chunk_u16(chunk, at + 3);
        if (chunk->constant_classes[which] != KEST_CONST_INT) {
            return false;
        }
        *slot = kest_chunk_u16(chunk, at + 1);
        *value = chunk->constants[which].integer;
        *jumps_on_equal = op == KEST_OP_JUMP_FALSE_NE_K;
        return true;
    }
    if (op == KEST_OP_JUMP_FALSE_EQ_C || op == KEST_OP_JUMP_FALSE_NE_C) {
        uint32_t which = kest_chunk_u16(chunk, at + 1);
        uint32_t from = loaded_from(chunk, lands, before[0], at);
        if (from == UINT32_MAX ||
            chunk->constant_classes[which] != KEST_CONST_INT) {
            return false;
        }
        *slot = from;
        *value = chunk->constants[which].integer;
        *jumps_on_equal = op == KEST_OP_JUMP_FALSE_NE_C;
        return true;
    }
    if (op != KEST_OP_JUMP_FALSE && op != KEST_OP_JUMP_TRUE) {
        return false;
    }
    // `a`, `b`, the comparison, the jump: one of `a` and `b` a slot and the
    // other a constant, in either order.
    uint32_t weigh = before[0];
    uint32_t second = before[1];
    uint32_t first = before[2];
    if (weigh == UINT32_MAX || second == UINT32_MAX || first == UINT32_MAX ||
        lands[at] || lands[weigh] || lands[second] ||
        weigh + kest_op_wide(chunk->code[weigh]) != at ||
        second + kest_op_wide(chunk->code[second]) != weigh ||
        first + kest_op_wide(chunk->code[first]) != second) {
        return false;
    }
    uint8_t compare = chunk->code[weigh];
    if (compare != KEST_OP_EQ_I && compare != KEST_OP_NE_I) {
        return false;
    }
    uint32_t loaded = UINT32_MAX;
    uint32_t constant = UINT32_MAX;
    uint8_t one = chunk->code[first];
    uint8_t two = chunk->code[second];
    if (one == KEST_OP_LOAD && two == KEST_OP_CONST) {
        loaded = kest_chunk_u16(chunk, first + 1);
        constant = kest_chunk_u16(chunk, second + 1);
    } else if (one == KEST_OP_CONST && two == KEST_OP_LOAD) {
        constant = kest_chunk_u16(chunk, first + 1);
        loaded = kest_chunk_u16(chunk, second + 1);
    } else if (two == KEST_OP_LOADK) {
        loaded = kest_chunk_u16(chunk, second + 1);
        constant = kest_chunk_u16(chunk, second + 3);
    }
    if (loaded == UINT32_MAX ||
        chunk->constant_classes[constant] != KEST_CONST_INT) {
        return false;
    }
    *slot = loaded;
    *value = chunk->constants[constant].integer;
    // `jump.false` after `eq.i` is taken when they differ; every other pair
    // turns it round once.
    bool equal_is_true = compare == KEST_OP_EQ_I;
    *jumps_on_equal = (op == KEST_OP_JUMP_TRUE) == equal_is_true;
    return true;
}

// Whether a way arriving at `place` has as many blocks of working memory open
// as every way before it did.
static const char *same_blocks(uint8_t *opened, uint32_t place, uint32_t region,
                               Kinds *w) {
    if (opened[place] == 0xFF) {
        opened[place] = (uint8_t)region;
        return NULL;
    }
    if (opened[place] == region) {
        return NULL;
    }
    snprintf(w->said, w->room,
             "`%s` at %u arrives at %u with %u block(s) of working memory "
             "open where another way arrives with %u",
             w->name, w->at, place, region, opened[place]);
    return "K0411";
}

// What every slot holds at every instruction a body can reach, walked from
// the first with what the declaration says the arguments are and nothing in
// the rest, and folded where two ways meet. Every instruction's reading is
// held to what it reads; `depth` is where the stack stands at each, which the
// walk before this one proved.
// The places still to walk, nearest the start first. A walk that takes the
// newest place first reaches the head of a loop before everything that flows
// into it has, and walks the loop again for each; nearest first walks what
// comes before a place before the place, so a body is walked about once.
// Tetromino's 1,189 instructions took 2,106 steps the other way and 1,607
// this way. The order is what it costs and not what it proves: the walk ends
// where everything has stopped changing, whichever way it got there.
static void place_push(uint32_t *work, uint32_t *waiting, uint32_t place) {
    uint32_t at = (*waiting)++;
    while (at > 0 && work[(at - 1) / 2] > place) {
        work[at] = work[(at - 1) / 2];
        at = (at - 1) / 2;
    }
    work[at] = place;
}

static uint32_t place_pop(uint32_t *work, uint32_t *waiting) {
    uint32_t first = work[0];
    uint32_t last = work[--(*waiting)];
    uint32_t at = 0;
    for (;;) {
        uint32_t child = 2 * at + 1;
        if (child >= *waiting) {
            break;
        }
        if (child + 1 < *waiting && work[child + 1] < work[child]) {
            child++;
        }
        if (work[child] >= last) {
            break;
        }
        work[at] = work[child];
        at = child;
    }
    work[at] = last;
    return first;
}

// What a host asked about one slot and the one after it at one place, joined
// over every time the walk stood there, so what it ends with is what the slot
// holds on every way into the place.
typedef struct {
    uint32_t at;
    uint32_t slot;
    Kind kinds[2];
    bool seen;
} Asked;

static void tell_asked(Verifying *v, Asked *asked, const Kind *now,
                       uint32_t live) {
    for (uint32_t i = 0; i < 2; i++) {
        uint32_t s = asked->slot + i;
        Kind is = HOLDS_JUNK;
        if (s < live) {
            is = HOLDS_OF(now[s]) == HOLDS_PAYLOAD ? resolved(v, now, 0, s)
                                                   : now[s];
        }
        asked->kinds[i] = asked->seen ? joined(v, asked->kinds[i], is) : is;
    }
    asked->seen = true;
}

// Whether what a chunk says it makes at `at` can be: an enum by a `rotate` of
// exactly as many slots as it has, or that or what holds one by as many
// constants. A claim the walk holds the value to, never one it takes on trust.
static const char *made_claim(Verifying *v, const KestChunk *chunk, uint32_t at,
                              uint16_t layout, char *said, size_t room) {
    const KestModule *module = v->module;
    const KestType *type =
        layout < module->layout_count ? module->layout_types[layout] : NULL;
    uint8_t op = chunk->code[at];
    uint32_t wide = op == KEST_OP_ROTATE ? kest_chunk_u16(chunk, at + 1)
                    : op == KEST_OP_CONST_RUN || op == KEST_OP_CONST_AT
                        ? kest_chunk_u16(chunk, at + 3)
                        : 0;
    if (type == NULL || type->slots < 2 || wide != type->slots ||
        (op == KEST_OP_ROTATE && type->tag != KEST_T_ENUM)) {
        snprintf(said, room,
                 "a value of an enum is said to be made at %u, where no "
                 "`rotate` or run of constants as wide as one is",
                 at);
        return "K0411";
    }
    return NULL;
}

// Whether any body of a module opens a block of working memory, and whether the
// host is asked for anything that may hand over an array or a store it kept,
// or put one into what it is handed.
static void asks_origins(Verifying *v) {
    const KestModule *module = v->module;
    for (uint32_t f = 0; f < module->count && !v->origins.asked; f++) {
        const KestChunk *chunk = module->functions[f];
        uint32_t at = 0;
        while (at < chunk->code_count && !v->origins.asked) {
            v->origins.asked = chunk->code[at] == KEST_OP_SCRATCH;
            at += kest_op_wide(chunk->code[at]);
        }
    }
    for (uint32_t e = 0; v->origins.asked && e < module->extern_count; e++) {
        const KestExtern *door = &module->externs[e];
        KestInside held = {0};
        if (door->gives_value) {
            held = kest_inside(&v->insides, module->layout_types[door->gives]);
        }
        bool keeps = (held.first | held.further) != 0;
        for (uint32_t p = 0; p < door->takes_count && !keeps; p++) {
            keeps =
                kest_inside(&v->insides, module->layout_types[door->takes[p]])
                    .further != 0;
        }
        v->origins.host_keeps = v->origins.host_keeps || keeps;
    }
}

// The origins of one body, before anything of it is walked: only that of
// anything.
static void origins_begin(Origins *o, KestArena *scratch, uint32_t count,
                          uint32_t wide) {
    o->again = false;
    o->starved = false;
    if (!o->asked) {
        return;
    }
    o->scratch = scratch;
    o->all = o->few;
    o->count = 2;
    o->room = sizeof o->few / sizeof *o->few;
    o->address_count = 0;
    o->address_room = 0;
    o->by_at = NULL;
    memset(o->kept, 0, sizeof o->kept);
    o->places = count;
    o->handed = NULL;
    o->wide = wide;
    o->all[ANY_PLACE] = (Place){.whose = KEST_ANY_SLOT,
                                .texts = KEST_ANY_SLOT,
                                .newest = {NOBODYS, NOBODYS},
                                .read = true};
    o->all[NO_PLACE] = (Place){.joined = NO_PLACE, .oldest = NOBODYS};
    o->words = o->few_words;
    o->words[ANY_WORD] = (Word){KEST_ANY_SLOT, ANY_PLACE, 0};
    o->words[NO_WORD] = (Word){0, NO_PLACE, NOBODYS};
    o->words[ANY_TEXT] = (Word){KEST_ANY_SLOT, NO_PLACE, NOBODYS};
    o->word_count = 3;
    o->word_room = sizeof o->few_words / sizeof *o->few_words;
    o->by_word = NULL;
    o->by_word_room = 0;
}

static const char *holds_on_every_path(Verifying *v, const KestChunk *chunk,
                                       const uint32_t *depth, Kind *laid,
                                       uint32_t laid_room, KestArena *scratch,
                                       char *said, size_t room, Asked *asked) {
    const KestModule *module = v->module;
    uint32_t wide = (uint32_t)chunk->slot_count + chunk->stack_needed + 1;
    uint32_t count = chunk->code_count;
    KestMark mark = kest_arena_mark(scratch);
    Kept kept = {KEST_ARENA_ARRAY(scratch, Page **, count + 1),
                 depth,
                 chunk->slot_count,
                 wide,
                 UINT32_MAX,
                 KEST_ARENA_ARRAY(scratch, Kind, wide),
                 scratch,
                 false};
    uint8_t *lands = kest_arena_alloc(scratch, count + 1, 1);
    // One more than the layout of the enum made at each place, or nought.
    uint32_t *made = KEST_ARENA_ARRAY(scratch, uint32_t, count + 1);
    uint8_t *queued = kest_arena_alloc(scratch, count + 1, 1);
    uint32_t *work = KEST_ARENA_ARRAY(scratch, uint32_t, count + 1);
    // And room above them for one value of the widest layout: a write out of
    // the frame is asked about as if what it writes had been loaded first.
    Kind *now = KEST_ARENA_ARRAY(scratch, Kind, wide + laid_room);
    Kind *spare = KEST_ARENA_ARRAY(scratch, Kind, wide + laid_room);
    Kind *carried = KEST_ARENA_ARRAY(scratch, Kind, wide + laid_room);
    Kind *row = KEST_ARENA_ARRAY(scratch, Kind, wide + laid_room);
    // How many blocks of working memory are open at each place two ways meet,
    // which is one number or one way leaves a block the other never opened.
    uint8_t *opened = kest_arena_alloc(scratch, count + 1, 1);
    // What the frame holds where the body begins.
    Kind *first = KEST_ARENA_ARRAY(scratch, Kind, wide);
    if (kept.at == NULL || kept.whole == NULL || lands == NULL ||
        queued == NULL || work == NULL || now == NULL || spare == NULL ||
        carried == NULL || row == NULL || opened == NULL || made == NULL ||
        first == NULL) {
        kest_arena_rewind(scratch, mark);
        snprintf(said, room, WANTED_ROOM);
        return "K0411";
    }
    origins_begin(&v->origins, scratch, count, wide);
    lands[0] = 1;
    memset(made, 0, sizeof(uint32_t) * (count + 1));
    uint32_t claimed = 0;
    for (uint32_t at = 0; at < count; at += kest_op_wide(chunk->code[at])) {
        uint8_t op = chunk->code[at];
        uint32_t size = kest_op_wide(op);
        if (claimed < chunk->made_count && chunk->made[claimed].at == at) {
            const char *false_claim = made_claim(
                v, chunk, at, chunk->made[claimed].layout, said, room);
            if (false_claim != NULL) {
                kest_arena_rewind(scratch, mark);
                return false_claim;
            }
            made[at] = (uint32_t)chunk->made[claimed].layout + 1u;
            claimed++;
        }
        for (uint32_t k = 0; k < (size - 1) / 2; k++) {
            uint32_t value = kest_chunk_u16(chunk, at + 1 + 2 * k);
            KestOperand is = operand_of(op, k);
            if (is == KEST_OPERAND_FORWARD) {
                lands[at + size + value] = 1;
            } else if (is == KEST_OPERAND_BACKWARD) {
                lands[at + size - value] = 1;
            }
        }
    }
    // One left over names no instruction, or is out of the code's order.
    if (claimed < chunk->made_count) {
        snprintf(said, room,
                 "a value of an enum is said to be made at %u, where no "
                 "instruction starts",
                 chunk->made[claimed].at);
        kest_arena_rewind(scratch, mark);
        return "K0411";
    }
    // The arguments are what the declaration says; every other slot is what
    // the last frame to stand here left.
    for (uint32_t s = 0; s < wide; s++) {
        now[s] = HOLDS_JUNK;
    }
    uint32_t slot = 0;
    for (uint32_t p = 0; p < chunk->takes_count; p++) {
        slot += laid_out(v, chunk->takes[p], now + slot);
    }
    for (uint32_t s = 0; s < slot; s++) {
        uint32_t came = HANDED + (s < KEST_MOST_SLOTS ? s : KEST_MOST_SLOTS);
        now[s] = deeper_of(now[s], came);
        Holds is = HOLDS_OF(now[s]);
        if (v->origins.asked &&
            (is == HOLDS_ARRAY || is == HOLDS_STORE || is == HOLDS_PAYLOAD)) {
            now[s] =
                with_word(&v->origins, now[s],
                          (Word){whose(came), new_place(&v->origins), came});
        }
    }
    memcpy(first, now, sizeof(Kind) * wide);
    fold_into(v, &kept, 0, now);
    memset(opened, 0xFF, count + 1);
    opened[0] = 0;
    uint32_t waiting = 0;
    place_push(work, &waiting, 0);
    queued[0] = 1;
    const char *wrong = NULL;
    Kinds w = {.module = module,
               .v = v,
               .chunk = chunk,
               .now = now,
               .written = now,
               .laid = laid,
               .laid_room = laid_room,
               .spare = spare,
               .carried = carried,
               .row = row,
               .said = said,
               .room = room};
    while (wrong == NULL && !kept.starved && !v->origins.starved) {
        // Something older went into what had been read out of before: what was
        // read may be that, and is asked again from the beginning.
        if (waiting == 0 && v->origins.again) {
            v->origins.again = false;
            memset(kept.at, 0, sizeof(Page **) * (count + 1));
            kept.last = UINT32_MAX;
            fold_into(v, &kept, 0, first);
            place_push(work, &waiting, 0);
        }
        // With no room for the frame it begins with there is nothing to walk
        // from.
        if (waiting == 0 || kept.starved) {
            break;
        }
        uint32_t at = place_pop(work, &waiting);
        queued[at] = 0;
        frame_at(v, &kept, at, now);
        ask_the_rule(v, now, chunk->slot_count,
                     (uint32_t)chunk->slot_count + depth[at]);
        w.region = opened[at];
        // Out of work is a build that stops, which it has already been told:
        // what is left of this body is not walked.
        if (!kest_diags_work(v->diags, 1)) {
            break;
        }
        // The instructions this run walked just before this one, newest
        // first, for reading a weighing that was not fused into one.
        uint32_t before[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
        while (wrong == NULL) {
            uint8_t op = chunk->code[at];
            uint32_t size = kest_op_wide(op);
            w.at = at;
            w.depth = depth[at];
            w.made = made[at];
            w.name = kest_op_name(op);
            if (!kest_diags_work(v->diags, 1)) {
                break;
            }
            if (asked != NULL && at == asked->at) {
                tell_asked(v, asked, now, chunk->slot_count);
            }
            wrong = kinds_step(&w);
            if (wrong != NULL) {
                break;
            }
            // What this walk left and what the walk of the depth says it
            // leaves are one number, or one of the two tables is wrong.
            uint32_t takes = 0;
            uint32_t gives = 0;
            if (op != KEST_OP_RETURN && op != KEST_OP_STOP &&
                kest_op_stack(module, chunk, at, &takes, &gives) == NULL &&
                w.depth != depth[at] - takes + gives) {
                snprintf(said, room,
                         "`%s` at %u leaves %u slot(s) by what it reads and "
                         "%u by what it moves",
                         w.name, at, w.depth, depth[at] - takes + gives);
                wrong = "K0411";
                break;
            }
            if (op == KEST_OP_RETURN || op == KEST_OP_STOP ||
                op == KEST_OP_BROKEN) {
                break;
            }
            if (made[at] != 0 &&
                (wrong = made_case(&w, made[at] - 1u)) != NULL) {
                break;
            }
            ask_the_rule(v, now, chunk->slot_count,
                         (uint32_t)chunk->slot_count + w.depth);
            // A tag weighed against a case is that case on the way it was
            // and every other on the way it was not.
            uint32_t tag_slot = UINT32_MAX;
            Kind on_equal = HOLDS_JUNK;
            Kind on_other = HOLDS_JUNK;
            bool equal_never = false;
            bool other_never = false;
            uint32_t weighed = 0;
            int64_t against = 0;
            bool leaves_on_equal = false;
            if (weighs_a_slot(chunk, lands, before, at, &weighed, &against,
                              &leaves_on_equal) &&
                weighed < chunk->slot_count) {
                // One that is read through another tag stays read through that:
                // it says what it says by the value it is part of.
                Kind tag = now[weighed];
                if (HOLDS_OF(tag) == HOLDS_TAG && against >= 0 &&
                    against <= UINT32_MAX - 1) {
                    uint32_t c = (uint32_t)against;
                    uint32_t cases = BELOW_DEPTH(tag);
                    uint32_t exact = EXACT_OF(tag);
                    tag_slot = weighed;
                    if (exact != 0) {
                        on_equal = tag;
                        on_other = tag;
                        equal_never = c + 1u != exact;
                        other_never = c + 1u == exact;
                    } else {
                        uint32_t equal = cases & case_bit(c);
                        // Not the last bit's case may still be one after it.
                        uint32_t other =
                            c < LAST_CASE ? cases & ~case_bit(c) : cases;
                        on_equal = tag_as(tag, equal, exact_case(c));
                        on_other = tag_as(tag, other, 0);
                        equal_never = equal == 0;
                        other_never = other == 0;
                    }
                }
            }
            // A way the tag can be no case on is a way nothing takes, which
            // is walked no further than code nothing jumps to: an arm for a
            // case a value made where it is written was not made as.
            bool jump_never = false;
            bool next_never = false;
            if (tag_slot != UINT32_MAX) {
                now[tag_slot] = leaves_on_equal ? on_equal : on_other;
                jump_never = leaves_on_equal ? equal_never : other_never;
                next_never = leaves_on_equal ? other_never : equal_never;
            }
            for (uint32_t k = 0; k < (size - 1) / 2; k++) {
                uint32_t value = kest_chunk_u16(chunk, at + 1 + 2 * k);
                KestOperand is = operand_of(op, k);
                uint32_t place = is == KEST_OPERAND_FORWARD ? at + size + value
                                 : is == KEST_OPERAND_BACKWARD
                                     ? at + size - value
                                     : UINT32_MAX;
                if (place != UINT32_MAX && jump_never) {
                    continue;
                }
                if (place != UINT32_MAX &&
                    (wrong = same_blocks(opened, place, w.region, &w)) !=
                        NULL) {
                    break;
                }
                if (place != UINT32_MAX && fold_into(v, &kept, place, now) &&
                    !queued[place]) {
                    queued[place] = 1;
                    place_push(work, &waiting, place);
                }
            }
            if (wrong != NULL || op == KEST_OP_JUMP || op == KEST_OP_LOOP) {
                break;
            }
            if (next_never) {
                break;
            }
            if (tag_slot != UINT32_MAX) {
                now[tag_slot] = leaves_on_equal ? on_other : on_equal;
            }
            uint32_t next = at + size;
            if (lands[next]) {
                if ((wrong = same_blocks(opened, next, w.region, &w)) != NULL) {
                    break;
                }
                if (fold_into(v, &kept, next, now) && !queued[next]) {
                    queued[next] = 1;
                    place_push(work, &waiting, next);
                }
                break;
            }
            before[2] = before[1];
            before[1] = before[0];
            before[0] = at;
            at = next;
        }
    }
    if (wrong == NULL) {
        wrong = joined_said(&w);
    }
    if (wrong == NULL && (kept.starved || v->origins.starved)) {
        snprintf(said, room, WANTED_ROOM);
        wrong = "K0411";
    }
    kest_arena_rewind(scratch, mark);
    return wrong;
}

bool kest_module_prove(const KestModule *module, KestArena *arena,
                       KestDiags *diags) {
    if (module->count == 0) {
        return true;
    }
    // Said rather than only answered: the build reads what was reported, and a
    // proof that never started reported nothing, so a module nobody proved
    // was handed on as one that had been.
    uint8_t *state = kest_arena_alloc(arena, module->count, 1);
    Reading *inside = KEST_ARENA_ARRAY(arena, Reading, module->count);
    if (state == NULL || inside == NULL) {
        kest_diags_starve(diags);
        return false;
    }

    // What the walks below keep about one body -- where each instruction
    // starts, the depth of the stack at each, and the places still to walk
    // from -- sized for the largest body and in an arena of the verifier's
    // own, given back at the end. Taken under the build's, so it is inside
    // what the host gave the build, and what it held at its widest is part of
    // what the build cost: `examples/embed.c` builds a program inside what it
    // cost a moment before, and was refused 4,100 bytes short when proving
    // took from the build's own.
    uint32_t largest = 1;
    for (uint32_t i = 0; i < module->count; i++) {
        if (module->functions[i]->code_count > largest) {
            largest = module->functions[i]->code_count;
        }
    }
    KestArena *scratch = kest_arena_new_under(arena);
    uint8_t *starts = NULL;
    uint32_t *depth = NULL;
    uint32_t *work = NULL;
    // What the types hold is asked by every body, and stays past each.
    KestArena *types = kest_arena_new_under(arena);
    if (scratch != NULL && types != NULL) {
        starts = kest_arena_alloc(scratch, ((size_t)largest + 8) / 8, 1);
        depth = KEST_ARENA_ARRAY(scratch, uint32_t, largest);
        work = KEST_ARENA_ARRAY(scratch, uint32_t, largest);
        if (depth == NULL || work == NULL) {
            starts = NULL;
        }
    }
    uint32_t widest = 1;
    for (uint32_t i = 0; i < module->layout_count; i++) {
        if (module->layouts[i].slots > widest) {
            widest = module->layouts[i].slots;
        }
    }
    Kind *laid =
        scratch == NULL ? NULL : KEST_ARENA_ARRAY(scratch, Kind, widest);
    Verifying verifying = {.module = module, .diags = diags};
    verifying.insides.arena = types;
    verifying.insides.work = scratch;
    if (scratch != NULL) {
        asks_origins(&verifying);
    }
    if (scratch != NULL) {
        verifying.enums =
            KEST_ARENA_ARRAY(scratch, const KestType *, KEST_MOST_ENUMS);
        verifying.enum_room = verifying.enums == NULL ? 0 : KEST_MOST_ENUMS;
    }

    bool held = true;

    // Every chunk has to be walkable, which means that stepping by what each
    // instruction says it takes lands exactly on the end. A width that is
    // wrong for one instruction puts everything after it out of step, and a
    // walk that reads the middle of an instruction as an instruction is how
    // half the calls in a program went unseen once.
    uint32_t known = (uint32_t)KEST_OP_STOP + 1;
    for (uint32_t i = 0; i < module->count; i++) {
        const KestChunk *chunk = module->functions[i];
        // The walks below that go over a body once, counted once a body.
        kest_diags_work(diags, chunk->code_count);
        uint32_t at = 0;
        uint8_t last = KEST_OP_RETURN;
        const char *wrong = NULL;
        // A `return` may give back less than the function says, because the
        // one written past the end of a body gives nothing and is there for a
        // body that falls off it. More is what a host would read out of its
        // frame past the end, so it is the direction that is held.
        int32_t gives = -1;
        while (at < chunk->code_count) {
            last = chunk->code[at];
            if (last >= known) {
                wrong = "lands on something that is not an instruction";
                break;
            }
            if (last == KEST_OP_RETURN && gives < 0) {
                uint16_t count = kest_chunk_u16(chunk, at + 1);
                if (count > chunk->result_slots) {
                    gives = count;
                }
            }
            at += kest_op_wide(last);
        }
        if (wrong == NULL && at != chunk->code_count) {
            wrong = "steps past the end";
        }
        // Every chunk ends in a return, so a walk that ends anywhere else
        // stepped through the middle of something. Landing on the end by luck
        // is possible; landing on the end having last seen a return is not.
        if (wrong == NULL && last != KEST_OP_RETURN) {
            wrong = "ends on something that is not a return";
        }
        if (wrong != NULL) {
            KestSpan nowhere = {0, 0};
            kest_diags_in(diags, chunk->source);
            kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0406", nowhere,
                           "`%s` cannot be walked: %u bytes of code and a walk "
                           "that %s",
                           chunk->name, chunk->code_count, wrong);
            kest_diags_fault(diags,
                             "an instruction is a different width from what "
                             "it says");
            held = false;
        }
        // Every number an instruction carries names something that is there,
        // and every jump lands on an instruction.
        if (wrong == NULL) {
            char said[200];
            const char *code = NULL;
            if (starts == NULL) {
                snprintf(said, sizeof said, WANTED_ROOM);
                code = "K0408";
            }
            if (code == NULL) {
                code = names_only_what_is_there(module, chunk, starts, said,
                                                sizeof said);
            }
            if (code == NULL) {
                code = stack_on_every_path(module, chunk, depth, work, said,
                                           sizeof said);
            }
            if (code == NULL) {
                code = paid_on_every_path(module, chunk, depth, work, said,
                                          sizeof said);
            }
            if (code == NULL) {
                // A number stands for an enum while one body is proved, so the
                // room for them is each body's and not the program's.
                verifying.enum_count = 0;
                verifying.enums_full = false;
                code = laid == NULL
                           ? "K0411"
                           : holds_on_every_path(&verifying, chunk, depth, laid,
                                                 widest, scratch, said,
                                                 sizeof said, NULL);
                if (code != NULL && laid == NULL) {
                    snprintf(said, sizeof said, WANTED_ROOM);
                }
            }
            // A walk that ran out of room found nothing wrong: it is said
            // the way a build that runs out of room anywhere else is said,
            // rather than as the compiler's fault in what it wrote. The
            // chunk is not held all the same, since nothing proved it.
            if (code != NULL && strcmp(said, WANTED_ROOM) == 0) {
                kest_diags_starve(diags);
                held = false;
                code = NULL;
            }
            // One of more enums than there are numbers for is read as anything,
            // which a use of it may refuse: that is the body being too much.
            if (code != NULL && verifying.enums_full) {
                kest_diags_in(diags, chunk->source);
                kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0502",
                               chunk->declared,
                               "a function takes apart values of at most %u "
                               "enum types, and `%s` takes apart more",
                               KEST_MOST_ENUMS, chunk->wrote);
                kest_diags_suggest(diags, "make it more than one function");
                held = false;
            } else if (code != NULL) {
                KestSpan nowhere = {0, 0};
                kest_diags_in(diags, chunk->source);
                kest_diags_add(diags, KEST_SEVERITY_ERROR, code, nowhere,
                               "`%s`: %s", chunk->name, said);
                kest_diags_fault(diags,
                                 "what the compiler wrote into an instruction "
                                 "and what the program holds disagree");
                held = false;
            }
        }
        // How wide a frame has to be is answered from the declaration before
        // anything runs, so a `return` wider than that would be read back into
        // a host's frame past the end of it.
        if (wrong == NULL && gives >= 0) {
            KestSpan nowhere = {0, 0};
            kest_diags_in(diags, chunk->source);
            kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0407", nowhere,
                           "`%s` has a `return` giving %d slots back where its "
                           "declaration gives %u",
                           chunk->name, gives, chunk->result_slots);
            kest_diags_fault(diags,
                             "what a call reads back is the declaration's "
                             "width");
            held = false;
        }
    }

    // The promises are walked over code the walks above proved can be
    // walked. A module refused above is refused, and nothing more is asked
    // of it: what the promises would say about it is about code nobody will
    // run. An instruction this machine has not got was once read past the
    // end of the table of widths here; the table answers one for it now.
    if (held && verifying.insides.starved) {
        kest_diags_starve(diags);
        held = false;
    }
    kest_arena_free(types);
    if (!held) {
        kest_arena_free(scratch);
        return false;
    }

    // One promise after another, and a function once for each: what a body
    // before it reached and found kept is kept for whoever reaches it next.
    for (int about = 0; about < 3; about++) {
        memset(state, 0, module->count);
        for (uint32_t i = 0; i < module->count; i++) {
            if (!(about == 2   ? module->functions[i]->deterministic
                  : about == 1 ? module->functions[i]->no_host
                               : module->functions[i]->no_alloc)) {
                continue;
            }
            uint32_t where = 0;
            int32_t at = breaks_in(module, i, state, inside, &where, about);
            if (at < 0) {
                continue;
            }
            // Reaching here means the walk over the tree missed something, so
            // it is reported against the instruction rather than against a
            // promise: the promise was checked and this is the code that was
            // emitted for it.
            const KestChunk *guilty = module->functions[at];
            KestSpan span = {kest_chunk_origin(guilty, where), 1};
            const char *written = module->functions[i]->wrote;

            kest_diags_in(diags, guilty->source);
            kest_diags_add(
                diags, KEST_SEVERITY_ERROR, "K0405", span,
                about == 2   ? "this reaches outside the simulation "
                               "profile, and `%s` promises `deterministic`"
                : about == 1 ? "this calls the host, and `%s` promises "
                               "`no.host`"
                             : "this reaches the heap, and `%s` promises "
                               "`no.alloc`",
                written);
            kest_diags_fault(diags, "the promise was allowed and the code says "
                                    "otherwise");
            held = false;
        }
    }
    kest_arena_free(scratch);
    return held;
}

KestProved kest_module_proved(const KestModule *module, uint32_t which,
                              uint32_t at, uint32_t slot, KestArena *under) {
    if (module == NULL || which >= module->count) {
        return KEST_PROVED_UNKNOWN;
    }
    const KestChunk *chunk = module->functions[which];
    if (at >= chunk->code_count || slot >= chunk->slot_count) {
        return KEST_PROVED_UNKNOWN;
    }
    // The walks the proof made, made again over this one body: what it says
    // is only as good as the body being the one that was proved, so a body
    // that is not walkable -- a breakpoint written into it is one byte where
    // a wider instruction was -- is answered with nothing rather than read.
    uint32_t walked = 0;
    uint8_t last = KEST_OP_RETURN;
    while (walked < chunk->code_count) {
        last = chunk->code[walked];
        if (last >= (uint32_t)KEST_OP_STOP) {
            return KEST_PROVED_UNKNOWN;
        }
        walked += kest_op_wide(last);
    }
    if (walked != chunk->code_count || last != KEST_OP_RETURN) {
        return KEST_PROVED_UNKNOWN;
    }
    KestArena *scratch = kest_arena_new_under(under);
    KestArena *types = kest_arena_new_under(under);
    if (scratch == NULL || types == NULL) {
        kest_arena_free(scratch);
        kest_arena_free(types);
        return KEST_PROVED_UNKNOWN;
    }
    uint32_t widest = 1;
    for (uint32_t i = 0; i < module->layout_count; i++) {
        if (module->layouts[i].slots > widest) {
            widest = module->layouts[i].slots;
        }
    }
    uint32_t count = chunk->code_count;
    uint8_t *starts = kest_arena_alloc(scratch, ((size_t)count + 8) / 8, 1);
    uint32_t *depth = KEST_ARENA_ARRAY(scratch, uint32_t, count);
    uint32_t *work = KEST_ARENA_ARRAY(scratch, uint32_t, count);
    Kind *laid = KEST_ARENA_ARRAY(scratch, Kind, widest);
    const KestType **enums =
        KEST_ARENA_ARRAY(scratch, const KestType *, KEST_MOST_ENUMS);
    KestDiags diags;
    kest_diags_init(&diags, scratch);
    Verifying verifying = {.module = module,
                           .enums = enums,
                           .enum_room = enums == NULL ? 0 : KEST_MOST_ENUMS,
                           .diags = &diags};
    verifying.insides.arena = types;
    verifying.insides.work = scratch;
    if (scratch != NULL) {
        asks_origins(&verifying);
    }
    Asked asked = {at, slot, {HOLDS_JUNK, HOLDS_JUNK}, false};
    char said[200];
    KestProved proved = KEST_PROVED_UNKNOWN;
    if (starts != NULL && depth != NULL && work != NULL && laid != NULL &&
        names_only_what_is_there(module, chunk, starts, said, sizeof said) ==
            NULL &&
        stack_on_every_path(module, chunk, depth, work, said, sizeof said) ==
            NULL &&
        holds_on_every_path(&verifying, chunk, depth, laid, widest, scratch,
                            said, sizeof said, &asked) == NULL &&
        asked.seen) {
        Holds one = HOLDS_OF(asked.kinds[0]);
        Holds two = HOLDS_OF(asked.kinds[1]);
        // Text is where it is and how long, made or moved together: both
        // marked as one piece's, or both nought, which is no text at all.
        bool piece = one == HOLDS_TEXT && two == HOLDS_LENGTH &&
                     (LAID_OF(asked.kinds[0]) & PAIRED) != 0 &&
                     (LAID_OF(asked.kinds[1]) & PAIRED) != 0;
        bool nothing = one == HOLDS_ZERO && two == HOLDS_ZERO;
        proved = one == HOLDS_JUNK  ? KEST_PROVED_UNWRITTEN
                 : piece || nothing ? KEST_PROVED_TEXT
                                    : KEST_PROVED_WRITTEN;
    }
    kest_arena_free(types);
    kest_arena_free(scratch);
    return proved;
}
