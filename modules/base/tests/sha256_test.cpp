// SHA-256 against FIPS 180-4 / NIST vectors, pieces fed any way, and empty
// pieces, which may carry no pointer.

#include "rawframe/base/sha256.h"
#include "rawframe/test/test.h"

#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe::base;

namespace {

std::string hex(const Sha256Digest& digest) {
    constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    for (const std::byte kByte : digest) {
        text.push_back(kDigits[std::to_integer<unsigned>(kByte) >> 4U]);
        text.push_back(kDigits[std::to_integer<unsigned>(kByte) & 0xFU]);
    }
    return text;
}

} // namespace

RAWFRAME_TEST(Sha256MatchesNistVectors) {
    RAWFRAME_EXPECT(hex(sha256("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    RAWFRAME_EXPECT(hex(sha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    RAWFRAME_EXPECT(hex(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
                    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    Sha256 million;
    const std::string kThousand(1000, 'a');
    for (int round = 0; round < 1000; ++round) {
        million.update(kThousand);
    }
    RAWFRAME_EXPECT(hex(million.finish()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

RAWFRAME_TEST(Sha256IsTheSameInAnyPieces) {
    const std::string kText(1000, 'x');
    const Sha256Digest kWhole = sha256(kText);
    for (const std::size_t kPiece :
         {std::size_t{1}, std::size_t{7}, std::size_t{63}, std::size_t{64}, std::size_t{65}}) {
        Sha256 pieces;
        for (std::size_t at = 0; at < kText.size(); at += kPiece) {
            pieces.update(std::string_view{kText}.substr(at, kPiece));
        }
        RAWFRAME_EXPECT(pieces.finish() == kWhole);
    }
}

RAWFRAME_TEST(Sha256IsTheSameWithTheProcessorsInstructionsAndWithout) {
    // Every byte another, begun off any boundary: one block, several, and a rest.
    std::vector<std::byte> bytes(1000);
    for (std::size_t at = 0; at < bytes.size(); ++at) {
        bytes[at] = static_cast<std::byte>((at * 151) ^ (at >> 3U));
    }
    const auto kBy = [&bytes](Sha256::By by, std::size_t length) {
        Sha256 hasher{by};
        hasher.update(std::span{bytes}.subspan(1, length));
        return hex(hasher.finish());
    };
    if (!sha256Instructions()) {
        std::printf("this processor has no SHA-256 instructions: only the plain code was run\n");
    }
    for (const auto& [kLength, kDigest] :
         {std::pair{std::size_t{64},
                    std::string_view{"5fb185ea7714ebb52a20006c176b50da4229ba9f900663cc44852125cd5b0794"}},
          std::pair{std::size_t{999},
                    std::string_view{"f90a302e0a2cbf39a86331b6801a4c08455a8b43dfacc5ddec8c45329071ef18"}}}) {
        RAWFRAME_EXPECT(kBy(Sha256::By::PlainCode, kLength) == kDigest);
        RAWFRAME_EXPECT(!sha256Instructions() || kBy(Sha256::By::Instructions, kLength) == kDigest);
    }
}

RAWFRAME_TEST(Sha256TakesEmptyPiecesWithNoPointer) {
    Sha256 pieces;
    pieces.update(std::span<const std::byte>{});
    pieces.update("ab");
    pieces.update(std::span<const std::byte>{});
    pieces.update("c");
    RAWFRAME_EXPECT(pieces.finish() == sha256("abc"));
}
