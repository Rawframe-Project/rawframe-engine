#pragma once

// Field readers the audio documents share.

#include "rawframe/audio/layout.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/record.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace rawframe::audio {

/// The highest fader or level, in decibels; there is no lowest but silence.
inline constexpr double kMaximumDecibels = 24.0;

/// The value of a closed word, where its default (the first) is omitted.
template <typename Enum, std::size_t Count>
inline result::Result<Enum> closedWord(const document::Record& record,
                                       std::string_view field,
                                       const std::array<std::pair<std::string_view, Enum>, Count>& words) {
    RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kWord, record.optionalText(field));
    if (!kWord) {
        return words[0].second;
    }
    if (*kWord == words[0].first) {
        return document::notCanonical(record.pathOf(field), "a field at its default is omitted");
    }
    for (const auto& [kName, kValue] : words) {
        if (kName == *kWord) {
            return kValue;
        }
    }
    return document::invalid(record.pathOf(field), "not one of the field's words");
}

inline bool machineName(std::string_view name, std::size_t limit) noexcept {
    if (name.empty() || name.size() > limit || name.front() < 'a' || name.front() > 'z') {
        return false;
    }
    return std::ranges::all_of(name, [](char each) {
        return (each >= 'a' && each <= 'z') || (each >= '0' && each <= '9') || each == '_';
    });
}

/// A level in decibels, at most kMaximumDecibels.
inline result::Result<float> decibels(const document::Record& record, std::string_view field) {
    RAWFRAME_TRY_ASSIGN(const double kLevel, record.real(field, 0.0));
    if (!(kLevel <= kMaximumDecibels) || !std::isfinite(kLevel)) {
        return document::invalid(record.pathOf(field), "a level in decibels is finite and at most 24");
    }
    return static_cast<float>(kLevel);
}

/// Whether `number` is in `parameter`'s range on an effect of `type`.
inline bool inRange(EffectType type, EffectParameter parameter, double number) noexcept {
    const ParameterRange kRange = *rangeOf(type, parameter);
    const auto kNumber = static_cast<float>(number);
    return std::isfinite(number) && kNumber >= kRange.lowest && kNumber <= kRange.highest;
}

/// A number within bounds, for what is fixed when a mixer is made; with no
/// fallback, a required one.
inline result::Result<float> fixed(const document::Record& record,
                                   std::string_view field,
                                   double fallback,
                                   double lowest,
                                   double highest,
                                   std::string_view why) {
    RAWFRAME_TRY_ASSIGN(const double kNumber, record.real(field, fallback));
    if (!(kNumber >= lowest && kNumber <= highest)) {
        return document::invalid(record.pathOf(field), why);
    }
    return static_cast<float>(kNumber);
}

/// A number within a parameter's range; with no fallback, a required one.
inline result::Result<float> within(const document::Record& record,
                                    std::string_view field,
                                    std::optional<double> fallback,
                                    EffectType type,
                                    EffectParameter parameter,
                                    std::string_view why) {
    double number = 0;
    if (fallback.has_value()) {
        RAWFRAME_TRY_ASSIGN(number, record.real(field, *fallback));
    } else {
        RAWFRAME_TRY_ASSIGN(const document::Value* value, record.required(field, document::Value::Kind::Number));
        number = *value->real();
    }
    if (!inRange(type, parameter, number)) {
        return document::invalid(record.pathOf(field), why);
    }
    const auto kNumber = static_cast<float>(number);
    return kNumber;
}

/// The result at `at` of a curve that runs straight from point to point,
/// holding its first and last results beyond them.
template <typename Point>
float along(const std::vector<Point>& curve, float Point::* place, float Point::* result, float at) noexcept {
    if (at <= curve.front().*place) {
        return curve.front().*result;
    }
    for (std::size_t next = 1; next < curve.size(); ++next) {
        const Point& kHigh = curve[next];
        if (at <= kHigh.*place) {
            const Point& kLow = curve[next - 1];
            // In doubles: two places may lie farther apart than a float holds.
            const double kFrom = kLow.*place;
            return static_cast<float>(
                std::lerp(double{kLow.*result}, double{kHigh.*result}, (at - kFrom) / (kHigh.*place - kFrom)));
        }
    }
    return curve.back().*result;
}

} // namespace rawframe::audio
