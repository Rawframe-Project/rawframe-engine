// The engine's own elementary functions: within the error each promises,
// against the C library's long double functions where long double is wider
// than double and the C library computes in it (glibc on x86 and arm64), and
// against its double functions elsewhere, with two more ulps allowed for the
// reference's own; C's values at zeros, infinities and NaN; and the same
// bits on every platform, as a digest of each function's results over a
// fixed sweep, pinned. That digest is what the extended run checks on
// Windows, macOS and arm64: a platform that rounds one bit otherwise fails
// here rather than drifting in a simulation.

#include "rawframe/base/elementary.h"
#include "rawframe/base/sha256.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <string_view>

using namespace rawframe;

namespace {

// A double reference is allowed its own error: up to 1.52 ulps measured for
// the MSVC runtime's cbrt, which is why these functions exist.
#if LDBL_MANT_DIG >= 64 && !defined(__EMSCRIPTEN__)
constexpr double kReferenceSlack = 0.0;
using Wide = long double;
#else
constexpr double kReferenceSlack = 2.0;
using Wide = double;
#endif

constexpr double kInfinity = std::numeric_limits<double>::infinity();

/// SplitMix64: a fixed sequence, so every run checks the same inputs.
class Sequence {
public:
    explicit Sequence(std::uint64_t seed) noexcept : state_(seed) {
    }
    std::uint64_t next() noexcept {
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }
    /// A uniform double in [low, high).
    double uniform(double low, double high) noexcept {
        return low + ((high - low) * (static_cast<double>(next() >> 11U) * 0x1.0p-53));
    }

private:
    std::uint64_t state_;
};

/// The error of `value` in units in the last place of the reference.
double ulpError(double value, Wide reference) {
    const auto kNearest = static_cast<double>(reference);
    const double kUlp = std::nextafter(std::fabs(kNearest), kInfinity) - std::fabs(kNearest);
    return static_cast<double>(std::fabs(static_cast<Wide>(value) - reference) / static_cast<Wide>(kUlp));
}

/// The worst error of `ours` against `reference` over `count` inputs drawn
/// from [low, high).
double worstOver(double low,
                 double high,
                 std::uint64_t seed,
                 const std::function<double(double)>& ours,
                 const std::function<Wide(Wide)>& reference) {
    Sequence inputs{seed};
    double worst = 0;
    for (int i = 0; i < 20000; ++i) {
        const double kX = inputs.uniform(low, high);
        worst = std::max(worst, ulpError(ours(kX), reference(static_cast<Wide>(kX))));
    }
    return worst;
}

bool same(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

/// The digest of `function`'s results' bits over 4096 inputs drawn from
/// [low, high), as hexadecimal.
std::string digestOf(double low, double high, const std::function<double(double)>& function) {
    Sequence inputs{0x5EEDULL};
    base::Sha256 digest;
    for (int i = 0; i < 4096; ++i) {
        const std::uint64_t kBits = std::bit_cast<std::uint64_t>(function(inputs.uniform(low, high)));
        std::array<std::byte, 8> bytes{};
        for (std::size_t at = 0; at < bytes.size(); ++at) {
            bytes[at] = static_cast<std::byte>(kBits >> (8U * at));
        }
        digest.update(bytes);
    }
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text;
    for (const std::byte kByte : digest.finish()) {
        text.push_back(kDigits[std::to_integer<unsigned>(kByte) >> 4U]);
        text.push_back(kDigits[std::to_integer<unsigned>(kByte) & 0xFU]);
    }
    return text;
}

/// Whether `function`'s digest is `pinned`; says what it is where not, for
/// the platform that differs to show.
bool pinned(std::string_view name,
            double low,
            double high,
            const std::function<double(double)>& function,
            std::string_view expected) {
    const std::string kActual = digestOf(low, high, function);
    if (kActual != expected) {
        std::fprintf(stderr, "%.*s: digest %s\n", static_cast<int>(name.size()), name.data(), kActual.c_str());
        return false;
    }
    return true;
}

} // namespace

RAWFRAME_TEST(EachIsWithinTheErrorItPromises) {
    // Each bound is what the function promises, plus the reference's own
    // ulp where the reference is a double.
    const auto kWithin = [](double worst, double promised) {
        return worst <= promised + kReferenceSlack;
    };
    RAWFRAME_EXPECT(kWithin(worstOver(-700,
                                      700,
                                      1,
                                      base::exp,
                                      [](Wide x) {
                                          return std::exp(x);
                                      }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(-1,
                                      1,
                                      2,
                                      base::exp,
                                      [](Wide x) {
                                          return std::exp(x);
                                      }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(-1000,
                                      1000,
                                      3,
                                      base::exp2,
                                      [](Wide x) {
                                          return std::exp2(x);
                                      }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(1e-300,
                                      1e300,
                                      4,
                                      base::log,
                                      [](Wide x) {
                                          return std::log(x);
                                      }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(0.5,
                                      2,
                                      5,
                                      base::log,
                                      [](Wide x) {
                                          return std::log(x);
                                      }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(1e-300,
                                      1e300,
                                      6,
                                      base::log2,
                                      [](Wide x) {
                                          return std::log2(x);
                                      }),
                            2));
    RAWFRAME_EXPECT(kWithin(worstOver(0.5,
                                      2,
                                      7,
                                      base::log2,
                                      [](Wide x) {
                                          return std::log2(x);
                                      }),
                            2));
    RAWFRAME_EXPECT(kWithin(worstOver(-1e300,
                                      1e300,
                                      8,
                                      base::cbrt,
                                      [](Wide x) {
                                          return std::cbrt(x);
                                      }),
                            0.6));
    RAWFRAME_EXPECT(kWithin(worstOver(
                                0,
                                4,
                                9,
                                [](double x) {
                                    return base::pow(x, 2.4);
                                },
                                [](Wide x) {
                                    return std::pow(x, Wide{2.4});
                                }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(
                                0,
                                1,
                                10,
                                [](double x) {
                                    return base::pow(x, 1 / 2.4);
                                },
                                [](Wide x) {
                                    return std::pow(x, static_cast<Wide>(1 / 2.4));
                                }),
                            1));
    for (const double kRange : {1.0, 100.0, 1e6, 1e300}) {
        RAWFRAME_EXPECT(kWithin(worstOver(-kRange,
                                          kRange,
                                          11,
                                          base::sin,
                                          [](Wide x) {
                                              return std::sin(x);
                                          }),
                                1));
        RAWFRAME_EXPECT(kWithin(worstOver(-kRange,
                                          kRange,
                                          12,
                                          base::cos,
                                          [](Wide x) {
                                              return std::cos(x);
                                          }),
                                1));
    }
    RAWFRAME_EXPECT(kWithin(worstOver(-1.5,
                                      1.5,
                                      13,
                                      base::tan,
                                      [](Wide x) {
                                          return std::tan(x);
                                      }),
                            2.1));
    RAWFRAME_EXPECT(kWithin(worstOver(-1e3,
                                      1e3,
                                      14,
                                      base::atan,
                                      [](Wide x) {
                                          return std::atan(x);
                                      }),
                            1));
    RAWFRAME_EXPECT(kWithin(worstOver(-1,
                                      1,
                                      15,
                                      base::asin,
                                      [](Wide x) {
                                          return std::asin(x);
                                      }),
                            2));
    RAWFRAME_EXPECT(kWithin(worstOver(-1,
                                      1,
                                      16,
                                      base::acos,
                                      [](Wide x) {
                                          return std::acos(x);
                                      }),
                            2));
    // atan2 over the whole circle, each quadrant.
    Sequence points{17};
    double worst = 0;
    for (int i = 0; i < 20000; ++i) {
        const double kY = points.uniform(-10, 10);
        const double kX = points.uniform(-10, 10);
        worst =
            std::max(worst, ulpError(base::atan2(kY, kX), std::atan2(static_cast<Wide>(kY), static_cast<Wide>(kX))));
    }
    RAWFRAME_EXPECT(kWithin(worst, 1));
}

RAWFRAME_TEST(EdgesAreTheCStandardsValues) {
    RAWFRAME_EXPECT(same(base::exp(0), 1) && base::exp(1000) == kInfinity && same(base::exp(-1000), 0));
    RAWFRAME_EXPECT(std::isnan(base::exp(std::nan(""))));
    RAWFRAME_EXPECT(same(base::exp2(10), 1024) && same(base::exp2(-1074), 0x1.0p-1074) &&
                    base::exp2(1024) == kInfinity);
    RAWFRAME_EXPECT(same(base::log(1), 0) && base::log(0) == -kInfinity && std::isnan(base::log(-1)) &&
                    base::log(kInfinity) == kInfinity);
    RAWFRAME_EXPECT(same(base::log2(1024), 10) && same(base::log2(0x1.0p-1074), -1074) && base::log2(0) == -kInfinity);
    RAWFRAME_EXPECT(same(base::cbrt(27), 3) && same(base::cbrt(-8), -2) && same(base::cbrt(-0.0), -0.0));
    RAWFRAME_EXPECT(same(base::pow(2, 10), 1024) && same(base::pow(10, 22), 1e22) && same(base::pow(0, 0), 1) &&
                    same(base::pow(0, 2), 0) && base::pow(0, -1) == kInfinity && std::isnan(base::pow(-2, 0.5)));
    // As elementary.c and unlike C, -0 is +0 to any power.
    RAWFRAME_EXPECT(same(base::pow(-0.0, 3), 0) && base::pow(-0.0, -3) == kInfinity);
    RAWFRAME_EXPECT(same(base::sin(0), 0) && same(base::sin(-0.0), -0.0) && same(base::cos(0), 1));
    RAWFRAME_EXPECT(std::isnan(base::sin(kInfinity)) && std::isnan(base::cos(std::nan(""))));
    // The NaN a non-finite angle gives is the same bits everywhere.
    RAWFRAME_EXPECT(std::bit_cast<std::uint64_t>(base::sin(-kInfinity)) == 0x7FF8000000000000ULL);
    RAWFRAME_EXPECT(same(base::atan2(0, 1), 0) && same(base::atan2(-0.0, 1), -0.0));
    RAWFRAME_EXPECT(same(base::atan2(0, -1), 0x1.921fb54442d18p+1) &&
                    same(base::atan2(-0.0, -1), -0x1.921fb54442d18p+1));
    RAWFRAME_EXPECT(same(base::atan2(1, 0), 0x1.921fb54442d18p+0) &&
                    same(base::atan2(kInfinity, kInfinity), 0x1.921fb54442d18p-1));
    RAWFRAME_EXPECT(same(base::asin(1), 0x1.921fb54442d18p+0) && same(base::acos(1), 0) && std::isnan(base::asin(1.5)));
}

RAWFRAME_TEST(EachGivesTheSameBitsOnEveryPlatform) {
    RAWFRAME_EXPECT(
        pinned("exp", -700, 700, base::exp, "924425b9fb34cf8e75998a980d006f9e18c88fea18fd347a99d890c26a2ad811"));
    RAWFRAME_EXPECT(
        pinned("exp2", -1000, 1000, base::exp2, "4c340bf99d4e0bfa53ec46ec79f6cd360cea7851d9e36279e00116ffab2e6bec"));
    RAWFRAME_EXPECT(
        pinned("log", 1e-300, 1e300, base::log, "c04783e4c016b129979c6ae108c57c633e2528e466d34534b67f1ba189e594cb"));
    RAWFRAME_EXPECT(
        pinned("log2", 1e-300, 1e300, base::log2, "0dc71904ff72510ad0efae8e4a60dec985780fb29f0ed2b76ec5f758ed9f185e"));
    RAWFRAME_EXPECT(
        pinned("cbrt", -1e300, 1e300, base::cbrt, "a247e9b9cc567b4c5612d53c904618a946298ce67a47662484766e2f922a60ff"));
    RAWFRAME_EXPECT(pinned(
        "pow",
        0,
        4,
        [](double x) {
            return base::pow(x, 2.4);
        },
        "ddd78baa278601bbacc0cef2a1c37af6e38d462cee2639495d420b859603502d"));
    RAWFRAME_EXPECT(
        pinned("sin", -1e6, 1e6, base::sin, "c675dff19d8b24b532354ac571af72f95632e2c2f37e9cfffc906f1c2c27f462"));
    RAWFRAME_EXPECT(pinned(
        "sin far", -1e300, 1e300, base::sin, "7e041e0c3714382d5b82fb8c4faa9c302ed2d431b66f0d004dfb6afab3218e0a"));
    RAWFRAME_EXPECT(
        pinned("cos", -1e6, 1e6, base::cos, "c9850ba70ed31ecbb309567ac3e58d5c112afad2b6e630e9de36eabaee663ec7"));
    RAWFRAME_EXPECT(
        pinned("tan", -1.5, 1.5, base::tan, "b579101acac328b43becb8e3a43cd90e068d03785b45d91b2440909f86f64cf0"));
    RAWFRAME_EXPECT(
        pinned("atan", -1e3, 1e3, base::atan, "1ce50006b6a4b62c9fe0fec36fda329cec0ef8dfa0987ffd8ea3070d6f65357e"));
    RAWFRAME_EXPECT(
        pinned("asin", -1, 1, base::asin, "f28df69080131a11787f14c1fc59d2644433cec9e019ccf71b7fc2ab46e6d14f"));
    RAWFRAME_EXPECT(
        pinned("acos", -1, 1, base::acos, "4c7dfeee591615179828373136fc21c5893dcae914012eff28a38774e41c7d83"));
    RAWFRAME_EXPECT(pinned(
        "atan2",
        -10,
        10,
        [](double x) {
            return base::atan2(x, 3 - x);
        },
        "568de584f0099a82914fd44a02e5db49b53b27a40636ff0ecbcb5b92b1c9d355"));
}
