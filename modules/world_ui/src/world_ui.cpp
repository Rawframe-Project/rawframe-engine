#include "rawframe/world_ui/world_ui.h"

#include "rawframe/ui/node_look.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world_ui/errors.h"
#include "state.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace rawframe::world_ui {

namespace {

/// How large `design` is drawn so that it fits the smallest of `views`.
[[nodiscard]] float zoomOf(const std::optional<UiDesign>& design, std::span<const UiView> views) noexcept {
    if (!design.has_value()) {
        return 1;
    }
    std::optional<float> fits;
    for (const UiView& kView : views) {
        const auto& [kTop, kRight, kBottom, kLeft] = kView.covered;
        const float kFits =
            std::min((kView.width + kLeft + kRight) / design->width, (kView.height + kTop + kBottom) / design->height);
        if (kFits > 0) {
            fits = std::min(fits.value_or(kFits), kFits);
        }
    }
    return std::max(fits.value_or(1), design->least);
}

std::unexpected<result::Error> refuse(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kWorldUiDomain, code(WorldUiError::BadNodes), why).error()};
}

/// `node`'s part in what presses hit; none for a number past its
/// constants. Nought passes presses through to its children and past them.
std::optional<ui::Interaction> interactionOf(const ui::NodeFields& node) noexcept {
    if (node.hit > 2 || node.layer > 3 || node.edit > 3 || node.editInput > 6 || node.range > 2 || node.thumb > 1 ||
        node.check > 3 || node.checked > 1 || node.popup > 5 || node.disabled > 1 || node.kept > 1) {
        return std::nullopt;
    }
    constexpr std::array<ui::Interaction::Hits, 3> kHits = {
        ui::Interaction::Hits::Children, ui::Interaction::Hits::Itself, ui::Interaction::Hits::Nothing};
    // A text field takes the presses that land on it, unless it is
    // left out with its children, as a range and its thumb do, which drag,
    // and a checkable node. A node that scrolls is hit, so
    // a wheel over it finds it, and passes on the presses it leaves, as its
    // hit of nought says.
    const bool kField = (node.edit != 0 || node.range != 0 || node.thumb != 0 || node.check != 0) && node.hit != 2;
    const bool kScrolls = node.scroll != 0 && node.hit == 0;
    // What navigation reaches, a field and a node that takes presses, holds
    // focus as navigation gives it.
    return ui::Interaction{.hits = kField || kScrolls ? ui::Interaction::Hits::Itself : kHits[node.hit],
                           .passThrough = node.hit == 0 && !kField,
                           .layer = static_cast<ui::Interaction::Layer>(node.layer),
                           .focusable = (node.edit != 0 || node.press != 0) && node.disabled == 0,
                           .drags = node.range != 0 && node.disabled == 0};
}

/// What `node` is to assistive technology, from what it does: a
/// field, something to press, a modal layer, a view that scrolls, an image
/// without words. A node with words and none of these is read as a label by
/// its words; one with neither only lays out others.
ui::Role roleOf(const ui::NodeFields& node) noexcept {
    if (node.edit != 0) {
        if (node.editInput == 5) {
            return ui::Role::PasswordInput;
        }
        return node.edit == 3 ? ui::Role::MultilineTextInput : ui::Role::TextInput;
    }
    if (node.range != 0) {
        return ui::Role::Slider;
    }
    if (node.popup != 0 && node.press == 0 && node.edit == 0 && node.text != 0) {
        return ui::Role::Tooltip;
    }
    if (node.check != 0) {
        constexpr std::array<ui::Role, 3> kChecks = {ui::Role::CheckBox, ui::Role::Switch, ui::Role::RadioButton};
        return kChecks[node.check - 1];
    }
    if (node.press != 0) {
        return ui::Role::Button;
    }
    if (node.layer == 2) {
        return ui::Role::Dialog;
    }
    if (node.scroll != 0) {
        return ui::Role::ScrollView;
    }
    if (node.image != 0 && node.text == 0) {
        return ui::Role::Image;
    }
    return ui::Role::Generic;
}

/// The window's root and each view's: what they do not cover passes
/// through.
constexpr ui::Interaction kThrough{.hits = ui::Interaction::Hits::Children, .passThrough = true};

ui::Node nodeOfKey(std::uint64_t key) noexcept {
    return ui::Node{.index1 = static_cast<std::uint32_t>(key >> 32U), .generation = static_cast<std::uint32_t>(key)};
}

std::uint64_t keyOf(world::EntityHandle entity) noexcept {
    return (std::uint64_t{entity.slot} << 32U) | entity.generation;
}

/// The ring a node holding focus shows in place of its outer shadow,
/// until a style's focused variant says otherwise.
constexpr ui::ShadowLook kFocusRing{.color = 0xFFD24AFF, .spread = 2};

/// The words `typed` holds; none when it holds none or says more than it
/// can hold.
std::optional<std::string_view> wordsOf(const Typed& typed) noexcept {
    if (typed.length == 0 || typed.length > kMostTypedBytes) {
        return std::nullopt;
    }
    return std::string_view{reinterpret_cast<const char*>(typed.bytes.data()), typed.length};
}

} // namespace

std::uint64_t keyOf(ui::Node node) noexcept {
    return (std::uint64_t{node.index1} << 32U) | node.generation;
}

/// How a field's text is edited: its kind and room, and its caret and
/// selection in its text's color.
ui::EditSettings editSettingsOf(const ui::NodeFields& node) noexcept {
    const std::uint32_t kColor = node.textColor != 0 ? node.textColor : 0x000000FF;
    return ui::EditSettings{.multiline = node.edit == 3,
                            .maximumBytes =
                                node.editLimit == 0 ? kMostTypedBytes : std::min(node.editLimit, kMostTypedBytes),
                            .filter = node.editInput == 1   ? ui::CharacterFilter::Digits
                                      : node.editInput == 2 ? ui::CharacterFilter::Number
                                      : node.editInput == 3 ? ui::CharacterFilter::Letters
                                                            : ui::CharacterFilter::Any,
                            .caretColor = kColor,
                            .selectionColor = (kColor & 0xFFFFFF00U) | 0x55U};
}

bool WorldUi::State::giveFocusLook(Entry& entry) {
    ui::Look look = ui::lookOf(entry.value);
    // A styled node's class says how it looks focused; an unstyled one
    // is ringed.
    const bool kStyled = classes.contains(entry.value.style);
    if (!kStyled && focus.has_value() && focus->entry == &entry) {
        look.outerShadow = kFocusRing;
    }
    const ui::LookParts kOwn = kStyled ? ui::ownPartsOf(entry.value) : ui::kEveryLookPart;
    return tree->setLook(*entry.node, look, kOwn).has_value() && (!entry.editable || giveFieldLook(entry));
}

void WorldUi::State::drop(Entry& entry) {
    if (!entry.node.has_value()) {
        return;
    }
    if (focus.has_value() && focus->entry == &entry) {
        letGo(false);
    }
    if (pressed == &entry) {
        pressed = nullptr;
        ranging = false;
    }
    entry.states = {};
    entry.ranged.reset();
    entry.popped.reset();
    if (const auto kChildren = attached.find(keyOf(*entry.node)); kChildren != attached.end()) {
        for (const ui::Node kChild : kChildren->second) {
            if (tree->contains(kChild)) {
                static_cast<void>(tree->detach(kChild));
            }
        }
        attached.erase(kChildren);
    }
    static_cast<void>(tree->remove(*entry.node));
    entry.node.reset();
    --held;
}

bool WorldUi::State::give(Entry& entry, world::EntityHandle entity, const ui::NodeFields& value) {
    entry.value = value;
    // What the player checked stays until the node's own `checked` changes.
    if (value.check == 0) {
        entry.checkGiven.reset();
        entry.checkedNow = false;
    } else if (entry.checkGiven != value.checked) {
        // A kept node starts as kept.
        const std::optional<float> kKept =
            entry.checkGiven.has_value() ? std::nullopt : (entry.value.kept != 0 ? keptFor(entry) : std::nullopt);
        entry.checkGiven = value.checked;
        entry.checkedNow = kKept.has_value() ? *kKept != 0 : value.checked != 0;
    }
    const std::optional<ui::Layout> kLayout = layoutFor(entry);
    const std::optional<ui::Interaction> kInteraction = interactionOf(value);
    // A node that becomes a text field, or stops being one, is made
    // again: a field's text is found by a key its node is made with.
    const bool kEditable = value.edit != 0;
    if (entry.node.has_value() && entry.editable != kEditable) {
        drop(entry);
    }
    if (!entry.node.has_value()) {
        if (!kLayout.has_value() || !kInteraction.has_value() || held >= settings.maximumNodes) {
            return false;
        }
        auto made = kEditable ? tree->addEditable(keyOf(entity)) : tree->add(keyOf(entity));
        entry.editable = kEditable;
        if (!made.has_value()) {
            return false;
        }
        entry.node = *made;
        ++held;
        ++statistics.made;
    } else {
        ++statistics.changed;
    }
    // Its class, none for nought or one the game's styles lack.
    const auto kClass = value.style != 0 ? classes.find(value.style) : classes.end();
    if (value.style != 0 && kClass == classes.end()) {
        ++statistics.stylesUnknown;
    }
    const std::size_t kClasses = kClass != classes.end() ? 1 : 0;
    if (!kLayout.has_value() || !kInteraction.has_value() || !tree->setLayout(*entry.node, *kLayout).has_value() ||
        !tree->setInteraction(*entry.node, *kInteraction).has_value() ||
        !tree->setRole(*entry.node, roleOf(value)).has_value() ||
        !tree->setClasses(*entry.node, kClasses != 0 ? std::span{&kClass->second, 1} : std::span<const ui::Style>{})
             .has_value() ||
        !giveFocusLook(entry) || (!kEditable && !giveWords(*entry.node, value, entry.player, wordsOf(entry.words)))) {
        drop(entry);
        return false;
    }
    // A field changed while it holds the keyboard is edited as it says
    // now.
    if (focus.has_value() && focus->entry == &entry && focus->edit != nullptr) {
        focus->edit->configure(editSettingsOf(value));
    }
    return true;
}

std::uint32_t WorldUi::State::safeAreaOf(std::uint32_t component) const noexcept {
    return component < settings.safeAreas.size() ? settings.safeAreas[component] : 0;
}

std::optional<ui::Layout> WorldUi::State::layoutFor(const Entry& entry) const {
    std::optional<ui::Layout> layout = ui::layoutOf(entry.value);
    const std::uint32_t kEdges = safeAreaOf(entry.component);
    if (!layout.has_value() || kEdges == 0 || entry.player >= views.size()) {
        return layout;
    }
    // The view's covered sides are top, right, bottom, left; a layout's
    // are start, end, top, bottom, a view's start its left.
    const std::array<float, 4>& kCovered = views[entry.player].covered;
    constexpr std::array<std::pair<std::uint32_t, std::size_t>, 4> kSides = {
        {{ui::kSafeTop, 2}, {ui::kSafeRight, 1}, {ui::kSafeBottom, 3}, {ui::kSafeLeft, 0}}};
    for (std::size_t side = 0; side < kSides.size(); ++side) {
        if ((kEdges & kSides[side].first) != 0) {
            float& padding = layout->padding[kSides[side].second];
            padding = std::max(padding, kCovered[side]);
        }
    }
    return layout;
}

void WorldUi::State::padAgain(ViewState& view) {
    for (auto& [kKey, entry] : view.entries) {
        if (entry.node.has_value() && safeAreaOf(entry.component) != 0) {
            if (const std::optional<ui::Layout> kLayout = layoutFor(entry)) {
                static_cast<void>(tree->setLayout(*entry.node, *kLayout));
            }
        }
    }
}

void WorldUi::State::giveRanges() {
    for (ViewState& view : views) {
        for (auto& [kKey, entry] : view.entries) {
            if (!entry.node.has_value()) {
                continue;
            }
            const ui::NodeFields& kValue = entry.value;
            if (kValue.range == 0) {
                if (entry.ranged.has_value() && tree->clearRange(*entry.node).has_value()) {
                    entry.ranged.reset();
                }
                continue;
            }
            const auto kThumb = thumbs.find(keyOf(*entry.node));
            RangeGiven wanted{.axis = kValue.range,
                              .minimum = kValue.rangeMinimum,
                              .maximum = kValue.rangeMaximum,
                              .step = kValue.rangeStep,
                              .value = kValue.rangeValue,
                              .thumb = kThumb != thumbs.end() ? std::optional{kThumb->second} : std::nullopt};
            if (entry.ranged == wanted) {
                continue;
            }
            // What the player moved it to stays unless its own value
            // changed; a page is a tenth of its span, or a step if more.
            float value = wanted.value;
            if (entry.ranged.has_value() && entry.ranged->value == wanted.value) {
                if (const std::optional<ui::Range> kHeld = tree->rangeOf(*entry.node)) {
                    value = kHeld->value;
                }
            } else if (!entry.ranged.has_value() && kValue.kept != 0) {
                // A kept node starts as kept.
                value = keptFor(entry).value_or(value);
            }
            const float kSpan = wanted.maximum - wanted.minimum;
            const ui::Range kRange{.minimum = wanted.minimum,
                                   .maximum = wanted.maximum,
                                   .value = value,
                                   .step = wanted.step,
                                   .page = std::max(kSpan / 10, wanted.step),
                                   .vertical = wanted.axis == 2,
                                   .thumb = wanted.thumb};
            if (!tree->setRange(*entry.node, kRange).has_value()) {
                ++statistics.leftOut;
                continue;
            }
            entry.ranged = wanted;
        }
    }
}

void WorldUi::State::givePopups() {
    // Kept inside the window by this much.
    constexpr float kMargin = 4;
    for (ViewState& view : views) {
        for (auto& [kKey, entry] : view.entries) {
            if (!entry.node.has_value()) {
                continue;
            }
            if (entry.value.popup == 0 || entry.parent == 0) {
                if (entry.popped.has_value() && tree->clearPopup(*entry.node).has_value()) {
                    entry.popped.reset();
                }
                continue;
            }
            const PopupGiven kWanted{.side = entry.value.popup, .gap = entry.value.margin, .anchor = entry.parent};
            if (entry.popped == kWanted) {
                continue;
            }
            if (!tree->setPopup(*entry.node,
                                ui::Popup{.anchor = nodeOfKey(kWanted.anchor),
                                          .side = static_cast<ui::Popup::Side>(kWanted.side - 1),
                                          .gap = kWanted.gap,
                                          .margin = kMargin})
                     .has_value()) {
                ++statistics.leftOut;
                continue;
            }
            entry.popped = kWanted;
        }
    }
}

bool WorldUi::State::giveFieldLook(Entry& entry) {
    const ui::NodeFields& kValue = entry.value;
    if (kValue.textAlign > 2 || kValue.textWrap > 1) {
        return false;
    }
    const auto kFont = fonts.find(kValue.font);
    ui::TextLook look = ui::textLookOf(kValue, kFont != fonts.end() ? kFont->second : ui::Font{});
    std::string text = entry.placeholder ? std::string{} : std::string{tree->textOf(*entry.node)};
    const bool kHeld = focus.has_value() && focus->entry == &entry && focus->keyboard;
    std::optional<std::string> words;
    if (kValue.text != 0 && settings.words) {
        words = settings.words(entry.player, kValue.text, {kValue.textValue, kValue.textSecond});
    }
    entry.placeholder = !kHeld && text.empty() && words.has_value();
    if (entry.placeholder) {
        text = *words;
        const std::uint32_t kAlpha = look.color & 0xFFU;
        look.color = (look.color & 0xFFFFFF00U) | (kAlpha / 2);
    }
    // A screen reader reads the placeholder as no text and the label's
    // words as the field's name, saying what it is for.
    // A password's text is masked; its placeholder, the label's words, is
    // not.
    return tree->setText(*entry.node, text, look).has_value() &&
           tree->setPlaceholder(*entry.node, entry.placeholder).has_value() &&
           tree->setMasked(*entry.node, kValue.editInput == 5 && !entry.placeholder).has_value() &&
           tree->setName(*entry.node, words.value_or(std::string{})).has_value();
}

void WorldUi::State::giveWordsAgain(const std::function<bool(const Entry&)>& which) {
    for (ViewState& view : views) {
        for (auto& [kKey, entry] : view.entries) {
            if (!entry.node.has_value() || !which(entry)) {
                continue;
            }
            const bool kGiven = entry.editable
                                    ? giveFieldLook(entry)
                                    : giveWords(*entry.node, entry.value, entry.player, wordsOf(entry.words));
            if (!kGiven) {
                drop(entry);
            }
        }
    }
}

bool WorldUi::State::giveWords(ui::Node node,
                               const ui::NodeFields& value,
                               std::size_t player,
                               std::optional<std::string_view> shown) {
    if (value.textAlign > 2 || value.textWrap > 1) {
        return false;
    }
    std::optional<std::string> words;
    if (shown.has_value()) {
        words = std::string{*shown};
        ++statistics.typedShown;
    } else if (value.text != 0) {
        words = settings.words ? settings.words(player, value.text, {value.textValue, value.textSecond}) : std::nullopt;
        ++(words.has_value() ? statistics.texts : statistics.textsUnknown);
    }
    // Something to press is read by its words, which name it; a
    // slider and a checkable node are named by their words and show them
    // nowhere, a thumb or a look showing their value.
    const ui::Role kRole = roleOf(value);
    const bool kNamedOnly = value.range != 0 || value.check != 0;
    if ((kRole == ui::Role::Button || kNamedOnly) && !tree->setName(node, words.value_or(std::string{})).has_value()) {
        return false;
    }
    if (!words.has_value() || kNamedOnly) {
        return tree->clearText(node).has_value();
    }
    // A font not read yet is shown in the default until it is.
    const auto kFont = fonts.find(value.font);
    return tree->setText(node, *words, ui::textLookOf(value, kFont != fonts.end() ? kFont->second : ui::Font{}))
        .has_value();
}

result::Status WorldUi::State::bind(ViewState& view, world::World* world) {
    for (auto& [kKey, entry] : view.entries) {
        drop(entry);
    }
    view.entries.clear();
    view.queries.clear();
    view.world = world;
    if (world == nullptr) {
        return {};
    }
    for (const schema::ComponentTypeId kId : settings.nodes) {
        const auto kComponent = world->registry().find(kId);
        if (!kComponent.has_value()) {
            return refuse("a UI node component is not in the World");
        }
        if (world->registry().descriptor(*kComponent).size != sizeof(ui::NodeFields)) {
            return refuse("a UI node component is not rawframe.ui's size");
        }
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kComponent, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerms, world->registry()));
        view.queries.push_back(std::move(query));
    }
    return showIn(view);
}

result::Status WorldUi::State::showIn(ViewState& view) const {
    std::vector<std::optional<schema::ComponentRuntimeId>> shows(settings.nodes.size());
    for (std::size_t at = 0; at < settings.shows.size() && at < settings.nodes.size(); ++at) {
        if (!settings.shows[at].has_value()) {
            continue;
        }
        const auto kWords = view.world->registry().find(*settings.shows[at]);
        if (!kWords.has_value() || view.world->registry().descriptor(*kWords).size != sizeof(Typed)) {
            return refuse("a UI node's words are not a rawframe.ui.Typed component in the World");
        }
        shows[at] = *kWords;
    }
    view.shows = std::move(shows);
    return {};
}

void WorldUi::State::mirror(ViewState& view) {
    for (auto& [kKey, entry] : view.entries) {
        entry.seen = false;
    }
    for (std::uint32_t component = 0; component < view.queries.size(); ++component) {
        view.queries[component].forEachChunk(*view.world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                ui::NodeFields value;
                std::memcpy(&value, chunk.columns[0] + (row * sizeof(ui::NodeFields)), sizeof(ui::NodeFields));
                auto [at, made] = view.entries.try_emplace(EntryKey{chunk.entities[row], component});
                Entry& entry = at->second;
                entry.seen = true;
                entry.component = component;
                entry.player = static_cast<std::size_t>(&view - views.data());
                // Its words, read where it shows any.
                Typed words;
                if (view.shows[component].has_value()) {
                    if (const void* kHeld = view.world->getErased(chunk.entities[row], *view.shows[component])) {
                        std::memcpy(&words, kHeld, sizeof(Typed));
                    }
                }
                const bool kWordsChanged = std::memcmp(&entry.words, &words, sizeof(Typed)) != 0;
                entry.words = words;
                // Unchanged, a node costs nothing; one refused is tried
                // again only once it changes.
                if (!made && !kWordsChanged && std::memcmp(&entry.value, &value, sizeof(ui::NodeFields)) == 0) {
                    if (!entry.node.has_value()) {
                        ++statistics.leftOut;
                    }
                    continue;
                }
                if (!give(entry, chunk.entities[row], value)) {
                    ++statistics.leftOut;
                }
            }
        });
    }
    for (auto at = view.entries.begin(); at != view.entries.end();) {
        if (at->second.seen) {
            ++at;
            continue;
        }
        drop(at->second);
        at = view.entries.erase(at);
    }
}

void WorldUi::State::nest(ViewState& view,
                          world::EntityHandle player,
                          std::unordered_map<std::uint64_t, std::vector<Placed>>& into) {
    const auto kNodeOf = [&view](world::EntityHandle entity, std::size_t component) -> std::optional<ui::Node> {
        const auto kFound = view.entries.find(EntryKey{entity, static_cast<std::uint32_t>(component)});
        return kFound != view.entries.end() ? kFound->second.node : std::nullopt;
    };
    for (auto& [kKey, kEntry] : view.entries) {
        if (!kEntry.node.has_value()) {
            continue;
        }
        const auto& [kEntity, kComponent] = kKey;
        // A root naming safe-area edges is laid out in the whole view.
        std::optional<ui::Node> parent = safeAreaOf(kComponent) != 0 ? view.edge : view.root;
        if (const std::optional<std::size_t> kParent = settings.parents[kComponent]) {
            parent = kNodeOf(kEntity, *kParent);
            if (!parent.has_value() && !player.isNull()) {
                parent = kNodeOf(player, *kParent);
            }
        }
        if (!parent.has_value()) {
            ++statistics.leftOut;
            continue;
        }
        if (kEntry.value.thumb != 0) {
            thumbs[keyOf(*parent)] = *kEntry.node;
        }
        kEntry.parent = keyOf(*parent);
        into[keyOf(*parent)].push_back(
            Placed{.order = kEntry.value.order, .entity = kEntity, .component = kComponent, .node = *kEntry.node});
    }
}

result::Status WorldUi::State::attach(std::unordered_map<std::uint64_t, std::vector<Placed>>& wanted) {
    std::vector<std::pair<ui::Node, std::vector<ui::Node>>> moved;
    const auto kParentOf = [](std::uint64_t key) {
        return ui::Node{.index1 = static_cast<std::uint32_t>(key >> 32U),
                        .generation = static_cast<std::uint32_t>(key)};
    };
    for (auto& [kParent, children] : wanted) {
        std::ranges::sort(children, [](const Placed& left, const Placed& right) {
            return std::tie(left.order, left.entity, left.component) <
                   std::tie(right.order, right.entity, right.component);
        });
        std::vector<ui::Node> nodes;
        nodes.reserve(children.size());
        for (const Placed& kChild : children) {
            nodes.push_back(kChild.node);
        }
        const auto kAttached = attached.find(kParent);
        if (kAttached == attached.end() || kAttached->second != nodes) {
            moved.emplace_back(kParentOf(kParent), std::move(nodes));
        }
    }
    for (const auto& [kParent, kChildren] : attached) {
        if (!wanted.contains(kParent) && !kChildren.empty()) {
            moved.emplace_back(kParentOf(kParent), std::vector<ui::Node>{});
        }
    }
    // Every child that moves let go of first, then each placed anew,
    // so none is ever under two parents.
    for (const auto& [kParent, kChildren] : moved) {
        if (const auto kAttached = attached.find(keyOf(kParent)); kAttached != attached.end()) {
            for (const ui::Node kChild : kAttached->second) {
                if (tree->contains(kChild)) {
                    RAWFRAME_TRY(tree->detach(kChild));
                }
            }
        }
        for (const ui::Node kChild : kChildren) {
            RAWFRAME_TRY(tree->detach(kChild));
        }
    }
    for (auto& [kParent, children] : moved) {
        for (const ui::Node kChild : children) {
            RAWFRAME_TRY(tree->attach(kParent, kChild));
        }
        if (children.empty()) {
            attached.erase(keyOf(kParent));
        } else {
            attached[keyOf(kParent)] = std::move(children);
        }
    }
    return {};
}

WorldUi::WorldUi(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

WorldUi::~WorldUi() = default;

result::Result<std::unique_ptr<WorldUi>> WorldUi::create(UiSettings settings) {
    if (settings.parents.size() != settings.nodes.size() ||
        std::ranges::any_of(settings.parents, [&settings](const std::optional<std::size_t>& parent) {
            return parent.has_value() && *parent >= settings.nodes.size();
        })) {
        return refuse("each UI node component's parent is another of them");
    }
    if (!settings.kept.empty() && settings.kept.size() != settings.nodes.size()) {
        return refuse("kept values are each UI node component's");
    }
    auto state = std::make_unique<State>();
    // Room for the window's root and a root for each view beside the
    // game's nodes.
    RAWFRAME_TRY_ASSIGN(state->tree, ui::Tree::create(settings.maximumNodes + 64));
    RAWFRAME_TRY_ASSIGN(state->window, state->tree->add(0));
    RAWFRAME_TRY(state->tree->setLayout(state->window, {.width = ui::share(1), .height = ui::share(1)}));
    RAWFRAME_TRY(state->tree->setInteraction(state->window, kThrough));
    // The game's classes, made once.
    RAWFRAME_TRY_ASSIGN(const std::vector<ui::Style> kMade, ui::addStyles(*state->tree, settings.styles));
    for (std::size_t at = 0; at < kMade.size(); ++at) {
        state->classes.emplace(settings.styles.styles[at].id, kMade[at]);
    }
    state->kept = settings.kept;
    state->kept.resize(settings.nodes.size());
    state->settings = std::move(settings);
    return std::unique_ptr<WorldUi>{new WorldUi{std::move(state)}};
}

result::Status WorldUi::update(std::span<const UiView> views, float width, float height, float scale, double seconds) {
    State& state = *state_;
    state.zoom = zoomOf(state.settings.design, views);
    const float kZoom = state.zoom;
    // A view's root placed in the window over its rectangle, its roots in a
    // column from its top left, each its own size.
    while (state.views.size() > views.size()) {
        ViewState& last = state.views.back();
        RAWFRAME_TRY(state.bind(last, nullptr));
        for (const std::optional<ui::Node>& kRoot : {last.root, last.edge}) {
            if (kRoot.has_value()) {
                state.attached.erase(keyOf(*kRoot));
                RAWFRAME_TRY(state.tree->remove(*kRoot));
            }
        }
        state.views.pop_back();
    }
    state.views.resize(views.size());
    state.thumbs.clear();
    std::unordered_map<std::uint64_t, std::vector<Placed>> wanted;
    for (std::size_t at = 0; at < views.size(); ++at) {
        // In the tree's pixels.
        UiView placed = views[at];
        for (float* const kLength : {&placed.x, &placed.y, &placed.width, &placed.height}) {
            *kLength /= kZoom;
        }
        for (float& covered : placed.covered) {
            covered /= kZoom;
        }
        const UiView& kView = placed;
        ViewState& view = state.views[at];
        if (!view.root.has_value()) {
            // The whole view's root first, drawn under the safe one's.
            RAWFRAME_TRY_ASSIGN(view.edge, state.tree->add(0));
            RAWFRAME_TRY(state.tree->attach(state.window, *view.edge));
            RAWFRAME_TRY(state.tree->setInteraction(*view.edge, kThrough));
            RAWFRAME_TRY_ASSIGN(view.root, state.tree->add(0));
            RAWFRAME_TRY(state.tree->attach(state.window, *view.root));
            RAWFRAME_TRY(state.tree->setInteraction(*view.root, kThrough));
        }
        const auto& [kTop, kRight, kBottom, kLeft] = kView.covered;
        if (const std::array<float, 4> kWhole{
                kView.x - kLeft, kView.y - kTop, kView.width + kLeft + kRight, kView.height + kTop + kBottom};
            view.edgePlaced != kWhole) {
            RAWFRAME_TRY(state.tree->setLayout(
                *view.edge,
                {.width = ui::pixels(kWhole[2]),
                 .height = ui::pixels(kWhole[3]),
                 .direction = ui::Direction::Column,
                 .alignItems = ui::Align::Start,
                 .placement = {.absolute = true, .x = ui::pixels(kWhole[0]), .y = ui::pixels(kWhole[1])}}));
            view.edgePlaced = kWhole;
        }
        if (view.covered != kView.covered) {
            view.covered = kView.covered;
            state.padAgain(view);
        }
        if (const std::array<float, 4> kPlaced{kView.x, kView.y, kView.width, kView.height}; view.placed != kPlaced) {
            RAWFRAME_TRY(state.tree->setLayout(
                *view.root,
                {.width = ui::pixels(kView.width),
                 .height = ui::pixels(kView.height),
                 .direction = ui::Direction::Column,
                 .alignItems = ui::Align::Start,
                 .placement = {.absolute = true, .x = ui::pixels(kView.x), .y = ui::pixels(kView.y)}}));
            view.placed = kPlaced;
        }
        if (view.world != kView.world) {
            RAWFRAME_TRY(state.bind(view, kView.world));
        }
        if (view.world == nullptr) {
            continue;
        }
        state.mirror(view);
        state.nest(view, kView.player, wanted);
    }
    RAWFRAME_TRY(state.attach(wanted));
    state.giveRanges();
    state.givePopups();
    state.giveStates();
    state.noteKept();
    state.seconds = seconds;
    RAWFRAME_TRY(state.tree->layOut(state.window, width / kZoom, height / kZoom, seconds));
    RAWFRAME_TRY(state.tree->draw(state.window, scale * kZoom, state.drawn));
    // The field holding the keyboard: its caret and selection drawn over
    // the tree, and where the caret is told for the input method.
    if (state.focus.has_value() && state.focus->edit != nullptr) {
        static_cast<void>(state.focus->edit->decorate(state.window, state.drawn));
    }
    state.placeCaret();
    ++state.statistics.frames;
    state.statistics.mostNodes = std::max<std::uint64_t>(state.statistics.mostNodes, state.held);
    return {};
}

result::Status WorldUi::addFont(std::uint64_t id, std::span<const std::byte> bytes) {
    State& state = *state_;
    const auto kDeclared = std::ranges::find(state.settings.fonts, id);
    if (kDeclared == state.settings.fonts.end() || state.fonts.contains(id)) {
        return refuse("a font is one of the game's, read once");
    }
    RAWFRAME_TRY_ASSIGN(const ui::Font kFont, state.tree->addFont(bytes));
    state.fonts.emplace(id, kFont);
    // The default is the earliest declared font read so far; nought names
    // it too.
    for (const std::uint64_t kId : state.settings.fonts) {
        if (const auto kRead = state.fonts.find(kId); kRead != state.fonts.end()) {
            RAWFRAME_TRY(state.tree->setDefaultFont(kRead->second));
            break;
        }
    }
    state.giveWordsAgain([&state, id](const Entry& entry) {
        const bool kShows = entry.editable || entry.value.text != 0 || wordsOf(entry.words).has_value();
        return kShows && (entry.value.font == id || !state.fonts.contains(entry.value.font));
    });
    return {};
}

result::Status WorldUi::restyle(ui::StyleSheet styles) {
    State& state = *state_;
    // The old classes taken from every node and gone before the new ones
    // are made, which the tree holds only so many of with their
    // transitions; then every node given its own again.
    for (ViewState& view : state.views) {
        for (auto& [kKey, entry] : view.entries) {
            if (entry.node.has_value()) {
                static_cast<void>(state.tree->setClasses(*entry.node, {}));
            }
        }
    }
    for (const auto& [kId, kOld] : state.classes) {
        static_cast<void>(state.tree->removeStyle(kOld));
    }
    state.classes.clear();
    auto made = ui::addStyles(*state.tree, styles);
    if (made.has_value()) {
        for (std::size_t at = 0; at < made->size(); ++at) {
            state.classes.emplace(styles.styles[at].id, (*made)[at]);
        }
        state.settings.styles = std::move(styles);
        ++state.statistics.restyled;
    }
    for (ViewState& view : state.views) {
        for (auto& [kKey, entry] : view.entries) {
            if (entry.node.has_value() && !state.give(entry, kKey.first, entry.value)) {
                ++state.statistics.leftOut;
            }
        }
    }
    if (!made.has_value()) {
        return std::unexpected<result::Error>{std::move(made).error()};
    }
    return {};
}

result::Status WorldUi::rearrange(std::vector<std::optional<std::size_t>> parents,
                                  std::vector<std::optional<schema::ComponentTypeId>> shows,
                                  std::vector<std::uint32_t> safeAreas) {
    State& state = *state_;
    if (parents.size() != state.settings.nodes.size() ||
        std::ranges::any_of(parents,
                            [&state](const std::optional<std::size_t>& parent) {
                                return parent.has_value() && *parent >= state.settings.nodes.size();
                            }) ||
        (!shows.empty() && shows.size() != state.settings.nodes.size()) ||
        (!safeAreas.empty() && safeAreas.size() != state.settings.nodes.size())) {
        return refuse("each UI node component's parent is another of them");
    }
    // Every view's words found before any is changed, so a refusal leaves
    // them all as they were.
    std::swap(state.settings.shows, shows);
    std::vector<std::vector<std::optional<schema::ComponentRuntimeId>>> was;
    for (ViewState& view : state.views) {
        was.push_back(view.shows);
        if (view.world == nullptr) {
            continue;
        }
        if (result::Status shown = state.showIn(view); !shown.has_value()) {
            std::swap(state.settings.shows, shows);
            for (std::size_t at = 0; at < was.size(); ++at) {
                state.views[at].shows = std::move(was[at]);
            }
            return shown;
        }
    }
    state.settings.parents = std::move(parents);
    // Each node padded as its edges now say, the ones that named some
    // before too.
    const std::vector<std::uint32_t> kBefore = std::exchange(state.settings.safeAreas, std::move(safeAreas));
    for (ViewState& view : state.views) {
        for (auto& [kKey, entry] : view.entries) {
            const bool kNamed = entry.component < kBefore.size() && kBefore[entry.component] != 0;
            if (entry.node.has_value() && (kNamed || state.safeAreaOf(entry.component) != 0)) {
                if (const std::optional<ui::Layout> kLayout = state.layoutFor(entry)) {
                    static_cast<void>(state.tree->setLayout(*entry.node, *kLayout));
                }
            }
        }
    }
    ++state.statistics.rearranged;
    return {};
}

void WorldUi::reword() {
    // A field's label is a placeholder in the locale too.
    state_->giveWordsAgain([](const Entry& entry) {
        return entry.value.text != 0;
    });
}

result::Status WorldUi::seatIn(ui::AccessSeat& seat) {
    return seat.seat(*state_->tree, state_->window);
}

std::array<float, 4> WorldUi::safeAreaOf(std::size_t player) const noexcept {
    std::array<float, 4> covered =
        player < state_->views.size() ? state_->views[player].covered : std::array<float, 4>{};
    for (float& each : covered) {
        each *= state_->zoom;
    }
    return covered;
}

std::array<float, 2> WorldUi::fromView(std::size_t player, const std::array<float, 2>& point) const noexcept {
    const std::array<float, 4> kCovered =
        player < state_->views.size() ? state_->views[player].covered : std::array<float, 4>{};
    return {(point[0] / state_->zoom) - kCovered[3], (point[1] / state_->zoom) - kCovered[0]};
}

float WorldUi::zoom() const noexcept {
    return state_->zoom;
}

const ui::DrawList& WorldUi::drawn() const noexcept {
    return state_->drawn;
}

const UiStatistics& WorldUi::statistics() const noexcept {
    return state_->statistics;
}

UiView insideSafeArea(UiView view, view::ViewSize window, view::ViewInsets safe) noexcept {
    // No window told yet: nothing to be inside.
    if (!(window.width > 0) || !(window.height > 0)) {
        return view;
    }
    // Within a pixel's tenth of the window's edge is on it.
    constexpr float kOnEdge = 0.1F;
    const float kRight = view.x + view.width;
    const float kBottom = view.y + view.height;
    const float kLeft = view.x <= kOnEdge ? std::max(view.x, safe.left) : view.x;
    const float kTop = view.y <= kOnEdge ? std::max(view.y, safe.top) : view.y;
    const float kInRight = kRight >= window.width - kOnEdge ? std::min(kRight, window.width - safe.right) : kRight;
    const float kInBottom =
        kBottom >= window.height - kOnEdge ? std::min(kBottom, window.height - safe.bottom) : kBottom;
    const float kWidth = std::max(kInRight - kLeft, 0.0F);
    const float kHeight = std::max(kInBottom - kTop, 0.0F);
    // What was drawn in on each side, added to what the view says.
    view.covered[0] += kTop - view.y;
    view.covered[1] += kRight - (kLeft + kWidth);
    view.covered[2] += kBottom - (kTop + kHeight);
    view.covered[3] += kLeft - view.x;
    view.x = kLeft;
    view.y = kTop;
    view.width = kWidth;
    view.height = kHeight;
    return view;
}

} // namespace rawframe::world_ui
