#include "rawframe/vfx/vfx.h"

#include "rawframe/base/elementary.h"
#include "rawframe/base/hex64.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/document/record.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <utility>

namespace rawframe::vfx {

namespace {

using document::invalid;
using document::notCanonical;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 5> kDocumentFields = {
    "kind", "formatVersion", "warmup", "parameters", "emitters"};
constexpr std::array<std::string_view, 2> kParameterFields = {"name", "value"};
constexpr std::array<std::string_view, 39> kEmitterFields = {"name",
                                                             "material",
                                                             "capacity",
                                                             "attached",
                                                             "rate",
                                                             "rateOverLoop",
                                                             "ratePerMeter",
                                                             "stretch",
                                                             "rateOverStretch",
                                                             "rateParameter",
                                                             "bursts",
                                                             "from",
                                                             "delay",
                                                             "duration",
                                                             "loops",
                                                             "lifetime",
                                                             "shape",
                                                             "heading",
                                                             "way",
                                                             "spread",
                                                             "speed",
                                                             "inherit",
                                                             "gravity",
                                                             "drag",
                                                             "forces",
                                                             "collision",
                                                             "size",
                                                             "sizeOverLife",
                                                             "color",
                                                             "brightness",
                                                             "brightnessParameter",
                                                             "colorOverLife",
                                                             "angle",
                                                             "turn",
                                                             "flipbook",
                                                             "streak",
                                                             "wear",
                                                             "subsurfaceWeight",
                                                             "thickness"};
constexpr std::array<std::string_view, 3> kDrawnFields = {"minimum", "maximum", "parameter"};
constexpr std::array<std::string_view, 5> kBurstFields = {"time", "minimum", "maximum", "cycles", "interval"};
constexpr std::array<std::string_view, 6> kFromFields = {"emitter", "event", "minimum", "maximum", "inherit", "color"};
constexpr std::array<std::string_view, 7> kShapeFields = {"kind", "at", "radius", "length", "half", "angle", "depth"};
constexpr std::array<std::string_view, 11> kForceFields = {"kind",
                                                           "world",
                                                           "strength",
                                                           "strengthParameter",
                                                           "vector",
                                                           "at",
                                                           "radius",
                                                           "pull",
                                                           "frequency",
                                                           "octaves",
                                                           "reach"};
constexpr std::array<std::string_view, 5> kCollisionFields = {"bounce", "friction", "lifeLoss", "radius", "colliders"};
constexpr std::array<std::string_view, 7> kColliderFields = {
    "kind", "world", "inside", "at", "normal", "radius", "half"};
constexpr std::array<std::string_view, 2> kKeyFields = {"time", "value"};
constexpr std::array<std::string_view, 3> kColorKeyFields = {"time", "color", "brightness"};
constexpr std::array<std::string_view, 3> kFlipbookFields = {"columns", "rows", "cycles"};
constexpr std::array<std::string_view, 4> kWearFields = {"from", "to", "after", "scale"};

template <typename Enum, std::size_t Count> using Words = std::array<std::pair<std::string_view, Enum>, Count>;
constexpr Words<ShapeKind, 7> kShapes = {{{"point", ShapeKind::Point},
                                          {"line", ShapeKind::Line},
                                          {"circle", ShapeKind::Circle},
                                          {"sphere", ShapeKind::Sphere},
                                          {"hemisphere", ShapeKind::Hemisphere},
                                          {"box", ShapeKind::Box},
                                          {"cone", ShapeKind::Cone}}};
constexpr Words<Heading, 3> kHeadings = {
    {{"way", Heading::Way}, {"surface", Heading::Surface}, {"outward", Heading::Outward}}};
constexpr Words<ForceKind, 5> kForces = {{{"wind", ForceKind::Wind},
                                          {"game_wind", ForceKind::GameWind},
                                          {"attractor", ForceKind::Attractor},
                                          {"vortex", ForceKind::Vortex},
                                          {"turbulence", ForceKind::Turbulence}}};
constexpr Words<ColliderKind, 3> kColliders = {
    {{"plane", ColliderKind::Plane}, {"sphere", ColliderKind::Sphere}, {"box", ColliderKind::Box}}};
constexpr Words<Event, 3> kEvents = {
    {{"birth", Event::Birth}, {"death", Event::Death}, {"collision", Event::Collision}}};

/// The most octaves a turbulence has, and the highest frequency, cycles a
/// meter.
constexpr std::int64_t kMostOctaves = 8;
constexpr double kMostFrequency = 1000;
/// The widest a cone opens, below a right angle, and the most of the
/// effect's velocity a particle takes.
constexpr double kWidestCone = 1.5;
constexpr double kMostInherited = 10;
/// The smallest the largest billows of what the air eats are, in meters.
constexpr double kSmallestBillow = 0.05;

/// The most cells a flipbook has each way.
constexpr std::int64_t kMostCells = 256;
/// The most loops of an emitter, and firings of a burst.
constexpr std::int64_t kMostCounted = 1'000'000;
/// The shortest a loop, a life, or the time between bursts is.
constexpr double kShortest = 0.001;
/// The shortest stretch of an effect's way a rate may beat over, in meters.
constexpr double kShortestStretch = 0.01;

bool machineName(std::string_view name) noexcept {
    return !name.empty() && name.size() <= 64 && name.front() >= 'a' && name.front() <= 'z' &&
           std::ranges::all_of(name, [](char each) {
               return (each >= 'a' && each <= 'z') || (each >= '0' && each <= '9') || each == '_';
           });
}

/// Eight lowercase hex digits.
std::optional<std::uint32_t> colorOf(std::string_view text) noexcept {
    if (text.size() != 8) {
        return std::nullopt;
    }
    std::uint32_t color = 0;
    for (const char kEach : text) {
        const bool kDigit = kEach >= '0' && kEach <= '9';
        if (!kDigit && (kEach < 'a' || kEach > 'f')) {
            return std::nullopt;
        }
        color = (color << 4U) | static_cast<std::uint32_t>(kDigit ? kEach - '0' : kEach - 'a' + 10);
    }
    return color;
}

/// Reads one effect's fields against its limits and its parameters.
class Reader {
public:
    explicit Reader(const VfxLimits& limits) noexcept : limits_(limits) {
    }

    result::Result<Vfx> read(const Value& root) {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(root, kDocumentFields, "$"));
        RAWFRAME_TRY_ASSIGN(const std::string_view kKind, kRecord.text("kind"));
        if (kKind != "particles.vfx") {
            return invalid(kRecord.pathOf("kind"), "the kind is particles.vfx");
        }
        RAWFRAME_TRY(real(vfx_.warmup, kRecord, "warmup", 0, limits_.warmup));
        RAWFRAME_TRY_ASSIGN(const Value* parameters, kRecord.optional("parameters", Value::Kind::Array));
        if (parameters != nullptr && parameters->items().size() > limits_.parameters) {
            return invalid(
                kRecord.pathOf("parameters"),
                "an effect has at most " + std::to_string(limits_.parameters) +
                    " parameters: one no entity gives a value, as those past the fourth, may be written as a "
                    "number where it is named");
        }
        RAWFRAME_TRY(each(kRecord, "parameters", limits_.parameters, [&](const Value& value, std::string path) {
            return parameter(value, std::move(path));
        }));
        RAWFRAME_TRY_ASSIGN(const Value* emitters, kRecord.required("emitters", Value::Kind::Array));
        // Their names first: one is born of another by its name.
        for (const Value& kEmitter : emitters->items()) {
            const Value* const kName = kEmitter.find("name");
            names_.emplace_back(kName != nullptr && kName->kind() == Value::Kind::String ? *kName->text() : "");
        }
        RAWFRAME_TRY(each(kRecord, "emitters", limits_.emitters, [&](const Value& value, std::string path) {
            return emitter(value, std::move(path));
        }));
        RAWFRAME_TRY(sources(kRecord));
        RAWFRAME_TRY(costs(kRecord));
        return std::move(vfx_);
    }

private:
    template <typename Read>
    static result::Status each(const Record& record, std::string_view field, std::size_t most, Read read) {
        RAWFRAME_TRY_ASSIGN(const Value* values, record.optional(field, Value::Kind::Array));
        if (values == nullptr) {
            return {};
        }
        if (values->items().empty() || values->items().size() > most) {
            return invalid(record.pathOf(field), "a list has one item or more, within the limit, or is left out");
        }
        for (std::size_t at = 0; at < values->items().size(); ++at) {
            RAWFRAME_TRY(read(values->items()[at], record.pathOf(field) + "[" + std::to_string(at) + "]"));
        }
        return {};
    }

    template <typename Enum, std::size_t Count>
    static result::Result<Enum>
    word(const Record& record, std::string_view field, const Words<Enum, Count>& words, bool defaults) {
        RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kWord, record.optionalText(field));
        if (!kWord.has_value() && defaults) {
            return words[0].second;
        }
        const auto kFound = std::ranges::find(words, kWord.value_or(""), &std::pair<std::string_view, Enum>::first);
        if (kFound == words.end()) {
            return invalid(record.pathOf(field), "not one of the field's words");
        }
        if (defaults && kFound == words.begin()) {
            return notCanonical(record.pathOf(field), "a field at its default is omitted");
        }
        return kFound->second;
    }

    static result::Status real(float& into, const Record& record, std::string_view field, double least, double most) {
        const double kFallback = into;
        RAWFRAME_TRY_ASSIGN(const double kValue, record.real(field, kFallback));
        // One left out is its default, whether or not that is in the range.
        if (kValue != kFallback && !(kValue >= least && kValue <= most)) {
            return invalid(record.pathOf(field), "a number out of its range");
        }
        into = static_cast<float>(kValue);
        return {};
    }

    static result::Status
    count(std::uint32_t& into, const Record& record, std::string_view field, std::int64_t least, std::int64_t most) {
        RAWFRAME_TRY_ASSIGN(const std::int64_t kValue, record.integer(field, into));
        if (kValue < least || kValue > most) {
            return invalid(record.pathOf(field), "a count out of its range");
        }
        into = static_cast<std::uint32_t>(kValue);
        return {};
    }

    /// Three numbers, each at most `most` in size; not at the default,
    /// which is `into`'s.
    static result::Status vector(Vector& into, const Record& record, std::string_view field, double most) {
        RAWFRAME_TRY_ASSIGN(const Value* value, record.optional(field, Value::Kind::Array));
        if (value == nullptr) {
            return {};
        }
        Vector read{};
        if (value->items().size() != read.size()) {
            return invalid(record.pathOf(field), "a place or a way is three numbers");
        }
        for (std::size_t axis = 0; axis < read.size(); ++axis) {
            const std::optional<double> kValue = value->items()[axis].real();
            if (!kValue.has_value() || !(std::abs(*kValue) <= most)) {
                return invalid(record.pathOf(field), "a place or a way is three numbers in their range");
            }
            read.at(axis) = static_cast<float>(*kValue);
        }
        if (read == into) {
            return notCanonical(record.pathOf(field), "a field at its default is omitted");
        }
        into = read;
        return {};
    }

    /// A way: as a vector, and of some length.
    result::Status way(Vector& into, const Record& record, std::string_view field) const {
        RAWFRAME_TRY(vector(into, record, field, limits_.extent));
        if (!std::ranges::any_of(into, [](float along) {
                return std::abs(along) > 1e-6F;
            })) {
            return invalid(record.pathOf(field), "a way has a length");
        }
        return {};
    }

    static result::Status color(std::uint32_t& into, const Record& record, std::string_view field) {
        RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kText, record.optionalText(field));
        if (!kText.has_value()) {
            return {};
        }
        const std::optional<std::uint32_t> kColor = colorOf(*kText);
        if (!kColor.has_value()) {
            return invalid(record.pathOf(field), "a color is eight lowercase hex digits, its alpha the last two");
        }
        if (*kColor == into) {
            return notCanonical(record.pathOf(field), "a field at its default is omitted");
        }
        into = *kColor;
        return {};
    }

    result::Result<std::uint32_t> parameterNamed(const Record& record, std::string_view field) const {
        RAWFRAME_TRY_ASSIGN(const std::string_view kName, record.text(field));
        const auto kFound = std::ranges::find(vfx_.parameters, kName, &Parameter::name);
        if (kFound == vfx_.parameters.end()) {
            return invalid(record.pathOf(field), "the effect has no parameter of that name");
        }
        return static_cast<std::uint32_t>(kFound - vfx_.parameters.begin());
    }

    /// A number every particle takes, or a range each draws from, with a
    /// parameter it is times where it names one.
    result::Status drawn(Drawn& into,
                         const Value& holder,
                         const Record& record,
                         std::string_view field,
                         double least,
                         double most) const {
        const Value* const value = holder.find(field);
        if (value == nullptr) {
            return {};
        }
        Drawn read;
        if (const std::optional<double> kValue = value->real(); kValue.has_value()) {
            read.minimum = static_cast<float>(*kValue);
            read.maximum = read.minimum;
            if (!(*kValue >= least && *kValue <= most)) {
                return invalid(record.pathOf(field), "a number out of its range");
            }
        } else {
            RAWFRAME_TRY_ASSIGN(const Record kRange, Record::of(*value, kDrawnFields, record.pathOf(field)));
            RAWFRAME_TRY_ASSIGN(const Value* minimum, kRange.required("minimum", Value::Kind::Number));
            RAWFRAME_TRY_ASSIGN(const Value* maximum, kRange.required("maximum", Value::Kind::Number));
            const double kMinimum = *minimum->real();
            const double kMaximum = *maximum->real();
            if (!(kMinimum >= least && kMinimum <= kMaximum && kMaximum <= most)) {
                return invalid(record.pathOf(field), "a range's ends are in bounds, its minimum at most its maximum");
            }
            read.minimum = static_cast<float>(kMinimum);
            read.maximum = static_cast<float>(kMaximum);
            RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kNamed, kRange.optionalText("parameter"));
            if (kNamed.has_value()) {
                RAWFRAME_TRY_ASSIGN(read.parameter, parameterNamed(kRange, "parameter"));
            } else if (kMinimum == kMaximum) {
                return notCanonical(record.pathOf(field), "a range of one value is written as that number");
            }
        }
        if (read == into) {
            return notCanonical(record.pathOf(field), "a field at its default is omitted");
        }
        into = read;
        return {};
    }

    /// What a parameter is times its value at the most, as the effect has
    /// it: one for none.
    [[nodiscard]] double timesOf(const std::optional<std::uint32_t>& parameter) const noexcept {
        return parameter.has_value() ? std::abs(double{vfx_.parameters[*parameter].value}) : 1;
    }

    /// What a drawn value is at the most, its parameter counted.
    [[nodiscard]] double largestOf(const Drawn& drawn) const noexcept {
        return std::max(std::abs(double{drawn.minimum}), std::abs(double{drawn.maximum})) * timesOf(drawn.parameter);
    }

    /// Whether what is times something stays within `most`.
    static result::Status within(double largest, double most, const Record& record, std::string_view field) {
        if (!(largest <= most)) {
            return invalid(record.pathOf(field), "out of its range, times its curve or its parameter");
        }
        return {};
    }

    /// Keys whose times rise from nought to one.
    template <typename Key, typename Read>
    result::Status keys(std::vector<Key>& into,
                        const Record& record,
                        std::string_view field,
                        std::span<const std::string_view> fields,
                        Read read) const {
        return each(record, field, limits_.keys, [&](const Value& value, std::string path) -> result::Status {
            RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, fields, std::move(path)));
            RAWFRAME_TRY_ASSIGN(const Value* time, kRecord.required("time", Value::Kind::Number));
            const double kTime = *time->real();
            if (!(kTime >= 0 && kTime <= 1) || (!into.empty() && !(static_cast<float>(kTime) > into.back().time))) {
                return invalid(kRecord.pathOf("time"), "keys' times rise, from nought to one");
            }
            Key key;
            key.time = static_cast<float>(kTime);
            RAWFRAME_TRY(read(key, kRecord));
            into.push_back(key);
            return {};
        });
    }

    result::Status parameter(const Value& value, std::string path) {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kParameterFields, std::move(path)));
        Parameter made;
        RAWFRAME_TRY_ASSIGN(made.name, kRecord.text("name"));
        if (!machineName(made.name) || std::ranges::contains(vfx_.parameters, made.name, &Parameter::name)) {
            return invalid(kRecord.pathOf("name"), "a parameter has a machine name of its own");
        }
        RAWFRAME_TRY(real(made.value, kRecord, "value", -limits_.extent, limits_.extent));
        vfx_.parameters.push_back(std::move(made));
        return {};
    }

    result::Status burst(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kBurstFields, std::move(path)));
        Burst made;
        RAWFRAME_TRY(real(made.time, kRecord, "time", 0, limits_.seconds));
        RAWFRAME_TRY(numbers(made.minimum, made.maximum, kRecord, limits_.capacity));
        RAWFRAME_TRY(count(made.cycles, kRecord, "cycles", 0, kMostCounted));
        RAWFRAME_TRY(real(made.interval, kRecord, "interval", kShortest, limits_.seconds));
        if (made.cycles == 1 && made.interval != 1) {
            return invalid(kRecord.pathOf("interval"), "a burst that comes once has no interval");
        }
        into.bursts.push_back(made);
        return {};
    }

    /// How many are born: from `minimum` to `maximum`, one at least.
    static result::Status
    numbers(std::uint32_t& minimum, std::uint32_t& maximum, const Record& record, std::uint32_t most) {
        RAWFRAME_TRY_ASSIGN(const std::int64_t kMinimum, record.integer("minimum"));
        RAWFRAME_TRY_ASSIGN(const std::int64_t kMaximum, record.integer("maximum"));
        if (kMinimum < 0 || kMinimum > kMaximum || kMaximum < 1 || kMaximum > most) {
            return invalid(record.pathOf("maximum"), "a count's ends are in bounds, its minimum at most its maximum");
        }
        minimum = static_cast<std::uint32_t>(kMinimum);
        maximum = static_cast<std::uint32_t>(kMaximum);
        return {};
    }

    result::Status from(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kFromFields, std::move(path)));
        From made;
        RAWFRAME_TRY_ASSIGN(const std::string_view kNamed, kRecord.text("emitter"));
        const auto kFound = std::ranges::find(names_, kNamed);
        if (kFound == names_.end() || kNamed == into.name) {
            return invalid(kRecord.pathOf("emitter"), "the effect has no other emitter of that name");
        }
        made.emitter = static_cast<std::uint32_t>(kFound - names_.begin());
        RAWFRAME_TRY_ASSIGN(made.event, word(kRecord, "event", kEvents, false));
        RAWFRAME_TRY(numbers(made.minimum, made.maximum, kRecord, limits_.bornOfOne));
        RAWFRAME_TRY(real(made.inherit, kRecord, "inherit", 0, 1));
        RAWFRAME_TRY_ASSIGN(made.color, kRecord.truth("color", false));
        into.from = made;
        return {};
    }

    /// Whether `record` leaves out `field`, which the kind of its shape,
    /// force, or collider does not read; where it is read and must be there,
    /// the other way about.
    static result::Status
    only(const Value& value, const Record& record, std::string_view field, bool read, bool needed = false) {
        const bool kThere = value.find(field) != nullptr;
        if (kThere && !read) {
            return invalid(record.pathOf(field), "a field its kind does not read");
        }
        if (!kThere && read && needed) {
            return invalid(record.pathOf(field), "the field is required for its kind");
        }
        return {};
    }

    result::Status half(Vector& into, const Record& record) const {
        RAWFRAME_TRY(vector(into, record, "half", limits_.extent));
        if (!std::ranges::all_of(into, [](float side) {
                return side > 0;
            })) {
            return invalid(record.pathOf("half"), "a box's half sides are above nought");
        }
        return {};
    }

    result::Status shape(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kShapeFields, std::move(path)));
        Shape made;
        RAWFRAME_TRY_ASSIGN(made.kind, word(kRecord, "kind", kShapes, false));
        const ShapeKind kKind = made.kind;
        const bool kRound = kKind == ShapeKind::Circle || kKind == ShapeKind::Sphere ||
                            kKind == ShapeKind::Hemisphere || kKind == ShapeKind::Cone;
        const bool kLong = kKind == ShapeKind::Line || kKind == ShapeKind::Cone;
        // A cone may open from a point.
        RAWFRAME_TRY(only(value, kRecord, "radius", kRound, kKind != ShapeKind::Cone));
        RAWFRAME_TRY(only(value, kRecord, "length", kLong, true));
        RAWFRAME_TRY(only(value, kRecord, "half", kKind == ShapeKind::Box, true));
        RAWFRAME_TRY(only(value, kRecord, "angle", kKind == ShapeKind::Cone, true));
        RAWFRAME_TRY(only(value, kRecord, "depth", kRound || kKind == ShapeKind::Box));
        RAWFRAME_TRY(vector(made.at, kRecord, "at", limits_.extent));
        RAWFRAME_TRY(real(made.radius, kRecord, "radius", 0, limits_.extent));
        RAWFRAME_TRY(real(made.length, kRecord, "length", 0, limits_.extent));
        if (kKind == ShapeKind::Box) {
            RAWFRAME_TRY(half(made.half, kRecord));
        }
        RAWFRAME_TRY(real(made.angle, kRecord, "angle", 0, kWidestCone));
        RAWFRAME_TRY(real(made.depth, kRecord, "depth", 0, 1));
        if (kKind == ShapeKind::Cone && !(made.radius + (made.length * base::tan(made.angle)) <= limits_.extent)) {
            return invalid(kRecord.pathOf("angle"), "a cone's top is within the largest length");
        }
        into.shape = made;
        return {};
    }

    result::Status force(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kForceFields, std::move(path)));
        Force made;
        RAWFRAME_TRY_ASSIGN(made.kind, word(kRecord, "kind", kForces, false));
        const ForceKind kKind = made.kind;
        const bool kGameWind = kKind == ForceKind::GameWind;
        const bool kWind = kKind == ForceKind::Wind || kGameWind;
        const bool kTurbulent = kKind == ForceKind::Turbulence;
        RAWFRAME_TRY(only(value, kRecord, "strength", true, true));
        RAWFRAME_TRY(only(value,
                          kRecord,
                          "vector",
                          kKind == ForceKind::Wind || kKind == ForceKind::Vortex || kTurbulent,
                          !kTurbulent));
        RAWFRAME_TRY(only(value, kRecord, "radius", kKind == ForceKind::Attractor));
        RAWFRAME_TRY(only(value, kRecord, "pull", kKind == ForceKind::Vortex));
        RAWFRAME_TRY(only(value, kRecord, "frequency", kTurbulent));
        RAWFRAME_TRY(only(value, kRecord, "octaves", kTurbulent));
        // Everywhere, a wind and a turbulence are of no place, and the
        // game's wind is the World's.
        const bool kPlaced = value.find("reach") != nullptr;
        RAWFRAME_TRY(only(value, kRecord, "at", kPlaced || !(kWind || kTurbulent)));
        RAWFRAME_TRY(only(value, kRecord, "world", kPlaced || !kGameWind));
        RAWFRAME_TRY_ASSIGN(made.world, kRecord.truth("world", false));
        const double kMost = kWind ? limits_.drag : limits_.extent;
        RAWFRAME_TRY(real(made.strength, kRecord, "strength", kWind ? 0 : -kMost, kMost));
        if (value.find("strengthParameter") != nullptr) {
            RAWFRAME_TRY_ASSIGN(made.strengthParameter, parameterNamed(kRecord, "strengthParameter"));
        }
        RAWFRAME_TRY(within(
            std::abs(double{made.strength}) * timesOf(made.strengthParameter), kMost, kRecord, "strengthParameter"));
        if (kKind == ForceKind::Vortex) {
            RAWFRAME_TRY(way(made.vector, kRecord, "vector"));
        } else {
            RAWFRAME_TRY(vector(made.vector, kRecord, "vector", limits_.extent));
        }
        RAWFRAME_TRY(vector(made.at, kRecord, "at", limits_.extent));
        RAWFRAME_TRY(real(made.radius, kRecord, "radius", kShortest, limits_.extent));
        RAWFRAME_TRY(real(made.pull, kRecord, "pull", -limits_.extent, limits_.extent));
        RAWFRAME_TRY(real(made.frequency, kRecord, "frequency", 1e-6, kMostFrequency));
        RAWFRAME_TRY(count(made.octaves, kRecord, "octaves", 1, kMostOctaves));
        RAWFRAME_TRY(real(made.reach, kRecord, "reach", 0, limits_.extent));
        into.forces.push_back(made);
        return {};
    }

    result::Status collider(Collision& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kColliderFields, std::move(path)));
        Collider made;
        RAWFRAME_TRY_ASSIGN(made.kind, word(kRecord, "kind", kColliders, false));
        const ColliderKind kKind = made.kind;
        RAWFRAME_TRY(only(value, kRecord, "inside", kKind != ColliderKind::Plane));
        RAWFRAME_TRY(only(value, kRecord, "normal", kKind == ColliderKind::Plane));
        RAWFRAME_TRY(only(value, kRecord, "radius", kKind == ColliderKind::Sphere, true));
        RAWFRAME_TRY(only(value, kRecord, "half", kKind == ColliderKind::Box, true));
        RAWFRAME_TRY_ASSIGN(made.world, kRecord.truth("world", false));
        RAWFRAME_TRY_ASSIGN(made.inside, kRecord.truth("inside", false));
        RAWFRAME_TRY(vector(made.at, kRecord, "at", limits_.extent));
        RAWFRAME_TRY(way(made.normal, kRecord, "normal"));
        RAWFRAME_TRY(real(made.radius, kRecord, "radius", kShortest, limits_.extent));
        if (kKind == ColliderKind::Box) {
            RAWFRAME_TRY(half(made.half, kRecord));
        }
        into.colliders.push_back(made);
        return {};
    }

    result::Status collision(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kCollisionFields, std::move(path)));
        Collision made;
        RAWFRAME_TRY(real(made.bounce, kRecord, "bounce", 0, 1));
        RAWFRAME_TRY(real(made.friction, kRecord, "friction", 0, 1));
        RAWFRAME_TRY(real(made.lifeLoss, kRecord, "lifeLoss", 0, 1));
        RAWFRAME_TRY(real(made.radius, kRecord, "radius", 0, limits_.extent));
        RAWFRAME_TRY(kRecord.required("colliders", Value::Kind::Array));
        RAWFRAME_TRY(each(kRecord, "colliders", limits_.colliders, [&](const Value& one, std::string at) {
            return collider(made, one, std::move(at));
        }));
        into.collision = std::move(made);
        return {};
    }

    result::Status flipbook(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kFlipbookFields, std::move(path)));
        RAWFRAME_TRY(count(into.columns, kRecord, "columns", 1, kMostCells));
        RAWFRAME_TRY(count(into.rows, kRecord, "rows", 1, kMostCells));
        RAWFRAME_TRY(real(into.cycles, kRecord, "cycles", 0, limits_.flipbookCycles));
        if (into.columns == 1 && into.rows == 1) {
            return invalid(kRecord.path(), "a flipbook has two cells or more");
        }
        return {};
    }

    result::Status wear(Emitter& into, const Value& value, std::string path) const {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kWearFields, std::move(path)));
        Wear made;
        RAWFRAME_TRY(real(made.from, kRecord, "from", 0, 1));
        RAWFRAME_TRY(real(made.to, kRecord, "to", 0, 1));
        RAWFRAME_TRY(real(made.after, kRecord, "after", 0, 1));
        RAWFRAME_TRY(only(value, kRecord, "scale", true, true));
        RAWFRAME_TRY(real(made.scale, kRecord, "scale", kSmallestBillow, limits_.extent));
        if (into.streak > 0) {
            return invalid(kRecord.path(), "what is drawn as a streak does not wear");
        }
        into.wear = made;
        return {};
    }

    /// Reads the object at `field`, where there is one.
    template <typename Read>
    result::Status part(Emitter& into, const Record& record, std::string_view field, Read read) const {
        RAWFRAME_TRY_ASSIGN(const Value* value, record.optional(field, Value::Kind::Object));
        return value == nullptr ? result::Status{} : (this->*read)(into, *value, record.pathOf(field));
    }

    /// The most that `keys` multiply by; one where there are none.
    static double highestOf(const std::vector<Key>& keys) noexcept {
        double highest = keys.empty() ? 1 : 0;
        for (const Key& kKey : keys) {
            highest = std::max(highest, double{kKey.value});
        }
        return highest;
    }

    /// What multiplies `rate` at `field`, the two never above `most`.
    result::Status
    beats(std::vector<Key>& into, float rate, double most, const Record& record, std::string_view field) const {
        RAWFRAME_TRY(keys(into, record, field, kKeyFields, [&](Key& key, const Record& one) {
            return real(key.value, one, "value", 0, most);
        }));
        return within(rate * highestOf(into), most, record, field);
    }

    result::Status births(Emitter& into, const Value& value, const Record& record) const {
        RAWFRAME_TRY(real(into.rate, record, "rate", 0, limits_.rate));
        RAWFRAME_TRY(only(value, record, "rateOverLoop", into.rate > 0 && value.find("duration") != nullptr));
        RAWFRAME_TRY(beats(into.rateOverLoop, into.rate, limits_.rate, record, "rateOverLoop"));
        RAWFRAME_TRY(real(into.ratePerMeter, record, "ratePerMeter", 0, limits_.ratePerMeter));
        const bool kStretched = into.ratePerMeter > 0 && value.find("rateOverStretch") != nullptr;
        RAWFRAME_TRY(only(value, record, "stretch", kStretched, true));
        RAWFRAME_TRY(real(into.stretch, record, "stretch", kShortestStretch, limits_.extent));
        RAWFRAME_TRY(only(value, record, "rateOverStretch", kStretched));
        RAWFRAME_TRY(beats(into.rateOverStretch, into.ratePerMeter, limits_.ratePerMeter, record, "rateOverStretch"));
        RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kParameter, record.optionalText("rateParameter"));
        if (kParameter.has_value()) {
            RAWFRAME_TRY_ASSIGN(into.rateParameter, parameterNamed(record, "rateParameter"));
            if (into.rate == 0 && into.ratePerMeter == 0) {
                return invalid(record.pathOf("rateParameter"), "a parameter times a rate, and there is none");
            }
            const double kTimes = timesOf(into.rateParameter);
            RAWFRAME_TRY(
                within(into.rate * highestOf(into.rateOverLoop) * kTimes, limits_.rate, record, "rateParameter"));
            RAWFRAME_TRY(within(into.ratePerMeter * highestOf(into.rateOverStretch) * kTimes,
                                limits_.ratePerMeter,
                                record,
                                "rateParameter"));
        }
        RAWFRAME_TRY(each(record, "bursts", limits_.bursts, [&](const Value& one, std::string path) {
            return burst(into, one, std::move(path));
        }));
        RAWFRAME_TRY(part(into, record, "from", &Reader::from));
        if (into.rate == 0 && into.ratePerMeter == 0 && into.bursts.empty() && !into.from.has_value()) {
            return invalid(record.path(), "an emitter has a rate, bursts, or another emitter it is born of");
        }
        RAWFRAME_TRY(real(into.delay, record, "delay", 0, limits_.seconds));
        RAWFRAME_TRY(real(into.duration, record, "duration", kShortest, limits_.seconds));
        RAWFRAME_TRY(count(into.loops, record, "loops", 0, kMostCounted));
        if (into.loops != 0 && into.duration == 0) {
            return invalid(record.pathOf("loops"), "an emitter that ends has a duration");
        }
        return firings(into, record);
    }

    /// A burst fires within its emitter's loop, each time it is to, and
    /// those that come again bear no more a second than there may be.
    result::Status firings(const Emitter& into, const Record& record) const {
        const bool kLoops = into.duration > 0;
        double most = 0;
        for (std::size_t at = 0; at < into.bursts.size(); ++at) {
            const Burst& kBurst = into.bursts[at];
            const std::string kPath = record.pathOf("bursts") + "[" + std::to_string(at) + "]";
            if (kLoops && !(kBurst.time < into.duration)) {
                return invalid(kPath + ".time", "a burst comes before its emitter's loop ends");
            }
            if (kLoops && kBurst.cycles != 1 && !(kBurst.time + kBurst.interval < into.duration)) {
                return invalid(kPath + ".interval", "a burst comes again before its emitter's loop ends");
            }
            most += kBurst.maximum * ((kLoops && into.loops != 1 ? 1 / double{into.duration} : 0) +
                                      (kBurst.cycles != 1 ? 1 / double{kBurst.interval} : 0));
        }
        return within(most, limits_.burstRate, record, "bursts");
    }

    result::Status motion(Emitter& into, const Value& value, const Record& record) const {
        RAWFRAME_TRY(only(value, record, "lifetime", true, true));
        RAWFRAME_TRY(drawn(into.lifetime, value, record, "lifetime", kShortest, limits_.seconds));
        RAWFRAME_TRY(within(largestOf(into.lifetime), limits_.seconds, record, "lifetime"));
        RAWFRAME_TRY(part(into, record, "shape", &Reader::shape));
        // One that sets off at no speed goes no way.
        const bool kGoes = value.find("speed") != nullptr;
        RAWFRAME_TRY(only(value, record, "heading", kGoes));
        RAWFRAME_TRY_ASSIGN(into.heading, word(record, "heading", kHeadings, true));
        const bool kWay = kGoes && into.heading == Heading::Way;
        RAWFRAME_TRY(only(value, record, "way", kWay));
        RAWFRAME_TRY(only(value, record, "spread", kWay));
        RAWFRAME_TRY(way(into.way, record, "way"));
        RAWFRAME_TRY(real(into.spread, record, "spread", 0, std::numbers::pi));
        RAWFRAME_TRY(drawn(into.speed, value, record, "speed", 0, limits_.extent));
        RAWFRAME_TRY(within(largestOf(into.speed), limits_.extent, record, "speed"));
        // One that moves with the effect has its velocity already.
        RAWFRAME_TRY(only(value, record, "inherit", !into.attached));
        RAWFRAME_TRY(real(into.inherit, record, "inherit", 0, kMostInherited));
        RAWFRAME_TRY(vector(into.gravity, record, "gravity", limits_.extent));
        RAWFRAME_TRY(real(into.drag, record, "drag", 0, limits_.drag));
        RAWFRAME_TRY(each(record, "forces", limits_.forces, [&](const Value& one, std::string path) {
            return force(into, one, std::move(path));
        }));
        return part(into, record, "collision", &Reader::collision);
    }

    result::Status looks(Emitter& into, const Value& value, const Record& record) const {
        RAWFRAME_TRY(drawn(into.size, value, record, "size", 0, limits_.extent));
        RAWFRAME_TRY(keys(into.sizeOverLife, record, "sizeOverLife", kKeyFields, [&](Key& key, const Record& one) {
            return real(key.value, one, "value", 0, limits_.extent);
        }));
        RAWFRAME_TRY(within(largestOf(into.size) * highestOf(into.sizeOverLife), limits_.extent, record, "size"));
        RAWFRAME_TRY(color(into.color, record, "color"));
        RAWFRAME_TRY(real(into.brightness, record, "brightness", 0, limits_.brightness));
        if (value.find("brightnessParameter") != nullptr) {
            RAWFRAME_TRY_ASSIGN(into.brightnessParameter, parameterNamed(record, "brightnessParameter"));
            if (vfx_.parameters[*into.brightnessParameter].value < 0) {
                return invalid(record.pathOf("brightnessParameter"), "no light is below nought");
            }
            RAWFRAME_TRY(within(into.brightness * timesOf(into.brightnessParameter),
                                limits_.brightness,
                                record,
                                "brightnessParameter"));
        }
        const auto kKeyLook = [this](ColorKey& key, const Record& one) -> result::Status {
            RAWFRAME_TRY(color(key.color, one, "color"));
            return real(key.brightness, one, "brightness", 0, limits_.brightness);
        };
        RAWFRAME_TRY(keys(into.colorOverLife, record, "colorOverLife", kColorKeyFields, kKeyLook));
        RAWFRAME_TRY(drawn(into.angle, value, record, "angle", -2 * std::numbers::pi, 2 * std::numbers::pi));
        RAWFRAME_TRY(within(largestOf(into.angle), limits_.extent, record, "angle"));
        RAWFRAME_TRY(drawn(into.turn, value, record, "turn", -limits_.extent, limits_.extent));
        RAWFRAME_TRY(within(largestOf(into.turn), limits_.extent, record, "turn"));
        RAWFRAME_TRY(part(into, record, "flipbook", &Reader::flipbook));
        RAWFRAME_TRY(real(into.streak, record, "streak", 0, limits_.seconds));
        RAWFRAME_TRY(part(into, record, "wear", &Reader::wear));
        RAWFRAME_TRY(real(into.subsurfaceWeight, record, "subsurfaceWeight", 0, 1));
        return real(into.thickness, record, "thickness", kThinnestPuff, kThickestPuff);
    }

    result::Status emitter(const Value& value, std::string path) {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kEmitterFields, std::move(path)));
        Emitter made;
        RAWFRAME_TRY_ASSIGN(made.name, kRecord.text("name"));
        if (!machineName(made.name) || std::ranges::contains(vfx_.emitters, made.name, &Emitter::name)) {
            return invalid(kRecord.pathOf("name"), "an emitter has a machine name of its own");
        }
        RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kMaterial, kRecord.optionalText("material"));
        if (kMaterial.has_value()) {
            const std::optional<std::uint64_t> kIdentity = base::parseHex64(*kMaterial);
            if (!kIdentity.has_value() || *kIdentity == 0) {
                return invalid(kRecord.pathOf("material"), "a material is 16 lowercase hex digits, not nought");
            }
            made.material = *kIdentity;
        }
        RAWFRAME_TRY_ASSIGN(const std::int64_t kCapacity, kRecord.integer("capacity"));
        if (kCapacity < 1 || kCapacity > limits_.capacity) {
            return invalid(kRecord.pathOf("capacity"), "a capacity is one or more, within the limit");
        }
        made.capacity = static_cast<std::uint32_t>(kCapacity);
        RAWFRAME_TRY_ASSIGN(made.attached, kRecord.truth("attached", false));
        RAWFRAME_TRY(births(made, value, kRecord));
        RAWFRAME_TRY(motion(made, value, kRecord));
        RAWFRAME_TRY(looks(made, value, kRecord));
        vfx_.emitters.push_back(std::move(made));
        return {};
    }

    /// No emitter is born of itself, and one born of collisions is of an
    /// emitter whose particles collide.
    result::Status sources(const Record& record) const {
        for (std::size_t at = 0; at < vfx_.emitters.size(); ++at) {
            const std::string kPath = record.pathOf("emitters") + "[" + std::to_string(at) + "].from";
            const Emitter* each = &vfx_.emitters[at];
            if (each->from.has_value() && each->from->event == Event::Collision &&
                !vfx_.emitters[each->from->emitter].collision.has_value()) {
                return invalid(kPath, "born of an emitter whose particles do not collide");
            }
            for (std::size_t steps = 0; each->from.has_value(); ++steps) {
                if (steps == vfx_.emitters.size()) {
                    return invalid(kPath, "an emitter is born of itself");
                }
                each = &vfx_.emitters[each->from->emitter];
            }
        }
        return {};
    }

    /// Its emitters have no more particles alive together than a view
    /// draws, and those are not played too far before it is first seen.
    result::Status costs(const Record& record) const {
        std::uint64_t all = 0;
        for (std::size_t at = 0; at < vfx_.emitters.size(); ++at) {
            all += vfx_.emitters[at].capacity;
            if (all > limits_.capacity) {
                return invalid(record.pathOf("emitters") + "[" + std::to_string(at) + "].capacity",
                               "the emitters' capacities together are past the limit");
            }
        }
        if (!(double{vfx_.warmup} * static_cast<double>(all) <= limits_.warmupParticleSeconds)) {
            return invalid(record.pathOf("warmup"), "too long for as many particles as its emitters hold");
        }
        return {};
    }

    const VfxLimits& limits_;
    Vfx vfx_;
    std::vector<std::string> names_;
};

} // namespace

result::Result<Vfx> readVfx(std::string_view text, const VfxLimits& limits) {
    RAWFRAME_TRY_ASSIGN(const Value kRoot, document::parseCanonical(text));
    const Value* const kVersion = kRoot.find("formatVersion");
    if (kVersion == nullptr || kVersion->integer() != 1) {
        return invalid("formatVersion", "the format version is 1");
    }
    return Reader{limits}.read(kRoot);
}

} // namespace rawframe::vfx
