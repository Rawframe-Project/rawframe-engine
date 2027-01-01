// Animation documents cooked: each into a resource of its kind, and a graph's
// variant into the graph it makes.

#include "fixture.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/packed.h"
#include "rawframe/animation/resources.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/animation/variant.h"
#include "rawframe/content/manifest.h"
#include "rawframe/cook/animation.h"
#include "rawframe/cook/audio.h"
#include "rawframe/cook/cook.h"
#include "rawframe/cook/game.h"
#include "rawframe/cook/kest.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

using namespace rawframe;
using namespace rawframe::cook;

using namespace rawframe::cook_fixture;

RAWFRAME_TEST(AnimationDocumentsCookIntoResourcesOfTheirKind) {
    const Project kProject;
    const fs::path kRig = kProject.sources / "rig";
    const base::Bits128 kSkeletonId{0, 0xb1};
    const animation::Skeleton kSkeleton{
        .bones = {animation::Bone{.target = {1, 1}, .name = "root", .parent = std::nullopt, .bind = {}}}};
    const animation::Clip kClip{.skeleton = kSkeletonId,
                                .duration = 1.0,
                                .loop = animation::Loop::Loop,
                                .tracks = {animation::Track{.bone = {1, 1}, .keys = {animation::Key{}}}}};
    const animation::Graph kGraph{
        .parameters = {},
        .nodes = {animation::GraphNode{.id = 1, .node = animation::ClipNode{.clip = {0, 0xb2}}},
                  animation::GraphNode{.id = 2, .node = animation::OutputNode{.pose = {.node = 1}}}},
        .presentation = {}};
    const std::string kSkeletonText = *animation::writeSkeleton(kSkeleton);
    writeText(kRig / "body.rfanim", kSkeletonText);
    writeText(kRig / "walk.rfanim", *animation::writeClip(kClip));
    writeText(kRig / "moves.rfanim", *animation::writeGraph(kGraph));
    writeText(kRig / "body.rfanim.rfmeta", sidecar("000000000000000000000000000000b1", "", "rawframe.animation"));
    writeText(kRig / "walk.rfanim.rfmeta", sidecar("000000000000000000000000000000b2", "", "rawframe.animation"));
    writeText(kRig / "moves.rfanim.rfmeta", sidecar("000000000000000000000000000000b3", "", "rawframe.animation"));
    writeText(kRig / "whole.rfanim",
              *animation::writeMask(animation::Mask{.skeleton = kSkeletonId, .chains = {{.root = {1, 1}}}}));
    writeText(kRig / "whole.rfanim.rfmeta", sidecar("000000000000000000000000000000b4", "", "rawframe.animation"));
    writeText(kRig / "hair.rfanim",
              *animation::writeSprings(animation::Springs{
                  .skeleton = kSkeletonId, .chains = {animation::SpringChain{.bones = {{1, 1}, {1, 2}}}}}));
    writeText(kRig / "hair.rfanim.rfmeta", sidecar("000000000000000000000000000000ba", "", "rawframe.animation"));
    static const std::array<Importer, 2> kImporters = {animationImporter(), audioImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    RAWFRAME_EXPECT(kCook().cooked == 7);
    // Each of its kind, its text as it was.
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    std::size_t kinds = 0;
    for (const content::ManifestEntry& each : kManifest.value_or(std::vector<content::ManifestEntry>{})) {
        if (each.id.value == kSkeletonId) {
            ++kinds;
            RAWFRAME_EXPECT(each.type.value == animation::kSkeletonType &&
                            each.representation.text() == animation::kSkeletonRepresentation &&
                            readText(kProject.output / each.locator) == kSkeletonText);
        }
        kinds += each.type.value == animation::kClipType || each.type.value == animation::kGraphType ||
                         each.type.value == animation::kMaskType || each.type.value == animation::kSpringsType
                     ? 1
                     : 0;
    }
    RAWFRAME_EXPECT(kinds == 5);
    // The clip with samples for the skeleton it names, made anew when that changes.
    const auto kWalk = [&kProject] {
        const auto kEntries = content::readManifest(readText(kProject.output / "content.manifest"));
        const auto kFound = std::ranges::find(*kEntries, base::Bits128{0, 0xb2}, [](const auto& each) {
            return each.id.value;
        });
        return readText(kProject.output / kFound->locator);
    };
    const std::string kStood = kWalk();
    const auto kSampled = animation::readPackedClip(std::as_bytes(std::span{kStood}));
    RAWFRAME_EXPECT(kSampled.has_value() && kSampled->samples != nullptr);
    animation::Skeleton raised = kSkeleton;
    raised.bones[0].bind.translation = {0, 1, 0};
    writeText(kRig / "body.rfanim", *animation::writeSkeleton(raised));
    RAWFRAME_EXPECT(kCook().cooked == 2 && kWalk() != kStood);
    writeText(kRig / "body.rfanim", kSkeletonText);
    RAWFRAME_EXPECT(kCook().failures.empty() && kWalk() == kStood);
    // One cooked before its skeleton was there has its keys alone, and samples once it is.
    for (const char* const kName : {"body.rfanim", "body.rfanim.rfmeta"}) {
        fs::rename(kRig / kName, kProject.sources / ".." / kName);
    }
    RAWFRAME_EXPECT(kCook().cooked == 1 && kWalk() != kStood);
    RAWFRAME_EXPECT(kCook().cooked == 0);
    for (const char* const kName : {"body.rfanim", "body.rfanim.rfmeta"}) {
        fs::rename(kProject.sources / ".." / kName, kRig / kName);
    }
    RAWFRAME_EXPECT(kCook().failures.empty() && kWalk() == kStood);
    // One whose target cannot call the fallen back cooks, and says so, cooked now or before.
    animation::Graph falls = kGraph;
    falls.parameters = {animation::Parameter{.name = "stance", .id = 9, .type = animation::ParameterType::Int}};
    falls.nodes = {
        animation::GraphNode{.id = 1, .node = animation::ClipNode{.clip = {0, 0xb2}}},
        animation::GraphNode{
            .id = 2,
            .node =
                animation::StateMachineNode{.states = {animation::State{.name = "falls", .from = {.node = 1}},
                                                       animation::State{.name = "stands", .from = {.node = 1}}},
                                            .entry = "stands",
                                            .target = 9,
                                            .transitions = {animation::Transition{.from = "stands", .to = "falls"}}}},
        animation::GraphNode{.id = 3, .node = animation::OutputNode{.pose = {.node = 2}}}};
    writeText(kRig / "moves.rfanim", *animation::writeGraph(falls));
    for (int time = 0; time < 2; ++time) {
        const auto kDeadEnds = kCook().deadEnds;
        RAWFRAME_EXPECT(kDeadEnds.size() == 1 && kDeadEnds.begin()->first == "rig/moves.rfanim" &&
                        kDeadEnds.begin()->second == std::vector<std::string>{"0000000000000002 falls"});
    }
    // A game whose program sends it by an enum: told of the state the enum has no case for,
    // refused for the case that is no state's.
    const fs::path kGame = kProject.sources / "game";
    static const std::array<Importer, 4> kGames = {
        animationImporter(), audioImporter(), kestImporter(), gameImporter()};
    const auto kPlay = [&kProject, &kGame](std::string_view cases) {
        writeText(kGame / "g.kest",
                  "module g\n\nenum Stance {\n" + std::string{cases} +
                      "}\n\nstruct Arms {\n    stance: Stance\n}\n\nfn idle(count: i32, arms: [Arms]) {\n}\n");
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kGames});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    fs::create_directories(kGame);
    writeText(kGame / "moves.rfanim", *animation::writeGraph(falls));
    writeText(kGame / "moves.rfanim.rfmeta", sidecar("000000000000000000000000000000b7", "", "rawframe.animation"));
    writeText(kGame / "kest.project", "project g\nsource .\n");
    writeText(kGame / "kest.project.rfmeta", sidecar("000000000000000000000000000000b8", "", "rawframe.kest"));
    writeText(kGame / "g.game",
              "program g.kest\n"
              "component 1c0ffee0-0000-4000-8000-00000000a009 g.arms Arms\n"
              "system g.idle simulation idle write g.arms\n"
              "animator 5a0000000000a009 moves.rfanim parameters g.arms\n");
    writeText(kGame / "g.game.rfmeta", sidecar("000000000000000000000000000000b9", "", "rawframe.game"));
    const CookReport kTold = kPlay("    nowhere\n    falls\n");
    RAWFRAME_EXPECT(kTold.failures.empty() && kTold.unsaidStates.size() == 1 &&
                    kTold.unsaidStates.begin()->first == "game/g.game" &&
                    kTold.unsaidStates.begin()->second ==
                        std::vector<std::string>{"moves.rfanim 0000000000000002 stands"});
    for (const result::Error& failure : kTold.failures) {
        std::printf("%s\n", std::string{failure.description()}.c_str());
    }
    const CookReport kRefused = kPlay("    nowhere\n    falls\n    sits\n");
    RAWFRAME_EXPECT(kRefused.failures.size() == 1);
    for (const result::Error& failure : kRefused.failures) {
        std::string said;
        for (const auto& [kKey, kValue] : failure.context()) {
            said += std::string{kKey} + "=" + std::string{kValue} + " ";
        }
        std::printf("%s\n", said.c_str());
        RAWFRAME_EXPECT(said.contains("case=sits node=0000000000000002 names=falls, stands field=stance "));
    }
    fs::remove_all(kGame);
    writeText(kRig / "moves.rfanim", *animation::writeGraph(kGraph));
    // A variant: a graph like any other, cooked again as its own changes.
    const auto kVary = [&kRig](std::string_view graph) {
        writeText(kRig / "sneaks.rfanim",
                  *animation::writeVariant({.graph = std::string{graph}, .clips = {{1, {0, 0xb6}}}}));
    };
    const auto kCooked = [&kProject] {
        const auto kEntries = content::readManifest(readText(kProject.output / "content.manifest"));
        const auto kFound = std::ranges::find(*kEntries, base::Bits128{0, 0xb5}, [](const auto& each) {
            return each.id.value;
        });
        return kFound->type.value == animation::kGraphType ? readText(kProject.output / kFound->locator) : "";
    };
    const auto kWanted = [](animation::Graph graph) {
        std::get<animation::ClipNode>(graph.nodes[0].node).clip = {0, 0xb6};
        return *animation::writeGraph(graph);
    };
    kVary("moves.rfanim");
    writeText(kRig / "sneaks.rfanim.rfmeta", sidecar("000000000000000000000000000000b5", "", "rawframe.animation"));
    RAWFRAME_EXPECT(kCook().cooked == 1 && kCooked() == kWanted(kGraph));
    animation::Graph slower = kGraph;
    std::get<animation::ClipNode>(slower.nodes[0].node).speed = 0.5;
    writeText(kRig / "moves.rfanim", *animation::writeGraph(slower));
    RAWFRAME_EXPECT(kCook().cooked == 2 && kCooked() == kWanted(slower));
    kVary("sneaks.rfanim");
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
    kVary("moves.rfanim");
    // Not in its one form, or of no kind the importer knows: refused.
    writeText(kRig / "walk.rfanim", *animation::writeClip(kClip) + " ");
    writeText(kRig / "moves.rfanim", "{\"kind\": \"animation.pose\"}\n");
    RAWFRAME_EXPECT(kCook().failures.size() == 3);
}
