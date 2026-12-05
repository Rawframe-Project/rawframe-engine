// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A container's interface records (container_interface.h).

#include "container_interface.h"

#include "bytes.h"
#include "invariant.h"

mrhiShaderVariable mrhiReadInterfaceRecord(const uint8_t* records, uint32_t index)
{
    const uint8_t* at = records + (size_t)index * MRHI_VARIABLE_BYTES;
    return (mrhiShaderVariable){
        .location = mrhiRead32(at),
        .type = at[4],
        .components = at[5],
        .interpolation = at[6],
        .sampling = at[7],
    };
}

// Whether an inter-stage variable is interpolated as WGSL allows:
// integers flat, flat from the first or either vertex, and the others
// sampled at the center, the centroid or per sample.
MRHI_NODISCARD static bool IsInterpolationValid(mrhiShaderVariable variable)
{
    bool integer = variable.type == mrhi_scalarSint32 || variable.type == mrhi_scalarUint32;
    switch (variable.interpolation)
    {
    case mrhi_interpolationPerspective:
    case mrhi_interpolationLinear:
        return !integer && variable.sampling >= mrhi_samplingCenter &&
               variable.sampling <= mrhi_samplingSample;
    case mrhi_interpolationFlat:
        return variable.sampling == mrhi_samplingFirst || variable.sampling == mrhi_samplingEither;
    default:
        return false;
    }
}

// Whether every record of an interface section is well formed for its
// role, whether or not an entry names it; notes 16-bit floats.
bool mrhiAreInterfaceRecordsValid(const uint8_t* records, uint32_t count, mrhiInterfaceRole role,
                                  bool* float16Out)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        mrhiShaderVariable variable = mrhiReadInterfaceRecord(records, i);
        bool type = variable.type >= mrhi_scalarFloat32 && variable.type <= mrhi_scalarUint32 &&
                    !(role == mrhi_interfaceInput && variable.type == mrhi_scalarFloat16);
        // A color output's byte 6 is its blend source: the second at
        // location 0 only.
        bool interpolation = role == mrhi_interfaceVariable ? IsInterpolationValid(variable)
                             : role == mrhi_interfaceOutput
                                 ? variable.sampling == 0 &&
                                       (variable.interpolation == 0 ||
                                        (variable.interpolation == 1 && variable.location == 0))
                                 : variable.interpolation == 0 && variable.sampling == 0;
        bool location = role != mrhi_interfaceOutput || variable.location < MRHI_MAX_COLOR_TARGETS;
        if (!type || variable.components < 1 || variable.components > 4 || !interpolation ||
            !location)
        {
            return false;
        }
        *float16Out = *float16Out || variable.type == mrhi_scalarFloat16;
    }
    return true;
}

// Color outputs may share location 0 as the two sources of dual-source
// blending, of one type and component count. Their locations lie below
// MRHI_MAX_COLOR_TARGETS, so a range of more than its nine possible
// records repeats one within its first ten, and the pairs compared stay
// few however long the range.
bool mrhiAreOutputLocationsUnique(const uint8_t* records, uint32_t first, uint32_t count)
{
    uint32_t second = 0;
    uint32_t paired = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        mrhiShaderVariable record = mrhiReadInterfaceRecord(records, first + i);
        second += record.interpolation != 0 ? 1 : 0;
        for (uint32_t j = 0; j < i; ++j)
        {
            mrhiShaderVariable other = mrhiReadInterfaceRecord(records, first + j);
            bool sources = record.interpolation != other.interpolation &&
                           record.type == other.type && record.components == other.components;
            if (other.location == record.location && !sources)
            {
                return false;
            }
            paired += other.location == record.location ? 1 : 0;
        }
    }
    // A second source has its first beside it.
    return second == paired;
}

// Whether record a comes before record b: by location, then by index.
MRHI_NODISCARD static bool Before(const uint8_t* records, uint16_t a, uint16_t b)
{
    uint32_t aLocation = mrhiReadInterfaceRecord(records, a).location;
    uint32_t bLocation = mrhiReadInterfaceRecord(records, b).location;
    return aLocation < bLocation || (aLocation == bLocation && a < b);
}

// Moves a heap's record at an index down to its place among the count.
static void SiftDown(const uint8_t* records, uint16_t* heap, uint32_t at, uint32_t count)
{
    for (uint32_t child = 2 * at + 1; child < count; child = 2 * at + 1)
    {
        if (child + 1 < count && Before(records, heap[child], heap[child + 1]))
        {
            ++child;
        }
        if (!Before(records, heap[at], heap[child]))
        {
            return;
        }
        uint16_t held = heap[at];
        heap[at] = heap[child];
        heap[child] = held;
        at = child;
    }
}

void mrhiFindNextLocations(const uint8_t* records, uint32_t count, uint16_t* order,
                           uint16_t* nextOut)
{
    MRHI_ASSERT(count <= MRHI_MAX_CONTAINER_RECORDS);
    for (uint32_t i = 0; i < count; ++i)
    {
        order[i] = (uint16_t)i;
        nextOut[i] = (uint16_t)count;
    }
    // A heap sort, which takes no memory and no more than n log n steps
    // whatever the records.
    for (uint32_t i = count / 2; i-- > 0;)
    {
        SiftDown(records, order, i, count);
    }
    for (uint32_t end = count; end-- > 1;)
    {
        uint16_t held = order[0];
        order[0] = order[end];
        order[end] = held;
        SiftDown(records, order, 0, end);
    }
    for (uint32_t i = 1; i < count; ++i)
    {
        if (mrhiReadInterfaceRecord(records, order[i - 1]).location ==
            mrhiReadInterfaceRecord(records, order[i]).location)
        {
            nextOut[order[i - 1]] = order[i];
        }
    }
}

bool mrhiAreRangeLocationsUnique(const uint16_t* next, uint32_t first, uint32_t count)
{
    uint32_t end = first + count;
    for (uint32_t i = first; i < end; ++i)
    {
        if (next[i] < end)
        {
            return false;
        }
    }
    return true;
}
