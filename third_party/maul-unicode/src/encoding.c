// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Validation, decoding, encoding and conversion of UTF-8, UTF-16 and
// UTF-32. Every loop advances by at least one code unit per step, so
// hostile input costs time proportional to its length and nothing more.

#include "encoding.h"

#include "invariant.h"

#include "maul-unicode/encoding.h"

#include <string.h>

muniResult muniStepUtf8Slow(const uint8_t* bytes, size_t length, uint32_t* codePointOut,
                            size_t* sizeOut)
{
    uint8_t first = bytes[0];
    *codePointOut = MUNI_REPLACEMENT_CHARACTER;
    *sizeOut = 1;
    if (first < 0x80)
    {
        *codePointOut = first;
        return muni_success;
    }
    muniUtf8Lead lead;
    muniResult status = muniClassifyUtf8Lead(first, &lead);
    if (status != muni_success)
    {
        return status;
    }
    uint32_t codePoint = lead.payload;
    for (size_t i = 1; i <= lead.continuations; i++)
    {
        *sizeOut = i;
        if (i >= length)
        {
            return muni_errorUtf8Truncated;
        }
        uint8_t byte = bytes[i];
        uint8_t low = i == 1 ? lead.low : 0x80;
        uint8_t high = i == 1 ? lead.high : 0xBF;
        if (byte < low || byte > high)
        {
            bool continuation = byte >= 0x80 && byte <= 0xBF;
            if (i == 1 && continuation)
            {
                return byte < low ? lead.belowLow : lead.aboveHigh;
            }
            return muni_errorUtf8Continuation;
        }
        codePoint = (codePoint << 6) | (byte & 0x3Fu);
    }
    *codePointOut = codePoint;
    *sizeOut = lead.continuations + 1;
    return muni_success;
}

MUNI_NODISCARD static bool IsHighSurrogate(uint32_t unit)
{
    return unit >= 0xD800 && unit <= 0xDBFF;
}

MUNI_NODISCARD static bool IsLowSurrogate(uint32_t unit)
{
    return unit >= 0xDC00 && unit <= 0xDFFF;
}

// The length of the run of ASCII bytes at the start of bytes, found eight
// bytes at a time.
static size_t AsciiPrefix(const uint8_t* bytes, size_t length)
{
    size_t offset = 0;
    while (length - offset >= 8)
    {
        uint64_t word;
        memcpy(&word, bytes + offset, sizeof(word));
        if ((word & 0x8080808080808080ull) != 0)
        {
            break;
        }
        offset += 8;
    }
    while (offset < length && bytes[offset] < 0x80)
    {
        offset += 1;
    }
    return offset;
}

// Validation runs a shift-based DFA over byte classes: a class's row
// holds, at the bit offset of each state, the offset of the next state,
// so each byte costs one shift, with no branch. Only a run that ends in
// an error goes through the exact decoder, which names the error. The
// method is Per Vognsen's; the classes and the states are ours.
enum
{
    Accept = 0,
    Reject = 6,
    Need1 = 12, // one continuation byte, 0x80 to 0xBF, is missing
    Need2 = 18,
    Need3 = 24,
    AfterE0 = 30, // a continuation from 0xA0 to 0xBF, then one more
    AfterEd = 36, // 0x80 to 0x9F, then one more
    AfterF0 = 42, // 0x90 to 0xBF, then two more
    AfterF4 = 48, // 0x80 to 0x8F, then two more
};

#define ROW(accept, need1, need2, need3, afterE0, afterEd, afterF0, afterF4)                       \
    ((uint64_t)(accept) << Accept | (uint64_t)Reject << Reject | (uint64_t)(need1) << Need1 |      \
     (uint64_t)(need2) << Need2 | (uint64_t)(need3) << Need3 | (uint64_t)(afterE0) << AfterE0 |    \
     (uint64_t)(afterEd) << AfterEd | (uint64_t)(afterF0) << AfterF0 |                             \
     (uint64_t)(afterF4) << AfterF4)
#define LEAD(next) ROW(next, Reject, Reject, Reject, Reject, Reject, Reject, Reject)

static const uint64_t s_rows[12] = {
    LEAD(Accept),                                                    // 0x00 to 0x7F
    ROW(Reject, Accept, Need1, Need2, Reject, Need1, Reject, Need2), // 0x80 to 0x8F
    ROW(Reject, Accept, Need1, Need2, Reject, Need1, Need2, Reject), // 0x90 to 0x9F
    ROW(Reject, Accept, Need1, Need2, Need1, Reject, Need2, Reject), // 0xA0 to 0xBF
    LEAD(Need1),                                                     // 0xC2 to 0xDF
    LEAD(AfterE0),                                                   // 0xE0
    LEAD(Need2),                                                     // 0xE1 to 0xEC, 0xEE, 0xEF
    LEAD(AfterEd),                                                   // 0xED
    LEAD(AfterF0),                                                   // 0xF0
    LEAD(Need3),                                                     // 0xF1 to 0xF3
    LEAD(AfterF4),                                                   // 0xF4
    LEAD(Reject),                                                    // 0xC0, 0xC1, 0xF5 to 0xFF
};

// The class of each byte: its row in s_rows.
static const uint8_t s_classes[256] = {
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x00
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x10
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x20
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x30
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x40
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x50
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x60
    0,  0,  0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  // 0x70
    1,  1,  1, 1, 1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  // 0x80
    2,  2,  2, 2, 2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  // 0x90
    3,  3,  3, 3, 3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  // 0xA0
    3,  3,  3, 3, 3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  // 0xB0
    11, 11, 4, 4, 4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  // 0xC0
    4,  4,  4, 4, 4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  4,  // 0xD0
    5,  6,  6, 6, 6,  6,  6,  6,  6,  6,  6,  6,  6,  7,  6,  6,  // 0xE0
    8,  9,  9, 9, 10, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, // 0xF0
};

// The bytes the DFA takes between checks for an error.
#define CHUNK 32

// The first error at or after start, a code point boundary, by the exact
// decoder. muniValidateUtf8 calls it only when its DFA rejected the text
// from start or stopped inside a sequence, and the decoder refuses the
// same text, so it always finds an error.
static muniTextResult FindError(const uint8_t* text, size_t length, size_t start)
{
    size_t offset = start;
    while (offset < length)
    {
        uint32_t codePoint;
        size_t size;
        muniResult status = muniStepUtf8(text + offset, length - offset, &codePoint, &size);
        if (status != muni_success)
        {
            return (muniTextResult){status, offset};
        }
        offset += size;
    }
    MUNI_ASSERT(false);
    return (muniTextResult){muni_success, length};
}

muniTextResult muniValidateUtf8(const char* bytes, size_t length)
{
    if (bytes == nullptr && length != 0)
    {
        return (muniTextResult){muni_errorInvalid, 0};
    }
    const uint8_t* text = (const uint8_t*)bytes;
    uint64_t state = Accept;
    size_t boundary = 0; // where the DFA last stood between code points
    size_t offset = 0;
    while (offset < length)
    {
        if ((state & 63) == Accept)
        {
            boundary = offset;
            offset += AsciiPrefix(text + offset, length - offset);
        }
        size_t end = length - offset > CHUNK ? offset + CHUNK : length;
        for (; offset < end; offset++)
        {
            // Only the low six bits of the shift count matter, which the
            // shift instructions of x86 and ARM take for free.
            state = s_rows[s_classes[text[offset]]] >> (state & 63);
        }
        if ((state & 63) == Reject)
        {
            return FindError(text, length, boundary);
        }
    }
    if ((state & 63) != Accept)
    {
        return FindError(text, length, boundary);
    }
    return (muniTextResult){muni_success, length};
}

// Decodes the code point at the start of length (at least 1) units: a
// surrogate pair takes two, anything else one, and an unpaired surrogate
// gives U+FFFD and muni_errorUtf16Surrogate.
static muniResult StepUtf16(const uint16_t* units, size_t length, uint32_t* codePointOut,
                            size_t* sizeOut)
{
    uint32_t unit = units[0];
    *sizeOut = 1;
    if ((unit & 0xF800) != 0xD800) // no surrogate, as most units
    {
        *codePointOut = unit;
        return muni_success;
    }
    if (IsHighSurrogate(unit) && length > 1 && IsLowSurrogate(units[1]))
    {
        *codePointOut = 0x10000 + ((unit - 0xD800) << 10) + (units[1] - 0xDC00u);
        *sizeOut = 2;
        return muni_success;
    }
    *codePointOut = MUNI_REPLACEMENT_CHARACTER;
    return muni_errorUtf16Surrogate;
}

muniTextResult muniValidateUtf16(const uint16_t* units, size_t length)
{
    if (units == nullptr && length != 0)
    {
        return (muniTextResult){muni_errorInvalid, 0};
    }
    size_t offset = 0;
    while (offset < length)
    {
        uint32_t codePoint;
        size_t size;
        muniResult status = StepUtf16(units + offset, length - offset, &codePoint, &size);
        if (status != muni_success)
        {
            return (muniTextResult){status, offset};
        }
        offset += size;
    }
    return (muniTextResult){muni_success, length};
}

muniResult muniDecodeUtf8(const char* bytes, size_t length, uint32_t* codePointOut, size_t* sizeOut)
{
    if (bytes == nullptr || length == 0 || codePointOut == nullptr || sizeOut == nullptr)
    {
        return muni_errorInvalid;
    }
    return muniStepUtf8((const uint8_t*)bytes, length, codePointOut, sizeOut);
}

muniResult muniDecodeUtf16(const uint16_t* units, size_t length, uint32_t* codePointOut,
                           size_t* sizeOut)
{
    if (units == nullptr || length == 0 || codePointOut == nullptr || sizeOut == nullptr)
    {
        return muni_errorInvalid;
    }
    return StepUtf16(units, length, codePointOut, sizeOut);
}

// Writes the UTF-8 form of a scalar value into four bytes and returns its
// length.
static size_t EncodeUtf8Unchecked(uint32_t codePoint, uint8_t* bytes)
{
    if (codePoint < 0x80)
    {
        bytes[0] = (uint8_t)codePoint;
        return 1;
    }
    if (codePoint < 0x800)
    {
        bytes[0] = (uint8_t)(0xC0 | (codePoint >> 6));
        bytes[1] = (uint8_t)(0x80 | (codePoint & 0x3F));
        return 2;
    }
    if (codePoint < 0x10000)
    {
        bytes[0] = (uint8_t)(0xE0 | (codePoint >> 12));
        bytes[1] = (uint8_t)(0x80 | ((codePoint >> 6) & 0x3F));
        bytes[2] = (uint8_t)(0x80 | (codePoint & 0x3F));
        return 3;
    }
    bytes[0] = (uint8_t)(0xF0 | (codePoint >> 18));
    bytes[1] = (uint8_t)(0x80 | ((codePoint >> 12) & 0x3F));
    bytes[2] = (uint8_t)(0x80 | ((codePoint >> 6) & 0x3F));
    bytes[3] = (uint8_t)(0x80 | (codePoint & 0x3F));
    return 4;
}

muniResult muniEncodeUtf8(uint32_t codePoint, char* bytesOut, size_t capacity, size_t* sizeOut)
{
    if ((bytesOut == nullptr && capacity != 0) || sizeOut == nullptr || codePoint > 0x10FFFF ||
        (codePoint >= 0xD800 && codePoint <= 0xDFFF))
    {
        return muni_errorInvalid;
    }
    uint8_t encoded[4];
    size_t size = EncodeUtf8Unchecked(codePoint, encoded);
    *sizeOut = size;
    if (size > capacity)
    {
        return muni_errorCapacity;
    }
    memcpy(bytesOut, encoded, size);
    return muni_success;
}

// The next code point of a UTF-8 text for a conversion: decodes one
// sequence, and in replace mode turns an error into U+FFFD.
static muniResult NextFromUtf8(const uint8_t* text, size_t length, size_t offset,
                               muniConvertMode mode, uint32_t* codePointOut, size_t* sizeOut)
{
    muniResult status = muniStepUtf8(text + offset, length - offset, codePointOut, sizeOut);
    return status != muni_success && mode == muni_convertReplace ? muni_success : status;
}

// SIZE_MAX as needed stands for a count that does not fit in size_t.
// stopped is the offset of the first code point not written, the input's
// length when all were.
static muniTextResult Finish(size_t needed, size_t capacity, size_t stopped, size_t* neededOut)
{
    *neededOut = needed;
    bool fits = needed <= capacity && needed != SIZE_MAX;
    return (muniTextResult){fits ? muni_success : muni_errorCapacity, stopped};
}

MUNI_NODISCARD static bool BadArguments(const void* input, size_t length, const void* output,
                                        size_t capacity, muniConvertMode mode,
                                        const size_t* neededOut)
{
    return (input == nullptr && length != 0) || (output == nullptr && capacity != 0) ||
           neededOut == nullptr || (uint32_t)mode > muni_convertReplace;
}

muniTextResult muniConvertUtf8ToUtf16(const char* bytes, size_t length, muniConvertMode mode,
                                      uint16_t* unitsOut, size_t capacity, size_t* neededOut)
{
    if (BadArguments(bytes, length, unitsOut, capacity, mode, neededOut))
    {
        return (muniTextResult){muni_errorInvalid, 0};
    }
    const uint8_t* text = (const uint8_t*)bytes;
    size_t needed = 0;
    size_t stopped = length;
    size_t offset = 0;
    while (offset < length)
    {
        uint32_t codePoint;
        size_t size;
        muniResult status = NextFromUtf8(text, length, offset, mode, &codePoint, &size);
        if (status != muni_success)
        {
            *neededOut = needed;
            return (muniTextResult){status, offset};
        }
        if (codePoint >= 0x10000)
        {
            if (needed + 2 <= capacity)
            {
                unitsOut[needed] = (uint16_t)(0xD800 + ((codePoint - 0x10000) >> 10));
                unitsOut[needed + 1] = (uint16_t)(0xDC00 + ((codePoint - 0x10000) & 0x3FF));
            }
            else if (stopped == length)
            {
                stopped = offset;
            }
            needed += 2;
        }
        else
        {
            if (needed < capacity)
            {
                unitsOut[needed] = (uint16_t)codePoint;
            }
            else if (stopped == length)
            {
                stopped = offset;
            }
            needed += 1;
        }
        offset += size;
    }
    return Finish(needed, capacity, stopped, neededOut);
}

muniTextResult muniConvertUtf16ToUtf8(const uint16_t* units, size_t length, muniConvertMode mode,
                                      char* bytesOut, size_t capacity, size_t* neededOut)
{
    if (BadArguments(units, length, bytesOut, capacity, mode, neededOut))
    {
        return (muniTextResult){muni_errorInvalid, 0};
    }
    size_t needed = 0;
    size_t stopped = length;
    size_t offset = 0;
    while (offset < length)
    {
        uint32_t codePoint;
        size_t size;
        muniResult status = StepUtf16(units + offset, length - offset, &codePoint, &size);
        if (status != muni_success && mode == muni_convertStrict)
        {
            *neededOut = needed;
            return (muniTextResult){status, offset};
        }
        uint8_t encoded[4];
        size_t encodedSize = EncodeUtf8Unchecked(codePoint, encoded);
        // Three bytesOut for each unit can pass SIZE_MAX on 32-bit targets.
        bool overflows = needed > SIZE_MAX - 1 - encodedSize;
        if (!overflows && needed + encodedSize <= capacity)
        {
            memcpy(bytesOut + needed, encoded, encodedSize);
        }
        else if (stopped == length)
        {
            stopped = offset;
        }
        needed = overflows ? SIZE_MAX : needed + encodedSize;
        offset += size;
    }
    return Finish(needed, capacity, stopped, neededOut);
}

muniTextResult muniConvertUtf8ToUtf32(const char* bytes, size_t length, muniConvertMode mode,
                                      uint32_t* codePointsOut, size_t capacity, size_t* neededOut)
{
    if (BadArguments(bytes, length, codePointsOut, capacity, mode, neededOut))
    {
        return (muniTextResult){muni_errorInvalid, 0};
    }
    const uint8_t* text = (const uint8_t*)bytes;
    size_t needed = 0;
    size_t stopped = length;
    size_t offset = 0;
    while (offset < length)
    {
        uint32_t codePoint;
        size_t size;
        muniResult status = NextFromUtf8(text, length, offset, mode, &codePoint, &size);
        if (status != muni_success)
        {
            *neededOut = needed;
            return (muniTextResult){status, offset};
        }
        if (needed < capacity)
        {
            codePointsOut[needed] = codePoint;
        }
        else if (stopped == length)
        {
            stopped = offset;
        }
        needed += 1;
        offset += size;
    }
    return Finish(needed, capacity, stopped, neededOut);
}

muniTextResult muniConvertUtf32ToUtf8(const uint32_t* codePoints, size_t length,
                                      muniConvertMode mode, char* bytesOut, size_t capacity,
                                      size_t* neededOut)
{
    if (BadArguments(codePoints, length, bytesOut, capacity, mode, neededOut))
    {
        return (muniTextResult){muni_errorInvalid, 0};
    }
    size_t needed = 0;
    size_t stopped = length;
    for (size_t offset = 0; offset < length; offset++)
    {
        uint32_t codePoint = codePoints[offset];
        if (codePoint > 0x10FFFF || IsHighSurrogate(codePoint) || IsLowSurrogate(codePoint))
        {
            if (mode == muni_convertStrict)
            {
                *neededOut = needed;
                return (muniTextResult){muni_errorUtf32Value, offset};
            }
            codePoint = MUNI_REPLACEMENT_CHARACTER;
        }
        uint8_t encoded[4];
        size_t encodedSize = EncodeUtf8Unchecked(codePoint, encoded);
        if (needed + encodedSize <= capacity)
        {
            memcpy(bytesOut + needed, encoded, encodedSize);
        }
        else if (stopped == length)
        {
            stopped = offset;
        }
        needed += encodedSize;
    }
    return Finish(needed, capacity, stopped, neededOut);
}

// The length the text from start has once each maximal ill-formed subpart
// is U+FFFD, three bytes, or SIZE_MAX when that does not fit in size_t. A
// subpart is one to three bytes, so the text only grows.
static size_t RepairedLength(const uint8_t* text, size_t length, size_t start)
{
    size_t repaired = length;
    size_t offset = start;
    while (offset < length)
    {
        uint32_t codePoint;
        size_t size;
        if (muniStepUtf8(text + offset, length - offset, &codePoint, &size) != muni_success)
        {
            MUNI_ASSERT(size <= 3);
            size_t growth = 3 - size;
            if (repaired > SIZE_MAX - growth)
            {
                return SIZE_MAX;
            }
            repaired += growth;
        }
        offset += size;
    }
    return repaired;
}

muniResult muniRepairUtf8(char* bytes, size_t length, size_t capacity, size_t* lengthOut)
{
    if ((bytes == nullptr && capacity != 0) || capacity < length || lengthOut == nullptr)
    {
        return muni_errorInvalid;
    }
    muniTextResult valid = muniValidateUtf8(bytes, length);
    if (valid.status == muni_success)
    {
        *lengthOut = length;
        return muni_success;
    }
    uint8_t* text = (uint8_t*)bytes;
    size_t first = valid.offset;
    size_t repaired = RepairedLength(text, length, first);
    if (repaired > capacity)
    {
        *lengthOut = repaired;
        return muni_errorCapacity;
    }
    // The text from the first error moves to the end of the repaired
    // length and is rewritten forward from there. The bytes written up to
    // any point are the bytes read so far plus their growth, and the
    // growth so far is at most the whole growth, the distance moved, so
    // the writer never passes the reader.
    size_t shift = repaired - length;
    memmove(text + first + shift, text + first, length - first);
    size_t read = first + shift;
    size_t written = first;
    while (read < repaired)
    {
        uint32_t codePoint;
        size_t size;
        if (muniStepUtf8(text + read, repaired - read, &codePoint, &size) == muni_success)
        {
            memmove(text + written, text + read, size);
            written += size;
        }
        else
        {
            text[written] = 0xEF;
            text[written + 1] = 0xBF;
            text[written + 2] = 0xBD;
            written += 3;
        }
        read += size;
        MUNI_ASSERT(written <= read);
    }
    MUNI_ASSERT(written == repaired);
    *lengthOut = repaired;
    return muni_success;
}
