// Coverage-guided fuzzing of replication's records: what a client
// sends a server (input windows, state acknowledgements, checksums, the
// perception it claims, unreliable commands) and what a server sends a
// client (mappings, pace, state, unreliable messages). Every decoder here
// is exact, so a payload any of them accepts must write back to the very
// same bytes.

#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/records.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <span>

using namespace rawframe;

namespace {

template <typename Decode, typename Encode>
void exact(std::span<const std::byte> payload, Decode decode, Encode encode) {
    const auto kDecoded = decode(payload);
    if (!kDecoded.has_value()) {
        return;
    }
    std::array<std::byte, 8192> written{};
    network::Writer writer{written};
    if (!encode(writer, *kDecoded).has_value() || !std::ranges::equal(writer.written(), payload)) {
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> kBytes{reinterpret_cast<const std::byte*>(data), size};
    using namespace world_replication;
    exact(kBytes, decodeInputWindow, encodeInputWindow);
    exact(kBytes, decodeStateAck, encodeStateAck);
    exact(kBytes, decodeChecksum, encodeChecksum);
    exact(kBytes, decodePerception, encodePerception);
    exact(kBytes, decodeMappingDeclaration, encodeMappingDeclaration);
    exact(kBytes, decodeMappingRetirement, encodeMappingRetirement);
    exact(kBytes, decodePace, encodePace);
    exact(kBytes, decodeGameRecord, encodeGameRecord);
    // An input's value or a command's: what is taken is written back as it was,
    // and holds in memory what its fields can.
    using enum WireKind;
    static const ComponentCodec kInput{
        .component = {}, .size = 32, .fields = {{0, Bool}, {4, I32, 3}, {8, F32}, {16, F64}, {24, U16}, {28, F32}}};
    if (kInput.takes(kBytes)) {
        std::array<std::byte, 32> value{};
        network::Reader whole{kBytes};
        std::array<std::byte, 32> written{};
        network::Writer writer{written};
        if (!kInput.decode(whole, value.data()).has_value() || !wellFormed(kInput.fields, value) ||
            !kInput.encode(value.data(), writer).has_value() || !std::ranges::equal(writer.written(), kBytes)) {
            std::abort();
        }
    }
    static_cast<void>(wellFormed(kInput.fields, kBytes));
    // A state payload: its header, then as many record heads as it reads, each
    // written back as it was.
    network::Reader reader{kBytes};
    const auto kSame = [&](std::size_t before, auto encode) {
        std::array<std::byte, 64> written{};
        network::Writer writer{written};
        if (!encode(writer).has_value() ||
            !std::ranges::equal(writer.written(), kBytes.subspan(size - before, before - reader.remaining()))) {
            std::abort();
        }
    };
    const auto kHeader = decodeStateHeader(reader);
    if (kHeader.has_value()) {
        kSame(size, [&](network::Writer& writer) {
            return encodeStateHeader(writer, *kHeader);
        });
        for (std::size_t before = reader.remaining();; before = reader.remaining()) {
            const auto kHead = decodeStateRecordHead(reader, 64);
            if (!kHead.has_value()) {
                break;
            }
            kSame(before, [&](network::Writer& writer) {
                return encodeStateRecordHead(writer, *kHead, 64);
            });
        }
    }
    return 0;
}
