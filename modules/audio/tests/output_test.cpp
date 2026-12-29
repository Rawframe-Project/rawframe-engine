// Output: a device opens at its own rate or the one asked
// for, renders only a mixer made at that rate, from its own thread while the
// owner plays (ThreadSanitizer runs this in the full check), and stops for
// good when told; a machine without a device gets a typed refusal. The null
// backend stands in for a device, on a timer.

#include "rawframe/audio/errors.h"
#include "rawframe/audio/output.h"
#include "rawframe/test/test.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

Layout layout() {
    Layout made;
    made.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
    return made;
}

std::shared_ptr<const Clip> constant(float value, std::size_t frames, std::uint32_t rate) {
    auto clip = std::make_shared<Clip>();
    clip->channels = 1;
    clip->rate = rate;
    clip->samples.assign(frames, value);
    return clip;
}

/// Waits, within ten seconds however loaded the machine, until `ready`.
template <typename Ready> bool await(Ready ready) {
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= kDeadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

} // namespace

RAWFRAME_TEST(AnOutputOpensAtTheRateAskedOrItsOwn) {
    auto own = Output::open({.backend = OutputBackend::Null});
    RAWFRAME_EXPECT(own.has_value() && (*own)->rate() >= 8'000 && (*own)->state() == OutputState::Stopped);
    RAWFRAME_EXPECT(own.has_value() && (*own)->backendName() == "Null");
    auto asked = Output::open({.backend = OutputBackend::Null, .rate = 44'100});
    RAWFRAME_EXPECT(asked.has_value() && (*asked)->rate() == 44'100);

    auto noPeriod = Output::open({.backend = OutputBackend::Null, .periodFrames = 0});
    RAWFRAME_EXPECT(!noPeriod.has_value() && noPeriod.error().code() == code(AudioError::BadSettings));
    auto tooFast = Output::open({.backend = OutputBackend::Null, .rate = 400'000});
    RAWFRAME_EXPECT(!tooFast.has_value() && tooFast.error().code() == code(AudioError::BadSettings));
}

RAWFRAME_TEST(OnlyAMixerAtTheDevicesRateIsRendered) {
    auto output = *Output::open({.backend = OutputBackend::Null, .rate = 44'100});
    auto mixer = *Mixer::create(layout(), {.rate = 48'000});
    const result::Status kStarted = output->start(*mixer);
    RAWFRAME_EXPECT(!kStarted.has_value() && kStarted.error().code() == code(AudioError::BadSettings));
    RAWFRAME_EXPECT(output->state() == OutputState::Stopped);
}

RAWFRAME_TEST(TheDevicesThreadRendersTheMixerUntilStopped) {
    auto output = *Output::open({.backend = OutputBackend::Null, .periodFrames = 128});
    auto mixer = *Mixer::create(layout(), {.rate = output->rate()});
    RAWFRAME_EXPECT(output->start(*mixer).has_value());
    RAWFRAME_EXPECT(output->state() == OutputState::Rendering);
    const result::Status kAgain = output->start(*mixer);
    RAWFRAME_EXPECT(!kAgain.has_value());

    // A long quiet-ish tone; the master's meter shows the device rendering it.
    const auto kPlayback = mixer->play(constant(0.25F, output->rate() * 30, output->rate()), {.bus = 0});
    RAWFRAME_EXPECT(kPlayback.has_value());
    RAWFRAME_EXPECT(await([&] {
        return mixer->meter(0).peakLeft > 0.1F;
    }));
    RAWFRAME_EXPECT(await([&] {
        return output->statistics().callbacks >= 4;
    }));
    const OutputStatistics kRunning = output->statistics();
    RAWFRAME_EXPECT(kRunning.frames >= kRunning.callbacks && kRunning.largestCallbackFrames > 0 &&
                    kRunning.longestCallbackNanoseconds > 0);

    // The owner goes on playing while the device renders.
    for (int round = 0; round < 50; ++round) {
        mixer->collect();
        if (auto playback = mixer->play(constant(0.01F, 64, output->rate()), {.bus = 0}); playback.has_value()) {
            mixer->stop(*playback, 0.001F);
        }
        std::this_thread::yield();
    }

    output->stop();
    RAWFRAME_EXPECT(output->state() == OutputState::Stopped);
    const std::uint64_t kStopped = output->statistics().callbacks;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    RAWFRAME_EXPECT(output->statistics().callbacks == kStopped);

    // It starts again, as a client coming back to the foreground would.
    RAWFRAME_EXPECT(output->start(*mixer).has_value());
    RAWFRAME_EXPECT(await([&] {
        return output->statistics().callbacks > kStopped;
    }));
    output->stop();
}

RAWFRAME_TEST(AMachineWithoutADeviceIsRefusedByType) {
    // Whatever this machine has: a device, or a refusal that says there is
    // none, never a silent null device standing in for one.
    auto output = Output::open({});
    if (output.has_value()) {
        RAWFRAME_EXPECT((*output)->backendName() != "Null");
    } else {
        RAWFRAME_EXPECT(output.error().errorClass() == result::ErrorClass::Unavailable &&
                        output.error().code() == code(AudioError::NoDevice));
    }
}

RAWFRAME_TEST(AnOutputFollowsTheDefaultDeviceAtItsOwnRate) {
    auto output = *Output::open({.backend = OutputBackend::Null, .rate = 44'100, .periodFrames = 128});
    auto mixer = *Mixer::create(layout(), {.rate = output->rate()});
    RAWFRAME_EXPECT(output->start(*mixer).has_value());
    const std::string kFirst = output->device();
    RAWFRAME_EXPECT(output->chosen().empty() && !output->follow());

    // Headphones plugged in and made the default: the output moves to them
    // and its mixer goes on at the rate it was made at.
    RAWFRAME_EXPECT(output->plug("headphones", "Headphones").has_value());
    RAWFRAME_EXPECT(!output->follow() && output->device() == kFirst);
    RAWFRAME_EXPECT(output->makeDefault("headphones").has_value());
    RAWFRAME_EXPECT(output->follow());
    RAWFRAME_EXPECT(output->device() == "headphones" && output->rate() == 44'100);
    RAWFRAME_EXPECT(output->state() == OutputState::Rendering && output->statistics().moves >= 1);
    const std::uint64_t kMoved = output->statistics().callbacks;
    RAWFRAME_EXPECT(await([&] {
        return output->statistics().callbacks > kMoved + 2;
    }));

    // Unplugged, the default passes back, and the output with it.
    RAWFRAME_EXPECT(output->unplug("headphones").has_value());
    output->follow();
    RAWFRAME_EXPECT(output->device() == kFirst && output->state() == OutputState::Rendering);
    const std::uint64_t kBack = output->statistics().callbacks;
    RAWFRAME_EXPECT(await([&] {
        return output->statistics().callbacks > kBack + 2;
    }));
    output->stop();
}

RAWFRAME_TEST(ASoundGoesOnAndEndsWhileNoDeviceIsThere) {
    auto output = *Output::open({.backend = OutputBackend::Null, .periodFrames = 128});
    auto mixer = *Mixer::create(layout(), {.rate = output->rate()});
    RAWFRAME_EXPECT(output->start(*mixer).has_value());
    std::vector<float> unheard(512);
    RAWFRAME_EXPECT(!output->renderLost(*mixer, unheard));
    const std::uint32_t kSeconds = 3 * output->rate();
    const auto kSound = mixer->play(constant(0.5F, kSeconds, output->rate()), {});
    RAWFRAME_EXPECT(kSound.has_value());
    if (!kSound.has_value()) {
        output->stop();
        return;
    }
    const std::string kOnly = output->device();
    RAWFRAME_EXPECT(output->unplug(kOnly).has_value());
    output->follow();
    RAWFRAME_EXPECT(output->state() == OutputState::Lost);
    // Its three seconds, and what is left of a block.
    for (std::uint32_t block = 0; block < (kSeconds / 256) + 2; ++block) {
        RAWFRAME_EXPECT(output->renderLost(*mixer, unheard));
    }
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(*kSound) == PlaybackState::Finished);
    // One plugged in takes the mixer over.
    RAWFRAME_EXPECT(output->plug("headphones", "Headphones").has_value());
    output->follow();
    RAWFRAME_EXPECT(output->state() == OutputState::Rendering && !output->renderLost(*mixer, unheard));
    output->stop();
}

RAWFRAME_TEST(AnOutputNoDeviceTookAsItStartedPlaysOnTheFirstThatDoes) {
    auto output = *Output::open({.backend = OutputBackend::Null, .periodFrames = 128});
    auto mixer = *Mixer::create(layout(), {.rate = output->rate()});
    const std::string kSpeakers = output->device();
    const auto kPlaysOn = [&](std::string_view device) {
        const std::uint64_t kBefore = mixer->clock();
        return output->state() == OutputState::Rendering && output->device() == device && await([&] {
                   return mixer->clock() > kBefore + 512;
               });
    };
    // Suspended, the program's headphones are pulled out while another program
    // holds the speakers.
    const auto kSuspended = [&] {
        output->stop();
        RAWFRAME_EXPECT(output->occupy(kSpeakers, true).has_value() && output->unplug("headphones").has_value());
        output->follow();
    };
    const auto kFindsNone = [&] {
        const result::Status kStarted = output->start(*mixer);
        std::vector<float> unheard(512);
        return !kStarted.has_value() && kStarted.error().errorClass() == result::ErrorClass::Unavailable &&
               output->state() == OutputState::Lost && output->renderLost(*mixer, unheard);
    };
    RAWFRAME_EXPECT(output->plug("headphones", "Headphones").has_value());
    RAWFRAME_EXPECT(output->choose("headphones").has_value() && output->start(*mixer).has_value());
    RAWFRAME_EXPECT(kPlaysOn("headphones"));

    // The headphones are plugged in again.
    kSuspended();
    RAWFRAME_EXPECT(kFindsNone());
    RAWFRAME_EXPECT(output->plug("headphones", "Headphones").has_value());
    output->follow();
    RAWFRAME_EXPECT(kPlaysOn("headphones"));

    // Or the other program lets the speakers go before this one is resumed.
    kSuspended();
    RAWFRAME_EXPECT(output->occupy(kSpeakers, false).has_value() && output->start(*mixer).has_value());
    RAWFRAME_EXPECT(kPlaysOn(kSpeakers));
    output->stop();
    RAWFRAME_EXPECT(output->state() == OutputState::Stopped);
}

RAWFRAME_TEST(AChosenDeviceIsPlayedOnWhileItIsThereAndReturnedTo) {
    // Chosen before it is plugged in: the default plays meanwhile.
    auto output = *Output::open({.backend = OutputBackend::Null, .periodFrames = 128, .device = "usb-dac"});
    auto mixer = *Mixer::create(layout(), {.rate = output->rate()});
    RAWFRAME_EXPECT(output->start(*mixer).has_value());
    const std::string kDefault = output->device();
    RAWFRAME_EXPECT(output->chosen() == "usb-dac" && kDefault != "usb-dac");

    RAWFRAME_EXPECT(output->plug("usb-dac", "USB DAC").has_value());
    RAWFRAME_EXPECT(output->follow() && output->device() == "usb-dac");
    // The list names it by key and name, and says which is the default.
    const auto kListed = output->devices();
    RAWFRAME_EXPECT(kListed.has_value() && kListed->size() == 2);
    if (kListed.has_value() && kListed->size() == 2) {
        const OutputDevice& kDac = kListed->at(0).key == "usb-dac" ? kListed->at(0) : kListed->at(1);
        RAWFRAME_EXPECT(kDac.key == "usb-dac" && kDac.name == "USB DAC" && !kDac.isDefault);
    }

    // A new default does not take a chosen device's place.
    RAWFRAME_EXPECT(output->plug("speakers", "Speakers").has_value());
    RAWFRAME_EXPECT(output->makeDefault("speakers").has_value());
    output->follow();
    RAWFRAME_EXPECT(output->device() == "usb-dac");

    // Lost, it plays on the default; back, on it again, as a new id with
    // the same key.
    RAWFRAME_EXPECT(output->unplug("usb-dac").has_value());
    RAWFRAME_EXPECT(output->follow() && output->device() == "speakers");
    RAWFRAME_EXPECT(output->state() == OutputState::Rendering);
    const std::uint64_t kOnDefault = output->statistics().callbacks;
    RAWFRAME_EXPECT(await([&] {
        return output->statistics().callbacks > kOnDefault + 2;
    }));
    RAWFRAME_EXPECT(output->plug("usb-dac", "USB DAC").has_value());
    RAWFRAME_EXPECT(output->follow() && output->device() == "usb-dac");

    // Choosing no device follows the default again.
    RAWFRAME_EXPECT(output->choose("").has_value());
    RAWFRAME_EXPECT(output->device() == "speakers" && output->chosen().empty());
    const result::Status kLong = output->choose(std::string(kMaxDeviceKeyBytes + 1, 'k'));
    RAWFRAME_EXPECT(!kLong.has_value() && kLong.error().errorClass() == result::ErrorClass::InvalidArgument);
    RAWFRAME_EXPECT(output->statistics().moves >= 4);
    output->stop();
}

RAWFRAME_TEST(AChosenDeviceThatBeginsToRefuseIsLeftForTheDefault) {
    const auto kOpened = [](execution::MonotonicDuration patience) {
        auto output = *Output::open({.backend = OutputBackend::Null, .periodFrames = 128, .patience = patience});
        RAWFRAME_EXPECT(output->plug("headphones", "Headphones").has_value());
        RAWFRAME_EXPECT(output->choose("headphones").has_value());
        output->follow();
        return output;
    };
    auto mixer = *Mixer::create(layout(), {.rate = 48'000});
    std::vector<float> unheard(512);
    {
        // It may be the audio service that restarts: the sound waits, unheard, and
        // goes on there.
        auto patient = kOpened({std::int64_t{3'600} * 1'000'000'000});
        RAWFRAME_EXPECT(patient->start(*mixer).has_value() && patient->occupy("headphones", true).has_value());
        RAWFRAME_EXPECT(!patient->follow() && patient->state() == OutputState::Lost);
        RAWFRAME_EXPECT(patient->renderLost(*mixer, unheard) && patient->occupy("headphones", false).has_value());
        RAWFRAME_EXPECT(!patient->follow() && patient->state() == OutputState::Rendering &&
                        patient->device() == "headphones");
    }
    auto output = kOpened({});
    RAWFRAME_EXPECT(output->start(*mixer).has_value() && output->device() == "headphones");
    // With the default refusing too there is nowhere to go, and no move.
    const std::vector<OutputDevice> kDevices = *output->devices();
    const std::string kSpeakers = kDevices[kDevices[0].key == "headphones" ? 1 : 0].key;
    RAWFRAME_EXPECT(output->occupy(kSpeakers, true).has_value() && output->occupy("headphones", true).has_value());
    const std::uint64_t kMoves = output->statistics().moves;
    RAWFRAME_EXPECT(!output->follow() && output->state() == OutputState::Lost && output->statistics().moves == kMoves);
    RAWFRAME_EXPECT(output->occupy(kSpeakers, false).has_value() && output->follow());
    RAWFRAME_EXPECT(output->state() == OutputState::Rendering && output->device() == kSpeakers);
    // Free again, it has the sound back.
    RAWFRAME_EXPECT(!output->follow() && output->occupy("headphones", false).has_value() && output->follow());
    RAWFRAME_EXPECT(output->state() == OutputState::Rendering && output->device() == "headphones");
    const std::uint64_t kBefore = mixer->clock();
    RAWFRAME_EXPECT(await([&] {
        return mixer->clock() > kBefore + 512;
    }));
    // Not once the player has chosen another meanwhile.
    RAWFRAME_EXPECT(output->occupy("headphones", true).has_value() && output->follow());
    RAWFRAME_EXPECT(output->choose("").has_value() && output->occupy("headphones", false).has_value());
    RAWFRAME_EXPECT(!output->follow() && output->device() == kSpeakers && output->state() == OutputState::Rendering);
}

RAWFRAME_TEST(ADeviceSetToAnotherRateMeanwhileGetsTheSoundBackAtTheMixers) {
    // Opened on the chosen device, the stream follows that device's own rate.
    const auto kFirst = *Output::open({.backend = OutputBackend::Null});
    const std::string kSpeakers = kFirst->device();
    auto mixer = *Mixer::create(layout(), {.rate = kFirst->rate()});
    auto output =
        *Output::open({.backend = OutputBackend::Null, .periodFrames = 128, .device = kSpeakers, .patience = {}});
    RAWFRAME_EXPECT(output->plug("headphones", "Headphones").has_value() &&
                    output->makeDefault("headphones").has_value());
    output->follow();
    RAWFRAME_EXPECT(output->start(*mixer).has_value() && output->device() == kSpeakers);
    RAWFRAME_EXPECT(output->occupy(kSpeakers, true).has_value() && output->follow() &&
                    output->device() == "headphones");
    RAWFRAME_EXPECT(output->retune(kSpeakers, output->rate() * 2).has_value() &&
                    output->occupy(kSpeakers, false).has_value());
    RAWFRAME_EXPECT(output->follow() && output->device() == kSpeakers && output->state() == OutputState::Rendering);
    const std::uint64_t kBefore = output->statistics().callbacks;
    RAWFRAME_EXPECT(await([&] {
        return output->statistics().callbacks > kBefore + 2;
    }));
    RAWFRAME_EXPECT(output->statistics().callbackRate == output->rate());
}
