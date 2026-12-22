#include "rawframe/document/source_text.h"

#include "rawframe/document/json.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace rawframe::document {

namespace {

/// The bytes `file` has once its CRLFs are LFs, moved to its front.
std::size_t withLineFeeds(std::span<char> file) {
    const std::string_view kText{file.data(), file.size()};
    const std::size_t kFirst = kText.find("\r\n");
    if (kFirst == std::string_view::npos || kText.contains('\0') || !wellFormedUtf8(kText)) {
        return file.size();
    }
    std::size_t kept = kFirst;
    for (std::size_t at = kFirst; at < file.size(); ++at) {
        if (file[at] != '\r' || at + 1 == file.size() || file[at + 1] != '\n') {
            file[kept++] = file[at];
        }
    }
    return kept;
}

} // namespace

void endLinesWithLineFeeds(std::string& file) {
    file.resize(withLineFeeds(file));
}

void endLinesWithLineFeeds(std::vector<std::byte>& file) {
    file.resize(withLineFeeds({reinterpret_cast<char*>(file.data()), file.size()}));
}

} // namespace rawframe::document
