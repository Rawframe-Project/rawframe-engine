// The install tool: a launcher's installing and updating as a
// process, over rawframe.install. It updates a library to a Composition from
// an origin, rolls it back, heals it, collects what it no longer needs, and
// says what is installed. Never part of a client or a server.
//
//   rawframe-install update <library> <record> <origin> [--authorities <file>]
//   rawframe-install follow <library> <subject> <channel> <origin> [--authorities <file>]
//   rawframe-install rollback <library>
//   rawframe-install heal <library> <origin> [--authorities <file>]
//   rawframe-install collect <library>
//   rawframe-install status <library>
//
// `follow` checks a subject's channel on the origin: its
// pointer and the Release it names, each verified against the key set the
// library pins for the subject's publisher, the pointer past the one the
// library last followed, then updates to the Release's Composition. The
// pointer it last followed is `current`, and nothing changes. A folder's
// programs are of this one's version, so it goes by the pointer for that
// version where the origin has one, and a game that another version of the
// engine built is not installed: `follow` ends with 4 where that is an older one.
// It ends with 3, whatever it installed, where the channel has a game of a newer
// engine, and names that on a line of its own (`newer engine ...`).
//
// An origin is a mirror laid out as a library: a directory, or an http or
// https URL, whose certificate is verified against the system's
// authorities, or those of `--authorities <PEM file>` given last. `update`
// and `heal` print
// what they fetched; `status` prints the active Composition and those
// retained, newest first, each with the path of its kept record, which a
// launcher names as `content.composition` beside `content.library`.

#include "http_origin.h"
#include "rawframe/base/files.h"
#include "rawframe/content/composition_record.h"
#include "rawframe/content/identity.h"
#include "rawframe/content/library.h"
#include "rawframe/install/errors.h"
#include "rawframe/install/installation.h"
#include "rawframe/release/release.h"

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace {

using rawframe::install::Installation;

void print(const rawframe::result::Error& error) {
    std::fprintf(
        stderr, "rawframe-install: %.*s\n", static_cast<int>(error.description().size()), error.description().data());
    for (const auto& field : error.context()) {
        std::fprintf(stderr,
                     "  %.*s: %.*s\n",
                     static_cast<int>(field.key.size()),
                     field.key.data(),
                     static_cast<int>(field.value.size()),
                     field.value.data());
    }
}

std::string_view contextOf(const rawframe::result::Error& error, std::string_view key) {
    for (const auto& field : error.context()) {
        if (field.key == key) {
            return field.value;
        }
    }
    return {};
}

/// One line for each game of a newer engine, by which a launcher knows whether
/// it told the player of it.
void newer(std::string_view engine, std::string_view sequence) {
    std::printf("newer engine %.*s, sequence %.*s\n",
                static_cast<int>(engine.size()),
                engine.data(),
                static_cast<int>(sequence.size()),
                sequence.data());
}

void report(std::string_view what, const rawframe::install::UpdateReport& done) {
    std::printf("%.*s: fetched %zu blobs, %llu bytes, healed %zu\n",
                static_cast<int>(what.size()),
                what.data(),
                done.fetched,
                static_cast<unsigned long long>(done.fetchedBytes),
                done.healed);
}

void line(std::string_view what, const std::filesystem::path& library, const rawframe::base::Sha256Digest& id) {
    std::printf("%.*s %s %s\n",
                static_cast<int>(what.size()),
                what.data(),
                rawframe::content::ContentDigest{.bytes = id}.text().c_str(),
                // In the platform's own separators, as the library's was given.
                (library / rawframe::content::compositionPathOf(id)).make_preferred().string().c_str());
}

/// The origin `text` names: a directory or a URL.
rawframe::result::Result<std::unique_ptr<rawframe::install::Origin>>
originOf(std::string_view text, const std::filesystem::path& authorities) {
    if (rawframe::install_tool::overHttp(text)) {
        return rawframe::install_tool::mirrorOver(text, {.authorities = authorities, .agent = "rawframe-install"});
    }
    return rawframe::install::mirrorAt(std::filesystem::path{text});
}

int run(std::string_view command, const std::filesystem::path& library, int argc, char** argv) {
    // `--authorities <file>`, last, for an origin over https.
    std::filesystem::path authorities;
    if (argc >= 4 && std::string_view{argv[argc - 2]} == "--authorities") {
        authorities = argv[argc - 1];
        argc -= 2;
    }
    auto installation = Installation::open(library);
    if (!installation.has_value()) {
        print(installation.error());
        return 1;
    }
    if (command == "update" && argc == 5) {
        const std::string kRecord = rawframe::base::readWholeFile(argv[3], rawframe::content::kMaximumCompositionRecord)
                                        .value_or(std::string{});
        auto origin = originOf(argv[4], authorities);
        const auto kDone = origin.has_value() ? installation->update(kRecord, **origin)
                                              : rawframe::result::Result<rawframe::install::UpdateReport>{
                                                    std::unexpected<rawframe::result::Error>{origin.error().clone()}};
        if (!kDone.has_value()) {
            print(kDone.error());
            return 1;
        }
        report("updated", *kDone);
        return 0;
    }
    if (command == "follow" && argc == 6) {
        const auto kChannel = rawframe::release::channelNamed(argv[4]);
        if (!kChannel.has_value()) {
            std::fputs("rawframe-install: a channel is stable, beta, or nightly\n", stderr);
            return 1;
        }
        auto origin = originOf(argv[5], authorities);
        const auto kDone = origin.has_value()
                               ? installation->follow(argv[3], *kChannel, **origin, RAWFRAME_ENGINE_VERSION)
                               : rawframe::result::Result<rawframe::install::Followed>{
                                     std::unexpected<rawframe::result::Error>{origin.error().clone()}};
        if (!kDone.has_value()) {
            using rawframe::install::InstallError;
            const rawframe::result::Error& kError = kDone.error();
            print(kError);
            const auto kIs = [&kError](InstallError which) {
                return kError.domain() == rawframe::install::kInstallDomain &&
                       kError.code() == rawframe::install::code(which);
            };
            if (kIs(InstallError::NewerEngine)) {
                newer(contextOf(kError, "built by"), contextOf(kError, "sequence"));
                return 3;
            }
            return kIs(InstallError::OlderEngine) ? 4 : 1;
        }
        if (kDone->current) {
            std::printf("current %s %s, release %s, sequence %lld\n",
                        argv[3],
                        argv[4],
                        rawframe::content::ContentDigest{.bytes = kDone->release}.text().c_str(),
                        static_cast<long long>(kDone->sequence));
        } else {
            std::printf("followed %s %s to %s, release %s, sequence %lld\n",
                        argv[3],
                        argv[4],
                        kDone->version.c_str(),
                        rawframe::content::ContentDigest{.bytes = kDone->release}.text().c_str(),
                        static_cast<long long>(kDone->sequence));
            report("updated", kDone->update);
        }
        if (kDone->newer.has_value()) {
            newer(kDone->newer->engine, std::to_string(kDone->newer->sequence));
            return 3;
        }
        return 0;
    }
    if (command == "heal" && argc == 4) {
        auto origin = originOf(argv[3], authorities);
        const auto kDone = origin.has_value() ? installation->heal(**origin)
                                              : rawframe::result::Result<rawframe::install::UpdateReport>{
                                                    std::unexpected<rawframe::result::Error>{origin.error().clone()}};
        if (!kDone.has_value()) {
            print(kDone.error());
            return 1;
        }
        report("healed", *kDone);
        return 0;
    }
    if (command == "rollback" && argc == 3) {
        const auto kDone = installation->rollback();
        if (!kDone.has_value()) {
            print(kDone.error());
            return 1;
        }
        line("active", library, *installation->installed().active);
        return 0;
    }
    if (command == "collect" && argc == 3) {
        const auto kRemoved = installation->collect();
        if (!kRemoved.has_value()) {
            print(kRemoved.error());
            return 1;
        }
        std::printf("collected %zu blobs\n", *kRemoved);
        return 0;
    }
    if (command == "status" && argc == 3) {
        if (installation->installed().active.has_value()) {
            line("active", library, *installation->installed().active);
        }
        for (const rawframe::base::Sha256Digest& each : installation->installed().retained) {
            line("retained", library, each);
        }
        return 0;
    }
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    const int kStatus = argc >= 3 ? run(argv[1], argv[2], argc, argv) : 2;
    if (kStatus == 2) {
        std::fputs("usage: rawframe-install update <library> <record> <origin> [--authorities <file>]\n"
                   "       rawframe-install follow <library> <subject> <channel> <origin> [--authorities <file>]\n"
                   "       rawframe-install rollback <library>\n"
                   "       rawframe-install heal <library> <origin> [--authorities <file>]\n"
                   "       rawframe-install collect <library>\n"
                   "       rawframe-install status <library>\n",
                   stderr);
    }
    return kStatus;
}
