#include "readings.h"

#include <algorithm>
#include <cmath>
#include <maul-audio/spectrum.h>

namespace rawframe::audio {

namespace {

/// How long a peak takes to fall by 1 - 1/e, as a band's power does, and how long a mean
/// square takes to come as near to what it goes to: seconds.
constexpr float kPeakFalls = 0.3F;
constexpr float kMeanEvens = 0.1F;
/// Below this a level is nought, so that none falls for ever.
constexpr float kNothing = 1e-12F;
/// The highest peak whose power, and the analyzer's of it, a float still holds.
constexpr float kLoudest = 1e15F;

} // namespace

Readings::Readings(std::size_t buses, std::uint32_t rate)
    : buses_(buses), rate_(rate), readings_(std::make_unique<Reading[]>(buses)), analyzers_(buses) {
    for (std::size_t bus = 0; bus < buses; ++bus) {
        for (std::atomic<float>& band : readings_[bus].bands) {
            band.store(kSilentBand, std::memory_order_relaxed);
        }
    }
    // The default analyzer's octaves, those that begin below half the rate, the last
    // held to it.
    const maudSpectrumAnalyzerDef kDefault = maudDefaultSpectrumAnalyzerDef();
    const float kHalf = static_cast<float>(rate) / 2.0F;
    while (bands_ < kSpectrumBands && kDefault.bandEdges[bands_] < kHalf) {
        ++bands_;
    }
    std::copy_n(kDefault.bandEdges, bands_ + 1, edges_.begin());
    edges_[bands_] = std::min(edges_[bands_], kHalf);
}

Readings::~Readings() {
    for (maudSpectrumAnalyzer* analyzer : analyzers_) {
        maudDestroySpectrumAnalyzer(analyzer);
    }
}

maudSpectrumAnalyzer* Readings::analyzerOf(std::size_t bus) {
    if (analyzers_[bus] == nullptr) {
        maudSpectrumAnalyzerDef def = maudDefaultSpectrumAnalyzerDef();
        def.sampleRate = rate_;
        def.layout = maud_layoutStereo;
        def.bandCount = bands_;
        std::copy_n(edges_.begin(), bands_ + 1, def.bandEdges);
        // Null where it fails.
        static_cast<void>(maudCreateSpectrumAnalyzer(&def, &analyzers_[bus]));
    }
    return analyzers_[bus];
}

void Readings::read(std::size_t bus, maudSpectrumAnalyzer* analyzer) noexcept {
    readings_[bus].analyzer = analyzer;
}

void Readings::hear(std::size_t bus, const HeardBlock& block) noexcept {
    Reading& reading = readings_[bus];
    const auto kFrames = static_cast<float>(block.frames);
    for (std::size_t channel = 0; channel < 2; ++channel) {
        reading.peak[channel].store(block.peak[channel], std::memory_order_relaxed);
        reading.rms[channel].store(std::sqrt(block.power[channel] / kFrames), std::memory_order_relaxed);
    }
    // A bus turned up past what a float holds: an endless peak would never fall, nor
    // the analyzer's bands be right again.
    if (!(std::max(block.peak[0], block.peak[1]) <= kLoudest)) {
        return;
    }
    const float kSeconds = kFrames / static_cast<float>(rate_);
    const auto kKept = [](float value) {
        return value > kNothing ? value : 0.0F;
    };
    const float kFallen = reading.fallingPeak.load(std::memory_order_relaxed) * std::exp(-kSeconds / kPeakFalls);
    reading.fallingPeak.store(std::max({block.peak[0], block.peak[1], kKept(kFallen)}), std::memory_order_relaxed);
    const float kNow = std::max(block.power[0], block.power[1]) / kFrames;
    const float kWas = reading.meanSquare.load(std::memory_order_relaxed);
    reading.meanSquare.store(kKept(kNow + ((kWas - kNow) * std::exp(-kSeconds / kMeanEvens))),
                             std::memory_order_relaxed);
    if (reading.analyzer == nullptr) {
        return;
    }
    std::uint32_t hops = 0;
    std::array<float, kSpectrumBands> decibels{};
    if (maudSpectrumAnalyzer_Analyze(
            reading.analyzer, block.samples, static_cast<std::uint32_t>(block.frames), &hops) == maud_success &&
        hops > 0 && maudSpectrumAnalyzer_GetBands(reading.analyzer, nullptr, decibels.data(), bands_) == maud_success) {
        for (std::uint32_t band = 0; band < bands_; ++band) {
            reading.bands[band].store(decibels[band], std::memory_order_relaxed);
        }
    }
}

BusMeter Readings::meter(std::size_t bus) const noexcept {
    if (bus >= buses_) {
        return {};
    }
    const Reading& reading = readings_[bus];
    return BusMeter{.peakLeft = reading.peak[0].load(std::memory_order_relaxed),
                    .peakRight = reading.peak[1].load(std::memory_order_relaxed),
                    .rmsLeft = reading.rms[0].load(std::memory_order_relaxed),
                    .rmsRight = reading.rms[1].load(std::memory_order_relaxed)};
}

BusLevel Readings::level(std::size_t bus) const noexcept {
    if (bus >= buses_) {
        return {};
    }
    return BusLevel{.peak = readings_[bus].fallingPeak.load(std::memory_order_relaxed),
                    .rms = std::sqrt(readings_[bus].meanSquare.load(std::memory_order_relaxed))};
}

std::array<float, kSpectrumBands> Readings::bands(std::size_t bus) const noexcept {
    std::array<float, kSpectrumBands> read{};
    read.fill(kSilentBand);
    if (bus < buses_) {
        for (std::size_t band = 0; band < kSpectrumBands; ++band) {
            read[band] = readings_[bus].bands[band].load(std::memory_order_relaxed);
        }
    }
    return read;
}

} // namespace rawframe::audio
