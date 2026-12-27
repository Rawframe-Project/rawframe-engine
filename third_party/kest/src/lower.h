#ifndef KEST_LOWER_H
#define KEST_LOWER_H

#include "ir.h"

// The stack machine as a reader of bodies. It is handed one at a time and
// decides nothing about what a program means: what it decides is which
// instruction, how wide a jump is, and which pairs of instructions are worth
// writing as one.
typedef struct KestLower KestLower;

// Made in the arena the bodies are in, which is where its own working memory
// goes. Answers NULL when there is none.
KEST_MUST_READ KestLower *kest_lower_new(KestProgram *program,
                                         KestModule *module, KestArena *arena);
KEST_MUST_READ bool kest_lower_body(void *lower, const KestIrBody *body);

// The instruction that answers a call of the function at `index` where the
// machine has one -- the sine, the cosine, the root and the whole numbers
// beside one, all of which `std.math` hands to `std.fdlibm` -- and an `op` of
// nought where it does not. As a call it is two calls and a hundred
// instructions of the library's; the machine answers the same bits in one. Off
// with the other fusions, and for a build that is going to be profiled, which
// counts calls as they were written. The C backend asks it too, so a call the
// machine gives no frame is given none in C.
typedef struct {
    uint8_t op;
    // A `KestExact`, for the instruction that says which.
    uint8_t which;
    // Whether the answer is then cut to an `f32`.
    bool narrows;
} KestAnswered;

KestAnswered kest_lower_answers(const KestModule *module, uint32_t index);

#endif
