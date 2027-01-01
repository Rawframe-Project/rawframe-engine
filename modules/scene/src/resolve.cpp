#include "rawframe/scene/resolve.h"

#include "rawframe/scene/errors.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::scene {

namespace {

std::unexpected<result::Error> unfit(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kSceneDomain, code(SceneError::InstanceInvalid), why);
}

/// A field's new value, or its removal when the value is the default.
void setField(std::vector<SceneField>& fields, const SceneField& value) {
    const auto kAt = std::ranges::lower_bound(fields, value.name, {}, &SceneField::name);
    const bool kDefault = value.value.kind == FieldValue::Kind::False ||
                          (value.value.kind == FieldValue::Kind::Number && value.value.number == "0");
    if (kAt != fields.end() && kAt->name == value.name) {
        if (kDefault) {
            fields.erase(kAt);
        } else {
            kAt->value = value.value;
        }
    } else if (!kDefault) {
        fields.insert(kAt, value);
    }
}

std::unexpected<result::Error> tooDeep() {
    return unfit("instances reach deeper than sixteen scenes");
}

/// What an instance brings, to be changed by its overrides.
struct Brought {
    std::vector<SceneEntity> entities;
    /// Each entity's id and place, in the order of the ids.
    std::vector<std::pair<base::Bits128, std::size_t>> places;
    /// The places of those removed.
    std::set<std::size_t> removed;
};

result::Status apply(Brought& brought, const Override& change) {
    const auto kPlace =
        std::ranges::lower_bound(brought.places, change.entity, {}, &std::pair<base::Bits128, std::size_t>::first);
    if (kPlace == brought.places.end() || kPlace->first != change.entity || brought.removed.contains(kPlace->second)) {
        return unfit("an override names an entity its instance does not bring");
    }
    if (change.component.empty()) {
        brought.removed.insert(kPlace->second);
        return {};
    }
    std::vector<SceneComponent>& components = brought.entities[kPlace->second].components;
    const auto kAt = std::ranges::lower_bound(components, change.component, {}, &SceneComponent::name);
    const bool kHas = kAt != components.end() && kAt->name == change.component;
    switch (change.kind) {
    case Override::Kind::Set:
        if (!kHas) {
            return unfit("an override sets a component its entity has not");
        }
        for (const SceneField& field : change.fields) {
            setField(kAt->fields, field);
        }
        return {};
    case Override::Kind::Add:
        if (kHas) {
            return unfit("an override adds a component its entity has");
        }
        components.insert(kAt, SceneComponent{.name = change.component, .fields = change.fields});
        return {};
    case Override::Kind::Remove:
        if (!kHas) {
            return unfit("an override removes a component its entity has not");
        }
        components.erase(kAt);
        return {};
    }
    return {};
}

result::Result<ResolvedScenes::Each>
resolve(const Scene& scene, const SceneSource& source, std::vector<base::Bits128>& within, ResolvedScenes& kept) {
    if (within.size() > kMaximumInstanceDepth) {
        return tooDeep();
    }
    // Each component's mark, from this scene and every source it brings.
    std::map<std::string, std::uint64_t> marks;
    const auto kMark = [&marks](const SchemaMark& mark) -> result::Status {
        const auto [kAt, kNew] = marks.emplace(mark.component, mark.mark);
        if (!kNew && kAt->second != mark.mark) {
            return unfit("two scenes were authored against different layouts of a component");
        }
        return {};
    };
    for (const SchemaMark& mark : scene.schema) {
        RAWFRAME_TRY(kMark(mark));
    }
    RAWFRAME_TRY(kept.take(bytesOf(scene)));
    Scene made{.schema = {}, .entities = scene.entities, .instances = {}};
    std::size_t depth = 0;
    for (const SceneInstance& instance : scene.instances) {
        if (std::ranges::contains(within, instance.scene)) {
            return unfit("a scene instances itself");
        }
        auto found = kept.scenes.find(instance.scene);
        if (found == kept.scenes.end()) {
            RAWFRAME_TRY_ASSIGN(const Scene kSource, source(instance.scene));
            within.push_back(instance.scene);
            auto one = resolve(kSource, source, within, kept);
            within.pop_back();
            if (!one.has_value()) {
                return std::unexpected<result::Error>{std::move(one).error()};
            }
            found = kept.scenes.emplace(instance.scene, std::move(*one)).first;
        } else if (within.size() + 1 + found->second.depth > kMaximumInstanceDepth) {
            return tooDeep();
        }
        const Scene& resolved = found->second.scene;
        depth = std::max(depth, found->second.depth + 1);
        for (const SchemaMark& mark : resolved.schema) {
            RAWFRAME_TRY(kMark(mark));
        }
        // The mapping is exactly the source's entities.
        std::vector<base::Bits128> sourceIds;
        for (const SceneEntity& entity : resolved.entities) {
            sourceIds.push_back(entity.id);
        }
        std::ranges::sort(sourceIds);
        if (!std::ranges::equal(sourceIds, instance.entities, {}, {}, &IdentityMapping::source)) {
            return unfit("an instance maps exactly the entities its scene has");
        }
        const auto kRenamed = [&instance](base::Bits128 id) {
            return std::ranges::lower_bound(instance.entities, id, {}, &IdentityMapping::source)->instance;
        };
        if (made.entities.size() + resolved.entities.size() > kMaximumEntities + instance.overrides.size()) {
            return unfit("a scene brings more than 65,536 entities");
        }
        RAWFRAME_TRY(kept.take(found->second.bytes));
        Brought brought{.entities = resolved.entities, .places = {}, .removed = {}};
        brought.places.reserve(brought.entities.size());
        for (SceneEntity& entity : brought.entities) {
            entity.id = kRenamed(entity.id);
            brought.places.emplace_back(entity.id, brought.places.size());
            for (SceneComponent& component : entity.components) {
                for (SceneField& field : component.fields) {
                    if (field.value.kind == FieldValue::Kind::Entity) {
                        field.value.entity = kRenamed(field.value.entity);
                    }
                }
            }
        }
        std::ranges::sort(brought.places);
        for (const Override& change : instance.overrides) {
            RAWFRAME_TRY(apply(brought, change));
        }
        for (std::size_t at = 0; at < brought.entities.size(); ++at) {
            if (!brought.removed.contains(at)) {
                made.entities.push_back(std::move(brought.entities[at]));
            }
        }
    }
    if (made.entities.size() > kMaximumEntities) {
        return unfit("a scene brings more than 65,536 entities");
    }
    // Nothing names an entity an override removed.
    std::vector<base::Bits128> held;
    for (const SceneEntity& entity : made.entities) {
        held.push_back(entity.id);
    }
    std::ranges::sort(held);
    for (const SceneEntity& entity : made.entities) {
        for (const SceneComponent& component : entity.components) {
            for (const SceneField& field : component.fields) {
                if (field.value.kind == FieldValue::Kind::Entity &&
                    !std::ranges::binary_search(held, field.value.entity)) {
                    return unfit("a reference names an entity an override removed");
                }
            }
        }
    }
    // The schema is what the entities now use.
    std::set<std::string_view> used;
    for (const SceneEntity& entity : made.entities) {
        for (const SceneComponent& component : entity.components) {
            used.insert(component.name);
        }
    }
    for (const auto& [component, mark] : marks) {
        if (used.contains(component)) {
            made.schema.push_back(SchemaMark{.component = component, .mark = mark});
        }
    }
    const std::size_t kBytes = bytesOf(made);
    return ResolvedScenes::Each{.scene = std::move(made), .depth = depth, .bytes = kBytes};
}

} // namespace

std::size_t bytesOf(const Scene& scene) noexcept {
    std::size_t bytes = 0;
    for (const SceneEntity& entity : scene.entities) {
        bytes += sizeof entity + entity.name.size();
        for (const SceneComponent& component : entity.components) {
            bytes += sizeof component + component.name.size();
            for (const SceneField& field : component.fields) {
                bytes += sizeof field + field.name.size() + field.value.number.size() + field.value.caseName.size();
            }
        }
    }
    return bytes;
}

result::Status ResolvedScenes::take(std::uint64_t bytes, std::uint64_t count) {
    if (count == 0 || bytes <= (most_ - taken_) / count) {
        taken_ += bytes * count;
        return {};
    }
    constexpr std::uint64_t kAll = std::numeric_limits<std::uint64_t>::max();
    const std::uint64_t kAsked = bytes > (kAll - taken_) / count ? kAll : taken_ + (bytes * count);
    return std::unexpected<result::Error>{
        unfit("what a game's scenes, copies and spawns hold comes to more bytes than it may")
            .error()
            .withContext("bytes", std::to_string(kAsked))
            .withContext("most", std::to_string(most_))};
}

result::Result<Scene> resolveInstances(const Scene& scene, const SceneSource& source) {
    ResolvedScenes kept;
    return resolveInstances(scene, source, kept);
}

result::Result<Scene> resolveInstances(const Scene& scene, const SceneSource& source, ResolvedScenes& kept) {
    std::vector<base::Bits128> within;
    RAWFRAME_TRY_ASSIGN(ResolvedScenes::Each made, resolve(scene, source, within, kept));
    // Still a scene in its form: the rules hold after every rename and
    // change.
    RAWFRAME_TRY(writeScene(made.scene));
    return std::move(made.scene);
}

} // namespace rawframe::scene
