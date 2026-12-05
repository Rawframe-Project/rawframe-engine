// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A shader container's interface records: vertex inputs, color outputs
// and inter-stage variables, 8 bytes each (docs/user/shader-container-format.md),
// read and checked.

#ifndef MAUL_RHI_SRC_CONTAINER_INTERFACE_H
#define MAUL_RHI_SRC_CONTAINER_INTERFACE_H

#include "maul-rhi/shader.h"

#include <stdbool.h>
#include <stdint.h>

#define MRHI_VARIABLE_BYTES 8

typedef struct mrhiShaderVariable
{
    uint32_t location;
    mrhiScalarType type;
    uint8_t components;
    mrhiInterpolation interpolation;
    mrhiSampling sampling;
    // A color output's blend source: 0, or 1 for the second source of
    // dual-source blending; 0 for other records.
    uint8_t blendSource;
} mrhiShaderVariable;

// The record of an interface section at an index.
mrhiShaderVariable mrhiReadInterfaceRecord(const uint8_t* records, uint32_t index);

// What an interface record is.
typedef enum mrhiInterfaceRole
{
    mrhi_interfaceInput,
    mrhi_interfaceOutput,
    mrhi_interfaceVariable,
} mrhiInterfaceRole;

// Whether every record of an interface section is well formed for its
// role, whether or not an entry names it; notes 16-bit floats.
MRHI_NODISCARD bool mrhiAreInterfaceRecordsValid(const uint8_t* records, uint32_t count,
                                                 mrhiInterfaceRole role, bool* float16Out);

// Whether the locations of a range of color outputs are unique; they
// may share location 0 as the two sources of dual-source blending, of
// one type and component count, and a second source never comes without
// its first.
MRHI_NODISCARD bool mrhiAreOutputLocationsUnique(const uint8_t* records, uint32_t first,
                                                 uint32_t count);

// Finds, for each of an interface section's records, the index of the
// next record with its location, or count when none has: order is
// scratch for count indices. A section holds at most
// MRHI_MAX_CONTAINER_RECORDS records.
void mrhiFindNextLocations(const uint8_t* records, uint32_t count, uint16_t* order,
                           uint16_t* nextOut);

// Whether the locations of a range of a section's records are unique:
// no record's next with its location lies inside the range.
MRHI_NODISCARD bool mrhiAreRangeLocationsUnique(const uint16_t* next, uint32_t first,
                                                uint32_t count);

#endif // MAUL_RHI_SRC_CONTAINER_INTERFACE_H
