// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Expands indirect draws' records for a D3D12 pipeline that reads its
// first vertex or instance: each record of `words` 32-bit words is
// written after a copy of its last two, the base vertex and first
// instance its command signature sets as root constants. A multi-draw's
// records follow one another from the byte `first` (`run` is 1); those of
// single draws lie each at the byte `places` names (`run` is 0).
// tools/gen_kernels.py compiles it to src/generated/d3d12_expand.h.

#define EXPAND_ROOT                                                                                \
    "RootConstants(num32BitConstants=4, b0), DescriptorTable(SRV(t0)), SRV(t1), UAV(u0)"

cbuffer Shape : register(b0)
{
    uint count;
    uint words;
    uint run;
    uint first;
};

ByteAddressBuffer records : register(t0);
ByteAddressBuffer places : register(t1);
RWByteAddressBuffer expanded : register(u0);

[RootSignature(EXPAND_ROOT)]
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint record = id.x;
    if (record >= count)
    {
        return;
    }
    uint from = run != 0 ? first + record * words * 4 : places.Load(record * 4);
    uint to = record * (words + 2) * 4;
    expanded.Store2(to, records.Load2(from + (words - 2) * 4));
    for (uint word = 0; word < words; ++word)
    {
        expanded.Store(to + 8 + word * 4, records.Load(from + word * 4));
    }
}
