// The mapping runtime against the validation list: edges accounted
// once to each domain and never lost within a tick, deadzones and
// thresholds as declared, routing by priority and recency with consumption
// that blocks, the hygiene set, the text gate, players kept apart, and
// presses the UI takes at the pointer hidden from every action, and
// keys typed into a field hidden from gated actions until let go.

#include "rawframe/input/feed.h"
#include "rawframe/input/mapper.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::input;

namespace {

constexpr DeviceId kKeyboard{1};
constexpr DeviceId kPad{2};
constexpr DeviceId kMouse{3};
constexpr DeviceId kSecondPad{4};
constexpr PlayerSlot kFirst{0};
constexpr PlayerSlot kSecond{1};

Control key(std::string_view name) {
    return *controlNamed(DeviceClass::Keyboard, name);
}

Control pad(std::string_view name) {
    return *controlNamed(DeviceClass::Gamepad, name);
}

Binding single(Control control) {
    Binding binding;
    binding.device = control.device;
    binding.controls[0] = control;
    return binding;
}

// Actions, by index.
constexpr std::size_t kMove = 0;
constexpr std::size_t kJump = 1;
constexpr std::size_t kConfirm = 2;
constexpr std::size_t kFire = 3;
constexpr std::size_t kZoom = 4;
constexpr std::size_t kCrouch = 5;
constexpr std::size_t kType = 6;
constexpr std::size_t kSteer = 7;
// Contexts, by index.
constexpr std::size_t kOnFoot = 0;
constexpr std::size_t kMenu = 1;
constexpr std::size_t kOverlay = 2;
constexpr std::size_t kChat = 3;
constexpr std::size_t kDriving = 4;

ActionSet actionSet() {
    ActionSet set;
    Action move{.id = 1, .name = "move", .type = ValueType::Axis2D};
    Binding quad;
    quad.composite = Composite::Quad;
    quad.controls = {key("key_w"), key("key_s"), key("key_a"), key("key_d")};
    move.bindings.push_back(quad);
    Binding stick = single(pad("stick_left"));
    stick.deadzoneLower = 0.25F;
    stick.invertY = true;
    move.bindings.push_back(stick);
    set.actions.push_back(move);

    Action jump{.id = 2, .name = "jump", .type = ValueType::Bool};
    jump.bindings = {single(key("space")), single(pad("face_south"))};
    set.actions.push_back(jump);

    Action confirm{.id = 3, .name = "confirm", .type = ValueType::Bool};
    confirm.bindings = {single(key("space")), single(key("enter"))};
    set.actions.push_back(confirm);

    // A trigger with hysteresis: on at 0.75, off below 0.25.
    Action fire{.id = 4, .name = "fire", .type = ValueType::Bool, .pressThreshold = 0.75F, .releaseThreshold = 0.25F};
    Binding trigger = single(pad("trigger_right"));
    trigger.deadzoneLower = 0;
    fire.bindings.push_back(trigger);
    set.actions.push_back(fire);

    Action zoom{.id = 5, .name = "zoom", .type = ValueType::Bool, .pressThreshold = 0.5F, .releaseThreshold = 0.5F};
    zoom.bindings.push_back(single(*controlNamed(DeviceClass::Mouse, "wheel_y")));
    set.actions.push_back(zoom);

    // Shift and C exactly; C alone with anything else is not it.
    Action crouch{.id = 6, .name = "crouch", .type = ValueType::Bool};
    Binding shifted = single(key("key_c"));
    shifted.modifiers = static_cast<std::uint8_t>(Modifier::Shift);
    shifted.exactModifiers = true;
    crouch.bindings.push_back(shifted);
    set.actions.push_back(crouch);

    Action type{.id = 7, .name = "type", .type = ValueType::Bool};
    type.bindings.push_back(single(key("key_t")));
    set.actions.push_back(type);

    Action steer{.id = 8, .name = "steer", .type = ValueType::Axis1D};
    Binding turn;
    turn.composite = Composite::Pair;
    turn.controls = {key("key_a"), key("key_d")};
    steer.bindings = {turn, single(pad("stick_left"))};
    set.actions.push_back(steer);

    set.contexts.push_back(
        Context{.id = 10, .name = "on_foot", .priority = 0, .actions = {kMove, kJump, kFire, kZoom, kCrouch}});
    set.contexts.push_back(Context{.id = 11, .name = "menu", .priority = 10, .actions = {kConfirm}});
    set.contexts.push_back(Context{.id = 12, .name = "overlay", .priority = 0, .actions = {kConfirm}});
    set.contexts.push_back(
        Context{.id = 13, .name = "chat", .priority = 0, .actions = {kType}, .textEditGated = false});
    set.contexts.push_back(Context{.id = 14, .name = "driving", .priority = 10, .actions = {kSteer}});
    return set;
}

struct Rig {
    std::unique_ptr<Mapper> mapper = *Mapper::create(actionSet(), {.players = 2});

    Rig() {
        RAWFRAME_EXPECT(mapper->pair(kKeyboard, DeviceClass::Keyboard, kFirst).has_value());
        RAWFRAME_EXPECT(mapper->pair(kPad, DeviceClass::Gamepad, kFirst).has_value());
        RAWFRAME_EXPECT(mapper->pair(kMouse, DeviceClass::Mouse, kFirst).has_value());
        RAWFRAME_EXPECT(mapper->pair(kSecondPad, DeviceClass::Gamepad, kSecond).has_value());
        RAWFRAME_EXPECT(mapper->activate(kFirst, kOnFoot).has_value());
        RAWFRAME_EXPECT(mapper->activate(kSecond, kOnFoot).has_value());
    }

    void press(DeviceId device, Control control, float x = 1, float y = 0) {
        mapper->submit(ControlEvent{.device = device, .control = control, .x = x, .y = y});
    }
    void release(DeviceId device, Control control) {
        press(device, control, 0, 0);
    }
    const ActionState& now(std::size_t action, PlayerSlot player = kFirst) {
        mapper->update();
        return mapper->current(player, action);
    }
};

bool near(float value, float expected) {
    return std::abs(value - expected) < 1e-5F;
}

} // namespace

RAWFRAME_TEST(EdgesAreNeverLostAndCountedOncePerDomain) {
    Rig rig;
    // A press and release between two ticks: both edges, in order, in that
    // tick, and the state is off.
    rig.press(kKeyboard, key("space"));
    rig.release(kKeyboard, key("space"));
    rig.mapper->commit(1);
    const auto kEdges = rig.mapper->tickEdges(kFirst);
    RAWFRAME_EXPECT(kEdges.size() == 2 && kEdges[0].action == kJump && kEdges[0].pressed && kEdges[0].ordinal == 0 &&
                    !kEdges[1].pressed && kEdges[1].ordinal == 1);
    RAWFRAME_EXPECT(rig.mapper->pressedThisTick(kFirst, kJump) && rig.mapper->releasedThisTick(kFirst, kJump) &&
                    !rig.mapper->committed(kFirst, kJump).on);
    // A frame that runs two ticks: the edges are the first tick's only.
    rig.mapper->commit(2);
    RAWFRAME_EXPECT(rig.mapper->tickEdges(kFirst).empty() && rig.mapper->committedTick() == 2);
    // The frame saw them too, once, until it ended.
    RAWFRAME_EXPECT(rig.mapper->frameEdges(kFirst).size() == 2);
    rig.mapper->endFrame();
    RAWFRAME_EXPECT(rig.mapper->frameEdges(kFirst).empty());
    // A frame that runs no tick: its press waits for the next one.
    rig.press(kKeyboard, key("space"));
    rig.mapper->update();
    rig.mapper->endFrame();
    rig.mapper->commit(3);
    RAWFRAME_EXPECT(rig.mapper->pressedThisTick(kFirst, kJump) && rig.mapper->committed(kFirst, kJump).on);
}

RAWFRAME_TEST(ValuesFollowTheirDeclarations) {
    Rig rig;
    // A quad: up, then up and right, clamped to the circle.
    rig.press(kKeyboard, key("key_w"));
    RAWFRAME_EXPECT(near(rig.now(kMove).y, 1) && rig.now(kMove).on);
    rig.press(kKeyboard, key("key_d"));
    RAWFRAME_EXPECT(near(rig.now(kMove).x, std::sqrt(0.5F)) && near(rig.now(kMove).y, std::sqrt(0.5F)));
    rig.release(kKeyboard, key("key_w"));
    rig.release(kKeyboard, key("key_d"));
    // A stick: radially dead to 0.25, then inverse-lerped, y inverted.
    rig.press(kPad, pad("stick_left"), 0.2F, 0);
    RAWFRAME_EXPECT(near(rig.now(kMove).x, 0) && !rig.now(kMove).on);
    rig.press(kPad, pad("stick_left"), 0.625F, 0);
    RAWFRAME_EXPECT(near(rig.now(kMove).x, 0.5F) && rig.now(kMove).on);
    rig.press(kPad, pad("stick_left"), 0, 0.4375F);
    RAWFRAME_EXPECT(near(rig.now(kMove).y, -0.25F) && near(rig.now(kMove).x, 0) && !rig.now(kMove).on);
    // Hysteresis: on at 0.75, held down to 0.25.
    rig.press(kPad, pad("trigger_right"), 0.7F);
    RAWFRAME_EXPECT(!rig.now(kFire).on);
    rig.press(kPad, pad("trigger_right"), 0.8F);
    RAWFRAME_EXPECT(rig.now(kFire).on);
    rig.press(kPad, pad("trigger_right"), 0.3F);
    RAWFRAME_EXPECT(rig.now(kFire).on);
    rig.press(kPad, pad("trigger_right"), 0.2F);
    RAWFRAME_EXPECT(!rig.now(kFire).on);
    // A wheel moves for one tick and rests after it.
    rig.press(kMouse, *controlNamed(DeviceClass::Mouse, "wheel_y"), 1);
    rig.mapper->commit(1);
    RAWFRAME_EXPECT(rig.mapper->pressedThisTick(kFirst, kZoom) && rig.mapper->committed(kFirst, kZoom).on);
    rig.mapper->commit(2);
    RAWFRAME_EXPECT(rig.mapper->releasedThisTick(kFirst, kZoom) && !rig.mapper->committed(kFirst, kZoom).on);
    // Exact modifiers: shift and C, nothing more.
    rig.press(kKeyboard, key("key_c"));
    RAWFRAME_EXPECT(!rig.now(kCrouch).on);
    rig.press(kKeyboard, key("shift_left"));
    RAWFRAME_EXPECT(rig.now(kCrouch).on);
    rig.press(kKeyboard, key("control_left"));
    RAWFRAME_EXPECT(!rig.now(kCrouch).on);
}

RAWFRAME_TEST(RoutingBlocksWhatAHigherNodeConsumes) {
    Rig rig;
    // The menu is above the game: space confirms and does not jump.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kMenu).has_value());
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kConfirm).on && !rig.now(kJump).on);
    // The gamepad's jump is not claimed by the menu.
    rig.press(kPad, pad("face_south"));
    RAWFRAME_EXPECT(rig.now(kJump).on);
    rig.release(kPad, pad("face_south"));
    rig.release(kKeyboard, key("space"));
    // Closed, the game has space again.
    rig.mapper->deactivate(kFirst, kMenu);
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kJump).on && !rig.now(kConfirm).on);
    rig.release(kKeyboard, key("space"));
    // Equal priority: the most recently activated first, until the other is
    // brought to the front.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kOverlay).has_value());
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kConfirm).on && !rig.now(kJump).on);
    rig.release(kKeyboard, key("space"));
    rig.mapper->bringToFront(kFirst, kOnFoot);
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kJump).on && !rig.now(kConfirm).on);
    rig.release(kKeyboard, key("space"));
    // Activating it again moves nothing; disabling it routes nothing.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kOverlay).has_value());
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kJump).on);
    rig.release(kKeyboard, key("space"));
    rig.mapper->setEnabled(kFirst, kOnFoot, false);
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(!rig.now(kJump).on && rig.now(kConfirm).on);
}

RAWFRAME_TEST(TheNodeThatSawThePressSeesTheRelease) {
    Rig rig;
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kJump).on);
    rig.mapper->commit(1);
    // The menu opens over a held space: the jump stays held until space
    // comes up, and the menu never sees a press it did not see begin.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kMenu).has_value());
    RAWFRAME_EXPECT(rig.now(kJump).on && !rig.now(kConfirm).on);
    rig.release(kKeyboard, key("space"));
    rig.mapper->commit(2);
    RAWFRAME_EXPECT(rig.mapper->releasedThisTick(kFirst, kJump) && !rig.mapper->pressedThisTick(kFirst, kConfirm));
    // The next press is the menu's.
    rig.press(kKeyboard, key("space"));
    rig.mapper->commit(3);
    RAWFRAME_EXPECT(rig.mapper->pressedThisTick(kFirst, kConfirm) && !rig.mapper->pressedThisTick(kFirst, kJump));
    // Focus lost: everything held is released through edges.
    rig.press(kPad, pad("face_south"));
    rig.mapper->update();
    rig.mapper->releaseAll();
    rig.mapper->commit(4);
    RAWFRAME_EXPECT(!rig.mapper->committed(kFirst, kConfirm).on && !rig.mapper->committed(kFirst, kJump).on &&
                    rig.mapper->releasedThisTick(kFirst, kConfirm) && rig.mapper->releasedThisTick(kFirst, kJump));
    // The menu goes with space held: its confirm lasts until space comes up,
    // and only a new press jumps.
    rig.press(kKeyboard, key("space"));
    rig.mapper->commit(5);
    rig.mapper->deactivate(kFirst, kMenu);
    rig.mapper->commit(6);
    RAWFRAME_EXPECT(rig.mapper->committed(kFirst, kConfirm).on && !rig.mapper->committed(kFirst, kJump).on);
    rig.release(kKeyboard, key("space"));
    rig.mapper->commit(7);
    RAWFRAME_EXPECT(rig.mapper->releasedThisTick(kFirst, kConfirm) && !rig.mapper->pressedThisTick(kFirst, kJump));
    rig.press(kKeyboard, key("space"));
    rig.mapper->commit(8);
    RAWFRAME_EXPECT(rig.mapper->pressedThisTick(kFirst, kJump));
    // Held through a menu with a text field, it is let go: it is not pressed again.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kMenu).has_value());
    rig.mapper->setTextEditing(true);
    rig.mapper->setTextEditing(false);
    RAWFRAME_EXPECT(!rig.now(kJump).on && !rig.now(kConfirm).on);
    rig.mapper->deactivate(kFirst, kMenu);
    RAWFRAME_EXPECT(!rig.now(kJump).on && !rig.now(kConfirm).on);
    rig.release(kKeyboard, key("space"));
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kJump).on);
}

RAWFRAME_TEST(AWalkUnderAnotherContextKeepsItsKeysAndTakesNoOther) {
    Rig rig;
    rig.press(kKeyboard, key("key_w"));
    RAWFRAME_EXPECT(near(rig.now(kMove).y, 1));
    // D is the one's that opened over it, S still the walk's.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kDriving).has_value());
    rig.press(kKeyboard, key("key_d"));
    RAWFRAME_EXPECT(near(rig.now(kMove).x, 0) && near(rig.now(kMove).y, 1) && near(rig.now(kSteer).x, 1));
    rig.press(kKeyboard, key("key_s"));
    rig.release(kKeyboard, key("key_w"));
    RAWFRAME_EXPECT(near(rig.now(kMove).y, -1));
    rig.release(kKeyboard, key("key_s"));
    rig.release(kKeyboard, key("key_d"));
    // What the other one had as it closes does not become the walk's, until it is pressed anew.
    rig.press(kKeyboard, key("key_w"));
    rig.press(kKeyboard, key("key_d"));
    RAWFRAME_EXPECT(near(rig.now(kSteer).x, 1));
    rig.mapper->deactivate(kFirst, kDriving);
    RAWFRAME_EXPECT(near(rig.now(kMove).x, 0) && near(rig.now(kMove).y, 1));
    rig.release(kKeyboard, key("key_d"));
    // And what it had itself stays its own, pressed under one that has neither key.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kChat).has_value());
    rig.press(kKeyboard, key("key_d"));
    const float kAside = rig.now(kMove).x;
    RAWFRAME_EXPECT(kAside > 0.5F);
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kDriving).has_value());
    RAWFRAME_EXPECT(near(rig.now(kMove).x, kAside) && !rig.now(kSteer).on);
}

RAWFRAME_TEST(AStickLetGoNeedsNotReadNought) {
    Rig rig;
    // Pushed while nobody had it, it moves as soon as its context comes.
    rig.mapper->setEnabled(kFirst, kOnFoot, false);
    rig.press(kPad, pad("stick_left"), 1, 0);
    RAWFRAME_EXPECT(!rig.now(kMove).on);
    rig.mapper->setEnabled(kFirst, kOnFoot, true);
    RAWFRAME_EXPECT(rig.now(kMove).on);
    rig.release(kPad, pad("stick_left"));
    // Pushed for another context, it moves nothing until it is let go.
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kDriving).has_value());
    rig.press(kPad, pad("stick_left"), 1, 0);
    RAWFRAME_EXPECT(rig.now(kSteer).on && !rig.now(kMove).on);
    rig.mapper->deactivate(kFirst, kDriving);
    RAWFRAME_EXPECT(!rig.now(kMove).on);
    // Let go, it rests a little off its middle, within its deadzone of 0.25, as a worn one does.
    rig.press(kPad, pad("stick_left"), 0.22F, 0);
    rig.press(kPad, pad("stick_left"), 1, 0);
    RAWFRAME_EXPECT(rig.now(kMove).on);
}

RAWFRAME_TEST(TextEditingGatesTheKeyboard) {
    Rig rig;
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kChat).has_value());
    rig.press(kKeyboard, key("key_w"));
    RAWFRAME_EXPECT(rig.now(kMove).on);
    // A key held into text editing is released, not stuck; typing moves
    // nothing, and polling sees nothing.
    rig.mapper->setTextEditing(true);
    rig.mapper->commit(1);
    RAWFRAME_EXPECT(rig.mapper->releasedThisTick(kFirst, kMove) && !rig.mapper->committed(kFirst, kMove).on);
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(!rig.now(kJump).on && !rig.now(kMove).on);
    // An ungated context still hears the keyboard; the gamepad is untouched.
    rig.press(kKeyboard, key("key_t"));
    RAWFRAME_EXPECT(rig.now(kType).on);
    rig.press(kPad, pad("face_south"));
    RAWFRAME_EXPECT(rig.now(kJump).on);
    rig.release(kPad, pad("face_south"));
    // Editing ends with W still held: movement comes back.
    rig.mapper->setTextEditing(false);
    RAWFRAME_EXPECT(rig.now(kMove).on);
}

RAWFRAME_TEST(AKeyTypedIntoAFieldIsItsUntilLetGo) {
    Rig rig;
    RAWFRAME_EXPECT(rig.mapper->activate(kFirst, kChat).has_value());
    // Space goes down into a field; the field lets go before it comes up:
    // no jump, until space is pressed again.
    rig.mapper->setTextEditing(true);
    rig.press(kKeyboard, key("space"));
    rig.press(kKeyboard, key("key_t"));
    RAWFRAME_EXPECT(!rig.now(kJump).on && rig.now(kType).on);
    rig.mapper->setTextEditing(false);
    rig.mapper->commit(1);
    RAWFRAME_EXPECT(!rig.mapper->pressedThisTick(kFirst, kJump) && !rig.now(kJump).on && rig.now(kType).on);
    rig.release(kKeyboard, key("space"));
    rig.press(kKeyboard, key("space"));
    RAWFRAME_EXPECT(rig.now(kJump).on);
    rig.release(kKeyboard, key("space"));
    rig.release(kKeyboard, key("key_t"));
    rig.mapper->commit(2);
    // A feed places the gate among the keys: what went down before the
    // field took the keyboard was the game's, what went down after the
    // field's, though the field let go again before the feed was read.
    Feed feed;
    feed.submit(ControlEvent{.device = kKeyboard, .control = key("key_w"), .x = 1});
    feed.textEditing(true);
    feed.submit(ControlEvent{.device = kKeyboard, .control = key("space"), .x = 1});
    feed.textEditing(false);
    feed.deliver(*rig.mapper, kFirst);
    rig.mapper->commit(3);
    RAWFRAME_EXPECT(rig.mapper->pressedThisTick(kFirst, kMove) && !rig.mapper->pressedThisTick(kFirst, kJump));
}

RAWFRAME_TEST(PlayersNeverShareActionState) {
    Rig rig;
    rig.press(kSecondPad, pad("face_south"));
    RAWFRAME_EXPECT(rig.now(kJump, kSecond).on && !rig.now(kJump, kFirst).on);
    rig.press(kPad, pad("face_south"));
    rig.release(kSecondPad, pad("face_south"));
    RAWFRAME_EXPECT(rig.now(kJump, kFirst).on && !rig.now(kJump, kSecond).on);
    // Unpairing a device releases what it held.
    rig.mapper->unpair(kPad);
    RAWFRAME_EXPECT(!rig.now(kJump, kFirst).on);
    rig.press(kPad, pad("face_south"));
    RAWFRAME_EXPECT(!rig.now(kJump, kFirst).on && rig.mapper->statistics().unpairedEvents == 1);
    // The paired pads' three events are counted as a gamepad's, and the
    // unpaired one as no class's.
    RAWFRAME_EXPECT((rig.mapper->statistics().events == std::array<std::uint64_t, 5>{0, 0, 3, 0, 0}));
    // A device is paired once.
    RAWFRAME_EXPECT(!rig.mapper->pair(kSecondPad, DeviceClass::Gamepad, kFirst).has_value());
}

RAWFRAME_TEST(AFullQueueDropsTheOldestAndReleases) {
    auto mapper = *Mapper::create(actionSet(), {.players = 1, .maximumQueuedEventsPerPlayer = 4});
    RAWFRAME_EXPECT(mapper->pair(kKeyboard, DeviceClass::Keyboard, kFirst).has_value());
    RAWFRAME_EXPECT(mapper->activate(kFirst, kOnFoot).has_value());
    mapper->submit({.device = kKeyboard, .control = key("space"), .x = 1});
    mapper->update();
    RAWFRAME_EXPECT(mapper->current(kFirst, kJump).on);
    // Six events for a queue of four: two lost, among them possibly a
    // release, so everything held is let go before the rest apply.
    for (const std::string_view kName : {"key_a", "key_b", "key_e", "key_f", "key_g", "key_h"}) {
        mapper->submit({.device = kKeyboard, .control = key(kName), .x = 1});
    }
    mapper->update();
    RAWFRAME_EXPECT(mapper->statistics().droppedEvents == 2 && !mapper->current(kFirst, kJump).on);
}

RAWFRAME_TEST(AFeedDeliversInOrderAndLetsGoWhenItOverflows) {
    auto mapper = *Mapper::create(actionSet(), {.players = 1});
    RAWFRAME_EXPECT(mapper->activate(kFirst, kOnFoot).has_value());
    Feed feed{8};
    constexpr DeviceId kNewKeyboard{7};
    // An event before its device connects is unpaired; after, it counts.
    feed.submit({.device = kNewKeyboard, .control = key("space"), .x = 1});
    feed.connect(kNewKeyboard, DeviceClass::Keyboard);
    feed.submit({.device = kNewKeyboard, .control = key("space"), .x = 1});
    feed.deliver(*mapper, kFirst);
    mapper->commit(1);
    RAWFRAME_EXPECT(feed.waiting() == 0 && mapper->committed(kFirst, kJump).on &&
                    mapper->statistics().unpairedEvents == 1);
    // Space is held when the feed overflows: the eight waiting events go,
    // everything is let go, and what came after the gap still arrives.
    for (int each = 0; each < 10; ++each) {
        feed.submit({.device = kNewKeyboard, .control = key("key_w"), .x = static_cast<float>(each % 2)});
    }
    RAWFRAME_EXPECT(feed.dropped() == 8 && feed.waiting() == 3);
    feed.deliver(*mapper, kFirst);
    mapper->commit(2);
    RAWFRAME_EXPECT(!mapper->committed(kFirst, kJump).on && mapper->releasedThisTick(kFirst, kJump));
    RAWFRAME_EXPECT(mapper->committed(kFirst, kMove).y != 0);
    // A device that goes lets go of what it held.
    feed.disconnect(kNewKeyboard);
    feed.deliver(*mapper, kFirst);
    mapper->commit(3);
    RAWFRAME_EXPECT(mapper->committed(kFirst, kMove).x == 0 && mapper->committed(kFirst, kMove).y == 0);
}

RAWFRAME_TEST(AHapticIsFeltOnThePlayersGamepadsAndTheLatestWins) {
    ActionSet set = actionSet();
    set.haptics.push_back(HapticOutput{.id = 90, .name = "thump", .bindings = {HapticBinding{}}});
    set.haptics.push_back(HapticOutput{.id = 91, .name = "unbound"});
    auto mapper = *Mapper::create(std::move(set), {.players = 2});
    RAWFRAME_EXPECT(mapper->pair(kKeyboard, DeviceClass::Keyboard, kFirst).has_value() &&
                    mapper->pair(kPad, DeviceClass::Gamepad, kFirst).has_value() &&
                    mapper->pair(kSecondPad, DeviceClass::Gamepad, kSecond).has_value());
    std::vector<HapticCommand> commands;
    const Haptic kFelt{.amplitude = 0.5F, .frequency = 80, .milliseconds = 120};
    mapper->feel(kFirst, 0, kFelt, commands);
    // The first player's pad only: not the keyboard, not the other's pad.
    RAWFRAME_EXPECT(commands.size() == 1 && commands[0].device == kPad && commands[0].haptic.amplitude == 0.5F &&
                    commands[0].haptic.milliseconds == 120);
    mapper->feel(kFirst, 1, kFelt, commands);
    mapper->feel(kFirst, 2, kFelt, commands);
    mapper->feel(PlayerSlot{5}, 0, kFelt, commands);
    RAWFRAME_EXPECT(commands.size() == 1);
    // A feed holds one command a device, the latest.
    Feed feed;
    feed.feel(commands[0]);
    feed.feel({.device = kPad, .haptic = {.amplitude = 1, .milliseconds = 40}});
    feed.feel({.device = kSecondPad, .haptic = kFelt});
    // Each output takes its own devices': the second pad's waits
    // for whoever takes it.
    std::vector<HapticCommand> taken;
    const std::array kFirstPad{kPad};
    const std::array kPads{kPad, kSecondPad};
    feed.takeFelt(taken, kFirstPad);
    RAWFRAME_EXPECT(taken.size() == 1 && taken[0].device == kPad && taken[0].haptic.amplitude == 1 &&
                    taken[0].haptic.milliseconds == 40);
    feed.takeFelt(taken, kPads);
    RAWFRAME_EXPECT(taken.size() == 1 && taken[0].device == kSecondPad);
    feed.takeFelt(taken, kPads);
    RAWFRAME_EXPECT(taken.empty() && feed.feltDropped() == 0);
    for (std::uint32_t each = 0; each <= Feed::kMostFelt; ++each) {
        feed.feel({.device = DeviceId{100 + each}, .haptic = kFelt});
    }
    RAWFRAME_EXPECT(feed.feltDropped() == 1);
}

RAWFRAME_TEST(APressTheUiTakesIsNeverTheGames) {
    // Shooting on the mouse's left button, a UI panel over the window's
    // left 100 pixels.
    ActionSet set;
    Action shoot{.id = 1, .name = "shoot", .type = ValueType::Bool};
    shoot.bindings = {single(*controlNamed(DeviceClass::Mouse, "left"))};
    set.actions.push_back(shoot);
    set.contexts.push_back(Context{.id = 1, .name = "play", .actions = {0}});
    auto made = Mapper::create(set, {});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    Mapper& mapper = **made;
    RAWFRAME_EXPECT(mapper.pair(kMouse, DeviceClass::Mouse, kFirst).has_value());
    RAWFRAME_EXPECT(mapper.activate(kFirst, 0).has_value());
    std::vector<std::pair<float, float>> taken;
    mapper.setPointerTaker([&taken](PlayerSlot /*player*/, float x, float y) {
        if (x >= 100) {
            return false;
        }
        taken.emplace_back(x, y);
        return true;
    });
    const Control kLeft = *controlNamed(DeviceClass::Mouse, "left");
    const Control kPointer = *controlNamed(DeviceClass::Mouse, "pointer");
    const auto kClick = [&](std::uint64_t tick) {
        mapper.submit({.device = kMouse, .control = kLeft, .x = 1});
        mapper.commit(tick);
        const bool kPressed = mapper.pressedThisTick(kFirst, 0);
        mapper.submit({.device = kMouse, .control = kLeft, .x = 0});
        mapper.commit(tick + 1);
        return kPressed;
    };

    // No pointer told yet: the UI is not asked, and the game shoots.
    RAWFRAME_EXPECT(kClick(1) && taken.empty());
    // Over the panel: the UI's, press and release, and the game sees nothing.
    mapper.submit({.device = kMouse, .control = kPointer, .x = 40, .y = 30});
    RAWFRAME_EXPECT(!kClick(3));
    RAWFRAME_EXPECT(taken.size() == 1 && taken[0] == (std::pair{40.0F, 30.0F}));
    RAWFRAME_EXPECT(!mapper.releasedThisTick(kFirst, 0) && !mapper.committed(kFirst, 0).on);
    // Held over the panel and dragged off it: still the UI's.
    mapper.submit({.device = kMouse, .control = kLeft, .x = 1});
    mapper.submit({.device = kMouse, .control = kPointer, .x = 300, .y = 30});
    mapper.commit(5);
    RAWFRAME_EXPECT(!mapper.committed(kFirst, 0).on);
    mapper.submit({.device = kMouse, .control = kLeft, .x = 0});
    mapper.commit(6);
    RAWFRAME_EXPECT(!mapper.releasedThisTick(kFirst, 0));
    // Past the panel: the game's.
    RAWFRAME_EXPECT(kClick(7) && taken.size() == 2);
    // Pressed in the world, then over the panel: the game keeps what it
    // saw begin, and sees it end.
    mapper.submit({.device = kMouse, .control = kLeft, .x = 1});
    mapper.commit(9);
    mapper.submit({.device = kMouse, .control = kPointer, .x = 40, .y = 30});
    mapper.submit({.device = kMouse, .control = kLeft, .x = 0});
    mapper.commit(10);
    RAWFRAME_EXPECT(mapper.releasedThisTick(kFirst, 0) && taken.size() == 2);
}
