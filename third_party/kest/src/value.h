#ifndef KEST_VALUE_H
#define KEST_VALUE_H

#include <stdatomic.h>

#include "kest.h"
#include "types.h"

typedef enum {
    KEST_OP_CONST, // u16 index
    // A run of them, which is what a constant that is a struct or that many of
    // something is: one instruction and one copy rather than a push a slot.
    KEST_OP_CONST_RUN, // u16 first index, u16 count
    // One of a run of them, at an index worked out while running. The run is
    // in the chunk, so nothing is copied into slots to read one of it.
    KEST_OP_CONST_AT, // u16 first index, u16 stride, u16 how many
    KEST_OP_LOAD,     // u16 slot
    KEST_OP_STORE,    // u16 slot
    // The multi-slot forms. A struct is a value laid out flat, so moving one
    // is moving a run of slots rather than following a pointer.
    KEST_OP_LOADN,  // u16 slot, u16 count
    KEST_OP_STOREN, // u16 slot, u16 count
    // Two pushes in one instruction, which is what the two commonest pairs in
    // this machine are: a local and another local that is not beside it, and a
    // local and a constant. Counted over the frame step, those two pairs are a
    // quarter of everything it runs -- a push is the cheapest thing the
    // machine does and it is most of what it does, so the dispatch is the
    // cost. Neither is a new thing the machine can do: each is the two
    // instructions it replaces, written as one.
    KEST_OP_LOAD2, // u16 slot, u16 slot
    KEST_OP_LOADK, // u16 slot, u16 constant
    // Keeps one member of the struct on top of the stack and drops the rest.
    // Only needed where the struct is not rooted in a slot, because a field of
    // a local is reached by adding to the slot number instead.
    KEST_OP_FIELD, // u16 offset, u16 size, u16 total
    // Takes count elements of stride slots each off the stack and leaves a
    // handle in their place.
    // The layout is the module's, and it is what an element is in memory:
    // an array of `f32` is four bytes an element and can be the array the
    // host already has.
    KEST_OP_ARRAY, // u16 count, u16 layout
    // An array of a size nobody wrote down, and one more element on the end.
    // Growing moves the elements, so a borrowed block cannot be grown and the
    // machine says so rather than writing past what it was lent.
    KEST_OP_MAKE_ARRAY, // u16 layout
    KEST_OP_PUSH,
    // An append that never grows. `push` may double a block and so can never
    // be inside a `no.alloc` promise; this refuses where that one would grow,
    // which is what lets a body fill a buffer it was given room for without
    // reaching the heap.
    KEST_OP_FIT,
    // The same two given a whole piece of text rather than one byte. Text is
    // its bytes, so a run of bytes and a piece of text are the same
    // bytes and the piece goes on the end whole. What that is worth is the
    // loop it takes the place of: building text a byte at a time was eighty
    // per cent of the instructions `bench/words.kest` runs.
    KEST_OP_PUSH_TEXT,
    KEST_OP_FIT_TEXT,
    // Room for that many without changing what is in it or how many there
    // are. `array(n, v)` makes a new one with room and `clear` empties it,
    // which is what a program does when it knows how many are coming -- and
    // there was nothing that did it to one it already had. A table's keys and
    // its values are arrays it cannot replace, so being told how many pairs
    // are coming bought half of what it buys an array.
    KEST_OP_ROOM,  // u16 layout
    KEST_OP_INDEX, // u16 layout
    // An element read out of a run a local holds, by an index a local holds:
    // `load2` and then `index` was two dispatches for every `xs[i]` in a loop.
    KEST_OP_INDEX_LL, // u16 run's slot, u16 index's slot, u16 layout
    // The same of an element that is one word, which a wide number and a handle
    // are, or an `i32`, and of one that is two words, which a piece of text is.
    // What the element is was known when the body was written, so nothing asks
    // again: between a word and an `i32`, how far apart they stand says it.
    KEST_OP_INDEX_LL_W, // u16 run's slot, u16 index's slot, u16 layout
    KEST_OP_INDEX_LL_T, // u16 run's slot, u16 index's slot, u16 layout
    // And by an index a local holds out of a run on the stack, which is
    // what the second half of `cells[y][x]` is: `load` and then `index`.
    KEST_OP_INDEX_L, // u16 index's slot, u16 layout
    // And both halves of `cells[y][x]` in one, where the grid and the two
    // indexes are locals: the row's handle is read out of the grid and used
    // where it is. A cell is one word or an `i32`.
    KEST_OP_INDEX_LLL, // u16 run's slot, u16 row's index's slot, u16 index's
                       // slot, u16 row's layout, u16 layout
    // The same of a cell of any other one piece, a byte or an `f32` as a map
    // of tiles or of heights has them: what it is is looked up.
    KEST_OP_INDEX_LLL_S, // the five operands of `index.lll`
    KEST_OP_POP_LAST,    // u16 layout, leaves an optional
    KEST_OP_TAKE,        // u16 layout, shifts what is after it down
    KEST_OP_CLEAR,
    // The address of an element, so a path that reaches through an array can
    // be written to. The address lives for one statement, during which
    // nothing can move what it points at.
    KEST_OP_ELEM_ADDR, // u16 layout
    // One of an array, at a byte into it: the array and the index taken away
    // and the piece pushed. `elem.addr` and the `load.at` after it, which is
    // what reading a field of an element was written as and what a frame
    // reads most.
    KEST_OP_ELEM_AT, // u16 offset, u16 layout
    // That many of something, laid out where it stands. The index is worked
    // out while running, so these take a base and a stride rather than the
    // single slot `load` and `store` take, and how many slots of one of them
    // are read or written: a field of one is fewer than the stride.
    KEST_OP_LOAD_SLOTS,  // u16 base, u16 stride, u16 count, u16 width
    KEST_OP_STORE_SLOTS, // u16 base, u16 stride, u16 count, u16 width
    // An index worked out while running held to how many there are, and left
    // where it is: one of the indexes into a run of runs, which is reached as
    // one run and so is asked about each of its own.
    KEST_OP_IN_RUN, // u16 count
    // The address of one of them inside memory the host laid out.
    KEST_OP_OFFSET_ADDR, // u16 stride, u16 count
    KEST_OP_LOAD_AT,     // u16 byte offset, u16 layout
    KEST_OP_LEN,
    // A piece of text is a pointer and nothing else, so its length is counted
    // rather than read. One byte of it is a `u8`; there is no character type
    // and nothing here pretends to decode one.
    KEST_OP_TEXT_LEN,
    KEST_OP_TEXT_AT,
    // The byte at a place in text a walk has already measured. It does not
    // look again: text does not change, the walk took its length when it
    // began, and the count it is reading with is the walk's own. `text.at`
    // is what a program's own index compiles to and that one measures.
    KEST_OP_TEXT_IN, // u16 text slot, u16 index slot
    // A piece of a piece of text is a new one, because a piece of text is a
    // pointer to something that ends in a nought and a window into the middle
    // of one is not that. Finding is only reading and costs nothing.
    KEST_OP_TEXT_SLICE,
    // What is left of a piece of text from a place in it. A piece ends where
    // it ends, so the rest of one is a place inside it and nothing is copied.
    KEST_OP_TEXT_REST,
    // Whether a piece of text sits at a place in another. It compares where
    // it is told rather than looking for it, so what it costs is the place it
    // steps to and the piece it compares, and nothing is copied to do it.
    KEST_OP_TEXT_MATCHES,
    KEST_OP_TEXT_FIND,
    // Text is built rather than found, so each of these reaches the heap and
    // the contract charges for it.
    KEST_OP_TEXT_I,
    KEST_OP_TEXT_U,
    KEST_OP_TEXT_F,
    KEST_OP_TEXT_F32,
    KEST_OP_TEXT_B,
    // u16 layout. The names come from the type the layout was made for, and
    // what is written is the source that builds the value.
    KEST_OP_TEXT_FLAGS,
    // The text of a value laid out flat: an enum, a struct, that many of
    // something where it stands, or an optional holding one of those. Named
    // for what it walks rather than for the first thing that needed it, the
    // way the three beside it are.
    KEST_OP_TEXT_VALUE,
    KEST_OP_CONCAT, // u16 count
    // u16 count, u16 which: the same, where each piece whose bit is set in
    // `which` is a signed whole number in one slot rather than text in two,
    // written into what is joined rather than into a text of its own first.
    // Sixteen pieces at the most.
    KEST_OP_CONCAT_I,
    // A number standing for a value, over exactly what `==` applies to.
    KEST_OP_HASH_I,
    KEST_OP_HASH_F,
    KEST_OP_HASH_T,
    // u16 layout. Over a value laid out flat and everything in it: an enum's
    // tag and whatever its case carries, or a struct's fields. Named for what
    // they walk rather than for the first thing that needed them -- a value is
    // a value, and what says whether it can be compared at all is whether
    // everything in it can.
    KEST_OP_HASH_VALUE,
    KEST_OP_EQ_VALUE,
    KEST_OP_NE_VALUE,
    KEST_OP_TEXT_FROM, // an array of bytes becomes one piece of text
    // The slot map. A reference is an index with the generation it was handed
    // out at packed above it, so a read can tell a live one from a stale one
    // without anything having been notified of the removal.
    KEST_OP_NEW_STORE, // u16 stride, u16 layout of a place
    // A place in an array, kept as what it is made of rather than as an
    // address. The address is worked out where it is used, so nothing that
    // happens in between can move the block out from under it.
    KEST_OP_LOAD_ELEM,  // u16 offset, u16 layout; reads, leaves the place
    KEST_OP_STORE_ELEM, // u16 offset, u16 layout; writes, takes the place
    // The same into a run a local holds at an index a local holds, which is
    // most of what `xs[i] = v` writes: neither is put on the stack to wait
    // there while the value is worked out.
    KEST_OP_STORE_ELEM_LL, // u16 offset, u16 layout, u16 run's slot, u16
                           // index's slot
    // One of a fixed run inside an element, or a field of one, at an index
    // worked out while running: the run's index is the third thing under what
    // is read or written.
    KEST_OP_LOAD_ELEM_RUN,  // u16 offset, u16 layout, u16 stride, u16 how many
    KEST_OP_STORE_ELEM_RUN, // u16 offset, u16 layout, u16 stride, u16 how many
    // An element read straight into the frame, and one written straight out of
    // it. `one = world[at]` is an index that unpacks a struct onto the stack
    // and a store that copies it off again, and `world[at] = one` is the same
    // the other way round -- four slots pushed and four popped for every four
    // that had to move at all. These move them once.
    //
    // A dependency rather than a push, which is what is worth fusing: the
    // store reads exactly what the index just wrote, through memory, and
    // neither instruction can start until the other has finished.
    KEST_OP_INDEX_TO,  // u16 layout, u16 slot; takes the place, writes slots
    KEST_OP_ELEM_FROM, // u16 offset, u16 layout, u16 slot; takes the place
    // Arithmetic that writes where the answer is going. `sum += one.x` is an
    // addition that pushes and a store that pops what it pushed: the same
    // dependency through memory as in an element move, and the
    // commonest pair the seven programs run after that one. Four of them
    // rather than one with the arithmetic as an operand, because the one that
    // read its kind out of an operand is the one that bought nothing.
    KEST_OP_ADD_I_NARROW_TO, // u16 scalar kind, u16 slot
    KEST_OP_SUB_I_NARROW_TO, // u16 scalar kind, u16 slot
    KEST_OP_ADD_F_TO,        // u16 slot
    KEST_OP_SUB_F_TO,        // u16 slot
    // A float local added to or taken from where it is, `sum += e`, and by a
    // product, `sum += a * b`: the local is never on the stack.
    KEST_OP_ADD_F_SELF,       // u16 slot
    KEST_OP_SUB_F_SELF,       // u16 slot
    KEST_OP_ADD_MUL_F_SELF,   // u16 slot
    KEST_OP_SUB_MUL_F_SELF,   // u16 slot
    KEST_OP_ADD_F32_SELF,     // u16 slot
    KEST_OP_SUB_F32_SELF,     // u16 slot
    KEST_OP_ADD_MUL_F32_SELF, // u16 slot
    KEST_OP_SUB_MUL_F32_SELF, // u16 slot
    KEST_OP_ADD,              // u16 stride
    KEST_OP_GET,              // u16 stride, leaves an optional
    KEST_OP_SET,              // u16 stride
    KEST_OP_REMOVE,
    KEST_OP_COUNT,
    // Walking a store. The first live slot at or after one, and the reference
    // that names a slot, kept apart so the loop can hold its place between
    // turns without holding anything the program can see.
    // Finding the next live slot of a store and leaving when there is none.
    // A store's walk cannot count to a limit, because slots go dead; these are
    // to it what the counting instructions are to every other walk.
    KEST_OP_SEEK_FROM, // u16 store slot, u16 index slot, u16 forward offset
    KEST_OP_SEEK_NEXT, // u16 store slot, u16 index slot, u16 backward offset
    KEST_OP_STORE_REF,
    KEST_OP_TRUE,
    KEST_OP_FALSE,
    KEST_OP_POP,
    KEST_OP_POPN, // u16 count
    // Turns the top run of slots over end to end. A case is built payload
    // first and tag last, because that is the order it is written in, and is
    // laid out tag first, because that is the order it is read in.
    KEST_OP_ROTATE, // u16 count

    KEST_OP_ADD_I,
    KEST_OP_SUB_I,
    KEST_OP_MUL_I,
    KEST_OP_DIV_I,
    KEST_OP_MOD_I,
    KEST_OP_DIV_U,
    KEST_OP_MOD_U,
    KEST_OP_NEG_I,
    KEST_OP_AND_I,
    KEST_OP_OR_I,
    KEST_OP_XOR_I,
    KEST_OP_NOT_I,
    KEST_OP_SHL,   // u16 scalar kind
    KEST_OP_SHR_I, // u16 scalar kind
    KEST_OP_SHR_U, // u16 scalar kind
    // Cuts a result down to the width its type declares. A slot is sixty-four
    // bits and an `i8` is eight, and what the engine on the other side gets
    // is the eight.
    KEST_OP_NARROW, // u16 scalar kind
    KEST_OP_WRAP,   // u16 scalar kind
    // The three that arrive with a cut behind them, in one instruction. Every
    // `+`, `-` and `*` on a whole number narrower than a slot is one of these
    // followed by a `narrow`, which is two dispatches for one piece of
    // arithmetic -- 484 of the 572 cuts every example and library module makes
    // between them. The width stays an operand rather than becoming six
    // instructions each: what a dispatch costs is the branch, not the two
    // bytes read after it.
    KEST_OP_ADD_I_NARROW, // u16 scalar kind
    KEST_OP_SUB_I_NARROW, // u16 scalar kind
    KEST_OP_MUL_I_NARROW, // u16 scalar kind
    KEST_OP_NEG_I_NARROW, // u16 scalar kind
    // Between the two families. Nothing crosses on its own, so each of these
    // is somewhere a type was named.
    KEST_OP_I2F,
    KEST_OP_U2F,
    KEST_OP_F2I, // u16 scalar kind, saturating
    KEST_OP_TO_F32,
    KEST_OP_I2F32, // u16 scalar kind, of sixty-four bits: rounded once

    KEST_OP_ADD_F,
    KEST_OP_SUB_F,
    KEST_OP_MUL_F,
    KEST_OP_DIV_F,
    KEST_OP_MOD_F,
    KEST_OP_NEG_F,
    // A slot holds a double, but `f32` arithmetic must round to `f32` or the
    // answer is not the one the engine on the other side of the boundary
    // gets. Rounding the double result is exact for these five.
    KEST_OP_ADD_F32,
    KEST_OP_SUB_F32,
    KEST_OP_MUL_F32,
    KEST_OP_DIV_F32,
    KEST_OP_MOD_F32,
    KEST_OP_NEG_F32,
    // The sine and the cosine of the number on top, answered the way
    // `std.fdlibm` answers them, bit for bit, where a call to either was
    // written.
    KEST_OP_SIN_F,
    KEST_OP_COS_F,
    // The square root of the number on top, or the whole number below it or
    // above it, each the one number IEEE 754 says it is.
    KEST_OP_EXACT_F, // u16 a `KestExact`

    KEST_OP_LT_I,
    KEST_OP_LE_I,
    KEST_OP_GT_I,
    KEST_OP_GE_I,
    KEST_OP_LT_U,
    KEST_OP_LE_U,
    KEST_OP_GT_U,
    KEST_OP_GE_U,
    KEST_OP_LT_F,
    KEST_OP_LE_F,
    KEST_OP_GT_F,
    KEST_OP_GE_F,

    // Equality is one comparison per storage class, not one per type.
    KEST_OP_EQ_I,
    KEST_OP_NE_I,
    KEST_OP_EQ_F,
    KEST_OP_NE_F,
    KEST_OP_EQ_T,
    KEST_OP_NE_T,
    // Text compares by its bytes, which is an order that is the same
    // everywhere rather than one that depends on where the program is run.
    KEST_OP_LT_T,
    KEST_OP_LE_T,
    KEST_OP_GT_T,
    KEST_OP_GE_T,

    KEST_OP_NOT,

    KEST_OP_JUMP,       // u16 forward offset
    KEST_OP_JUMP_FALSE, // u16 forward offset, pops
    // A comparison of whole numbers and the jump that reads it, as one
    // instruction: `if a < b` and `while a < b` are what a frame is made of,
    // and both were two dispatches where the second only ever read what the
    // first had just written. The compiler makes these where it emits the
    // jump and nowhere else, so a comparison whose answer is used rather than
    // branched on is still its own instruction.
    // `a || b` asks whether the first one is true, and `!x` asks the same
    // question of one thing, so both were written as `not` and then a jump
    // that reads what `not` wrote. The jump asks it directly. Every comparison
    // of whole numbers has another that is its opposite, and so have equal and
    // not equal of floats: those are asked as their opposite being false.
    KEST_OP_JUMP_TRUE,       // u16 forward offset, pops
    KEST_OP_JUMP_FALSE_LT_I, // u16 forward offset, pops two
    KEST_OP_JUMP_FALSE_LE_I,
    KEST_OP_JUMP_FALSE_GT_I,
    KEST_OP_JUMP_FALSE_GE_I,
    KEST_OP_JUMP_FALSE_EQ_I,
    KEST_OP_JUMP_FALSE_NE_I,
    KEST_OP_JUMP_FALSE_LT_F,
    KEST_OP_JUMP_FALSE_LE_F,
    KEST_OP_JUMP_FALSE_GT_F,
    KEST_OP_JUMP_FALSE_GE_F,
    KEST_OP_JUMP_FALSE_EQ_F,
    KEST_OP_JUMP_FALSE_NE_F,
    KEST_OP_JUMP_TRUE_GT_F,
    // A local weighed against a constant and the jump that reads it, as one
    // instruction: `load.k` and then one of the six above was two dispatches
    // for `if one.hp > 20` and every flag test, which are what a rule is made
    // of. Whole numbers only, and only where the jump is taken when the
    // answer is no.
    // A local moved by a constant in place: `load.k`, the arithmetic and the
    // store it was written into, which is every `count += 1` and every timer
    // that runs down. The cut is the kind's, as in the two above.
    // A constant written into a local: `const` and `store`, which is every
    // `let x = 0` and every reset a rule makes.
    KEST_OP_STORE_K,         // u16 slot, u16 constant
    KEST_OP_ADD_K_SELF,      // u16 kind, u16 slot, u16 constant
    KEST_OP_SUB_K_SELF,      // u16 kind, u16 slot, u16 constant
    KEST_OP_JUMP_FALSE_LT_K, // u16 slot, u16 constant, u16 forward offset
    KEST_OP_JUMP_FALSE_LE_K,
    KEST_OP_JUMP_FALSE_GT_K,
    KEST_OP_JUMP_FALSE_GE_K,
    KEST_OP_JUMP_FALSE_EQ_K,
    KEST_OP_JUMP_FALSE_NE_K,
    // Two locals weighed against each other, and the jump: `load2` and then
    // `jump.false.lt.i`, which is every `while i < n`.
    KEST_OP_JUMP_FALSE_LT_LL, // u16 slot, u16 slot, u16 forward offset
    KEST_OP_JUMP_FALSE_LE_LL,
    // And what is on the stack weighed against a constant: `const` and then
    // one of the six whole-number jumps, which is every `xs[i] > 0` and every
    // answer of a call compared with a written number.
    KEST_OP_JUMP_FALSE_LT_C, // u16 constant, u16 forward offset, pops one
    KEST_OP_JUMP_FALSE_LE_C,
    KEST_OP_JUMP_FALSE_GT_C,
    KEST_OP_JUMP_FALSE_GE_C,
    KEST_OP_JUMP_FALSE_EQ_C,
    KEST_OP_JUMP_FALSE_NE_C,
    // A float local weighed against a constant and the jump, both ways round,
    // because a float comparison is written either way by `||` and `&&`:
    // `load.k` and one of the ten float jumps above, which is every
    // `one.x < 0.0` a frame asks of a position.
    KEST_OP_JUMP_FALSE_LT_FK, // u16 slot, u16 constant, u16 forward offset
    KEST_OP_JUMP_FALSE_LE_FK,
    KEST_OP_JUMP_FALSE_GT_FK,
    KEST_OP_JUMP_FALSE_GE_FK,
    KEST_OP_JUMP_FALSE_EQ_FK,
    KEST_OP_JUMP_FALSE_NE_FK,
    KEST_OP_JUMP_TRUE_LT_FK,
    // A float sum or difference of two locals written into a local: `load2`
    // and the arithmetic that writes where it is going, which is every
    // `one.x += one.dx` a frame moves something by.
    KEST_OP_ADD_F_LL, // u16 slot, u16 slot, u16 slot
    KEST_OP_SUB_F_LL,
    // The product of two locals left on the stack, which is what a dot, a
    // length and a turn are sums of: `load2` and `mul.f`.
    KEST_OP_MUL_F_LL, // u16 slot, u16 slot
    // One local written into another: `load` and `store`.
    KEST_OP_MOVE, // u16 slot written, u16 slot read
    // An element read into the frame and an element written out of it, with
    // the run and the index read where they are: `load2` and `index.to`, and
    // `load2` and `elem.from`, which is every `let one = world[at]` and every
    // `world[at] = one` a frame walks a world with.
    // The same three of an element that is whole words and nothing else, a
    // struct of wide numbers among them, or an `i32`, moved all of it: how far
    // apart the elements stand says which and how many.
    KEST_OP_INDEX_TO_LL_W,   // u16 layout, u16 slot, u16 run, u16 index
    KEST_OP_ELEM_FROM_LL_W,  // u16 layout, u16 slot, u16 run, u16 index
    KEST_OP_STORE_ELEM_LL_W, // u16 layout, u16 run, u16 index
    KEST_OP_INDEX_TO_LL,     // u16 layout, u16 slot, u16 run, u16 index
    KEST_OP_ELEM_FROM_LL,    // u16 offset, u16 layout, u16 slot, u16 run, u16
                             // index
    // Whole-number arithmetic with a constant for its right side: on what is
    // on the stack (`.c`, `const` and the arithmetic) or on a local (`.k`,
    // `load.k` and the arithmetic), which is every `% 7`, `* 3` and `+ 1` a
    // rule works a number out with. The narrowing ones carry the kind the
    // answer is cut to.
    KEST_OP_MOD_I_C, // u16 constant
    KEST_OP_MOD_I_K, // u16 slot, u16 constant
    KEST_OP_DIV_I_C,
    KEST_OP_DIV_I_K,
    KEST_OP_ADD_I_NARROW_C, // u16 kind, u16 constant
    KEST_OP_ADD_I_NARROW_K, // u16 kind, u16 slot, u16 constant
    KEST_OP_SUB_I_NARROW_C,
    KEST_OP_SUB_I_NARROW_K,
    KEST_OP_MUL_I_NARROW_C,
    KEST_OP_MUL_I_NARROW_K,
    // An `f32` as its thirty-two bits and back: a slot holds one widened to
    // an `f64`, so the two are a conversion each way.
    // A float as the bits it is, `u16` 32 or 64 for which width, and every
    // value that is not a number as the one such value, because the sign and
    // the payload of one are what the processor made and differ between
    // machines.
    KEST_OP_FLOAT_BITS,
    KEST_OP_BITS_F32,
    // An element of a run read by a run and an index where they are, weighed
    // against a constant, and the jump: `index.ll`, `const` and one of four of
    // the whole-number jumps, which is every `if one.cools[at] > 0` a rule asks
    // of a timer.
    KEST_OP_JUMP_FALSE_LE_E, // u16 run, u16 index, u16 layout, u16 constant,
                             // u16 forward offset
    KEST_OP_JUMP_FALSE_GT_E,
    KEST_OP_JUMP_FALSE_EQ_E,
    KEST_OP_JUMP_FALSE_NE_E,
    KEST_OP_LOOP, // u16 backward offset
    // The whole of a counted walk's turn: add one to the count, compare it
    // with the limit beside it, and go back while it is less. The test is at
    // the bottom and the one before the first turn is written above the loop,
    // so a turn costs one instruction rather than five.
    KEST_OP_NEXT_LESS_I, // u16 slot, u16 limit slot, u16 backward offset
    KEST_OP_NEXT_LESS_U, // u16 slot, u16 limit slot, u16 backward offset

    // What moving a wide value costs a budget beside the step, in front of the
    // instruction that moves it. One that moves `kest_moved_freely` slots or
    // fewer has none in front of it, and the verifier asks that of each. And a
    // payment for straight code, a step for every `KEST_WEIGHS_A_STEP` slots.
    KEST_OP_WEIGH, // u16 slots

    // Working memory: where the heap is, kept in a slot, and the heap put back
    // to it. What the program made in between is gone. A body that is refused
    // does not reach the second of these, so the machine puts back what a run
    // left open rather than trusting the code to.
    KEST_OP_SCRATCH,   // u16 slot
    KEST_OP_UNSCRATCH, // u16 slot
    KEST_OP_CALL,      // u16 function, u16 argument slots
    // Through a value rather than a name. Which function it is sits on top of
    // the arguments; what it promises is in its type, so a cost contract is
    // still proved without knowing which one it will be.
    KEST_OP_CALL_VALUE, // u16 argument slots
    // Into the host. The index is into the module's list of what it declared,
    // which is resolved by name before the program runs.
    KEST_OP_CALL_HOST, // u16 extern, u16 argument slots, u16 result slots
    KEST_OP_RETURN,    // u16 count
    // A contract that does not hold, which stops the machine: nought for a
    // `requires` and one for an `ensures`. Where it was written is where the
    // instruction was, which is what the refusal shows.
    KEST_OP_BROKEN, // u16 which
    // Where a debugger put one. Nothing compiles to this: `kest debug` writes
    // it over the first byte of an instruction, keeps the byte it wrote over,
    // and puts it back when the machine stops there -- which is how a
    // breakpoint costs the machine nothing at all when nobody is debugging.
    // The machine stops with its frames where they are and a host carries on
    // with `kest_resume`.
    KEST_OP_STOP,
} KestOp;

// What a constant's bits mean. The virtual machine never reads this; it is
// what lets the disassembler print a constant rather than its bits.
typedef enum {
    KEST_CONST_INT,
    KEST_CONST_FLOAT,
    KEST_CONST_TEXT,
    // Which function of the program a function value is: a number the machine
    // calls through, which the verifier holds to being called with what that
    // function takes.
    KEST_CONST_FN,
} KestConstClass;

// One name a body gave a slot. `kind` is what a layout piece is, so a
// debugger reads the slot as what it holds rather than as bits -- and
// `at_address` is whether the slot holds where the value is rather than the
// value, which a `for` that binds its element by address does. Without it a
// host reads a pointer as a number and has no way to know.
typedef struct {
    const char *name;
    uint16_t slot;
    uint16_t slots;
    uint8_t kind;
    bool at_address;
} KestNamed;

// A body the host's compiler compiled, standing in for the instructions of
// the chunk it belongs to. Its arguments are the slots at `frame`, laid out
// the way a call leaves them; it writes its answer over them and says in
// `gave` how many slots came back, which is what `return` does. False means it
// stopped and said why, the same as an instruction that fails.
//
// It is not `KestNative`: that is a function the *host* provides and the
// program calls, and this is a body of the program the host's compiler wrote.
// Both are C functions handed a frame and they are the two ends of different
// boundaries.
typedef bool (*KestNativeBody)(KestRuntime *runtime, KestValue *frame,
                               uint16_t *gave);

// A body carried to its call that can stop the program, as the body it was
// written into holds it: the code from `from` up to `to` is the function
// `callee`, standing for a call written at source offset `at`.
typedef struct {
    uint32_t from;
    uint32_t to;
    uint32_t at;
    uint16_t callee;
} KestCarriedRange;

// Where a value of an enum is finished being made, at the `rotate` that puts
// its tag first, or one that holds enums at the constants it is, and which of
// the module's layouts it is. The machine never
// reads it. The verifier holds the value to the layout there and reads it as
// one from then on, so two ways that made two different cases still say,
// where they meet, which case carries what. A claim it checks rather than
// one it believes: an entry that names no such instruction is refused.
typedef struct {
    uint32_t at;
    uint16_t layout;
} KestMadeCase;

typedef struct {
    uint32_t first;
    uint32_t last;
} KestConstPlace;

// Slots of the parameters, a bit each: the last is all that are past the
// others.
#define KEST_MOST_SLOTS 62u
#define KEST_ANY_SLOT UINT64_MAX
uint64_t kest_slot_bits(uint32_t first, uint32_t count);

typedef struct {
    const char *name;
    // The same name as it was written, which is the name without what tells
    // one copy of a generic from another: `shapes.kept` for
    // `shapes.kept#[T],fn(T) -> bool`. Worked out when the chunk is made,
    // because a message that says which function it is about says it every
    // time and a host walking the list reads it for every function -- and
    // working it out is a copy of the name, which is a thing to hand out once
    // rather than once an asking.
    const char *wrote;
    // The file this was compiled from, so a failure while running reports in
    // the same place a failure to compile would have.
    const KestSource *source;
    // And where in it the declaration this was compiled from is written. Two
    // chunks written the same are either one generic compiled twice or two
    // declarations of one name, and nothing said which: this does, because
    // copies of one declaration are written in one place.
    KestSpan declared;
    uint8_t *code;
    uint32_t code_count;
    uint32_t code_capacity;
    // The source offset each instruction came from, so a runtime failure can
    // be reported where a compile failure would have been. One per
    // instruction and in the order they were written, which is why reading one
    // means walking the code: the middle of a jump's operand came from
    // nowhere, and an instruction is nearly three bytes, so one a byte was
    // four fifths of what a module held of a function.
    uint32_t *origins;
    uint32_t origin_count;
    uint32_t origin_capacity;
    // Where the next instruction starts, which is how a byte handed over on
    // its own is told from an operand: the one at this offset is an opcode and
    // the ones after it are what it carries.
    uint32_t next_instruction;
    KestValue *constants;
    uint8_t *constant_classes;
    // Open-addressed index keyed by each constant's class and raw bytes,
    // holding the earliest and latest matching slot (`index + 1`) with
    // `constant_next` chaining duplicates in ascending order. Allocated once a
    // chunk outgrows a short scan, and falls back to a scan if allocation
    // fails.
    uint32_t *constant_next;
    KestConstPlace *constant_places;
    uint32_t constant_count;
    uint32_t constant_capacity;
    uint32_t constant_place_capacity;
    uint32_t constant_distinct;
    bool constant_index_off;
    // How many of this function's values were worked out where they stand
    // rather than built by instructions every time it runs: a case written in
    // a body, a hash of a piece of text, a run of numbers. It is the
    // difference between a frame that costs nothing for one and a frame that
    // pays for it, and nothing said it per function until now.
    uint32_t folded;
    // And how many slots those values take, which is what says whether eight
    // of them are eight numbers or eight structs. A value worked out where it
    // stands is written into the chunk a slot at a time, so this is the size
    // of what the function was given.
    uint32_t folded_slots;
    // The names this body gave its slots, for a debugger and for nothing
    // else. Without them a stopped machine can say slot 4 holds 12 and cannot
    // say that slot 4 is `hungry` -- which is the difference between a
    // debugger and a memory viewer. It is the only thing in a chunk that is
    // about the source rather than about running, and it is what a chunk
    // costs for that: one entry a name, and a body with no names has none.
    //
    // No liveness in it: a name is written down once with the slot it was
    // given, and a body that reuses a slot after a scope ends has two names
    // for it and both are shown. A debugger says so.
    KestNamed *named;
    uint16_t named_count;
    uint16_t named_capacity;
    // In slots, not in names: a struct parameter is a run of them.
    uint16_t param_slots;
    // What each of them is, in the order they are written: an index into the
    // module's layouts, which says both how wide the argument is and what is
    // in it. A host asks where an argument starts rather than counting the
    // scalars of the ones before it, and asks what it is rather than trusting
    // that its own idea of the type is the program's.
    uint16_t *takes;
    uint16_t takes_count;
    // And what comes back, the same way: an index into the module's layouts,
    // read only when the function gives something.
    uint16_t gives;
    // What it gives back, so a host can be told how wide a frame has to be
    // without the types being around to ask.
    uint16_t result_slots;
    uint16_t slot_count;
    // How deep the operand stack gets. The compiler knows it exactly, so the
    // machine checks for room once per call instead of once per push.
    uint16_t stack_needed;
    // And by how much the number above may now be more than enough. The
    // compiler works out how deep the stack goes from what the body means;
    // the lowering then takes the widest element move off the stack
    // altogether, which the compiler's reckoning does not know about.
    // Reducing the number above by this would be wrong -- the deepest moment
    // may be somewhere else entirely -- so what is recorded is the slack, and
    // `check-costs.sh` holds a body to asking for no more than its deepest
    // run used plus this. Nought for a body nothing was fused in.
    uint16_t fused_slots;
    // The functions carried into this body at their calls rather than called
    //. The machine never enters them from here, and the other backend
    // does: a machine is sized for both engines, so a walk of what a body
    // needs counts each of these as the call it would have been.
    // How many slots the C goes past this body's own for them, all of a chain
    // of them together: a body is carried with what was carried into it. This
    // one has room for each but for the arguments that are read where they are.
    uint32_t past_its_own;
    uint16_t *carried;
    uint32_t carried_count;
    uint32_t carried_room;
    // And where in this body's code each one that can stop the program was
    // written, so that a stop inside it is said the way the call would have
    // said it: from the body it was written in, with the call it stands for
    // as one more place on the way in.
    KestCarriedRange *stopping;
    uint32_t stopping_count;
    uint32_t stopping_room;
    // Where values of an enum are made, in the order the code is.
    KestMadeCase *made;
    uint32_t made_count;
    uint32_t made_room;
    // Whether anything in this program ever names this function as a value.
    // A call through a value enters one of these and nothing else, so it is
    // what a walk that meets one has to look at -- and a program that names
    // none of them can only be handed one by a host.
    bool as_value;
    // Written from the body of another function with the functions it was
    // handed known, for the calls that hand it those. No program and no host
    // names it: the one it was written from is what the name stands for.
    bool of_known;
    // Which type a call through a value may enter this as, shifted up past
    // three bits of what it promises, a `KEST_KEEPS_` each: what the machine
    // holds a number a host or a run wrote to before it enters anything, in
    // one word so that holding it is one load. Given by
    // `kest_module_type_calls`.
    uint32_t called;
    // The deepest the machine ever got in this body, which only the build
    // that checks itself counts. It is what says the number above is not
    // merely enough but no more than enough.
    uint32_t went;
    bool returns_value;
    // What the declaration promised. The promise is checked against the tree
    // before anything is emitted; this is what lets it be checked again
    // against what was emitted. Both of them, because both are
    // proved twice and the second proof reads what is written here.
    bool no_alloc;
    // Whether nothing this body does can make an array shorter or take one
    // away: no taking, emptying or resizing, no call through a value or into
    // the host, and calls only to bodies that keep them too, compiled before
    // it. What lets a walk that calls it be proved inside its array. Set by
    // the compiler when the body is finished.
    bool keeps_runs;
    // Which arrays and stores that it was handed it may put a piece of text,
    // an array, a store or something that holds one into, by the bits of
    // `kest_inside_bit`: one that it made, and one that it was handed too. Set
    // by the compiler when every body is written, and proved like the
    // promises.
    uint64_t puts_made;
    uint64_t puts_handed;
    // And whose, by the slots of its parameters (`kest_slot_bits`): out of
    // which it takes what it was handed, into which it puts that, and into
    // which it puts what it made.
    uint64_t puts_from;
    uint64_t puts_into;
    uint64_t puts_made_into;
    // The types of what it was handed that it may give back, and whether it
    // may reach an array or a store that the host kept.
    uint64_t puts_back;
    bool reaches_kept;
    // Whether what it puts anywhere goes into what it is handed itself, and
    // never into something further in. See `kest_chunk_puts_itself`.
    bool puts_itself;
    bool no_host;
    bool deterministic;
    // The same body, compiled by the host's compiler out of the C this
    // project's other backend wrote, or NULL for a body the machine runs. A
    // call enters it instead of the instructions, and everything around the
    // call is unchanged: the frame is where the caller left it, the answer
    // goes where a `return` would put it, and a fault inside it is reported
    // the way one inside the instructions is.
    KestNativeBody native;
} KestChunk;

// A function the program declared and the host must provide.
typedef struct {
    const char *name;
    KestSpan span;
    const KestSource *source;
    // What the program expects it to take and to give back, the same way a
    // chunk says it: an index into the module's layouts for each argument in
    // the order they are written, and one for the answer. A host binds a C
    // function and nothing else checks that the two agree about what crosses.
    uint16_t *takes;
    uint16_t takes_count;
    uint16_t gives;
    bool gives_value;
    // What the program was told about the heap. An extern declared `no.alloc`
    // is a promise made on the host's behalf by whoever wrote the declaration,
    // and it is the one promise in this language that the machine has to hold
    // somebody else to.
    bool promises;
    // And whether it promises to be inside the simulation profile, which is
    // what lets a `deterministic` body call it.
    bool deterministic;
} KestExtern;

// A value holding a tag, written out as what moving it does: one step a
// scalar, at the slot and the byte it is at, and one step a tag, which reads
// the tag and then the steps of the case it names. Built once with the layout,
// because a type walked every time an element moved was a third of what
// `bench/rules.kest` spent.
#define KEST_MOVE_CASES 0xFF
// A step of more than one of a kind is that kind with this bit set, so a step
// of one is read the way it always was and only a run pays for a loop.
#define KEST_MOVE_RUN 0x80
_Static_assert(KEST_L_REF < KEST_MOVE_RUN, "a kind leaves room for a run");
typedef struct {
    // A `KEST_L_*` kind, that kind with `KEST_MOVE_RUN` set, or
    // `KEST_MOVE_CASES`.
    uint8_t kind;
    uint16_t slot;
    uint32_t byte;
    // How many of the kind lie side by side from here, in the slots and in the
    // bytes, which is moved as one run: a struct of four `f32` is one step
    // rather than four, and a run of handles or of text is one copy.
    uint16_t many;
    // For a tag: how many slots and bytes the enum is, which case steps come
    // first in the ranges, and how many cases there are.
    uint16_t slots;
    uint32_t size;
    uint32_t cases;
    uint32_t case_count;
    const KestType *type;
} KestMoveStep;

typedef struct {
    uint32_t first;
    uint32_t count;
} KestMoveRun;

typedef struct {
    const KestMoveStep *steps;
    const KestMoveRun *ranges;
    // How many of the steps are the value's own, rather than a case's.
    uint32_t count;
    // Whether the value holds a truth or a set with fewer names than bits,
    // whose bytes can spell something the type has no value for: memory this
    // machine did not write is held to the type where it is read.
    bool looks;
} KestMoving;

// A layout as the machine keeps it: what a host is handed, and beside it what
// only the machine reads. The union lets this file's code name the host's
// fields as its own (`laid->slots`) while a door hands out `&laid->seen`; the
// two halves are the same fields in the same order, held to it below. `own`
// is where this is, so a layout a host hands back -- the one it was handed,
// or a copy of it -- leads back here without being read as more than it is.
typedef struct {
    union {
        KestLayout seen;
        struct {
            const KestPiece *pieces;
            uint16_t count;
            uint16_t slots;
            uint16_t size;
            uint16_t align;
            bool tagged;
            const void *own;
        };
    };
    const KestType *type;
    // Whether what a host writes into this has to be read by its type rather
    // than by its pieces. A piece says how wide a slot is and what it is read
    // through, and for most values that is the whole of what can be wrong --
    // but a handle is a handle of something, a tag is a tag of an enum, and a
    // set of bits is a set of named ones, and none of those is a thing a
    // width can say. The machine reads this rather than looking at the pieces
    // every call.
    bool by_the_type;
    // Whether anything in it is the machine's own (`kest_type_holds_own`),
    // which a lend may not hold. Asked at every lend, and a type may say a
    // million things.
    bool holds_own;
    // Nothing a host can write into this is a value the program could not
    // have made -- every piece is sixty-four bits of a number -- so a call
    // handing one over has nothing to look at.
    bool any_value;
    // Either `runs` or `words`, for one question where a value is moved.
    bool side_by_side;
    // A value whose every piece is an `i32` or an `f32`, side by side, which is
    // what most structs of a game are: how many `f32` it starts with, how many
    // `i32` are next, and so on in turn, four bits each from the lowest up. It
    // is moved by a loop for each of them rather than by a walk. Nought for
    // any other value, and for one with more turns than fit.
    uint32_t runs;
    // A value written out once as the runs of reads and writes moving one
    // takes, so moving one is a walk of that rather than of its type or of its
    // pieces.
    const void *walk;
    // How many words of eight bytes a value is when its walk is one run of
    // them, from its first byte into its first slot and with no tag: then
    // moving one is a copy of that many words and no walk at all. Nought for
    // every other value.
    uint16_t words;
    // What the one piece a value is made of is read as, one more than its
    // `KEST_L_`, for a value that is one piece with no tag at its first byte:
    // a number, a handle, a piece of text. Nought for every other. It is asked
    // of every element read and written, so it is worked out once.
    uint8_t lone;
} KestLaid;
// Found by its number at every read and write of an element, so how wide it is
// stays a power of two on every machine with addresses of eight bytes.
_Static_assert(sizeof(void *) != 8 || sizeof(KestLaid) == 64,
               "a layout is found by a shift");

#define KEST_LONE(kind) ((uint8_t)((kind) + 1))

// How many words an element is, one or two, when its bytes are its slots and no
// bytes a host writes there are no value of its type: what `index.ll.w` and
// `index.ll.t` read. Nought for every other.
uint32_t kest_words_whole(const KestLaid *layout);
// Whether an element laid this way is one whole word or an `i32`, and nothing
// beside it. How far apart they stand in an array says which.
bool kest_word_or_i32(const KestLaid *layout);
// Whether an element laid this way is moved without asking what it is: an
// `i32`, or whole words with none among them that a read has to look at.
bool kest_moves_whole(const KestLaid *layout);

_Static_assert(offsetof(KestLaid, seen) == 0 &&
                   offsetof(KestLaid, pieces) == offsetof(KestLayout, pieces) &&
                   offsetof(KestLaid, count) == offsetof(KestLayout, count) &&
                   offsetof(KestLaid, slots) == offsetof(KestLayout, slots) &&
                   offsetof(KestLaid, size) == offsetof(KestLayout, size) &&
                   offsetof(KestLaid, align) == offsetof(KestLayout, align) &&
                   offsetof(KestLaid, tagged) == offsetof(KestLayout, tagged) &&
                   offsetof(KestLaid, own) == offsetof(KestLayout, own),
               "a layout's two halves name the host's fields alike");

// The size each struct a host and this library hand each other had at 1.0,
// frozen: the least one may be and still be read or filled, which stays where
// it is when a 1.x release adds a field and `sizeof` grows. Written as where
// 1.0's last field ends, so it is the same number every compiler lays the
// struct out to, on 32-bit and 64-bit alike. `src/build.c` asserts each is
// `sizeof` today; a release that adds a field trips that, and moves the
// assertion to the new last field while this stays.
#define KEST_BUILD_OPTIONS_SIZE_1_0                                            \
    (offsetof(KestBuildOptions, work) + sizeof(uint64_t))
#define KEST_START_OPTIONS_SIZE_1_0                                            \
    (offsetof(KestStartOptions, untrusted) + sizeof(uint64_t))
#define KEST_LIMITS_SIZE_1_0 (offsetof(KestLimits, fuel) + sizeof(uint64_t))
#define KEST_COUNTED_SIZE_1_0 (offsetof(KestCounted, most) + sizeof(uint64_t))
#define KEST_TELEMETRY_SIZE_1_0                                                \
    (offsetof(KestTelemetry, copied) + sizeof(uint64_t))
#define KEST_PAUSE_SIZE_1_0 (offsetof(KestPause, free_bytes) + sizeof(uint64_t))
#define KEST_REACHED_SIZE_1_0 (offsetof(KestReached, column) + sizeof(uint32_t))

typedef struct {
    KestArena *arena;
    // What the file that was named calls itself. A host writes `spawn` and
    // the program registered `world.spawn`, and this is what tells them apart
    // without the host having to know there was a difference.
    const char *alias;
    KestChunk **functions;
    uint32_t count;
    uint32_t capacity;
    // Where each function is by its name: an open-addressed table of places
    // in `functions`, each one more than the place so that nought is empty,
    // kept at least twice as big as there are functions. A name is looked for
    // at every call the compiler writes and at every function it registers,
    // and a walk of the list for each made compiling a program of a thousand
    // modules grow as the square of it.
    uint32_t *places;
    uint32_t place_capacity;
    KestExtern *externs;
    uint32_t extern_count;
    uint32_t extern_capacity;
    // How many machines are standing on this program. Freeing the build takes
    // the program out from under every one of them, so the build is refused
    // while any of them is still there. It is here because what the machines
    // have in common is the build, and it is the one field of a build a
    // machine writes -- which is why it is an atomic: two machines started on
    // two threads count themselves up at once, and a count that is not one is
    // a build freed under a machine that is still running.
    //
    // No stamp counter belongs here: two machines of one build are two
    // worlds and a reference carries which, so the machine counts stamps.
    atomic_uint machines;
    // Whether a chunk could not be given another byte or another constant.
    // What that leaves behind is a body with the end missing, which reads as
    // an instruction of the wrong width to anything that walks it -- so the
    // proof below would say the two halves of this compiler disagree about
    // what a program is, about a machine that ran out. The one thing that
    // happened is said by whoever notices.
    bool out_of_room;
    // Whether small bodies are carried to their calls rather than called. On
    // for every build but one that is going to be profiled: a profile says how
    // many times each body was entered, which is a question about the program
    // as written rather than about how it was written out.
    bool carrying_off;
    KestLaid *layouts;
    const KestType **layout_types;
    // For each layout that is a function type, the word a function has in
    // `called`, for a call through a value made as that type: which type,
    // and what the call is owed. Nought for every other layout. Beside the
    // layouts rather than in them, so the call reads one word of a run.
    uint32_t *called_as;
    uint32_t layout_count;
    uint32_t layout_capacity;
    // Open-addressed index of `layout_types`, storing `index + 1` so nought
    // marks an empty slot. Falls back to a linear scan if allocation fails.
    uint32_t *layout_places;
    uint32_t layout_place_capacity;
    bool layout_index_off;
    // What a host asks for by name, in the order of the names: the types laid
    // out, each under every name it may be asked for by, the functions, and
    // those that are compiled under more than a name, under that. A host asks
    // at every lend and every call, and how many there are and what they are
    // called is the program's to say. Made by `kest_module_index` once nothing
    // more is added.
    struct KestByName *types_named;
    uint32_t types_named_count;
    struct KestByName *functions_named;
    struct KestByName *copies_named;
    uint32_t copies_named_count;
    bool indexed;
} KestModule;

// A name a host may ask by, and which type or function it is.
typedef struct KestByName {
    const char *name;
    uint32_t length;
    uint32_t which;
} KestByName;

// Whether a body puts anything into nothing but the arrays and the stores that
// are handed to it themselves, by what its parameters hold.
bool kest_chunk_puts_itself(const KestModule *module, const KestChunk *chunk,
                            KestInsides *insides);

// The least a machine can be given: the deepest run of frames any call can
// make, and the slots those frames take together. False when there is no
// answer, and `why` says which of the two it was and in which function.
//
// `only` is which function to answer for, or -1 for every one of them, which
// is what a host that has not said which it calls has to be given.
//
// `from_host_slots` and `from_host_frames` are where the machine is at the
// deepest place it calls into the host, which is where a host function that
// calls back in starts from. Both are nought when nothing reaches a host
// function, and either may be NULL for a caller that is not asking.
// What one function needs, and why it has none where it has none. A machine
// that will only ever be called at one function needs what that function
// reaches rather than what the worst of them does, and the walk that answers
// for the whole program works out both on the way: `slots` and `frames` are
// what a machine to call this one takes. `reach` is nought where there is an
// answer, and where it is not, `from` is the function it came from -- a caller
// of a function with no answer has none either, and what a reader wants is the
// one with the `call.value` or the loop in it.
typedef struct {
    uint32_t slots;
    uint32_t frames;
    uint32_t from;
    uint8_t reach;
} KestNoLeast;

// What a chain of frames is made of where there is no least: a program that
// reaches itself has no worst chain to add up and a ceiling on frames all the
// same, so what it needs is at most `widest` slots a frame. And read off the
// shape of the calls, it is at most `in_a_turn` a frame and `off_the_turns`
// once: the widest body of those that lie on a run of calls that comes back
// round, and the widths of all the others together, because a body off a cycle
// that stood in the chain twice would be a cycle through it.
//
// `carried_in` is once more whatever the frames: how far past its own slots and
// stack the widest body goes in the C, by its `past_its_own`. A body that is
// carried calls nothing but others that are, so only the last frame of a chain
// goes past what it has.
//
// A body may need no slot, so a nought in any of these is a width like another.
// Whether there was a body to be wide at all is `bodies`.
typedef struct {
    uint32_t bodies;
    uint32_t widest;
    uint32_t in_a_turn;
    uint32_t off_the_turns;
    uint32_t carried_in;
} KestTurns;

// The most slots a chain of that many frames holds, by the smaller of the two
// readings above.
uint64_t kest_turns_slots(const KestTurns *turns, uint32_t frames);

// Two needs together, or the top where they are more than fits: a sum that went
// round would be a small number nobody could tell from a right one, and no
// machine is given as much as the top.
static inline uint32_t kest_needs_both(uint32_t one, uint32_t other) {
    return one > UINT32_MAX - other ? UINT32_MAX : one + other;
}

// One walk of the whole program, kept. A module does not change after it is
// compiled, so the answer does not either: what it needs, where it calls into
// the host and which function that is. A host asks for it and every machine
// asks for it again, and working it out costs more scratch than a machine is
// made of.
typedef struct {
    bool taken;
    bool measured;
    uint32_t slots;
    uint32_t frames;
    uint32_t host_slots;
    uint32_t host_frames;
    // Worked out only for a program with no least.
    KestTurns turns;
    KestReason why;
} KestWalk;

// What the chains of a program with no least are made of, over `only` and what
// it reaches, or over every function the program defines where it is -1. False
// when there is no room to work it out.
//
// `to_host` counts only the bodies that reach a host function, which are the
// only ones that can stand in a chain of frames ending at one: a body that
// never reaches the host is not below a host call and not above one either.
KEST_MUST_READ bool kest_module_cycles(const KestModule *module,
                                       KestArena *arena, int32_t only,
                                       bool to_host, KestTurns *turns);

// A host function that a walk of the calls got to: which, where the call is
// written, and the functions it went through, by index, outermost first.
typedef struct {
    uint32_t host;
    KestSpan call;
    const KestSource *source;
    uint32_t *through;
    uint32_t through_count;
} KestHostCall;

// Every host function that `only` can reach, or any function where it is -1, in
// the order the module has them, each by the shortest way. `calls` is the
// arena's. `why` is `KEST_REACH_VALUE` with the first function met that calls
// through a value, which may enter one the host hands in, or that hands one to
// the host, and `KEST_REACH_KNOWN` where none does. False where there was no
// room.
bool kest_module_reaches(const KestModule *module, KestArena *arena,
                         int32_t only, KestHostCall **calls, uint32_t *count,
                         KestReason *why);

bool kest_module_needs(const KestModule *module, KestArena *arena, int32_t only,
                       uint32_t *stack_slots, uint32_t *call_depth,
                       uint32_t *from_host_slots, uint32_t *from_host_frames,
                       KestNoLeast *reasons, KestReason *why);

void kest_module_init(KestModule *module, KestArena *arena);
KEST_MUST_READ KestChunk *kest_module_add(KestModule *module, const char *name);
// The index of a function by name, or -1. Calls are resolved through this, so
// a chunk holds an index rather than a pointer and stays copyable.
int32_t kest_module_find(const KestModule *module, const char *name);
// How many functions a generic name stands for, filling `found` with the
// first `room` of them. A generic is compiled once per set of types and each
// copy is named `sort#i32`, which is one place in the program and is not a
// name anybody wrote; this is that place, so that looking a name up and
// saying why the lookup could not answer agree about what a copy is.
// What a module still holds when a build is done, by what asked for it.
void kest_module_holds(const KestModule *module, uint32_t *code,
                       uint32_t *origins, uint32_t *constants,
                       uint32_t *layouts, uint32_t *chunks);

uint32_t kest_module_copied(const KestModule *module, uint32_t *bodies,
                            uint32_t *bytes);

uint32_t kest_module_copies(const KestModule *module, const char *name,
                            int32_t *found, uint32_t room);
// The `at`th function of a name, or -1 past the last. An exact name is one
// function and there is no other; anything else is the copies, in the order
// they were compiled.
int32_t kest_module_nth(const KestModule *module, const char *name,
                        uint32_t at);
// The name a program writes, out of the one a function was compiled under.
// What a function takes is part of what makes it that function rather than
// another one, so a copy is named `sort#i32`; nobody wrote that, and anything
// said to a person stops at the hash.

// Which function a host means by a name: the name as written, and then the
// same name under the module of the file that was named. -1 for one the
// program does not have, and for one there was no memory to look for under a
// long module's name.
int32_t kest_module_entry(const KestModule *module, const char *name);

// `name` under the module of the file that was named, the way a host's name is
// looked for a second time: in `stack` when it fits in `room`, and otherwise in
// memory of its own, which `kest_module_unqualify` gives back. NULL when the
// module has no name to put it under, and when there was no memory for it,
// which `starved` says. A module's name has no limit, and a lookup that gave
// up past 256 bytes answered that a declared function was not there.
KEST_MUST_READ char *kest_module_qualify(const KestModule *module,
                                         const char *name, char *stack,
                                         size_t room, bool *starved);
void kest_module_unqualify(char *qualified, const char *stack);

// Where the instruction holding this byte was written, which is a walk over the
// body: one origin is kept per instruction rather than one per byte. Nought for
// a chunk with nothing in it.
uint32_t kest_chunk_origin(const KestChunk *chunk, uint32_t offset);

// What the instruction at `at` takes off the operand stack and puts back on
// it, in slots, read the way the machine's handler for it moves the top of
// the stack. NULL when that can be said, and why not when it cannot: a call
// handing a function something other than what it takes, or a value of a
// layout with no type. The verifier walks every path with it, and the build
// that checks itself holds it to what the machine moved.
const char *kest_op_stack(const KestModule *module, const KestChunk *chunk,
                          uint32_t at, uint32_t *takes, uint32_t *gives);

// How many of the pieces `concat.i` joins are numbers rather than text: the
// bits set in what it says. It says it for sixteen pieces at the most, and a
// piece past the last one said about is not a piece.
#define KEST_NUMBERED_MOST 16u
uint32_t kest_pieces_numbered(uint32_t which);

// How many times a body written in C goes round a `while` between reading
// whether the host wants it to stop: `kest_native_asking`.
#define KEST_TURNS_ASKED 1024u

// `std.fdlibm`'s sine and cosine written again in C, the same operations in
// the same order on the same constants, for the two instructions above: what
// the library answers is what these answer, which `examples/determinism.kest`
// holds with the library itself run beside them.
double kest_fdlibm_sin(double value);
double kest_fdlibm_cos(double value);

// What each number an instruction carries is, which is what the verifier holds
// it to before anything runs: one of the body's slots or constants, one of the
// module's functions, doors or layouts, a jump that lands on an instruction,
// or a number the instruction uses as it is -- a width, an offset, a count --
// whose limits are the stack's and the layout's. A run is a count read with
// the operand before it: that many slots or constants from there. Written
// beside each name, one list, because the machine reading a number and the
// verifier knowing what it is are one fact.
typedef enum {
    KEST_OPERAND_NUMBER,
    KEST_OPERAND_SLOT,
    KEST_OPERAND_SLOT_RUN,
    KEST_OPERAND_CONSTANT,
    KEST_OPERAND_CONSTANT_RUN,
    KEST_OPERAND_FUNCTION,
    KEST_OPERAND_EXTERN,
    KEST_OPERAND_LAYOUT,
    KEST_OPERAND_FORWARD,
    KEST_OPERAND_BACKWARD,
} KestOperand;

// One row of the table of instructions, which is `value.c`'s: what it is
// called, its shape -- the low four bits of which are how many bytes it takes
// -- and what each number it carries is. The table is read here rather than
// asked through a call a field, because the verifier, the lowering and the
// proofs read a row for every instruction of every body, and a call each was
// a tenth of the verifier's time.
#define KEST_WEIGHS_WIDE 0x80u

typedef struct {
    const char *name;
    uint8_t shape;
    uint8_t is[5];
    // The most it does that no budget hears of from itself, where one is about
    // ten instructions of the processor. What it moves comes beside that: see
    // `kest_op_weight`.
    // With `KEST_WEIGHS_WIDE` where how many slots it moves is said by what it
    // carries; what has not moves a few.
    uint8_t weight;
} KestInstruction;
extern const KestInstruction *const kest_instructions;

// How many bytes the instruction at a byte is, which is how a walk of the code
// finds where the next one starts. One for a byte that is no instruction, so a
// walk over what the verifier has not yet read still ends. This is the only
// answer to the question, so no second one can say a jump is a different
// width.
static inline uint32_t kest_op_wide(uint8_t op) {
    return op <= KEST_OP_STOP ? (uint32_t)(kest_instructions[op].shape & 15u)
                              : 1u;
}

// What the processor answers exactly: a square root, and the whole number below
// a number and above it.
typedef enum {
    KEST_EXACT_ROOT,
    KEST_EXACT_FLOOR,
    KEST_EXACT_CEIL,
} KestExact;

double kest_exactly(uint16_t which, double value);

// How many slots an instruction may move in the step it takes anyway: 64, or 2
// under `KEST_TIGHT`, which makes a wide value of nearly every one so that any
// program asks whether the compiler says what each costs.
uint32_t kest_moved_freely(void);

// The number an instruction carries at a byte of a chunk, read the way the
// machine reads it.
static inline uint16_t kest_chunk_u16(const KestChunk *chunk, uint32_t offset) {
    return (uint16_t)(chunk->code[offset] | (chunk->code[offset + 1] << 8));
}

// What a step of a budget is worth. Every place in a body owes what the
// heaviest way to it weighs less what was paid on it, and no way may owe more:
// - a `weigh` pays a step for every so many slots it says;
// - a call pays one, and leaves a part of it for the body that is called, which
//   may owe no more than that where it returns. What is owed at the call is a
//   step at the most, so that frames that wait for each other owe little;
// - a jump back pays one, so a turn of a loop may weigh that much more than the
//   place it goes back to owes.
// So all that runs weighs no more than the steps paid for it, and what the last
// place owes. The compiler writes a `weigh` where a way would owe more, and the
// verifier refuses a body without it.
#define KEST_STEP_WEIGHS 70u
#define KEST_LEFT_TO_A_CALL 35u
// The most any place may owe, which is how long a program can go on once its
// budget is spent or a host has asked it to stop.
#define KEST_MOST_OWED 1000u
// How many slots a `weigh` says for one step.
#define KEST_WEIGHS_A_STEP 8u

// How many slots an instruction moves, and what it weighs: what its row says,
// and one for every two of those.
uint32_t kest_op_moves(const KestModule *module, const KestChunk *chunk,
                       uint32_t at);
static inline uint32_t kest_op_weight(const KestModule *module,
                                      const KestChunk *chunk, uint32_t at) {
    uint32_t weight = kest_instructions[chunk->code[at]].weight;
    if ((weight & KEST_WEIGHS_WIDE) == 0) {
        return weight;
    }
    uint32_t moved = kest_op_moves(module, chunk, at);
    // More than that has a `weigh` in front of it, which pays for it.
    return weight - KEST_WEIGHS_WIDE +
           (moved > kest_moved_freely() ? 0 : moved / 2);
}
// The most that may be owed with an instruction's own weight in it, where it is
// not a jump back.
static inline uint32_t kest_op_most_owed(uint8_t op) {
    return op == KEST_OP_RETURN ? KEST_LEFT_TO_A_CALL
           : op == KEST_OP_CALL || op == KEST_OP_CALL_VALUE ||
                   op == KEST_OP_CALL_HOST
               ? KEST_STEP_WEIGHS
               : KEST_MOST_OWED;
}

// What is still owed after an instruction that was come to owing `owed`, its
// own weight in it, where what follows it is not behind it. What is paid beyond
// that is not kept for later, so that a way never goes far without asking
// whether it is to stop.
static inline uint32_t kest_op_still_owed(const KestChunk *chunk, uint32_t at,
                                          uint32_t owed) {
    uint32_t paid = 0;
    switch ((KestOp)chunk->code[at]) {
    case KEST_OP_CALL:
    case KEST_OP_CALL_VALUE:
    case KEST_OP_CALL_HOST:
        paid = KEST_STEP_WEIGHS - KEST_LEFT_TO_A_CALL;
        break;
    case KEST_OP_WEIGH:
        paid = kest_chunk_u16(chunk, at + 1) / KEST_WEIGHS_A_STEP *
               KEST_STEP_WEIGHS;
        break;
    default:
        break;
    }
    return owed > paid ? owed - paid : 0;
}

// What an instruction is called. The list of them is `value.c`'s and this is
// the one way anything else asks it, which is what keeps a machine that says
// what it ran from holding a second copy of the names.
static inline const char *kest_op_name(uint8_t op) {
    return op <= KEST_OP_STOP ? kest_instructions[op].name : "?";
}

// Whether an instruction reaches the heap. The list is the machine's, read off
// the cases that call the allocator, and it is what makes a `no.alloc`
// promise a property of what runs rather than of what was read.
bool kest_op_allocates(uint8_t op);

// Takes the last instruction back, which the compiler does when a comparison
// turns out to be what a jump reads. `to` is where that instruction started.
// It takes back the byte, where the next instruction is expected and where the
// instruction came from: three things written together and taken back
// together, or every origin after a fused jump would name the instruction
// after the one it is for.
void kest_chunk_take_back(KestChunk *chunk, uint32_t to);
// That a value of the enum laid out at `layout` is finished being made by the
// instruction at `at`. False when there is no room for one more.
KEST_MUST_READ bool kest_chunk_made(KestModule *module, KestChunk *chunk,
                                    uint32_t at, uint16_t layout);

// Writes down that this body called a slot something. Quietly does nothing
// when there is no room: a name a debugger cannot show is not worth refusing a
// compile over.
bool kest_chunk_names(KestModule *module, KestChunk *chunk, const char *name,
                      uint16_t slot, uint16_t slots, uint8_t kind,
                      bool at_address);

// What this body called the slot, or NULL. The last name written for a slot is
// the one answered, because a body that reuses a slot after a scope ends gave
// it a second name and the second is the one in scope where the code is now.
// `at_address` may be NULL for a reader that does not care.
const char *kest_chunk_named(const KestChunk *chunk, uint16_t slot,
                             uint16_t *slots, uint8_t *kind, bool *at_address);

KEST_MUST_READ bool kest_chunk_emit(KestModule *module, KestChunk *chunk,
                                    uint8_t byte, uint32_t origin);
KEST_MUST_READ bool kest_chunk_emit_u16(KestModule *module, KestChunk *chunk,
                                        uint16_t value, uint32_t origin);
// Records a name the host must provide and returns where it sits in the list.
// Declaring the same one twice records it once.
KEST_MUST_READ int32_t kest_module_extern(KestModule *module, const char *name,
                                          KestSpan span,
                                          const KestSource *source,
                                          bool promises, bool deterministic);
// What the program expects the extern at `at` to take and give. The layouts
// are the caller's to work out, because working one out is the compiler's job
// and this file is where they are kept.
void kest_module_extern_shape(KestModule *module, uint32_t at, uint16_t *takes,
                              uint16_t count, uint16_t gives, bool gives_value);

// The layout of a type, built once and shared. Returns where it sits in the
// module's table.
KEST_MUST_READ int32_t kest_module_layout(KestModule *module,
                                          const KestType *type);

// Where a type already laid out sits, or -1 when it is not: the lookup above
// for a reader that may not add one.
int32_t kest_module_laid_out(const KestModule *module, const KestType *type);

// What a function or a function type promises, a bit each, so that a call
// through a value asks all three in one.
#define KEST_KEEPS_NO_ALLOC 1u
#define KEST_KEEPS_NO_HOST 2u
#define KEST_KEEPS_DETERMINISTIC 4u
#define KEST_KEEPS_ALL 7u
#define KEST_KEEPS_BITS 3u

// Gives every function its `called` and every function type the module lays
// out its `called_as`: one number for each way a call can be laid out, what
// each argument and the result are, with a function type inside any of them
// only a function, because a call through one asks again; and beside it what
// each promises. A function is entered through a value only as a type of its
// own number, so a number a host wrote or a run left cannot hand a body
// anything it does not take. Run once every body is emitted and before the
// module is proved; false when there was no room, which is said into
// nothing.
KEST_MUST_READ bool kest_module_type_calls(KestModule *module,
                                           KestArena *arena);
// Makes what a host's names are looked for in, once every body is emitted.
// False where there was no room, which is said into nothing, or where the
// build may not do so much work, which is said.
KEST_MUST_READ bool kest_module_index(KestModule *module, KestArena *arena,
                                      KestDiags *diags);
// How many types of a written name the program lays out, filling `layout` when
// there is exactly one. Nought is a name the program does not hold in an
// array, which is the same as one it cannot lend, and more than one is a name
// that needs the module written in front of it. A lend and a host asking what
// it will be lending ask this, so the two cannot come apart about either.
uint32_t kest_module_layout_of(const KestModule *module, const char *name,
                               const KestLaid **found, uint32_t room);
// The nearest name that can be lent to, or NULL when nothing is near enough.
// Only what the program holds in an array is offered, because a name it has
// and cannot lend is a suggestion that fails the same way.
const char *kest_module_nearest(const KestModule *module, const char *name);
// The name a host would have to write to get one type back, which is the one
// given when that means a single type and the whole of the other when it does
// not. NULL when nothing of that name can be asked for at all.
const char *kest_module_askable(const KestModule *module, const char *name);

// A value written the way a program writes one, read back out of a word: what
// a shell hands the command line and what a host hands over rather than laying
// out slots itself. Anything that is not a number, a truth or a piece of text
// cannot be written as a word, and saying so beats guessing.
//
// False when the word is not one of that type, and `why` is what to say about
// it -- a reason without the word or the type in front of it, so that a caller
// says where it came from in its own words.
KEST_MUST_READ bool kest_value_read(KestArena *arena, const char *text,
                                    const KestType *type, KestValue *into,
                                    const char **why);

// What a piece of a layout is called, which is the name a program writes for
// that type. Anything that is not one of them is said as such rather than read
// past the end of the list.
const char *kest_scalar_name(uint8_t kind);

// And what a reason there is no least is called, which the JSON, the words a
// listing prints and the machine refusing for want of stack are the same list
// of: a reason added to `KestReach` is caught here rather than printed as
// whatever the last one fell through to.
const char *kest_reach_name(KestReach reach);

// A whole number in decimal, signed or not, into a buffer of at least
// `KEST_WHOLE_ROOM` bytes, ended with a nought; answers how many characters it
// wrote before it. Written out rather than asked of `snprintf`, which reads a
// format every time and was a fifth of what making text out of numbers cost.
#define KEST_WHOLE_ROOM 24
int kest_write_whole(char *buffer, uint64_t bits, bool is_signed);

// How many values one body holds: an instruction names one by where it is
// among them, in two bytes. The compiler refuses a body that holds more, and
// a body is not written into another where the two would.
#define KEST_MOST_CONSTANTS 65536u

// How many enum types the values of one body are of: the verifier has a number
// for each, in nine bits of a slot. It refuses a body it needs more for, and a
// body is not written into another where the two would.
#define KEST_MOST_ENUMS 256u

// A run of values the chunk holds, kept together and in order because what
// reads them back is one copy, and shared with a run already there that is the
// same. One value is a run of one: there used to be a door for that as well,
// and two doors for one question are two answers the day either moves.
// Gives where the run starts.
uint32_t kest_chunk_constant_run(KestModule *module, KestChunk *chunk,
                                 const KestValue *values,
                                 const uint8_t *classes, uint32_t count);

// Prints every function as instructions, for seeing what the compiler emitted.
// The instructions, for a person. `entries` is a NULL-terminated list of the
// names whose own cost is worth printing beside the program's, which is the
// caller's to say: a library does not know which functions a host will call.
// False when there was no room to work out all of it, and then what was
// written has lines missing and is not to be shown.
KEST_MUST_READ bool kest_module_disassemble(const KestModule *module,
                                            const char *const *entries,
                                            FILE *out);
// The same thing for whatever is reading it rather than for a person: what is
// laid out, what the host must provide, and every function with its
// instructions as an offset, a name and the numbers after it. What the text
// form decorates -- the value behind a constant, where a jump lands -- is left
// as the numbers, because a reader that wanted prose would have asked for it.
// What one question about room answers, written as the fields of an object
// without the braces around them: the whole program when `only` is -1 and one
// function when it is not. Every part of this project that says this in JSON
// says it through here, so the shape a tool reads for a program and the shape
// it reads for a function are the same shape, nulls and all.
// False when there was no room to work the answer out, which it then says.
KEST_MUST_READ bool kest_module_needs_json(const KestModule *module,
                                           int32_t only, FILE *out);

// The same, as one object. `entries` is the names to answer about beside the
// program, and every one of them the program has is in the answer whether or
// not it differs -- a tool looks one up rather than reading a list.
// A number that moves when what the machine will run moves, and does not move
// when only where it was written does.
uint64_t kest_module_mark(const KestModule *module);

// That, and the text of every file a body of it was written in: what holds for
// whoever keeps places in those files as well as what they compile to.
uint64_t kest_module_text_mark(const KestModule *module);

// False as the text form is.
KEST_MUST_READ bool kest_module_disassemble_json(const KestModule *module,
                                                 const char *const *entries,
                                                 FILE *out);

// What the C this project's other backend writes reads of the machine's own
// memory directly: a run of elements, a standing call and where the calls
// stand. They are the library's, not a host's, so they may change in any
// release without moving `KEST_ABI_VERSION`. A generated file writes them out
// itself, from `KEST_SHAPES_TEXT` below, so the file and the library are the
// one list of fields; `KEST_NATIVE_SHAPES` holds a file to the build that wrote
// it, and `kest_native_at` refuses one written for any other.
//
// A read of one element was a call to `kest_elem_at`, and a call is a wall the
// host's compiler cannot see past: it cannot hoist the length out of a loop or
// keep the block in a register. With the shape in the file the fast path is
// four lines of C and the refusals are still the machine's. A call was a call
// to `kest_native_room`; writing its four fields in place took 28% of the
// instructions and 35% of the cycles off `bench/rules.kest`.
//
// In a run, `borrowed` says the host lent the block, so it is not the
// machine's to move and the run is not the machine's to grow, and `of` is the
// build's own idea of one element. In a call, `chunk` is the build's own idea
// of a function, `ip` is NULL for a call made from compiled code, which has no
// instructions to point at, and `said_at` is where in the source the call was
// made, which a compiled body knows and an instruction does not: nought means
// "work it out from `ip`". In the ledger, `calls` and `many` are the calls
// standing, `most` and `limit` how many there may be and how far the slots go,
// `reached` how far up the slots are live for the collector (a call raises it
// and nothing lowers it), and `chunks` the program's functions in the order a
// generated file names them.
#define KEST_RUN_FIELDS(F)                                                     \
    F(uint32_t, what)                                                          \
    F(uint32_t, length)                                                        \
    F(uint32_t, asked)                                                         \
    F(uint16_t, stride)                                                        \
    F(bool, borrowed)                                                          \
    F(uint8_t, made_in)                                                        \
    F(unsigned char *, bytes)                                                  \
    F(const void *, of)
#define KEST_CALL_FIELDS(F)                                                    \
    F(const void *, chunk)                                                     \
    F(const unsigned char *, ip)                                               \
    F(KestValue *, base)                                                       \
    F(uint32_t, said_at)
#define KEST_LEDGER_FIELDS(F)                                                  \
    F(KestCall *, calls)                                                       \
    F(uint32_t *, many)                                                        \
    F(uint32_t, most)                                                          \
    F(const KestValue *, limit)                                                \
    F(KestValue **, reached)                                                   \
    F(const void *const *, chunks)

#define KEST_FIELD(type, name) type name;
#define KEST_FIELD_C(type, name) "    " #type " " #name ";\n"
#define KEST_STRUCT_C(fields, name)                                            \
    "typedef struct {\n" fields(KEST_FIELD_C) "} " #name ";\n"
#define KEST_SPELLED(x) #x
#define KEST_SPELLED_AS(x) KEST_SPELLED(x)

typedef struct {
    KEST_RUN_FIELDS(KEST_FIELD)
} KestRun;

// What the first word of one says, for the test that says a handle is a run
// of elements rather than a world of them or a lend the host has taken back.
#define KEST_RUN_IS 0x4b415252u

typedef struct {
    KEST_CALL_FIELDS(KEST_FIELD)
} KestCall;

typedef struct {
    KEST_LEDGER_FIELDS(KEST_FIELD)
} KestLedger;

// The three above as C, for a generated file to write out.
#define KEST_RUN_IS_C "#define KEST_RUN_IS " KEST_SPELLED_AS(KEST_RUN_IS) "\n"
#define KEST_SHAPES_TEXT                                                       \
    KEST_STRUCT_C(KEST_RUN_FIELDS, KestRun)                                    \
    KEST_RUN_IS_C                                                              \
    KEST_STRUCT_C(KEST_CALL_FIELDS, KestCall)                                  \
    KEST_STRUCT_C(KEST_LEDGER_FIELDS, KestLedger)

// `std.fdlibm`'s sine and cosine, from `lib/std/fdlibm.kest` a line at a time:
// each expression here is the one written there, bracketed the way that one
// parses, because a sum taken in another order is another rounding. The
// library runs them and a generated file writes them out, so the two are one
// text: called across a file, a sine was a call the host's compiler could not
// see into, and a turn taking the sine and the cosine of one angle worked the
// angle out twice. Each part is handed to `F` on its own.
#define KEST_SINE_PARTS(F)                                                     \
    F(static inline uint64_t bits_of(double value) {                           \
        uint64_t bits;                                                         \
        memcpy(&bits, &value, sizeof bits);                                    \
        return bits;                                                           \
    })                                                                         \
    F(static inline double from_bits(uint64_t bits) {                          \
        double value;                                                          \
        memcpy(&value, &bits, sizeof value);                                   \
        return value;                                                          \
    })                                                                         \
    F(static inline uint32_t high_word(double value) {                         \
        return (uint32_t)(bits_of(value) >> 32);                               \
    })                                                                         \
    F(static inline double negated(double value) {                             \
        return from_bits(bits_of(value) ^ UINT64_C(0x8000000000000000));       \
    })                                                                         \
    F(static inline double sine_kernel(double x, double y, bool with_tail) {   \
        double s1 = from_bits(UINT64_C(0xBFC5555555555549));                   \
        double s2 = from_bits(UINT64_C(0x3F8111111110F8A6));                   \
        double s3 = from_bits(UINT64_C(0xBF2A01A019C161D5));                   \
        double s4 = from_bits(UINT64_C(0x3EC71DE357B1FE7D));                   \
        double s5 = from_bits(UINT64_C(0xBE5AE5E68A2B9CEB));                   \
        double s6 = from_bits(UINT64_C(0x3DE5D93A5ACFD57C));                   \
        double z = x * x;                                                      \
        double w = z * z;                                                      \
        double r = (s2 + z * (s3 + z * s4)) + (z * w) * (s5 + z * s6);         \
        double v = z * x;                                                      \
        if (!with_tail) {                                                      \
            return x + v * (s1 + z * r);                                       \
        }                                                                      \
        return x - (((z * (0.5 * y - v * r)) - y) - v * s1);                   \
    })                                                                         \
    F(static inline double cosine_kernel(double x, double y) {                 \
        double c1 = from_bits(UINT64_C(0x3FA555555555554C));                   \
        double c2 = from_bits(UINT64_C(0xBF56C16C16C15177));                   \
        double c3 = from_bits(UINT64_C(0x3EFA01A019CB1590));                   \
        double c4 = from_bits(UINT64_C(0xBE927E4F809C52AD));                   \
        double c5 = from_bits(UINT64_C(0x3E21EE9EBDB4B1C4));                   \
        double c6 = from_bits(UINT64_C(0xBDA8FAE9BE8838D4));                   \
        double z = x * x;                                                      \
        double w = z * z;                                                      \
        double r =                                                             \
            z * (c1 + z * (c2 + z * c3)) + (w * w) * (c4 + z * (c5 + z * c6)); \
        double hz = 0.5 * z;                                                   \
        double v = 1.0 - hz;                                                   \
        return v + (((1.0 - v) - hz) + (z * r - x * y));                       \
    })                                                                         \
    F(typedef struct {                                                         \
        double head;                                                           \
        double tail;                                                           \
        int32_t quarter;                                                       \
    } KestReduced;)                                                            \
    F(static inline KestReduced reduced(double x) {                            \
        double to_int = from_bits(UINT64_C(0x4338000000000000));               \
        double inv_pio2 = from_bits(UINT64_C(0x3FE45F306DC9C883));             \
        double pio2_1 = from_bits(UINT64_C(0x3FF921FB54400000));               \
        double pio2_2 = from_bits(UINT64_C(0x3DD0B4611A600000));               \
        double pio2_2t = from_bits(UINT64_C(0x3BA3198A2E037073));              \
        double pio2_3 = from_bits(UINT64_C(0x3BA3198A2E000000));               \
        double pio2_3t = from_bits(UINT64_C(0x397B839A252049C1));              \
        double turns = (x * inv_pio2 + to_int) - to_int;                       \
        int32_t quarter = (int32_t)((int64_t)turns & 3);                       \
        double t = x - turns * pio2_1;                                         \
        double w = turns * pio2_2;                                             \
        double r = t - w;                                                      \
        w = turns * pio2_2t - ((t - r) - w);                                   \
        t = r;                                                                 \
        w = turns * pio2_3;                                                    \
        r = t - w;                                                             \
        w = turns * pio2_3t - ((t - r) - w);                                   \
        KestReduced out;                                                       \
        out.head = r - w;                                                      \
        out.tail = (r - out.head) - w;                                         \
        out.quarter = quarter;                                                 \
        return out;                                                            \
    })                                                                         \
    F(static inline KestReduced far_reduced(double x) {                        \
        static const uint32_t two_over_pi[40] = {                              \
            0x00000000, 0x00000000, 0xA2F9836E, 0x4E441529, 0xFC2757D1,        \
            0xF534DDC0, 0xDB629599, 0x3C439041, 0xFE5163AB, 0xDEBBC561,        \
            0xB7246E3A, 0x424DD2E0, 0x06492EEA, 0x09D1921C, 0xFE1DEB1C,        \
            0xB129A73E, 0xE88235F5, 0x2EBB4484, 0xE99C7026, 0xB45F7E41,        \
            0x3991D639, 0x835339F4, 0x9C845F8B, 0xBDF9283B, 0x1FF897FF,        \
            0xDE05980F, 0xEF2F118B, 0x5A0A6D1F, 0x6D367ECF, 0x27CB09B7,        \
            0x4F463F66, 0x9E5FEA2D, 0x7527BAC7, 0xEBE5F17B, 0x3D0739F7,        \
            0x8A5292EA, 0x6BFB5FB1, 0x1F8D5D08, 0x56033046, 0xFC7B6BAB};       \
        uint64_t raw = bits_of(x);                                             \
        uint64_t whole =                                                       \
            (raw & UINT64_C(0xFFFFFFFFFFFFF)) | UINT64_C(0x10000000000000);    \
        uint64_t low = whole & 0xFFFFFFFFu;                                    \
        uint64_t high = whole >> 32;                                           \
        int32_t from = (int32_t)((raw >> 52) & 0x7ffu) - 1013;                 \
        uint64_t product[6];                                                   \
        uint64_t carry = 0;                                                    \
        uint64_t under = 0;                                                    \
        for (int32_t i = 0; i < 6; i++) {                                      \
            int32_t at = from + 32 * (5 - i);                                  \
            uint64_t two_words = ((uint64_t)two_over_pi[at >> 5] << 32) |      \
                                 two_over_pi[(at >> 5) + 1];                   \
            uint64_t word = (two_words >> (32 - (at & 31))) & 0xFFFFFFFFu;     \
            uint64_t one = word * low;                                         \
            uint64_t two = under * high;                                       \
            uint64_t sum = carry + (one & 0xFFFFFFFFu) + (two & 0xFFFFFFFFu);  \
            product[i] = sum & 0xFFFFFFFFu;                                    \
            carry = (sum >> 32) + (one >> 32) + (two >> 32);                   \
            under = word;                                                      \
        }                                                                      \
        int32_t quarter = (int32_t)(product[5] >> 30);                         \
        uint64_t part = product[5] & 0x3FFFFFFFu;                              \
        bool past = (part >> 29) == 1;                                         \
        uint64_t turn = 0;                                                     \
        if (past) {                                                            \
            quarter += 1;                                                      \
            part = 0x3FFFFFFFu - part;                                         \
            turn = 0xFFFFFFFFu;                                                \
        }                                                                      \
        double scale = from_bits(UINT64_C(0x3E10000000000000));                \
        double head = (double)part * scale;                                    \
        double tail = 0.0;                                                     \
        for (int32_t i = 1; i < 5; i++) {                                      \
            scale *= from_bits(UINT64_C(0x3DF0000000000000));                  \
            double more = (double)(product[5 - i] ^ turn) * scale;             \
            double sum = head + more;                                          \
            tail += more - (sum - head);                                       \
            head = sum;                                                        \
        }                                                                      \
        double sum = head + tail;                                              \
        tail -= sum - head;                                                    \
        head = sum;                                                            \
        double pio2 = from_bits(UINT64_C(0x3FF921FB54442D18));                 \
        double pio2_head = from_bits(UINT64_C(0x3FF921FB00000000));            \
        double pio2_rest = from_bits(UINT64_C(0x3E95110B46000000));            \
        double pio2_tail = from_bits(UINT64_C(0x3C91A62633145C07));            \
        double top = from_bits(bits_of(head) & UINT64_C(0xFFFFFFFF00000000));  \
        double rest = head - top;                                              \
        double first = top * pio2_head;                                        \
        double second = (rest * pio2_head + top * pio2_rest) +                 \
                        ((rest * pio2_rest + head * pio2_tail) + tail * pio2); \
        double angle = first + second;                                         \
        double over = (first - angle) + second;                                \
        if ((raw >> 63) == 1) {                                                \
            quarter = -quarter;                                                \
            past = !past;                                                      \
        }                                                                      \
        KestReduced out;                                                       \
        out.head = past ? negated(angle) : angle;                              \
        out.tail = past ? negated(over) : over;                                \
        out.quarter = quarter & 3;                                             \
        return out;                                                            \
    })
#define KEST_SINE_CODE(F)                                                      \
    F(static inline double sine_of(double value) {                             \
        uint32_t high = high_word(value) & 0x7fffffffu;                        \
        if (high <= 0x3fe921fbu) {                                             \
            if (high < 0x3e500000u) {                                          \
                return value;                                                  \
            }                                                                  \
            return sine_kernel(value, 0.0, false);                             \
        }                                                                      \
        if (high >= 0x7ff00000u) {                                             \
            return value - value;                                              \
        }                                                                      \
        KestReduced r =                                                        \
            high < 0x413921fbu ? reduced(value) : far_reduced(value);          \
        return r.quarter == 0   ? sine_kernel(r.head, r.tail, true)            \
               : r.quarter == 1 ? cosine_kernel(r.head, r.tail)                \
               : r.quarter == 2 ? negated(sine_kernel(r.head, r.tail, true))   \
                                : negated(cosine_kernel(r.head, r.tail));      \
    })
#define KEST_COSINE_CODE(F)                                                    \
    F(static inline double cosine_of(double value) {                           \
        uint32_t high = high_word(value) & 0x7fffffffu;                        \
        if (high <= 0x3fe921fbu) {                                             \
            if (high < 0x3e46a09eu) {                                          \
                return 1.0;                                                    \
            }                                                                  \
            return cosine_kernel(value, 0.0);                                  \
        }                                                                      \
        if (high >= 0x7ff00000u) {                                             \
            return value - value;                                              \
        }                                                                      \
        KestReduced r =                                                        \
            high < 0x413921fbu ? reduced(value) : far_reduced(value);          \
        return r.quarter == 0   ? cosine_kernel(r.head, r.tail)                \
               : r.quarter == 1 ? negated(sine_kernel(r.head, r.tail, true))   \
               : r.quarter == 2 ? negated(cosine_kernel(r.head, r.tail))       \
                                : sine_kernel(r.head, r.tail, true);           \
    })
// Whether arithmetic comes out as it is written. A compiler may be told to
// change it in ways that no file it compiles can see or undo: clang heeds no
// pragma under `-ffp-contract=fast`, and has no name for the single flags of
// the fast group. So the machine asks as it starts, and compiled C as it is
// bound: a product rounded before what is taken from it, a quotient of a number
// by itself, a sum in the order it is written, nought added to minus nought,
// whether what is past the largest number is endless, and less itself none, and
// whether half of a number under the smallest normal one is still something.
// That one is there for the compiler to work out itself, and the others are
// read where it cannot.
#define KEST_AS_WRITTEN_CODE(F)                                                \
    F(static bool as_written(void) {                                           \
        volatile double tenth = 0.1;                                           \
        volatile double many = 49.0;                                           \
        volatile double vast = 1e16;                                           \
        volatile double nought = -0.0;                                         \
        volatile double most = 1e300;                                          \
        double product = tenth * 10.0;                                         \
        double left = product - 1.0;                                           \
        double one = many / 49.0;                                              \
        double high = vast;                                                    \
        double low = (high + one) - high;                                      \
        double sum = nought + 0.0;                                             \
        uint64_t sign = 1;                                                     \
        memcpy(&sign, &sum, sizeof sign);                                      \
        double small = 1e-310;                                                 \
        double endless = most * most;                                          \
        double none = endless - endless;                                       \
        return left == 0.0 && one == 1.0 && low == 0.0 && sign == 0 &&         \
               endless == HUGE_VAL && none != none && small * 0.5 > 0.0;       \
    })
#define KEST_AS_CODE(...) __VA_ARGS__
#define KEST_AS_TEXT(...) #__VA_ARGS__ "\n"

// Which shapes of the three above, and of the doors in `vm.h` a generated file
// calls, a file was written for. It moves whenever any of them changes, and
// whenever where a file finds one of them does: the ledger is read as the
// first thing a machine holds.
#define KEST_NATIVE_SHAPES 5u

#endif
