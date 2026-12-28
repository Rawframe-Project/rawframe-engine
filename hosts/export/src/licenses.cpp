#include "licenses.h"

#include "folders.h"
#include "rawframe/audio/hrtf.h"
#include "rawframe/content/manifest.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <system_error>
#include <vector>

namespace rawframe::export_tool {

namespace {

/// A section's first line, `=== <library> ===`, as the build writes it.
bool heads(std::string_view line) {
    return line.size() > 8 && line.starts_with("=== ") && line.ends_with(" ===");
}

/// The rate a set is read at for its words, which have none.
constexpr std::uint32_t kReadAt = 48'000;

} // namespace

std::expected<std::string, std::string> hrtfLicenses(const fs::path& cooked) {
    const fs::path kManifest = cooked / "content.manifest";
    const auto kEntries = content::readManifest(readText(kManifest).value_or(std::string{}));
    if (!kEntries.has_value()) {
        return std::unexpected{kManifest.string()};
    }
    std::string text;
    for (const content::ManifestEntry& kEntry : *kEntries) {
        if (kEntry.type.value != audio::kHrtfType) {
            continue;
        }
        const std::string kBytes = readText(cooked / kEntry.locator).value_or(std::string{});
        const auto kSet = audio::Hrtf::load(std::as_bytes(std::span{kBytes}), kReadAt);
        if (!kSet.has_value()) {
            return std::unexpected{(cooked / kEntry.locator).string()};
        }
        text += "=== " + std::string{(*kSet)->name()} + " ===\n\n" + std::string{(*kSet)->license()};
        text += text.ends_with('\n') ? "\n" : "\n\n";
    }
    return text;
}

fs::path licensesBeside(const fs::path& program) {
    std::error_code error;
    if (program.extension() == ".app") {
        return program / (program.stem().string() + ".licenses.txt");
    }
    const fs::path kFile = fs::canonical(program, error);
    return (error ? program : kFile).string() + ".licenses.txt";
}

std::expected<std::string, std::string> licensesFor(std::string_view title,
                                                    std::string_view own,
                                                    std::string_view sets,
                                                    std::string_view awaited,
                                                    std::span<const fs::path> beside) {
    std::string text{title};
    text += "\n";
    text += kBuiltWith;
    if (!own.empty()) {
        text += "\n";
        text += own;
        text += own.ends_with('\n') ? "" : "\n";
    }
    if (!sets.empty()) {
        text += "\nIts sound is heard on headphones through what is named below, under the terms that follow.\n\n";
        text += sets;
    }
    if (!awaited.empty()) {
        text += "\nTO DO before the package is given to players: the client is not in this export, and what it holds\n"
                "is not named below. Put the text beside it, ";
        text += awaited;
        text += ".licenses.txt, in place of these lines.\n";
    }
    text += "\nThe game's programs hold what is named below, each under the terms that follow its name.\n\n";
    std::vector<std::string> named;
    for (const fs::path& kFrom : beside) {
        const auto kTexts = readText(kFrom);
        if (!kTexts.has_value()) {
            return std::unexpected{kFrom.string()};
        }
        bool taken = false;
        bool any = false;
        for (std::size_t at = 0; at < kTexts->size();) {
            const std::size_t kEnd = std::min(kTexts->find('\n', at), kTexts->size() - 1);
            const std::string_view kLine = std::string_view{*kTexts}.substr(at, kEnd - at);
            if (heads(kLine)) {
                any = true;
                taken = !std::ranges::contains(named, kLine);
                if (taken) {
                    named.emplace_back(kLine);
                }
            }
            if (taken) {
                text.append(*kTexts, at, kEnd + 1 - at);
            }
            at = kEnd + 1;
        }
        if (!any) {
            return std::unexpected{kFrom.string() + ", which names no library"};
        }
    }
    return text;
}

} // namespace rawframe::export_tool
