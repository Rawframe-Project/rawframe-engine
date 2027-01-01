// Studio: a window onto an authoring session, never part of
// a client or a server. It is a client of the session like any other: it
// holds one in its own process and speaks only the session's records, so
// nothing it does is beyond what `rawframe-author session` does.
//
//   rawframe-studio [--config <file>] [<game description>]
//
// The configuration names the game (`studio.game`) and, unless its
// directory, the scenes' root (`studio.root`); `render.device` chooses the
// device it draws on. Its window is driven as a client's is
// (`window_host`); closing it ends Studio as a stop request does.

#include "rawframe/host/main.h"

#include "rawframe/base/processor.h"
#include "rawframe/composition/registrar.h"
#include "rawframe/render/registrar.h"
#include "rawframe/render_canvas_gpu/registrar.h"
#include "rawframe/studio/registrar.h"
#include "rawframe/window/windows.h"
#include "rawframe/window_host/window_host.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace rawframe;

constexpr std::array<composition::RegistrarEntry, 3> kRegistrars = {
    composition::RegistrarEntry{"render", &render::registerParticipants, render::kScopes},
    composition::RegistrarEntry{
        "render_canvas_gpu", &render_canvas_gpu::registerParticipants, render_canvas_gpu::kScopes},
    composition::RegistrarEntry{"studio", &studio::registerParticipants, studio::kScopes},
};

host::HostExit play(const host::HostRequest& request) noexcept {
    // Its own icon in the title bar and the taskbar.
    std::vector<window::IconImage> icon;
    std::span<const std::uint8_t> pixels = studio::appIconPixels();
    for (const std::uint32_t kSide : studio::kAppIconSides) {
        const std::size_t kBytes = static_cast<std::size_t>(kSide) * kSide * 4;
        icon.push_back(window::IconImage{.width = kSide, .height = kSide, .pixels = pixels.first(kBytes)});
        pixels = pixels.subspan(kBytes);
    }
    window_host::WindowHost shown{request,
                                  window_host::WindowHostSettings{.title = "Rawframe Studio", .icon = std::move(icon)}};
    const result::Status kRan = window::run(shown, window::RunSettings{});
    if (shown.exit().has_value()) {
        return *shown.exit();
    }
    // No Host ran: the window system could not be reached, or refused.
    if (!kRan.has_value()) {
        std::fprintf(stderr,
                     "rawframe-studio: %.*s\n",
                     static_cast<int>(kRan.error().description().size()),
                     kRan.error().description().data());
    }
    return host::HostExit::UnsupportedConfiguration;
}

/// Says `text` to who opened Studio by a click and reads no console.
class Refusal final : public window::Program {
public:
    explicit Refusal(std::string text) : text_{std::move(text)} {
    }
    result::Status start(window::Windows&) override {
        return window::showMessage({.title = "Rawframe Studio", .text = text_, .kind = window::Message::Kind::Error});
    }
    window::FrameOutcome frame(window::Windows&) override {
        return window::FrameOutcome::Stop;
    }
    void stop(window::Windows&, const result::Status&) override {
    }

private:
    std::string text_;
};

} // namespace

int main(int argc, char** argv) {
    // Before anything is made: hostMain would say it to the console alone.
    if (const std::string kWhy = base::processorRefused(base::thisProcessor()); !kWhy.empty()) {
        std::fprintf(stderr, "rawframe-studio: %s\n", kWhy.c_str());
        Refusal refusal{"Studio cannot run on this computer: " + kWhy + "."};
        static_cast<void>(window::run(refusal, {}));
        return base::kProcessorRefusedExit;
    }
    // Opened as an application is, with no file: drawn on the best device there
    // is, a game given as its argument opened. The viewport's picture uploaded
    // each frame at the window's pixels: a 4K viewport takes 33 MB. A part of
    // the picture that fails ends a test and not an author's work
    // (CMakeLists.txt).
    std::string defaults = "render.device = any\nrender.unavailable_says = true\nwindow.shown_when_asked = true\n"
                           "window.maximized = true\nwindow.width = 1280\nwindow.height = 760\n"
                           "render.frame_transfer_mib = 48\n";
    const char* const kStrict = std::getenv("RAWFRAME_STRICT_PARTS");
    if (kStrict == nullptr || std::string_view{kStrict} == "0") {
        defaults += "render.leave_out_parts = true\n";
    }
    return host::hostMain(argc,
                          argv,
                          {.name = "rawframe-studio",
                           .role = composition::TargetRole::Tool,
                           .registrars = kRegistrars,
                           .drive = &play,
                           // The shell's own stop takes up to four seconds
                           // beside the others', and the game it edits up
                           // to 3.4 more.
                           .defaultShutdownBudgetMs = 12600,
                           .defaults = defaults,
                           .fileKey = "studio.game"});
}
