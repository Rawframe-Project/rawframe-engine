#include "rawframe/base/processor.h"

#include <cstdio>

#if defined(__x86_64__) || defined(_M_X64)
#include <array>
#include <cpuid.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#endif

namespace rawframe::base {

#if defined(__x86_64__) || defined(_M_X64)
namespace {

struct Words {
    unsigned a = 0;
    unsigned b = 0;
    unsigned c = 0;
    unsigned d = 0;
};

Words asked(unsigned leaf) noexcept {
    Words words;
    if (__get_cpuid_count(leaf, 0, &words.a, &words.b, &words.c, &words.d) == 0) {
        return {};
    }
    return words;
}

/// Whether the system keeps the wide registers of a thread it interrupts: without
/// that the instructions fault though the processor has them.
bool keepsWideRegisters(const Words& features) noexcept {
    constexpr unsigned kOsXsave = 1U << 27U;
    if ((features.c & kOsXsave) == 0) {
        return false;
    }
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    constexpr std::uint32_t kBoth = 0b110;
    return (low & kBoth) == kBoth;
}

std::string nameOf() {
    constexpr unsigned kFirst = 0x80000002U;
    std::array<char, 48> said{};
    for (unsigned part = 0; part < 3; ++part) {
        const Words kWords = asked(kFirst + part);
        std::memcpy(said.data() + (static_cast<std::size_t>(part) * sizeof kWords), &kWords, sizeof kWords);
    }
    std::string_view name{said.data(), ::strnlen(said.data(), said.size())};
    while (name.starts_with(' ')) {
        name.remove_prefix(1);
    }
    while (name.ends_with(' ')) {
        name.remove_suffix(1);
    }
    return std::string{name};
}

} // namespace

Processor thisProcessor() {
    const Words kFeatures = asked(1);
    const bool kWide = keepsWideRegisters(kFeatures);
    return {.name = nameOf(),
            .avx2 = kWide && (asked(7).b & (1U << 5U)) != 0,
            .fma = kWide && (kFeatures.c & (1U << 12U)) != 0};
}
#else
Processor thisProcessor() {
    return {};
}
#endif

std::string processorRefused(const Processor& processor) {
    if (processor.avx2 && processor.fma) {
        return {};
    }
    const std::string_view kLacks = processor.avx2 ? "FMA" : processor.fma ? "AVX2" : "AVX2 and FMA";
    return "this processor" + (processor.name.empty() ? std::string{} : " (" + processor.name + ")") + " lacks " +
           std::string{kLacks} + ", which Rawframe needs on x86-64";
}

bool processorRuns(std::string_view program) {
    const std::string kWhy = processorRefused(thisProcessor());
    if (kWhy.empty()) {
        return true;
    }
    std::fprintf(stderr, "%.*s: %s\n", static_cast<int>(program.size()), program.data(), kWhy.c_str());
    return false;
}

} // namespace rawframe::base
