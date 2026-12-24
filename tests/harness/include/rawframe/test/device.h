#pragma once

// The graphics card a test draws on. Header-only: include it from a test that
// links the render module, which this library does not.
//
//   RAWFRAME_TEST_ADAPTER  a part of the name of the card to run on, whatever
//                          its case, such as `radeon`; the fastest without it.
//                          The tests alone read it, never the engine
//   RAWFRAME_REQUIRE_GPU   where it is set, a machine without a card fails the
//                          case and does not skip it

#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/test/test.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace rawframe::test {

/// What the environment says of `name`; empty where it says nothing.
[[nodiscard]] inline std::string environmentOf(const char* name) {
    const char* const kValue = std::getenv(name);
    return kValue != nullptr ? kValue : "";
}

/// A device made with `settings`, open, and its card's name printed; none where
/// the case is to be skipped, or has failed. A card named that is not there, or
/// that makes no device, fails the case: another one's results are not what was
/// asked for, and someone may be timing on it.
[[nodiscard]] inline std::unique_ptr<render::Device> opened(render::DeviceSettings settings = {
                                                                .adapters = render::Adapters::Any}) {
    settings.adapter = environmentOf("RAWFRAME_TEST_ADAPTER");
    auto device = render::Device::request(settings);
    RAWFRAME_EXPECT(device.has_value());
    // Natively the answers come at once; a bound keeps a broken layer from
    // spinning the test.
    for (int poll = 0; device.has_value() && poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value()) {
            const bool kNoAdapter = kOpen.error().domain() == render::kRenderDomain &&
                                    kOpen.error().code() == render::code(render::RenderError::NoAdapter);
            RAWFRAME_EXPECT(kNoAdapter && settings.adapter.empty() && environmentOf("RAWFRAME_REQUIRE_GPU").empty());
            std::puts(kNoAdapter ? "skip: no adapter" : "the device did not open");
            return nullptr;
        }
        if (!*kOpen) {
            continue;
        }
        const render::AdapterDescription& kCard = *(*device)->adapter();
        std::printf("card: %s\n", kCard.name.c_str());
        if (!settings.adapter.empty() && !render::adapterNamed(std::span{&kCard.name, 1}, settings.adapter)) {
            std::printf("RAWFRAME_TEST_ADAPTER asks for \"%s\"; there are:\n", settings.adapter.c_str());
            for (const std::string& kFound : kCard.found) {
                std::printf("  %s\n", kFound.c_str());
            }
            RAWFRAME_EXPECT(false);
            return nullptr;
        }
        return std::move(*device);
    }
    RAWFRAME_EXPECT(!device.has_value());
    return nullptr;
}

} // namespace rawframe::test
