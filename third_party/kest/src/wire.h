#ifndef KEST_WIRE_H
#define KEST_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "diag.h"
#include "mem.h"

// What the two protocols an editor speaks are made of: a message framed by
// its length, JSON read into a tree, and JSON written into a buffer. The
// language server and the debug adapter are two conversations in the same
// words, so the words are written once.

// A JSON value, which is what a client sends and what has to be read without
// a library. The tree is in an arena that is thrown away with the message, so
// nothing here frees anything.
typedef enum {
    KEST_JSON_NOTHING,
    KEST_JSON_FALSE,
    KEST_JSON_TRUE,
    KEST_JSON_NUMBER,
    KEST_JSON_TEXT,
    KEST_JSON_LIST,
    KEST_JSON_OBJECT,
} KestJsonKind;

typedef struct KestJson KestJson;

struct KestJson {
    KestJsonKind kind;
    double number;
    // Text, already unescaped, and how long it is: a message may carry a
    // nought inside a string and text that ended at one would be a document
    // cut in half.
    const char *text;
    size_t length;
    // Members for an object, elements for a list. An object keeps its names
    // beside its values in the same order they arrived.
    const char **names;
    size_t *name_lengths;
    KestJson **items;
    uint32_t count;
    uint32_t capacity;
};

// What reading a message into a tree came to. A client is told which of the
// two failures it was: one is about what it sent and the other is not.
typedef enum {
    KEST_WIRE_JSON,
    KEST_WIRE_NOT_JSON,
    KEST_WIRE_NO_ROOM,
    KEST_WIRE_TOO_DEEP,
} KestWireRead;

// How many objects and lists a message may hold one inside another. Reading
// one level is one frame of the stack, so a message nested without end ran
// the stack out; past this it is refused as one a server cannot read. What an
// editor or a debug adapter sends is a handful of levels deep.
#define KEST_WIRE_DEEPEST 64

// The value a message holds, into `value`, which is NULL unless the message
// was read. The tree is in `arena` and goes with it.
KestWireRead kest_wire_read(KestArena *arena, const char *bytes, size_t length,
                            KestJson **value);

// A member of an object by name, and a member of a member. NULL where there is
// none or where what was asked about is not an object.
const KestJson *kest_wire_member(const KestJson *object, const char *name);
const KestJson *kest_wire_down(const KestJson *object, const char *first,
                               const char *second);

// A value that is a whole number from 0 to UINT32_MAX, into `into`. False, with
// 0 in `into`, for anything else: none at all, text, a fraction, a negative or
// one too large. Converting a double that does not fit is undefined in C, and
// these are numbers a client chose, so nothing reads one as an integer but
// this.
bool kest_wire_count(const KestJson *json, uint32_t *into);

// What waiting for the next message came to. A message there was no memory to
// hold has been read past, so the stream is still in step, and it is said
// apart from the end because a client that sent a request is waiting for an
// answer to it.
typedef enum {
    KEST_WIRE_HELD,
    KEST_WIRE_ENDED,
    KEST_WIRE_UNHELD,
} KestWireNext;

// The next message on a stream, read by the length its header gives, into
// `body` with its length; the caller frees it. A header with no length is the
// end, because nothing after it can be framed.
KestWireNext kest_wire_next(FILE *in, char **body, size_t *length);

// A message written out framed by its length.
void kest_wire_send(FILE *out, const char *body, size_t length);

// A message and its length, which is how LSP frames one. Written into a buffer
// first because the header says how long the body is and a body written
// straight out cannot be measured afterwards. Grown by doubling and written to
// through three calls, because `open_memstream` is not in the standard this is
// held to and is not on every platform this builds for.
typedef struct {
    char *bytes;
    size_t used;
    size_t room;
    bool broke;
    // The place in a text that was written last, which the next is counted
    // from: a list of places in one file goes over the file once.
    const char *text;
    size_t at;
    uint32_t line;
} KestWireSaid;

void kest_wire_say(KestWireSaid *said, const char *text);
void kest_wire_char(KestWireSaid *said, char c);
void kest_wire_sayf(KestWireSaid *said, const char *format, ...)
    KEST_SAYS(2, 3);
// A piece of text as a JSON string, escaped; NULL is the empty one.
void kest_wire_escaped(KestWireSaid *out, const char *text, size_t length);
void kest_wire_text(KestWireSaid *out, const char *text);
// What was written, given back.
void kest_wire_let_go(KestWireSaid *said);

#endif
