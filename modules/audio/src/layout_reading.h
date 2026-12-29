#pragma once

// What the mixer document's snapshots and controls name: buses by their
// identity and effects' values by their place, and the controls, read
// after every bus and snapshot.

#include "rawframe/audio/layout.h"
#include "rawframe/document/record.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::audio {

/// The parameters a snapshot moves and a control drives, by the name a
/// document gives them: every one that may change while it plays but the
/// bypass.
inline constexpr std::array<std::pair<std::string_view, EffectParameter>, 25> kParameterNames = {{
    {"level", EffectParameter::Level},
    {"cutoff", EffectParameter::Cutoff},
    {"resonance", EffectParameter::Resonance},
    {"feedback", EffectParameter::Feedback},
    {"mix", EffectParameter::Mix},
    {"frequency", EffectParameter::BandFrequency},
    {"gain", EffectParameter::BandGain},
    {"q", EffectParameter::BandQ},
    {"threshold", EffectParameter::Threshold},
    {"ratio", EffectParameter::Ratio},
    {"attack", EffectParameter::Attack},
    {"release", EffectParameter::Release},
    {"makeup", EffectParameter::Makeup},
    {"knee", EffectParameter::Knee},
    {"decay", EffectParameter::Decay},
    {"early", EffectParameter::Early},
    {"late", EffectParameter::Late},
    {"damping", EffectParameter::Damping},
    {"rate", EffectParameter::Rate},
    {"depth", EffectParameter::Depth},
    {"center", EffectParameter::Center},
    {"drive", EffectParameter::Drive},
    {"bits", EffectParameter::Bits},
    {"sampleRate", EffectParameter::SampleRate},
    {"semitones", EffectParameter::Semitones},
}};

/// The bus `record`'s "bus" names by its identity.
[[nodiscard]] result::Result<std::size_t> busNamed(const document::Record& record, const Layout& layout);

/// The effect value `record` names: an effect the bus has (its "effect"),
/// a parameter it may change while it plays, and for an equalizer's band
/// parameter its "band"; the value is left nought.
[[nodiscard]] result::Result<SnapshotEffect> effectPlace(const document::Record& record, const Layout& layout);

/// `record`'s "curve": two points or more, at most `most`, their values rising and
/// each result one `taken` holds for, or refused with `why`.
[[nodiscard]] result::Result<std::vector<DrivePoint>> readDriveCurve(const document::Record& record,
                                                                     std::size_t most,
                                                                     const std::function<bool(double)>& taken,
                                                                     std::string_view why);

/// The document's "controls" into `layout`, whose buses and snapshots are
/// read.
[[nodiscard]] result::Status readControls(const document::Record& root, Layout& layout, const LayoutLimits& limits);

} // namespace rawframe::audio
