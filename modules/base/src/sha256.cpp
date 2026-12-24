#include "rawframe/base/sha256.h"

#include <algorithm>
#include <cstring>

// The processor's own instructions, where it may have them: asked once as the program
// runs on x86-64 and on Arm's Linux and Android, and always there on Apple's.
#if defined(__x86_64__) || defined(_M_X64)
#define RAWFRAME_SHA256_X86 1
#include <cpuid.h>
#include <immintrin.h>
#elif defined(__aarch64__) && defined(__clang__) && (defined(__ARM_FEATURE_SHA2) || defined(__linux__))
#define RAWFRAME_SHA256_ARM 1
#include <arm_neon.h>
#if !defined(__ARM_FEATURE_SHA2)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif
#endif

namespace rawframe::base {

namespace {

constexpr std::array<std::uint32_t, 64> kRounds = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

constexpr std::uint32_t rotate(std::uint32_t value, unsigned by) noexcept {
    return (value >> by) | (value << (32U - by));
}

using State = std::array<std::uint32_t, 8>;

#if RAWFRAME_SHA256_X86

bool hasInstructions() noexcept {
    unsigned a = 0;
    unsigned b = 0;
    unsigned c = 0;
    unsigned d = 0;
    if (__get_cpuid(1, &a, &b, &c, &d) == 0 || (c & bit_SSSE3) == 0 || (c & bit_SSE4_1) == 0) {
        return false;
    }
    constexpr unsigned kSha = 1U << 29U;
    return __get_cpuid_count(7, 0, &a, &b, &c, &d) != 0 && (b & kSha) != 0;
}

__attribute__((target("sha,sse4.1,ssse3"))) void
roundsOf(State& state, const std::byte* data, std::size_t blocks) noexcept {
    const auto kLoad = [](const void* from) __attribute__((target("sha,sse4.1,ssse3"))) {
        return _mm_loadu_si128(static_cast<const __m128i*>(from));
    };
    const __m128i kBigEndian = _mm_set_epi64x(0x0c0d0e0f08090a0b, 0x0405060700010203);
    // The rounds take the eight words as two of every pair: A B E F and C D G H.
    const __m128i kLow = _mm_shuffle_epi32(kLoad(state.data()), 0xB1);
    const __m128i kHigh = _mm_shuffle_epi32(kLoad(state.data() + 4), 0x1B);
    __m128i first = _mm_alignr_epi8(kLow, kHigh, 8);
    __m128i second = _mm_blend_epi16(kHigh, kLow, 0xF0);
    for (; blocks > 0; --blocks, data += 64) {
        const __m128i kFirst = first;
        const __m128i kSecond = second;
        __m128i words[4];
        for (std::size_t at = 0; at < 4; ++at) {
            words[at] = _mm_shuffle_epi8(kLoad(data + (at * 16)), kBigEndian);
        }
        for (std::size_t four = 0; four < 16; ++four) {
            __m128i& now = words[four % 4];
            if (four >= 4) {
                const __m128i& kLast = words[(four + 3) % 4];
                now = _mm_sha256msg1_epu32(now, words[(four + 1) % 4]);
                now = _mm_add_epi32(now, _mm_alignr_epi8(kLast, words[(four + 2) % 4], 4));
                now = _mm_sha256msg2_epu32(now, kLast);
            }
            const __m128i kKeyed = _mm_add_epi32(now, kLoad(&kRounds[four * 4]));
            second = _mm_sha256rnds2_epu32(second, first, kKeyed);
            first = _mm_sha256rnds2_epu32(first, second, _mm_shuffle_epi32(kKeyed, 0x0E));
        }
        first = _mm_add_epi32(first, kFirst);
        second = _mm_add_epi32(second, kSecond);
    }
    first = _mm_shuffle_epi32(first, 0x1B);
    second = _mm_shuffle_epi32(second, 0xB1);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state.data()), _mm_blend_epi16(first, second, 0xF0));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state.data() + 4), _mm_alignr_epi8(second, first, 8));
}

#elif RAWFRAME_SHA256_ARM

bool hasInstructions() noexcept {
#if defined(__ARM_FEATURE_SHA2)
    return true;
#else
    return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
#endif
}

#if !defined(__ARM_FEATURE_SHA2)
__attribute__((target("sha2")))
#endif
void roundsOf(State& state, const std::byte* data, std::size_t blocks) noexcept {
    uint32x4_t first = vld1q_u32(state.data());
    uint32x4_t second = vld1q_u32(state.data() + 4);
    for (; blocks > 0; --blocks, data += 64) {
        const uint32x4_t kFirst = first;
        const uint32x4_t kSecond = second;
        uint32x4_t words[4];
        for (std::size_t at = 0; at < 4; ++at) {
            words[at] =
                vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(reinterpret_cast<const std::uint8_t*>(data + (at * 16)))));
        }
        for (std::size_t four = 0; four < 16; ++four) {
            uint32x4_t& now = words[four % 4];
            if (four >= 4) {
                now = vsha256su1q_u32(
                    vsha256su0q_u32(now, words[(four + 1) % 4]), words[(four + 2) % 4], words[(four + 3) % 4]);
            }
            const uint32x4_t kKeyed = vaddq_u32(now, vld1q_u32(&kRounds[four * 4]));
            const uint32x4_t kBefore = first;
            first = vsha256hq_u32(first, second, kKeyed);
            second = vsha256h2q_u32(second, kBefore, kKeyed);
        }
        first = vaddq_u32(first, kFirst);
        second = vaddq_u32(second, kSecond);
    }
    vst1q_u32(state.data(), first);
    vst1q_u32(state.data() + 4, second);
}

#else

constexpr bool hasInstructions() noexcept {
    return false;
}

void roundsOf(State& /*state*/, const std::byte* /*data*/, std::size_t /*blocks*/) noexcept {
}

#endif

} // namespace

bool sha256Instructions() noexcept {
    static const bool kHas = hasInstructions();
    return kHas;
}

Sha256::Sha256() noexcept : Sha256(sha256Instructions() ? By::Instructions : By::PlainCode) {
}

Sha256::Sha256(By by) noexcept
    : state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, by_(by) {
}

void Sha256::blocks(const std::byte* data, std::size_t count) noexcept {
    if (by_ == By::Instructions) {
        roundsOf(state_, data, count);
        return;
    }
    for (; count > 0; --count, data += 64) {
        block(data);
    }
}

void Sha256::block(const std::byte* data) noexcept {
    std::array<std::uint32_t, 64> words{};
    for (std::size_t index = 0; index < 16; ++index) {
        words[index] = (std::to_integer<std::uint32_t>(data[index * 4]) << 24U) |
                       (std::to_integer<std::uint32_t>(data[(index * 4) + 1]) << 16U) |
                       (std::to_integer<std::uint32_t>(data[(index * 4) + 2]) << 8U) |
                       std::to_integer<std::uint32_t>(data[(index * 4) + 3]);
    }
    for (std::size_t index = 16; index < 64; ++index) {
        const std::uint32_t kLow =
            rotate(words[index - 15], 7) ^ rotate(words[index - 15], 18) ^ (words[index - 15] >> 3U);
        const std::uint32_t kHigh =
            rotate(words[index - 2], 17) ^ rotate(words[index - 2], 19) ^ (words[index - 2] >> 10U);
        words[index] = words[index - 16] + kLow + words[index - 7] + kHigh;
    }
    std::array<std::uint32_t, 8> working = state_;
    for (std::size_t index = 0; index < 64; ++index) {
        const std::uint32_t kSumHigh = rotate(working[4], 6) ^ rotate(working[4], 11) ^ rotate(working[4], 25);
        const std::uint32_t kChoose = (working[4] & working[5]) ^ (~working[4] & working[6]);
        const std::uint32_t kFirst = working[7] + kSumHigh + kChoose + kRounds[index] + words[index];
        const std::uint32_t kSumLow = rotate(working[0], 2) ^ rotate(working[0], 13) ^ rotate(working[0], 22);
        const std::uint32_t kMajority =
            (working[0] & working[1]) ^ (working[0] & working[2]) ^ (working[1] & working[2]);
        const std::uint32_t kSecond = kSumLow + kMajority;
        working[7] = working[6];
        working[6] = working[5];
        working[5] = working[4];
        working[4] = working[3] + kFirst;
        working[3] = working[2];
        working[2] = working[1];
        working[1] = working[0];
        working[0] = kFirst + kSecond;
    }
    for (std::size_t index = 0; index < 8; ++index) {
        state_[index] += working[index];
    }
}

void Sha256::update(std::span<const std::byte> bytes) noexcept {
    // An empty span may hold no pointer at all, which memcpy may not be given.
    if (bytes.empty()) {
        return;
    }
    length_ += bytes.size();
    std::size_t at = 0;
    if (buffered_ != 0) {
        const std::size_t kTake = std::min(bytes.size(), buffer_.size() - buffered_);
        std::memcpy(buffer_.data() + buffered_, bytes.data(), kTake);
        buffered_ += kTake;
        at = kTake;
        if (buffered_ < buffer_.size()) {
            return;
        }
        blocks(buffer_.data(), 1);
        buffered_ = 0;
    }
    if (const std::size_t kWhole = (bytes.size() - at) / 64; kWhole > 0) {
        blocks(bytes.data() + at, kWhole);
        at += kWhole * 64;
    }
    if (at < bytes.size()) {
        std::memcpy(buffer_.data(), bytes.data() + at, bytes.size() - at);
        buffered_ = bytes.size() - at;
    }
}

Sha256Digest Sha256::finish() noexcept {
    // A one bit, zeros to 56 bytes into a block, then the length in bits.
    const std::uint64_t kBits = length_ * 8U;
    const std::byte kOne{0x80};
    update(std::span{&kOne, 1});
    const std::byte kZero{0};
    while (buffered_ != 56) {
        update(std::span{&kZero, 1});
    }
    std::array<std::byte, 8> length{};
    for (std::size_t index = 0; index < 8; ++index) {
        length[index] = static_cast<std::byte>((kBits >> (8U * (7U - index))) & 0xFFU);
    }
    update(length);
    Sha256Digest digest{};
    for (std::size_t index = 0; index < 8; ++index) {
        for (std::size_t part = 0; part < 4; ++part) {
            digest[(index * 4) + part] = static_cast<std::byte>((state_[index] >> (8U * (3U - part))) & 0xFFU);
        }
    }
    return digest;
}

Sha256Digest sha256(std::span<const std::byte> bytes) noexcept {
    Sha256 hasher;
    hasher.update(bytes);
    return hasher.finish();
}

Sha256Digest sha256(std::string_view text) noexcept {
    Sha256 hasher;
    hasher.update(text);
    return hasher.finish();
}

} // namespace rawframe::base
