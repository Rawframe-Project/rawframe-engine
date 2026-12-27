// SPDX-FileCopyrightText: 2026 Sirac Ozmen
// SPDX-FileCopyrightText: 2014-2019 Melissa O'Neill and the PCG Project contributors
// SPDX-License-Identifier: LicenseRef-Rawframe-Source-Available AND MIT
//
// `pcg` takes the steps of pcg-c's 32-bit generator (RXS-M-XS).

// The shaders' one mixer of whole numbers, in Slang, the same as the processor's
// (`rawframe/base/pcg.h`): what is placed by it falls alike on every device.

module pcg;

// O'Neill's PCG of one word. A place of several numbers takes one after the
// other: `pcg(x + pcg(y))`.
public uint pcg(uint value)
{
    const uint state = value * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
