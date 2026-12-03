#pragma once

// The engine's own exponential, logarithm and trigonometry, the same bits on
// every platform and compiler. The C library's are not: glibc, the MSVC
// runtime and Apple's each round their last bit their own way, so a value
// the simulation or a cook computes with them can differ by an ulp between a
// server and a client, or between two machines that cook the same game.
// These use only arithmetic and the operations IEEE 754 rounds exactly
// (square root among them), so whatever reaches a World, physics,
// navigation, a checksum or a cooked output computes them here
// (determinism.md). Each states its range and the accuracy its tests hold
// it to. A length is `std::sqrt` of a sum of squares, never `std::hypot`.
//
// exp, exp2, log, cbrt, pow, sinCos and atan2 are the Rawframe family's
// elementary.c, carried into C++ step for step; their constants are
// tools/gen_math_constants.py's. log2, sin, cos, tan, atan, asin and acos are
// the engine's own, composed on those. Each error stated below is what
// rawframe_elementary_ulps (modules/base/tests/elementary_ulps.cpp) holds the
// function to, measured against glibc's long double functions over the
// sweeps of modules/base/tests/elementary_sweeps.h, near tan's poles and far
// out among them; the base tests check the same on fewer inputs.

namespace rawframe::base {

/// e to the x, within 1 ulp for results in the normal range. Overflows to
/// infinity above ln(DBL_MAX), is 0 below ln(2^-1075), and NaN for NaN;
/// results in the subnormal range are rounded twice.
[[nodiscard]] double exp(double x) noexcept;

/// 2 to the x, within 1 ulp for results in the normal range, and exact for
/// every integer x whose power is a double. Overflows to infinity from 1024,
/// is 0 below -1075, and NaN for NaN.
[[nodiscard]] double exp2(double x) noexcept;

/// The natural logarithm of x, within 1 ulp: -infinity for 0, NaN below 0
/// and for NaN, infinity for infinity, exactly 0 for 1.
[[nodiscard]] double log(double x) noexcept;

/// The base-2 logarithm of x, within 2 ulps, as `log` says of its edges, and
/// exact for every power of two.
[[nodiscard]] double log2(double x) noexcept;

/// The real cube root of x, of either sign, within 0.6 ulp, and exact where
/// the root is a double; 0, infinity and NaN return themselves.
[[nodiscard]] double cbrt(double x) noexcept;

/// x to the y for x >= 0, within 1 ulp while |y ln x| <= 32; exact where
/// the power is a double the logarithm's pair resolves, as 2^k and 10^k for
/// k up to 22. C's values where x or y is 0, 1 or infinite; NaN for a negative x.
/// As in the family's elementary.c and unlike C, -0 is taken as +0: -0 to a
/// positive odd integer is +0 and to a negative one +infinity, where C gives
/// -0 and -infinity.
[[nodiscard]] double pow(double x, double y) noexcept;

struct SineCosine {
    double sine = 0;
    double cosine = 1;
};

/// The sine and cosine of x together, each within 1 ulp for every finite x:
/// below 1.5 2^20 the reduction by pi / 2 uses three parts of it, past that
/// Payne and Hanek's, from 2 / pi's bits, exact for any double. Both are a
/// quiet NaN with its sign clear for an infinite or NaN x.
[[nodiscard]] SineCosine sinCos(double x) noexcept;
/// `sinCos`'s sine.
[[nodiscard]] double sin(double x) noexcept;
/// `sinCos`'s cosine.
[[nodiscard]] double cos(double x) noexcept;
/// The sine over the cosine, within 2.5 ulps: the worst of twenty million
/// inputs over each of its six sweeps, near its poles and far, measured
/// 2.21, and the worst creeps up with more. `sinCos`'s 1 ulp each and the
/// division's half bound it by 4.5.
[[nodiscard]] double tan(double x) noexcept;

/// The angle of the point (x, y) from the positive x axis, in radians from
/// -pi to pi, within 1 ulp, with the C standard's values for zeros and
/// infinities of either sign.
[[nodiscard]] double atan2(double y, double x) noexcept;
/// `atan2(x, 1)`: from -pi / 2 to pi / 2.
[[nodiscard]] double atan(double x) noexcept;
/// The angle whose sine is x, for x in [-1, 1], within 2 ulps; NaN outside.
[[nodiscard]] double asin(double x) noexcept;
/// The angle whose cosine is x, for x in [-1, 1], within 2 ulps; NaN
/// outside.
[[nodiscard]] double acos(double x) noexcept;

} // namespace rawframe::base
