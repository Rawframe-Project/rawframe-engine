#include "rawframe/content/named_path.h"

#include "rawframe/document/json.h"

#include <algorithm>
#include <array>
#include <vector>

namespace rawframe::content {

namespace {

/// Whether Windows opens a device by this part of a path: by what stands
/// before its first dot, in any case.
bool device(std::string_view part) noexcept {
    std::string_view stem = part.substr(0, part.find('.'));
    while (stem.ends_with(' ')) {
        stem.remove_suffix(1);
    }
    const auto kIs = [stem](std::string_view name) {
        return std::ranges::equal(stem.substr(0, name.size()), name, [](char written, char lower) {
            return (written >= 'A' && written <= 'Z' ? static_cast<char>(written + ('a' - 'A')) : written) == lower;
        });
    };
    constexpr std::array<std::string_view, 6> kWhole = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    if (std::ranges::any_of(kWhole, [&](std::string_view name) {
            return stem.size() == name.size() && kIs(name);
        })) {
        return true;
    }
    if (!kIs("com") && !kIs("lpt")) {
        return false;
    }
    // A digit, or one of the three raised digits Windows takes for one.
    const std::string_view kNumber = stem.substr(3);
    return (kNumber.size() == 1 && kNumber[0] >= '0' && kNumber[0] <= '9') || kNumber == "\xc2\xb9" ||
           kNumber == "\xc2\xb2" || kNumber == "\xc2\xb3";
}

bool portablePart(std::string_view part) noexcept {
    if (part.empty() || part == "." || part == "..") {
        return true;
    }
    return !part.ends_with(' ') && !part.ends_with('.') && !device(part) &&
           std::ranges::none_of(part, [](char character) {
               return static_cast<unsigned char>(character) < 0x20 ||
                      std::string_view{"\\:<>\"|?*"}.contains(character);
           });
}

/// Calls `take` with each part of `path`, until one is not taken.
template <typename Take> bool eachPart(std::string_view path, Take take) {
    for (std::size_t at = 0; at <= path.size();) {
        const std::size_t kEnd = std::min(path.find('/', at), path.size());
        if (!take(path.substr(at, kEnd - at))) {
            return false;
        }
        at = kEnd + 1;
    }
    return true;
}

} // namespace

bool portablePath(std::string_view named) noexcept {
    return !named.empty() && !named.starts_with('/') && document::wellFormedUtf8(named) &&
           eachPart(named, portablePart);
}

std::optional<std::string> pathWithin(std::string_view named, std::string_view folder) {
    if (!portablePath(named)) {
        return std::nullopt;
    }
    std::vector<std::string_view> parts;
    const auto kTake = [&parts](std::string_view part) {
        if (part == "..") {
            if (parts.empty()) {
                return false;
            }
            parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        return true;
    };
    if (!eachPart(folder, kTake) || !eachPart(named, kTake)) {
        return std::nullopt;
    }
    std::string made;
    for (const std::string_view kPart : parts) {
        made += made.empty() ? "" : "/";
        made += kPart;
    }
    return made.empty() ? "." : made;
}

#if RAWFRAME_FILE_SYSTEM
std::optional<std::filesystem::path>
fileWithin(const std::filesystem::path& root, std::string_view named, std::string_view folder) {
    const std::optional<std::string> kPath = pathWithin(named, folder);
    if (!kPath) {
        return std::nullopt;
    }
    std::error_code error;
    const std::filesystem::path kRoot = std::filesystem::canonical(root.empty() ? "." : root, error);
    if (error) {
        return std::nullopt;
    }
    std::filesystem::path file = std::filesystem::weakly_canonical(kRoot / *kPath, error);
    if (error || std::ranges::mismatch(kRoot, file).in1 != kRoot.end()) {
        return std::nullopt;
    }
    return file;
}
#endif

} // namespace rawframe::content
