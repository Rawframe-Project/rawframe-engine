#ifndef KEST_BUILD_H
#define KEST_BUILD_H

#include "check.h"
#include "compile.h"
#include "contract.h"
#include "emitc.h"
#include "loader.h"
#include "lower.h"
#include "vm.h"

// What each stage of compiling took, in whatever unit the clock a build was
// given counts in. Nought everywhere for a build that was given no clock,
// which is every build nobody asked about.
//
// What compiling cost in memory is a different question with different doors
// -- `kest_build_cost` and `kest_build_held` -- and the two never move
// together. Everything here is time.
typedef struct {
    // Every file the program names, found, read and parsed. Timed by whoever
    // opened the build, because the reading is what that call is and there is
    // nowhere to keep a clock before it.
    uint64_t reading;
    // Declarations, types, and what every name means.
    uint64_t naming;
    // Every function body checked against them.
    uint64_t bodies;
    // The cost promises proved.
    uint64_t promises;
    // The checked tree walked and written down as the resolved form, which is
    // what compiling is once the three stages below it are taken off.
    uint64_t writing;
    // Of all four of those, the share that went on copies of generic
    // functions: retyped, bound, and written out one per set of types they
    // were called with. It is a share rather than a stage of its own, because
    // a copy is a body and goes through what a body goes through.
    uint64_t copies;
    // The resolved form held to what a backend may read.
    uint64_t verifying;
    // The pass over it.
    uint64_t optimizing;
    // The resolved form written as bytecode.
    uint64_t lowering;
    // What was emitted, proved against what was declared.
    uint64_t finishing;
} KestSpent;

// A compiled program and everything it was compiled from. One arena holds all
// of it, so freeing the build frees the lot.
struct KestBuild {
    KestArena *arena;
    KestDiags diags;
    KestUnits units;
    KestProgram *program;
    KestModule module;
    // How much of what the build has said has been written out, so a host
    // asking twice is not told the same thing twice. The command line renders
    // the whole set itself and does not touch this.
    uint32_t reported;
    // And whether the one thing a run with no memory can say has been said.
    // It is not in the list -- making a list entry is what there was no room
    // for -- so what keeps it from being said twice is a bit of its own.
    bool starve_said;
    // While a report of it is being written.
    bool saying;
    bool compiled;
    // Whether the checker keeps where every name was written and what it
    // named. Set between opening a build and checking it, by whoever is going
    // to ask -- which is the language server and nothing else.
    bool index_names;
    // Whether what was read of each file is still there after compiling it.
    bool keeps_trees;
    // The one walk of the whole program, taken as the build is finished and
    // handed to everybody who asks, machines included.
    KestWalk walked;
    // What each function somebody asked about reaches of the host, kept for
    // whoever asks for the next of them, and whose names a host may hold.
    struct KestReachedBy *answered;
    // Whether the bodies are written as C as well as as bytecode, and what
    // came out. Said between opening a build and compiling it: the two
    // backends read one body each time one is made, and a body is let go
    // before the next is built.
    const struct KestCWriter *c_writer;
    const char *c_wrote;
    // Whether the C written carries every file the program was read from, so
    // that what is built from it needs none of them.
    bool carrying;
    // The clock, or NULL for a build nobody is weighing, and what each stage
    // took by it.
    uint64_t (*now)(void *);
    void *now_context;
    KestSpent spent;
};

// The stages, so the command line can stop between them and a host does not
// have to know there are any. `library` may be NULL for `lib/` beside the
// program.
//
// `room` is the most this build may ask the machine for, in bytes, and nought
// is as much as there is. A build with a ceiling is refused at the allocation
// that would cross it and says what it had taken and what it wanted, the way a
// program stopped by a heap ceiling does; a build without one asks until the
// machine has nothing left, which is what took a machine down eight times in a
// day.
KestBuild *kest_build_open(const char *library, char **paths, int count,
                           size_t room);

// The same with a ceiling on the work compiling may do, which nought leaves
// off. See `KestBuildOptions.work`.
KestBuild *kest_build_open_within(const char *library, char **paths, int count,
                                  size_t room, uint64_t work);

// The same with no ceiling, reading each of `over` in front of the disk where
// its path is asked for: a language server's unsaved buffers. Every file is
// read before this returns, so the texts are the caller's again then.
KestBuild *kest_build_open_over(const char *library, char **paths, int count,
                                const KestFile *over, uint32_t over_count);

// The name something lives under in the file that was named. A host does not
// need this -- `kest_entry` leaves the module off for it -- but the command
// line asks the program's own symbol table, which is registered qualified.
//
// Asked after the program is emitted, because it reads the module's own alias,
// which is the field `kest_entry` reads when it looks for the qualified form
// of a name a host wrote plainly. One field, so the two directions of one rule
// cannot come apart.
const char *kest_build_name(KestBuild *build, const char *name);
// Asks the next check to keep the index an editor reads. Nothing else wants
// it and it is a third again of what a finished build holds, so it is off.
void kest_build_index_names(KestBuild *build, bool keep);
// Asks the next emit to call every body where it is called rather than carry
// small ones to their calls, which is what a profile of calls wants.
void kest_build_calls_as_written(KestBuild *build);

// Asks the C this build writes to carry the program's files rather than read
// them, which is what a release binary is. Asked before the build emits.
void kest_build_carries_sources(KestBuild *build);
// The clock this build times its own stages with, and how long opening it
// took, which the caller timed because there was nowhere to keep a clock while
// it happened. The clock is the caller's for the reason `kest_clock` is the
// host's: this library is ISO C, which has no monotonic clock, and a duration
// belongs to the machine that ran rather than to the program.
//
// Given between opening a build and checking it. A build never given one
// weighs nothing and is not slowed by asking: every reading is through one
// door that answers nought for no clock.
void kest_build_clock(KestBuild *build, uint64_t (*now)(void *), void *context,
                      uint64_t reading);
// What each stage took, by that clock. Nought everywhere when there was none.
const KestSpent *kest_build_spent(const KestBuild *build);
// Asks the next compile to write the bodies as C beside the bytecode, which is
// what `kest emit --c` is. Nothing else changes: the same walk hands each body
// to both backends, so what the C says and what the machine runs came from one
// reading of the program.
//
// The backend is handed in by whoever asks for it rather than named here: a
// build that names it is a build every host links, and a host that never
// writes C carried eighty kilobytes of the writer for nothing. `emitc.h`'s
// four doors: the first three in that order, and the last in place of `done`
// for a build that stops before it.
typedef struct KestCWriter {
    KestEmitC *(*begin)(KestArena *arena, const KestModule *module);
    bool (*body)(void *writing, const KestIrBody *body);
    const char *(*done)(KestEmitC *writing, const char *entry, const char *from,
                        const KestFile *carried, uint32_t carried_count,
                        const char *library);
    void (*drop)(KestEmitC *writing);
} KestCWriter;
void kest_build_writes_c(KestBuild *build, const KestCWriter *writer);
// That C, or NULL for a build that was not asked or did not get that far. It
// is one translation unit, and every body this backend had no C for is named
// in it with the reason.
const char *kest_build_c(const KestBuild *build);
bool kest_build_check(KestBuild *build);
// Everything wrong with a program, for a command or an editor that runs none of
// it. A limit of a body, and a block that lets something out, are found while
// the body is written. The trees are kept, for what is asked of them next.
bool kest_build_check_bodies(KestBuild *build);
bool kest_build_emit(KestBuild *build);

#endif
