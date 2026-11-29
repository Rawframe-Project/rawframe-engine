// The measurement the numbers in rawframe/base/elementary.h come from: each
// sweep of elementary_sweeps.h over a million inputs (or the count given;
// with a function's name, only its sweeps),
// its worst error in ulps against the C library's long double function and
// where, and whether that is within what the function promises. It takes a
// while, so it is not a test: tools/check.sh nightly runs it, and by hand it
// runs through tools/heavy.sh on Linux, where the reference is long double:
//
//   out/clang-development/modules/base/rawframe_elementary_ulps [count [function]]
//
// It exits 1 where a sweep measures past its promise, and 77, skipped, where
// long double is no wider than double (the MSVC runtime, Apple's arm64).

#include "elementary_sweeps.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>

using namespace rawframe::elementary_sweeps;

namespace {

/// What a skipped test exits with, as ctest and automake take it.
constexpr int kSkipped = 77;

/// Measures every sweep, or `only`'s, over `count` inputs; 0 where each is
/// within its promise, else 1.
int measured(int count, std::string_view only) {
    std::printf("reference: long double, %d inputs a sweep\n", count);
    bool kept = true;
    std::uint64_t seed = 1;
    for (const Sweep& kSweep : kSweeps) {
        if (!only.empty() && kSweep.function != only) {
            ++seed;
            continue;
        }
        const Worst kWorst = measure(kSweep, 0xE1E3E47ULL + seed++, count);
        const bool kWithin = kWorst.ulps <= kSweep.promise + kReferenceSlack;
        kept = kept && kWithin;
        std::printf("%-6.*s %-28.*s worst %.3f ulps at %a, promised %.1f%s\n",
                    static_cast<int>(kSweep.function.size()),
                    kSweep.function.data(),
                    static_cast<int>(kSweep.range.size()),
                    kSweep.range.data(),
                    kWorst.ulps,
                    kWorst.at,
                    kSweep.promise,
                    kWithin ? "" : "  PAST ITS PROMISE");
    }
    return kept ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    const int kCount = argc > 1 ? std::atoi(argv[1]) : 1000000;
    const std::string_view kOnly = argc > 2 ? argv[2] : "";
    if (kCount <= 0 || argc > 3) {
        std::fprintf(stderr, "usage: rawframe_elementary_ulps [count [function]]\n");
        return 2;
    }
    if (sizeof(Wide) == sizeof(double)) {
        // A double reference has errors of its own the size of what is
        // measured, so nothing here can be held to its promise.
        std::printf("skipped: long double is a double here, so there is no reference to measure against\n");
        return kSkipped;
    }
    return measured(kCount, kOnly);
}
