#ifndef KEST_DIAG_H
#define KEST_DIAG_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "kest.h"
#include "mem.h"

// A half-open byte range in a source file. A zero length means the diagnostic
// is about the file rather than about a place in it, and it renders without a
// source line or a caret.
typedef struct {
    uint32_t offset;
    uint32_t length;
} KestSpan;

typedef enum {
    KEST_SEVERITY_ERROR,
    KEST_SEVERITY_WARNING,
} KestSeverity;

typedef struct KestSource KestSource;

// A second place the diagnostic is about. A duplicate is about two
// declarations and a broken promise is about every call between the promise
// and the body that breaks it, and prose naming a line number is a worse way
// to say either.
typedef struct {
    KestSpan span;
    const KestSource *source;
    const char *label;
} KestNote;

typedef struct {
    KestSeverity severity;
    const char *code;
    const char *message;
    // The fix, when one is knowable. Rendered beside the caret.
    const char *suggestion;
    KestSpan span;
    // Which file the span is in. A program is more than one file, so a span
    // on its own does not say where it is.
    const KestSource *source;
    // Whether the room had already run out when this was worked out. A
    // compiler with none left goes on and says what a half-built program
    // suggests: a name nobody declared where a table could not be grown, a
    // type that cannot be told where a copy could not be made. Which of the
    // two it is cannot be known when it is said -- an arena that refuses once
    // may be coped with and the build finish, and then nothing was wrong -- so
    // it is marked here and read at the end, where whether the run starved is
    // known.
    bool after_the_room;
    KestNote notes[KEST_MOST_PLACES];
    uint8_t note_count;
    // Places there was no room to show. A diagnostic with more than
    // `KEST_MOST_PLACES` of them says how many it left out rather than stopping
    // where a reader would take it for the end of the list.
    uint32_t left_out;
    // How many more copies of a generic body had this wrong at the same place,
    // and the last of them that was counted.
    uint32_t more_copies;
    uint32_t counted_in;
    // Where it stood before the list was sorted, which `kest_diags_sort`
    // writes.
    uint32_t reported;
    // Whether it is said only because nothing was wanted of what it is about:
    // `none` has no type until something says what it is the absence of.
    bool unwanted;
    // Which ceiling it is about, counted from one, and nought for none.
    uint8_t ceiling;
    // The type it is about, where that is made while nothing is said.
    struct KestUnsaid *about;
} KestDiag;

// A source file, with its line offsets precomputed so a byte offset can be
// turned into a line and column without rescanning.
struct KestSource {
    const char *path;
    const char *text;
    size_t length;
    // A number that moves when the bytes move: FNV-1a over them, which is what
    // the language hashes text with. What it is for is a host asking whether
    // this is the same file it read before -- a size is not an answer to that,
    // because two edits that keep the length look the same.
    uint64_t mark;
    uint32_t *line_offsets;
    uint32_t line_count;
    // How many characters start before each block of the text, so that a column
    // far into a long line is found without reading the line up to it.
    uint32_t *characters;
};

// A collected run of diagnostics. Compilation never stops at the first error,
// so this holds everything one pass found.
typedef struct {
    KestArena *arena;
    KestDiag *items;
    uint32_t count;
    uint32_t capacity;
    uint32_t error_count;
    // Where the spans handed to kest_diags_add are, until it is set again.
    // Every stage works on one file at a time, so this is set once per file
    // rather than passed through every call that might report.
    const KestSource *source;
    bool muted;
    // How many errors were not kept because of that.
    uint32_t unheard;
    // The type that is being made while nothing is said, which what is said of
    // it is held for. NULL where none is.
    struct KestUnsaid *about;
    // Whether something could not be said for want of memory. A diagnostic is
    // written into the arena, so a run with none of it left records nothing,
    // says nothing, and answers with a count of nought -- which every caller
    // reads as nothing having gone wrong. One bit is what a run can still
    // record when it can record nothing else.
    bool starved;
    // The most a machine keeps of what nobody has asked for, and how many it
    // did not keep. Nought is everything, which is what compiling does: a
    // program with five hundred things wrong with it has five hundred things
    // wrong with it, and the run that found them ends. A machine does not end
    // -- a program refused every frame is refused every frame -- so what it
    // holds for a host that never asks is capped at the size the list is made
    // at, and what it did not keep is counted and said.
    uint32_t most;
    uint32_t not_said;
    // Whether the last thing offered was not kept. A suggestion and a note go
    // on the last one recorded, and one offered after a refusal that was not
    // kept would go on somebody else's.
    bool held_back;
    // And what it was trying to say when it ran out, written here rather than
    // in the arena it ran out of. A run stopped by a ceiling used to answer
    // `there was not enough memory to finish` -- true of the message it could
    // not write, and not what happened to the program. The code and the words
    // are the ones the stage was about to say, cut where they stop fitting,
    // because a sentence half said is more than no sentence at all. Empty
    // until something is lost.
    char last_code[8];
    char last_words[192];
    // How much compiling has done, and how much it was given to do: nought
    // given is no ceiling. Bytes bound what compiling holds and not how long
    // it takes, so this counts what it does -- a token read, a node made, an
    // expression checked, an instruction written, a step proved -- and stops
    // it at the same place on every machine.
    uint64_t work_done;
    uint64_t work_given;
    bool worked_out;
    // How many names that are not there were held to every one that is, to say
    // which was meant.
    uint32_t guesses;
} KestDiags;

// FNV-1a, which is the one arithmetic every mark in this compiler is made of:
// a file's own, a program's, and what the machine does for `hash` over text.
// Written once rather than four times, because four copies of one arithmetic
// are four numbers that agree until somebody changes one of them.
//
// `KEST_MARK_START` is where a fold begins, `kest_mark_bytes` folds a run of
// them and `kest_mark_number` folds a number low byte first, whatever order
// this machine keeps its bytes in.
#define KEST_MARK_START 0xcbf29ce484222325ULL

uint64_t kest_mark_bytes(uint64_t mark, const void *bytes, size_t length);
uint64_t kest_mark_number(uint64_t mark, uint64_t value, unsigned bytes);

KEST_MUST_READ bool kest_source_init(KestSource *source, KestArena *arena,
                                     const char *path, const char *text,
                                     size_t length);

// Line and column are one-based. Column counts characters rather than bytes,
// so a caret lands under the right glyph in a UTF-8 identifier.
// How many mistakes apart two words are, counting a swap of two letters as
// one, and giving up as soon as they are further apart than `limit`. Every
// suggestion in this compiler is measured with it, from the parser to the
// machine, which is why it lives here with the diagnostics rather than beside
// one of them.
uint32_t kest_word_distance(const char *a, size_t a_len, const char *b,
                            size_t b_len, uint32_t limit);

// Whether a name this compiler holds is the same word as a run of bytes a
// file was written with. The two sides are spelled differently because they
// come from different places: a name the compiler knows ends at a nought, and
// a word a program wrote is an offset and a length into the source with no
// terminator anywhere near it. Asking the question is what everything from the
// lexer to the machine does with those two once it has them.
//
// Byte by byte rather than a length and then the bytes, and written here so it
// is folded into whoever asks: nearly every question asked of this is a no,
// a no is nearly always the first byte, and measuring the whole of a name and
// then making a call were most of the cost of asking.
static inline bool kest_word_same(const char *word, const char *bytes,
                                  size_t length) {
    for (size_t i = 0; i < length; i++) {
        if (word[i] == '\0' || word[i] != bytes[i]) {
            return false;
        }
    }
    return word[length] == '\0';
}

void kest_source_locate(const KestSource *source, uint32_t offset,
                        uint32_t *line, uint32_t *column);

// Where a span begins in the file it was cut from. A span is an offset and a
// length into one source, so the text is not a copy and is not terminated at
// the span's end: every caller already knows the length and reads that many
// bytes. Four stages worked this out for themselves before this was written,
// which is four places that would have had to be found again had a span ever
// started counting from somewhere else.
const char *kest_span_text(const KestSource *source, KestSpan span);

void kest_diags_init(KestDiags *diags, KestArena *arena);

// Says which file the spans of the diagnostics reported next are in.
void kest_diags_in(KestDiags *diags, const KestSource *source);

// Stops anything being recorded, for a pass whose purpose is to find out
// rather than to report. Reporting the same thing twice is worse than not
// reporting it once. Answers whether it was stopped already, which is what the
// caller hands back when it is done: one pass runs inside another.
bool kest_diags_mute(KestDiags *diags, bool muted);

// What a list holds, by where each is said, how many copies were asked, and
// where what the bodies themselves were refused for ends.
typedef struct {
    uint32_t *at;
    uint32_t room;
    uint32_t upto;
    uint32_t copies;
    uint32_t bodies;
} KestSpoken;

// Takes out what one copy of a generic body said, from `from` on, where one
// before it was refused at the same place with the same code, and counts the
// copy there. The words may differ, since they name the types of the copy.
// `said` begins empty and is handed in again for the next copy.
void kest_diags_once(KestDiags *diags, KestSpoken *said, uint32_t from);

// Says of what a copy was the first to be refused for how many more copies
// were, in the note that names it, which is its last. What is wrong in the body
// itself is wrong in each of them.
void kest_diags_say_copies(KestDiags *diags, const KestSpoken *said);

// Says of the last one that it is there only because nothing was wanted.
void kest_diags_unwanted(KestDiags *diags);

// Takes out everything of that kind from `from` on, where something else was
// said: `otherwise`, or an error among them of another kind. Where nothing was,
// they stay, because a refusal nobody is told of is worse than either.
void kest_diags_drop_unwanted(KestDiags *diags, uint32_t from, bool otherwise);

// What the words a message is written in say about the numbers put in them.
// A `%u` handed an `i64` prints a number nobody wrote, and it is the one kind
// of wrongness a message can have that reading it does not show: the message
// is a sentence either way. The compilers this is built with can say so, and
// what they say is an error like any other; a compiler that cannot is one this
// project is not built with.
#if KEST_GNU_C
#define KEST_SAYS(words, first) __attribute__((format(printf, words, first)))
#else
#define KEST_SAYS(words, first)
#endif

// Writes what `format` makes into `out`, which holds `room` bytes, starting at
// `at`, and answers where the text now ends. It never ends past the last byte,
// which stays a nought: a run of these into a buffer that was measured too
// small is a shorter text rather than a write past the end, and an `at` that
// came back from one is always a place inside `out`. A text that is cut ends
// where a whole UTF-8 character does, with noughts after it, and is answered
// as ending at the last byte, so a list being written stops there.
size_t kest_put(char *out, size_t room, size_t at, const char *format, ...)
    KEST_SAYS(4, 5);

// Formats and records a diagnostic. The message is copied into the arena and
// is as long as it is: a caller that wrote it into a buffer of its own first
// would cut it off in the middle of a name.
void kest_diags_add(KestDiags *diags, KestSeverity severity, const char *code,
                    KestSpan span, const char *format, ...) KEST_SAYS(5, 6);

// The same for a caller that has a `va_list` rather than arguments, which is
// every wrapper this compiler writes around these.
void kest_diags_addv(KestDiags *diags, KestSeverity severity, const char *code,
                     KestSpan span, const char *format, va_list args);
void kest_diags_suggestv(KestDiags *diags, const char *format, va_list args);

// Attaches a fix to the most recent diagnostic. Does nothing when there is
// none, so a caller need not check.
// What every fault in this compiler ends with. A fault is what this project
// got wrong rather than what a program did, and a reader who cannot tell the
// two apart goes looking in their own file: the sentence that says which is
// worth being one sentence, in one place, whichever half of the compiler
// noticed. `why` is what was expected, without a full stop.
void kest_diags_fault(KestDiags *diags, const char *why);

// And what the halves of this compiler say when one of them meets what the
// other allowed: the same refusal in the same words, said in one place because
// there are three of them now -- the walk that writes a body, the backend that
// reads one, and the proof over what was emitted. `what` is what was found,
// without a full stop and without the clause that follows it.
void kest_diags_disagree(KestDiags *diags, KestSpan span, const char *what, ...)
    KEST_SAYS(3, 4);

void kest_diags_suggest(KestDiags *diags, const char *format, ...)
    KEST_SAYS(2, 3);

// Adds a second place to the most recent diagnostic, in the file given, or in
// the current one when that is NULL. Does nothing when there is no diagnostic
// or no room, so a caller need not check.
void kest_diags_note(KestDiags *diags, const KestSource *source, KestSpan span,
                     const char *format, ...) KEST_SAYS(4, 5);

// The same, to one further back. What is said about a copy of a generic is
// said about everything that copy's body reported, and a body reports more
// than one thing.
// A note on one further back takes the last place rather than being the one
// thing left out. What reaches back to a diagnostic that is already finished is
// a sentence about the whole of it -- which copy of a generic a body's
// sentences are about is not the ninth thing a reader wants, it is what the
// other eight are about -- and nothing reaches back to add one more place. The
// note it displaces is counted, the same as one that never fitted.
void kest_diags_note_at(KestDiags *diags, uint32_t which,
                        const KestSource *source, KestSpan span,
                        const char *format, ...) KEST_SAYS(5, 6);

// The one thing a run with no memory can say. The library records it as a bit
// and writes it out when it reports; the command line says it directly for the
// memory it wanted for itself, before there is a build to record anything in.
// One code and one sentence, because it is one thing that happened. The code
// is in the range a machine and a command line report in: what ran out is the
// machine this is running on rather than anything in the program.
#define KEST_STARVED_CODE "K0639"
#define KEST_STARVED_SAYS                                                      \
    "there was not enough memory to finish, or to say more about it"

// And the same run stopped by a ceiling rather than by the machine. The bit
// recorded is the one above -- running out is running out -- and what is said
// about it is not: a ceiling is a number somebody chose and can choose again,
// and a machine with nothing left is an afternoon spent somewhere else. The
// numbers go with it for the reason the heap's own do, which is that a run
// that missed by eight bytes and one that missed by a gigabyte read alike
// otherwise.
#define KEST_CRAMPED_CODE "K0658"
#define KEST_CRAMPED_SAYS                                                      \
    "this has taken %zu of the %zu bytes it was given, and wanted %zu more"
// And the same ceiling met before there is anywhere to write a diagnostic
// down, which is a build that could not be opened at all. Two doors reach it --
// the command line and the one a host compiles through -- and a sentence
// written in two places is a sentence that comes apart.
#define KEST_CRAMPED_START                                                     \
    "this was given %zu bytes, which is not enough to begin reading a program"

// And the same run stopped by how much it was given to do rather than by how
// much memory.
#define KEST_WORKED_CODE "K0666"
#define KEST_WORKED_SAYS                                                       \
    "compiling this took all %llu units of work it was given"

// Counts `units` of what compiling does, and answers false once a ceiling on it
// is passed -- having said so, and having taken the room of every stage after
// it, so every stage stops the way it stops when memory runs out. A run with
// no ceiling counts and never stops.
bool kest_diags_worked_out(KestDiags *diags);
static inline bool kest_diags_work(KestDiags *diags, uint64_t units) {
    if (diags == NULL) {
        return true;
    }
    diags->work_done += units;
    if (diags->work_given == 0 || diags->work_done <= diags->work_given) {
        return true;
    }
    return kest_diags_worked_out(diags);
}

// The same for looking through a list, `steps` names or types of it, which is
// less than a unit each. What is looked up in a table takes a step or two and
// counts nothing.
static inline bool kest_diags_looked(KestDiags *diags, uint32_t steps) {
    return steps < 8 || kest_diags_work(diags, steps / 8);
}

// The same a step at a time, and whether to take it, for the condition of a
// loop: one whose steps go over something themselves has to end where the work
// does, and with this it cannot count without asking. `steps` is nought before
// the first. One that only compares may count what it went over once it is
// done.
static inline bool kest_diags_step(KestDiags *diags, uint32_t *steps) {
    if (diags == NULL) {
        return true;
    }
    return ++*steps % 8 == 0 ? kest_diags_work(diags, 1) : !diags->worked_out;
}

// And for going over the slots of a value or a frame, each of which is far less
// than that. A narrow one is part of what the instruction itself counts.
static inline bool kest_diags_slots(KestDiags *diags, uint32_t slots) {
    return slots < 32 || kest_diags_work(diags, slots / 32);
}

// And for the letters of a name that is looked up, each of which is gone over.
// One of a usual length is part of what naming something counts.
static inline bool kest_diags_letters(KestDiags *diags, size_t letters) {
    return letters < 64 || kest_diags_work(diags, letters / 64);
}

// Whether what was meant by a name that is not there is to be looked for among
// `names` that are, which is counted as work. Not past the first so many of
// them: a file with that many wrong names in it is told of each, and what they
// may have been takes longer than all the rest.
#define KEST_MOST_GUESSES 64
static inline bool kest_diags_guesses(KestDiags *diags, uint32_t names) {
    if (diags == NULL || diags->guesses == KEST_MOST_GUESSES) {
        return diags == NULL;
    }
    diags->guesses++;
    return kest_diags_work(diags, names);
}

// Says that something could not be said for want of memory, which is the one
// thing this can record without any. It counts as an error, because what a
// caller does with the count is decide whether anything went wrong, and what
// went wrong here is that the machine this is running on has no more room.
void kest_diags_starve(KestDiags *diags);

// Takes back what was said since there were `count` of them and `errors`
// mistakes among those, for a form of the program that is not kept, and is
// asked only of a run that had not run out by then. That it ran out in the form
// stays said: with it taken back, a build that stopped half way answered as
// though it had compiled.
void kest_diags_take_back(KestDiags *diags, uint32_t count, uint32_t errors);

// Says again what was taken back, as it was said then.
void kest_diags_say_again(KestDiags *diags, const KestDiag *held);

// Says of the last one that it is about a ceiling, and which, so that it is
// said once wherever it is said.
void kest_diags_past(KestDiags *diags, uint8_t ceiling);

// A file that is nobody's, for what is said to be read back: `tmpfile`, and
// nothing where WebAssembly's system interface has none. Every caller says
// what it cannot do without one.
FILE *kest_scratch_file(void);

// Where a report goes, a piece at a time: a file, a function of the host's, or
// nowhere where both are NULL.
typedef struct {
    KestWrite write;
    void *own;
    FILE *file;
    size_t used;
    char held[512];
} KestOut;

// Makes one ready and hands it back. `write` goes before `file`.
KestOut *kest_out_begin(KestOut *out, FILE *file, KestWrite write, void *own);

// Hands over what is still held.
void kest_out_end(KestOut *out);

void kest_out_text(KestOut *out, const char *text);

// Everything a list holds, in one of the two forms, and the end of `out`.
void kest_diags_out(const KestDiags *diags, KestOut *out, KestForm form);

// The same as `kest_diags_say_one`, and the end of `out`.
void kest_diags_say_out(KestOut *out, KestForm form, const char *code,
                        const char *message);

// The one at `which` of what a report from `from` on would say, `starving`
// where it would say that memory ran out, whose sentence goes into `room`.
// False past the last.
bool kest_diags_said(const KestDiags *diags, uint32_t from, bool starving,
                     uint32_t which, char *room, size_t space, KestSaid *said);

// One diagnostic from something that has no arena to make one in: a build that
// could not be opened at all, which is the only way to be here. The words are
// the ones every other diagnostic is written with because they are written
// beside them, so a name that changes in the writer changes in this too.
void kest_diags_say_one(FILE *out, bool as_json, const char *code,
                        const char *message);

// Adds everything one run holds to the end of another, for a caller that wants
// one sorted set out of two. Both have to be on the same arena, because what a
// diagnostic points at is not copied again.
void kest_diags_absorb(KestDiags *into, const KestDiags *from);

// Orders diagnostics by where they are in the file. Stages find problems in
// the order that suits the stage, and a reader scans in the order of the text.
void kest_diags_sort(KestDiags *diags);

// Renders for a person: severity, code, location, the source line, a caret
// under the span, and the suggestion.
void kest_diags_render(const KestDiags *diags, FILE *out);

// Whether a diagnostic is said: a run that ran out says what it worked out
// while it still had room and nothing after, as both renderings do.
bool kest_diags_worth_saying(const KestDiags *diags, const KestDiag *one);

// What a run that ran out says about it, as both renderings say it: the code
// in `code` and the sentence, written into `room` where it carries numbers.
// NULL when it did not run out. For a client that is not a stream -- the
// language server -- which would otherwise have only the list, and running out
// is a bit beside the list rather than an item in it.
const char *kest_diags_starved_words(const KestDiags *diags, const char **code,
                                     char *room, size_t space);

// How many of the `length` bytes at `bytes` to take next, and in `whole`
// whether they are one UTF-8 character. When they are not, they are the
// longest start of one that is not cut by a byte no character has there, the
// maximal subpart the Unicode Standard (chapter 3, U+FFFD substitution) and
// WHATWG's decoder replace with one U+FFFD: `F0 9F 98 41` is one U+FFFD and
// then `A`, and a byte that starts nothing is one U+FFFD on its own. Nought
// only for no bytes.
size_t kest_utf8_width(const char *bytes, size_t length, bool *whole);

// Writes a string the way JSON spells one, quotes and escapes and all. Three
// files compose JSON and the string is the part that has to be right, so there
// is one of these rather than one each. JSON is UTF-8, so what is not a
// character is written as U+FFFD, one for each maximal subpart
// `kest_utf8_width` finds: a file name is any bytes, and one written raw was an
// answer no reader could decode.
void kest_json_text(const char *text, FILE *out);

// The same for `length` bytes where they stand, for a piece of a file: what
// is written needs no copy ended with a nought, so it needs no memory.
void kest_json_bytes(const char *text, size_t length, FILE *out);

// The same as JSON, for tooling and for models repairing their own output,
// without the object around it: something else is going in beside it.
void kest_diags_write_json(const KestDiags *diags, FILE *out);

#endif
