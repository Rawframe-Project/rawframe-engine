// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The JSON reader. One pass checks the text and lays its values out in
// an array that doubles as they come. It is iterative: a stack of open
// containers, at most MANI_JSON_MAX_DEPTH deep, replaces recursion.

#include "json.h"

#include "allocator.h"
#include "decimal.h"
#include "fpenv.h"
#include "invariant.h"
#include "text.h"

#include <string.h>

// An object's brackets, by value: the family's source checks count braces
// in character literals as code.
enum
{
    kObjectOpen = 0x7B,
    kObjectClose = 0x7D,
};

// The values the array first holds, when the text is long enough for them.
#define FIRST_VALUES 1024u

typedef struct Scanner
{
    const uint8_t* text;
    size_t size;
    size_t at;
    const maniAllocator* allocator;
    maniJsonValue* values;
    uint32_t count;
    uint32_t capacity;
    uint32_t depth;
    // Why the scan stopped, once a step returned false.
    maniJsonResult failure;
    // Each open container: its value's index and its children so far.
    uint32_t open[MANI_JSON_MAX_DEPTH];
    uint32_t children[MANI_JSON_MAX_DEPTH];
} Scanner;

MANI_NODISCARD static MANI_NOINLINE MANI_COLD bool Fail(Scanner* s, maniJsonReason reason,
                                                        size_t offset)
{
    s->failure = (maniJsonResult){mani_errorFormat, reason, offset};
    return false;
}

static void SkipSpace(Scanner* s)
{
    while (s->at < s->size)
    {
        uint8_t c = s->text[s->at];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
        {
            return;
        }
        ++s->at;
    }
}

MANI_NODISCARD static bool At(const Scanner* s, uint8_t c)
{
    return s->at < s->size && s->text[s->at] == c;
}

MANI_NODISCARD static bool IsDigit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

// Twice the room for values, at most one a byte of the text.
MANI_NODISCARD static MANI_NOINLINE bool Grow(Scanner* s)
{
    uint64_t want = s->capacity == 0 ? FIRST_VALUES : 2 * (uint64_t)s->capacity;
    uint32_t capacity = (uint32_t)(want < s->size ? want : s->size);
    maniJsonValue* values = maniAllocate(s->allocator, capacity, sizeof(maniJsonValue), 8);
    if (values == NULL)
    {
        s->failure = (maniJsonResult){mani_errorCapacity, maniJsonReasonNone, 0};
        return false;
    }
    if (s->values != NULL)
    {
        memcpy(values, s->values, s->count * sizeof(maniJsonValue));
        maniRelease(s->allocator, s->values, s->capacity, sizeof(maniJsonValue), 8);
    }
    s->values = values;
    s->capacity = capacity;
    return true;
}

MANI_NODISCARD static bool Emit(Scanner* s, maniJsonKind kind, size_t start, size_t length,
                                uint32_t escaped)
{
    if (s->count == s->capacity && !Grow(s))
    {
        return false;
    }
    s->values[s->count] = (maniJsonValue){(uint32_t)kind, (uint32_t)start, (uint32_t)length, 0,
                                          s->count + 1,   escaped};
    ++s->count;
    return true;
}

static int32_t HexDigit(uint8_t c)
{
    if (IsDigit(c))
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

// Four hex digits after "\u" at `at`; -1 when they are not there.
static int32_t ReadUnit(const uint8_t* text, size_t size, size_t at)
{
    if (size - at < 6 || text[at] != '\\' || text[at + 1] != 'u')
    {
        return -1;
    }
    int32_t unit = 0;
    for (size_t k = 2; k < 6; ++k)
    {
        int32_t digit = HexDigit(text[at + k]);
        if (digit < 0)
        {
            return -1;
        }
        unit = unit * 16 + digit;
    }
    return unit;
}

// An escape at s->at (its backslash): checked, and stepped over.
MANI_NODISCARD static bool ScanEscape(Scanner* s)
{
    size_t start = s->at;
    if (s->size - start < 2)
    {
        return Fail(s, maniJsonReasonSyntax, s->size);
    }
    uint8_t c = s->text[start + 1];
    if (c != 'u')
    {
        if (strchr("\"\\/bfnrt", c) == NULL || c == 0)
        {
            return Fail(s, maniJsonReasonEscape, start);
        }
        s->at += 2;
        return true;
    }
    int32_t unit = ReadUnit(s->text, s->size, start);
    if (unit < 0)
    {
        return Fail(s, maniJsonReasonEscape, start);
    }
    s->at += 6;
    if (unit >= 0xDC00 && unit <= 0xDFFF)
    {
        return Fail(s, maniJsonReasonEscape, start);
    }
    if (unit >= 0xD800 && unit <= 0xDBFF)
    {
        int32_t low = ReadUnit(s->text, s->size, s->at);
        if (low < 0xDC00 || low > 0xDFFF)
        {
            return Fail(s, maniJsonReasonEscape, start);
        }
        s->at += 6;
    }
    return true;
}

// True when a byte of the word is not plain: below 0x20, above 0x7F, a
// quote or a backslash. Each test borrows only past a byte that fails it,
// so a word of plain bytes is never taken for another, in any byte order.
MANI_NODISCARD static bool HasSpecial(uint64_t word)
{
    const uint64_t kOnes = 0x0101010101010101u;
    uint64_t quote = word ^ (kOnes * '"');
    uint64_t backslash = word ^ (kOnes * '\\');
    uint64_t control = (word - kOnes * 0x20) & ~word;
    return ((word | control | ((quote - kOnes) & ~quote) | ((backslash - kOnes) & ~backslash)) &
            (kOnes * 0x80)) != 0;
}

// The end of the run of plain bytes at `at`, eight at a time while they
// last.
static size_t SkipPlain(const uint8_t* text, size_t size, size_t at)
{
    while (size - at >= 8)
    {
        uint64_t word = 0;
        memcpy(&word, text + at, 8);
        if (HasSpecial(word))
        {
            break;
        }
        at += 8;
    }
    while (at < size && text[at] >= 0x20 && text[at] < 0x80 && text[at] != '"' && text[at] != '\\')
    {
        ++at;
    }
    return at;
}

// A string at s->at (its opening quote), emitted as the span between the
// quotes, marked when it holds an escape.
MANI_NODISCARD static bool ScanString(Scanner* s)
{
    size_t start = ++s->at;
    uint32_t escaped = 0;
    while (s->at < s->size)
    {
        size_t at = SkipPlain(s->text, s->size, s->at);
        s->at = at;
        if (at == s->size)
        {
            break;
        }
        uint8_t c = s->text[s->at];
        if (c == '"')
        {
            ++s->at;
            return Emit(s, maniJsonString, start, at - start, escaped);
        }
        if (c < 0x20)
        {
            return Fail(s, maniJsonReasonControl, s->at);
        }
        if (c == '\\')
        {
            escaped = 1;
            if (!ScanEscape(s))
            {
                return false;
            }
            continue;
        }
        size_t step = c < 0x80 ? 1 : maniUtf8Sequence(s->text + s->at, s->size - s->at);
        if (step == 0)
        {
            return Fail(s, maniJsonReasonUtf8, s->at);
        }
        s->at += step;
    }
    return Fail(s, maniJsonReasonSyntax, s->size);
}

static void SkipDigits(Scanner* s)
{
    while (s->at < s->size && IsDigit(s->text[s->at]))
    {
        ++s->at;
    }
}

// An optional minus; 0, or a digit 1 to 9 and more digits; optionally a
// point and digits; optionally e or E, a sign, and digits.
MANI_NODISCARD static bool ScanNumber(Scanner* s)
{
    size_t start = s->at;
    s->at += At(s, '-') ? 1 : 0;
    if (At(s, '0'))
    {
        ++s->at;
    }
    else if (s->at < s->size && IsDigit(s->text[s->at]))
    {
        SkipDigits(s);
    }
    else
    {
        return Fail(s, maniJsonReasonSyntax, s->at);
    }
    if (At(s, '.'))
    {
        ++s->at;
        if (!(s->at < s->size && IsDigit(s->text[s->at])))
        {
            return Fail(s, maniJsonReasonSyntax, s->at);
        }
        SkipDigits(s);
    }
    if (At(s, 'e') || At(s, 'E'))
    {
        ++s->at;
        s->at += At(s, '+') || At(s, '-') ? 1 : 0;
        if (!(s->at < s->size && IsDigit(s->text[s->at])))
        {
            return Fail(s, maniJsonReasonSyntax, s->at);
        }
        SkipDigits(s);
    }
    return Emit(s, maniJsonNumber, start, s->at - start, 0);
}

MANI_NODISCARD static bool ScanLiteral(Scanner* s)
{
    static const char* const kWords[3] = {"null", "false", "true"};
    static const maniJsonKind kKinds[3] = {maniJsonNull, maniJsonFalse, maniJsonTrue};
    for (uint32_t i = 0; i < 3; ++i)
    {
        size_t length = strlen(kWords[i]);
        if (s->size - s->at >= length && memcmp(s->text + s->at, kWords[i], length) == 0)
        {
            s->at += length;
            return Emit(s, kKinds[i], s->at - length, length, 0);
        }
    }
    return Fail(s, maniJsonReasonSyntax, s->at);
}

// A member's name and its colon, leaving s->at at the value.
MANI_NODISCARD static bool ScanName(Scanner* s)
{
    if (!At(s, '"'))
    {
        return Fail(s, maniJsonReasonSyntax, s->at);
    }
    if (!ScanString(s))
    {
        return false;
    }
    SkipSpace(s);
    if (!At(s, ':'))
    {
        return Fail(s, maniJsonReasonSyntax, s->at);
    }
    ++s->at;
    SkipSpace(s);
    return true;
}

static void Close(Scanner* s)
{
    --s->depth;
    maniJsonValue* v = &s->values[s->open[s->depth]];
    v->length = (uint32_t)(s->at - v->start);
    v->count = s->children[s->depth];
    v->next = s->count;
}

MANI_NODISCARD static bool IsObject(const Scanner* s)
{
    return s->values[s->open[s->depth - 1]].kind == maniJsonObject;
}

// Opens an array or object at s->at; *valueNext tells the caller a value
// comes next (false: the container closed at once, empty).
MANI_NODISCARD static bool Open(Scanner* s, bool* valueNext)
{
    if (s->depth == MANI_JSON_MAX_DEPTH)
    {
        return Fail(s, maniJsonReasonDepth, s->at);
    }
    uint8_t bracket = s->text[s->at];
    s->open[s->depth] = s->count;
    s->children[s->depth++] = 0;
    if (!Emit(s, bracket == kObjectOpen ? maniJsonObject : maniJsonArray, s->at, 0, 0))
    {
        return false;
    }
    ++s->at;
    SkipSpace(s);
    if (At(s, bracket == kObjectOpen ? kObjectClose : ']'))
    {
        ++s->at;
        Close(s);
        *valueNext = false;
        return true;
    }
    *valueNext = true;
    return bracket == kObjectOpen ? ScanName(s) : true;
}

// One value at s->at; *valueNext as Open's.
MANI_NODISCARD static bool ScanValue(Scanner* s, bool* valueNext)
{
    *valueNext = false;
    if (s->at >= s->size)
    {
        return Fail(s, maniJsonReasonSyntax, s->at);
    }
    uint8_t c = s->text[s->at];
    if (c == kObjectOpen || c == '[')
    {
        return Open(s, valueNext);
    }
    if (c == '"')
    {
        return ScanString(s);
    }
    if (c == '-' || IsDigit(c))
    {
        return ScanNumber(s);
    }
    return ScanLiteral(s);
}

// After a value: a comma and the next value, or closing brackets. *done
// when the outermost value ended and only space follows.
MANI_NODISCARD static bool AfterValue(Scanner* s, bool* done)
{
    for (;;)
    {
        SkipSpace(s);
        if (s->depth == 0)
        {
            *done = true;
            return s->at == s->size ? true : Fail(s, maniJsonReasonSyntax, s->at);
        }
        ++s->children[s->depth - 1];
        bool object = IsObject(s);
        if (At(s, ','))
        {
            ++s->at;
            SkipSpace(s);
            *done = false;
            return object ? ScanName(s) : true;
        }
        if (!At(s, object ? kObjectClose : ']'))
        {
            return Fail(s, maniJsonReasonSyntax, s->at);
        }
        ++s->at;
        Close(s);
    }
}

MANI_NODISCARD static bool Scan(Scanner* s)
{
    s->at = s->size >= 3 && memcmp(s->text, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0;
    SkipSpace(s);
    for (;;)
    {
        bool valueNext = false;
        if (!ScanValue(s, &valueNext))
        {
            return false;
        }
        if (valueNext)
        {
            continue;
        }
        bool done = false;
        if (!AfterValue(s, &done))
        {
            return false;
        }
        if (done)
        {
            return true;
        }
    }
}

maniJsonResult maniReadJson(const maniAllocator* allocator, const uint8_t* text, size_t size,
                            maniJson* jsonOut)
{
    *jsonOut = (maniJson){0};
    if (size >= UINT32_MAX)
    {
        return (maniJsonResult){mani_errorFormat, maniJsonReasonSize, UINT32_MAX};
    }
    // The stack of open containers is written as they open.
    Scanner s;
    s.text = text;
    s.size = size;
    s.at = 0;
    s.allocator = allocator;
    s.values = NULL;
    s.count = 0;
    s.capacity = 0;
    s.depth = 0;
    s.failure = (maniJsonResult){mani_success, maniJsonReasonNone, 0};
    if (!Scan(&s))
    {
        maniRelease(allocator, s.values, s.capacity, sizeof(maniJsonValue), 8);
        return s.failure;
    }
    *jsonOut = (maniJson){text, s.values, s.count, s.capacity};
    return s.failure;
}

void maniReleaseJson(const maniAllocator* allocator, maniJson* json)
{
    maniRelease(allocator, json->values, json->capacity, sizeof(maniJsonValue), 8);
    *json = (maniJson){0};
}

// One decoded code point of a checked string at *at, as UTF-8 into out;
// returns its byte count.
static size_t DecodeNext(const uint8_t* raw, size_t length, size_t* at, uint8_t out[4])
{
    uint8_t c = raw[*at];
    if (c != '\\')
    {
        size_t step = c < 0x80 ? 1 : maniUtf8Sequence(raw + *at, length - *at);
        memcpy(out, raw + *at, step);
        *at += step;
        return step;
    }
    uint8_t e = raw[*at + 1];
    if (e != 'u')
    {
        static const char kFrom[] = "\"\\/bfnrt";
        static const char kTo[] = "\"\\/\b\f\n\r\t";
        out[0] = (uint8_t)kTo[strchr(kFrom, e) - kFrom];
        *at += 2;
        return 1;
    }
    uint32_t point = (uint32_t)ReadUnit(raw, length, *at);
    *at += 6;
    if (point >= 0xD800 && point <= 0xDBFF)
    {
        uint32_t low = (uint32_t)ReadUnit(raw, length, *at);
        *at += 6;
        point = 0x10000 + ((point - 0xD800) << 10) + (low - 0xDC00);
    }
    if (point < 0x80)
    {
        out[0] = (uint8_t)point;
        return 1;
    }
    if (point < 0x800)
    {
        out[0] = (uint8_t)(0xC0 | (point >> 6));
        out[1] = (uint8_t)(0x80 | (point & 0x3F));
        return 2;
    }
    if (point < 0x10000)
    {
        out[0] = (uint8_t)(0xE0 | (point >> 12));
        out[1] = (uint8_t)(0x80 | ((point >> 6) & 0x3F));
        out[2] = (uint8_t)(0x80 | (point & 0x3F));
        return 3;
    }
    out[0] = (uint8_t)(0xF0 | (point >> 18));
    out[1] = (uint8_t)(0x80 | ((point >> 12) & 0x3F));
    out[2] = (uint8_t)(0x80 | ((point >> 6) & 0x3F));
    out[3] = (uint8_t)(0x80 | (point & 0x3F));
    return 4;
}

MANI_NODISCARD static bool IsKind(const maniJson* json, uint32_t value, maniJsonKind kind)
{
    return value < json->count && json->values[value].kind == (uint32_t)kind;
}

bool maniJsonStringEquals(const maniJson* json, uint32_t string, const char* bytes, size_t length)
{
    if (!IsKind(json, string, maniJsonString))
    {
        return false;
    }
    const maniJsonValue* v = &json->values[string];
    const uint8_t* raw = json->text + v->start;
    // Escapes only shorten a string, and without one it is its bytes.
    if (v->length < length)
    {
        return false;
    }
    if (v->escaped == 0)
    {
        return v->length == length && memcmp(raw, bytes, length) == 0;
    }
    size_t at = 0;
    size_t matched = 0;
    while (at < v->length)
    {
        uint8_t unit[4];
        size_t n = DecodeNext(raw, v->length, &at, unit);
        if (length - matched < n || memcmp(bytes + matched, unit, n) != 0)
        {
            return false;
        }
        matched += n;
    }
    return matched == length;
}

size_t maniJsonStringDecode(const maniJson* json, uint32_t string, uint8_t* out, size_t capacity)
{
    if (!IsKind(json, string, maniJsonString))
    {
        return 0;
    }
    const maniJsonValue* v = &json->values[string];
    const uint8_t* raw = json->text + v->start;
    size_t at = 0;
    size_t written = 0;
    while (at < v->length)
    {
        // A run without escapes as it stands (the scan checked its UTF-8),
        // when it fits; else a code point at a time, none split.
        const uint8_t* slash = memchr(raw + at, '\\', v->length - at);
        size_t run = (slash != NULL ? (size_t)(slash - raw) : v->length) - at;
        if (run > 0 && run <= capacity - written)
        {
            memcpy(out + written, raw + at, run);
            written += run;
            at += run;
            continue;
        }
        uint8_t unit[4];
        size_t n = DecodeNext(raw, v->length, &at, unit);
        if (capacity - written < n)
        {
            break;
        }
        memcpy(out + written, unit, n);
        written += n;
    }
    return written;
}

uint32_t maniJsonFind(const maniJson* json, uint32_t object, const char* name, size_t length)
{
    if (!IsKind(json, object, maniJsonObject))
    {
        return MANI_JSON_NONE;
    }
    const maniJsonValue* values = json->values;
    const uint8_t* text = json->text;
    uint32_t found = MANI_JSON_NONE;
    uint32_t key = object + 1;
    for (uint32_t left = values[object].count; left > 0; --left)
    {
        // A key without an escape is its bytes: its length, its first
        // byte, then the rest; one with an escape is decoded to compare.
        const maniJsonValue* k = &values[key];
        const uint8_t* raw = text + k->start;
        bool equal = k->escaped != 0 ? maniJsonStringEquals(json, key, name, length)
                                     : k->kind == maniJsonString && k->length == length &&
                                           (length == 0 || (raw[0] == (uint8_t)name[0] &&
                                                            memcmp(raw, name, length) == 0));
        if (equal)
        {
            found = key + 1;
        }
        key = values[key + 1].next;
    }
    return found;
}

bool maniJsonBinary(const maniJson* json, uint32_t number, maniBinaryFormat format,
                    uint64_t* bitsOut)
{
    if (!IsKind(json, number, maniJsonNumber))
    {
        return false;
    }
    const maniJsonValue* v = &json->values[number];
    return maniDecimalToBinary((const char*)json->text + v->start, v->length, format, bitsOut);
}

bool maniJsonInteger(const maniJson* json, uint32_t number, int64_t minimum, int64_t maximum,
                     int64_t* valueOut)
{
    if (!IsKind(json, number, maniJsonNumber))
    {
        return false;
    }
    const maniJsonValue* v = &json->values[number];
    return maniDecimalToInteger((const char*)json->text + v->start, v->length, minimum, maximum,
                                valueOut);
}
