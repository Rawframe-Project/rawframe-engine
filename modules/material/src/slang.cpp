// A surface material written as Slang: the graph's nodes as code,
// each output once, the Surface's inputs gathered into what the scene's
// `IMaterial` gives (modules/render_scene_gpu/shaders/material.slang):
// the fragment stage's surface, and the vertex stage's position offset.

#include "common.h"
#include "functions.h"
#include "parameters.h"
#include "rawframe/material/material.h"
#include "surface_graph.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::material {

namespace {

using document::Value;
using surface_graph::Carried;

/// A number as Slang reads a float: its shortest text, with a point.
std::string numberText(double value) {
    std::array<char, 32> text{};
    const auto [kEnd, kWritten] = std::to_chars(text.data(), text.data() + text.size(), static_cast<float>(value));
    static_cast<void>(kWritten);
    std::string made{text.data(), kEnd};
    if (made.find_first_of(".e") == std::string::npos) {
        made += ".0";
    }
    return made;
}

std::string_view slangType(Carried carried) {
    switch (carried) {
    case Carried::Float:
        return "float";
    case Carried::Vec2:
        return "float2";
    case Carried::Color3:
    case Carried::Vec3:
        return "float3";
    case Carried::Bool:
        return "bool";
    case Carried::Vec4:
    case Carried::Color4:
        return "float4";
    case Carried::Texture2d:
        return "Texture2D";
    case Carried::Int:
        return "int";
    }
    return "float";
}

/// A literal of `count` numbers, a float for one.
std::string literalText(const std::array<double, 4>& literal, std::size_t count) {
    if (count == 1) {
        return numberText(literal[0]);
    }
    std::string made = "float" + std::to_string(count) + "(";
    for (std::size_t at = 0; at < count; ++at) {
        made += (at == 0 ? "" : ", ") + numberText(literal.at(at));
    }
    return made + ")";
}

std::size_t channelsOf(Carried carried);

/// A literal of `carried`'s type: a bool's word, an int's digits,
/// or `literalText`'s numbers.
std::string valueText(Carried carried, const std::array<double, 4>& literal) {
    if (carried == Carried::Bool) {
        return literal[0] != 0 ? "true" : "false";
    }
    if (carried == Carried::Int) {
        return std::to_string(static_cast<std::int64_t>(literal[0]));
    }
    return literalText(literal, channelsOf(carried));
}

std::size_t channelsOf(Carried carried) {
    return carried == Carried::Float || carried == Carried::Int || carried == Carried::Bool ? 1
           : carried == Carried::Vec2                                                       ? 2
           : carried == Carried::Vec4 || carried == Carried::Color4                         ? 4
                                                                                            : 3;
}

/// The scene's own material slots, by name: where the first textures the
/// fragment stage reads are bound.
constexpr std::array<std::string_view, 4> kSlots = {"base", "packed", "emission", "normal"};

/// The slots' first in the scene's table, a texture and its sampler each.
constexpr std::uint32_t kFirstSlot = 10;

/// A texture as the code names it: one of the scene's slots, or its place
/// among what its stage reads, which the material's own table holds.
std::string nameOf(std::span<const ProgramTexture> textures, std::size_t at) {
    if (textures[at].stage == TextureStage::Vertex) {
        return "vertex" + std::to_string(at);
    }
    return at < kSlots.size() ? std::string{kSlots.at(at)} : "fragment" + std::to_string(at);
}

/// A texel read at whole numbers, held to a level there is and wrapped or
/// held to its edge, so no backend is asked for one outside, which each
/// answers its own way.
constexpr std::string_view kTexelHelper = R"(// A texel of a texture's level and the level's size, `at` wrapped where it
// repeats and held to its edge where it does not.
float4 rawframeTexel(Texture2D read, float2 at, float level, bool repeats, out float2 size)
{
    uint width;
    uint height;
    uint levels;
    read.GetDimensions(0, width, height, levels);
    const uint held = uint(clamp(level, 0.0, float(levels - 1u)));
    read.GetDimensions(held, width, height, levels);
    const int2 whole = int2(floor(clamp(at, -1048576.0, 1048576.0)));
    const int2 most = int2(int(width), int(height));
    size = float2(most);
    const int2 within = repeats ? ((whole % most) + most) % most : clamp(whole, int2(0, 0), most - int2(1, 1));
    return read.Load(int3(within, int(held)));
}
)";

/// Which of a quality switch's inputs a quality takes (`kSwitchInputs`'
/// order: default, high, low, medium).
std::size_t switchInputOf(Quality quality) {
    return quality == Quality::High ? 1 : quality == Quality::Low ? 2 : 3;
}

/// What a graph computes for the input `name`, held to the range its literals
/// keep: a roughness under nought or a metalness over one is no surface, and a
/// thin wall would give back more light than falls on it. The surface's own
/// colors stay as they are given.
std::string heldText(std::string_view name, std::string expression) {
    double lowest = 0;
    double highest = 1;
    if (const Parameter* kParameter = parameterNamed(name); kParameter != nullptr) {
        if (kParameter->channels != 1) {
            return expression;
        }
        lowest = kParameter->lowest;
        highest = kParameter->highest;
    } else if (const GroupInput* kGroup = groupInputNamed(name); kGroup != nullptr) {
        if (kGroup->kind == GroupKind::Distance) {
            return "max(" + expression + ", 0.0)";
        }
        if (kGroup->kind != GroupKind::Unit && kGroup->kind != GroupKind::Signed && kGroup->kind != GroupKind::Color) {
            return expression;
        }
        lowest = kGroup->kind == GroupKind::Signed ? -1 : 0;
    } else {
        return expression;
    }
    return lowest == 0 && highest == 1
               ? "saturate(" + expression + ")"
               : "clamp(" + expression + ", " + numberText(lowest) + ", " + numberText(highest) + ")";
}

/// Where code is written: the fragment stage's `evaluate`, at a `Point`,
/// or the vertex stage's `offset`, at a `Placed`, where a texture is
/// read at a level the graph names.
enum class Stage : std::uint8_t {
    Fragment,
    Vertex
};

/// What a graph's writer and the writers of the functions it calls write
/// together: the statements, the textures bound and the inputs giving
/// them, the helper functions called, and the next name.
struct Code {
    std::string statements;
    std::vector<ProgramTexture> textures;
    std::vector<std::string_view> helpers;
    /// Each inline-Slang node's function, by its name.
    std::vector<std::pair<std::string, std::string>> inlined;
    /// Which of its mesh's sets of values it reads.
    std::array<bool, 2> values{};
    /// Whether it reads its model's rows, by a transform from or to its space.
    bool rows = false;
    /// What the vertex stage hands the fragment stage for it, evenly between
    /// the vertices and the same all over a triangle: four numbers each.
    std::array<std::string, 2> handed{};
    std::array<std::size_t, 2> given{};
    std::size_t next = 0;
};

class Writer;

/// A function called, and the writer writing its nodes in its caller's
/// code.
struct Called {
    functions::Call call;
    std::unique_ptr<Writer> writer;
};

/// The code a graph is written as: its statements, each node output's
/// expression once made, and the textures bound so far.
class Writer {
public:
    Writer(const graph::Document& surface, Quality quality, Stage stage)
        : surface_(surface), quality_(quality), at_(stage == Stage::Fragment ? "point" : "placed"),
          own_(std::make_unique<Code>()), code_(own_.get()) {
    }

    /// A function's writer, adding to `caller`'s code, each of the
    /// function's inputs the expression `bindings` gives it, each
    /// texture input the texture `textures` does.
    Writer(const graph::Document& function,
           Writer& caller,
           std::map<std::string, std::string, std::less<>> bindings,
           std::vector<functions::GivenTexture> textures)
        : surface_(function), quality_(caller.quality_), at_(caller.at_), code_(caller.code_),
          bindings_(std::move(bindings)), textures_(std::move(textures)), bound_(true) {
    }

    /// Has `vertex` write what the graph's `from_vertex` nodes work out, and where
    /// the pixel lies in its model, for a graph that `handsPlace` (below).
    void workedOutBy(Writer& vertex, bool handsPlace) noexcept {
        vertex_ = &vertex;
        handsPlace_ = handsPlace;
    }

    /// The expression of the output a connection names, its node's code
    /// written first if it is not yet.
    result::Result<std::string> outputOf(const graph::Connection& from) {
        const graph::Node* kNode = nodeOf(surface_, from.node);
        if (kNode == nullptr || !surface_graph::known(*kNode)) {
            return unsupported("a generated material's nodes are of the types this family knows");
        }
        const std::string_view kType = surface_graph::typeOf(*kNode);
        if (at_ == "placed" && kType == kNormalMapType) {
            return unsupported("a material's vertex stage bends no normal in generation 1");
        }
        if (kType == kWorldPositionType) {
            return at_ + ".position";
        }
        if (kType == kWorldNormalType) {
            return at_ + ".normal";
        }
        if (kType == kViewDirectionType) {
            return at_ + ".view";
        }
        if (kType == kWorldTangentType) {
            // A vertex is placed before its tangent is turned with it.
            if (at_ == "placed") {
                return unsupported("a material's vertex stage reads no tangent in generation 1");
            }
            return std::string{"point.tangent.xyz"};
        }
        if (kType == kVertexColorType) {
            return at_ + (from.output == "alpha" ? ".color.a" : ".color.rgb");
        }
        if (kType == kVertexValuesType) {
            RAWFRAME_TRY_ASSIGN(const std::uint32_t kSet, surface_graph::valuesIn(*kNode));
            code_->values.at(kSet) = true;
            return at_ + ".values" + std::to_string(kSet) + (from.output == "color" ? ".rgb" : "");
        }
        if (kType == kFromVertexType) {
            return handedOutput(*kNode);
        }
        if (kType == kSeparate2Type) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Operand kIn, surface_graph::separate2In(surface_, *kNode));
            RAWFRAME_TRY_ASSIGN(const std::string kInText, operandText(kIn));
            return "(" + kInText + ")." + from.output;
        }
        if (kType == kSwizzleType) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Swizzle kSwizzle, surface_graph::swizzleIn(surface_, *kNode));
            RAWFRAME_TRY_ASSIGN(const std::string kInText, operandText(kSwizzle.in));
            return "(" + kInText + ")." + kSwizzle.pattern;
        }
        if (kType == kParameterType) {
            // Its vector after the material's blob's nine; in a
            // function, what its caller gives it.
            RAWFRAME_TRY_ASSIGN(const surface_graph::InterfaceInput kInput,
                                surface_graph::parameterIn(surface_, *kNode));
            if (bound_) {
                return "(" + bindings_.find(kInput.name)->second + ")";
            }
            constexpr std::array<std::string_view, 5> kWidths = {"", ".x", ".xy", ".xyz", ""};
            const std::string kRead = "materials[blobOf(" + at_ + ".material) + " + std::to_string(9 + kInput.slot) +
                                      "u]" + std::string{kWidths.at(channelsOf(kInput.carried))};
            // An int or a bool held as a float, exactly.
            if (kInput.carried == Carried::Int) {
                return "int(" + kRead + ")";
            }
            if (kInput.carried == Carried::Bool) {
                return "(" + kRead + " != 0.0)";
            }
            return kRead;
        }
        if (functions::isFunction(kType)) {
            return calledOutput(*kNode, from);
        }
        if (kType == kInlineSlangType) {
            return inlinedOutput(*kNode, from);
        }
        if (kType == kStaticSwitchType) {
            // The branch its switch takes, alone written.
            RAWFRAME_TRY_ASSIGN(const surface_graph::SwitchChoice kChoice,
                                surface_graph::staticSwitchIn(surface_, *kNode));
            return operandText(kChoice.taken ? kChoice.on : kChoice.off);
        }
        if (kType == kFrontFacingType) {
            // A vertex has no face yet.
            if (at_ == "placed") {
                return unsupported("a material's vertex stage reads no face in generation 1");
            }
            return std::string{"point.front"};
        }
        if (kType == kConstantType) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Operand kConstant, surface_graph::constantIn(*kNode));
            return operandText(kConstant);
        }
        if (kType == kTimeType) {
            // Whole seconds and the fraction left: wrapped at a
            // whole period before they are added, so a material reads a
            // time days long as finely as one a minute long.
            RAWFRAME_TRY_ASSIGN(const std::uint32_t kPeriod, surface_graph::timeIn(*kNode));
            if (kPeriod == 0) {
                return "(" + at_ + ".time.x + " + at_ + ".time.y)";
            }
            return "(fmod(" + at_ + ".time.x, " + numberText(kPeriod) + ") + " + at_ + ".time.y)";
        }
        if (kType == kSampleTexture2dType || kType == kTexel2dType) {
            RAWFRAME_TRY_ASSIGN(const std::string kTexel, texelOf(*kNode, from.node));
            return kTexel + (from.output == "alpha" ? ".a" : from.output == "size" ? "Size" : ".rgb");
        }
        if (kType == kSeparate4Type) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Operand kIn, surface_graph::separate4In(surface_, *kNode));
            RAWFRAME_TRY_ASSIGN(const std::string kInText, operandText(kIn));
            return "(" + kInText + ")." + from.output;
        }
        if (kType == kSeparate3Type) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Operand kIn, surface_graph::separate3In(surface_, *kNode));
            RAWFRAME_TRY_ASSIGN(const std::string kInText, operandText(kIn));
            return "(" + kInText + ")." + from.output;
        }
        if (kType == kUvType) {
            RAWFRAME_TRY_ASSIGN(const std::uint32_t kChannel, surface_graph::uvIn(*kNode));
            if (kChannel != 0) {
                return unsupported("a generated material reads a mesh's first coordinates only");
            }
            return at_ + ".uv";
        }
        if (kType == kWindType && from.output == "drift") {
            return at_ + ".drift";
        }
        if (const auto kMade = made_.find(from.node); kMade != made_.end()) {
            return kMade->second;
        }
        std::string expression;
        Carried carried = Carried::Float;
        if (surface_graph::math(kType)) {
            // The node's code with its inputs in place: in a call, a
            // float input made the out's vector.
            const surface_graph::MathNode& kShape = *surface_graph::mathNodeOf(kType);
            RAWFRAME_TRY_ASSIGN(const surface_graph::MathInputs kMath, surface_graph::mathInputsOf(surface_, *kNode));
            carried = kMath.out.value_or(Carried::Float);
            // Over ints, the code an int takes.
            expression = std::string{carried == Carried::Int && kShape.rule != surface_graph::Rule::Choice
                                         ? *surface_graph::wholeCodeOf(kType)
                                         : kShape.code};
            for (const std::string_view kHelper : kShape.helpers) {
                if (!kHelper.empty() && std::ranges::find(code_->helpers, kHelper) == code_->helpers.end()) {
                    code_->helpers.push_back(kHelper);
                }
            }
            for (std::size_t at = 0; at < kMath.count; ++at) {
                const surface_graph::Operand& kInput = kMath.inputs.at(at);
                RAWFRAME_TRY_ASSIGN(std::string text, operandText(kInput));
                if (kShape.call && carried != Carried::Float && kInput.carried == Carried::Float) {
                    text = std::string{slangType(carried)} + "(" + text + ")";
                }
                const std::string kPlace = "$" + std::to_string(at);
                for (std::size_t found = expression.find(kPlace); found != std::string::npos;
                     found = expression.find(kPlace, found + text.size())) {
                    expression.replace(found, kPlace.size(), text);
                }
            }
        } else if (kType == kCompareType) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Compare kCompare, surface_graph::compareIn(surface_, *kNode));
            RAWFRAME_TRY_ASSIGN(const std::string kA, operandText(kCompare.a));
            RAWFRAME_TRY_ASSIGN(const std::string kB, operandText(kCompare.b));
            expression = kA + " " + std::string{kCompare.symbol} + " " + kB;
            carried = Carried::Bool;
        } else if (kType == kWindType) {
            RAWFRAME_TRY_ASSIGN(const std::optional<surface_graph::Operand> kPosition,
                                surface_graph::windIn(surface_, *kNode));
            carried = Carried::Vec2;
            // What places plants has worked it out at their foot already.
            RAWFRAME_TRY_ASSIGN(const bool kOrigin, atOrigin(kPosition));
            if (at_ == "placed" && kOrigin) {
                expression = "windAtOrigin(placed)";
            } else {
                std::string place = at_ + ".position";
                if (kPosition.has_value()) {
                    RAWFRAME_TRY_ASSIGN(place, operandText(*kPosition));
                }
                expression = "windAt(" + at_ + ".wind, " + at_ + ".drift, (" + place + ").xz) + airAt(" + at_ +
                             ".air, " + place + ").xz";
            }
        } else if (kType == kTransformType) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Transform kTransform,
                                surface_graph::transformIn(surface_, *kNode));
            // A vertex has no tangent frame yet.
            if (at_ == "placed" && (kTransform.from == "tangent" || kTransform.to == "tangent")) {
                return unsupported("a material's vertex stage reads no tangent in generation 1");
            }
            if (handsPlace(kTransform)) {
                return handedPlace(from);
            }
            RAWFRAME_TRY_ASSIGN(const std::string kIn, operandText(kTransform.in));
            // Through the World's axes: from the space given, then to
            // the one asked.
            const std::string kKind = kTransform.kind == "point"    ? "kPoint"
                                      : kTransform.kind == "vector" ? "kVector"
                                                                    : "kNormal";
            const std::string kSpaces = at_ + ".spaces";
            code_->rows = code_->rows || kTransform.from == "object" || kTransform.to == "object";
            const std::string kFrame = at_ + ".normal, " + at_ + ".tangent";
            std::string world = kIn;
            if (kTransform.from == "object") {
                world = "fromObject(" + kSpaces + ", " + kIn + ", " + kKind + ")";
            } else if (kTransform.from == "view") {
                world = "fromView(" + kSpaces + ", " + kIn + ", " + kKind + ")";
            } else if (kTransform.from == "tangent") {
                world = "fromTangent(" + kFrame + ", " + kIn + ", " + kKind + ")";
            }
            expression = world;
            carried = Carried::Vec3;
            if (kTransform.to == "object") {
                expression = "toObject(" + kSpaces + ", " + world + ", " + kKind + ")";
            } else if (kTransform.to == "view") {
                expression = "toView(" + kSpaces + ", " + world + ", " + kKind + ")";
            } else if (kTransform.to == "tangent") {
                expression = "toTangent(" + kFrame + ", " + world + ", " + kKind + ")";
            } else if (kTransform.to == "clip") {
                expression = "toClip(" + kSpaces + ", " + world + ")";
                carried = Carried::Vec4;
            }
        } else if (kType == kCombine3Type || kType == kCombine2Type || kType == kCombine4Type) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Combined kParts, surface_graph::combineIn(surface_, *kNode));
            expression = "float" + std::to_string(kParts.count) + "(";
            for (std::size_t at = 0; at < kParts.count; ++at) {
                RAWFRAME_TRY_ASSIGN(const std::string kPart, operandText(kParts.parts.at(at)));
                expression += (at == 0 ? "" : ", ") + kPart;
            }
            expression += ")";
            carried = kParts.count == 2 ? Carried::Vec2 : kParts.count == 3 ? Carried::Vec3 : Carried::Vec4;
        } else if (kType == kQualitySwitchType) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::Switch kSwitch, surface_graph::switchIn(surface_, *kNode));
            const std::optional<surface_graph::Operand>& kChosen = kSwitch.inputs.at(switchInputOf(quality_));
            RAWFRAME_TRY_ASSIGN(expression, operandText(kChosen.has_value() ? *kChosen : *kSwitch.inputs[0]));
            carried = kSwitch.out.value_or(Carried::Float);
        } else if (kType == kNormalMapType) {
            RAWFRAME_TRY_ASSIGN(const surface_graph::NormalMap kMap, surface_graph::normalMapIn(surface_, *kNode));
            RAWFRAME_TRY_ASSIGN(const std::string kIn, operandText(kMap.in));
            // The tangent-space normal across the tangent frame, its
            // x and y scaled, as the blob's normal texture bends it.
            const std::string kName = name();
            code_->statements += "        float3 " + kName + "Bent = " + kIn + " * 2.0 - 1.0;\n";
            code_->statements += "        " + kName + "Bent.xy *= " + numberText(kMap.scale) + ";\n";
            code_->statements += "        const float3 " + kName +
                                 "Across = normalize(point.tangent.xyz - point.normal * dot(point.normal, "
                                 "point.tangent.xyz));\n";
            code_->statements +=
                "        const float3 " + kName + "Up = cross(point.normal, " + kName + "Across) * point.tangent.w;\n";
            expression = "normalize(" + kName + "Across * " + kName + "Bent.x + " + kName + "Up * " + kName +
                         "Bent.y + point.normal * " + kName + "Bent.z)";
            carried = Carried::Vec3;
        } else {
            return unsupported("a generated material's nodes are of the types this family knows");
        }
        const std::string kName = name();
        code_->statements +=
            "        const " + std::string{slangType(carried)} + " " + kName + " = " + expression + ";\n";
        made_.emplace(from.node, kName);
        return kName;
    }

    [[nodiscard]] const std::string& statements() const noexcept {
        return code_->statements;
    }

    /// The functions the written code calls, each before those that call
    /// it.
    [[nodiscard]] const std::vector<std::string_view>& helpers() const noexcept {
        return code_->helpers;
    }

    [[nodiscard]] const std::vector<std::pair<std::string, std::string>>& inlined() const noexcept {
        return code_->inlined;
    }

    [[nodiscard]] const std::array<bool, 2>& values() const noexcept {
        return code_->values;
    }

    [[nodiscard]] bool rows() const noexcept {
        return code_->rows;
    }

    /// What the vertex stage works out for it, a vector's parts each, evenly
    /// and flat; empty for none.
    [[nodiscard]] const std::array<std::string, 2>& handed() const noexcept {
        return code_->handed;
    }

    /// How many numbers each of the two is.
    [[nodiscard]] const std::array<std::size_t, 2>& given() const noexcept {
        return code_->given;
    }

    /// Whether `place` is the model's origin brought to the World.
    result::Result<bool> atOrigin(const std::optional<surface_graph::Operand>& place) const {
        const graph::Node* const kFrom =
            place.has_value() && place->from.has_value() ? nodeOf(surface_, place->from->node) : nullptr;
        if (kFrom == nullptr || surface_graph::typeOf(*kFrom) != kTransformType) {
            return false;
        }
        RAWFRAME_TRY_ASSIGN(const surface_graph::Transform kTransform, surface_graph::transformIn(surface_, *kFrom));
        return kTransform.from == "object" && kTransform.to == "world" && kTransform.kind == "point" &&
               !kTransform.in.from.has_value() && kTransform.in.literal == std::array<double, 4>{};
    }

    /// What the stage reads, in the order it first does.
    [[nodiscard]] const std::vector<ProgramTexture>& textures() const noexcept {
        return code_->textures;
    }

private:
    /// Whether it asks where the pixel lies in its model, which runs evenly between
    /// the vertices, so the vertex stage hands those three numbers on in place of the
    /// rows' twelve.
    [[nodiscard]] bool handsPlace(const surface_graph::Transform& transform) const {
        if (!handsPlace_ || transform.from != "world" || transform.to != "object" || transform.kind != "point" ||
            !transform.in.from.has_value()) {
            return false;
        }
        const graph::Node* kIn = nodeOf(surface_, transform.in.from->node);
        return kIn != nullptr && surface_graph::typeOf(*kIn) == kWorldPositionType;
    }

    /// That place, handed on once whatever nodes ask for it.
    result::Result<std::string> handedPlace(const graph::Connection& asked) {
        std::string& handed = code_->handed[0];
        if (handed.empty()) {
            RAWFRAME_TRY_ASSIGN(handed, vertex_->outputOf(asked));
            code_->given[0] = 3;
        }
        return std::string{"point.handedEven.xyz"};
    }

    /// A `from_vertex` node's value: in the vertex stage its input itself; in the
    /// fragment stage the numbers handed there for it.
    result::Result<std::string> handedOutput(const graph::Node& node) {
        const auto kKnown = handedAt_.find(node.id);
        if (kKnown != handedAt_.end()) {
            return kKnown->second;
        }
        RAWFRAME_TRY_ASSIGN(const surface_graph::FromVertex kAsked, surface_graph::fromVertexIn(surface_, node));
        if (at_ == "placed") {
            return operandText(kAsked.in);
        }
        if (vertex_ == nullptr || !kAsked.in.carried.has_value()) {
            return unsupported("a function's from_vertex node waits for a later generation");
        }
        const std::size_t kWay = kAsked.flat ? 1 : 0;
        const std::size_t kWide = channelsOf(*kAsked.in.carried);
        std::size_t& given = code_->given.at(kWay);
        if (given + kWide > 4) {
            return unsupported("a material's from_vertex nodes hand four numbers evenly and four flat at the most");
        }
        RAWFRAME_TRY_ASSIGN(const std::string kWorked, vertex_->operandText(kAsked.in));
        std::string& handed = code_->handed.at(kWay);
        handed += (handed.empty() ? "" : ", ") + kWorked;
        const std::string kRead = std::string{kAsked.flat ? "point.handedFlat." : "point.handedEven."} +
                                  std::string{"xyzw"}.substr(given, kWide);
        given += kWide;
        handedAt_.emplace(node.id, kRead);
        return kRead;
    }

    result::Result<std::string> operandText(const surface_graph::Operand& operand) {
        if (operand.from.has_value()) {
            return outputOf(*operand.from);
        }
        return valueText(operand.carried.value_or(Carried::Float), operand.literal);
    }

    /// A texture node's texel, read once a node: the texture bound at the
    /// stage's next place, or the one it was bound at already.
    result::Result<std::string> texelOf(const graph::Node& node, graph::NodeId id) {
        if (const auto kMade = made_.find(id); kMade != made_.end()) {
            return kMade->second;
        }
        RAWFRAME_TRY_ASSIGN(surface_graph::Sampling sampling, surface_graph::sampleIn(surface_, node));
        if (bound_ && sampling.input.has_value()) {
            // A function's texture input: the texture its call gives it.
            const functions::GivenTexture& kGiven = textures_.at(*sampling.input);
            sampling.texture.id = kGiven.id;
            sampling.input = kGiven.input;
        }
        const surface_graph::Sampling& kSampling = sampling;
        const bool kVertex = at_ == "placed";
        const bool kExact = kSampling.at.has_value();
        if (kVertex && !kExact && !kSampling.level.has_value()) {
            return unsupported("a texture sampled in the vertex stage names its level, since no pixel's size picks one "
                               "there");
        }
        std::string place = at_ + ".uv";
        if (kExact) {
            RAWFRAME_TRY_ASSIGN(place, operandText(*kSampling.at));
        } else if (kSampling.uv.has_value()) {
            RAWFRAME_TRY_ASSIGN(place, outputOf(*kSampling.uv));
        }
        std::string level = "0.0";
        if (kSampling.level.has_value()) {
            RAWFRAME_TRY_ASSIGN(level, operandText(*kSampling.level));
        }
        // One place a texture and sampler state, a fixed texture's apart
        // from an input's, which an instance may change, and an exact read
        // apart from a sampled one, whatever edge it is held to.
        ProgramTexture wanted{.texture = kSampling.texture,
                              .stage = kVertex ? TextureStage::Vertex : TextureStage::Fragment,
                              .read = kExact ? TextureRead::Texel : TextureRead::Sampled,
                              .input = kSampling.input.has_value() ? static_cast<std::uint8_t>(*kSampling.input + 1)
                                                                   : std::uint8_t{0}};
        if (kExact) {
            wanted.texture.address = Address::Repeat;
        }
        std::vector<ProgramTexture>& textures = code_->textures;
        const auto kAt = static_cast<std::size_t>(std::ranges::find(textures, wanted) - textures.begin());
        if (kAt == textures.size()) {
            textures.push_back(wanted);
        }
        const std::string kSlot = nameOf(textures, kAt);
        const std::string kName = name();
        if (kExact) {
            if (std::ranges::find(code_->helpers, kTexelHelper) == code_->helpers.end()) {
                code_->helpers.push_back(kTexelHelper);
            }
            code_->statements += "        float2 " + kName + "Size;\n        const float4 " + kName +
                                 " = rawframeTexel(" + kSlot + "Texture, " + place + ", " + level + ", " +
                                 (kSampling.texture.address == Address::Repeat ? "true" : "false") + ", " + kName +
                                 "Size);\n";
        } else if (kSampling.level.has_value()) {
            code_->statements += "        const float4 " + kName + " = " + kSlot + "Texture.SampleLevel(" + kSlot +
                                 "Sampler, " + place + ", " + level + ");\n";
        } else {
            code_->statements += "        const float4 " + kName + " = " + kSlot + "Texture.Sample(" + kSlot +
                                 "Sampler, " + place + ");\n";
        }
        made_.emplace(id, kName);
        return kName;
    }

    /// A call's output: its function written in this code once a call, each
    /// of its inputs what the call gives it, its default, or the stream it
    /// defaults to.
    result::Result<std::string> calledOutput(const graph::Node& node, const graph::Connection& from) {
        std::unique_ptr<Called>& called = calls_[from.node];
        if (called == nullptr) {
            RAWFRAME_TRY_ASSIGN(functions::Call call, functions::callIn(surface_, node));
            std::map<std::string, std::string, std::less<>> bindings;
            for (std::size_t at = 0; at < call.function.inputs.size(); ++at) {
                const surface_graph::InterfaceInput& kInput = call.function.inputs[at];
                std::string text;
                if (kInput.carried == Carried::Texture2d) {
                    continue;
                }
                if (call.given[at].has_value()) {
                    RAWFRAME_TRY_ASSIGN(text, operandText(*call.given[at]));
                } else if (!kInput.stream.empty()) {
                    constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kFields = {
                        {{"uv", ".uv"},
                         {"world_position", ".position"},
                         {"world_normal", ".normal"},
                         {"view_direction", ".view"}}};
                    text = at_ + std::string{std::ranges::find(kFields,
                                                               kInput.stream,
                                                               &std::pair<std::string_view, std::string_view>::first)
                                                 ->second};
                } else {
                    text = valueText(kInput.carried, kInput.initial);
                }
                bindings.emplace(std::string{kInput.name}, std::move(text));
            }
            called = std::make_unique<Called>(Called{.call = std::move(call)});
            called->writer = std::make_unique<Writer>(
                called->call.function.document, *this, std::move(bindings), called->call.textures);
        }
        const auto kOutput = std::ranges::find(called->call.function.outputs, from.output, &functions::Output::name);
        if (kOutput == called->call.function.outputs.end()) {
            return invalid("a connection names an output its node has");
        }
        return called->writer->operandText(kOutput->from);
    }

    /// An inline-Slang node's output: its body written once a
    /// material as a function of its declared inputs and outputs, called
    /// once a node, each output a variable the call fills.
    result::Result<std::string> inlinedOutput(const graph::Node& node, const graph::Connection& from) {
        RAWFRAME_TRY_ASSIGN(const surface_graph::Inline kInline, surface_graph::inlineIn(surface_, node));
        if (std::ranges::find(kInline.outputs, from.output, &surface_graph::Pin::name) == kInline.outputs.end()) {
            return invalid("a connection names an output its node has");
        }
        if (const auto kMade = made_.find(from.node); kMade != made_.end()) {
            return kMade->second + "_" + from.output;
        }
        if (at_ == "point" ? !kInline.fragment : !kInline.vertex) {
            return invalid("an inline Slang node is written in the stages it declares alone");
        }
        std::array<char, 17> id{};
        std::snprintf(id.data(), id.size(), "%016llx", static_cast<unsigned long long>(node.id));
        const std::string kFunction = "rawframeInline" + std::string{id.data()};
        std::string parameters;
        for (const surface_graph::Pin& kPin : kInline.inputs) {
            parameters += (parameters.empty() ? "" : ", ") + std::string{"in "} + std::string{slangType(kPin.carried)} +
                          " " + std::string{kPin.name};
        }
        for (const surface_graph::Pin& kPin : kInline.outputs) {
            parameters += (parameters.empty() ? "" : ", ") + std::string{"out "} +
                          std::string{slangType(kPin.carried)} + " " + std::string{kPin.name};
        }
        if (std::ranges::find(code_->inlined, kFunction, &std::pair<std::string, std::string>::first) ==
            code_->inlined.end()) {
            code_->inlined.emplace_back(
                kFunction, "void " + kFunction + "(" + parameters + ")\n{\n" + std::string{kInline.body} + "\n}\n");
        }
        std::string arguments;
        for (const surface_graph::Operand& kGiven : kInline.given) {
            RAWFRAME_TRY_ASSIGN(const std::string kText, operandText(kGiven));
            arguments += (arguments.empty() ? "" : ", ") + kText;
        }
        const std::string kName = name();
        for (const surface_graph::Pin& kPin : kInline.outputs) {
            code_->statements +=
                "        " + std::string{slangType(kPin.carried)} + " " + kName + "_" + std::string{kPin.name} + ";\n";
            arguments += (arguments.empty() ? "" : ", ") + kName + "_" + std::string{kPin.name};
        }
        code_->statements += "        " + kFunction + "(" + arguments + ");\n";
        made_.emplace(from.node, kName);
        return kName + "_" + from.output;
    }

    std::string name() {
        return "v" + std::to_string(code_->next++);
    }

    const surface_graph::Graph surface_;
    Quality quality_;
    /// What the stage's function names where it is written.
    std::string at_;
    std::map<graph::NodeId, std::string> made_;
    /// The root's code, which a function's writer adds to.
    std::unique_ptr<Code> own_;
    Code* code_ = nullptr;
    /// A function's writer's inputs: each interface input's expression in
    /// its caller's code.
    std::map<std::string, std::string, std::less<>> bindings_;
    /// A function's writer's texture inputs' textures, by input slot.
    std::vector<functions::GivenTexture> textures_;
    bool bound_ = false;
    /// The vertex stage's writer, for a material's own fragment stage.
    Writer* vertex_ = nullptr;
    /// Whether that stage may hand on the place in the model by itself.
    bool handsPlace_ = false;
    /// Each `from_vertex` node's numbers, once handed.
    std::map<graph::NodeId, std::string> handedAt_;
    /// Each call's function and its writer, by the calling node.
    std::map<graph::NodeId, std::unique_ptr<Called>> calls_;
};

/// A stage's textures added to `into`, refused past `most` with their
/// count.
result::Status takeStage(std::vector<ProgramTexture>& into, const std::vector<ProgramTexture>& read, std::size_t most) {
    if (read.size() > most) {
        const bool kVertex = read.front().stage == TextureStage::Vertex;
        return unsupported("a program material reads " + std::to_string(most) + " textures at most in the " +
                           (kVertex ? "vertex" : "fragment") + " stage, and this one reads " +
                           std::to_string(read.size()));
    }
    into.insert(into.end(), read.begin(), read.end());
    return {};
}

/// The material's own table, as its module declares it and as the shader
/// toolchain reads it.
struct OwnTable {
    std::string declared;
    std::string bindings;
};

OwnTable ownTableOf(std::span<const ProgramTexture> fragment,
                    std::span<const ProgramTexture> vertex,
                    const std::array<bool, 2>& values,
                    bool rows,
                    const std::array<std::size_t, 2>& given) {
    std::vector<ProgramTexture> all{fragment.begin(), fragment.end()};
    all.insert(all.end(), vertex.begin(), vertex.end());
    const std::vector<TextureSlot> kPlaces = textureSlots(all);
    OwnTable made;
    for (std::size_t at = 0; at < all.size(); ++at) {
        const TextureSlot& kPlace = kPlaces[at];
        const bool kVertex = at >= fragment.size();
        const bool kExact = all[at].read == TextureRead::Texel;
        const std::string kName = kVertex ? nameOf(vertex, at - fragment.size()) : nameOf(fragment, at);
        const std::string kStage = kVertex ? "vertex" : "fragment";
        const auto kDeclare = [&](std::uint32_t slot, std::string_view type, std::string_view kind) {
            made.declared += "[[vk::binding(" + std::to_string(slot) + ", 1)]] " + std::string{type} + " " + kName +
                             std::string{kind} + ";\n";
        };
        const auto kBind = [&](std::uint32_t slot, std::string_view rest) {
            made.bindings += (made.bindings.empty() ? "" : ",\n ") + std::string{R"({"table": )"} +
                             std::to_string(kPlace.table) + R"(, "slot": )" + std::to_string(slot) +
                             R"(, "stages": [")" + kStage + R"("], )" + std::string{rest} + "}";
        };
        const std::string kTexture = std::string{R"("kind": "sampled_texture", "sample_type": ")"} +
                                     (kExact ? "unfilterable_float" : "float") +
                                     R"(", "view_dimension": "2d", "multisampled": false)";
        if (kPlace.table == 0) {
            // The scene's module declares it; a filter is asked of it unless
            // it is read by the texel.
            if (kExact) {
                kBind(kPlace.slot, kTexture);
            }
            continue;
        }
        kDeclare(kPlace.slot, "Texture2D", "Texture");
        kBind(kPlace.slot, kTexture);
        if (kPlace.sampler) {
            kDeclare(kPlace.slot + 1, "SamplerState", "Sampler");
            kBind(kPlace.slot + 1, R"("kind": "sampler", "sampler": "filtering")");
        }
    }
    // The vertex stage reads the mesh's values and the model's rows itself.
    for (std::size_t set = 0; set < values.size(); ++set) {
        if (values.at(set)) {
            made.bindings +=
                (made.bindings.empty() ? "" : ",\n ") + std::string{R"({"values": )"} + std::to_string(set) + "}";
        }
    }
    if (rows) {
        made.bindings += std::string{made.bindings.empty() ? "" : ",\n "} + R"({"rows": true})";
    }
    for (std::size_t way = 0; way < given.size(); ++way) {
        if (given.at(way) > 0) {
            made.bindings += (made.bindings.empty() ? "" : ",\n ") + std::string{R"({"handed": )"} +
                             std::to_string(way) + R"(, "numbers": )" + std::to_string(given.at(way)) + "}";
        }
    }
    made.declared += made.declared.empty() ? "" : "\n";
    made.bindings = made.bindings.empty() ? std::string{} : "[" + made.bindings + "]\n";
    return made;
}

} // namespace

std::vector<TextureSlot> textureSlots(std::span<const ProgramTexture> textures) {
    std::vector<TextureSlot> made;
    std::uint32_t shared = 0;
    std::uint32_t own = 0;
    for (const ProgramTexture& kTexture : textures) {
        const bool kSampled = kTexture.read == TextureRead::Sampled;
        if (kTexture.stage == TextureStage::Fragment && shared < kSlots.size()) {
            made.push_back({.table = 0, .slot = kFirstSlot + (2 * shared++)});
            continue;
        }
        made.push_back({.table = 1, .slot = own, .sampler = kSampled});
        own += kSampled ? 2 : 1;
    }
    return made;
}

namespace {

/// `document` written for its stages; with `handsPlace` where the pixel lies in its
/// model may come from the vertex stage by itself.
result::Result<GeneratedSlang> writtenFor(const graph::Document& document, Quality quality, bool handsPlace) {
    const surface_graph::Graph surface{document};
    RAWFRAME_TRY(validateSurface(surface));
    RAWFRAME_TRY_ASSIGN(const Material kStates, surface_graph::statesIn(surface_graph::statesOf(surface)));
    const graph::Node& kSurface = *surface_graph::surfaceNode(surface);
    const Value& kInputs = *kSurface.record.find("inputs");
    Writer writer{surface, quality, Stage::Fragment};
    Writer placing{surface, quality, Stage::Vertex};
    // Of a vertex the material moves, the place in the model is another; and what a
    // graph's own nodes hand on needs the room.
    writer.workedOutBy(placing,
                       handsPlace && kInputs.find("position_offset") == nullptr &&
                           std::ranges::none_of(document.nodes, [](const graph::Node& node) {
                               return surface_graph::typeOf(node) == kFromVertexType;
                           }));
    std::string offset = "float3(0.0)";
    // Each core parameter's expression: its literal, what feeds it, or its
    // default.
    std::map<std::string_view, std::string> inputs;
    for (const Parameter& kParameter : kParameters) {
        std::array<double, 4> initial{};
        initial.fill(kParameter.initial);
        inputs.emplace(kParameter.name, literalText(initial, kParameter.channels));
    }
    std::string normal = "point.normal";
    // The coat's: none, smooth, over the mesh's own normal, unless
    // given.
    inputs.emplace("coat_weight", "0.0");
    inputs.emplace("coat_roughness", "0.0");
    // The anisotropy's: none, along the tangent, unless given.
    inputs.emplace("specular_roughness_anisotropy", "0.0");
    inputs.emplace("specular_anisotropy_rotation", "0.0");
    // The transmission's: none, untinted, thin.
    inputs.emplace("transmission_weight", "0.0");
    inputs.emplace("transmission_color", "float3(1.0, 1.0, 1.0)");
    inputs.emplace("transmission_depth", "0.0");
    inputs.emplace("transmission_scatter", "float3(0.0, 0.0, 0.0)");
    inputs.emplace("geometry_thickness", "0.0");
    inputs.emplace("geometry_thin_walled", "false");
    // The subsurface's: none, OpenPBR's gray, as much back as through.
    inputs.emplace("subsurface_weight", "0.0");
    inputs.emplace("subsurface_color", "float3(0.8, 0.8, 0.8)");
    inputs.emplace("subsurface_scatter_anisotropy", "0.0");
    std::string coatNormal = "point.normal";
    for (std::size_t at = 0; at < kInputs.names().size(); ++at) {
        const std::string& kName = kInputs.names()[at];
        const Value& kValue = kInputs.items()[at];
        std::string expression;
        if (kName == "position_offset") {
            RAWFRAME_TRY_ASSIGN(offset, placing.outputOf(*graph::connectionOf(kValue)));
            continue;
        }
        if (const std::optional<graph::Connection> kFrom = graph::connectionOf(kValue); kFrom.has_value()) {
            RAWFRAME_TRY_ASSIGN(expression, writer.outputOf(*kFrom));
            expression = heldText(kName, std::move(expression));
        } else if (const GroupInput* kGroup = groupInputNamed(kName); kGroup != nullptr) {
            expression =
                kGroup->kind == GroupKind::Flag ? std::string{"true"}
                : kGroup->kind == GroupKind::Color
                    ? literalText({*kValue.items()[0].real(), *kValue.items()[1].real(), *kValue.items()[2].real(), 0},
                                  3)
                    : numberText(*kValue.real());
        } else {
            const Parameter& kParameter = *parameterNamed(kName);
            std::array<double, 4> literal{};
            for (std::size_t channel = 0; channel < kParameter.channels; ++channel) {
                literal.at(channel) = *(kParameter.channels == 1 ? kValue.real() : kValue.items()[channel].real());
            }
            expression = literalText(literal, kParameter.channels);
        }
        if (kName == "geometry_normal") {
            normal = expression;
        } else if (kName == "coat_normal") {
            coatNormal = expression;
        } else {
            inputs[kName] = expression;
        }
    }
    // One that has the model's rows for something else finds the place by them, and
    // the twelve bytes would come beside the rows and not in their stead.
    if (handsPlace && writer.rows()) {
        return writtenFor(document, quality, false);
    }
    GeneratedSlang made;
    // The functions either stage calls, once each, before the material.
    std::vector<std::string_view> helpers = writer.helpers();
    for (const std::string_view kHelper : placing.helpers()) {
        if (std::ranges::find(helpers, kHelper) == helpers.end()) {
            helpers.push_back(kHelper);
        }
    }
    std::string helped;
    for (const std::string_view kHelper : helpers) {
        helped += std::string{kHelper} + "\n";
    }
    // Then each inline-Slang node's function, once.
    std::vector<std::string_view> written;
    for (const auto* kStage : {&writer, &placing}) {
        for (const auto& [kFunction, kText] : kStage->inlined()) {
            if (std::ranges::find(written, kFunction) == written.end()) {
                written.push_back(kFunction);
                helped += kText + "\n";
            }
        }
    }
    RAWFRAME_TRY(takeStage(made.textures, writer.textures(), kFragmentTextures));
    RAWFRAME_TRY(takeStage(made.textures, placing.textures(), kVertexTextures));
    OwnTable table = ownTableOf(writer.textures(), placing.textures(), writer.values(), writer.rows(), writer.given());
    made.bindings = std::move(table.bindings);
    // What the vertex stage works out for the fragment stage, of the vertex before it
    // is moved. Its code is the offset's too, which the compiler works out once.
    std::string hands;
    for (const auto& [kPart, kGiven] :
         {std::pair{"even", &writer.handed()[0]}, std::pair{"flat", &writer.handed()[1]}}) {
        hands += std::string{"        "} + kPart + " = " +
                 (kGiven->empty() ? "float4(0.0)" : "filled(" + *kGiven + ")") + ";\n";
    }
    if (writer.handed()[0].empty() && writer.handed()[1].empty()) {
        hands.clear();
    }
    made.source = "// A surface material written by rawframe.material; generated, never edited.\n"
                  "import material;\n\n" +
                  table.declared + helped +
                  "struct Generated : IMaterial\n"
                  "{\n"
                  "    static Evaluated evaluate(Point point)\n"
                  "    {\n" +
                  writer.statements() +
                  "        Evaluated made;\n"
                  "        made.color = point.color.rgb * (" +
                  inputs.at("base_color") + ");\n        made.metalness = " + inputs.at("base_metalness") +
                  ";\n        made.specular = (" + inputs.at("specular_color") + ") * (" +
                  inputs.at("specular_weight") + ");\n        made.roughness = " + inputs.at("specular_roughness") +
                  ";\n        made.glowing = (" + inputs.at("emission_color") + ") * (" +
                  inputs.at("emission_luminance") + ");\n        made.ior = " + inputs.at("specular_ior") +
                  ";\n        made.opacity = point.color.a * (" + inputs.at("geometry_opacity") +
                  ");\n        made.occlusion = " + inputs.at("ambient_occlusion") +
                  ";\n        made.normal = " + normal + ";\n        made.coat = " + inputs.at("coat_weight") +
                  ";\n        made.coatRoughness = " + inputs.at("coat_roughness") +
                  ";\n        made.coatNormal = " + coatNormal +
                  ";\n        made.anisotropy = " + inputs.at("specular_roughness_anisotropy") +
                  ";\n        made.anisotropyRotation = " + inputs.at("specular_anisotropy_rotation") +
                  ";\n        made.transmission = " + inputs.at("transmission_weight") +
                  ";\n        made.transmissionColor = " + inputs.at("transmission_color") +
                  ";\n        made.transmissionDepth = " + inputs.at("transmission_depth") +
                  ";\n        made.transmissionScatter = " + inputs.at("transmission_scatter") +
                  ";\n        made.thickness = " + inputs.at("geometry_thickness") +
                  ";\n        made.thinWalled = " + inputs.at("geometry_thin_walled") +
                  ";\n        made.subsurface = " + inputs.at("subsurface_weight") +
                  ";\n        made.subsurfaceColor = " + inputs.at("subsurface_color") +
                  ";\n        made.subsurfaceAnisotropy = " + inputs.at("subsurface_scatter_anisotropy") +
                  ";\n        made.unlit = " + (kStates.shading == Shading::Unlit ? "true" : "false") +
                  ";\n"
                  "        return made;\n"
                  "    }\n\n"
                  "    static float3 offset(Placed placed)\n"
                  "    {\n" +
                  placing.statements() + "        return " + offset +
                  ";\n"
                  "    }\n" +
                  (hands.empty() ? std::string{}
                                 : "\n    static void hand(Placed placed, out float4 even, out float4 flat)\n"
                                   "    {\n" +
                                       placing.statements() + hands + "    }\n") +
                  "}\n\n"
                  "export struct Material : IMaterial = Generated;\n";
    made.moves = kInputs.find("position_offset") != nullptr;
    made.transmits = kInputs.find("transmission_weight") != nullptr;
    made.shading = kStates.shading;
    made.blend = kStates.blend;
    made.alphaCutoff = kStates.alphaCutoff;
    made.doubleSided = kStates.doubleSided;
    made.reachesBehind = kStates.reachesBehind;
    if (made.reachesBehind) {
        // The scene's part for it is compiled in for no other material.
        made.bindings.insert(made.bindings.empty() ? 0 : 1,
                             made.bindings.empty() ? "[{\"behind\": true}]\n" : "{\"behind\": true},\n ");
    }
    // Each interface input's default in its own vector.
    RAWFRAME_TRY_ASSIGN(const std::vector<surface_graph::InterfaceInput> kInterface,
                        surface_graph::interfaceOf(surface));
    for (const surface_graph::InterfaceInput& kInput : kInterface) {
        for (std::size_t channel = 0; channel < channelsOf(kInput.carried); ++channel) {
            made.parameters.at((kInput.slot * 4) + channel) = static_cast<float>(kInput.initial.at(channel));
        }
    }
    return made;
}

} // namespace

result::Result<GeneratedSlang> generateSlang(const graph::Document& document, Quality quality) {
    return writtenFor(document, quality, true);
}

} // namespace rawframe::material
