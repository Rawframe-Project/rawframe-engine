#include "rawframe/audio/snapshots.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rawframe::audio {

namespace {

/// What the document gives `parameter` of `effect` (of its band `band`).
float documentValue(const Effect& effect, EffectParameter parameter, std::size_t band) noexcept {
    using enum EffectParameter;
    switch (parameter) {
    case Bypass:
        return effect.bypass ? 1.0F : 0.0F;
    case Level:
        return effect.level;
    case Cutoff:
        return effect.cutoff;
    case Resonance:
        return effect.resonance;
    case Feedback:
        return effect.feedback;
    case Mix:
        return effect.type == EffectType::Reverb ? effect.reverb.mix : effect.mix;
    case BandFrequency:
        return band < effect.bands.size() ? effect.bands[band].frequency : 0.0F;
    case BandGain:
        return band < effect.bands.size() ? effect.bands[band].gain : 0.0F;
    case BandQ:
        return band < effect.bands.size() ? effect.bands[band].q : 0.0F;
    case Threshold:
        return effect.dynamics.threshold;
    case Ratio:
        return effect.dynamics.ratio;
    case Attack:
        return effect.dynamics.attack;
    case Release:
        return effect.dynamics.release;
    case Makeup:
        return effect.dynamics.makeup;
    case Knee:
        return effect.dynamics.knee;
    case Decay:
        return effect.reverb.decay;
    case Early:
        return effect.reverb.early;
    case Late:
        return effect.reverb.late;
    case Damping:
        return effect.reverb.damping;
    case Diffusion:
        return effect.reverb.diffusion;
    }
    return 0;
}

} // namespace

Snapshots::Snapshots(const Layout& layout) {
    for (const Bus& kBus : layout.buses) {
        faders_.push_back(kBus.volume);
    }
    const auto kSlotOf = [this](bool fader, const SnapshotEffect& place, float document) {
        const auto kFound = std::ranges::find_if(slots_, [fader, &place](const Slot& slot) {
            return slot.fader == fader && slot.place.bus == place.bus &&
                   (fader || (slot.place.effect == place.effect && slot.place.band == place.band &&
                              slot.place.parameter == place.parameter));
        });
        if (kFound != slots_.end()) {
            return static_cast<std::size_t>(kFound - slots_.begin());
        }
        slots_.push_back(Slot{.fader = fader, .place = place, .document = document, .now = document});
        return slots_.size() - 1;
    };
    for (const Snapshot& kSnapshot : layout.snapshots) {
        Held held{.name = kSnapshot.name};
        for (const SnapshotBus& kBus : kSnapshot.buses) {
            held.values.emplace_back(kSlotOf(true, SnapshotEffect{.bus = kBus.bus}, layout.buses[kBus.bus].volume),
                                     kBus.volume);
        }
        for (const SnapshotEffect& kEffect : kSnapshot.effects) {
            const Effect& kWritten = layout.buses[kEffect.bus].effects[kEffect.effect];
            held.values.emplace_back(kSlotOf(false, kEffect, documentValue(kWritten, kEffect.parameter, kEffect.band)),
                                     kEffect.value);
        }
        held_.push_back(std::move(held));
    }
}

Snapshots::Held* Snapshots::find(std::string_view name) {
    const auto kFound = std::ranges::find(held_, name, &Held::name);
    return kFound != held_.end() ? &*kFound : nullptr;
}

const Snapshots::Held* Snapshots::find(std::string_view name) const {
    const auto kFound = std::ranges::find(held_, name, &Held::name);
    return kFound != held_.end() ? &*kFound : nullptr;
}

void Snapshots::send(Held& held, float target, float seconds) {
    held.target = target;
    held.rate = seconds > 0 ? 1.0F / seconds : 0.0F;
    if (held.rate == 0 || !std::isfinite(held.rate)) {
        held.rate = 0;
        held.weight = target;
    }
}

bool Snapshots::activate(std::string_view name, float seconds) {
    Held* const held = find(name);
    if (held == nullptr || !(seconds >= 0) || !std::isfinite(seconds)) {
        return false;
    }
    held->order = ++activations_;
    send(*held, 1, seconds);
    return true;
}

bool Snapshots::release(std::string_view name, float seconds) {
    Held* const held = find(name);
    if (held == nullptr || !(seconds >= 0) || !std::isfinite(seconds)) {
        return false;
    }
    send(*held, 0, seconds);
    return true;
}

void Snapshots::blend() {
    for (Slot& slot : slots_) {
        slot.now = slot.document;
    }
    // Earliest activated first, so the latest is laid over the rest.
    std::vector<const Held*> layered;
    for (const Held& kHeld : held_) {
        if (kHeld.weight > 0) {
            layered.push_back(&kHeld);
        }
    }
    std::ranges::sort(layered, {}, &Held::order);
    for (const Held* kHeld : layered) {
        for (const auto& [kSlot, kValue] : kHeld->values) {
            Slot& slot = slots_[kSlot];
            // Held between the two, so rounding never takes a value past
            // either, nor out of its parameter's range.
            const float kBlended = slot.now + (kHeld->weight * (kValue - slot.now));
            slot.now = std::clamp(kBlended, std::min(slot.now, kValue), std::max(slot.now, kValue));
        }
    }
}

void Snapshots::update(float seconds, Mixer& mixer) {
    const float kStep = std::isfinite(seconds) && seconds > 0 ? seconds : 0.0F;
    for (Held& held : held_) {
        if (held.rate == 0) {
            held.weight = held.target;
        } else if (held.weight < held.target) {
            held.weight = std::min(held.target, held.weight + (held.rate * kStep));
        } else {
            held.weight = std::max(held.target, held.weight - (held.rate * kStep));
        }
    }
    blend();
    for (Slot& slot : slots_) {
        // Untouched while no snapshot has ever moved it: the mixer holds
        // the document's.
        if (slot.written == slot.now || (!slot.written.has_value() && slot.now == slot.document)) {
            continue;
        }
        if (slot.fader) {
            // A full queue drops a fader write and counts it: held as not
            // written, it goes again at the next update.
            const std::uint64_t kDropped = mixer.statistics().queueFull;
            mixer.setBusVolume(slot.place.bus, slot.now);
            if (mixer.statistics().queueFull == kDropped) {
                slot.written = slot.now;
            }
        } else if (mixer
                       .setEffectParameter(
                           slot.place.bus, slot.place.effect, slot.place.parameter, slot.now, slot.place.band)
                       .has_value()) {
            slot.written = slot.now;
        }
    }
}

std::optional<float> Snapshots::weight(std::string_view name) const {
    const Held* const kHeld = find(name);
    return kHeld != nullptr ? std::optional{kHeld->weight} : std::nullopt;
}

float Snapshots::busVolume(std::size_t bus) const {
    const auto kFound = std::ranges::find_if(slots_, [bus](const Slot& slot) {
        return slot.fader && slot.place.bus == bus;
    });
    if (kFound != slots_.end()) {
        return kFound->now;
    }
    return bus < faders_.size() ? faders_[bus] : 0.0F;
}

std::optional<float>
Snapshots::effectValue(std::size_t bus, std::size_t effect, EffectParameter parameter, std::size_t band) const {
    const auto kFound = std::ranges::find_if(slots_, [&](const Slot& slot) {
        return !slot.fader && slot.place.bus == bus && slot.place.effect == effect &&
               slot.place.parameter == parameter && slot.place.band == band;
    });
    return kFound != slots_.end() ? std::optional{kFound->now} : std::nullopt;
}

} // namespace rawframe::audio
