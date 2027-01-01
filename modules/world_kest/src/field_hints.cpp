#include "field_hints.h"

#include "description_words.h"
#include "rawframe/world_kest/layouts.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>

namespace rawframe::world_kest {

namespace {

/// The engine's hints for its own types' fields, where a game declares a
/// component of one: a color is a color wherever it is, and a body's motion
/// and shape and how a model casts are named as their modules name them, and
/// a particle emitter's, a trail's, and a beam's fields are in
/// the units model.kest gives them.
struct EngineHint {
    std::string_view type;
    std::string_view field;
    std::string_view unit;
    bool color = false;
    std::span<const std::pair<std::int64_t, std::string_view>> labels;
    std::optional<double> least;
    std::optional<double> most;
    std::string_view asset;
};

constexpr std::array<std::pair<std::int64_t, std::string_view>, 3> kMotions{
    {{0, "static"}, {1, "kinematic"}, {2, "dynamic"}}};
constexpr std::array<std::pair<std::int64_t, std::string_view>, 3> kCastings{
    {{0, "casts"}, {1, "casts_nothing"}, {2, "casts_unseen"}}};
constexpr std::array<std::pair<std::int64_t, std::string_view>, 4> kShapes2d{
    {{0, "circle"}, {1, "box"}, {2, "capsule"}, {3, "tiles"}}};
constexpr std::array<std::pair<std::int64_t, std::string_view>, 5> kShapes3d{
    {{0, "sphere"}, {1, "box"}, {2, "capsule"}, {3, "cylinder"}, {4, "mesh"}}};

const auto kEngineHints = std::to_array<EngineHint>({
    {.type = "rawframe.canvas.Sprite", .field = "color", .color = true},
    {.type = "rawframe.canvas.Sprite", .field = "texture", .asset = "texture"},
    {.type = "rawframe.canvas.Sprite", .field = "material", .asset = "material"},
    {.type = "rawframe.canvas.Tilemap", .field = "tilemap", .asset = "tilemap"},
    {.type = "rawframe.physics2d.Tiles2D", .field = "tilemap", .asset = "tilemap"},
    {.type = "rawframe.sequence.Player", .field = "sequence", .asset = "sequence"},
    {.type = "rawframe.model.Cover", .field = "cover", .asset = "cover"},
    {.type = "rawframe.model.Stand", .field = "stand", .asset = "stand"},
    {.type = "rawframe.model.LightVolume", .field = "volume", .asset = "volume"},
    {.type = "rawframe.model.Cover", .field = "thinned", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Model", .field = "mesh", .asset = "mesh"},
    {.type = "rawframe.model.Model", .field = "material", .asset = "material"},
    {.type = "rawframe.model.Casting", .field = "kind", .labels = kCastings},
    {.type = "rawframe.sound.Emitter", .field = "sound", .asset = "sound"},
    {.type = "rawframe.model.Model", .field = "color", .color = true},
    {.type = "rawframe.model.Sun", .field = "color", .color = true},
    {.type = "rawframe.model.Sun", .field = "illuminance", .unit = "lux", .least = 0.0},
    {.type = "rawframe.model.Sun", .field = "above", .unit = "lux", .least = 0.0},
    {.type = "rawframe.model.Sun", .field = "angle", .unit = "rad", .least = 0.0, .most = 0.35},
    {.type = "rawframe.model.Sky", .field = "color", .color = true},
    {.type = "rawframe.model.Sky", .field = "ground", .color = true},
    {.type = "rawframe.model.SkyLight", .field = "share", .least = 0.0},
    {.type = "rawframe.model.SkyLight", .field = "luminance", .unit = "cd/m2", .least = 0.0},
    {.type = "rawframe.model.SkyLight", .field = "above", .color = true},
    {.type = "rawframe.model.SkyLight", .field = "below", .color = true},
    {.type = "rawframe.model.ClearSky", .field = "haze", .least = 0.0, .most = 2.0},
    {.type = "rawframe.model.SkyChange", .field = "share", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.SunShadows", .field = "distance", .unit = "m", .least = 0.0, .most = 10000.0},
    {.type = "rawframe.model.SunShadows", .field = "first", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.SunDisc", .field = "share", .least = 0.0},
    {.type = "rawframe.model.SunDisc", .field = "halo", .unit = "cd/m2", .least = 0.0},
    {.type = "rawframe.model.SunDisc", .field = "spread", .unit = "rad", .least = 0.0},
    {.type = "rawframe.model.Stars", .field = "luminance", .unit = "cd/m2", .least = 0.0},
    {.type = "rawframe.model.Stars", .field = "twinkle", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Clouds", .field = "cover", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Clouds", .field = "streaks", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Clouds", .field = "size", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Clouds", .field = "height", .unit = "m"},
    {.type = "rawframe.model.Clouds", .field = "windX", .unit = "m/s"},
    {.type = "rawframe.model.Clouds", .field = "windZ", .unit = "m/s"},
    {.type = "rawframe.model.Clouds", .field = "bearing", .unit = "rad"},
    {.type = "rawframe.model.Clouds", .field = "sunlight", .least = 0.0},
    {.type = "rawframe.model.Clouds", .field = "color", .color = true},
    {.type = "rawframe.model.Fog", .field = "visibility", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Fog", .field = "depth", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Fog", .field = "mist", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Fog", .field = "mistDepth", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Fog", .field = "height", .unit = "m"},
    {.type = "rawframe.model.Fog", .field = "start", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Fog", .field = "color", .color = true},
    {.type = "rawframe.model.Fog", .field = "glow", .least = 0.0, .most = 0.95},
    {.type = "rawframe.model.Wind", .field = "velocityX", .unit = "m/s"},
    {.type = "rawframe.model.Wind", .field = "velocityZ", .unit = "m/s"},
    {.type = "rawframe.model.Wind", .field = "gust", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Wind", .field = "gustSize", .unit = "m", .least = 1.0, .most = 4096.0},
    {.type = "rawframe.model.WindSource", .field = "radius", .unit = "m", .least = 0.01, .most = 100.0},
    {.type = "rawframe.model.WindSource", .field = "length", .unit = "m", .least = 0.0, .most = 1000.0},
    {.type = "rawframe.model.WindSource", .field = "reach", .unit = "m", .least = 0.1, .most = 100.0},
    {.type = "rawframe.model.WindSource", .field = "along", .unit = "m/s", .least = -150.0, .most = 150.0},
    {.type = "rawframe.model.WindSource", .field = "outward", .unit = "m/s", .least = -150.0, .most = 150.0},
    {.type = "rawframe.model.WindSource", .field = "around", .unit = "m/s", .least = -150.0, .most = 150.0},
    {.type = "rawframe.model.WindSource", .field = "carry", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.WindSource", .field = "settle", .unit = "s", .least = 0.05, .most = 30.0},
    {.type = "rawframe.model.WindSource", .field = "spread", .unit = "m/s", .least = 0.0, .most = 100.0},
    {.type = "rawframe.model.WindSource", .field = "rough", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Bloom", .field = "intensity", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Bloom", .field = "threshold", .least = 0.0},
    {.type = "rawframe.model.LocalExposure", .field = "shadows", .least = 0.0, .most = 0.9},
    {.type = "rawframe.model.LocalExposure", .field = "highlights", .least = 0.0, .most = 0.9},
    {.type = "rawframe.model.Mirror", .field = "resolution", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.Mirror", .field = "reach", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Mirror", .field = "smallest", .least = -1.0, .most = 1.0},
    {.type = "rawframe.model.Mirror", .field = "waves", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Decal", .field = "color", .color = true},
    {.type = "rawframe.model.PointLight", .field = "color", .color = true},
    {.type = "rawframe.model.PointLight", .field = "radius", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.PointLight", .field = "drawn", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.SpotLight", .field = "color", .color = true},
    {.type = "rawframe.model.SpotLight", .field = "radius", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.SpotLight", .field = "drawn", .least = 0.0, .most = 1.0},
    {.type = "rawframe.physics2d.Body2D", .field = "motion", .labels = kMotions},
    {.type = "rawframe.physics2d.Body2D", .field = "shape", .labels = kShapes2d},
    {.type = "rawframe.physics2d.Body2D", .field = "width", .unit = "m", .least = 0.0},
    {.type = "rawframe.physics2d.Body2D", .field = "height", .unit = "m", .least = 0.0},
    {.type = "rawframe.physics2d.Body2D", .field = "friction", .least = 0.0, .most = 1.0},
    {.type = "rawframe.physics2d.Body2D", .field = "restitution", .least = 0.0, .most = 1.0},
    {.type = "rawframe.physics3d.Body3D", .field = "motion", .labels = kMotions},
    {.type = "rawframe.physics3d.Body3D", .field = "shape", .labels = kShapes3d},
    {.type = "rawframe.physics3d.Body3D", .field = "friction", .least = 0.0, .most = 1.0},
    // The game's mesh a body of shape mesh is made of.
    {.type = "rawframe.physics3d.Mesh3D", .field = "mesh", .asset = "mesh"},
    // An emitter's, a trail's, and a beam's: what each field is
    // measured in, as model.kest says it, and its colors and material.
    {.type = "rawframe.model.ParticleEmitter", .field = "material", .asset = "material"},
    {.type = "rawframe.model.Vfx", .field = "vfx", .asset = "vfx"},
    {.type = "rawframe.model.ParticleEmitter", .field = "colorStart", .color = true},
    {.type = "rawframe.model.ParticleEmitter", .field = "colorEnd", .color = true},
    {.type = "rawframe.model.Trail", .field = "material", .asset = "material"},
    {.type = "rawframe.model.Trail", .field = "colorStart", .color = true},
    {.type = "rawframe.model.Trail", .field = "colorEnd", .color = true},
    {.type = "rawframe.model.Beam", .field = "material", .asset = "material"},
    {.type = "rawframe.model.Beam", .field = "colorStart", .color = true},
    {.type = "rawframe.model.Beam", .field = "colorEnd", .color = true},
    {.type = "rawframe.model.ParticleEmitter", .field = "rate", .unit = "1/s", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "lifetime", .unit = "s", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "speed", .unit = "m/s", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "spread", .unit = "rad", .least = 0.0, .most = 3.14159},
    {.type = "rawframe.model.ParticleEmitter", .field = "radius", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "sizeStart", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "sizeEnd", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "accelerationX", .unit = "m/s2"},
    {.type = "rawframe.model.ParticleEmitter", .field = "accelerationY", .unit = "m/s2"},
    {.type = "rawframe.model.ParticleEmitter", .field = "accelerationZ", .unit = "m/s2"},
    {.type = "rawframe.model.ParticleEmitter", .field = "drag", .unit = "1/s", .least = 0.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "variation", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "inherit", .least = 0.0, .most = 1.0},
    {.type = "rawframe.model.ParticleEmitter", .field = "streak", .unit = "s", .least = 0.0},
    {.type = "rawframe.model.Trail", .field = "lifetime", .unit = "s", .least = 0.0},
    {.type = "rawframe.model.Trail", .field = "spacing", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Trail", .field = "widthStart", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Trail", .field = "widthEnd", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Beam", .field = "toX", .unit = "m"},
    {.type = "rawframe.model.Beam", .field = "toY", .unit = "m"},
    {.type = "rawframe.model.Beam", .field = "toZ", .unit = "m"},
    {.type = "rawframe.model.Beam", .field = "bendX", .unit = "m"},
    {.type = "rawframe.model.Beam", .field = "bendY", .unit = "m"},
    {.type = "rawframe.model.Beam", .field = "bendZ", .unit = "m"},
    {.type = "rawframe.model.Beam", .field = "widthStart", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Beam", .field = "widthEnd", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Beam", .field = "textureLength", .unit = "m", .least = 0.0},
    {.type = "rawframe.model.Beam", .field = "textureSpeed", .unit = "1/s"},
});

std::optional<std::int64_t> integerOf(std::string_view word) {
    std::int64_t value = 0;
    const auto kRead = std::from_chars(word.data(), word.data() + word.size(), value);
    if (word.empty() || kRead.ec != std::errc{} || kRead.ptr != word.data() + word.size()) {
        return std::nullopt;
    }
    return value;
}

} // namespace

std::optional<std::string_view> readFieldLine(std::span<const std::string_view> words, GameFieldHint& hint) {
    constexpr std::string_view kShape =
        "a field line is `field <component> <field>` and any of `range <least> <most>`, "
        "`unit <word>`, `color`, `asset <kind>`, and `labels <number> <name>...`";
    if (words.size() < 3) {
        return kShape;
    }
    hint.component = std::string{words[0]};
    hint.field = std::string{words[1]};
    bool ranged = false;
    bool united = false;
    bool labelled = false;
    bool kinded = false;
    std::size_t at = 2;
    while (at < words.size()) {
        const std::string_view kWhat = words[at++];
        if (kWhat == "range" && !ranged && at + 2 <= words.size()) {
            constexpr double kMost = std::numeric_limits<double>::max();
            hint.least = parseReal(words[at], -kMost, kMost);
            hint.most = parseReal(words[at + 1], -kMost, kMost);
            if (!hint.least.has_value() || !hint.most.has_value() || *hint.least > *hint.most) {
                return "a field's range is two numbers, the least first";
            }
            at += 2;
            ranged = true;
        } else if (kWhat == "unit" && !united && at < words.size()) {
            hint.unit = std::string{words[at++]};
            united = true;
        } else if (kWhat == "asset" && !kinded && at < words.size()) {
            // The kinds of asset a game's lines declare (assetsOf).
            constexpr std::array<std::string_view, 13> kKinds{"texture",
                                                              "mesh",
                                                              "tilemap",
                                                              "sequence",
                                                              "vfx",
                                                              "cover",
                                                              "stand",
                                                              "volume",
                                                              "material",
                                                              "sound",
                                                              "font",
                                                              "prefab",
                                                              "label"};
            if (std::ranges::find(kKinds, words[at]) == kKinds.end()) {
                return "a field's asset is a texture, mesh, tilemap, sequence, vfx, cover, stand, material, sound, "
                       "font, prefab, or label";
            }
            hint.asset = std::string{words[at++]};
            kinded = true;
        } else if (kWhat == "color" && !hint.color) {
            hint.color = true;
        } else if (kWhat == "labels" && !labelled) {
            // Pairs to the line's end or the next hint's word.
            std::set<std::int64_t> values;
            std::set<std::string_view> names;
            while (at + 1 < words.size() && integerOf(words[at]).has_value()) {
                const std::int64_t kValue = *integerOf(words[at]);
                if (!values.insert(kValue).second || !names.insert(words[at + 1]).second) {
                    return "a field's labels name each value once, each by a name of its own";
                }
                hint.labels.emplace_back(kValue, std::string{words[at + 1]});
                at += 2;
            }
            if (hint.labels.empty()) {
                return "a field's labels are a number and its name, each";
            }
            labelled = true;
        } else {
            return kShape;
        }
    }
    return std::nullopt;
}

std::vector<GameFieldHint> fieldHintsOf(const GameDescription& game, const GameComponent& component) {
    std::vector<GameFieldHint> hints;
    for (const EngineHint& kEngine : kEngineHints) {
        if (!ofEngineType(component, kEngine.type)) {
            continue;
        }
        GameFieldHint hint{.component = component.name,
                           .field = std::string{kEngine.field},
                           .least = kEngine.least,
                           .most = kEngine.most,
                           .unit = std::string{kEngine.unit},
                           .color = kEngine.color,
                           .labels = {},
                           .asset = std::string{kEngine.asset}};
        for (const auto& [kValue, kName] : kEngine.labels) {
            hint.labels.emplace_back(kValue, std::string{kName});
        }
        hints.push_back(std::move(hint));
    }
    // A game's own line says what it says of the field in place of the
    // engine's.
    for (const GameFieldHint& kGiven : game.fieldHints) {
        if (kGiven.component != component.name) {
            continue;
        }
        std::erase_if(hints, [&](const GameFieldHint& hint) {
            return hint.field == kGiven.field;
        });
        hints.push_back(kGiven);
    }
    return hints;
}

} // namespace rawframe::world_kest
