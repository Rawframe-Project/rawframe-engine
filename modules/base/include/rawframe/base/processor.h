#pragma once

// Whether this processor can run what Rawframe is built for, asked once as a
// program starts. On x86-64 parts of it are built with AVX2 and FMA, and a
// processor without them would end the program at the first such instruction.
// Nothing a program runs before it asked may be built so.

#include <string>
#include <string_view>

namespace rawframe::base {

/// What is asked of a processor. Every processor but an x86-64 one has it all.
struct Processor {
    /// What it calls itself; empty where it does not say.
    std::string name;
    bool avx2 = true;
    bool fma = true;
};

/// This machine's, as the operating system lets programs use it.
[[nodiscard]] Processor thisProcessor();

/// Why Rawframe cannot run on `processor`, in one sentence; empty where it can.
[[nodiscard]] std::string processorRefused(const Processor& processor);

/// What every program asks before it makes anything: false where it cannot run
/// here, and then standard error says why, after `program`.
[[nodiscard]] bool processorRuns(std::string_view program);

/// What such a program ends with: EX_CONFIG of sysexits.h, as the hosts do for
/// what a machine cannot run.
inline constexpr int kProcessorRefusedExit = 78;

} // namespace rawframe::base
