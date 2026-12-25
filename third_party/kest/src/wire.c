#include "wire.h"

#include "real.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *at;
    const char *end;
    KestArena *arena;
    bool broke;
    // Broken by having no room rather than by what was sent, which is a
    // different thing to tell the client.
    bool starved;
    // How many objects and lists are open around where this is, and whether
    // one more was refused for being past the deepest.
    uint32_t depth;
    bool too_deep;
} Reading;

static KestJson *read_value(Reading *reading);

static void skip_space(Reading *reading) {
    while (reading->at < reading->end &&
           (*reading->at == ' ' || *reading->at == '\t' ||
            *reading->at == '\n' || *reading->at == '\r')) {
        reading->at++;
    }
}

static KestJson *made(Reading *reading, KestJsonKind kind) {
    KestJson *one = KEST_ARENA_ARRAY(reading->arena, KestJson, 1);
    if (one == NULL) {
        reading->broke = true;
        reading->starved = true;
        return NULL;
    }
    memset(one, 0, sizeof(*one));
    one->kind = kind;
    return one;
}

static bool room_for_one(Reading *reading, KestJson *held) {
    if (held->count < held->capacity) {
        return true;
    }
    uint32_t grown = held->capacity == 0 ? 8 : held->capacity * 2;
    KestJson **items = KEST_ARENA_ARRAY(reading->arena, KestJson *, grown);
    const char **names = KEST_ARENA_ARRAY(reading->arena, const char *, grown);
    size_t *lengths = KEST_ARENA_ARRAY(reading->arena, size_t, grown);
    if (items == NULL || names == NULL || lengths == NULL) {
        reading->broke = true;
        reading->starved = true;
        return false;
    }
    for (uint32_t i = 0; i < held->count; i++) {
        items[i] = held->items[i];
        names[i] = held->names == NULL ? NULL : held->names[i];
        lengths[i] = held->name_lengths == NULL ? 0 : held->name_lengths[i];
    }
    held->items = items;
    held->names = names;
    held->name_lengths = lengths;
    held->capacity = grown;
    return true;
}

// A codepoint written out as UTF-8, which is what `\u` in a message means and
// what the rest of this compiler reads.
static size_t put_utf8(char *out, uint32_t code) {
    if (code < 0x80) {
        out[0] = (char)code;
        return 1;
    }
    if (code < 0x800) {
        out[0] = (char)(0xc0 | (code >> 6));
        out[1] = (char)(0x80 | (code & 0x3f));
        return 2;
    }
    if (code < 0x10000) {
        out[0] = (char)(0xe0 | (code >> 12));
        out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
        out[2] = (char)(0x80 | (code & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (code >> 18));
    out[1] = (char)(0x80 | ((code >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((code >> 6) & 0x3f));
    out[3] = (char)(0x80 | (code & 0x3f));
    return 4;
}

static uint32_t hex_of(const char *at) {
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) {
        char c = at[i];
        value <<= 4;
        if (c >= '0' && c <= '9') {
            value |= (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            value |= (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            value |= (uint32_t)(c - 'A' + 10);
        }
    }
    return value;
}

static KestJson *read_text(Reading *reading) {
    reading->at++;
    const char *from = reading->at;
    size_t most = (size_t)(reading->end - from) + 1;
    char *out = kest_arena_alloc(reading->arena, most, 1);
    if (out == NULL) {
        reading->broke = true;
        reading->starved = true;
        return NULL;
    }
    size_t used = 0;
    while (reading->at < reading->end && *reading->at != '"') {
        if (*reading->at != '\\') {
            out[used++] = *reading->at++;
            continue;
        }
        reading->at++;
        if (reading->at >= reading->end) {
            break;
        }
        char what = *reading->at++;
        switch (what) {
        case 'n':
            out[used++] = '\n';
            break;
        case 't':
            out[used++] = '\t';
            break;
        case 'r':
            out[used++] = '\r';
            break;
        case 'b':
            out[used++] = '\b';
            break;
        case 'f':
            out[used++] = '\f';
            break;
        case 'u': {
            if (reading->end - reading->at < 4) {
                reading->broke = true;
                return NULL;
            }
            uint32_t code = hex_of(reading->at);
            reading->at += 4;
            // A pair of halves is one character. A client writes anything past
            // the first sixty-five thousand as two, so reading the first on
            // its own would put half a character in a file.
            if (code >= 0xd800 && code <= 0xdbff &&
                reading->end - reading->at >= 6 && reading->at[0] == '\\' &&
                reading->at[1] == 'u') {
                uint32_t low = hex_of(reading->at + 2);
                if (low >= 0xdc00 && low <= 0xdfff) {
                    code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                    reading->at += 6;
                }
            }
            // And a half with no other half is no character, which UTF-8 has
            // no bytes for: what it would take are three bytes the lexer says
            // start nothing. An editor saving the same buffer writes U+FFFD in
            // its place, so that is what is read, and the buffer is the
            // program `kest check` reads from the file.
            if (code >= 0xd800 && code <= 0xdfff) {
                code = 0xfffd;
            }
            used += put_utf8(out + used, code);
            break;
        }
        default:
            out[used++] = what;
            break;
        }
    }
    if (reading->at < reading->end) {
        reading->at++;
    }
    out[used] = '\0';
    KestJson *one = made(reading, KEST_JSON_TEXT);
    if (one == NULL) {
        return NULL;
    }
    one->text = out;
    one->length = used;
    return one;
}

static KestJson *read_any(Reading *reading);

// One level of nesting is one frame of the stack, because the members of an
// object or a list are read by coming back here. So the levels are counted and
// refused past the deepest, rather than left to run the stack out, which no
// amount of memory would stop.
static KestJson *read_value(Reading *reading) {
    skip_space(reading);
    bool opens = reading->at < reading->end &&
                 (*reading->at == '{' || *reading->at == '[');
    if (opens && reading->depth >= KEST_WIRE_DEEPEST) {
        reading->too_deep = true;
        reading->broke = true;
        return NULL;
    }
    reading->depth += opens ? 1u : 0u;
    KestJson *value = read_any(reading);
    reading->depth -= opens ? 1u : 0u;
    return value;
}

// Whether `word` is spelt at the front of what is left, and past it if so.
static bool spelt(Reading *reading, const char *word) {
    size_t length = strlen(word);
    if ((size_t)(reading->end - reading->at) < length ||
        memcmp(reading->at, word, length) != 0) {
        return false;
    }
    reading->at += length;
    return true;
}

static const char *digits_from(const char *at, const char *end) {
    while (at < end && *at >= '0' && *at <= '9') {
        at++;
    }
    return at;
}

// Where a number JSON writes ends, or NULL where none starts: a minus, a
// nought or digits not starting with one, then a point and digits, then an
// `e` with a sign and digits, the last two each if there at all.
static const char *number_end(const char *at, const char *end) {
    if (at < end && *at == '-') {
        at++;
    }
    if (at < end && *at == '0') {
        at++;
    } else if (at < end && *at >= '1' && *at <= '9') {
        at = digits_from(at, end);
    } else {
        return NULL;
    }
    if (at < end && *at == '.') {
        const char *fraction = digits_from(at + 1, end);
        if (fraction == at + 1) {
            return NULL;
        }
        at = fraction;
    }
    if (at < end && (*at == 'e' || *at == 'E')) {
        at++;
        if (at < end && (*at == '+' || *at == '-')) {
            at++;
        }
        const char *exponent = digits_from(at, end);
        if (exponent == at) {
            return NULL;
        }
        at = exponent;
    }
    return at;
}

static KestJson *read_any(Reading *reading) {
    skip_space(reading);
    if (reading->at >= reading->end || reading->broke) {
        reading->broke = true;
        return NULL;
    }
    char c = *reading->at;
    if (c == '"') {
        return read_text(reading);
    }
    if (c == '{' || c == '[') {
        bool object = c == '{';
        char closing = object ? '}' : ']';
        reading->at++;
        KestJson *held =
            made(reading, object ? KEST_JSON_OBJECT : KEST_JSON_LIST);
        if (held == NULL) {
            return NULL;
        }
        skip_space(reading);
        if (reading->at < reading->end && *reading->at == closing) {
            reading->at++;
            return held;
        }
        while (reading->at < reading->end && !reading->broke) {
            const char *name = NULL;
            size_t name_length = 0;
            if (object) {
                skip_space(reading);
                KestJson *key = read_value(reading);
                if (key == NULL || key->kind != KEST_JSON_TEXT) {
                    reading->broke = true;
                    return NULL;
                }
                name = key->text;
                name_length = key->length;
                skip_space(reading);
                if (reading->at >= reading->end || *reading->at != ':') {
                    reading->broke = true;
                    return NULL;
                }
                reading->at++;
            }
            KestJson *value = read_value(reading);
            if (value == NULL || !room_for_one(reading, held)) {
                reading->broke = true;
                return NULL;
            }
            held->names[held->count] = name;
            held->name_lengths[held->count] = name_length;
            held->items[held->count] = value;
            held->count++;
            skip_space(reading);
            if (reading->at < reading->end && *reading->at == ',') {
                reading->at++;
                continue;
            }
            if (reading->at < reading->end && *reading->at == closing) {
                reading->at++;
                return held;
            }
            reading->broke = true;
            return NULL;
        }
        reading->broke = true;
        return NULL;
    }
    // The words spelt out, where the first letter and a length used to be
    // enough: `txyz` was read as `true`.
    if (spelt(reading, "true")) {
        return made(reading, KEST_JSON_TRUE);
    }
    if (spelt(reading, "false")) {
        return made(reading, KEST_JSON_FALSE);
    }
    if (spelt(reading, "null")) {
        return made(reading, KEST_JSON_NOTHING);
    }
    // A number as JSON writes one and nothing else C reads as one: `inf`,
    // `NaN`, `0x10` and `+1` were numbers, and so was `1e400`, as infinity.
    // A reply writes an id back as the number it was, and infinity written
    // back is not JSON, so the client never had its answer.
    const char *stop = number_end(reading->at, reading->end);
    double value = stop == NULL
                       ? 0.0
                       : kest_real_read_within(
                             reading->at, (size_t)(stop - reading->at), false);
    if (stop == NULL || !isfinite(value)) {
        reading->broke = true;
        return NULL;
    }
    reading->at = stop;
    KestJson *one = made(reading, KEST_JSON_NUMBER);
    if (one == NULL) {
        return NULL;
    }
    one->number = value;
    return one;
}

const KestJson *kest_wire_member(const KestJson *object, const char *name) {
    if (object == NULL || object->kind != KEST_JSON_OBJECT) {
        return NULL;
    }
    size_t length = strlen(name);
    for (uint32_t i = 0; i < object->count; i++) {
        if (object->name_lengths[i] == length &&
            memcmp(object->names[i], name, length) == 0) {
            return object->items[i];
        }
    }
    return NULL;
}

const KestJson *kest_wire_down(const KestJson *object, const char *first,
                               const char *second) {
    return kest_wire_member(kest_wire_member(object, first), second);
}

KestWireRead kest_wire_read(KestArena *arena, const char *bytes, size_t length,
                            KestJson **value) {
    Reading reading = {bytes, bytes + length, arena, false, false, 0, false};
    KestJson *message = read_value(&reading);
    *value = reading.broke ? NULL : message;
    if (reading.starved) {
        return KEST_WIRE_NO_ROOM;
    }
    if (reading.too_deep) {
        return KEST_WIRE_TOO_DEEP;
    }
    return reading.broke ? KEST_WIRE_NOT_JSON : KEST_WIRE_JSON;
}

bool kest_wire_count(const KestJson *json, uint32_t *into) {
    *into = 0;
    // Written so that NaN fails it too, though a reader never makes one.
    if (json == NULL || json->kind != KEST_JSON_NUMBER ||
        !(json->number >= 0.0 && json->number <= (double)UINT32_MAX)) {
        return false;
    }
    uint32_t whole = (uint32_t)json->number;
    if ((double)whole != json->number) {
        return false;
    }
    *into = whole;
    return true;
}

// What one header line was: the blank one that ends the header, any other, or
// the stream ending first.
typedef enum {
    HEADER_ENDED,
    HEADER_BLANK,
    HEADER_LINE,
} HeaderLine;

// One header line, read to its end whatever its length. It used to be read
// into 512 bytes, and the rest of a longer line was read as a line of its own:
// a rest of `\r\n` was the blank line, which ended the header before its
// length, and a rest that began `Content-Length: ` was taken for the length.
// Nothing here keeps the line, so nothing limits it. Anything that is not a
// length is skipped: a client may send a content type and this does not care
// what it says. A length too long to count is SIZE_MAX, which the caller
// cannot hold.
static HeaderLine header_line(FILE *in, bool *saw_length, size_t *wanted) {
    static const char named[] = "Content-Length:";
    enum { NAMING, SPACING, COUNTING, SKIPPING } at = NAMING;
    size_t taken = 0;
    bool first_return = false;
    bool counted = false;
    size_t number = 0;
    int c;
    while ((c = getc(in)) != EOF && c != '\n') {
        if (taken == 0) {
            first_return = c == '\r';
        }
        if (at == NAMING) {
            at = c == named[taken] ? NAMING : SKIPPING;
            if (at == NAMING && taken + 1 == sizeof(named) - 1) {
                at = SPACING;
            }
        } else if (at == SPACING && c != ' ' && c != '\t') {
            at = c >= '0' && c <= '9' ? COUNTING : SKIPPING;
        }
        if (at == COUNTING) {
            if (c < '0' || c > '9') {
                at = SKIPPING;
            } else {
                size_t digit = (size_t)(c - '0');
                number = number > (SIZE_MAX - digit) / 10 ? SIZE_MAX
                                                          : number * 10 + digit;
                counted = true;
            }
        }
        taken++;
    }
    if (c == EOF) {
        return HEADER_ENDED;
    }
    if (taken == 0 || (taken == 1 && first_return)) {
        return HEADER_BLANK;
    }
    if (counted) {
        *wanted = number;
        *saw_length = true;
    }
    return HEADER_LINE;
}

KestWireNext kest_wire_next(FILE *in, char **body, size_t *length) {
    *body = NULL;
    *length = 0;
    size_t wanted = 0;
    bool saw_length = false;
    // The header, line by line, to the blank one.
    for (;;) {
        HeaderLine line = header_line(in, &saw_length, &wanted);
        if (line == HEADER_ENDED) {
            return KEST_WIRE_ENDED;
        }
        if (line == HEADER_BLANK) {
            break;
        }
    }
    // A length with no room for the nought after it cannot be held, and the
    // one more byte asked for would come round to none at all.
    if (!saw_length || wanted == 0 || wanted == SIZE_MAX) {
        return KEST_WIRE_ENDED;
    }
    char *held = malloc(wanted + 1);
    if (held == NULL) {
        // Read past rather than left in the stream, where its bytes would be
        // taken for the next header and every message after it lost too.
        char past[512];
        while (wanted > 0) {
            size_t step = wanted < sizeof(past) ? wanted : sizeof(past);
            if (fread(past, 1, step, in) != step) {
                return KEST_WIRE_ENDED;
            }
            wanted -= step;
        }
        return KEST_WIRE_UNHELD;
    }
    if (fread(held, 1, wanted, in) != wanted) {
        free(held);
        return KEST_WIRE_ENDED;
    }
    held[wanted] = '\0';
    *body = held;
    *length = wanted;
    return KEST_WIRE_HELD;
}

void kest_wire_send(FILE *out, const char *body, size_t length) {
    fprintf(out, "Content-Length: %zu\r\n\r\n", length);
    fwrite(body, 1, length, out);
    fflush(out);
}

static void said_bytes(KestWireSaid *said, const char *bytes, size_t length) {
    if (said->broke) {
        return;
    }
    if (said->used + length + 1 > said->room) {
        size_t grown = said->room == 0 ? 1024 : said->room;
        while (grown < said->used + length + 1) {
            grown *= 2;
        }
        char *moved = realloc(said->bytes, grown);
        if (moved == NULL) {
            said->broke = true;
            return;
        }
        said->bytes = moved;
        said->room = grown;
    }
    memcpy(said->bytes + said->used, bytes, length);
    said->used += length;
    said->bytes[said->used] = '\0';
}

void kest_wire_say(KestWireSaid *said, const char *text) {
    said_bytes(said, text, strlen(text));
}

void kest_wire_char(KestWireSaid *said, char c) {
    said_bytes(said, &c, 1);
}

void kest_wire_sayf(KestWireSaid *said, const char *format, ...) {
    char room[512];
    va_list args;
    va_start(args, format);
    int written = vsnprintf(room, sizeof(room), format, args);
    va_end(args);
    if (written < 0) {
        said->broke = true;
        return;
    }
    if ((size_t)written < sizeof(room)) {
        said_bytes(said, room, (size_t)written);
        return;
    }
    char *wider = malloc((size_t)written + 1);
    if (wider == NULL) {
        said->broke = true;
        return;
    }
    va_start(args, format);
    vsnprintf(wider, (size_t)written + 1, format, args);
    va_end(args);
    said_bytes(said, wider, (size_t)written);
    free(wider);
}

void kest_wire_let_go(KestWireSaid *said) {
    free(said->bytes);
    said->bytes = NULL;
    said->used = 0;
    said->room = 0;
}

void kest_wire_escaped(KestWireSaid *out, const char *text, size_t length) {
    kest_wire_char(out, '"');
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        switch (c) {
        case '"':
            kest_wire_say(out, "\\\"");
            break;
        case '\\':
            kest_wire_say(out, "\\\\");
            break;
        case '\n':
            kest_wire_say(out, "\\n");
            break;
        case '\r':
            kest_wire_say(out, "\\r");
            break;
        case '\t':
            kest_wire_say(out, "\\t");
            break;
        default:
            if (c < 0x20) {
                kest_wire_sayf(out, "\\u%04x", c);
            } else if (c < 0x80) {
                kest_wire_char(out, (char)c);
            } else {
                // What is not a character, as U+FFFD, the way
                // `kest_json_bytes` writes it: an editor reading a message
                // that is not UTF-8 reads none of it.
                bool whole = false;
                size_t width = kest_utf8_width(text + i, length - i, &whole);
                if (whole) {
                    said_bytes(out, text + i, width);
                } else {
                    kest_wire_say(out, "\\ufffd");
                }
                i += width - 1;
            }
        }
    }
    kest_wire_char(out, '"');
}

void kest_wire_text(KestWireSaid *out, const char *text) {
    kest_wire_escaped(out, text == NULL ? "" : text,
                      text == NULL ? 0 : strlen(text));
}
