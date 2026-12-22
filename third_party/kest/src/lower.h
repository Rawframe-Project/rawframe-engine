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
KestLower *kest_lower_new(KestProgram *program, KestModule *module,
                          KestArena *arena);
bool kest_lower_body(void *lower, const KestIrBody *body);

// The instruction that answers a call of the function at `index` where the
// machine has one -- the sine and the cosine, which `std.math` hands to
// `std.fdlibm` -- and nought where it does not. A call of either was a call,
// a call inside it and a hundred instructions of the library's walked a step
// at a time; the machine answers the same bits in one. Off with the other
// fusions, and for a build that is going to be profiled, which counts calls
// as they were written. The C backend asks it too, so a call the machine
// gives no frame is given none in C.
uint8_t kest_lower_answers(const KestModule *module, uint32_t index);

#endif
