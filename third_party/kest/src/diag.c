#include "diag.h"

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *severity_name(KestSeverity severity) {
    return severity == KEST_SEVERITY_ERROR ? "error" : "warning";
}

static char *format_into(KestArena *arena, const char *format, va_list args) {
    va_list measure;
    va_copy(measure, args);
    int length = vsnprintf(NULL, 0, format, measure);
    va_end(measure);
    if (length < 0) {
        return NULL;
    }
    char *text = kest_arena_alloc(arena, (size_t)length + 1, 1);
    if (text == NULL) {
        return NULL;
    }
    vsnprintf(text, (size_t)length + 1, format, args);
    return text;
}

// Whether the character at `at` is what ends the line it is on. The second
// character of a pair does it, so a pair ends one line and not two.
static bool ends_a_line(const char *text, size_t length, size_t at) {
    if (text[at] == '\n') {
        return true;
    }
    return text[at] == '\r' && (at + 1 == length || text[at + 1] != '\n');
}

static uint64_t mark_byte(uint64_t mark, unsigned char byte) {
    return (mark ^ byte) * 0x100000001b3ULL;
}

uint64_t kest_mark_bytes(uint64_t mark, const void *bytes, size_t length) {
    const unsigned char *at = bytes;
    for (size_t i = 0; i < length; i++) {
        mark = mark_byte(mark, at[i]);
    }
    return mark;
}

uint64_t kest_mark_number(uint64_t mark, uint64_t value, unsigned bytes) {
    // Low byte first, so that the number a fold answers with is about what was
    // folded rather than about the machine that folded it.
    for (unsigned at = 0; at < bytes; at++) {
        unsigned char byte = (unsigned char)((value >> (at * 8)) & 0xffU);
        mark = kest_mark_bytes(mark, &byte, 1);
    }
    return mark;
}

// How long a block of a text is that the characters before it are kept for.
#define BLOCK 512u

// How many characters start in the text from `from` up to `to`. Continuation
// bytes belong to the character their lead byte started, so skipping them
// counts glyphs rather than bytes.
static uint32_t characters_in(const char *text, size_t from, size_t to) {
    uint32_t characters = 0;
    for (size_t i = from; i < to; i++) {
        characters += (text[i] & 0xc0) != 0x80;
    }
    return characters;
}

bool kest_source_init(KestSource *source, KestArena *arena, const char *path,
                      const char *text, size_t length) {
    source->path = path;
    source->text = text;
    source->length = length;

    // FNV-1a over the bytes, the same way `hash` over text is written in the
    // machine: text is its bytes, and so is a file. Taken here because this
    // already walks the file once for its lines, so it costs the walk it was
    // going to make anyway.

    // A line ends at a line feed, and at a carriage return that has no line
    // feed after it: a file written where lines end with two characters ends
    // each of them once, and one written where they end with the return alone
    // has lines at all. The lexer reads a return as space either way; this is
    // about where a message points, which is a thing a reader has to be able
    // to find.
    // The lines are counted in the same walk as the mark is taken: the mark
    // is a multiplication waiting on the one before, and a byte compared
    // beside it costs nothing more.
    uint64_t mark = KEST_MARK_START;
    uint32_t lines = 1;
    for (size_t i = 0; i < length; i++) {
        mark = mark_byte(mark, (unsigned char)text[i]);
        if (ends_a_line(text, length, i)) {
            lines++;
        }
    }
    source->mark = mark;

    source->line_offsets = KEST_ARENA_ARRAY(arena, uint32_t, lines);
    if (source->line_offsets == NULL) {
        return false;
    }
    source->line_count = lines;

    uint32_t line = 0;
    source->line_offsets[line++] = 0;
    for (size_t i = 0; i < length; i++) {
        if (ends_a_line(text, length, i) && line < lines) {
            source->line_offsets[line++] = (uint32_t)i + 1;
        }
    }

    size_t blocks = length / BLOCK;
    source->characters = KEST_ARENA_ARRAY(arena, uint32_t, blocks + 1);
    if (source->characters == NULL) {
        return false;
    }
    source->characters[0] = 0;
    for (size_t b = 0; b < blocks; b++) {
        source->characters[b + 1] =
            source->characters[b] +
            characters_in(text, b * BLOCK, (b + 1) * BLOCK);
    }
    return true;
}

// The longest name this measures. A name longer than this is not near
// anything, which is a suggestion nobody gets rather than a wrong one.
#define FAR_ENOUGH 256

// Two letters the wrong way round is one mistake and not two. It is the way a
// word is mistyped most often, and a name of four letters is allowed one
// mistake, so counting a swap as two is the difference between a suggestion
// and none: `psuh` was near nothing, and `push` was right there. Which is why
// the row before last is kept as well.
uint32_t kest_word_distance(const char *a, size_t a_len, const char *b,
                            size_t b_len, uint32_t limit) {
    if (a_len > b_len + limit || b_len > a_len + limit) {
        return limit + 1;
    }

    // Three rows of a table, kept where a caller need not think about them.
    // What decides the width is what a name can be: names are compared
    // qualified -- `examples.game.npc.Npc` against what somebody wrote -- so
    // sixty-four letters was a ceiling a real name could reach, and a name
    // past it was near nothing without a word about why. Two hundred and
    // fifty-six is past anything a reader would write down twice, and three
    // rows of it is three kilobytes of a stack nothing else is using. Past
    // that, a name is answered for with nothing at all.
    uint32_t before[FAR_ENOUGH] = {0};
    uint32_t previous[FAR_ENOUGH];
    uint32_t current[FAR_ENOUGH];
    if (b_len >= FAR_ENOUGH) {
        return limit + 1;
    }

    for (size_t j = 0; j <= b_len; j++) {
        previous[j] = (uint32_t)j;
    }
    for (size_t i = 1; i <= a_len; i++) {
        current[0] = (uint32_t)i;
        uint32_t best = current[0];
        for (size_t j = 1; j <= b_len; j++) {
            uint32_t substitute = previous[j - 1] + (a[i - 1] != b[j - 1]);
            uint32_t remove = previous[j] + 1;
            uint32_t insert = current[j - 1] + 1;
            uint32_t least = substitute < remove ? substitute : remove;
            least = least < insert ? least : insert;
            // The two before this one, each standing where the other is.
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] &&
                a[i - 2] == b[j - 1]) {
                uint32_t swapped = before[j - 2] + 1;
                least = least < swapped ? least : swapped;
            }
            current[j] = least;
            if (least < best) {
                best = least;
            }
        }
        if (best > limit) {
            return limit + 1;
        }
        memcpy(before, previous, sizeof(uint32_t) * (b_len + 1));
        memcpy(previous, current, sizeof(uint32_t) * (b_len + 1));
    }
    return previous[b_len];
}

const char *kest_span_text(const KestSource *source, KestSpan span) {
    return source->text + span.offset;
}

void kest_source_locate(const KestSource *source, uint32_t offset,
                        uint32_t *line, uint32_t *column) {
    // A place past the text is its end: whoever hands one over read another
    // text, and what is asked here is answered out of this one.
    if (offset > source->length) {
        offset = (uint32_t)source->length;
    }
    uint32_t low = 0;
    uint32_t high = source->line_count - 1;
    while (low < high) {
        uint32_t middle = (low + high + 1) / 2;
        if (source->line_offsets[middle] <= offset) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }

    // The blocks that are whole between the start of the line and the place are
    // not read again.
    uint32_t start = source->line_offsets[low];
    uint32_t first = start / BLOCK + 1;
    uint32_t last = offset / BLOCK;
    uint32_t characters =
        last <= first
            ? characters_in(source->text, start, offset)
            : characters_in(source->text, start, (size_t)first * BLOCK) +
                  (source->characters[last] - source->characters[first]) +
                  characters_in(source->text, (size_t)last * BLOCK, offset);

    *line = low + 1;
    *column = characters + 1;
}

void kest_diags_init(KestDiags *diags, KestArena *arena) {
    diags->arena = arena;
    diags->items = NULL;
    diags->count = 0;
    diags->capacity = 0;
    diags->error_count = 0;
    diags->source = NULL;
    diags->muted = false;
    diags->unheard = 0;
    diags->about = NULL;
    diags->starved = false;
    // Kept, counted, and what was held back: a run of diagnostics keeps
    // everything until somebody says otherwise, which is what compiling does
    // and what a machine says otherwise about.
    diags->most = 0;
    diags->not_said = 0;
    diags->held_back = false;
    diags->last_code[0] = '\0';
    diags->last_words[0] = '\0';
    diags->work_done = 0;
    diags->work_given = 0;
    diags->worked_out = false;
}

// Whether what is said now goes nowhere: while something is asked quietly, and
// once the work given is done. What a stage says of a body it stopped half way
// through is about the half it did not reach.
static bool says_nothing(const KestDiags *diags) {
    return diags->muted || diags->worked_out;
}

bool kest_diags_worked_out(KestDiags *diags) {
    if (!diags->worked_out) {
        diags->worked_out = true;
        // Every stage after this stops the way it stops when memory runs
        // out, which each of them already does and says: nothing more is
        // handed out of the arena they all work in, or of any under it.
        kest_arena_cap(diags->arena, 1);
        kest_diags_starve(diags);
    }
    // What it took is what it was given: the unit that crossed the ceiling
    // was refused rather than done, and what a stage counts after it is work
    // it did not get to do.
    diags->work_done = diags->work_given;
    return false;
}

// What a run was trying to say when it found it had nowhere to say it. Kept in
// the list itself, which is the one place a run with no room left still has:
// the first one to be lost is the one kept, because what stopped a run is the
// first thing it could not say and everything after it is a consequence.
// What the machine was about to say when it found it had nowhere to say it. It
// is worth keeping when there was still room to work it out in and worth
// nothing when there was not: a name nobody declared, where the table the name
// would have been in could not be grown, is the compiler's afternoon written
// as the program's mistake. Which of the two it was is what the caller saw
// before it asked for room to keep this. A warning is not what stopped it, and
// these are said as an error.
static void keep_the_last_words(KestDiags *diags, KestSeverity severity,
                                const char *code, const char *format,
                                va_list args, bool after_the_room) {
    if (diags == NULL || severity != KEST_SEVERITY_ERROR ||
        diags->last_code[0] != '\0' || after_the_room) {
        return;
    }
    snprintf(diags->last_code, sizeof diags->last_code, "%s", code);
    vsnprintf(diags->last_words, sizeof diags->last_words, format, args);
}

void kest_diags_starve(KestDiags *diags) {
    if (diags == NULL || diags->starved) {
        return;
    }
    diags->starved = true;
    diags->error_count++;
}

void kest_diags_take_back(KestDiags *diags, uint32_t count, uint32_t errors) {
    diags->count = count;
    diags->last_code[0] = '\0';
    // Running out is counted as one of them.
    diags->error_count = errors + (diags->starved ? 1 : 0);
}

void kest_diags_fault(KestDiags *diags, const char *why) {
    kest_diags_suggest(diags, "%s, which is a fault in the compiler", why);
}

void kest_diags_disagree(KestDiags *diags, KestSpan span, const char *what,
                         ...) {
    char said[256];
    va_list args;
    va_start(args, what);
    vsnprintf(said, sizeof said, what, args);
    va_end(args);
    kest_diags_add(diags, KEST_SEVERITY_ERROR, "K0505", span,
                   "%s, which the checker allowed", said);
    kest_diags_fault(diags, "the two halves of the compiler disagree about "
                            "what a program is");
}

void kest_diags_in(KestDiags *diags, const KestSource *source) {
    diags->source = source;
}

bool kest_diags_mute(KestDiags *diags, bool muted) {
    bool was = diags->muted;
    diags->muted = muted;
    return was;
}

static bool diags_reserve(KestDiags *diags) {
    if (diags->count < diags->capacity) {
        return true;
    }
    uint32_t capacity =
        diags->capacity == 0 ? KEST_MOST_UNREAD : diags->capacity * 2;
    KestDiag *items = KEST_ARENA_ARRAY(diags->arena, KestDiag, capacity);
    if (items == NULL) {
        return false;
    }
    if (diags->count > 0) {
        memcpy(items, diags->items, sizeof(KestDiag) * diags->count);
    }
    diags->items = items;
    diags->capacity = capacity;
    return true;
}

void kest_diags_say_again(KestDiags *diags, const KestDiag *held) {
    if (!diags_reserve(diags)) {
        kest_diags_starve(diags);
        return;
    }
    diags->items[diags->count++] = *held;
    diags->error_count += held->severity == KEST_SEVERITY_ERROR ? 1 : 0;
}

// One place a diagnostic is recorded, so the two ways of formatting its
// message meet before anything is written down.
// Whether there is room to keep another. A machine holds what nobody has asked
// for up to the size the list is made at and counts the rest: it does not end,
// so a program refused every frame would otherwise hand a host that never asks
// a frame's words for as long as it ran. Nought is no limit, which is what
// compiling has.
static bool room_to_keep(KestDiags *diags) {
    if (diags->most != 0 && diags->count >= diags->most) {
        diags->not_said++;
        diags->held_back = true;
        return false;
    }
    return true;
}

static void add_formatted(KestDiags *diags, KestSeverity severity,
                          const char *code, KestSpan span, const char *message,
                          bool after_the_room) {
    // A long one is written and read out letter by letter, and what is long in
    // it is the program's: a name, or a type that takes a hundred things.
    kest_diags_work(diags, strlen(message) / 16);
    diags->held_back = false;
    KestDiag *diag = &diags->items[diags->count++];
    diag->severity = severity;
    diag->code = code;
    diag->message = message;
    diag->suggestion = NULL;
    diag->span = span;
    diag->source = diags->source;
    diag->note_count = 0;
    diag->left_out = 0;
    diag->more_copies = 0;
    diag->counted_in = 0;
    diag->after_the_room = after_the_room;
    diag->unwanted = false;
    diag->ceiling = 0;
    diag->about = diags->about;

    if (severity == KEST_SEVERITY_ERROR) {
        diags->error_count++;
    }
}

// The message is formatted into the arena and is as long as it is. A caller
// that wrote it into a buffer of its own first would cut a message off in the
// middle of a name, which is what every one of them used to do.
void kest_diags_addv(KestDiags *diags, KestSeverity severity, const char *code,
                     KestSpan span, const char *format, va_list args) {
    if (says_nothing(diags)) {
        diags->unheard += severity == KEST_SEVERITY_ERROR ? 1 : 0;
        return;
    }
    // Asked before anything here takes room of its own, so that what it says
    // is whether the room had gone before this was worked out rather than
    // whether keeping it is what finished the room off.
    bool after_the_room = kest_arena_refused_anywhere(diags->arena);
    if (!room_to_keep(diags)) {
        return;
    }
    if (!diags_reserve(diags)) {
        keep_the_last_words(diags, severity, code, format, args,
                            after_the_room);
        kest_diags_starve(diags);
        return;
    }
    va_list again;
    va_copy(again, args);
    char *message = format_into(diags->arena, format, args);
    if (message == NULL) {
        keep_the_last_words(diags, severity, code, format, again,
                            after_the_room);
        va_end(again);
        kest_diags_starve(diags);
        return;
    }
    va_end(again);
    add_formatted(diags, severity, code, span, message, after_the_room);
}

void kest_diags_add(KestDiags *diags, KestSeverity severity, const char *code,
                    KestSpan span, const char *format, ...) {
    if (says_nothing(diags)) {
        diags->unheard += severity == KEST_SEVERITY_ERROR ? 1 : 0;
        return;
    }
    bool after_the_room = kest_arena_refused_anywhere(diags->arena);
    if (!room_to_keep(diags)) {
        return;
    }
    va_list args;
    if (!diags_reserve(diags)) {
        va_start(args, format);
        keep_the_last_words(diags, severity, code, format, args,
                            after_the_room);
        va_end(args);
        kest_diags_starve(diags);
        return;
    }

    va_start(args, format);
    char *message = format_into(diags->arena, format, args);
    va_end(args);
    if (message == NULL) {
        va_start(args, format);
        keep_the_last_words(diags, severity, code, format, args,
                            after_the_room);
        va_end(args);
        kest_diags_starve(diags);
        return;
    }
    add_formatted(diags, severity, code, span, message, after_the_room);
}

void kest_diags_suggestv(KestDiags *diags, const char *format, va_list args) {
    if (says_nothing(diags) || diags->held_back || diags->count == 0) {
        return;
    }
    diags->items[diags->count - 1].suggestion =
        format_into(diags->arena, format, args);
}

void kest_diags_suggest(KestDiags *diags, const char *format, ...) {
    if (says_nothing(diags) || diags->held_back || diags->count == 0) {
        return;
    }

    va_list args;
    va_start(args, format);
    char *text = format_into(diags->arena, format, args);
    va_end(args);

    diags->items[diags->count - 1].suggestion = text;
}

// One place both of these write a note, because a note about the last
// diagnostic and a note about one further back are the same thing said to a
// different item.
static void note_on(KestDiags *diags, KestDiag *diag, const KestSource *source,
                    KestSpan span, const char *format, va_list args,
                    bool kept) {
    bool full = diag->note_count == KEST_MOST_PLACES;
    if (full && !kept) {
        // Counted rather than dropped. What a caller does about it is the
        // caller's -- several of them keep room for a note that says what is
        // under it -- and what happens to one that does not is this.
        diag->left_out++;
        return;
    }
    char *label = format_into(diags->arena, format, args);
    if (label == NULL) {
        return;
    }
    // A note that frames the whole diagnostic takes the last place rather than
    // being the one thing left out. Which copy of a generic a body's sentences
    // are about is not the ninth thing a reader wants: it is what the other
    // eight are about, and it used to go last and be dropped first. What is
    // counted instead is the candidate it displaced.
    KestNote *note = full ? &diag->notes[KEST_MOST_PLACES - 1]
                          : &diag->notes[diag->note_count++];
    if (full) {
        diag->left_out++;
    }
    note->span = span;
    note->source = source == NULL ? diags->source : source;
    note->label = label;
}

void kest_diags_note(KestDiags *diags, const KestSource *source, KestSpan span,
                     const char *format, ...) {
    if (says_nothing(diags) || diags->held_back || diags->count == 0) {
        return;
    }
    va_list args;
    va_start(args, format);
    note_on(diags, &diags->items[diags->count - 1], source, span, format, args,
            false);
    va_end(args);
}

void kest_diags_note_at(KestDiags *diags, uint32_t which,
                        const KestSource *source, KestSpan span,
                        const char *format, ...) {
    if (diags->muted || which >= diags->count) {
        return;
    }
    va_list args;
    va_start(args, format);
    // Kept, because a note put on a diagnostic that is already finished is a
    // note about the whole of it rather than one more place in it: nothing
    // reaches back to a diagnostic to add a ninth candidate.
    note_on(diags, &diags->items[which], source, span, format, args, true);
    va_end(args);
}

// The words of one, written again where they are being put. What is absorbed
// is a machine's, and what a machine says is written in the room it owns and
// handed back when the machine goes: a diagnostic carried over as it
// stands is a sentence pointing into memory that went with the machine it came
// from. The code is this compiler's own and is never in that room. False when
// there was no room for the copy, and then the words are not carried at all:
// the ones it was asked about are about to be given back.
static bool said_again(KestArena *arena, const char **words) {
    if (*words == NULL) {
        return true;
    }
    const char *copy = kest_arena_strndup(arena, *words, strlen(*words));
    if (copy == NULL) {
        return false;
    }
    *words = copy;
    return true;
}

void kest_diags_absorb(KestDiags *into, const KestDiags *from) {
    if (from->starved) {
        kest_diags_starve(into);
    }
    // What it did not keep goes too: a count of what nobody will ever read is
    // still the news that there was more of it.
    into->not_said += from->not_said;
    for (uint32_t i = 0; i < from->count; i++) {
        if (!diags_reserve(into)) {
            kest_diags_starve(into);
            return;
        }
        KestDiag carried = from->items[i];
        bool kept = said_again(into->arena, &carried.message) &&
                    said_again(into->arena, &carried.suggestion);
        for (uint8_t n = 0; kept && n < carried.note_count; n++) {
            kept = said_again(into->arena, &carried.notes[n].label);
        }
        if (!kept) {
            kest_diags_starve(into);
            return;
        }
        into->items[into->count++] = carried;
        if (carried.severity == KEST_SEVERITY_ERROR) {
            into->error_count++;
        }
    }
}

static bool same_words(const char *a, const char *b) {
    return a == b || (a != NULL && b != NULL && strcmp(a, b) == 0);
}

// Whether two are one said twice: the same words at the same place, and the
// same words at every other place they point at.
static bool says_the_same(const KestDiag *a, const KestDiag *b) {
    if (a->source != b->source || a->span.offset != b->span.offset ||
        a->span.length != b->span.length || !same_words(a->code, b->code) ||
        !same_words(a->message, b->message) ||
        !same_words(a->suggestion, b->suggestion) ||
        a->note_count != b->note_count) {
        return false;
    }
    for (uint8_t i = 0; i < a->note_count; i++) {
        if (a->notes[i].source != b->notes[i].source ||
            a->notes[i].span.offset != b->notes[i].span.offset ||
            !same_words(a->notes[i].label, b->notes[i].label)) {
            return false;
        }
    }
    return true;
}

// Where a diagnostic belongs among those already said: the place that holds one
// like it, or the empty one it would take. One that says the same is like it,
// and so is one from before `from` with its code at its place.
static uint32_t place_said(const KestDiags *diags, const KestSpoken *said,
                           const KestDiag *one, uint32_t from) {
    uint32_t at = one->span.offset * 2654435761u ^ one->span.length;
    uint32_t found = UINT32_MAX;
    for (;; at++) {
        at &= said->room - 1;
        if (said->at[at] == 0) {
            return found != UINT32_MAX ? found : at;
        }
        uint32_t which = said->at[at] - 1;
        const KestDiag *there = &diags->items[which];
        if (there->source != one->source ||
            there->span.offset != one->span.offset ||
            there->span.length != one->span.length ||
            !same_words(there->code, one->code)) {
            continue;
        }
        if (same_words(there->message, one->message) &&
            (which < from || says_the_same(there, one))) {
            return at;
        }
        if (which < from && found == UINT32_MAX) {
            found = at;
        }
    }
}

void kest_diags_once(KestDiags *diags, KestSpoken *said, uint32_t from) {
    if (said->copies++ == 0) {
        said->bodies = from;
    }
    if (diags->count == from) {
        return;
    }
    if (said->room / 2 < diags->count) {
        uint32_t room = said->room == 0 ? 64 : said->room;
        while (room / 2 < diags->count) {
            room *= 2;
        }
        uint32_t *at = KEST_ARENA_ARRAY(diags->arena, uint32_t, room);
        if (at == NULL) {
            kest_diags_starve(diags);
            return;
        }
        memset(at, 0, sizeof(uint32_t) * room);
        *said = (KestSpoken){at, room, 0, said->copies, said->bodies};
    }
    uint32_t kept = said->upto;
    for (uint32_t i = kept; i < diags->count; i++) {
        uint32_t at = place_said(diags, said, &diags->items[i], from);
        if (said->at[at] == 0) {
            said->at[at] = kept + 1;
        } else if (i >= from) {
            KestDiag *first = &diags->items[said->at[at] - 1];
            if (said->at[at] - 1 < from && first->counted_in != said->copies) {
                first->counted_in = said->copies;
                first->more_copies++;
            }
            // The one said already is an error too, so there is still one.
            if (diags->items[i].severity == KEST_SEVERITY_ERROR) {
                diags->error_count--;
            }
            continue;
        }
        if (kept != i) {
            diags->items[kept] = diags->items[i];
        }
        kept++;
    }
    diags->count = kept;
    said->upto = kept;
}

void kest_diags_say_copies(KestDiags *diags, const KestSpoken *said) {
    for (uint32_t i = said->bodies; i < diags->count; i++) {
        KestDiag *diag = &diags->items[i];
        if (diag->more_copies == 0 || diag->note_count == 0) {
            continue;
        }
        KestNote *note = &diag->notes[diag->note_count - 1];
        size_t room = strlen(note->label) + 64;
        char *label = kest_arena_alloc(diags->arena, room, 1);
        if (label == NULL) {
            kest_diags_starve(diags);
            return;
        }
        kest_put(label, room, 0, "%s; %u more %s wrong here too", note->label,
                 diag->more_copies,
                 diag->more_copies == 1 ? "copy is" : "copies are");
        note->label = label;
    }
}

void kest_diags_unwanted(KestDiags *diags) {
    if (says_nothing(diags) || diags->held_back || diags->count == 0) {
        return;
    }
    diags->items[diags->count - 1].unwanted = true;
}

void kest_diags_past(KestDiags *diags, uint8_t ceiling) {
    if (!says_nothing(diags) && !diags->held_back && diags->count > 0) {
        diags->items[diags->count - 1].ceiling = ceiling;
    }
}

void kest_diags_drop_unwanted(KestDiags *diags, uint32_t from, bool otherwise) {
    for (uint32_t i = from; i < diags->count && !otherwise; i++) {
        otherwise = diags->items[i].severity == KEST_SEVERITY_ERROR &&
                    !diags->items[i].unwanted;
    }
    if (!otherwise) {
        return;
    }
    uint32_t kept = from;
    for (uint32_t i = from; i < diags->count; i++) {
        if (diags->items[i].unwanted) {
            diags->error_count--;
            continue;
        }
        if (kept != i) {
            diags->items[kept] = diags->items[i];
        }
        kept++;
    }
    diags->count = kept;
}

static bool comes_before(const KestDiag *a, const KestDiag *b) {
    return a->span.offset != b->span.offset ? a->span.offset < b->span.offset
                                            : a->reported < b->reported;
}

// One run of diagnostics about one file, by position. What is at the same place
// stays in the order it was reported, which keeps a cause ahead of its
// consequence.
static void sort_run(KestDiag *items, uint32_t count) {
    // Heaped by position and then by the order they were reported in, so it
    // takes no room and no longer for many than for few: a generic copied
    // thousands of times can say something in each.
    for (uint32_t i = 0; i < count; i++) {
        items[i].reported = i;
    }
    for (uint32_t end = count, from = count / 2; end > 1;) {
        uint32_t at = 0;
        KestDiag moving;
        if (from > 0) {
            at = --from;
            moving = items[at];
        } else {
            moving = items[--end];
            items[end] = items[0];
        }
        for (uint32_t below = at * 2 + 1; below < end; below = at * 2 + 1) {
            if (below + 1 < end &&
                comes_before(&items[below], &items[below + 1])) {
                below++;
            }
            if (!comes_before(&moving, &items[below])) {
                break;
            }
            items[at] = items[below];
            at = below;
        }
        items[at] = moving;
    }
}

// Within a file, by position. Between files, the order they were read in, which
// is the order the imports were followed.
void kest_diags_sort(KestDiags *diags) {
    uint32_t at = 0;
    while (at < diags->count) {
        const KestSource *source = diags->items[at].source;
        uint32_t end = at + 1;
        while (end < diags->count && source != NULL &&
               diags->items[end].source == source) {
            end++;
        }
        sort_run(diags->items + at, end - at);
        at = end;
    }
}

// How much of a source line is shown. The formatter writes to eighty columns,
// so a line past this came from a file it could not read, or from a machine,
// which can put a whole program on one of them. What the reader is being shown
// is the span, so the line around it is what is kept.
#define SHOWN_COLUMNS 100
#define LEADING_COLUMNS 20
#define CUT_MARK "..."

typedef struct {
    uint32_t start;
    uint32_t end;
    bool cut_before;
    bool cut_after;
} Shown;

static Shown shown_part(const KestSource *source, uint32_t line,
                        KestSpan span) {
    uint32_t start = source->line_offsets[line - 1];
    uint32_t end = line < source->line_count ? source->line_offsets[line]
                                             : (uint32_t)source->length;
    while (end > start &&
           (source->text[end - 1] == '\n' || source->text[end - 1] == '\r')) {
        end--;
    }

    Shown shown = {start, end, false, false};
    if (end - start <= SHOWN_COLUMNS) {
        return shown;
    }

    uint32_t at = span.offset < start ? start : span.offset;
    if (at > end) {
        at = end;
    }
    uint32_t from = at - start > LEADING_COLUMNS ? at - LEADING_COLUMNS : start;
    if (from + SHOWN_COLUMNS > end) {
        from = end - SHOWN_COLUMNS;
    }
    shown.start = from;
    shown.end = from + SHOWN_COLUMNS;
    // And where whole characters start and end, never in the middle of one:
    // a line of names that are not ASCII was shown cut inside a character,
    // and the line it was shown on was not UTF-8. Three bytes at most each
    // way, which is the most of a character that can follow its first byte:
    // a line that is not UTF-8 at all is shown as it was, rather than walked
    // back past the span it is shown for.
    for (int moved = 0;
         moved < 3 && shown.start < shown.end &&
         ((unsigned char)source->text[shown.start] & 0xc0) == 0x80;
         moved++) {
        shown.start++;
    }
    for (int moved = 0;
         moved < 3 && shown.end > shown.start && shown.end < end &&
         ((unsigned char)source->text[shown.end] & 0xc0) == 0x80;
         moved++) {
        shown.end--;
    }
    shown.cut_before = shown.start > start;
    shown.cut_after = shown.end < end;
    return shown;
}

KestOut *kest_out_begin(KestOut *out, FILE *file, KestWrite write, void *own) {
    out->write = write;
    out->own = own;
    out->file = write == NULL ? file : NULL;
    out->used = 0;
    return out;
}

static void hand_over(KestOut *out, size_t length) {
    if (length == 0) {
        return;
    }
    if (out->write != NULL) {
        out->write(out->own, out->held, length);
    } else if (out->file != NULL) {
        fwrite(out->held, 1, length, out->file);
    }
    out->used -= length;
    memmove(out->held, out->held + length, out->used);
}

void kest_out_end(KestOut *out) {
    hand_over(out, out->used);
}

// Makes room for more. What is handed over ends where a character of UTF-8
// does: one that is not all there yet stays for the next piece.
static void make_room(KestOut *out) {
    size_t whole = out->used;
    for (size_t back = 1; back <= 3 && back <= out->used; back++) {
        unsigned char byte = (unsigned char)out->held[out->used - back];
        if ((byte & 0xc0) == 0x80) {
            continue;
        }
        size_t wide = byte >= 0xf0   ? 4
                      : byte >= 0xe0 ? 3
                      : byte >= 0xc0 ? 2
                                     : 1;
        if (wide > back) {
            whole = out->used - back;
        }
        break;
    }
    hand_over(out, whole);
}

static void out_bytes(KestOut *out, const char *bytes, size_t length) {
    while (length > 0) {
        if (out->used == sizeof out->held) {
            make_room(out);
        }
        size_t takes = sizeof out->held - out->used;
        takes = takes < length ? takes : length;
        memcpy(out->held + out->used, bytes, takes);
        out->used += takes;
        bytes += takes;
        length -= takes;
    }
}

void kest_out_text(KestOut *out, const char *text) {
    out_bytes(out, text, strlen(text));
}

static void out_byte(KestOut *out, char byte) {
    out_bytes(out, &byte, 1);
}

static void out_says(KestOut *out, const char *format, ...) KEST_SAYS(2, 3);

static void out_says(KestOut *out, const char *format, ...) {
    char said[256];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(said, sizeof said, format, args);
    va_end(args);
    // What may be of any length goes through `kest_out_text`.
    assert(length >= 0 && (size_t)length < sizeof said);
    (void)length;
    kest_out_text(out, said);
}

// What a program printed goes before what is said of it, where both may end in
// one pipe.
static void out_after(const KestOut *out) {
    if (out->file != NULL && out->file != stdout) {
        fflush(stdout);
    }
}

static void json_bytes(const char *text, size_t length, KestOut *out);
static void write_json(const KestDiags *diags, KestOut *out);
static void say_one(KestOut *out, bool as_json, const char *code,
                    const char *message);

// A tab is shown as the spaces it stands for. A caret cannot be put under a
// tab: the caret line would have to guess what the terminal does with one, and
// be wrong wherever it guessed differently. Four is what this language is
// written with, and the guess is only about how wide the line looks, not about
// where the caret lands, because both lines are built the same way.
#define TAB_COLUMNS 4

// The column reached after showing the bytes between `from` and `to`, having
// written them. With nowhere to write to, it measures and writes nothing.
static uint32_t put_expanded(const KestSource *source, uint32_t from,
                             uint32_t to, uint32_t column, KestOut *out) {
    for (uint32_t i = from; i < to; i++) {
        if (source->text[i] != '\t') {
            if (out != NULL) {
                out_byte(out, source->text[i]);
            }
            // A continuation byte is the rest of the character before it and
            // is shown where that one is, so it is not a column of its own.
            // This is what `kest_source_locate` counts, which is why the
            // number beside the path and the caret under the line agree.
            if ((source->text[i] & 0xc0) != 0x80) {
                column++;
            }
            continue;
        }
        uint32_t width = TAB_COLUMNS - column % TAB_COLUMNS;
        for (uint32_t n = 0; n < width && out != NULL; n++) {
            out_byte(out, ' ');
        }
        column += width;
    }
    return column;
}

static int line_width(const KestSource *source, KestSpan span) {
    uint32_t line = 0;
    uint32_t column = 0;
    kest_source_locate(source, span.offset, &line, &column);
    return snprintf(NULL, 0, "%u", line);
}

// The location, the source line and a caret under the span, with whatever is
// being said about it beside the caret.
static void render_frame(const KestSource *source, KestSpan span,
                         const char *label, int gutter, KestOut *out) {
    uint32_t line = 0;
    uint32_t column = 0;
    kest_source_locate(source, span.offset, &line, &column);

    out_says(out, "%*s--> ", gutter, "");
    kest_out_text(out, source->path);
    out_says(out, ":%u:%u\n", line, column);
    out_says(out, "%*s|\n", gutter + 1, "");
    Shown shown = shown_part(source, line, span);
    out_says(out, "%*u | ", gutter, line);
    uint32_t indent = shown.cut_before ? (uint32_t)strlen(CUT_MARK) : 0;
    if (shown.cut_before) {
        kest_out_text(out, CUT_MARK);
    }
    put_expanded(source, shown.start, shown.end, indent, out);
    if (shown.cut_after) {
        kest_out_text(out, CUT_MARK);
    }

    uint32_t at = span.offset < shown.start ? shown.start : span.offset;
    if (at > shown.end) {
        at = shown.end;
    }
    indent = put_expanded(source, shown.start, at, indent, NULL);
    out_says(out, "\n%*s| ", gutter + 1, "");
    for (uint32_t space = 0; space < indent; space++) {
        out_byte(out, ' ');
    }

    uint32_t width = span.length == 0 ? 1 : span.length;
    // A caret stops where the line does. A span over more than one line used
    // to caret to where it ended, which draws forty characters of `^` under a
    // line fourteen long and points at nothing for the other twenty-six: what
    // is on the next line is on the next line. Where the line itself was cut
    // it stops at the cut, because the mark after it already says there is
    // more.
    if (at + width > shown.end) {
        width = shown.end - at;
    }
    // A span with a tab in it is as wide as the tab was shown, so the carets
    // end where the span does. An empty span has no bytes to measure and is
    // one caret wherever it is.
    if (span.length != 0) {
        width = put_expanded(source, at, at + width, indent, NULL) - indent;
    }
    for (uint32_t caret = 0; caret < width; caret++) {
        out_byte(out, '^');
    }
    if (label != NULL) {
        out_byte(out, ' ');
        kest_out_text(out, label);
    }
    out_byte(out, '\n');
}

// Which of the two ran out, and what to say about it. Running out is one bit
// on a list of diagnostics, because recording it is the one thing a run with
// no memory can do; which of the two it was is not recorded at all, because
// the arena the list is kept in is the arena that ran out and it remembers.
static const char *starved_code(const KestDiags *diags) {
    if (diags->worked_out) {
        return KEST_WORKED_CODE;
    }
    return kest_arena_refused_by_ceiling(diags->arena) ? KEST_CRAMPED_CODE
                                                       : KEST_STARVED_CODE;
}

// And the sentence, which carries numbers where there is a ceiling: what was
// taken of what was allowed, and what the allocation that crossed it wanted.
// A run that missed by eight bytes and one that missed by a gigabyte are the
// same sentence otherwise, and they are not the same thing to do about it.
// Written into the caller's room because there is none here to make it in.
static const char *starved_says(const KestDiags *diags, char *room,
                                size_t space) {
    if (diags->worked_out) {
        snprintf(room, space, KEST_WORKED_SAYS,
                 (unsigned long long)diags->work_given);
        return room;
    }
    if (!kest_arena_refused_by_ceiling(diags->arena)) {
        return KEST_STARVED_SAYS;
    }
    // What it held when it was refused, counting the stages that work in
    // memory of their own under it, which may have given it back since.
    size_t taken = kest_arena_refused_holding(diags->arena);
    if (kest_arena_used(diags->arena) > taken) {
        taken = kest_arena_used(diags->arena);
    }
    size_t given = kest_arena_ceiling(diags->arena);
    // Reading a file happens in an arena of its own and is charged back in one
    // lump when it is done, so the charge that finishes a build can land above
    // the ceiling that refused it. `4816 of the 4000` is two true numbers
    // reading as a mistake in the compiler, so what is said instead is that
    // there is none left, which is what both numbers mean.
    if (taken >= given) {
        snprintf(room, space,
                 "this has taken all %zu bytes it was given, and wanted %zu "
                 "more",
                 given, kest_arena_refused(diags->arena));
        return room;
    }
    snprintf(room, space, KEST_CRAMPED_SAYS, taken, given,
             kest_arena_refused(diags->arena));
    return room;
}

// What is worth saying of what was said. A run that starved says what it worked
// out while it still had room and nothing after: the rest is a guess at what
// the program would have said next and it reads like an answer. A run that did
// not starve says all of it, because an allocation refused and coped with is
// not a mistake in anybody's program.
static bool worth_saying(const KestDiags *diags, const KestDiag *one) {
    return !diags->starved || !one->after_the_room;
}

bool kest_diags_worth_saying(const KestDiags *diags, const KestDiag *one) {
    return worth_saying(diags, one);
}

const char *kest_diags_starved_words(const KestDiags *diags, const char **code,
                                     char *room, size_t space) {
    if (diags == NULL || !diags->starved) {
        *code = NULL;
        return NULL;
    }
    *code = starved_code(diags);
    return starved_says(diags, room, space);
}

static void render(const KestDiags *diags, KestOut *out) {
    // What a program printed before this happened goes first. The two streams
    // are kept apart on purpose -- what a program says is an answer and what
    // went wrong is not -- and a shell that puts both in one pipe reads a
    // buffer that empties when the run ends, so the failure would arrive
    // before the lines that led to it. Which is a lie about the order things
    // happened in, told by the machine that watched them happen.
    out_after(out);
    for (uint32_t i = 0; i < diags->count; i++) {
        const KestDiag *diag = &diags->items[i];
        if (!worth_saying(diags, diag)) {
            continue;
        }
        const KestSource *source = diag->source;

        out_says(out, "%s[%s]: ", severity_name(diag->severity), diag->code);
        kest_out_text(out, diag->message);
        out_byte(out, '\n');

        // One gutter for every frame of one diagnostic, so the source lines
        // line up with each other rather than each with itself.
        bool framed = source != NULL && diag->span.length != 0;
        int gutter = framed ? line_width(source, diag->span) : 0;
        for (uint8_t n = 0; n < diag->note_count; n++) {
            if (diag->notes[n].source == NULL) {
                continue;
            }
            int width = line_width(diag->notes[n].source, diag->notes[n].span);
            if (width > gutter) {
                gutter = width;
            }
        }

        if (framed) {
            render_frame(source, diag->span, diag->suggestion, gutter, out);
        } else {
            // A diagnostic about the program rather than about a file has
            // nowhere of its own to point at, and inventing somewhere would be
            // worse. Its notes have their own places and are the whole of what
            // it has to show.
            if (source != NULL) {
                kest_out_text(out, "  --> ");
                kest_out_text(out, source->path);
                out_byte(out, '\n');
            }
            if (diag->suggestion != NULL) {
                kest_out_text(out, "      ");
                kest_out_text(out, diag->suggestion);
                out_byte(out, '\n');
            }
        }
        for (uint8_t n = 0; n < diag->note_count; n++) {
            if (diag->notes[n].source == NULL) {
                continue;
            }
            render_frame(diag->notes[n].source, diag->notes[n].span,
                         diag->notes[n].label, gutter, out);
        }
        if (diag->left_out > 0) {
            out_says(out, "%*sand %u more place%s\n", gutter + 1, "",
                     diag->left_out, diag->left_out == 1 ? "" : "s");
        }
        out_byte(out, '\n');
    }
    // Last, because it is about the ones above it: what a run says when it ran
    // out is what it managed to say, and then that there was more. When there
    // is nothing above it, it is the whole of what happened.
    if (diags->starved) {
        // What it was about to say, before what it says about having had
        // nowhere to say it. A reader wants the program's problem first and
        // this machine's second, and the second without the first is a reader
        // sent to buy memory for a program that was over its own ceiling.
        if (diags->last_code[0] != '\0') {
            say_one(out, false, diags->last_code, diags->last_words);
        }
        char room[160];
        say_one(out, false, starved_code(diags),
                starved_says(diags, room, sizeof room));
    }
    // And what was not kept, for the same reason and in the same place: a
    // machine holds so much of what nobody has asked for and counts the rest,
    // and a list that stopped where a reader would take it for the end would
    // be the one thing a report must not be.
    if (diags->not_said > 0) {
        out_says(out, "and %u more since, which this machine did not keep\n\n",
                 diags->not_said);
    }
}

size_t kest_utf8_width(const char *bytes, size_t length, bool *whole) {
    *whole = false;
    if (length == 0) {
        return 0;
    }
    unsigned char lead = (unsigned char)bytes[0];
    if (lead < 0x80) {
        *whole = true;
        return 1;
    }
    // How many follow the lead, and the range the first of them may be in:
    // the narrower ones are what keep out a character written longer than it
    // needs, a surrogate and anything past U+10FFFF.
    size_t follow = 0;
    unsigned char low = 0x80;
    unsigned char high = 0xbf;
    if (lead >= 0xc2 && lead <= 0xdf) {
        follow = 1;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        follow = 2;
        low = lead == 0xe0 ? 0xa0 : 0x80;
        high = lead == 0xed ? 0x9f : 0xbf;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        follow = 3;
        low = lead == 0xf0 ? 0x90 : 0x80;
        high = lead == 0xf4 ? 0x8f : 0xbf;
    } else {
        return 1;
    }
    for (size_t at = 1; at <= follow; at++) {
        if (at == length) {
            return at;
        }
        unsigned char next = (unsigned char)bytes[at];
        if (next < low || next > high) {
            return at;
        }
        low = 0x80;
        high = 0xbf;
    }
    *whole = true;
    return follow + 1;
}

static void json_text(const char *text, KestOut *out) {
    json_bytes(text, strlen(text), out);
}

static void json_bytes(const char *text, size_t length, KestOut *out) {
    out_byte(out, '"');
    const unsigned char *end = (const unsigned char *)text + length;
    for (const unsigned char *p = (const unsigned char *)text; p < end; p++) {
        switch (*p) {
        case '"':
            kest_out_text(out, "\\\"");
            break;
        case '\\':
            kest_out_text(out, "\\\\");
            break;
        case '\n':
            kest_out_text(out, "\\n");
            break;
        case '\t':
            kest_out_text(out, "\\t");
            break;
        default:
            if (*p < 0x20) {
                out_says(out, "\\u%04x", *p);
            } else if (*p < 0x80) {
                out_byte(out, (char)*p);
            } else {
                bool whole = false;
                size_t width =
                    kest_utf8_width((const char *)p, (size_t)(end - p), &whole);
                if (whole) {
                    out_bytes(out, (const char *)p, width);
                } else {
                    kest_out_text(out, "\\ufffd");
                }
                p += width - 1;
            }
        }
    }
    out_byte(out, '"');
}

static void say_one(KestOut *out, bool as_json, const char *code,
                    const char *message) {
    out_after(out);
    if (!as_json) {
        out_says(out, "%s[%s]: ", severity_name(KEST_SEVERITY_ERROR), code);
        kest_out_text(out, message);
        out_byte(out, '\n');
        return;
    }
    out_says(out,
             "{\"schema\":%d,\"diagnostics\":[{\"severity\":\"%s\""
             ",\"code\":\"%s\"",
             KEST_JSON_SCHEMA, severity_name(KEST_SEVERITY_ERROR), code);
    kest_out_text(out, ",\"message\":");
    json_text(message, out);
    kest_out_text(out, "}],\"errors\":1}\n");
}

static void render_json(const KestDiags *diags, KestOut *out) {
    out_byte(out, '{');
    write_json(diags, out);
    kest_out_text(out, "}\n");
}

static void write_json(const KestDiags *diags, KestOut *out) {
    // First, and in every object every command writes, because this is the one
    // field a tool reads before it knows what the rest of them mean. It is
    // written here rather than at each command because every one of those goes
    // through this door: a command that wrote its own would be a command that
    // could forget.
    out_says(out, "\"schema\":%d,", KEST_JSON_SCHEMA);
    kest_out_text(out, "\"diagnostics\":[");
    uint32_t said = 0;
    for (uint32_t i = 0; i < diags->count; i++) {
        const KestDiag *diag = &diags->items[i];
        if (!worth_saying(diags, diag)) {
            continue;
        }
        const KestSource *source = diag->source;

        if (said++ > 0) {
            out_byte(out, ',');
        }
        out_says(out, "{\"severity\":\"%s\",\"code\":\"%s\"",
                 severity_name(diag->severity), diag->code);
        if (source != NULL) {
            kest_out_text(out, ",\"file\":");
            json_text(source->path, out);
            // A span with nothing in it is a diagnostic about the whole file,
            // which the words show as a path and no line. Saying `1:1` here
            // would be a place nobody chose, and a tool would draw it.
            if (diag->span.length > 0) {
                uint32_t line = 0;
                uint32_t column = 0;
                kest_source_locate(source, diag->span.offset, &line, &column);
                out_says(out,
                         ",\"line\":%u,\"column\":%u,\"offset\":%u,"
                         "\"length\":%u",
                         line, column, diag->span.offset, diag->span.length);
            }
        }
        kest_out_text(out, ",\"message\":");
        json_text(diag->message, out);
        if (diag->suggestion != NULL) {
            kest_out_text(out, ",\"suggestion\":");
            json_text(diag->suggestion, out);
        }
        if (diag->note_count > 0) {
            kest_out_text(out, ",\"notes\":[");
            for (uint8_t n = 0; n < diag->note_count; n++) {
                const KestNote *note = &diag->notes[n];
                out_says(out, "%s{", n > 0 ? "," : "");
                if (note->source != NULL) {
                    uint32_t note_line = 0;
                    uint32_t note_column = 0;
                    kest_source_locate(note->source, note->span.offset,
                                       &note_line, &note_column);
                    kest_out_text(out, "\"file\":");
                    json_text(note->source->path, out);
                    out_says(out, ",\"line\":%u,\"column\":%u,", note_line,
                             note_column);
                }
                kest_out_text(out, "\"message\":");
                json_text(note->label, out);
                out_byte(out, '}');
            }
            out_byte(out, ']');
        }
        if (diag->left_out > 0) {
            out_says(out, ",\"leftOut\":%u", diag->left_out);
        }
        out_byte(out, '}');
    }
    if (diags->starved) {
        // Written out here rather than made and put in the list, because
        // making one is what there was no room for. Two of them where there
        // are two things to say: what it was about to say, and that it had
        // nowhere to say it.
        char room[160];
        if (diags->last_code[0] != '\0') {
            out_says(out,
                     "%s{\"severity\":\"error\",\"code\":\"%s\",\"message\":",
                     diags->count > 0 ? "," : "", diags->last_code);
            json_text(diags->last_words, out);
            out_byte(out, '}');
            out_byte(out, ',');
        } else {
            kest_out_text(out, diags->count > 0 ? "," : "");
        }
        out_says(out, "{\"severity\":\"error\",\"code\":\"%s\",\"message\":",
                 starved_code(diags));
        json_text(starved_says(diags, room, sizeof room), out);
        out_byte(out, '}');
    }
    out_says(out, "],\"errors\":%u", diags->error_count);
    if (diags->not_said > 0) {
        out_says(out, ",\"notKept\":%u", diags->not_said);
    }
}

void kest_diags_out(const KestDiags *diags, KestOut *out, KestForm form) {
    if (form == KEST_FORM_JSON) {
        render_json(diags, out);
    } else {
        render(diags, out);
    }
    kest_out_end(out);
}

void kest_diags_say_out(KestOut *out, KestForm form, const char *code,
                        const char *message) {
    say_one(out, form == KEST_FORM_JSON, code, message);
    kest_out_end(out);
}

void kest_diags_render(const KestDiags *diags, FILE *file) {
    KestOut out;
    kest_diags_out(diags, kest_out_begin(&out, file, NULL, NULL),
                   KEST_FORM_TEXT);
}

void kest_diags_write_json(const KestDiags *diags, FILE *file) {
    KestOut out;
    write_json(diags, kest_out_begin(&out, file, NULL, NULL));
    kest_out_end(&out);
}

void kest_diags_say_one(FILE *file, bool as_json, const char *code,
                        const char *message) {
    KestOut out;
    kest_diags_say_out(kest_out_begin(&out, file, NULL, NULL),
                       as_json ? KEST_FORM_JSON : KEST_FORM_TEXT, code,
                       message);
}

void kest_json_text(const char *text, FILE *file) {
    kest_json_bytes(text, strlen(text), file);
}

void kest_json_bytes(const char *text, size_t length, FILE *file) {
    KestOut out;
    json_bytes(text, length, kest_out_begin(&out, file, NULL, NULL));
    kest_out_end(&out);
}

bool kest_diags_said(const KestDiags *diags, uint32_t from, bool starving,
                     uint32_t which, char *room, size_t space, KestSaid *said) {
    memset(said, 0, sizeof *said);
    for (uint32_t i = from; i < diags->count; i++) {
        const KestDiag *diag = &diags->items[i];
        if ((starving && diag->after_the_room) || which-- > 0) {
            continue;
        }
        said->code = diag->code;
        said->message = diag->message;
        if (diag->source != NULL) {
            said->file = diag->source->path;
            if (diag->span.length > 0) {
                kest_source_locate(diag->source, diag->span.offset, &said->line,
                                   &said->column);
            }
        }
        return true;
    }
    if (!starving) {
        return false;
    }
    if (diags->last_code[0] != '\0' && which-- == 0) {
        said->code = diags->last_code;
        said->message = diags->last_words;
        return true;
    }
    if (which != 0) {
        return false;
    }
    said->code = starved_code(diags);
    said->message = starved_says(diags, room, space);
    return true;
}

FILE *kest_scratch_file(void) {
#if defined(__wasi__)
    return NULL;
#else
    return tmpfile();
#endif
}

size_t kest_put(char *out, size_t room, size_t at, const char *format, ...) {
    if (room == 0) {
        return 0;
    }
    if (at >= room - 1) {
        out[room - 1] = '\0';
        return room - 1;
    }
    va_list args;
    va_start(args, format);
    int wrote = vsnprintf(out + at, room - at, format, args);
    va_end(args);
    if (wrote < 0) {
        out[at] = '\0';
        return at;
    }
    size_t end = at + (size_t)wrote;
    if (end < room) {
        return end;
    }
    // Cut where the last whole character ends. A name is any UTF-8, and a
    // list cut at the last byte that fit ended in half a character, which is
    // a message no reader decodes. What was there before `at` is whole
    // already. Still answered as full, so a list stops adding to it, with
    // noughts where the half was.
    size_t cut = room - 1;
    size_t lead = cut;
    while (lead > at && ((unsigned char)out[lead - 1] & 0xc0) == 0x80) {
        lead--;
    }
    if (lead > at) {
        unsigned char first = (unsigned char)out[lead - 1];
        size_t width = first >= 0xf0   ? 4
                       : first >= 0xe0 ? 3
                       : first >= 0xc0 ? 2
                                       : 1;
        if (cut - (lead - 1) < width) {
            memset(out + lead - 1, 0, cut - (lead - 1));
        }
    }
    return room - 1;
}
