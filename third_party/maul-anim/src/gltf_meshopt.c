// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (C) 2016-2026, by Arseny Kapoulkine (meshoptimizer)
//
// The decoders follow KHR_meshopt_compression's Appendix A, which holds
// EXT_meshopt_compression's streams as its version 0, read byte by byte
// against the stream's bounds: attribute blocks end where the tail's
// padding starts, triangle and index data where their tails start, and
// a stream that ends early or leaves bytes is invalid. The FIFOs count
// their writes, so reading an entry never written is invalid; the code
// table, the channel modes and LEB128 values are checked as the
// specification says. The filters follow Appendix B's formulas in
// binary32 in their order; out-of-range results of invalid input are
// clamped, never converted out of range.
//
// Altered from meshoptimizer's decoders (indexcodec.cpp and
// vertexcodec.cpp) in part.
// Theirs: the steps of the triangle codes, and spare bytes read without a
// branch.
// Ours: the bounds and refusals of the specification, the FIFOs' counts,
// and the filters from the specification's formulas.
// Their index codec is based, as they say, on Fabian Giesen's "Simple
// lossless index buffer compression" (2013) and Conor Stokes's "Vertex
// Cache Optimised Index Buffer Compression" (2014).
// Their license is in LICENSES/MIT-meshoptimizer.txt.

#include "gltf_meshopt.h"

#include "bytes.h"
#include "invariant.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// The triangle loop is compiled for each index width, which a compiler
// left to choose shares once it grows.
#if defined(_MSC_VER) && !defined(__clang__)
#define MANI_ALWAYS_INLINE __forceinline
#else
#define MANI_ALWAYS_INLINE inline __attribute__((always_inline))
#endif

#define GROUP     16u
#define MAX_BLOCK 256u

// Bounds a stream is read within.
typedef struct Reader
{
    const uint8_t* at;
    const uint8_t* end;
} Reader;

// A group's deltas at 1, 2 or 4 bits from p with its spare bytes from
// extra, which has a whole group's bytes ahead of it: each spare byte is
// read and taken only for a sentinel, as meshoptimizer's scalar path.
static inline const uint8_t* Unpack(const uint8_t* p, const uint8_t* extra, int bits, uint8_t* out)
{
    uint32_t b = (uint32_t)bits;
    uint32_t sentinel = (1u << b) - 1u;
    uint32_t per = 8u / b;
    for (uint32_t i = 0; i < GROUP / per; ++i)
    {
        uint32_t byte = p[i];
        for (uint32_t k = 0; k < per; ++k)
        {
            // 1-bit deltas from the least significant bit, wider ones from
            // the most.
            uint32_t v = b == 1u ? (byte >> k) & 1u : (byte >> (8u - b * (k + 1u))) & sentinel;
            uint32_t taken = v == sentinel ? 1u : 0u;
            out[i * per + k] = taken != 0 ? *extra : (uint8_t)v;
            extra += taken;
        }
    }
    return extra;
}

// One group of 16 byte deltas at bits each (0, 1, 2, 4 or 8), a delta of
// all ones taking the next byte after the packed ones.
MANI_NODISCARD static bool Group(Reader* r, int bits, uint8_t* out)
{
    if (bits == 0)
    {
        memset(out, 0, GROUP);
        return true;
    }
    size_t packed = (size_t)bits * GROUP / 8u;
    if ((size_t)(r->end - r->at) < packed)
    {
        return false;
    }
    const uint8_t* p = r->at;
    const uint8_t* extra = p + packed;
    if (bits == 8)
    {
        memcpy(out, p, GROUP);
        r->at = extra;
        return true;
    }
    // The widths come from Block's tables, which hold no other.
    MANI_ASSERT(bits == 1 || bits == 2 || bits == 4);
    if ((size_t)(r->end - extra) >= GROUP)
    {
        // A constant width each, so each unpacks with constant shifts.
        r->at = bits == 1   ? Unpack(p, extra, 1, out)
                : bits == 2 ? Unpack(p, extra, 2, out)
                            : Unpack(p, extra, 4, out);
        return true;
    }
    uint32_t sentinel = (1u << bits) - 1u;
    uint32_t per = 8u / (uint32_t)bits;
    for (uint32_t k = 0; k < GROUP; ++k)
    {
        // 1-bit deltas from the least significant bit, wider ones from the
        // most.
        uint32_t shift = bits == 1 ? k % 8u : 8u - (uint32_t)bits * (k % per + 1u);
        uint32_t v = ((uint32_t)p[k / per] >> shift) & sentinel;
        if (v == sentinel)
        {
            if (extra >= r->end)
            {
                return false;
            }
            v = *extra++;
        }
        out[k] = (uint8_t)v;
    }
    r->at = extra;
    return true;
}

// A byte position's data block: 2 header bits a group choosing from the
// bit lengths, then the groups.
MANI_NODISCARD static bool Bytes(Reader* r, uint32_t groups, const int* lengths, uint8_t* out)
{
    size_t header = (groups + 3u) / 4u;
    if ((size_t)(r->end - r->at) < header)
    {
        return false;
    }
    const uint8_t* h = r->at;
    r->at += header;
    for (uint32_t g = 0; g < groups; ++g)
    {
        int k = (h[g / 4u] >> ((g % 4u) * 2u)) & 3;
        if (!Group(r, lengths[k], out + (size_t)g * GROUP))
        {
            return false;
        }
    }
    return true;
}

static uint32_t Unzigzag(uint32_t v, uint32_t mask)
{
    return ((v >> 1) ^ (0u - (v & 1u))) & mask;
}

// A channel's 4 byte positions turned from deltas into values, written
// for each width: byte deltas, 2-byte deltas or 4-byte XOR deltas rotated
// back.
static void Channel(const uint8_t (*deltas)[MAX_BLOCK], uint32_t n, uint32_t stride, uint32_t k,
                    uint8_t mode, uint8_t* last, uint8_t* out)
{
    // Attributes refused any other mode byte: a width of 0, 1 or 2, and
    // a rotation for XOR only.
    MANI_ASSERT((mode & 15u) == 2u || ((mode & 15u) < 2u && (mode >> 4) == 0u));
    uint8_t* o = out + k;
    if ((mode & 15u) == 0)
    {
        for (uint32_t h = 0; h < 4u; ++h)
        {
            const uint8_t* d = deltas[h];
            uint8_t p = last[k + h];
            for (uint32_t i = 0; i < n; ++i)
            {
                uint8_t z = d[i];
                p = (uint8_t)(p + (uint8_t)((z >> 1) ^ (0u - (z & 1u))));
                o[(size_t)i * stride + h] = p;
            }
        }
    }
    else if ((mode & 15u) == 1)
    {
        for (uint32_t h = 0; h < 4u; h += 2u)
        {
            const uint8_t* lo = deltas[h];
            const uint8_t* hi = deltas[h + 1u];
            uint16_t p = (uint16_t)(last[k + h] | (last[k + h + 1u] << 8));
            for (uint32_t i = 0; i < n; ++i)
            {
                uint32_t z = lo[i] | ((uint32_t)hi[i] << 8);
                p = (uint16_t)(p + (uint16_t)((z >> 1) ^ (0u - (z & 1u))));
                maniStoreU16(o + (size_t)i * stride + h, p);
            }
        }
    }
    else
    {
        uint32_t r = (32u - (mode >> 4)) & 31u;
        uint32_t p = maniLoadU32(last + k);
        for (uint32_t i = 0; i < n; ++i)
        {
            uint32_t z = deltas[0][i] | ((uint32_t)deltas[1][i] << 8) |
                         ((uint32_t)deltas[2][i] << 16) | ((uint32_t)deltas[3][i] << 24);
            p ^= (z << r) | (z >> ((32u - r) & 31u));
            maniStoreU32(o + (size_t)i * stride, p);
        }
    }
    memcpy(last + k, out + (size_t)(n - 1u) * stride + k, 4u);
}

// One attribute block of n elements into out.
MANI_NODISCARD static bool Block(Reader* r, uint32_t n, uint32_t stride, int version,
                                 const uint8_t* modes, uint8_t* last, uint8_t* out)
{
    static const int kV0[4] = {0, 2, 4, 8};
    static const int kV1[2][4] = {{0, 1, 2, 4}, {1, 2, 4, 8}};
    uint8_t deltas[4][MAX_BLOCK];
    uint32_t groups = (n + GROUP - 1u) / GROUP;
    size_t control = version == 0 ? 0u : stride / 4u;
    if ((size_t)(r->end - r->at) < control)
    {
        return false;
    }
    const uint8_t* controls = r->at;
    r->at += control;
    for (uint32_t k = 0; k < stride; k += 4u)
    {
        uint8_t c = version == 0 ? 0u : controls[k / 4u];
        for (uint32_t j = 0; j < 4u; ++j)
        {
            uint32_t mode = ((uint32_t)c >> (j * 2u)) & 3u;
            bool ok = true;
            if (mode == 3u)
            {
                ok = (size_t)(r->end - r->at) >= n;
                if (ok)
                {
                    memcpy(deltas[j], r->at, n);
                    r->at += n;
                }
            }
            else if (mode == 2u)
            {
                memset(deltas[j], 0, n);
            }
            else
            {
                ok = Bytes(r, groups, version == 0 ? kV0 : kV1[mode], deltas[j]);
            }
            if (!ok)
            {
                return false;
            }
        }
        Channel((const uint8_t (*)[MAX_BLOCK])deltas, n, stride, k,
                version == 0 ? 0u : modes[k / 4u], last, out);
    }
    return true;
}

MANI_NODISCARD static bool Attributes(uint8_t* out, uint32_t count, uint32_t stride, bool v1,
                                      const uint8_t* in, size_t size)
{
    int version = in[0] == 0xA0u ? 0 : (in[0] == 0xA1u && v1 ? 1 : -1);
    if (version < 0)
    {
        return false;
    }
    size_t tail = stride + (version == 0 ? 0u : stride / 4u);
    size_t least = version == 0 ? 32u : 24u;
    size_t pad = tail > least ? tail : least;
    if (size < 1u + pad)
    {
        return false;
    }
    const uint8_t* modes = in + size - tail + stride;
    for (uint32_t k = 0; version == 1 && k < stride / 4u; ++k)
    {
        uint8_t m = modes[k];
        if ((m & 15u) > 2u || ((m & 15u) < 2u && (m >> 4) != 0))
        {
            return false;
        }
    }
    uint8_t last[256];
    memcpy(last, in + size - tail, stride);
    uint32_t most = (8192u / stride) & ~(GROUP - 1u);
    most = most < MAX_BLOCK ? most : MAX_BLOCK;
    // A stride of 256 at most leaves 32 elements a block; deltas hold
    // MAX_BLOCK.
    MANI_ASSERT(most >= GROUP && most <= MAX_BLOCK);
    Reader r = {in + 1, in + size - pad};
    for (uint32_t done = 0; done < count;)
    {
        uint32_t n = count - done < most ? count - done : most;
        if (!Block(&r, n, stride, version, modes, last, out + (size_t)done * stride))
        {
            return false;
        }
        done += n;
    }
    return r.at == r.end;
}

// An unsigned LEB128 value of 1 to 5 bytes, bits past 32 dropped. Its
// first byte within the bounds, the rest read from the stream's tail
// after them if need be (4 bytes at least in both readers), the value
// then refused if it ended past them.
MANI_NODISCARD static inline bool Leb(Reader* r, uint32_t* out)
{
    const uint8_t* p = r->at;
    if (p >= r->end)
    {
        return false;
    }
    uint32_t v = *p++;
    if (v >= 128u)
    {
        v &= 127u;
        uint32_t k = 1;
        for (; k < 5u; ++k)
        {
            uint8_t b = *p++;
            v |= (uint32_t)(b & 127u) << (7u * k);
            if (b < 128u)
            {
                break;
            }
        }
        if (k == 5u || p > r->end)
        {
            return false;
        }
    }
    r->at = p;
    *out = v;
    return true;
}

static inline void Put(uint8_t* out, uint32_t stride, size_t i, uint32_t v)
{
    if (stride == 2u)
    {
        maniStoreU16(out + 2 * i, (uint16_t)v);
    }
    else
    {
        maniStoreU32(out + 4 * i, v);
    }
}

// The triangle decoder's state: the FIFOs with how many entries each has
// had written (64 bits, never wrapping), next and last. Entry k of 16
// (0 the most recent) has been written when k is below the count. The
// FIFOs' entries are arrays of their own and every step is inlined, so
// the rest of the state stays in registers.
typedef struct Triangles
{
    uint32_t (*edges)[2];
    uint32_t* vertices;
    uint64_t edgeAt;
    uint64_t vertexAt;
    uint32_t next;
    uint32_t last;
} Triangles;

static MANI_ALWAYS_INLINE void PushEdge(Triangles* t, uint32_t a, uint32_t b)
{
    t->edges[t->edgeAt & 15u][0] = a;
    t->edges[t->edgeAt & 15u][1] = b;
    t->edgeAt += 1u;
}

static MANI_ALWAYS_INLINE void PushVertex(Triangles* t, uint32_t v)
{
    t->vertices[t->vertexAt & 15u] = v;
    t->vertexAt += 1u;
}

// Vertex FIFO entry k (0 the most recent); full when both FIFOs are,
// which leaves none unwritten.
MANI_NODISCARD static MANI_ALWAYS_INLINE bool Vertex(const Triangles* t, uint32_t k, bool full,
                                                     uint32_t* out)
{
    if (!full && k >= t->vertexAt)
    {
        return false;
    }
    *out = t->vertices[(t->vertexAt - 1u - k) & 15u];
    return true;
}

// An index as a zigzag delta from last.
MANI_NODISCARD static MANI_ALWAYS_INLINE bool Index(Reader* r, Triangles* t, uint32_t* out)
{
    uint32_t v = 0;
    if (!Leb(r, &v))
    {
        return false;
    }
    t->last += Unzigzag(v, 0xFFFFFFFFu);
    *out = t->last;
    return true;
}

// A code 0xXY with X below 0xf: an edge from the FIFO and a third index.
// Y below 0xd, the common codes, takes no branch on the data: the vertex
// FIFO's free slot takes next each time, where the read finds it for a new
// index, and is kept only then: it is entry 15 otherwise, which no code
// reads (13 at most). Once both
// FIFOs are full (16 written each), no entry a code names (edge 14,
// vertex 12 at most) can be unwritten, so full skips the checks.
MANI_NODISCARD static MANI_ALWAYS_INLINE bool EdgeCode(Reader* r, Triangles* t, uint8_t code,
                                                       bool full, uint32_t* tri)
{
    uint32_t x = code >> 4;
    uint32_t y = code & 15u;
    if (!full && x >= t->edgeAt)
    {
        return false;
    }
    uint32_t a = t->edges[(t->edgeAt - 1u - x) & 15u][0];
    uint32_t b = t->edges[(t->edgeAt - 1u - x) & 15u][1];
    // The first pass ends only once both FIFOs are full.
    MANI_ASSERT(!full || (t->edgeAt >= 16u && t->vertexAt >= 16u));
    uint32_t c = 0;
    if (y < 0xDu)
    {
        if (!full && y != 0u && y >= t->vertexAt)
        {
            return false;
        }
        uint32_t fresh = y == 0u ? 1u : 0u;
        t->vertices[t->vertexAt & 15u] = t->next;
        c = t->vertices[(t->vertexAt - 1u - y + fresh) & 15u];
        t->next += fresh;
        t->vertexAt += fresh;
    }
    else
    {
        if (y < 0xFu)
        {
            c = y == 0xDu ? t->last - 1u : t->last + 1u;
            t->last = c;
        }
        else if (!Index(r, t, &c))
        {
            return false;
        }
        PushVertex(t, c);
    }
    PushEdge(t, c, b);
    PushEdge(t, a, c);
    tri[0] = a;
    tri[1] = b;
    tri[2] = c;
    return true;
}

// An index of a code 0xfY or 0xfe/0xff by its nibble: 0 the next new
// index, 0xf (explicit codes only) an encoded one, else the vertex FIFO.
MANI_NODISCARD static MANI_ALWAYS_INLINE bool Third(Reader* r, Triangles* t, uint32_t nibble,
                                                    bool full, uint32_t* out)
{
    if (nibble == 0u)
    {
        *out = t->next++;
        return true;
    }
    return nibble == 0xFu ? Index(r, t, out) : Vertex(t, nibble - 1u, full, out);
}

// A code 0xfY (Y below 0xe, through the table) or 0xfe/0xff (a byte of
// data, 0 restarting next).
MANI_NODISCARD static MANI_ALWAYS_INLINE bool
FreeCode(Reader* r, Triangles* t, uint8_t code, bool full, const uint8_t* table, uint32_t* tri)
{
    uint32_t zw = 0;
    if (code < 0xFEu)
    {
        zw = table[code & 15u];
    }
    else
    {
        if (r->at >= r->end)
        {
            return false;
        }
        zw = *r->at++;
        t->next = zw == 0u ? 0u : t->next;
    }
    uint32_t z = zw >> 4;
    uint32_t w = zw & 15u;
    // TriangleList refused a table with a nibble of 0xf: only a byte of
    // data names an encoded index.
    MANI_ASSERT(code >= 0xFEu || (z != 0xFu && w != 0xFu));
    uint32_t a = 0;
    bool ok = code == 0xFFu ? Index(r, t, &a) : (a = t->next++, true);
    // The FIFO is read before any of the three is pushed.
    ok = ok && Third(r, t, z, full, &tri[1]) && Third(r, t, w, full, &tri[2]);
    if (!ok)
    {
        return false;
    }
    tri[0] = a;
    PushEdge(t, tri[1], a);
    PushEdge(t, tri[2], tri[1]);
    PushEdge(t, a, tri[2]);
    PushVertex(t, a);
    if (z == 0u || z == 0xFu)
    {
        PushVertex(t, tri[1]);
    }
    if (w == 0u || w == 0xFu)
    {
        PushVertex(t, tri[2]);
    }
    return true;
}

// What Codes returns for a stream the specification calls invalid.
#define MALFORMED SIZE_MAX

// Codes from i on, each a triangle: until both FIFOs are full, or with
// full, to the end. Returns the first code left.
static MANI_ALWAYS_INLINE size_t Codes(Reader* r, Triangles* t, const uint8_t* codes, size_t count,
                                       size_t i, bool full, const uint8_t* table, uint8_t* out,
                                       uint32_t stride)
{
    for (; i < count && (full || t->edgeAt < 16u || t->vertexAt < 16u); ++i)
    {
        uint8_t code = codes[i];
        uint32_t tri[3];
        if (!(code < 0xF0u ? EdgeCode(r, t, code, full, tri)
                           : FreeCode(r, t, code, full, table, tri)))
        {
            return MALFORMED;
        }
        Put(out, stride, 3u * i, tri[0]);
        Put(out, stride, 3u * i + 1u, tri[1]);
        Put(out, stride, 3u * i + 2u, tri[2]);
    }
    return i;
}

MANI_NODISCARD static MANI_ALWAYS_INLINE bool
TriangleList(uint8_t* out, uint32_t count, uint32_t stride, const uint8_t* in, size_t size)
{
    size_t codes = count / 3u;
    if (in[0] != 0xE1u || size < 1u + codes + 16u)
    {
        return false;
    }
    const uint8_t* table = in + size - 16u;
    bool ok = table[14] == 0u && table[15] == 0u;
    for (uint32_t k = 0; k < 16u && ok; ++k)
    {
        ok = (table[k] >> 4) != 0xFu && (table[k] & 15u) != 0xFu;
    }
    uint32_t edges[16][2] = {{0}};
    uint32_t vertices[16] = {0};
    Triangles t = {.edges = edges, .vertices = vertices};
    Reader r = {in + 1u + codes, table};
    size_t start = ok ? Codes(&r, &t, in + 1u, codes, 0, false, table, out, stride) : 0;
    ok = ok && start != MALFORMED;
    ok = ok && Codes(&r, &t, in + 1u, codes, start, true, table, out, stride) == codes;
    return ok && r.at == r.end;
}

MANI_NODISCARD static inline bool IndexList(uint8_t* out, uint32_t count, uint32_t stride,
                                            const uint8_t* in, size_t size)
{
    if (in[0] != 0xD1u || size < 1u + 4u)
    {
        return false;
    }
    Reader r = {in + 1, in + size - 4u};
    uint32_t last[2] = {0, 0};
    for (uint32_t i = 0; i < count; ++i)
    {
        uint32_t v = 0;
        if (!Leb(&r, &v))
        {
            return false;
        }
        uint32_t base = v & 1u;
        last[base] += Unzigzag(v >> 1, 0xFFFFFFFFu);
        Put(out, stride, i, last[base]);
    }
    return r.at == r.end;
}

bool maniMeshoptDecode(uint8_t* out, uint32_t count, uint32_t stride, maniMeshoptMode mode, bool v1,
                       const uint8_t* in, size_t size)
{
    // The importer checked the stride and count against the extension's
    // rules before decoding.
    MANI_ASSERT(mode == maniMeshoptAttributes ? stride % 4u == 0 && stride >= 4u && stride <= 256u
                                              : stride == 2u || stride == 4u);
    MANI_ASSERT(mode != maniMeshoptTriangles || count % 3u == 0);
    if (size < 1u)
    {
        return false;
    }
    switch (mode)
    {
    case maniMeshoptAttributes:
        return Attributes(out, count, stride, v1, in, size);
    // Each index width a copy of its own.
    case maniMeshoptTriangles:
        return stride == 2u ? TriangleList(out, count, 2u, in, size)
                            : TriangleList(out, count, 4u, in, size);
    default:
        return stride == 2u ? IndexList(out, count, 2u, in, size)
                            : IndexList(out, count, 4u, in, size);
    }
}

// The filters have no branch in an element, so a compiler can run several
// elements at once; their operations and order are the specification's.

// round(v) (halfway away from zero) as an integer within low and high,
// integers of at most 65,535; 0 for NaN: invalid input gives an
// unspecified value, never an out-of-range conversion. Adding the float
// below a half, not a half, keeps a value just under one from rounding up.
static inline int32_t Rounded(float v, float low, float high)
{
    const float belowHalf = 0x1.fffffep-2f;
    float within = v < low ? low : v;
    within = within > high ? high : within;
    within = within == within ? within : 0.0f;
    return (int32_t)(within + copysignf(belowHalf, within));
}

static inline int32_t Signed(const uint8_t* p, uint32_t bytes)
{
    return bytes == 1u ? (int32_t)(int8_t)p[0] : (int32_t)(int16_t)maniLoadU16(p);
}

static inline uint32_t Unsigned(const uint8_t* p, uint32_t bytes)
{
    return bytes == 1u ? p[0] : maniLoadU16(p);
}

static inline void Store(uint8_t* p, uint32_t bytes, int32_t v)
{
    if (bytes == 1u)
    {
        p[0] = (uint8_t)v;
    }
    else
    {
        maniStoreU16(p, (uint16_t)v);
    }
}

static inline void Octahedral(uint8_t* e, uint32_t bytes)
{
    float most = bytes == 1u ? 127.0f : 32767.0f;
    float one = (float)Signed(e + 2u * bytes, bytes);
    float x = (float)Signed(e, bytes) / one;
    float y = (float)Signed(e + bytes, bytes) / one;
    float z = 1.0f - fabsf(x) - fabsf(y);
    float t = z < 0.0f ? z : 0.0f;
    x -= copysignf(t, x);
    y -= copysignf(t, y);
    float len = sqrtf(x * x + y * y + z * z);
    x /= len;
    y /= len;
    z /= len;
    Store(e, bytes, Rounded(x * most, -most, most));
    Store(e + bytes, bytes, Rounded(y * most, -most, most));
    Store(e + 2u * bytes, bytes, Rounded(z * most, -most, most));
}

static inline void Quaternion(uint8_t* e)
{
    // 1 / sqrt(2) rounded to binary32.
    const float range = 0x1.6a09e6p-1f;
    const float most = 32767.0f;
    int32_t s = Signed(e + 6, 2u);
    float one = (float)(s | 3);
    float x = (float)Signed(e, 2u) / one * range;
    float y = (float)Signed(e + 2, 2u) / one * range;
    float z = (float)Signed(e + 4, 2u) / one * range;
    float ww = 1.0f - x * x - y * y - z * z;
    float w = sqrtf(ww > 0.0f ? ww : 0.0f);
    // The three after the largest component, then it in its place: the
    // four as one word, turned by the largest's place.
    uint64_t word = (uint64_t)(uint16_t)Rounded(w * most, -most, most) |
                    (uint64_t)(uint16_t)Rounded(x * most, -most, most) << 16 |
                    (uint64_t)(uint16_t)Rounded(y * most, -most, most) << 32 |
                    (uint64_t)(uint16_t)Rounded(z * most, -most, most) << 48;
    uint32_t turn = 16u * ((uint32_t)s & 3u);
    maniStoreU64(e, word << turn | word >> ((64u - turn) & 63u));
}

#define EXPONENTIAL_BLOCK 64u

// A block of elements in place: a constant count and arrays of its own,
// which every compiler turns into vectors.
static void ExponentialBlock(uint32_t* words)
{
    float values[EXPONENTIAL_BLOCK];
    for (uint32_t k = 0; k < EXPONENTIAL_BLOCK; ++k)
    {
        uint32_t v = words[k];
        int32_t ex = (int32_t)((v >> 24) ^ 0x80u) - 0x80;
        int32_t m = (int32_t)((v & 0xFFFFFFu) ^ 0x800000u) - 0x800000;
        // m times 2^ex, 2^ex from its bits (below 2^-126 a subnormal's,
        // exact for the two there are), which rounds the product once as
        // ldexpf does.
        uint32_t power = (uint32_t)(ex + 127) << 23;
        power = ex == -127 ? 0x400000u : power;
        power = ex == -128 ? 0x200000u : power;
        float scale = 0.0f;
        memcpy(&scale, &power, sizeof scale);
        values[k] = (float)m * scale;
    }
    memcpy(words, values, sizeof values);
}

// size bytes of elements of 4 bytes.
static void Exponential(uint8_t* data, size_t size)
{
    uint32_t words[EXPONENTIAL_BLOCK] = {0};
    size_t at = 0;
    for (; size - at >= sizeof words; at += sizeof words)
    {
        for (uint32_t k = 0; k < EXPONENTIAL_BLOCK; ++k)
        {
            words[k] = maniLoadU32(data + at + 4u * k);
        }
        ExponentialBlock(words);
        for (uint32_t k = 0; k < EXPONENTIAL_BLOCK; ++k)
        {
            maniStoreU32(data + at + 4u * k, words[k]);
        }
    }
    size_t left = (size - at) / 4u;
    for (size_t k = 0; k < left; ++k)
    {
        words[k] = maniLoadU32(data + at + 4u * k);
    }
    ExponentialBlock(words);
    for (size_t k = 0; k < left; ++k)
    {
        maniStoreU32(data + at + 4u * k, words[k]);
    }
}

static inline void Color(uint8_t* e, uint32_t bytes)
{
    float most = bytes == 1u ? 255.0f : 65535.0f;
    uint32_t alpha = Unsigned(e + 3u * bytes, bytes);
    // Every bit up to alpha's highest.
    uint32_t as = alpha | alpha >> 1;
    as |= as >> 2;
    as |= as >> 4;
    as |= as >> 8;
    int32_t y = (int32_t)Unsigned(e, bytes);
    int32_t co = Signed(e + bytes, bytes);
    int32_t cg = Signed(e + 2u * bytes, bytes);
    int32_t a = (int32_t)(alpha & (as >> 1));
    a = (a << 1) | (a & 1);
    float ss = most / (float)(int32_t)as;
    Store(e, bytes, Rounded((float)(y + co - cg) * ss, 0.0f, most));
    Store(e + bytes, bytes, Rounded((float)(y + cg) * ss, 0.0f, most));
    Store(e + 2u * bytes, bytes, Rounded((float)(y - co - cg) * ss, 0.0f, most));
    Store(e + 3u * bytes, bytes, Rounded((float)a * ss, 0.0f, most));
}

void maniMeshoptApplyFilter(uint8_t* data, uint32_t count, uint32_t stride,
                            maniMeshoptFilter filter)
{
    // The importer allowed a filter only on the widths it is written for
    // (none on any).
    MANI_ASSERT(
        filter == maniMeshoptNone ||
        (filter == maniMeshoptExponential
             ? stride % 4u == 0
             : (filter == maniMeshoptQuaternion ? stride == 8u : stride == 4u || stride == 8u)));
    // A loop a filter and width, each with its stride constant.
    size_t size = (size_t)count * stride;
    if (filter == maniMeshoptOctahedral && stride == 4u)
    {
        for (size_t k = 0; k < size; k += 4u)
        {
            Octahedral(data + k, 1u);
        }
    }
    else if (filter == maniMeshoptOctahedral)
    {
        for (size_t k = 0; k < size; k += 8u)
        {
            Octahedral(data + k, 2u);
        }
    }
    else if (filter == maniMeshoptQuaternion)
    {
        for (size_t k = 0; k < size; k += 8u)
        {
            Quaternion(data + k);
        }
    }
    else if (filter == maniMeshoptExponential)
    {
        Exponential(data, size);
    }
    else if (filter == maniMeshoptColor && stride == 4u)
    {
        for (size_t k = 0; k < size; k += 4u)
        {
            Color(data + k, 1u);
        }
    }
    else if (filter == maniMeshoptColor)
    {
        for (size_t k = 0; k < size; k += 8u)
        {
            Color(data + k, 2u);
        }
    }
}
