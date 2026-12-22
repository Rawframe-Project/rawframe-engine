// A source file's line endings: CRLF read as LF where the file is text, and
// nothing else of any file touched.

#include "rawframe/document/source_text.h"
#include "rawframe/test/test.h"

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;

namespace {

/// What `file` becomes, the same whichever way its bytes are held.
std::string ended(std::string_view file) {
    std::string text{file};
    document::endLinesWithLineFeeds(text);
    std::vector<std::byte> bytes(file.size());
    if (!bytes.empty()) {
        std::memcpy(bytes.data(), file.data(), file.size());
    }
    document::endLinesWithLineFeeds(bytes);
    RAWFRAME_EXPECT(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()) == text);
    return text;
}

} // namespace

RAWFRAME_TEST(ATextFilesLinesEndWithLineFeeds) {
    RAWFRAME_EXPECT(ended("a\r\nb\r\n\r\nc") == "a\nb\n\nc");
    RAWFRAME_EXPECT(ended("\r\n") == "\n");
    RAWFRAME_EXPECT(ended("caf\xc3\xa9\r\n") == "caf\xc3\xa9\n");
    RAWFRAME_EXPECT(ended("a\nb\n") == "a\nb\n");
    RAWFRAME_EXPECT(ended("").empty());
    // A carriage return alone is the text's own.
    RAWFRAME_EXPECT(ended("a\rb\r\nc\r") == "a\rb\nc\r");
    RAWFRAME_EXPECT(ended("a\r\r\nb") == "a\r\nb");
}

RAWFRAME_TEST(AFileThatIsNoTextIsLeftAsItIs) {
    // A picture's first bytes, and one with no NUL.
    constexpr std::string_view kPicture{"\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16};
    RAWFRAME_EXPECT(ended(kPicture) == kPicture);
    constexpr std::string_view kNoNul = "\xff\xd8\r\n\xff\xd9";
    RAWFRAME_EXPECT(ended(kNoNul) == kNoNul);
    constexpr std::string_view kNulAfter{"a\r\nb\0c", 6};
    RAWFRAME_EXPECT(ended(kNulAfter) == kNulAfter);
}
