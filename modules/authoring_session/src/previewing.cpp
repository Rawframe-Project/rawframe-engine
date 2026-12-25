#include "previewing.h"

#include "rawframe/authoring/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world_tooling/window_input.h"
#include "replies.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace rawframe::authoring_session {

namespace {

using document::Value;

result::Error failure(authoring::AuthoringError error, result::ErrorClass kind, std::string_view why) {
    return result::fail(kind, authoring::kAuthoringDomain, code(error), why).error();
}

/// A point of three numbers, as the tooling endpoint writes one.
std::optional<std::array<double, 3>> pointOf(const Value* point) {
    if (point == nullptr || point->kind() != Value::Kind::Array || point->items().size() != 3) {
        return std::nullopt;
    }
    std::array<double, 3> at{};
    for (std::size_t each = 0; each < 3; ++each) {
        const std::optional<double> kNumber = point->items()[each].real();
        if (!kNumber.has_value() || !std::isfinite(*kNumber)) {
            return std::nullopt;
        }
        at[each] = *kNumber;
    }
    return at;
}

/// The tool a mark's record names, by its place in `kMarkTools`.
view::GizmoTool toolOf(const authoring::SessionRecord& record) noexcept {
    return view::gizmoToolNamed(authoring::kMarkTools.at(record.tool % authoring::kMarkTools.size()))
        .value_or(view::GizmoTool::None);
}

} // namespace

std::unique_ptr<ToolingLink>
Preview::opened(const authoring::PreviewTarget& target, bool server, std::string& said) const {
    if (!opener_) {
        return nullptr;
    }
    std::unique_ptr<ToolingLink> link = opener_(target, server, said);
    if (link == nullptr && said.empty()) {
        return nullptr;
    }
    return link;
}

result::Status Preview::open(const authoring::SessionRecord& record) {
    letGo();
    if (!record.preview.has_value()) {
        return {};
    }
    std::string said;
    preview_ = opened(*record.preview, false, said);
    if (preview_ == nullptr && said.empty()) {
        // A preview is a client on this machine: its token never leaves
        // it for an endpoint a record names.
        const std::optional<std::string> kEndpoint = loopbackEndpoint(record.preview->endpoint);
        if (!kEndpoint.has_value()) {
            return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                           result::ErrorClass::PermissionDenied,
                                           "a preview's endpoint is a loopback address literal")
                                       .withContext("endpoint", record.preview->endpoint)};
        }
        preview_ =
            ToolingLink::open(*kEndpoint, record.preview->pinFile.c_str(), record.preview->tokenFile.c_str(), said);
    }
    if (preview_ == nullptr) {
        return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                       result::ErrorClass::Unavailable,
                                       "the preview's endpoint could not be reached or did not welcome")
                                   .withContext("said", said)};
    }
    const auto kWelcome = rawframe::document::parse(said);
    const Value* kAnswer = kWelcome.has_value() ? kWelcome->find("answer") : nullptr;
    const Value* kGrants = kAnswer != nullptr ? kAnswer->find("grants") : nullptr;
    const bool kViewGranted = kGrants != nullptr && kGrants->kind() == Value::Kind::Array &&
                              std::ranges::any_of(kGrants->items(), [](const Value& each) {
                                  return each.kind() == Value::Kind::String && *each.text() == "view";
                              });
    if (!kViewGranted) {
        preview_.reset();
        return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                       result::ErrorClass::PermissionDenied,
                                       "the preview's endpoint does not grant view")};
    }
    // The server the game plays on, for picking: a loopback
    // client too, granting inspect.
    if (record.preview->serverEndpoint.has_value()) {
        std::string welcomed;
        server_ = opened(*record.preview, true, welcomed);
        if (server_ == nullptr && welcomed.empty()) {
            const std::optional<std::string> kServer = loopbackEndpoint(*record.preview->serverEndpoint);
            server_ =
                kServer.has_value()
                    ? ToolingLink::open(
                          *kServer, record.preview->serverPinFile->c_str(), record.preview->tokenFile.c_str(), welcomed)
                    : nullptr;
        }
        if (server_ == nullptr || welcomed.find("\"inspect\"") == std::string::npos) {
            letGo();
            return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                           result::ErrorClass::Unavailable,
                                           "the previewed game's server could not be reached, or does not "
                                           "grant inspect")
                                       .withContext("said", welcomed)};
        }
    }
    scene_ = record.scene;
    observe_ = record.preview->observe;
    previewed_ = std::nullopt;
    told_ = false;
    pathsTold_.reset();
    clicks_ = 0;
    pressed_.reset();
    return {};
}

void Preview::letGo() {
    if (preview_ != nullptr) {
        (void)preview_->tellLast(R"({"kind":"tooling.look","id":0,"view":null})");
    }
    preview_.reset();
    server_.reset();
    scene_.clear();
    // A preview to come counts its wheel and drags afresh, and is
    // asked afresh.
    motionRead_ = {};
    clickedHeard_.reset();
    clickedAsked_ = false;
    inputsWaiting_ = 0;
    inputTaken_ = false;
    inputRefusal_.clear();
}

/// Hands the preview the scene's view where it previews that scene and
/// the view changed since it was last told; whether the preview is
/// live. A preview that does not answer is let go.
bool Preview::forward(const std::string& name,
                      const std::optional<authoring::SceneView>& view,
                      std::vector<std::vector<std::array<double, 3>>> paths) {
    if (preview_ == nullptr || name != scene_) {
        return false;
    }
    if (!observe_ && (!pathsTold_.has_value() || *pathsTold_ != paths)) {
        Value listed = Value::array();
        for (const std::vector<std::array<double, 3>>& kPath : paths) {
            Value points = Value::array();
            for (const std::array<double, 3>& kPoint : kPath) {
                Value numbers = Value::array();
                for (const double kEach : kPoint) {
                    numbers.push(Value::real(kEach));
                }
                points.push(std::move(numbers));
            }
            listed.push(std::move(points));
        }
        Value asked = Value::object();
        asked.add("kind", Value::string("tooling.paths"));
        asked.add("id", Value::integer(0));
        asked.add("paths", std::move(listed));
        if (!preview_->ask(rawframe::document::writeCompact(asked)).has_value()) {
            preview_.reset();
            scene_.clear();
            return false;
        }
        pathsTold_ = std::move(paths);
    }
    // Observed, the game keeps its own camera.
    const std::optional<authoring::SceneView> kView = observe_ ? std::nullopt : view;
    if (told_ && kView == previewed_) {
        return true;
    }
    Value look = Value::object();
    look.add("kind", Value::string("tooling.look"));
    look.add("id", Value::integer(static_cast<std::int64_t>(++looks_)));
    look.add("view", viewValue(kView));
    // The views beside it, from the top, the front, and the side of its
    // target, as far as its eye is.
    if (views_ > 1 && kView.has_value()) {
        Value others = Value::array();
        for (const authoring::SceneView& kOther : othersOf(*kView, views_)) {
            others.push(viewValue(kOther));
        }
        look.add("others", std::move(others));
    }
    const auto kReply = preview_->ask(rawframe::document::writeCompact(look));
    std::int64_t split = 0;
    const bool kAnswered = kReply.has_value() && [&kReply, &split] {
        const auto kParsed = rawframe::document::parse(*kReply);
        const Value* answer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
        const Value* kSplit = answer != nullptr ? answer->find("split") : nullptr;
        split = kSplit != nullptr ? kSplit->integer().value_or(0) : 0;
        return answer != nullptr;
    }();
    splitShown_ = split;
    if (!kAnswered) {
        preview_.reset();
        scene_.clear();
        return false;
    }
    previewed_ = kView;
    told_ = true;
    return true;
}

result::Result<Value> Preview::picked(const authoring::SessionRecord& record, authoring::AuthoredScene* previewed) {
    if (preview_ == nullptr || server_ == nullptr || record.scene != scene_ || observe_) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::FailedPrecondition,
                                       "picking needs the scene previewed, with its game's server")
                                   .withContext("scene", record.scene)};
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.picked"));
    // The newest answer heard, the next asked: never waited for. Asked
    // before it is heard, so a preview in this process, which answers at
    // once, is read as it is now and a drag follows the pointer in the
    // frame it moved.
    hear();
    if (!clickedAsked_ && preview_->send(R"({"kind":"tooling.clicked","id":"clicked"})")) {
        clickedAsked_ = true;
    }
    hear();
    const std::optional<Value> kHeard = std::exchange(clickedHeard_, std::nullopt);
    const Value* kAnswer = kHeard.has_value() ? &*kHeard : nullptr;
    const Value* kCount = kAnswer != nullptr ? kAnswer->find("count") : nullptr;
    const std::int64_t kClicks = kCount != nullptr ? kCount->integer().value_or(0) : 0;
    Value scene;
    Value source;
    // Where the ray met what it picked, where an extension's mode runs.
    Value hit;
    // A new press shows nothing of the drag before it.
    if (kClicks > clicks_) {
        lastDragging_ = Value{};
    }
    if (kClicks > clicks_ && kAnswer->find("origin") != nullptr && kAnswer->find("toward") != nullptr) {
        pressed_ = grabbed(kClicks, *kAnswer, previewed);
        if (const auto kToward = pointOf(kAnswer->find("toward")); kToward.has_value()) {
            const Value* kModifiers = kAnswer->find("modifiers");
            boxFrom_ = BoxFrom{.count = kClicks,
                               .toward = *kToward,
                               .modifiers = kModifiers != nullptr ? kModifiers->integer().value_or(0) : 0};
        }
    }
    if (pressed_.has_value() && pressed_->count == kClicks && pressed_->handle.has_value()) {
        // A handle of the mark, its chosen entity's: the server
        // is not asked what the ray meets.
        scene = Value::string(pressed_->scene);
        source = Value::string(pressed_->source);
    } else if (kClicks > clicks_ && kAnswer->find("origin") != nullptr && kAnswer->find("toward") != nullptr) {
        pressed_.reset();
        Value pick = Value::object();
        pick.add("kind", Value::string("tooling.pick"));
        pick.add("id", Value::integer(0));
        pick.add("origin", *kAnswer->find("origin"));
        pick.add("toward", *kAnswer->find("toward"));
        const auto kPicked = server_->ask(rawframe::document::writeCompact(pick));
        const auto kRead = rawframe::document::parse(kPicked.value_or(std::string{}));
        const Value* kHit = kRead.has_value() ? kRead->find("answer") : nullptr;
        if (kHit != nullptr && kHit->find("scene") != nullptr && kHit->find("source") != nullptr) {
            scene = *kHit->find("scene");
            source = *kHit->find("source");
            const auto kPoint = pointOf(kHit->find("point"));
            if (kPoint.has_value()) {
                hit = Value::array();
                for (const double kAxis : *kPoint) {
                    hit.push(Value::real(kAxis));
                }
            }
            const auto kToward = pointOf(kAnswer->find("toward"));
            const Value* kModifiers = kAnswer->find("modifiers");
            if (kPoint.has_value() && kToward.has_value() && scene.text() != nullptr && source.text() != nullptr) {
                pressed_ = Pressed{.count = kClicks,
                                   .scene = *scene.text(),
                                   .source = *source.text(),
                                   .point = *kPoint,
                                   .toward = *kToward,
                                   .modifiers = kModifiers != nullptr ? kModifiers->integer().value_or(0) : 0};
            }
        }
    }
    // Whether the newest press met something, a handle or an entity, now
    // its pick is known.
    if (boxFrom_.has_value() && boxFrom_->count == kClicks && kClicks > clicks_) {
        boxFrom_->met = !source.isNull();
    }
    clicks_ = std::max(clicks_, kClicks);
    // A press that ended with no place it was let go moves nothing and
    // draws no box, however the pointer moves after it.
    const Value* kEnded = kAnswer != nullptr ? kAnswer->find("calledOff") : nullptr;
    const std::int64_t kCalledOff = kEnded != nullptr ? kEnded->integer().value_or(0) : 0;
    if (kCalledOff != 0 && kCalledOff == clicks_) {
        pressed_.reset();
        boxFrom_.reset();
        lastDragging_ = Value{};
    }
    made.add("calledOff", kCalledOff != 0 ? Value::integer(kCalledOff) : Value{});
    // Null with no answer heard: not a press let go, only none told yet.
    made.add("clicks", kAnswer != nullptr ? Value::integer(kClicks) : Value{});
    made.add("scene", std::move(scene));
    made.add("source", std::move(source));
    made.add("point", std::move(hit));
    // The press that met an authored entity, let go elsewhere: how far
    // its point moved across the level plane through it; with
    // Shift, up or down the upright plane through it facing the eye,
    // and with Control, the turn about the entity, from where it was
    // pressed to where it was let go on the level plane.
    const Value* kReleased = kAnswer != nullptr ? kAnswer->find("released") : nullptr;
    const std::int64_t kRelease = kReleased != nullptr ? kReleased->integer().value_or(0) : 0;
    Value moved;
    // While it is held, where it would move to were it let go where the
    // pointer is, so a drag is shown as it goes.
    Value dragging;
    if (pressed_.has_value() && kRelease != pressed_->count && kAnswer != nullptr) {
        dragging = movedTo(pointOf(kAnswer->find("pointOrigin")), pointOf(kAnswer->find("pointToward")));
        if (!dragging.isNull()) {
            lastDragging_ = dragging;
        }
    }
    if (pressed_.has_value() && kRelease == pressed_->count) {
        moved = movedTo(pointOf(kAnswer->find("releaseOrigin")), pointOf(kAnswer->find("releaseToward")));
        // Let go where its ray meets no plane, past the horizon or along
        // it: it moved as far as it was last shown, never back to where
        // it began.
        if (moved.isNull()) {
            moved = std::move(lastDragging_);
        }
        lastDragging_ = Value{};
        pressed_.reset();
    }
    made.add("moved", std::move(moved));
    made.add("dragging", std::move(dragging));
    // The press let go: the ways its ray went where it went down and where
    // it came up, the corners of a box a tool may choose by.
    Value box;
    if (const auto kTo = pointOf(kAnswer != nullptr ? kAnswer->find("releaseToward") : nullptr);
        boxFrom_.has_value() && kRelease == boxFrom_->count && kTo.has_value()) {
        box = Value::object();
        for (const auto& [kName, kWay] : {std::pair{"from", boxFrom_->toward}, std::pair{"to", *kTo}}) {
            Value numbers = Value::array();
            for (const double kEach : kWay) {
                numbers.push(Value::real(kEach));
            }
            box.add(kName, std::move(numbers));
        }
        box.add("met", Value::boolean(boxFrom_->met));
        box.add("modifiers", Value::integer(boxFrom_->modifiers));
        boxFrom_.reset();
    }
    made.add("box", std::move(box));
    if (kAnswer != nullptr) {
        lightUnder(*kAnswer);
    }
    // The mark's part the pointer has lit, if any, as this answer lit it.
    made.add("lit", lit_ == view::GizmoPart::None ? Value{} : Value::string(std::string{view::gizmoPartName(lit_)}));
    made.add("viewed", kAnswer != nullptr ? viewMovedBy(*kAnswer, previewed) : Value{});
    return made;
}

void Preview::hear() {
    if (preview_ == nullptr) {
        return;
    }
    for (const std::string& kLine : preview_->heard()) {
        const auto kParsed = rawframe::document::parse(kLine);
        const Value* kId = kParsed.has_value() ? kParsed->find("id") : nullptr;
        const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
        const std::string_view kFor = kId != nullptr && kId->text() != nullptr ? *kId->text() : std::string_view{};
        if (kFor == "clicked") {
            clickedAsked_ = false;
            if (kAnswer != nullptr) {
                clickedHeard_ = *kAnswer;
            }
        } else if (kFor == "input") {
            inputsWaiting_ -= inputsWaiting_ > 0 ? 1 : 0;
            const Value* kTaken = kAnswer != nullptr ? kAnswer->find("taken") : nullptr;
            inputTaken_ = kTaken != nullptr && kTaken->truth().value_or(false);
            const Value* kError = kParsed->find("error");
            const Value* kWhy = kError != nullptr ? kError->find("message") : nullptr;
            inputRefusal_ = kWhy != nullptr && kWhy->text() != nullptr ? *kWhy->text() : std::string{};
        }
    }
}

/// The scene's view moved by the preview's wheel and right drags since
/// they were last read, told the preview as any view is: the
/// view, or null where nothing moved.
Value Preview::viewMovedBy(const Value& clicked, authoring::AuthoredScene* previewed) {
    // Flown where it is drawn: where it is now is the scene's view,
    // which it already looks through, so it is not told back.
    if (const Value* kFlown = clicked.find("flown"); kFlown != nullptr && previewed != nullptr) {
        const Value* kCount = kFlown->find("count");
        const std::int64_t kFlights = kCount != nullptr ? kCount->integer().value_or(0) : 0;
        const auto kEye = pointOf(kFlown->find("eye"));
        const auto kTarget = pointOf(kFlown->find("target"));
        if (kFlights != flightsRead_ && kEye.has_value() && kTarget.has_value()) {
            flightsRead_ = kFlights;
            motionRead_ = motionOf(clicked);
            const authoring::SceneView kFlownView{.eye = *kEye,
                                                  .target = *kTarget,
                                                  .fieldOfView =
                                                      previewed->view().value_or(authoring::SceneView{}).fieldOfView};
            if (!previewed->setView(kFlownView).has_value()) {
                return Value{};
            }
            previewed_ = previewed->view();
            return viewOf(*previewed);
        }
    }
    const ViewMotion kNow = motionOf(clicked);
    const ViewMotion kChange = motionSince(kNow, motionRead_);
    motionRead_ = kNow;
    if (kChange == ViewMotion{} || previewed == nullptr) {
        return Value{};
    }
    const authoring::SceneView kWas = previewed->view().value_or(authoring::SceneView{});
    if (!previewed->setView(movedBy(kWas, kChange)).has_value()) {
        return Value{};
    }
    forward(scene_, previewed->view(), pathsTold_.value_or(std::vector<std::vector<std::array<double, 3>>>{}));
    return viewOf(*previewed);
}

/// Has the preview draw lit the handle of its mark the pointer is over,
/// as a press there would grab it, while no press is held.
void Preview::lightUnder(const Value& clicked) {
    if (preview_ == nullptr || !mark_.has_value() || pressed_.has_value()) {
        return;
    }
    const auto kOrigin = pointOf(clicked.find("pointOrigin"));
    const auto kToward = pointOf(clicked.find("pointToward"));
    const view::GizmoPart kPart = kOrigin.has_value() && kToward.has_value()
                                      ? partUnder(*mark_, tool_, seenIn(clicked), *kOrigin, *kToward)
                                      : view::GizmoPart::None;
    if (kPart != lit_ && preview_->ask(rawframe::document::writeCompact(markRecord(mark_, tool_, kPart))).has_value()) {
        lit_ = kPart;
    }
}

/// The view the preview made its rays in, as it tells it with them; the
/// previewed view where it does not.
Seen Preview::seenIn(const Value& clicked) const noexcept {
    const auto kEye = pointOf(clicked.find("eye"));
    const Value* kField = clicked.find("fieldOfView");
    const std::optional<double> kDegrees = kField != nullptr ? kField->real() : std::nullopt;
    if (kEye.has_value() && kDegrees.has_value() && std::isfinite(*kDegrees)) {
        return Seen{.eye = *kEye, .fieldOfView = *kDegrees};
    }
    return previewed_.has_value() ? Seen{.eye = previewed_->eye, .fieldOfView = previewed_->fieldOfView} : Seen{};
}

/// The press numbered `count` grabbing a handle of the preview's mark,
/// if it does: the entity's the mark was said to stand for, or the scene's
/// first chosen, in the order of their ids.
std::optional<Preview::Pressed>
Preview::grabbed(std::int64_t count, const Value& clicked, const authoring::AuthoredScene* previewed) const {
    const auto kOrigin = pointOf(clicked.find("origin"));
    const auto kToward = pointOf(clicked.find("toward"));
    if (!mark_.has_value() || !kOrigin.has_value() || !kToward.has_value() || previewed == nullptr ||
        previewed->selection().empty()) {
        return std::nullopt;
    }
    const std::optional<Handle> kHandle = grabbedHandle(*mark_, tool_, seenIn(clicked), *kOrigin, *kToward);
    if (!kHandle.has_value()) {
        return std::nullopt;
    }
    const auto kSource =
        rawframe::schema::formatStableIdText(markSource_.has_value() ? *markSource_ : previewed->selection().front());
    return Pressed{.count = count,
                   .scene = scene_,
                   .source = std::string{kSource.data(), kSource.size()},
                   .point = *mark_,
                   .toward = *kToward,
                   .handle = kHandle,
                   .mark = *mark_};
}

/// Where the press held would move what it met were it let go along a
/// ray: a handle along its line or about its
/// ring; else across the level plane through what it met, up the upright
/// one facing the eye with Shift, or about it with Control. Null where the
/// ray meets no plane.
Value Preview::movedTo(const std::optional<Point>& origin, const std::optional<Point>& toward) const {
    if (!pressed_.has_value() || !origin.has_value() || !toward.has_value()) {
        return Value{};
    }
    if (pressed_->handle.has_value()) {
        return movedRecord(pressed_->scene, pressed_->source, *pressed_->handle, *origin, *toward);
    }
    Value moved;
    constexpr std::int64_t kShift = 1;
    constexpr std::int64_t kControl = 2;
    const bool kHeight = (pressed_->modifiers & kShift) != 0;
    const bool kTurn = !kHeight && (pressed_->modifiers & kControl) != 0;
    const std::array<double, 3>& kAt = pressed_->point;
    // The plane: level, or upright facing the eye along the press.
    std::array<double, 3> normal{0, 1, 0};
    if (kHeight) {
        const double kAcross =
            std::sqrt((pressed_->toward[0] * pressed_->toward[0]) + (pressed_->toward[2] * pressed_->toward[2]));
        normal = kAcross > 1e-9 ? std::array<double, 3>{pressed_->toward[0] / kAcross, 0, pressed_->toward[2] / kAcross}
                                : std::array<double, 3>{0, 0, 0};
    }
    const auto kDot = [](const std::array<double, 3>& a, const std::array<double, 3>& b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const double kFacing = kDot(*toward, normal);
    if (std::abs(kFacing) > 1e-9) {
        const double kAlong = (kDot(kAt, normal) - kDot(*origin, normal)) / kFacing;
        if (kAlong > 0 && kAlong <= 1) {
            const std::array<double, 3> kMet{(*origin)[0] + kAlong * (*toward)[0],
                                             (*origin)[1] + kAlong * (*toward)[1],
                                             (*origin)[2] + kAlong * (*toward)[2]};
            const auto kPoint = [](const std::array<double, 3>& point) {
                Value numbers = Value::array();
                for (const double kEach : point) {
                    numbers.push(Value::real(kEach));
                }
                return numbers;
            };
            moved = Value::object();
            moved.add("scene", Value::string(pressed_->scene));
            moved.add("source", Value::string(pressed_->source));
            moved.add("how", Value::string(kHeight ? "height" : (kTurn ? "turn" : "move")));
            moved.add("by",
                      kPoint(kHeight ? std::array<double, 3>{0, kMet[1] - kAt[1], 0}
                                     : std::array<double, 3>{kMet[0] - kAt[0], 0, kMet[2] - kAt[2]}));
            if (kTurn) {
                moved.add("from", kPoint(kAt));
                moved.add("to", kPoint(kMet));
            }
        }
    }
    return moved;
}

/// Has the scene's preview mark a point, or none: where the
/// author chose something. Whether the preview shows it.
bool Preview::outline(std::string_view scene, const Value& outlines) {
    if (preview_ == nullptr || scene != scene_ || observe_) {
        return false;
    }
    Value asked = Value::object();
    asked.add("kind", Value::string("tooling.outlines"));
    asked.add("id", Value::integer(0));
    asked.add("outlines", outlines);
    const auto kParsed = rawframe::document::parse(preview_->ask(rawframe::document::writeCompact(asked)).value_or(""));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    const Value* kDrawn = kAnswer != nullptr ? kAnswer->find("drawn") : nullptr;
    return kDrawn != nullptr && kDrawn->truth().value_or(false);
}

Value Preview::marked(const authoring::SessionRecord& record) {
    bool shown = false;
    bool held = false;
    if (preview_ != nullptr && record.scene == scene_ && !observe_) {
        // A drag's mark keeps the part it grabbed lit.
        const view::GizmoPart kLit = record.held.has_value() ? lit_ : view::GizmoPart::None;
        const auto kReply =
            preview_->ask(rawframe::document::writeCompact(markRecord(record.mark, toolOf(record), kLit)));
        const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
        const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
        const Value* kMarked = kAnswer != nullptr ? kAnswer->find("marked") : nullptr;
        shown = kMarked != nullptr && kMarked->truth().value_or(false);
        held = tellHeld(record);
    }
    // A drag's mark moves with what it holds, its part kept lit. The press
    // holds the mark it grabbed, so its handles move from there; the mark
    // here is where the next hover and press find it, which is where the
    // drag draws it, not where it began, and it stands for what it holds:
    // a drag may hold another entity than the one it stood on.
    if (record.held.has_value()) {
        if (preview_ != nullptr && record.scene == scene_ && record.mark.has_value()) {
            mark_ = record.mark;
            markSource_ = record.held;
        }
        Value made = Value::object();
        made.add("kind", Value::string("authoring.marked"));
        made.add("marked", Value::boolean(shown));
        made.add("held", Value::boolean(held));
        return made;
    }
    // Kept for its handles while the scene is previewed, whether
    // or not a preview slow to answer said it shows it: the author's
    // choice stands.
    if (preview_ != nullptr && record.scene == scene_) {
        mark_ = record.mark;
        markSource_ = record.markSource;
        tool_ = toolOf(record);
        // Marked afresh, nothing lit.
        lit_ = view::GizmoPart::None;
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.marked"));
    made.add("marked", Value::boolean(shown));
    return made;
}

/// Tells the preview the entity a drag holds where the mark is, or to
/// let go of the one it held; whether it draws one held.
bool Preview::tellHeld(const authoring::SessionRecord& record) {
    if (!record.held.has_value() && !(record.letGo && holding_)) {
        return false;
    }
    Value asked = Value::object();
    asked.add("kind", Value::string("tooling.hold"));
    asked.add("id", Value::integer(0));
    if (record.held.has_value() && record.mark.has_value()) {
        const auto kSource = rawframe::schema::formatStableIdText(*record.held);
        asked.add("scene", Value::string(scene_));
        asked.add("source", Value::string(std::string{kSource.data(), kSource.size()}));
        Value at = Value::array();
        for (const double kEach : *record.mark) {
            at.push(Value::real(kEach));
        }
        asked.add("at", std::move(at));
        Value turn = Value::array();
        for (const double kEach : record.heldTurn) {
            turn.push(Value::real(kEach));
        }
        asked.add("turn", std::move(turn));
    } else {
        asked.add("source", Value{});
    }
    const auto kParsed = rawframe::document::parse(preview_->ask(rawframe::document::writeCompact(asked)).value_or(""));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    const Value* kHeld = kAnswer != nullptr ? kAnswer->find("held") : nullptr;
    const bool kDrawn = kHeld != nullptr && kHeld->truth().value_or(false);
    holding_ = record.held.has_value() && kDrawn;
    return kDrawn;
}

result::Result<Value> Preview::inputted(const authoring::SessionRecord& record) {
    // Read whole before anything is handed on: hostile input, refused whole.
    const std::optional<std::vector<world_tooling::WindowInput>> kEvents = world_tooling::windowInputsOf(record.events);
    if (!kEvents.has_value()) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::InvalidArgument,
                                       "events are at most 64 input events that read")};
    }
    // Sent without waiting for the preview's next frame; taken as
    // the last it answered was. A preview past kMostInputsWaiting
    // unanswered has stopped taking any.
    hear();
    if (preview_ != nullptr && record.scene == scene_ && !kEvents->empty() && inputsWaiting_ < kMostInputsWaiting) {
        Value asked = Value::object();
        asked.add("kind", Value::string("tooling.input"));
        asked.add("id", Value::string("input"));
        asked.add("events", world_tooling::windowInputsValue(*kEvents));
        if (preview_->send(rawframe::document::writeCompact(asked))) {
            ++inputsWaiting_;
        }
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.preview_inputted"));
    made.add("taken", Value::boolean(inputTaken_));
    if (!inputRefusal_.empty()) {
        made.add("refused", Value::string(inputRefusal_));
    }
    return made;
}

Value Preview::hid(const authoring::SessionRecord& record) {
    bool hidden = false;
    if (preview_ != nullptr && record.scene == scene_ && !observe_) {
        Value asked = Value::object();
        asked.add("kind", Value::string("tooling.hide"));
        asked.add("id", Value::integer(0));
        Value layers = Value::array();
        for (const std::uint32_t kLayer : record.layers) {
            layers.push(Value::integer(kLayer));
        }
        asked.add("layers", std::move(layers));
        const auto kReply = preview_->ask(rawframe::document::writeCompact(asked));
        const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
        const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
        const Value* kHidden = kAnswer != nullptr ? kAnswer->find("hidden") : nullptr;
        hidden = kHidden != nullptr && kHidden->truth().value_or(false);
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.layers_hidden"));
    made.add("hidden", Value::boolean(hidden));
    return made;
}

result::Result<Value> Preview::ran(const authoring::SessionRecord& record) {
    if (server_ == nullptr || record.scene != scene_) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::FailedPrecondition,
                                       "pausing and stepping need the scene previewed, with its game's server")
                                   .withContext("scene", record.scene)};
    }
    Value asked = Value::object();
    const bool kStep = record.verb == authoring::SessionVerb::Step;
    asked.add("kind", Value::string(kStep ? "tooling.step" : "tooling.run"));
    asked.add("id", Value::integer(0));
    if (kStep) {
        asked.add("ticks", Value::integer(record.ticks));
    } else if (record.paused.has_value()) {
        asked.add("paused", Value::boolean(*record.paused));
    }
    const auto kReply = server_->ask(rawframe::document::writeCompact(asked));
    const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    if (kAnswer == nullptr) {
        const Value* kError = kParsed.has_value() ? kParsed->find("error") : nullptr;
        const Value* kMessage = kError != nullptr ? kError->find("message") : nullptr;
        return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                       result::ErrorClass::FailedPrecondition,
                                       kMessage != nullptr && kMessage->text() != nullptr
                                           ? *kMessage->text()
                                           : "the game's server did not answer")};
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.ran"));
    for (const char* kMember : {"paused", "tick", "stepsLeft"}) {
        const Value* kRead = kAnswer->find(kMember);
        made.add(kMember, kRead != nullptr ? *kRead : Value{});
    }
    return made;
}

result::Result<Value> Preview::cast(const authoring::SessionRecord& record) {
    if (server_ == nullptr || record.scene != scene_) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::FailedPrecondition,
                                       "a cast needs the scene previewed, with its game's server")
                                   .withContext("scene", record.scene)};
    }
    Value pick = Value::object();
    pick.add("kind", Value::string("tooling.pick"));
    pick.add("id", Value::integer(0));
    for (const auto& [kName, kWay] : {std::pair{"origin", record.origin}, std::pair{"toward", record.toward}}) {
        Value numbers = Value::array();
        for (const double kAxis : kWay) {
            numbers.push(Value::real(kAxis));
        }
        pick.add(kName, std::move(numbers));
    }
    const auto kReply = server_->ask(rawframe::document::writeCompact(pick));
    const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    if (kAnswer == nullptr || kAnswer->kind() != Value::Kind::Object) {
        const Value* kError = kParsed.has_value() ? kParsed->find("error") : nullptr;
        const Value* kMessage = kError != nullptr ? kError->find("message") : nullptr;
        return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                       result::ErrorClass::FailedPrecondition,
                                       kMessage != nullptr && kMessage->text() != nullptr
                                           ? *kMessage->text()
                                           : "the game's server did not answer")};
    }
    // What it met, if anything: nothing met is every member null.
    Value made = Value::object();
    made.add("kind", Value::string("authoring.cast"));
    for (const char* kMember : {"point", "scene", "source"}) {
        const Value* kRead = kAnswer->find(kMember);
        made.add(kMember, kRead != nullptr ? *kRead : Value{});
    }
    return made;
}

result::Result<Value> Preview::trafficOf(const authoring::SessionRecord& record) {
    return serverSays(record, "tooling.traffic", "authoring.traffic", "traffic");
}

result::Result<Value> Preview::profileOf(const authoring::SessionRecord& record) {
    return serverSays(record, "tooling.profile", "authoring.profile", "profile");
}

result::Result<Value> Preview::serverSays(const authoring::SessionRecord& record,
                                          std::string_view asked,
                                          std::string_view answered,
                                          std::string_view what) {
    if (server_ == nullptr || record.scene != scene_) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::FailedPrecondition,
                                       std::string{what} + " needs the scene previewed, with its game's server")
                                   .withContext("scene", record.scene)};
    }
    const auto kReply = server_->ask(R"({"kind":")" + std::string{asked} + R"(","id":0})");
    const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    if (kAnswer == nullptr || kAnswer->kind() != Value::Kind::Object) {
        return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                       result::ErrorClass::Unavailable,
                                       "the game's server did not say its " + std::string{what})};
    }
    // Its members as the server said them, under the session's kind.
    Value made = Value::object();
    made.add("kind", Value::string(std::string{answered}));
    for (std::size_t each = 0; each < kAnswer->names().size(); ++each) {
        if (kAnswer->names()[each] != "kind") {
            made.add(kAnswer->names()[each], kAnswer->items()[each]);
        }
    }
    return made;
}

result::Result<Value> Preview::live(const authoring::SessionRecord& record) {
    if (server_ == nullptr || record.scene != scene_) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::FailedPrecondition,
                                       "the live World needs the scene previewed, with its game's server")
                                   .withContext("scene", record.scene)};
    }
    const bool kOne = record.verb == authoring::SessionVerb::LiveEntity;
    Value asked = Value::object();
    asked.add("kind", Value::string(kOne ? "tooling.read_entity" : "tooling.entities"));
    asked.add("id", Value::integer(0));
    for (std::size_t each = 0; each < record.query.names().size(); ++each) {
        asked.add(record.query.names()[each], record.query.items()[each]);
    }
    const auto kReply = server_->ask(rawframe::document::writeCompact(asked));
    const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    if (kAnswer == nullptr || kAnswer->kind() != Value::Kind::Object) {
        const Value* kError = kParsed.has_value() ? kParsed->find("error") : nullptr;
        const Value* kMessage = kError != nullptr ? kError->find("message") : nullptr;
        return std::unexpected{failure(authoring::AuthoringError::TargetNotFound,
                                       result::ErrorClass::NotFound,
                                       kMessage != nullptr && kMessage->text() != nullptr
                                           ? *kMessage->text()
                                           : "the game's server did not answer")};
    }
    Value made = Value::object();
    made.add("kind", Value::string(kOne ? "authoring.live_entity" : "authoring.live_entities"));
    for (std::size_t each = 0; each < kAnswer->names().size(); ++each) {
        if (kAnswer->names()[each] != "kind") {
            made.add(kAnswer->names()[each], kAnswer->items()[each]);
        }
    }
    return made;
}

Value Preview::moded(const authoring::SessionRecord& record) {
    bool shown = false;
    if (preview_ != nullptr && record.scene == scene_ && !observe_) {
        Value asked = Value::object();
        asked.add("kind", Value::string("tooling.view_mode"));
        asked.add("id", Value::integer(0));
        asked.add("mode", Value::string(record.mode));
        const auto kReply = preview_->ask(rawframe::document::writeCompact(asked));
        const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
        const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
        const Value* kShown = kAnswer != nullptr ? kAnswer->find("shown") : nullptr;
        shown = kShown != nullptr && kShown->truth().value_or(false);
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.view_mode"));
    made.add("mode", Value::string(record.mode));
    made.add("shown", Value::boolean(shown));
    return made;
}

Value Preview::split(const authoring::SessionRecord& record, const std::optional<authoring::SceneView>& view) {
    views_ = record.views;
    told_ = false;
    splitShown_ = 0;
    const bool kLive =
        forward(record.scene, view, pathsTold_.value_or(std::vector<std::vector<std::array<double, 3>>>{}));
    Value made = Value::object();
    made.add("kind", Value::string("authoring.split"));
    made.add("views", Value::integer(static_cast<std::int64_t>(views_)));
    made.add("shown", Value::boolean(kLive && splitShown_ + 1 == static_cast<std::int64_t>(views_)));
    return made;
}

result::Result<Value> Preview::drawnOf(const authoring::SessionRecord& record) {
    if (preview_ == nullptr || record.scene != scene_) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::FailedPrecondition,
                                       "a drawn frame needs the scene previewed")
                                   .withContext("scene", record.scene)};
    }
    Value asked = Value::object();
    asked.add("kind", Value::string("tooling.drawn_frame"));
    asked.add("id", Value::integer(0));
    asked.add("steps", Value::boolean(record.steps || !record.capture.empty()));
    const auto kReply = preview_->ask(rawframe::document::writeCompact(asked));
    const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
    const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
    if (kAnswer == nullptr || kAnswer->kind() != Value::Kind::Object) {
        return std::unexpected{failure(authoring::AuthoringError::CapabilityDenied,
                                       result::ErrorClass::Unavailable,
                                       "the preview has drawn no frame it describes")};
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.drawn_frame"));
    for (std::size_t each = 0; each < kAnswer->names().size(); ++each) {
        if (kAnswer->names()[each] != "kind") {
            made.add(kAnswer->names()[each], kAnswer->items()[each]);
        }
    }
    return made;
}

Value Preview::overlaid(const authoring::SessionRecord& record) {
    bool shown = false;
    Value names = Value::array();
    for (const std::string& kName : record.overlays) {
        names.push(Value::string(kName));
    }
    if (preview_ != nullptr && record.scene == scene_ && !observe_) {
        Value asked = Value::object();
        asked.add("kind", Value::string("tooling.overlays"));
        asked.add("id", Value::integer(0));
        asked.add("overlays", names);
        const auto kReply = preview_->ask(rawframe::document::writeCompact(asked));
        const auto kParsed = rawframe::document::parse(kReply.value_or(std::string{}));
        const Value* kAnswer = kParsed.has_value() ? kParsed->find("answer") : nullptr;
        const Value* kShown = kAnswer != nullptr ? kAnswer->find("shown") : nullptr;
        shown = kShown != nullptr && kShown->truth().value_or(false);
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.overlays"));
    made.add("overlays", std::move(names));
    made.add("shown", Value::boolean(shown));
    return made;
}

} // namespace rawframe::authoring_session
