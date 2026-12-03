#pragma once

// The sweeps the engine's elementary functions are measured over, each a
// range of inputs and the error the function promises there, and the
// measurement itself: the worst error in units in the last place against
// the C library's long double function where long double is wider than
// double and the C library computes in it (glibc on x86 and arm64), else
// against its double function, which is allowed its own error. The test
// checks each promise on a few thousand inputs a sweep; the
// rawframe_elementary_ulps program measures every sweep on a million where
// the reference is long double, and skips where it is not, and
// the numbers in rawframe/base/elementary.h are what it reports.

#include "rawframe/base/elementary.h"

#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>

namespace rawframe::elementary_sweeps {

#if LDBL_MANT_DIG >= 64 && !defined(__EMSCRIPTEN__)
using Wide = long double;
/// The reference's own error: none to speak of in long double.
inline constexpr double kReferenceSlack = 0.0;
#else
using Wide = double;
/// A double reference's own error: up to 1.52 ulps measured for the MSVC
/// runtime's cbrt, which is why the engine has these functions.
inline constexpr double kReferenceSlack = 2.0;
#endif

/// SplitMix64: a fixed sequence, so every run measures the same inputs.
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
inline double ulpError(double value, Wide reference) {
    const auto kNearest = static_cast<double>(reference);
    const double kUlp =
        std::nextafter(std::fabs(kNearest), std::numeric_limits<double>::infinity()) - std::fabs(kNearest);
    return static_cast<double>(std::fabs(static_cast<Wide>(value) - reference) / static_cast<Wide>(kUlp));
}

/// One range a function is measured over, and what it promises there.
struct Sweep {
    std::string_view function;
    std::string_view range;
    double low = 0;
    double high = 0;
    double promise = 0;
    double (*ours)(double) = nullptr;
    Wide (*reference)(Wide) = nullptr;
};

/// The worst error over `count` inputs of `sweep` from `seed`, and where.
struct Worst {
    double ulps = 0;
    double at = 0;
};

inline Worst measure(const Sweep& sweep, std::uint64_t seed, int count) {
    Sequence inputs{seed};
    Worst worst;
    for (int i = 0; i < count; ++i) {
        const double kX = inputs.uniform(sweep.low, sweep.high);
        const double kError = ulpError(sweep.ours(kX), sweep.reference(static_cast<Wide>(kX)));
        if (kError > worst.ulps) {
            worst = Worst{.ulps = kError, .at = kX};
        }
    }
    return worst;
}

/// pi / 2 and its odd multiples, the nearest doubles: tan's poles lie
/// between each and the next double.
inline constexpr double kHalfPi = 0x1.921fb54442d18p+0;
inline constexpr double kThreeHalvesPi = 0x1.2d97c7f3321d2p+2;
inline constexpr double kThousandAndOneHalvesPi = 0x1.89177ef1fa515p+10;

// The C library's functions, in the reference's precision; `pow` and
// `atan2` with the second argument the sweeps fix.
inline Wide wideExp(Wide x) {
    return std::exp(x);
}
inline Wide wideExp2(Wide x) {
    return std::exp2(x);
}
inline Wide wideLog(Wide x) {
    return std::log(x);
}
inline Wide wideLog2(Wide x) {
    return std::log2(x);
}
inline Wide wideCbrt(Wide x) {
    return std::cbrt(x);
}
inline Wide widePowOf24(Wide x) {
    return std::pow(x, static_cast<Wide>(2.4));
}
inline Wide widePowOfInverse24(Wide x) {
    return std::pow(x, static_cast<Wide>(1 / 2.4));
}
inline Wide wideSin(Wide x) {
    return std::sin(x);
}
inline Wide wideCos(Wide x) {
    return std::cos(x);
}
inline Wide wideTan(Wide x) {
    return std::tan(x);
}
inline Wide wideAtan(Wide x) {
    return std::atan(x);
}
inline Wide wideAsin(Wide x) {
    return std::asin(x);
}
inline Wide wideAcos(Wide x) {
    return std::acos(x);
}
/// atan2(x, 3 - x), 3 - x rounded to a double as the engine's is given it:
/// every quadrant over [-10, 10).
inline Wide wideAtan2(Wide x) {
    return std::atan2(x, static_cast<Wide>(3 - static_cast<double>(x)));
}

inline double powOf24(double x) {
    return base::pow(x, 2.4);
}
inline double powOfInverse24(double x) {
    return base::pow(x, 1 / 2.4);
}
inline double atan2Of(double x) {
    return base::atan2(x, 3 - x);
}

inline const std::array<Sweep, 29> kSweeps{{
    {"exp", "[-700, 700)", -700, 700, 1, base::exp, wideExp},
    {"exp", "[-1, 1)", -1, 1, 1, base::exp, wideExp},
    {"exp2", "[-1000, 1000)", -1000, 1000, 1, base::exp2, wideExp2},
    {"log", "[1e-300, 1e300)", 1e-300, 1e300, 1, base::log, wideLog},
    {"log", "[0.5, 2)", 0.5, 2, 1, base::log, wideLog},
    {"log2", "[1e-300, 1e300)", 1e-300, 1e300, 2, base::log2, wideLog2},
    {"log2", "[0.5, 2)", 0.5, 2, 2, base::log2, wideLog2},
    {"cbrt", "[-1e300, 1e300)", -1e300, 1e300, 0.6, base::cbrt, wideCbrt},
    {"pow", "x^2.4 over [0, 4)", 0, 4, 1, powOf24, widePowOf24},
    {"pow", "x^(1/2.4) over [0, 1)", 0, 1, 1, powOfInverse24, widePowOfInverse24},
    {"sin", "[-1, 1)", -1, 1, 1, base::sin, wideSin},
    {"sin", "[-100, 100)", -100, 100, 1, base::sin, wideSin},
    {"sin", "[-1e6, 1e6)", -1e6, 1e6, 1, base::sin, wideSin},
    {"sin", "[-1e300, 1e300)", -1e300, 1e300, 1, base::sin, wideSin},
    {"cos", "[-1, 1)", -1, 1, 1, base::cos, wideCos},
    {"cos", "[-1e6, 1e6)", -1e6, 1e6, 1, base::cos, wideCos},
    {"cos", "[-1e300, 1e300)", -1e300, 1e300, 1, base::cos, wideCos},
    {"tan", "[-1.5, 1.5)", -1.5, 1.5, 2.5, base::tan, wideTan},
    {"tan", "just inside pi/2", kHalfPi - 1e-3, kHalfPi, 2.5, base::tan, wideTan},
    {"tan", "about 3 pi/2", kThreeHalvesPi - 1e-3, kThreeHalvesPi + 1e-3, 2.5, base::tan, wideTan},
    {"tan", "about 1001 pi/2", kThousandAndOneHalvesPi - 1e-3, kThousandAndOneHalvesPi + 1e-3, 2.5, base::tan, wideTan},
    {"tan", "[-1e6, 1e6)", -1e6, 1e6, 2.5, base::tan, wideTan},
    {"tan", "[-1e300, 1e300)", -1e300, 1e300, 2.5, base::tan, wideTan},
    {"atan", "[-1e3, 1e3)", -1e3, 1e3, 1, base::atan, wideAtan},
    {"asin", "[-1, 1)", -1, 1, 2, base::asin, wideAsin},
    {"asin", "[0.99, 1)", 0.99, 1, 2, base::asin, wideAsin},
    {"acos", "[-1, 1)", -1, 1, 2, base::acos, wideAcos},
    {"acos", "[0.99, 1)", 0.99, 1, 2, base::acos, wideAcos},
    {"atan2", "(x, 3 - x) over [-10, 10)", -10, 10, 1, atan2Of, wideAtan2},
}};

} // namespace rawframe::elementary_sweeps
