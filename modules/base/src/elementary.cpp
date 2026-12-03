// The exponential reduces x to r = x - k ln 2 with |r| <= ln 2 / 2 by Cody
// and Waite's split of ln 2; e^r is its Taylor series to degree 13, whose
// remainder is under 4e-18 relative there. The logarithm writes x = 2^k m
// with m in [sqrt(1/2), sqrt(2)), f = m - 1 exactly, s = f / (2 + f), and
// ln m = f - f^2/2 + s (f^2/2 + R(s^2)), R the atanh series to s^22, whose
// remainder is under 1e-17 relative for |s| <= 0.172. Sine and cosine reduce
// x to r = x - k pi / 2 with |r| <= pi / 4 by a three-part split of pi / 2,
// keeping r as a pair of doubles, and sum their Taylor series to degrees 17
// and 18. The arctangent reduces to z in [0, 1], then to
// u = (z - c) / (1 + z c) with c the nearest multiple of 1/8, |u| <= 1/16,
// and sums its series to u^13, whose remainder is under 1e-18 relative, onto
// atan(c). In each, the leading terms are added exactly as pairs of doubles
// (Knuth's two-sum, Dekker's product) and the result is rounded once, so the
// error stays near half an ulp. Only arithmetic and operations IEEE 754
// rounds exactly are used: floor, fmod, frexp, ldexp, copysign, sqrt.

#include "rawframe/base/elementary.h"

#include "generated/math_constants.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace rawframe::base {

namespace {

using namespace math_constants;

/// The largest x whose exponential is finite, the double just below
/// ln(DBL_MAX), and the smallest whose exponential rounds above 0.
constexpr double kExpOverflow = 0x1.62e42fefa39efp+9;
constexpr double kExpUnderflow = -0x1.74910d52d3051p+9;
/// sqrt(1/2), where the logarithm moves its mantissa into the upper half.
constexpr double kSqrtHalf = 0x1.6a09e667f3bcdp-1;
/// Below this, sine is x and cosine is 1 to within half an ulp.
constexpr double kTinyAngle = 0x1.0p-27;
/// From here k reaches 2^20 and the reduction by three parts of pi / 2
/// stops being exact; past it `reduceFar` takes over.
constexpr double kFarAngle = 0x1.8p+20;

constexpr double kInfinity = std::numeric_limits<double>::infinity();

/// A quiet NaN with its sign clear, the same bits on every target (an
/// arithmetic NaN's sign differs between x86 and ARM).
constexpr double kQuietNan = std::bit_cast<double>(std::uint64_t{0x7FF8000000000000U});

/// c[0] + c[1] x + ... + c[n - 1] x^(n - 1), by Horner's rule.
double polynomial(std::span<const double> c, double x) noexcept {
    double sum = c.back();
    for (std::size_t i = c.size() - 1; i-- > 0;) {
        sum = (sum * x) + c[i];
    }
    return sum;
}

/// a + b = sum + error exactly, whatever their magnitudes (Knuth).
double twoSum(double a, double b, double& error) noexcept {
    const double kSum = a + b;
    const double kBVirtual = kSum - a;
    const double kAVirtual = kSum - kBVirtual;
    error = (a - kAVirtual) + (b - kBVirtual);
    return kSum;
}

/// a + b = sum + error exactly when |a| >= |b| (Dekker).
double fastTwoSum(double a, double b, double& error) noexcept {
    const double kSum = a + b;
    error = b - (kSum - a);
    return kSum;
}

/// a times b = product + error exactly, for operands whose product and
/// halves stay in range (Veltkamp's split, Dekker's product).
double twoProduct(double a, double b, double& error) noexcept {
    const double kProduct = a * b;
    const double kASplit = a * 134217729.0;
    const double kAHigh = kASplit - (kASplit - a);
    const double kALow = a - kAHigh;
    const double kBSplit = b * 134217729.0;
    const double kBHigh = kBSplit - (kBSplit - b);
    const double kBLow = b - kBHigh;
    error = (((kAHigh * kBHigh) - kProduct) + (kAHigh * kBLow) + (kALow * kBHigh)) + (kALow * kBLow);
    return kProduct;
}

/// e to the x + xLow, for xLow far below an ulp of x, within the range
/// where the result is finite and above 0.
double expPair(double x, double xLow) noexcept {
    const double kK = std::floor((x * kInverseLn2) + 0.5);
    // x - k times the high part is exact; r + rLow is the reduced argument
    // to well beyond double precision.
    const double kReduced = x - (kK * kLn2High);
    double rLow = 0.0;
    const double kR = twoSum(kReduced, -kK * kLn2Low, rLow);
    rLow += xLow;
    // e^r = 1 + r + r^2 (1/2! + r / 3! + ... + r^11 / 13!), the 1 + r added
    // exactly; e^(r + rLow) = e^r (1 + rLow) to first order, and rLow e^r
    // matters when rLow carries a caller's low part.
    const double kTail = kR * kR * polynomial(kExpTaylor, kR);
    double sumLow = 0.0;
    const double kSum = fastTwoSum(1.0, kR, sumLow);
    const double kScaledLow = rLow + (rLow * (kR + kTail));
    return std::ldexp(kSum + (sumLow + (kScaledLow + kTail)), static_cast<int>(kK));
}

/// The natural logarithm of a finite x above 0, as a pair: `low` carries
/// what the returned double cannot, a few ulps of it at most.
double logPair(double x, double& low) noexcept {
    int e = 0;
    double m = std::frexp(x, &e);
    if (m < kSqrtHalf) {
        m *= 2.0;
        e -= 1;
    }
    // Exact by Sterbenz's lemma, m being within a factor of two of 1.
    const double kF = m - 1.0;
    // s = f / (2 + f) as a pair, from 2 + f kept exactly as a pair.
    double denominatorLow = 0.0;
    const double kDenominator = fastTwoSum(2.0, kF, denominatorLow);
    const double kS = kF / kDenominator;
    double backLow = 0.0;
    const double kBack = twoProduct(kS, kDenominator, backLow);
    const double kSLow = ((kF - kBack) - backLow - (kS * denominatorLow)) / kDenominator;
    const double kZ = kS * kS;
    const double kR = kZ * polynomial(kLogSeries, kZ);
    // f^2 / 2 exactly as a pair, then f - f^2/2 exactly as a pair.
    double squareLow = 0.0;
    const double kHalfSquare = 0.5 * twoProduct(kF, kF, squareLow);
    squareLow *= 0.5;
    double headLow = 0.0;
    const double kHead = fastTwoSum(kF, -kHalfSquare, headLow);
    // s (f^2/2 + R), up to 4 percent of the result near m = sqrt(2), as a
    // pair too.
    double innerLow = 0.0;
    const double kInner = twoSum(kHalfSquare, kR, innerLow);
    innerLow += squareLow;
    double termLow = 0.0;
    const double kTerm = twoProduct(kS, kInner, termLow);
    termLow += (kS * innerLow) + (kSLow * kInner);
    // k times kLn2High is exact for every exponent a double has; adding it
    // to the head exactly keeps the cancellation near x = 1/2 exact.
    const auto kK = static_cast<double>(e);
    double totalLow = 0.0;
    const double kTotal = twoSum(kK * kLn2High, kHead, totalLow);
    // The term is too large to round with the low parts, so it joins the
    // high part exactly too; what is left is a few ulps of the high part at
    // most, which the exponential takes as a low part.
    double withTermLow = 0.0;
    const double kWithTerm = twoSum(kTotal, kTerm, withTermLow);
    low = (totalLow + withTermLow) + (headLow + (termLow - squareLow) + (kK * kLn2Low));
    return kWithTerm;
}

/// The sine and cosine of r + rLow for |r| <= pi / 4 and rLow far below an
/// ulp of r.
SineCosine sinCosKernel(double r, double rLow) noexcept {
    double zLow = 0.0;
    const double kZ = twoProduct(r, r, zLow);
    // sin = r + r^3 (-1/3! + z / 5! - ...), with rLow's first-order term.
    const double kSineTail = r * kZ * polynomial(kSinTaylor, kZ);
    const double kSine = r + (kSineTail + (rLow * (1.0 - (0.5 * kZ))));
    // cos = 1 - z / 2 + z^2 (1/4! - z / 6! + ...), 1 - z / 2 exactly as a
    // pair, minus rLow's first-order term r rLow.
    const double kHalfLow = 0.5 * zLow;
    double headLow = 0.0;
    const double kHead = fastTwoSum(1.0, -0.5 * kZ, headLow);
    const double kCosineTail = kZ * kZ * polynomial(kCosTaylor, kZ);
    const double kCosine = kHead + (headLow - kHalfLow + (kCosineTail - (r * rLow)));
    return {.sine = kSine, .cosine = kCosine};
}

/// 2^e for a normal result.
double powerOfTwo(int e) noexcept {
    return std::bit_cast<double>(static_cast<std::uint64_t>(e + 1023) << 52U);
}

/// a b as a 128-bit product: its low word, the high in `high`.
std::uint64_t multiply64(std::uint64_t a, std::uint64_t b, std::uint64_t& high) noexcept {
    const std::uint64_t kALow = a & 0xFFFFFFFFU;
    const std::uint64_t kAHigh = a >> 32U;
    const std::uint64_t kBLow = b & 0xFFFFFFFFU;
    const std::uint64_t kBHigh = b >> 32U;
    const std::uint64_t kLowLow = kALow * kBLow;
    const std::uint64_t kLowHigh = kALow * kBHigh;
    const std::uint64_t kHighLow = kAHigh * kBLow;
    const std::uint64_t kMiddle = (kLowLow >> 32U) + (kLowHigh & 0xFFFFFFFFU) + (kHighLow & 0xFFFFFFFFU);
    high = (kAHigh * kBHigh) + (kLowHigh >> 32U) + (kHighLow >> 32U) + (kMiddle >> 32U);
    return (kMiddle << 32U) | (kLowLow & 0xFFFFFFFFU);
}

/// The 64 bits of 2 / pi from bit `from` on (bit 1 the first after the
/// point), the first of them the most significant.
std::uint64_t twoOverPiBits(int from) noexcept {
    const auto kWord = static_cast<std::size_t>((from - 1) / 64);
    const auto kOffset = static_cast<unsigned>((from - 1) % 64);
    const std::uint64_t kOut = kTwoOverPi[kWord] << kOffset;
    return kOffset == 0 ? kOut : kOut | (kTwoOverPi[kWord + 1] >> (64U - kOffset));
}

/// The 64 bits of p (five words, least significant first, the last 0) from
/// bit `from` up, for -64 < from < 256; bits below 0 read as 0.
std::uint64_t productBits(const std::array<std::uint64_t, 5>& p, int from) noexcept {
    if (from < 0) {
        return p[0] << static_cast<unsigned>(-from);
    }
    const auto kWord = static_cast<std::size_t>(from / 64);
    const auto kOffset = static_cast<unsigned>(from % 64);
    return kOffset == 0 ? p[kWord] : (p[kWord] >> kOffset) | (p[kWord + 1] << (64U - kOffset));
}

/// Payne and Hanek's reduction for x >= kFarAngle, exact for every finite
/// double: x 2 / pi = n + f with |f| <= 1/2, from the window of 192 bits of
/// 2 / pi that the bits of x reach (those before it make multiples of 4,
/// those after it change f by under 2^-137). Returns n modulo 4; r + rLow is
/// f pi / 2.
std::uint32_t reduceFar(double x, double& rOut, double& rLowOut) noexcept {
    const auto kBits = std::bit_cast<std::uint64_t>(x);
    const std::uint64_t kMantissa = (kBits & 0xFFFFFFFFFFFFFU) | 0x10000000000000U;
    const int kE = static_cast<int>(kBits >> 52U) - 1075; // x = mantissa 2^e
    const int kStart = kE > 2 ? kE - 1 : 1;
    // x (2 / pi) = mantissa C 2^-point, C the window from bit start.
    const int kPoint = kStart + 191 - kE;
    const std::uint64_t kC2 = twoOverPiBits(kStart);
    const std::uint64_t kC1 = twoOverPiBits(kStart + 64);
    const std::uint64_t kC0 = twoOverPiBits(kStart + 128);
    std::uint64_t h0 = 0;
    std::uint64_t h1 = 0;
    std::uint64_t h2 = 0;
    const std::uint64_t kL0 = multiply64(kMantissa, kC0, h0);
    const std::uint64_t kL1 = multiply64(kMantissa, kC1, h1);
    const std::uint64_t kL2 = multiply64(kMantissa, kC2, h2);
    std::array<std::uint64_t, 5> p{};
    p[0] = kL0;
    p[1] = h0 + kL1;
    std::uint64_t carry = p[1] < h0 ? 1U : 0U;
    const std::uint64_t kSum = h1 + carry;
    carry = kSum < h1 ? 1U : 0U;
    p[2] = kSum + kL2;
    carry += p[2] < kL2 ? 1U : 0U;
    p[3] = h2 + carry;
    p[4] = 0;
    auto n = static_cast<std::uint32_t>(productBits(p, kPoint) & 3U);
    std::uint64_t high = productBits(p, kPoint - 64);
    std::uint64_t low = productBits(p, kPoint - 128);
    // f at or past 1/2 rounds n up and is taken as f - 1.
    const bool kNegative = (high >> 63U) != 0;
    if (kNegative) {
        n = (n + 1) & 3U;
        low = ~low + 1;
        high = ~high + (low == 0 ? 1U : 0U);
    }
    // Normalized, the fraction's top 53 bits and the rest.
    int shift = 0;
    while (shift < 128 && (high >> 63U) == 0) {
        high = (high << 1U) | (low >> 63U);
        low <<= 1U;
        ++shift;
    }
    const double kFraction = static_cast<double>(high >> 11U) * powerOfTwo(-53 - shift);
    const double kFractionLow = (static_cast<double>(high & 0x7FFU) * powerOfTwo(-64 - shift)) +
                                (static_cast<double>(low) * powerOfTwo(-128 - shift));
    double productLow = 0.0;
    const double kProduct = twoProduct(kFraction, kHalfPiHigh, productLow);
    productLow += (kFraction * kHalfPiLow) + (kFractionLow * kHalfPiHigh);
    const double kR = fastTwoSum(kProduct, productLow, rLowOut);
    rOut = kNegative ? -kR : kR;
    rLowOut = kNegative ? -rLowOut : rLowOut;
    return n;
}

/// atan(z + zLow) for z in [0, 1], as a pair: `low` carries what the
/// returned double cannot.
double arctanPair(double z, double zLow, double& low) noexcept {
    const double kIndex = std::floor((z * 8.0) + 0.5);
    const double kC = kIndex * 0.125;
    // z - c is exact (Sterbenz, or c = 0); 1 + z c is kept as a pair.
    const double kNumerator = z - kC;
    double productLow = 0.0;
    const double kProduct = twoProduct(z, kC, productLow);
    double denominatorLow = 0.0;
    const double kDenominator = fastTwoSum(1.0, kProduct, denominatorLow);
    denominatorLow += productLow;
    const double kU = kNumerator / kDenominator;
    double backLow = 0.0;
    const double kBack = twoProduct(kU, kDenominator, backLow);
    double uLow = ((kNumerator - kBack) - backLow - (kU * denominatorLow)) / kDenominator;
    // zLow moves atan by zLow / (1 + z^2) to first order.
    uLow += zLow / (1.0 + (z * z));
    const double kV = kU * kU;
    const double kTail = kU * kV * polynomial(kAtanSeries, kV);
    const auto kAt = static_cast<std::size_t>(kIndex);
    double sumLow = 0.0;
    const double kSum = twoSum(kAtanEighths[kAt], kU, sumLow);
    low = sumLow + (kAtanEighthsLow[kAt] + uLow + kTail);
    return kSum;
}

/// C's atan2 where x or y is zero or infinite; none for every other pair.
std::optional<double> atan2Special(double y, double x) noexcept {
    const double kAx = std::fabs(x);
    const double kAy = std::fabs(y);
    double angle = 0.0;
    if (std::isinf(kAx) || std::isinf(kAy)) {
        // Infinities of both, of y alone, or of x alone.
        const double kQuarter = kHalfPiHigh * 0.5;
        angle = std::isinf(kAy) ? (std::isinf(kAx) ? kQuarter : kHalfPiHigh) : 0.0;
        if (std::signbit(x)) {
            angle = std::isinf(kAy) ? (std::isinf(kAx) ? 3.0 * kQuarter : kHalfPiHigh) : kPiHigh;
        }
    } else if (kAy == 0.0) {
        angle = std::signbit(x) ? kPiHigh : 0.0;
    } else if (kAx == 0.0) {
        angle = kHalfPiHigh;
    } else {
        return std::nullopt;
    }
    return std::copysign(angle, y);
}

/// C's pow where x or y is 0, 1 or infinite, or x is negative; none for
/// every other pair.
std::optional<double> powSpecial(double x, double y) noexcept {
    if (y == 0.0 || x == 1.0) {
        return 1.0;
    }
    if (std::isnan(x) || std::isnan(y) || x < 0.0) {
        return kQuietNan;
    }
    if (x == 0.0 || std::isinf(x)) {
        // 0 to a positive power and infinity to a negative one are 0.
        return (x == 0.0) == (y > 0.0) ? 0.0 : kInfinity;
    }
    if (std::isinf(y)) {
        return (x > 1.0) == (y > 0.0) ? kInfinity : 0.0;
    }
    return std::nullopt;
}

} // namespace

double exp(double x) noexcept {
    if (std::isnan(x)) {
        return x;
    }
    if (x > kExpOverflow) {
        return kInfinity;
    }
    if (x < kExpUnderflow) {
        return 0.0;
    }
    return expPair(x, 0.0);
}

double exp2(double x) noexcept {
    if (std::isnan(x)) {
        return x;
    }
    if (x >= 1024.0) {
        return kInfinity;
    }
    if (x < -1075.0) {
        return 0.0;
    }
    const double kK = std::floor(x + 0.5);
    // Exact: x and k are within one half of each other.
    const double kF = x - kK;
    // 2^f = 1 + f ln 2 + f^2 ((ln 2)^2 / 2! + ... + f^11 (ln 2)^13 / 13!), the
    // 1 + f ln 2 added exactly, ln 2 carried in two parts.
    double productLow = 0.0;
    const double kProduct = twoProduct(kF, kLn2, productLow);
    productLow += kF * kLn2Tail;
    const double kTail = kF * kF * polynomial(std::span{kExp2Taylor}.subspan(1), kF);
    double sumLow = 0.0;
    const double kSum = fastTwoSum(1.0, kProduct, sumLow);
    return std::ldexp(kSum + (sumLow + (productLow + kTail)), static_cast<int>(kK));
}

double log(double x) noexcept {
    if (std::isnan(x) || x < 0.0) {
        return kQuietNan;
    }
    if (x == 0.0) {
        return -kInfinity;
    }
    if (std::isinf(x)) {
        return x;
    }
    double low = 0.0;
    const double kHigh = logPair(x, low);
    return kHigh + low;
}

double log2(double x) noexcept {
    if (std::isnan(x) || x < 0.0) {
        return kQuietNan;
    }
    if (x == 0.0) {
        return -kInfinity;
    }
    if (std::isinf(x)) {
        return x;
    }
    // A power of two is its exponent exactly; else ln x / ln 2: the
    // logarithm's pair times the nearest double to 1 / ln 2, the high
    // product kept exactly as a pair and the low part's product added to its
    // error, rounded once.
    int e = 0;
    if (std::frexp(x, &e) == 0.5) {
        return static_cast<double>(e - 1);
    }
    double low = 0.0;
    const double kHigh = logPair(x, low);
    double productLow = 0.0;
    const double kProduct = twoProduct(kHigh, kInverseLn2, productLow);
    return kProduct + (productLow + (low * kInverseLn2));
}

double cbrt(double x) noexcept {
    if (!std::isfinite(x) || x == 0.0) {
        return x;
    }
    // |x| = m 2^e with e a multiple of 3 and m in [1/2, 4).
    int e = 0;
    double m = std::frexp(std::fabs(x), &e);
    int rest = e % 3;
    if (rest < 0) {
        rest += 3;
    }
    m = std::ldexp(m, rest);
    e -= rest;
    // Three steps of Halley's iteration, which cubes the relative error,
    // take it from 13 percent at a line through the range to about 1e-20;
    // then one Newton step from the residual m - y^3, computed exactly,
    // squares it and rounds y once.
    double y = 0.6 + (0.25 * m);
    for (int i = 0; i < 3; ++i) {
        const double kCube = y * y * y;
        y = y * (kCube + (2.0 * m)) / ((2.0 * kCube) + m);
    }
    double squareLow = 0.0;
    const double kSquare = twoProduct(y, y, squareLow);
    double cubeLow = 0.0;
    const double kCube = twoProduct(kSquare, y, cubeLow);
    cubeLow += squareLow * y;
    // m - cube is exact (Sterbenz): they agree to many digits.
    const double kResidual = (m - kCube) - cubeLow;
    y += kResidual / (3.0 * kSquare);
    return std::copysign(std::ldexp(y, e / 3), x);
}

double pow(double x, double y) noexcept {
    if (const std::optional<double> kSpecial = powSpecial(x, y); kSpecial.has_value()) {
        return *kSpecial;
    }
    // e^(y ln x), with ln x and the product carried as pairs.
    double logLow = 0.0;
    const double kLogHigh = logPair(x, logLow);
    double product = y * kLogHigh;
    if (product > kExpOverflow) {
        return kInfinity;
    }
    if (product < kExpUnderflow) {
        return 0.0;
    }
    double productLow = 0.0;
    product = twoProduct(y, kLogHigh, productLow);
    productLow += y * logLow;
    return expPair(product, productLow);
}

SineCosine sinCos(double x) noexcept {
    if (!std::isfinite(x)) {
        return {.sine = kQuietNan, .cosine = kQuietNan};
    }
    if (std::fabs(x) < kTinyAngle) {
        return {.sine = x, .cosine = 1.0};
    }
    double r = 0.0;
    double rLow = 0.0;
    std::uint32_t quadrant = 0;
    if (std::fabs(x) < kFarAngle) {
        const double kK = std::floor((x * kInverseHalfPi) + 0.5);
        // x - k p1 is exact (Sterbenz), k p2 and k p3 are exact products for
        // |k| < 2^20, and the sums carry their errors.
        const double kFirst = x - (kK * kHalfPi1);
        double secondLow = 0.0;
        const double kSecond = twoSum(kFirst, -kK * kHalfPi2, secondLow);
        r = fastTwoSum(kSecond, secondLow - (kK * kHalfPi3), rLow);
        // The quadrant, from k modulo 4 computed exactly for any k.
        const double kModulo4 = std::fmod(kK, 4.0);
        quadrant = static_cast<std::uint32_t>(kModulo4 < 0.0 ? kModulo4 + 4.0 : kModulo4);
    } else {
        // -x reduces to -n and -f.
        quadrant = reduceFar(std::fabs(x), r, rLow);
        if (x < 0.0) {
            quadrant = (4U - quadrant) & 3U;
            r = -r;
            rLow = -rLow;
        }
    }
    const SineCosine kKernel = sinCosKernel(r, rLow);
    switch (quadrant) {
    case 0:
        return kKernel;
    case 1:
        return {.sine = kKernel.cosine, .cosine = -kKernel.sine};
    case 2:
        return {.sine = -kKernel.sine, .cosine = -kKernel.cosine};
    default:
        return {.sine = -kKernel.cosine, .cosine = kKernel.sine};
    }
}

double sin(double x) noexcept {
    return sinCos(x).sine;
}

double cos(double x) noexcept {
    return sinCos(x).cosine;
}

double tan(double x) noexcept {
    const SineCosine kBoth = sinCos(x);
    return kBoth.sine / kBoth.cosine;
}

double atan2(double y, double x) noexcept {
    if (std::isnan(x) || std::isnan(y)) {
        return kQuietNan;
    }
    if (const std::optional<double> kSpecial = atan2Special(y, x); kSpecial.has_value()) {
        return *kSpecial;
    }
    const double kAx = std::fabs(x);
    const double kAy = std::fabs(y);
    // The ratio of the smaller to the larger, as a pair, then its angle.
    // Both are first scaled by one power of two, which leaves the angle as
    // it is and keeps Dekker's product in range for any finite pair.
    double small = kAy <= kAx ? kAy : kAx;
    double large = kAy <= kAx ? kAx : kAy;
    int exponent = 0;
    large = std::frexp(large, &exponent);
    small = std::ldexp(small, -exponent);
    const double kZ = small / large;
    double backLow = 0.0;
    const double kBack = twoProduct(kZ, large, backLow);
    const double kZLow = ((small - kBack) - backLow) / large;
    double angleLow = 0.0;
    double angle = arctanPair(kZ, kZLow, angleLow);
    if (kAy > kAx) {
        double low = 0.0;
        angle = twoSum(kHalfPiHigh, -angle, low);
        angleLow = low + (kHalfPiLow - angleLow);
    }
    if (std::signbit(x)) {
        double low = 0.0;
        angle = twoSum(kPiHigh, -angle, low);
        angleLow = low + (kPiLow - angleLow);
    }
    return std::copysign(angle + angleLow, y);
}

double atan(double x) noexcept {
    return atan2(x, 1.0);
}

double asin(double x) noexcept {
    if (!(std::fabs(x) <= 1.0)) {
        return kQuietNan;
    }
    // The angle of (sqrt(1 - x^2), x), 1 - x^2 as (1 - x)(1 + x): 1 - x is
    // exact where the cancellation is.
    return atan2(x, std::sqrt((1.0 - x) * (1.0 + x)));
}

double acos(double x) noexcept {
    if (!(std::fabs(x) <= 1.0)) {
        return kQuietNan;
    }
    return atan2(std::sqrt((1.0 - x) * (1.0 + x)), x);
}

} // namespace rawframe::base
