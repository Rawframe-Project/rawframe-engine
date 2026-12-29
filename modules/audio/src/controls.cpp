#include "rawframe/audio/controls.h"

#include "fields.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace rawframe::audio {

namespace {

float along(const ControlDrive& drive, float at) noexcept {
    return along(drive.curve, &DrivePoint::value, &DrivePoint::result, at);
}

} // namespace

Controls::Controls(const Layout& layout) {
    for (const Control& kControl : layout.controls) {
        const std::size_t kIndex = held_.size();
        held_.push_back(Held{.control = kControl, .now = kControl.value, .target = kControl.value});
        for (std::size_t drive = 0; drive < kControl.drives.size(); ++drive) {
            const ControlDrive& kDrive = kControl.drives[drive];
            if (kDrive.target == DriveTarget::Effect) {
                effects_.push_back(EffectDrive{.control = kIndex, .drive = drive});
            } else if (!std::ranges::contains(buses_, kDrive.place.bus, &BusDrive::bus)) {
                buses_.push_back(BusDrive{.bus = kDrive.place.bus});
            }
        }
    }
}

void Controls::send(Held& held, float value) noexcept {
    // The same again leaves a glide under way as it is.
    if (value != held.target) {
        held.target = value;
        held.rate = held.control.glide > 0 ? std::abs(value - held.now) / held.control.glide : 0.0F;
    }
    if (!(held.rate > 0) || !std::isfinite(held.rate)) {
        held.now = held.target;
    }
}

bool Controls::set(std::string_view name, float value) {
    const auto kFound = std::ranges::find_if(held_, [name](const Held& held) {
        return held.control.name == name && !held.control.source.has_value();
    });
    if (kFound == held_.end() || !std::isfinite(value)) {
        return false;
    }
    send(*kFound, value);
    return true;
}

void Controls::follow(std::size_t index, std::optional<float> value) {
    if (index < held_.size()) {
        Held& held = held_[index];
        send(held, value.has_value() && std::isfinite(*value) ? *value : held.control.value);
    }
}

void Controls::update(float seconds, Mixer& mixer) {
    const float kStep = std::isfinite(seconds) && seconds > 0 ? seconds : 0.0F;
    for (Held& held : held_) {
        held.now = held.now < held.target ? std::min(held.target, held.now + (held.rate * kStep))
                                          : std::max(held.target, held.now - (held.rate * kStep));
    }
    for (BusDrive& bus : buses_) {
        bus.decibels = 0;
        bus.pitch = 1;
        for (const Held& kHeld : held_) {
            for (const ControlDrive& kDrive : kHeld.control.drives) {
                if (kDrive.target == DriveTarget::Effect || kDrive.place.bus != bus.bus) {
                    continue;
                }
                const float kValue = along(kDrive, kHeld.now);
                bus.decibels += kDrive.target == DriveTarget::Volume ? kValue : 0;
                bus.pitch *= kDrive.target == DriveTarget::Pitch ? kValue : 1;
            }
        }
        // All of them together are held to what one is.
        bus.decibels = std::min(bus.decibels, static_cast<float>(kMaximumDecibels));
        bus.pitch = std::clamp(bus.pitch, kLowestDrivenPitch, kHighestDrivenPitch);
        const std::pair kNow{bus.decibels, bus.pitch};
        if (bus.written != kNow && mixer.setBusDrive(bus.bus, bus.decibels, bus.pitch)) {
            bus.written = kNow;
        }
    }
    for (EffectDrive& effect : effects_) {
        const Held& kHeld = held_[effect.control];
        const ControlDrive& kDrive = kHeld.control.drives[effect.drive];
        const SnapshotEffect& kPlace = kDrive.place;
        const float kNow = along(kDrive, kHeld.now);
        if (effect.written != kNow &&
            mixer.setEffectParameter(kPlace.bus, kPlace.effect, kPlace.parameter, kNow, kPlace.band).has_value()) {
            effect.written = kNow;
        }
    }
}

std::optional<float> Controls::value(std::string_view name) const {
    const auto kFound = std::ranges::find_if(held_, [name](const Held& held) {
        return held.control.name == name;
    });
    return kFound != held_.end() ? std::optional{kFound->now} : std::nullopt;
}

} // namespace rawframe::audio
