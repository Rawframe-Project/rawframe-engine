#include "rawframe/scene/scene.h"

#include "rawframe/document/json.h"
#include "rawframe/scene/errors.h"
#include "rawframe/schema/stable_id.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <iterator>
#include <optional>
#include <string>
#include <tuple>

namespace rawframe::scene {

namespace {

using document::Value;

/// A refusal, with where in the document it is when it is of one place:
/// whoever wrote the scene by hand has only this to find it by.
std::unexpected<result::Error> invalid(std::string_view why, std::string_view place = {}) {
    result::Error made =
        result::fail(result::ErrorClass::InvalidArgument, kSceneDomain, code(SceneError::SceneInvalid), why).error();
    return std::unexpected<result::Error>{place.empty() ? std::move(made) : std::move(made).withContext("path", place)};
}

std::string idText(base::Bits128 id) {
    const auto kText = schema::formatStableIdText(id);
    return std::string{kText.data(), kText.size()};
}

std::string markText(std::uint64_t mark) {
    std::array<char, 16> digits{};
    for (std::size_t at = 0; at < digits.size(); ++at) {
        digits[at] = "0123456789abcdef"[(mark >> (4U * (15U - at))) & 0xFU];
    }
    return std::string{digits.data(), digits.size()};
}

/// A Kest identifier, at most 64 bytes: what a case is named.
bool caseNamed(std::string_view text) {
    return !text.empty() && text.size() <= 64 && !(text[0] >= '0' && text[0] <= '9') &&
           std::ranges::all_of(text, [](char each) {
               return (each >= 'a' && each <= 'z') || (each >= 'A' && each <= 'Z') || (each >= '0' && each <= '9') ||
                      each == '_';
           });
}

/// Where an entity is, by its id, which is what a text search finds.
std::string placeOf(base::Bits128 entity) {
    return "entities[" + idText(entity) + "]";
}

/// A number's text as the profile writes it; nothing for what is none.
std::optional<std::string> canonicalNumber(std::string_view text) {
    auto parsed = document::parse(text);
    if (!parsed.has_value() || parsed->kind() != Value::Kind::Number) {
        return std::nullopt;
    }
    std::string written = document::write(*parsed);
    written.pop_back();
    return written;
}

/// The first that is unnamed, named before, or out of name order; how many
/// there are when none is.
template <typename Named> std::size_t outOfOrder(const std::vector<Named>& named, std::string Named::* name) {
    for (std::size_t at = 0; at < named.size(); ++at) {
        if ((named[at].*name).empty() || (at > 0 && !(named[at - 1].*name < named[at].*name))) {
            return at;
        }
    }
    return named.size();
}

/// Refuses what `outOfOrder` finds: `what` are named once each, in order.
template <typename Named>
result::Status
ordered(const std::vector<Named>& named, std::string Named::* name, std::string_view what, const std::string& place) {
    const std::size_t kAt = outOfOrder(named, name);
    if (kAt == named.size()) {
        return {};
    }
    const std::string& kName = named[kAt].*name;
    std::string why = std::string{what} + " are named once each, in name order";
    if (kAt > 0 && !kName.empty()) {
        const std::string& kBefore = named[kAt - 1].*name;
        why += kName == kBefore ? ": this one is there twice" : ": this one comes before " + kBefore;
    }
    return invalid(why, place + "." + kName);
}

/// Fields in name order, each value in its form; a default only where
/// `defaults` allows it.
result::Status fieldsInForm(const std::vector<SceneField>& fields, bool defaults, const std::string& place) {
    if (fields.size() > kMaximumFields) {
        return invalid("a component has at most 1,024 fields", place);
    }
    RAWFRAME_TRY(ordered(fields, &SceneField::name, "a component's fields", place));
    for (const SceneField& field : fields) {
        const std::string kPlace = place + "." + field.name;
        switch (field.value.kind) {
        case FieldValue::Kind::Number: {
            const std::optional<std::string> kWritten = canonicalNumber(field.value.number);
            if (!kWritten.has_value()) {
                return invalid("a number is written as one", kPlace);
            }
            if (*kWritten != field.value.number) {
                return invalid("write " + *kWritten + ", not " + field.value.number, kPlace);
            }
            if (!defaults && *kWritten == "0") {
                return invalid("a field at its default, 0, is not written", kPlace);
            }
            break;
        }
        case FieldValue::Kind::False:
            if (!defaults) {
                return invalid("a field at its default, false, is not written", kPlace);
            }
            break;
        case FieldValue::Kind::True:
        case FieldValue::Kind::Entity:
            break;
        case FieldValue::Kind::Case:
            if (!caseNamed(field.value.caseName)) {
                return invalid("a case is named by a Kest identifier of at most 64 bytes", kPlace);
            }
            break;
        }
    }
    return {};
}

result::Status validate(const Scene& scene) {
    if (scene.entities.size() > kMaximumEntities || scene.instances.size() > kMaximumInstances) {
        return invalid("a scene holds at most 65,536 entities and 4,096 instances");
    }
    RAWFRAME_TRY(ordered(scene.schema, &SchemaMark::component, "a schema's components", "schema"));
    // Every id the scene holds: its entities', and its instances'.
    std::vector<base::Bits128> held;
    std::vector<std::string> used;
    struct Reference {
        const SceneField* field;
        /// Its component's.
        std::string place;
    };
    std::vector<Reference> references;
    const auto kReferences = [&references](const std::vector<SceneField>& fields, const std::string& place) {
        for (const SceneField& field : fields) {
            if (field.value.kind == FieldValue::Kind::Entity) {
                references.push_back(Reference{.field = &field, .place = place});
            }
        }
    };
    for (const SceneEntity& entity : scene.entities) {
        held.push_back(entity.id);
        const std::string kEntity = placeOf(entity.id);
        if (entity.components.size() > kMaximumComponents) {
            return invalid("an entity has at most 256 components", kEntity);
        }
        RAWFRAME_TRY(ordered(entity.components, &SceneComponent::name, "an entity's components", kEntity));
        for (const SceneComponent& component : entity.components) {
            used.push_back(component.name);
            const std::string kPlace = kEntity + "." + component.name;
            RAWFRAME_TRY(fieldsInForm(component.fields, false, kPlace));
            kReferences(component.fields, kPlace);
        }
    }
    for (std::size_t index = 0; index < scene.instances.size(); ++index) {
        const SceneInstance& instance = scene.instances[index];
        const std::string kInstance = "instances[" + std::to_string(index) + "]";
        if (instance.scene == base::Bits128{} || instance.entities.size() > kMaximumEntities ||
            instance.overrides.size() > kMaximumOverrides) {
            return invalid("an instance names its scene and at most 65,536 entities and overrides", kInstance);
        }
        for (std::size_t at = 0; at < instance.entities.size(); ++at) {
            const IdentityMapping& mapping = instance.entities[at];
            if (mapping.source == base::Bits128{} || (at > 0 && !(instance.entities[at - 1].source < mapping.source))) {
                return invalid("an instance maps each of its scene's entities once, in the order of their ids",
                               kInstance + "." + placeOf(mapping.source));
            }
            held.push_back(mapping.instance);
        }
        std::vector<base::Bits128> mapped;
        mapped.reserve(instance.entities.size());
        std::ranges::transform(instance.entities, std::back_inserter(mapped), &IdentityMapping::instance);
        std::ranges::sort(mapped);
        for (std::size_t at = 0; at < instance.overrides.size(); ++at) {
            const Override& change = instance.overrides[at];
            const std::string kPlace = kInstance + ".overrides[" + idText(change.entity) + "]" +
                                       (change.component.empty() ? "" : "." + change.component);
            const bool kOrdered =
                at == 0 || std::tie(instance.overrides[at - 1].entity, instance.overrides[at - 1].component) <
                               std::tie(change.entity, change.component);
            const bool kMapped = std::ranges::binary_search(mapped, change.entity);
            const bool kInForm = change.kind == Override::Kind::Remove
                                     ? change.fields.empty()
                                     : !(change.kind == Override::Kind::Set && change.fields.empty());
            // An entity removed has that entry alone.
            const bool kWhole = change.component.empty();
            const bool kAlone =
                !kWhole ||
                ((at + 1 == instance.overrides.size() || instance.overrides[at + 1].entity != change.entity) &&
                 change.kind == Override::Kind::Remove);
            if (!kOrdered || !kMapped || !kAlone || !kInForm) {
                return invalid("an override names an entity of its instance and a component, once, in order, and "
                               "changes it in the one form of its kind, or removes the entity alone",
                               kPlace);
            }
            RAWFRAME_TRY(fieldsInForm(change.fields, change.kind == Override::Kind::Set, kPlace));
            if (!kWhole) {
                used.push_back(change.component);
            }
            kReferences(change.fields, kPlace);
        }
    }
    std::ranges::sort(held);
    const auto kTwice = std::ranges::adjacent_find(held);
    if (std::ranges::contains(held, base::Bits128{}) || kTwice != held.end()) {
        return invalid("an entity's id is not nought, and is its own among everything the scene holds",
                       placeOf(kTwice != held.end() ? *kTwice : base::Bits128{}));
    }
    for (const Reference& reference : references) {
        if (!std::ranges::binary_search(held, reference.field->value.entity)) {
            return invalid("an entity reference names an entity the scene holds, and " +
                               idText(reference.field->value.entity) + " is not one",
                           reference.place + "." + reference.field->name);
        }
    }
    std::ranges::sort(used);
    const auto kRepeated = std::ranges::unique(used);
    used.erase(kRepeated.begin(), kRepeated.end());
    const auto [kUsed, kMarked] = std::ranges::mismatch(used, scene.schema, {}, {}, &SchemaMark::component);
    if (kUsed != used.end() || kMarked != scene.schema.end()) {
        // Both in name order: the lesser is the one the other side lacks.
        const bool kMissing = kMarked == scene.schema.end() || (kUsed != used.end() && *kUsed < kMarked->component);
        return invalid(kMissing ? "a scene's schema marks every component its entities and overrides use, and this "
                                  "one has no mark"
                                : "a scene's schema marks only the components its entities and overrides use, and "
                                  "none uses this one",
                       "schema." + (kMissing ? *kUsed : kMarked->component));
    }
    return {};
}

/// The object members of `value`, which must be exactly `names` in order.
bool hasMembers(const Value& value, std::initializer_list<std::string_view> names) {
    return value.kind() == Value::Kind::Object && std::ranges::equal(value.names(), names);
}

/// A field's value; `false` only where a default may be written.
result::Result<FieldValue> fieldOf(const Value& value, bool defaults, const std::string& place) {
    switch (value.kind()) {
    case Value::Kind::Number:
        return FieldValue{.kind = FieldValue::Kind::Number, .number = *value.text()};
    case Value::Kind::Bool:
        if (*value.truth()) {
            return FieldValue{.kind = FieldValue::Kind::True};
        }
        if (defaults) {
            return FieldValue{.kind = FieldValue::Kind::False};
        }
        return invalid("a field at its default, false, is not written", place);
    case Value::Kind::String: {
        // An id has dashes, which a name never has: the two never meet.
        const base::Bits128Parse kId = schema::parseStableIdText(*value.text());
        if (kId.parsed) {
            return FieldValue{.kind = FieldValue::Kind::Entity, .entity = kId.value};
        }
        if (caseNamed(*value.text())) {
            return FieldValue{.kind = FieldValue::Kind::Case, .caseName = std::string{*value.text()}};
        }
        return invalid("a text field is an entity of the document, by its id, or a case, by its name", place);
    }
    default:
        return invalid("a field is a number, true, an entity, or a case", place);
    }
}

result::Result<std::vector<SceneField>> fieldsOf(const Value& fields, bool defaults, const std::string& place) {
    if (fields.kind() != Value::Kind::Object || fields.names().size() > kMaximumFields) {
        return invalid("a component is an object of its fields", place);
    }
    std::vector<SceneField> made;
    for (std::size_t at = 0; at < fields.names().size(); ++at) {
        RAWFRAME_TRY_ASSIGN(FieldValue value, fieldOf(fields.items()[at], defaults, place + "." + fields.names()[at]));
        made.push_back(SceneField{.name = fields.names()[at], .value = std::move(value)});
    }
    return made;
}

Value valueOf(const std::vector<SceneField>& fields) {
    Value made = Value::object();
    for (const SceneField& field : fields) {
        switch (field.value.kind) {
        case FieldValue::Kind::Number:
            made.add(field.name, Value::numberText(field.value.number));
            break;
        case FieldValue::Kind::True:
            made.add(field.name, Value::boolean(true));
            break;
        case FieldValue::Kind::False:
            made.add(field.name, Value::boolean(false));
            break;
        case FieldValue::Kind::Entity:
            made.add(field.name, Value::string(idText(field.value.entity)));
            break;
        case FieldValue::Kind::Case:
            made.add(field.name, Value::string(field.value.caseName));
            break;
        }
    }
    return made;
}

std::string hexOf(base::Bits128 value) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(value, digits);
    return std::string{digits.data(), digits.size()};
}

result::Result<base::Bits128> idOf(const Value* value, std::string_view place) {
    const base::Bits128Parse kId =
        value != nullptr && value->text() != nullptr ? schema::parseStableIdText(*value->text()) : base::Bits128Parse{};
    if (!kId.parsed) {
        return invalid("an entity's id is a UUID in canonical text", place);
    }
    return kId.value;
}

result::Result<SceneInstance> instanceOf(const Value& each, const std::string& place) {
    const Value* streaming = each.find("streaming");
    const bool kShape = streaming != nullptr ? hasMembers(each, {"scene", "entities", "overrides", "streaming"})
                                             : hasMembers(each, {"scene", "entities", "overrides"});
    const base::Bits128Parse kScene = kShape && each.find("scene")->text() != nullptr
                                          ? base::parseBits128Hex(*each.find("scene")->text())
                                          : base::Bits128Parse{};
    if (!kShape || !kScene.parsed || hexOf(kScene.value) != *each.find("scene")->text() ||
        each.find("entities")->kind() != Value::Kind::Object || each.find("overrides")->kind() != Value::Kind::Array) {
        return invalid("an instance is its scene, its entities, and its overrides", place);
    }
    SceneInstance instance{.scene = kScene.value};
    if (streaming != nullptr) {
        const std::string* kHow = streaming->text();
        if (kHow == nullptr || (*kHow != "atomic" && *kHow != "persistent")) {
            return invalid("an instance's streaming is atomic or persistent", place + ".streaming");
        }
        instance.streaming = *kHow == "atomic" ? Streaming::Atomic : Streaming::Persistent;
    }
    const Value& entities = *each.find("entities");
    for (std::size_t at = 0; at < entities.names().size(); ++at) {
        const base::Bits128Parse kSource = schema::parseStableIdText(entities.names()[at]);
        const std::string kPlace = place + ".entities[" + entities.names()[at] + "]";
        RAWFRAME_TRY_ASSIGN(const base::Bits128 kInstance, idOf(&entities.items()[at], kPlace));
        if (!kSource.parsed) {
            return invalid("an instance maps its scene's entities by their ids", kPlace);
        }
        instance.entities.push_back(IdentityMapping{.source = kSource.value, .instance = kInstance});
    }
    for (std::size_t at = 0; at < each.find("overrides")->items().size(); ++at) {
        const Value& change = each.find("overrides")->items()[at];
        const std::string kPlace = place + ".overrides[" + std::to_string(at) + "]";
        const Value* set = change.find("set");
        const Value* add = change.find("add");
        const Value* remove = change.find("remove");
        if (hasMembers(change, {"entity", "remove"})) {
            if (remove->truth() != true) {
                return invalid("a removal is `remove: true`", kPlace);
            }
            Override removed{.kind = Override::Kind::Remove};
            RAWFRAME_TRY_ASSIGN(removed.entity, idOf(change.find("entity"), kPlace + ".entity"));
            instance.overrides.push_back(std::move(removed));
            continue;
        }
        const std::string_view kVerb = set != nullptr ? "set" : add != nullptr ? "add" : "remove";
        if (!hasMembers(change, {"entity", "component", kVerb}) || change.find("component")->text() == nullptr) {
            return invalid("an override is an entity, a component, and one of set, add, or remove", kPlace);
        }
        Override made;
        RAWFRAME_TRY_ASSIGN(made.entity, idOf(change.find("entity"), kPlace + ".entity"));
        made.component = *change.find("component")->text();
        if (set != nullptr || add != nullptr) {
            made.kind = set != nullptr ? Override::Kind::Set : Override::Kind::Add;
            RAWFRAME_TRY_ASSIGN(made.fields,
                                fieldsOf(set != nullptr ? *set : *add, set != nullptr, kPlace + "." + made.component));
        } else {
            if (remove->truth() != true) {
                return invalid("a removal is `remove: true`", kPlace);
            }
            made.kind = Override::Kind::Remove;
        }
        instance.overrides.push_back(std::move(made));
    }
    return instance;
}

} // namespace

result::Result<std::string> writeScene(const Scene& scene) {
    RAWFRAME_TRY(validate(scene));
    Value marks = Value::object();
    for (const SchemaMark& mark : scene.schema) {
        marks.add(mark.component, Value::string(markText(mark.mark)));
    }
    Value entities = Value::array();
    for (const SceneEntity& entity : scene.entities) {
        Value made = Value::object();
        made.add("id", Value::string(idText(entity.id)));
        if (!entity.name.empty()) {
            made.add("name", Value::string(entity.name));
        }
        Value components = Value::object();
        for (const SceneComponent& component : entity.components) {
            components.add(component.name, valueOf(component.fields));
        }
        made.add("components", std::move(components));
        entities.push(std::move(made));
    }
    Value instances = Value::array();
    for (const SceneInstance& instance : scene.instances) {
        Value mapping = Value::object();
        for (const IdentityMapping& each : instance.entities) {
            mapping.add(idText(each.source), Value::string(idText(each.instance)));
        }
        Value overrides = Value::array();
        for (const Override& change : instance.overrides) {
            Value made = Value::object();
            made.add("entity", Value::string(idText(change.entity)));
            if (change.component.empty()) {
                made.add("remove", Value::boolean(true));
                overrides.push(std::move(made));
                continue;
            }
            made.add("component", Value::string(change.component));
            switch (change.kind) {
            case Override::Kind::Set:
                made.add("set", valueOf(change.fields));
                break;
            case Override::Kind::Add:
                made.add("add", valueOf(change.fields));
                break;
            case Override::Kind::Remove:
                made.add("remove", Value::boolean(true));
                break;
            }
            overrides.push(std::move(made));
        }
        Value made = Value::object();
        made.add("scene", Value::string(hexOf(instance.scene)));
        made.add("entities", std::move(mapping));
        made.add("overrides", std::move(overrides));
        if (instance.streaming != Streaming::Each) {
            made.add("streaming", Value::string(instance.streaming == Streaming::Atomic ? "atomic" : "persistent"));
        }
        instances.push(std::move(made));
    }
    Value document = Value::object();
    document.add("kind", Value::string("rawframe.scene"));
    document.add("formatVersion", Value::integer(1));
    document.add("schema", std::move(marks));
    document.add("entities", std::move(entities));
    if (!scene.instances.empty()) {
        document.add("instances", std::move(instances));
    }
    return document::write(document);
}

result::Result<Scene> readScene(std::string_view text) {
    auto parsed = document::parse(text);
    if (!parsed.has_value()) {
        return std::unexpected<result::Error>{std::move(parsed).error()};
    }
    const Value* kind = parsed->find("kind");
    const Value* version = parsed->find("formatVersion");
    const bool kInstanced = parsed->find("instances") != nullptr;
    if (!(kInstanced ? hasMembers(*parsed, {"kind", "formatVersion", "schema", "entities", "instances"})
                     : hasMembers(*parsed, {"kind", "formatVersion", "schema", "entities"})) ||
        kind->text() == nullptr || *kind->text() != "rawframe.scene" || version->integer() != 1) {
        return invalid("a scene is kind rawframe.scene, format version 1, a schema, and entities");
    }
    Scene scene;
    const Value& marks = *parsed->find("schema");
    if (marks.kind() != Value::Kind::Object) {
        return invalid("a scene's schema is an object of layout marks");
    }
    for (std::size_t at = 0; at < marks.names().size(); ++at) {
        const Value& mark = marks.items()[at];
        std::uint64_t value = 0;
        const std::string* digits = mark.text();
        if (digits == nullptr || digits->size() != 16 ||
            std::from_chars(digits->data(), digits->data() + digits->size(), value, 16).ptr !=
                digits->data() + digits->size()) {
            return invalid("a layout mark is sixteen hex digits", "schema." + marks.names()[at]);
        }
        scene.schema.push_back(SchemaMark{.component = marks.names()[at], .mark = value});
    }
    const Value& entities = *parsed->find("entities");
    if (entities.kind() != Value::Kind::Array || entities.items().size() > kMaximumEntities) {
        return invalid("a scene's entities are an array of at most 65,536");
    }
    for (std::size_t index = 0; index < entities.items().size(); ++index) {
        const Value& each = entities.items()[index];
        // By its place until its id is read.
        const std::string kIndexed = "entities[" + std::to_string(index) + "]";
        const bool kNamed = each.find("name") != nullptr;
        if (!(kNamed ? hasMembers(each, {"id", "name", "components"}) : hasMembers(each, {"id", "components"}))) {
            return invalid("an entity is an id, an optional name, and components", kIndexed);
        }
        SceneEntity entity;
        RAWFRAME_TRY_ASSIGN(entity.id, idOf(each.find("id"), kIndexed + ".id"));
        const std::string kPlace = placeOf(entity.id);
        if (kNamed) {
            if (each.find("name")->text() == nullptr || each.find("name")->text()->empty()) {
                return invalid("an entity's name is text, not empty", kPlace);
            }
            entity.name = *each.find("name")->text();
        }
        const Value& components = *each.find("components");
        if (components.kind() != Value::Kind::Object || components.names().size() > kMaximumComponents) {
            return invalid("an entity's components are an object of at most 256", kPlace);
        }
        for (std::size_t at = 0; at < components.names().size(); ++at) {
            RAWFRAME_TRY_ASSIGN(std::vector<SceneField> fields,
                                fieldsOf(components.items()[at], false, kPlace + "." + components.names()[at]));
            entity.components.push_back(SceneComponent{.name = components.names()[at], .fields = std::move(fields)});
        }
        scene.entities.push_back(std::move(entity));
    }
    if (kInstanced) {
        const Value& instances = *parsed->find("instances");
        if (instances.kind() != Value::Kind::Array || instances.items().empty() ||
            instances.items().size() > kMaximumInstances) {
            return invalid("a scene's instances are an array of one to 4,096, or are left out");
        }
        for (std::size_t index = 0; index < instances.items().size(); ++index) {
            RAWFRAME_TRY_ASSIGN(SceneInstance instance,
                                instanceOf(instances.items()[index], "instances[" + std::to_string(index) + "]"));
            scene.instances.push_back(std::move(instance));
        }
    }
    // What the writer makes of it is the text, byte for byte, or the text
    // was not in the one form.
    RAWFRAME_TRY_ASSIGN(const std::string kWritten, writeScene(scene));
    if (kWritten != text) {
        const auto kDiffer = static_cast<std::size_t>(std::ranges::mismatch(kWritten, text).in1 - kWritten.begin());
        const std::size_t kLine = std::ranges::count(std::string_view{kWritten}.substr(0, kDiffer), '\n') + 1U;
        const std::size_t kFrom = kDiffer == 0 ? 0 : kWritten.rfind('\n', kDiffer - 1) + 1;
        const std::size_t kEnd = std::min(kWritten.find('\n', kFrom), kWritten.size());
        return std::unexpected<result::Error>{
            invalid(kDiffer == kWritten.size() ? "a scene ends with its last line"
                                               : "a scene is not in its canonical form")
                .error()
                .withContext("line", std::to_string(kLine))
                .withContext("expected", std::string_view{kWritten}.substr(kFrom, kEnd - kFrom))};
    }
    return scene;
}

} // namespace rawframe::scene
