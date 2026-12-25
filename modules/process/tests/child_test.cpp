// Child processes: a child's exit code, its output and error in one
// file, its arguments passed as they are (spaces, quotes, and UTF-8 too), the
// variables withheld from it, a stop request it answers as a Host does, a
// kill, a kill when its owner goes, and a program that cannot be started.

#include "rawframe/process/child.h"
#include "rawframe/process/errors.h"
#include "rawframe/test/files.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace rawframe;
using process::Child;
using process::ChildSettings;

namespace {

/// Its exit code within five seconds, or nothing.
std::optional<int> waitFor(Child& child) {
    for (int tick = 0; tick < 500; ++tick) {
        if (const auto kCode = child.exited()) {
            return kCode;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    return std::nullopt;
}

/// Whether `path` holds `text` within five seconds.
bool waitForText(const std::filesystem::path& path, const std::string& text) {
    for (int tick = 0; tick < 500; ++tick) {
        if (std::filesystem::exists(path) && test::readFile(path.string()) == text) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    return false;
}

/// Whether `started` started, saying why where it did not.
bool startedAll(const result::Result<Child>& started) {
    if (!started.has_value()) {
        const std::string_view kWhy = started.error().description();
        std::printf("not started: %.*s\n", static_cast<int>(kWhy.size()), kWhy.data());
        for (const result::ContextField& kEach : started.error().context()) {
            std::printf("  %.*s = %.*s\n",
                        static_cast<int>(kEach.key.size()),
                        kEach.key.data(),
                        static_cast<int>(kEach.value.size()),
                        kEach.value.data());
        }
    }
    return started.has_value();
}

std::filesystem::path scratch(const char* name) {
    std::filesystem::path directory = test::scratchDirectory("process");
    std::filesystem::create_directories(directory);
    return directory / name;
}

} // namespace

RAWFRAME_TEST(AChildEndsWithItsCodeAndSaysWhatItWasGiven) {
    auto ended = Child::start({.program = RAWFRAME_PROCESS_CHILD, .arguments = {"exit", "7"}});
    RAWFRAME_EXPECT(ended.has_value() && ended->id() != 0);
    if (ended.has_value()) {
        RAWFRAME_EXPECT(waitFor(*ended) == 7);
        // Once known, the answer stays.
        RAWFRAME_EXPECT(ended->exited() == 7);
    }
    // Its arguments as they were given, its output and error in one file;
    // one in Turkish and Japanese, as UTF-8 both ways on Windows too.
    const std::filesystem::path kSaid = scratch("said.txt");
    auto said = Child::start({.program = RAWFRAME_PROCESS_CHILD,
                              .arguments = {"say", "two words", "a \"quote\"", "back\\slash\\", "", "Sıraç 日本"},
                              .output = kSaid});
    RAWFRAME_EXPECT(startedAll(said));
    if (said.has_value()) {
        RAWFRAME_EXPECT(waitFor(*said) == 0);
        RAWFRAME_EXPECT(test::readFile(kSaid.string()) == "two words|a \"quote\"|back\\slash\\||Sıraç 日本|said\n");
    }
}

RAWFRAME_TEST(AChildThatStopsWithThisIsToldWhoThisIs) {
    // Told this process's identity, and only when it is to stop with it;
    // one this process was told itself is not passed on.
#if defined(_WIN32)
    const std::string kThis = std::to_string(::GetCurrentProcessId());
    const auto kTell = [](const char* value) {
        ::_putenv_s(process::kParentVariable, value);
    };
#else
    const std::string kThis = std::to_string(::getpid());
    const auto kTell = [](const char* value) {
        if (value[0] == '\0') {
            ::unsetenv(process::kParentVariable);
        } else {
            ::setenv(process::kParentVariable, value, 1);
        }
    };
#endif
    const std::filesystem::path kTold = scratch("told.txt");
    auto told = Child::start(
        {.program = RAWFRAME_PROCESS_CHILD, .arguments = {"parent"}, .output = kTold, .stopsWithThis = true});
    RAWFRAME_EXPECT(startedAll(told));
    if (told.has_value()) {
        RAWFRAME_EXPECT(waitFor(*told) == 0);
        RAWFRAME_EXPECT(test::readFile(kTold.string()) == kThis);
    }
    kTell("1");
    const std::filesystem::path kUntold = scratch("untold.txt");
    auto untold = Child::start({.program = RAWFRAME_PROCESS_CHILD, .arguments = {"parent"}, .output = kUntold});
    kTell("");
    RAWFRAME_EXPECT(startedAll(untold));
    if (untold.has_value()) {
        RAWFRAME_EXPECT(waitFor(*untold) == 0);
        RAWFRAME_EXPECT(test::readFile(kUntold.string()) == "none");
    }
}

RAWFRAME_TEST(AChildIsNotGivenTheVariablesWithheldFromIt) {
    // Withheld by name, in any case on Windows, whose names ignore it; the
    // others are given as they are.
#if defined(_WIN32)
    const auto kSet = [](const char* name, const char* value) {
        ::_putenv_s(name, value);
    };
    const std::vector<std::string> kWithheld = {"rawframe_withheld"};
#else
    const auto kSet = [](const char* name, const char* value) {
        if (value[0] == '\0') {
            ::unsetenv(name);
        } else {
            ::setenv(name, value, 1);
        }
    };
    const std::vector<std::string> kWithheld = {"RAWFRAME_WITHHELD"};
#endif
    kSet("RAWFRAME_WITHHELD", "held");
    kSet("RAWFRAME_GIVEN", "given");
    const auto kRead = [&kWithheld](const char* name, const char* file) {
        const std::filesystem::path kOutput = scratch(file);
        auto read = Child::start({.program = RAWFRAME_PROCESS_CHILD,
                                  .arguments = {"variable", name},
                                  .output = kOutput,
                                  .withheld = kWithheld});
        RAWFRAME_EXPECT(startedAll(read));
        if (read.has_value()) {
            RAWFRAME_EXPECT(waitFor(*read) == 0);
        }
        return test::readFile(kOutput.string());
    };
    RAWFRAME_EXPECT(kRead("RAWFRAME_WITHHELD", "withheld.txt") == "none");
    RAWFRAME_EXPECT(kRead("RAWFRAME_GIVEN", "given.txt") == "given");
    // What is given it stands in place of this process's own.
    auto other = Child::start({.program = RAWFRAME_PROCESS_CHILD,
                               .arguments = {"variable", "RAWFRAME_GIVEN"},
                               .output = scratch("other.txt"),
                               .given = {{"RAWFRAME_GIVEN", "another"}}});
    RAWFRAME_EXPECT(startedAll(other) && waitFor(*other) == 0 &&
                    test::readFile(scratch("other.txt").string()) == "another");
    kSet("RAWFRAME_WITHHELD", "");
    kSet("RAWFRAME_GIVEN", "");
}

RAWFRAME_TEST(AChildStopsWhenAskedAndIsKilledOtherwise) {
    const std::filesystem::path kHeard = scratch("heard.txt");
    auto waiting = Child::start({.program = RAWFRAME_PROCESS_CHILD, .arguments = {"wait"}, .output = kHeard});
    RAWFRAME_EXPECT(startedAll(waiting));
    if (waiting.has_value()) {
        // Asked once it listens, it stops as a Host stops; asked again, it
        // has ended.
        RAWFRAME_EXPECT(waitForText(kHeard, "waiting\n"));
        RAWFRAME_EXPECT(!waiting->exited().has_value());
        RAWFRAME_EXPECT(waiting->requestStop().has_value());
        RAWFRAME_EXPECT(waitFor(*waiting) == 3);
        const auto kAgain = waiting->requestStop();
        RAWFRAME_EXPECT(!kAgain.has_value() &&
                        kAgain.error().code() == process::code(process::ProcessError::StopFailed));
    }
    // A kill ends it at once, without its own say.
    auto killed = Child::start({.program = RAWFRAME_PROCESS_CHILD, .arguments = {"wait"}});
    RAWFRAME_EXPECT(killed.has_value());
    if (killed.has_value()) {
        killed->kill();
        RAWFRAME_EXPECT(killed->exited().has_value() && killed->exited() != 3 && killed->exited() != 4);
    }
    // One still running when its owner goes is killed with it: the owner
    // does not wait out its ten seconds.
    const auto kBefore = std::chrono::steady_clock::now();
    {
        auto left = Child::start({.program = RAWFRAME_PROCESS_CHILD, .arguments = {"wait"}});
        RAWFRAME_EXPECT(left.has_value());
        // Moved, it is still the one child.
        std::optional<Child> moved;
        if (left.has_value()) {
            moved.emplace(std::move(*left));
        }
    }
    RAWFRAME_EXPECT(std::chrono::steady_clock::now() - kBefore < std::chrono::seconds{5});
}

RAWFRAME_TEST(AProgramThatCannotRunIsRefusedOrEndsAsAShellWouldSay) {
    auto missing = Child::start({.program = scratch("no-such-program"), .arguments = {}});
    if (missing.has_value()) {
        RAWFRAME_EXPECT(waitFor(*missing) == 127);
    } else {
        RAWFRAME_EXPECT(missing.error().code() == process::code(process::ProcessError::StartFailed));
    }
}

// A handle the child holds, taken: a file it opened read from here through
// the handle taken, as Studio takes a played game's shared picture; one it
// does not hold, and any once it has ended, refused.
RAWFRAME_TEST(AHandleTheChildHoldsIsTakenAsOneOfThisProcesss) {
    const std::filesystem::path kFile = scratch("held.txt");
    std::ofstream{kFile, std::ios::binary} << "kept";
    const std::filesystem::path kHeard = scratch("held-heard.txt");
    auto holding =
        Child::start({.program = RAWFRAME_PROCESS_CHILD, .arguments = {"hold", kFile.string()}, .output = kHeard});
    RAWFRAME_EXPECT(startedAll(holding));
    if (!holding.has_value()) {
        return;
    }
    std::string said;
    for (int tick = 0; tick < 500 && !said.ends_with("waiting\n"); ++tick) {
        said = std::filesystem::exists(kHeard) ? test::readFile(kHeard.string()) : "";
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    RAWFRAME_EXPECT(said.starts_with("held ") && said.ends_with("waiting\n"));
    const std::uint64_t kTheirs = std::strtoull(said.c_str() + 5, nullptr, 10);
    const auto kMine = holding->takeHandle(kTheirs);
#if defined(__APPLE__)
    // This system moves a handle by message alone, so none is taken.
    RAWFRAME_EXPECT(!kMine.has_value() && kMine.error().code() == process::code(process::ProcessError::TakeFailed));
#else
    RAWFRAME_EXPECT(kMine.has_value());
#endif
    if (kMine.has_value()) {
        char read[8] = {};
#if defined(_WIN32)
        HANDLE mine = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(*kMine));
        DWORD count = 0;
        RAWFRAME_EXPECT(::ReadFile(mine, read, sizeof read, &count, nullptr) != FALSE && count == 4);
        ::CloseHandle(mine);
#else
        const int kFd = static_cast<int>(*kMine);
        RAWFRAME_EXPECT(::pread(kFd, read, sizeof read, 0) == 4);
        ::close(kFd);
#endif
        RAWFRAME_EXPECT(std::string_view{read} == "kept");
    }
    const auto kNone = holding->takeHandle(kTheirs + 4096);
    RAWFRAME_EXPECT(!kNone.has_value() && kNone.error().code() == process::code(process::ProcessError::TakeFailed));
    RAWFRAME_EXPECT(holding->requestStop().has_value() && waitFor(*holding) == 3);
    RAWFRAME_EXPECT(!holding->takeHandle(kTheirs).has_value());
}
