#pragma once

// MEASURING, never merged: what the thread that draws does in a picture, as a tree
// of named laps, with what each hands to the device. RF_LAPS names the file;
// RF_LAPS_FINE=1 also times each call of a draw.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#if defined(_M_X64) || defined(__x86_64__)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#endif

namespace rawframe::base {

enum class RfCount : std::uint8_t {
    Draws,
    Instances,
    Triangles,
    Pipelines,
    Tables,
    Buffers,
    End
};

struct RfNode {
    const char* name = "";
    std::vector<std::unique_ptr<RfNode>> below;
    double now = 0;
    std::uint32_t entered = 0;
    std::array<std::uint64_t, static_cast<std::size_t>(RfCount::End)> counts{};
    std::array<std::uint64_t, static_cast<std::size_t>(RfCount::End)> ticks{};
    std::vector<float> kept;
    std::array<double, static_cast<std::size_t>(RfCount::End)> countsKept{};
    std::array<double, static_cast<std::size_t>(RfCount::End)> ticksKept{};
    double enteredKept = 0;
};

struct RfLaps {
    RfNode root;
    RfNode* at = &root;
    int pictures = 0;
    bool handed = false;
    bool on = std::getenv("RF_LAPS") != nullptr;
    bool fine = std::getenv("RF_LAPS_FINE") != nullptr;
    std::uint64_t firstTick = 0;
    std::chrono::steady_clock::time_point firstTime;
};

inline RfLaps& rfLaps() {
    static thread_local RfLaps laps;
    return laps;
}

inline std::uint64_t rfTick() noexcept {
#if defined(_M_X64) || defined(__x86_64__)
    return __rdtsc();
#else
    return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

class RfLap {
public:
    explicit RfLap(const char* name) {
        RfLaps& laps = rfLaps();
        if (!laps.on) {
            return;
        }
        above_ = laps.at;
        for (const auto& each : above_->below) {
            if (each->name == name || std::strcmp(each->name, name) == 0) {
                node_ = each.get();
                break;
            }
        }
        if (node_ == nullptr) {
            node_ = above_->below.emplace_back(std::make_unique<RfNode>()).get();
            node_->name = name;
        }
        laps.at = node_;
        began_ = std::chrono::steady_clock::now();
    }
    ~RfLap() {
        if (node_ == nullptr) {
            return;
        }
        node_->now += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began_).count();
        ++node_->entered;
        rfLaps().at = above_;
    }
    RfLap(const RfLap&) = delete;
    RfLap& operator=(const RfLap&) = delete;

private:
    RfNode* above_ = nullptr;
    RfNode* node_ = nullptr;
    std::chrono::steady_clock::time_point began_;
};

/// One lap after another in one function, the last until its end.
class RfPart {
public:
    explicit RfPart(const char* name) {
        lap_.emplace(name);
    }
    void next(const char* name) {
        lap_.emplace(name);
    }

private:
    std::optional<RfLap> lap_;
};

/// A lap measured elsewhere, `ticks` long, under the open one.
inline void rfGive(const char* name, std::uint64_t ticks, std::uint32_t entered) {
    RfLaps& laps = rfLaps();
    if (!laps.on || laps.firstTick == 0) {
        return;
    }
    RfNode* node = nullptr;
    for (const auto& each : laps.at->below) {
        if (std::strcmp(each->name, name) == 0) {
            node = each.get();
        }
    }
    if (node == nullptr) {
        node = laps.at->below.emplace_back(std::make_unique<RfNode>()).get();
        node->name = name;
    }
    const double kMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - laps.firstTime).count();
    node->now +=
        static_cast<double>(ticks) * kMs / static_cast<double>(std::max<std::uint64_t>(1, rfTick() - laps.firstTick));
    node->entered += entered;
}

/// The same in milliseconds.
inline void rfGiveMs(const char* name, double ms) {
    RfLaps& laps = rfLaps();
    if (!laps.on || laps.firstTick == 0) {
        return;
    }
    const double kPerMs =
        static_cast<double>(rfTick() - laps.firstTick) /
        std::max(1e-9,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - laps.firstTime).count());
    rfGive(name, static_cast<std::uint64_t>(ms * kPerMs), 1);
}
inline std::atomic<double> rfSubmitted{0};
inline std::atomic<double> rfExtracting{0};
inline std::atomic<double> rfInputSubmitted{0};
inline std::atomic<double> rfInputDone{0};
inline std::atomic<double> rfInterval{0};
inline std::atomic<double> rfMeeting{0};
class RfOther {
public:
    explicit RfOther(std::atomic<double>& into) : into_(into) {
    }
    ~RfOther() {
        into_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began_).count();
    }

private:
    std::atomic<double>& into_;
    std::chrono::steady_clock::time_point began_ = std::chrono::steady_clock::now();
};

inline void rfCount(RfCount what, std::uint64_t many = 1) {
    RfLaps& laps = rfLaps();
    if (laps.on) {
        laps.at->counts[static_cast<std::size_t>(what)] += many;
    }
}

/// `call` timed as one of `what`, where the fine times are asked for, and counted.
template <typename Call> auto rfCall(RfCount what, Call call) {
    RfLaps& laps = rfLaps();
    if (!laps.on) {
        return call();
    }
    ++laps.at->counts[static_cast<std::size_t>(what)];
    if (!laps.fine) {
        return call();
    }
    const std::uint64_t kFrom = rfTick();
    auto outcome = call();
    laps.at->ticks[static_cast<std::size_t>(what)] += rfTick() - kFrom;
    return outcome;
}

inline void rfPrint(std::FILE* into, const RfNode& node, int depth, int pictures, double ticksToMs) {
    std::vector<float> sorted(node.kept.end() - std::min<std::ptrdiff_t>(600, std::ssize(node.kept)), node.kept.end());
    std::ranges::sort(sorted);
    double mean = 0;
    for (const float kEach : sorted) {
        mean += kEach;
    }
    if (depth >= 0 && !sorted.empty()) {
        std::fprintf(into,
                     "%*s%s\t%.3f\t%.3f\t%.1f",
                     depth * 2,
                     "",
                     node.name,
                     static_cast<double>(sorted[sorted.size() / 2]),
                     mean / static_cast<double>(sorted.size()),
                     node.enteredKept / pictures);
        for (std::size_t each = 0; each < node.counts.size(); ++each) {
            std::fprintf(into, "\t%.0f", node.countsKept[each] / pictures);
        }
        for (std::size_t each = 0; each < node.counts.size(); ++each) {
            std::fprintf(into, "\t%.3f", node.ticksKept[each] / pictures * ticksToMs);
        }
        std::fprintf(into, "\n");
    }
    for (const auto& each : node.below) {
        rfPrint(into, *each, depth + 1, pictures, ticksToMs);
    }
}

inline void rfKeep(RfNode& node) {
    node.kept.push_back(static_cast<float>(node.now));
    node.now = 0;
    node.enteredKept += node.entered;
    node.entered = 0;
    for (std::size_t each = 0; each < node.counts.size(); ++each) {
        node.countsKept[each] += static_cast<double>(node.counts[each]);
        node.ticksKept[each] += static_cast<double>(node.ticks[each]);
        node.counts[each] = 0;
        node.ticks[each] = 0;
    }
    for (const auto& each : node.below) {
        rfKeep(*each);
    }
}

/// A picture handed over: the laps since the last one are kept. The first 300 after
/// the start are thrown away, since the game still loads in them.
inline void rfPicture() {
    RfLaps& laps = rfLaps();
    if (!laps.on || laps.at != &laps.root || !laps.handed) {
        return;
    }
    laps.handed = false;
    constexpr int kLoading = 300;
    if (++laps.pictures == kLoading) {
        laps.root.below.clear();
        laps.firstTick = rfTick();
        laps.firstTime = std::chrono::steady_clock::now();
        return;
    }
    if (laps.pictures < kLoading) {
        laps.root.below.clear();
        return;
    }
    rfKeep(laps.root);
    if ((laps.pictures - kLoading) % 200 == 0) {
        const double kMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - laps.firstTime).count();
        if (std::FILE* into = std::fopen(std::getenv("RF_LAPS"), "w"); into != nullptr) {
            std::fprintf(
                into, "# %d pictures, %.3f ms each\n", laps.pictures - kLoading, kMs / (laps.pictures - kLoading));
            rfPrint(into,
                    laps.root,
                    -1,
                    laps.pictures - kLoading,
                    kMs / static_cast<double>(std::max<std::uint64_t>(1, rfTick() - laps.firstTick)));
            std::fclose(into);
        }
    }
}

} // namespace rawframe::base

#define RF_LAP_TRY(name, ...)                                                                                          \
    do {                                                                                                               \
        const base::RfLap kLap{name};                                                                                  \
        RAWFRAME_TRY(__VA_ARGS__);                                                                                     \
    } while (false)
