#include "cursor.h"
#include "keeper.h"
#include "rawframe/assets/assets.h"
#include "rawframe/composition/composition.h"
#include "rawframe/document/record.h"
#include "rawframe/document/source_text.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/game_textures/asked.h"
#include "rawframe/graph/graph.h"
#include "rawframe/ui/font.h"
#include "rawframe/ui/frames.h"
#include "rawframe/view/navigation.h"
#include "rawframe/view/players.h"
#include "rawframe/view/pointing.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/starts.h"
#include "rawframe/world_kest/ui_queries.h"
#include "rawframe/world_localization/text.h"
#include "rawframe/world_replication/client_worlds.h"
#include "rawframe/world_ui/errors.h"
#include "rawframe/world_ui/registrar.h"
#include "rawframe/world_ui/world_ui.h"
#include "settings.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rawframe::world_ui {

namespace {

constexpr diagnostics::EventIdentity kUiSummary{"ui", "ui_summary"};
constexpr diagnostics::EventIdentity kFailed{"ui", "ui_failed"};
// Navigation reaches more nodes than it ever has: how many, so a
// test or a tool waits for the UI it will press rather than for time.
constexpr diagnostics::EventIdentity kReachable{"ui", "ui_reachable"};
constexpr diagnostics::EventIdentity kSubmitted{"ui", "ui_submitted"};
constexpr diagnostics::EventIdentity kActivated{"ui", "ui_activated"};
constexpr diagnostics::EventIdentity kImageUnknown{"ui", "image_unknown"};
constexpr diagnostics::EventIdentity kImageUnread{"ui", "image_unavailable"};
constexpr diagnostics::EventIdentity kFontUnread{"ui", "font_unavailable"};
constexpr diagnostics::EventIdentity kAccessible{"ui", "accessibility_ready"};
constexpr diagnostics::EventIdentity kInaccessible{"ui", "accessibility_unavailable"};
constexpr diagnostics::EventIdentity kKeyUnknown{"ui", "label_unformatted"};
constexpr diagnostics::EventIdentity kKeptUnread{"ui", "kept_unread"};
#if RAWFRAME_FILE_SYSTEM
constexpr diagnostics::EventIdentity kKeptUnwritten{"ui", "kept_unwritten"};
constexpr diagnostics::EventIdentity kRestyled{"ui", "ui_restyled"};
constexpr diagnostics::EventIdentity kStylesUnread{"ui", "styles_unread"};
constexpr diagnostics::EventIdentity kRearranged{"ui", "ui_rearranged"};
constexpr diagnostics::EventIdentity kDocumentUnread{"ui", "ui_document_unread"};
/// A styles or UI document's most bytes read again as an author edits it.
constexpr std::size_t kMostDocumentBytes = std::size_t{4} * 1024 * 1024;

/// A styles or UI document as it is now, its lines ended the one way
/// whatever the checkout ends them with; nothing for one that cannot be
/// read.
std::optional<std::string> sourceText(const std::filesystem::path& path) {
    std::optional<std::string> text = fileText(path, kMostDocumentBytes);
    if (text.has_value()) {
        document::endLinesWithLineFeeds(*text);
    }
    return text;
}
#endif
/// The decoded levels each image may hold.
constexpr std::uint64_t kImageBudgetBytes = std::uint64_t{64} * 1024 * 1024;
/// The fonts' bytes, all together.
constexpr std::uint64_t kFontBudgetBytes = std::uint64_t{64} * 1024 * 1024;
constexpr std::string_view kProvided[] = {
    ui::kUiFrames.name, world_kest::kUiQueries.name, world_kest::kPresentationStarts.name};
constexpr std::string_view kMaybe[] = {world_replication::kClientWorlds.name,
                                       world_kest::kGameFiles.name,
                                       view::kPlayerViews.name,
                                       view::kUiPointing.name,
                                       view::kUiTyping.name,
                                       view::kUiNavigation.name,
                                       game_content::kGameContent.name,
                                       world_localization::kGameText.name,
                                       ui::kAccessSeat.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);

/// A cooked font's bytes, as the set holds them: the sanitized font the
/// cook wrote, which the tree checks again as it reads it.
result::Result<assets::DecodedForm> decodeFont(const content::VerifiedContent& content) {
    const std::span<const std::byte> kBytes = content.bytes();
    return assets::DecodedForm{.value = std::make_shared<const std::vector<std::byte>>(kBytes.begin(), kBytes.end()),
                               .bytes = kBytes.size()};
}

/// A font a `font` line names, asked of the set.
struct WantedFont {
    std::uint64_t id = 0;
    assets::RequesterId requester;
    bool done = false;
};

/// Where a hand points on a headset's panel: a light dot, 14 logical
/// pixels across, ringed dark so it shows on any UI, linear and
/// premultiplied as a list's colors are.
ui::Box cursorAt(std::array<float, 2> at, float zoom) noexcept {
    const float kSide = 14 / zoom;
    constexpr std::array<float, 4> kRing = {0.01F, 0.01F, 0.01F, 0.9F};
    return ui::Box{
        .rect = {.x = at[0] / zoom - kSide / 2, .y = at[1] / zoom - kSide / 2, .width = kSide, .height = kSide},
        .radii = {kSide / 2, kSide / 2, kSide / 2, kSide / 2},
        .fill = {0.85F, 0.85F, 0.85F, 0.9F},
        .borderWidths = {2 / zoom, 2 / zoom, 2 / zoom, 2 / zoom},
        .borderColors = {kRing, kRing, kRing, kRing}};
}

/// Lays out each local player's UI in its view in `presentation_extract`
/// and lends what it drew.
class UiParticipant final : public composition::Participant,
                            public ui::UiFrames,
                            public world_kest::UiQueries,
                            public world_kest::PresentationStarts {
public:
    result::Status load(composition::ParticipantContext& context) {
        // Where the player's settings are kept, read whatever the
        // game is: a game without UI, and the web, keep none.
        [[maybe_unused]] const std::optional<std::string> kKept = context.configuration().path("ui.kept");
        // How often a game read from its directory has its styles and
        // UI document read again, in Host iterations; nought never,
        // and never on the web.
        RAWFRAME_TRY_ASSIGN([[maybe_unused]] const std::uint64_t kReloadEvery,
                            context.configuration().unsignedInteger("ui.reload_every", 0));
        if (!context.has(world_kest::kGameFiles.name) || !context.has(world_replication::kClientWorlds.name)) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(const world_kest::GameFiles* files, context.capability(world_kest::kGameFiles));
        if (!files->named()) {
            return {};
        }
        // A game without node components has no UI: its program is not
        // compiled again for one.
        if (std::ranges::none_of(files->description().components, [](const world_kest::GameComponent& component) {
                return world_kest::ofEngineType(component, "rawframe.ui.Node");
            })) {
            return {};
        }
        std::string report;
        auto program = files->compile(files->description().program, {}, &report);
        if (!program.has_value()) {
            return std::unexpected<result::Error>{std::move(program)
                                                      .error()
                                                      .withContext("program", files->description().program)
                                                      .withContext("report", report)};
        }
        RAWFRAME_TRY_ASSIGN(std::optional<UiSettings> settings, settingsOf(*files, **program, starts_));
        if (!settings.has_value()) {
            return {};
        }
#if RAWFRAME_FILE_SYSTEM
        // An author's edits to the styles shown as the game plays:
        // the file, where the game is read from a directory.
        if (kReloadEvery != 0 && files->directory().has_value() && !files->description().styles.empty()) {
            reloadEvery_ = kReloadEvery;
            stylesPath_ = *files->directory() / files->description().styles;
            stylesText_ = sourceText(stylesPath_).value_or(std::string{});
        }
        // And to its UI document, likewise.
        if (kReloadEvery != 0 && files->directory().has_value() && !files->description().ui.empty()) {
            reloadEvery_ = kReloadEvery;
            documentPath_ = *files->directory() / files->description().ui;
            documentText_ = sourceText(documentPath_).value_or(std::string{});
            files_ = files;
            program_ = *program;
        }
#endif
#if RAWFRAME_FILE_SYSTEM
        // The player's settings, kept where the client keeps them:
        // a file that does not read is said at the start, and written over
        // once the player changes one.
        if (kKept.has_value()) {
            keeper_ = std::make_unique<Keeper>(std::filesystem::path{*kKept});
            io_ = context.blockingIoExecutor();
            owner_ = context.owner();
            for (const world_kest::GameComponent& component : files->description().components) {
                if (world_kest::ofEngineType(component, "rawframe.ui.Node")) {
                    keptNames_.push_back(component.name);
                }
            }
            if (auto held = keeper_->read(); held.has_value()) {
                held_ = std::move(*held);
            } else {
                unkept_ = std::string{held.error().description()};
            }
            settings->kept.resize(keptNames_.size());
            for (std::size_t at = 0; at < keptNames_.size(); ++at) {
                if (const auto kHeld = held_.values.find(keptNames_[at]); kHeld != held_.values.end()) {
                    settings->kept[at] = kHeld->second;
                }
            }
        }
#endif
        // A label's words from the game's text in the player's locale; none
        // without it.
        if (context.has(world_localization::kGameText.name)) {
            RAWFRAME_TRY_ASSIGN(world_localization::GameText * text, context.capability(world_localization::kGameText));
            text_ = text;
#if RAWFRAME_FILE_SYSTEM
            // The language the player chose before, unless the client is
            // configured with one.
            static_cast<void>(text->recall(held_.locale));
            localeAsked_ = text->revision();
#endif
            reworded_ = text->revision();
            settings->words = [this, text, labels = files->description().labels](
                                  std::size_t player,
                                  std::uint64_t label,
                                  std::array<std::int64_t, 2> values) -> std::optional<std::string> {
                const auto kLabel = std::ranges::find(labels, label, &world_kest::GameLabel::id);
                if (kLabel == labels.end()) {
                    return std::nullopt;
                }
                // Its arguments' values the node's `textValue` and
                // `textSecond`, in its line's order.
                std::array<localization::Argument, 2> arguments{};
                for (std::size_t at = 0; at < kLabel->arguments.size(); ++at) {
                    arguments[at] = localization::Argument{.name = kLabel->arguments[at], .value = values[at]};
                }
                auto words = text->format(
                    player, kLabel->table, kLabel->key, std::span{arguments}.first(kLabel->arguments.size()));
                if (words.has_value()) {
                    return std::move(*words);
                }
                // A key its table lacks, or one not formatted, shows its key
                // token, said once: never nothing.
                if (std::ranges::find(unformatted_, label) == unformatted_.end()) {
                    unformatted_.push_back(label);
                    emitter_.log(diagnostics::Severity::Warning,
                                 kKeyUnknown,
                                 "a label could not be formatted: its key is shown",
                                 {diagnostics::field("table", kLabel->table),
                                  diagnostics::field("key", kLabel->key),
                                  diagnostics::field("reason", std::string{words.error().description()})});
                }
                return kLabel->key;
            };
        }
        RAWFRAME_TRY_ASSIGN(clients_, context.capability(world_replication::kClientWorlds));
        if (context.has(view::kPlayerViews.name)) {
            RAWFRAME_TRY_ASSIGN(views_, context.capability(view::kPlayerViews));
        }
        if (context.has(view::kUiPointing.name)) {
            RAWFRAME_TRY_ASSIGN(pointing_, context.capability(view::kUiPointing));
        }
        if (context.has(view::kUiTyping.name)) {
            RAWFRAME_TRY_ASSIGN(typing_, context.capability(view::kUiTyping));
        }
        if (context.has(view::kUiNavigation.name)) {
            RAWFRAME_TRY_ASSIGN(navigation_, context.capability(view::kUiNavigation));
        }
        if (context.has(ui::kAccessSeat.name)) {
            RAWFRAME_TRY_ASSIGN(seat_, context.capability(ui::kAccessSeat));
        }
        RAWFRAME_TRY_ASSIGN(ui_, WorldUi::create(std::move(*settings)));
        // The players' regions as the scene and the canvas have them: the layout for their count, else the whole
        // window.
        const std::size_t kPlayers = std::max<std::size_t>(clients_->localPlayers(), 1);
        const auto& kLayouts = files->description().layouts;
        if (const auto kLayout = std::ranges::find(kLayouts, kPlayers, &world_kest::GameLayout::players);
            kLayout != kLayouts.end()) {
            regions_ = kLayout->regions;
        } else {
            regions_.assign(1, world_kest::GameRegion{});
        }
        aspect_ = files->description().aspect;
        // The images the UI names, each read from the game's cooked content
        // on its first naming; without content, none is ever ready.
        std::optional<game_textures::TextureReading> reading;
        if (context.has(game_content::kGameContent.name) && context.cpuExecutor() != nullptr) {
            RAWFRAME_TRY_ASSIGN(game_content::GameContent * content, context.capability(game_content::kGameContent));
            if (content->held()) {
                RAWFRAME_TRY(content->admit(game_textures::textureRepresentations()));
                reading = game_textures::TextureReading{.store = &content->store(),
                                                        .cpu = context.cpuExecutor(),
                                                        .owner = context.owner(),
                                                        .scope = &context.scope(),
                                                        .clock = &context.clock()};
                // The fonts, every one now: text waits for them.
                if (!files->fonts().empty()) {
                    const content::ResourceTypeId kFontType{ui::kFontType};
                    RAWFRAME_TRY(content->admit(std::vector<content::AdmittedRepresentation>{
                        {.type = kFontType,
                         .representation = *content::RepresentationId::parse(ui::kFontRepresentation)}}));
                    RAWFRAME_TRY_ASSIGN(
                        fontSet_,
                        assets::AssetSet::create(
                            content->store(),
                            *context.cpuExecutor(),
                            context.owner(),
                            context.scope(),
                            context.clock(),
                            {.type = kFontType, .decode = &decodeFont, .budgetBytes = kFontBudgetBytes}));
                    for (const world_kest::GameFontResource& kFont : files->fonts()) {
                        RAWFRAME_TRY_ASSIGN(const assets::RequesterId kRequester,
                                            fontSet_->request(content::ResourceRef{
                                                .id = content::ResourceId{kFont.font}, .type = kFontType}));
                        fonts_.push_back(WantedFont{.id = kFont.id, .requester = kRequester});
                    }
                }
            }
        }
        images_ = game_textures::AskedTextures{reading, files->textures(), kImageBudgetBytes};
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        if (unkept_.has_value()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kKeptUnread,
                         "the player's settings could not be read: they start as the game says",
                         {diagnostics::field("reason", *unkept_)});
        }
        // The window's UI where assistive technology reads it, when the
        // program that runs the window asked for it; a machine whose
        // platform cannot be reached plays on unread.
        if (seat_ != nullptr && ui_ != nullptr) {
            static_cast<void>(ui_->seatIn(*seat_));
            sayAccess();
        }
        // Presses anywhere in the window, a mouse being every local
        // player's, against the UI as last laid out.
        if (pointing_ != nullptr && ui_ != nullptr) {
            pointing_->answer([this](float x, float y, bool pressing) -> std::optional<std::int64_t> {
                if (failed_) {
                    return std::nullopt;
                }
                const std::optional<std::int64_t> kTaken = ui_->press(x, y);
                presses_ += pressing && kTaken.has_value() ? 1 : 0;
                missed_ += pressing && !kTaken.has_value() ? 1 : 0;
                return kTaken;
            });
        }
        // A press going down gives a text field the keyboard, or takes it,
        // as the host reads the window's records: the keys after it
        // find the keyboard where it put it.
        if (pointing_ != nullptr && ui_ != nullptr) {
            pointing_->onRelease([this] {
                if (!failed_) {
                    // Where the pointer is as the press is let go, which a
                    // range dragged since the last frame moves to.
                    ui_->hoverAt(pointing_->pointer());
                    ui_->release();
                }
            });
            pointing_->onPress([this](float x, float y) {
                if (failed_) {
                    return;
                }
                ui_->pressAt(x, y, pointing_->held().finger);
                followCaret();
            });
            pointing_->onWheel([this](float x, float y, float deltaX, float deltaY) {
                if (!failed_) {
                    ui_->wheelAt(x, y, deltaX, deltaY);
                }
            });
            // What a range holds, for the sample.
            pointing_->onValue([this](std::int64_t press) -> std::optional<float> {
                return failed_ ? std::nullopt : ui_->valueOf(0, press);
            });
        }
        // What is typed, to the field holding the keyboard.
        if (typing_ != nullptr && ui_ != nullptr) {
            typing_->answer([this](const view::Typing& typing) {
                if (!failed_) {
                    ui_->type(typing);
                }
            });
        }
        // Navigation without a pointer; a field it activates or
        // dismisses has the keyboard or gives it back at once, so the keys
        // after find it there.
        if (navigation_ != nullptr && ui_ != nullptr) {
            navigation_->answer(view::UiNavigation::Answers{
                .enter =
                    [this] {
                        return !failed_ && ui_->enterNavigation();
                    },
                .move =
                    [this](view::NavigationMove move) {
                        return !failed_ && ui_->navigate(move);
                    },
                .activate =
                    [this] {
                        if (failed_) {
                            return std::optional<std::int64_t>{};
                        }
                        const std::optional<std::int64_t> kPressed = ui_->activate();
                        followCaret();
                        // What it activated, told as rarely as
                        // a player does it: a press, or a field
                        // taking the keyboard.
                        emitter_.log(diagnostics::Severity::Info,
                                     kActivated,
                                     "navigation activated what it had focused",
                                     {diagnostics::field("press", kPressed.value_or(0)),
                                      diagnostics::field("pressed", kPressed.has_value()),
                                      diagnostics::field("typing", ui_->caret().has_value())});
                        return kPressed;
                    },
                .dismiss =
                    [this] {
                        if (!failed_) {
                            ui_->dismiss();
                            followCaret();
                        }
                    },
                .focused =
                    [this] {
                        return !failed_ && ui_->navigating();
                    },
                .reachable =
                    [this] {
                        return !failed_ && ui_->reachable() > 0;
                    },
                .spoken =
                    [this] {
                        return std::exchange(spoken_, std::nullopt);
                    }});
        }
        return {};
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& frame) noexcept override {
        drawn_ = nullptr;
        if (ui_ == nullptr || failed_) {
            return;
        }
        restyleIfEdited(frame.iteration);
        rearrangeIfEdited(frame.iteration);
        // The window in logical pixels as the host last heard it, else the
        // frame's size: device pixels each logical one.
        const float kWidth = static_cast<float>(width_);
        const float kHeight = static_cast<float>(height_);
        float scale = 1;
        if (views_ != nullptr && views_->window().width > 0 && !panel_) {
            scale = kWidth / views_->window().width;
        }
        takeFonts();
        laidOut_.clear();
        for (std::size_t at = 0; at < regions_.size(); ++at) {
            const world_kest::RegionPixels kWhole = world_kest::pixelsOf(regions_[at], width_, height_);
            const world_kest::RegionPixels kPixels =
                aspect_.has_value() ? world_kest::constrainedTo(kWhole, *aspect_) : kWhole;
            const std::size_t kClient = at == 0 ? clients_->playerClient().value_or(0) : at;
            const world_replication::ClientView kView = clients_->client(kClient);
            const UiView kRegion = UiView{.world = kView.world,
                                          .player = kView.owned,
                                          .x = static_cast<float>(kPixels.x) / scale,
                                          .y = static_cast<float>(kPixels.y) / scale,
                                          .width = static_cast<float>(kPixels.width) / scale,
                                          .height = static_cast<float>(kPixels.height) / scale};
            // Inside what the platform leaves clear.
            laidOut_.push_back(
                views_ != nullptr && !panel_ ? insideSafeArea(kRegion, views_->window(), views_->safeArea()) : kRegion);
        }
        // Words follow the locale a player chose.
        if (text_ != nullptr && text_->revision() != reworded_) {
            reworded_ = text_->revision();
            ui_->reword();
        }
        // The node under the mouse is hovered.
        if (pointing_ != nullptr) {
            ui_->hoverAt(pointing_->pointer());
        }
        if (const result::Status kDrawn = ui_->update(
                laidOut_, kWidth / scale, kHeight / scale, scale, static_cast<double>(frame.now.nanoseconds) / 1e9);
            !kDrawn.has_value()) {
            failed_ = true;
            emitter_.log(diagnostics::Severity::Error,
                         kFailed,
                         "the UI could not be laid out: nothing more of it is drawn",
                         {diagnostics::field("reason", std::string{kDrawn.error().description()})});
            return;
        }
        drawn_ = &ui_->drawn();
        if (seat_ != nullptr && std::exchange(zoom_, ui_->zoom()) != ui_->zoom()) {
            static_cast<void>(seat_->setTreeScale(ui_->zoom()));
        }
        keepSettings();
        // On a headset's panel, where a hand points is drawn over all of
        // the UI: no window's cursor shows there.
        if (panel_ && pointing_ != nullptr) {
            if (const std::optional<std::array<float, 2>> kAt = pointing_->pointer(); kAt.has_value()) {
                cursored_ = *drawn_;
                cursored_.boxes.push_back(cursorAt(*kAt, ui_->zoom()));
                cursored_.commands.push_back(
                    ui::DrawCommand{.kind = ui::DrawCommand::Kind::Box,
                                    .index = static_cast<std::uint32_t>(cursored_.boxes.size() - 1)});
                drawn_ = &cursored_;
                ++pointedFrames_;
            }
        }
        // What screen readers asked since the last frame, done as
        // navigation does it; a press waits for the players' input.
        if (seat_ != nullptr) {
            // An access made after the loading, or once a client asks, said
            // as it comes.
            sayAccess();
            for (const ui::AccessRequest& kRequest : seat_->takeRequests()) {
                if (const std::optional<std::int64_t> kPressed = ui_->ask(kRequest); kPressed.has_value()) {
                    spoken_ = kPressed;
                }
                followCaret();
            }
        }
        // Told when it grows past the most so far, so a UI being built is
        // told a few times, never a frame at a time.
        if (const std::size_t kNow = ui_->reachable(); kNow > mostReachable_) {
            mostReachable_ = kNow;
            emitter_.log(diagnostics::Severity::Info,
                         kReachable,
                         "navigation reaches more of the UI than it has",
                         {diagnostics::field("reachable", static_cast<std::uint64_t>(kNow))});
        }
        // Where the field holding the keyboard has its caret, for the
        // platform's input method, and what fields gave, for the sample.
        if (typing_ != nullptr) {
            ui_->keepClearOf(typing_->covered());
            typing_->focus(ui_->caret(), ui_->keyboard(), ui_->keyboardAsked());
            for (view::Submitted& given : ui_->takeSubmitted()) {
                typing_->submit(std::move(given));
                // Told each time, as a player submits rarely, so what waits
                // on a field's text knows it was given.
                emitter_.log(diagnostics::Severity::Info,
                             kSubmitted,
                             "a field's text was submitted",
                             {diagnostics::field("submitted", ++submittedTold_)});
            }
        }
        boxes_ += drawn_->boxes.size();
        glyphRuns_ += drawn_->glyphRuns.size();
        glyphsLeftOut_ += drawn_->glyphsLeftOut;
        shadows_ += drawn_->shadows.size();
        imagesDrawn_ += drawn_->images.size();
        ++tick_;
        for (const ui::Image& kImage : drawn_->images) {
            if (const std::optional<result::Error> kNone = images_.ask(kImage.image)) {
                const bool kUnknown = kNone->errorClass() == result::ErrorClass::NotFound;
                emitter_.log(diagnostics::Severity::Warning,
                             kUnknown ? kImageUnknown : kImageUnread,
                             kUnknown ? "the UI names an image the game does not declare: it draws nothing"
                                      : "an image the UI names could not be asked for: it draws nothing",
                             {diagnostics::field("texture", graph::nodeIdText(kImage.image)),
                              diagnostics::field("reason", std::string{kNone->description()})});
            }
        }
        for (const auto& [kId, kError] : images_.update(tick_)) {
            emitter_.log(diagnostics::Severity::Warning,
                         kImageUnread,
                         "an image the UI names could not be read: it draws nothing",
                         {diagnostics::field("texture", graph::nodeIdText(kId)),
                          diagnostics::field("reason", std::string{kError.description()})});
        }
    }

    void stop() noexcept override {
        // No longer read, before the tree goes.
        if (seat_ != nullptr) {
            seat_->leave();
        }
        if (pointing_ != nullptr) {
            pointing_->answer({});
            pointing_->onPress({});
            pointing_->onWheel({});
            pointing_->onValue({});
            pointing_->onRelease({});
        }
        if (typing_ != nullptr) {
            typing_->answer({});
        }
        if (navigation_ != nullptr) {
            navigation_->answer({});
        }
        if (ui_ == nullptr) {
            return;
        }
#if RAWFRAME_FILE_SYSTEM
        // The last of the player's settings written before the UI goes.
        if (keeper_ != nullptr) {
            keeper_->finish(io_);
            if (changed()) {
                keeper_->keep(keptNow(), nullptr, owner_);
            }
            if (keeper_->failed() != 0) {
                emitter_.log(diagnostics::Severity::Warning,
                             kKeptUnwritten,
                             "the player's settings could not be written",
                             {diagnostics::field("failed", keeper_->failed())});
            }
        }
#endif
        const UiStatistics& kStatistics = ui_->statistics();
        emitter_.log(diagnostics::Severity::Info,
                     kUiSummary,
                     "what the local players' UI laid out and drew",
                     {diagnostics::field("frames", kStatistics.frames),
                      diagnostics::field("made", kStatistics.made),
                      diagnostics::field("changed", kStatistics.changed),
                      diagnostics::field("leftOut", kStatistics.leftOut),
                      diagnostics::field("mostNodes", kStatistics.mostNodes),
                      diagnostics::field("boxes", boxes_),
                      diagnostics::field("images", imagesDrawn_),
                      diagnostics::field("imagesRead", images_.read()),
                      diagnostics::field("imagesReady", images_.ready()),
                      diagnostics::field("shadows", shadows_),
                      diagnostics::field("fontsRead", fontsRead_),
                      diagnostics::field("texts", kStatistics.texts),
                      diagnostics::field("textsUnknown", kStatistics.textsUnknown),
                      diagnostics::field("glyphRuns", glyphRuns_),
                      diagnostics::field("glyphsLeftOut", glyphsLeftOut_),
                      diagnostics::field("presses", presses_),
                      diagnostics::field("focused", kStatistics.focused),
                      diagnostics::field("typed", kStatistics.typed),
                      diagnostics::field("submitted", kStatistics.submitted),
                      diagnostics::field("typedShown", kStatistics.typedShown),
                      diagnostics::field("navigated", kStatistics.navigated),
                      diagnostics::field("activated", kStatistics.activated),
                      diagnostics::field("stylesUnknown", kStatistics.stylesUnknown),
                      diagnostics::field("atlasRevisions",
                                         drawn_ != nullptr && drawn_->atlas != nullptr ? drawn_->atlas->revision : 0),
                      diagnostics::field("pressesMissed", missed_),
                      diagnostics::field("framesPointed", pointedFrames_),
                      diagnostics::field("ranged", kStatistics.ranged),
                      diagnostics::field("toggled", kStatistics.toggled),
                      diagnostics::field("kept", kStatistics.kept),
                      diagnostics::field("keptGiven", kStatistics.keptGiven),
                      diagnostics::field("keptWritten", keptWritten()),
                      diagnostics::field("restyled", kStatistics.restyled)});
    }

    /// Whether assistive technology reads the UI, said as it is known.
    void sayAccess() {
        const auto kOutcome = seat_->takeOutcome();
        if (!kOutcome.has_value() || (kOutcome->read && readSaid_ == true)) {
            return;
        }
        readSaid_ = kOutcome->read;
        if (!kOutcome->read) {
            emitter_.log(diagnostics::Severity::Info,
                         kInaccessible,
                         "assistive technology cannot read the UI",
                         {diagnostics::field("reason", kOutcome->reason)});
        } else {
            emitter_.log(diagnostics::Severity::Info, kAccessible, "assistive technology reads the UI", {});
        }
    }

    /// The host told where the caret of the field holding the keyboard is
    /// now, none while none holds it.
    void followCaret() {
        if (typing_ != nullptr) {
            ui_->keepClearOf(typing_->covered());
            typing_->focus(ui_->caret(), ui_->keyboard(), ui_->keyboardAsked());
        }
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == ui::kUiFrames.name) {
            return composition::provideAs<ui::UiFrames>(*this);
        }
        if (capability == world_kest::kUiQueries.name) {
            return composition::provideAs<world_kest::UiQueries>(*this);
        }
        if (capability == world_kest::kPresentationStarts.name) {
            return composition::provideAs<world_kest::PresentationStarts>(*this);
        }
        return {};
    }

    const ui::DrawList* drawn() const noexcept override {
        return drawn_;
    }

    void resize(std::uint32_t width, std::uint32_t height, bool panel) noexcept override {
        if (width != 0 && height != 0) {
            width_ = width;
            height_ = height;
            panel_ = panel;
        }
    }

    std::shared_ptr<const texture::Texture> image(std::uint64_t id) const override {
        return images_.texture(id, tick_);
    }

    // What the host lends of the pointer, where the mouse is now.
    std::int64_t hovered() const override {
        return pointing_ != nullptr ? pointing_->hovered().value_or(0) : 0;
    }

    // What a range holds now, the player's drags and presses in it.
    std::optional<float> valueOf(std::size_t player, std::int64_t press) const override {
        return ui_ != nullptr && !failed_ ? ui_->valueOf(player, press) : std::nullopt;
    }

    std::array<float, 2> fromViewOf(std::size_t player, const std::array<float, 2>& point) const override {
        return ui_ != nullptr ? ui_->fromView(player, point) : point;
    }

    std::array<float, 4> safeAreaOf(std::size_t player) const override {
        return ui_ != nullptr ? ui_->safeAreaOf(player) : std::array<float, 4>{};
    }

    // What the UI document starts a node component as.
    std::span<const std::byte> startOf(schema::ComponentTypeId component) const noexcept override {
        const auto kStart = std::ranges::find(starts_, component, &Start::component);
        return kStart == starts_.end() ? std::span<const std::byte>{} : std::as_bytes(std::span{&kStart->fields, 1});
    }

    // Another each time the document is edited while the game plays.
    std::uint64_t revision() const noexcept override {
        return startsRevision_;
    }

private:
    /// The styles read again every `ui.reload_every` iterations, and given
    /// to the UI where their text changed; a document that does not
    /// read, or that the tree does not take, is said once a change.
    void restyleIfEdited([[maybe_unused]] std::uint64_t iteration) {
#if RAWFRAME_FILE_SYSTEM
        if (reloadEvery_ == 0 || stylesPath_.empty() || iteration % reloadEvery_ != 0) {
            return;
        }
        std::optional<std::string> text = sourceText(stylesPath_);
        if (!text.has_value() || *text == stylesText_) {
            return;
        }
        stylesText_ = std::move(*text);
        auto styles = ui::readStyles(stylesText_);
        const result::Status kGiven =
            styles.has_value() ? ui_->restyle(*std::move(styles)) : result::Status{std::unexpected<result::Error> {
                std::move(styles).error()
            }};
        if (kGiven.has_value()) {
            emitter_.log(diagnostics::Severity::Info,
                         kRestyled,
                         "the game's styles changed: the UI is styled anew",
                         {diagnostics::field("path", stylesPath_.generic_string())});
        } else {
            emitter_.log(diagnostics::Severity::Warning,
                         kStylesUnread,
                         "the game's styles changed and could not be read: the UI is unstyled until they can",
                         {diagnostics::field("path", stylesPath_.generic_string()),
                          diagnostics::field("reason", document::reasonOf(kGiven.error()))});
        }
#endif
    }

    /// The UI document read again as the styles are: where its text
    /// changed, the nodes nested and given their words anew, and what the
    /// presentation components start as told presentation; a document that
    /// does not read, or that the game does not take, is said once a change
    /// and changes nothing.
    void rearrangeIfEdited([[maybe_unused]] std::uint64_t iteration) {
#if RAWFRAME_FILE_SYSTEM
        if (reloadEvery_ == 0 || documentPath_.empty() || iteration % reloadEvery_ != 0) {
            return;
        }
        std::optional<std::string> text = sourceText(documentPath_);
        if (!text.has_value() || *text == documentText_) {
            return;
        }
        documentText_ = std::move(*text);
        auto document = documentOf(files_->description(), *program_, documentText_);
        const result::Status kGiven = document.has_value() ? ui_->rearrange(std::move(document->parents),
                                                                            std::move(document->shows),
                                                                            std::move(document->safeAreas))
                                                           : result::Status{std::unexpected<result::Error> {
                                                                 std::move(document).error()
                                                             }};
        if (kGiven.has_value()) {
            starts_ = std::move(document->starts);
            ++startsRevision_;
            emitter_.log(diagnostics::Severity::Info,
                         kRearranged,
                         "the game's UI document changed: the UI is arranged anew",
                         {diagnostics::field("path", documentPath_.generic_string())});
        } else {
            emitter_.log(diagnostics::Severity::Warning,
                         kDocumentUnread,
                         "the game's UI document changed and could not be taken: the UI stays as it was",
                         {diagnostics::field("path", documentPath_.generic_string()),
                          diagnostics::field("reason", document::reasonOf(kGiven.error()))});
        }
#endif
    }

#if RAWFRAME_FILE_SYSTEM
    /// Whether one of the player's settings changed since this was last asked.
    bool changed() noexcept {
        const std::uint64_t kLocales = text_ != nullptr ? text_->revision() : localeAsked_;
        const bool kChanged = ui_->statistics().kept != keptAsked_ || kLocales != localeAsked_;
        keptAsked_ = ui_->statistics().kept;
        localeAsked_ = kLocales;
        return kChanged;
    }
#endif

    /// The player's settings as they hold now: those read, each the
    /// UI holds over them, and the language they chose.
    Kept keptNow() const {
        Kept now = held_;
        if (const auto kChosen = text_ != nullptr ? text_->choice(0) : std::nullopt; kChosen.has_value()) {
            now.locale = kChosen->text();
        }
        const std::span<const std::optional<float>> kKept = ui_->kept();
        for (std::size_t at = 0; at < keptNames_.size() && at < kKept.size(); ++at) {
            if (kKept[at].has_value()) {
                now.values[keptNames_[at]] = *kKept[at];
            }
        }
        return now;
    }

    /// The player's settings written as they change, one write at a
    /// time, the changes made while one is under way by the next.
    void keepSettings() {
#if RAWFRAME_FILE_SYSTEM
        if (keeper_ != nullptr && !keeper_->writing() && changed()) {
            keeper_->keep(keptNow(), io_, owner_);
        }
#endif
    }

    std::uint64_t keptWritten() const noexcept {
#if RAWFRAME_FILE_SYSTEM
        return keeper_ != nullptr ? keeper_->written() : 0;
#else
        return 0;
#endif
    }

    /// Fonts read since the last frame given to the UI; one that failed said
    /// once.
    void takeFonts() {
        if (fontSet_ == nullptr) {
            return;
        }
        fontSet_->update(tick_);
        for (WantedFont& wanted : fonts_) {
            if (wanted.done) {
                continue;
            }
            const assets::Readiness kReadiness = fontSet_->readiness(wanted.requester);
            std::optional<std::string> failure;
            if (kReadiness == assets::Readiness::Failed) {
                failure = std::string{fontSet_->failure(wanted.requester)->description()};
            } else if (kReadiness == assets::Readiness::Ready) {
                const std::optional<assets::AssetHandle> kHandle = fontSet_->handle(wanted.requester);
                auto bytes = kHandle.has_value()
                                 ? assets::Assets<std::vector<std::byte>>{*fontSet_}.share(*kHandle, tick_)
                                 : std::unexpected<result::Error>{result::fail(result::ErrorClass::NotFound,
                                                                               kWorldUiDomain,
                                                                               code(WorldUiError::BadNodes),
                                                                               "a font read has no handle")
                                                                      .error()};
                if (!bytes.has_value()) {
                    failure = std::string{bytes.error().description()};
                } else if (const result::Status kAdded = ui_->addFont(wanted.id, **bytes); !kAdded.has_value()) {
                    failure = std::string{kAdded.error().description()};
                } else {
                    ++fontsRead_;
                }
            } else {
                continue;
            }
            wanted.done = true;
            if (failure.has_value()) {
                emitter_.log(diagnostics::Severity::Warning,
                             kFontUnread,
                             "a font the game names could not be read: its text shows in another",
                             {diagnostics::field("font", graph::nodeIdText(wanted.id)),
                              diagnostics::field("reason", std::move(*failure))});
            }
        }
    }

    world_replication::ClientWorlds* clients_ = nullptr;
    view::PlayerViews* views_ = nullptr;
    view::UiPointing* pointing_ = nullptr;
    /// The game's text, and its locale's revision the words were last
    /// given in.
    const world_localization::GameText* text_ = nullptr;
    std::uint64_t reworded_ = 0;
    /// The labels already said to be unformatted.
    std::vector<std::uint64_t> unformatted_;
    view::UiTyping* typing_ = nullptr;
    view::UiNavigation* navigation_ = nullptr;
    /// Where the window's UI is read for assistive technology, and
    /// the press code of a node a screen reader pressed, not yet taken by
    /// the players' input.
    ui::AccessSeat* seat_ = nullptr;
    /// The UI's zoom as the seat was last told it.
    float zoom_ = 1;
    /// Whether assistive technology reads the UI, as last said.
    std::optional<bool> readSaid_;
    std::optional<std::int64_t> spoken_;
    std::unique_ptr<WorldUi> ui_;
    std::vector<world_kest::GameRegion> regions_;
    std::optional<world_kest::GameAspect> aspect_;
    std::vector<UiView> laidOut_;
    const ui::DrawList* drawn_ = nullptr;
    std::uint32_t width_ = 1280;
    std::uint32_t height_ = 720;
    /// Laid out on a headset's panel, and what it drew with where a
    /// hand points on it.
    bool panel_ = false;
    ui::DrawList cursored_;
    std::uint64_t boxes_ = 0;
    std::uint64_t imagesDrawn_ = 0;
    std::uint64_t shadows_ = 0;
    game_textures::AskedTextures images_{std::nullopt, {}, 0};
    std::unique_ptr<assets::AssetSet> fontSet_;
    std::vector<WantedFont> fonts_;
    std::vector<Start> starts_;
    std::uint64_t startsRevision_ = 0;
    std::uint64_t fontsRead_ = 0;
    std::uint64_t glyphRuns_ = 0;
    std::uint64_t glyphsLeftOut_ = 0;
    /// Presses the UI took.
    std::uint64_t presses_ = 0;
    /// Presses on no node: a player's, or a pointer's offered where the UI
    /// is not.
    std::uint64_t missed_ = 0;
    /// Frames drawn with a hand's cursor on a headset's panel.
    std::uint64_t pointedFrames_ = 0;
    std::uint64_t tick_ = 0;
    /// The most nodes navigation has reached.
    std::size_t mostReachable_ = 0;
    /// The fields' texts submitted, told as each is.
    std::uint64_t submittedTold_ = 0;
    bool failed_ = false;
    /// The player's settings: their file, its values as read, the
    /// node components' names in order, and the changes asked written.
#if RAWFRAME_FILE_SYSTEM
    /// The styles' file and its text as last read, and how often it is read
    /// again; nought never.
    std::uint64_t reloadEvery_ = 0;
    std::filesystem::path stylesPath_;
    std::string stylesText_;
    /// The UI document's file and its text as last read, and what reads it.
    std::filesystem::path documentPath_;
    std::string documentText_;
    const world_kest::GameFiles* files_ = nullptr;
    std::shared_ptr<const kest::Program> program_;
    std::unique_ptr<Keeper> keeper_;
    execution::Executor* io_ = nullptr;
    execution::OwnerId owner_{};
    std::uint64_t keptAsked_ = 0;
    std::uint64_t localeAsked_ = 0;
#endif
    Kept held_;
    std::vector<std::string> keptNames_;
    std::optional<std::string> unkept_;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<UiParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_ui.ui",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        // Images are decoded, and fonts copied, on the CPU executor, and
        // the player's settings written on the blocking-I/O one;
        // stopping writes the last of them, flushed to the disk, and says
        // what was drawn.
        .executor = {.cpu = true, .blockingIo = true, .quota = {.maximumPendingTasks = 64}},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(100)},
        .observabilityIdentity = "world_ui.ui",
        .budgetOwner = "ui",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::PresentationExtract),
    });
    registerCursor(registrar);
}

} // namespace rawframe::world_ui
