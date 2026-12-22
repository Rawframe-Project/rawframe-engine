#pragma once

// A cover document: what grows on a ground without being anyone's entity,
// such as grass, crops and flowers, as text. A client draws it around the
// camera; a server never reads it, and the simulation never asks it.
//
//     cover 1
//     seed 7
//     ring 0.32 13 17.5
//     ring 0.64 43 52
//     clear game.road 3.55
//     kind wheat
//     on wheat 1 0.76 0.92
//     on stubble 0.6 0.14 0.2
//     bare 0.52 0.8
//     draw 0 b0c3f1a2d4e59687 a1e844c906888b94
//     draw 1 77aa1c02be4d9f35 a1e844c906888b94
//     kind poppy
//     on verge 0.2 0.4 0.7
//     drift 32 0.56 0.74
//     draw 0 0c1d2e3f40516273 d42b8d7ca0f22201
//
// Clumps stand in square cells fixed to the World, at most one a cell. A
// `ring` is the side of its cells in meters, then the distances from the
// camera between which it thins out and the next takes over, the last into
// nothing. `clear` keeps every clump that many meters from the splines
// whose entity has that component of the game's.
//
// A `kind` begins what grows: the lines after it are its own. `on` names a
// layer of the ground, the share of the cells it fills where the ground is
// nothing but that layer, and the least and most a clump there stands high,
// in meters. `bare` thins it out between two steepnesses, rise over run.
// `drift` gathers it in patches about so many meters wide: a smooth noise
// from nought to one, none below the first number and all above the second.
// `draw` is a mesh and its material for a ring, by the identities the
// game's description gives them, the mesh a meter high and drawn as high as
// the clump; a ring a kind has none for goes without it, its cells left
// empty. `#` begins a comment.

#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::cover {

struct Ring {
    double cell = 1;
    /// Meters from the camera: whole up to the first, gone from the second.
    double from = 0;
    double to = 0;

    friend bool operator==(const Ring&, const Ring&) = default;
};

struct Clear {
    std::string spline;
    double meters = 0;

    friend bool operator==(const Clear&, const Clear&) = default;
};

/// A range something thins out or comes in over.
struct Range {
    double from = 0;
    double to = 0;

    friend bool operator==(const Range&, const Range&) = default;
};

struct Growth {
    std::string layer;
    double share = 1;
    double least = 0;
    double most = 0;

    friend bool operator==(const Growth&, const Growth&) = default;
};

struct Drift {
    double meters = 1;
    Range range;

    friend bool operator==(const Drift&, const Drift&) = default;
};

struct Draw {
    std::uint32_t ring = 0;
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;

    friend bool operator==(const Draw&, const Draw&) = default;
};

struct Kind {
    std::string name;
    std::vector<Growth> on;
    std::optional<Range> bare;
    std::optional<Drift> drift;
    /// How many times as wide as its meshes a clump is, between the two
    /// whatever its height. Without it, as high as it is beside the highest
    /// of its layer.
    std::optional<Range> wide;
    std::vector<Draw> draws;

    friend bool operator==(const Kind&, const Kind&) = default;
};

struct Cover {
    std::uint32_t seed = 0;
    std::vector<Ring> rings;
    std::vector<Clear> clears;
    std::vector<Kind> kinds;

    friend bool operator==(const Cover&, const Cover&) = default;
};

/// The explicit limit profile of one cover. A ring reaches at most
/// `mostReach` cells, which bounds what a frame walks.
struct CoverLimits {
    std::size_t mostRings = 4;
    std::size_t mostClears = 8;
    std::size_t mostKinds = 16;
    std::size_t mostGrowths = 16;
    /// The meshes of one kind in one ring.
    std::size_t mostDraws = 4;
    /// The layers of all kinds together, which every cell of every ring
    /// reads, and the meshes of all of them, each a draw of its own.
    std::size_t mostGrowthsInAll = 64;
    std::size_t mostDrawsInAll = 64;
    std::size_t mostNameBytes = 64;
    double leastCell = 0.05;
    double mostMeters = 10'000;
    /// How high a clump may be: never nought, which has no shape to draw.
    double leastHeight = 0.001;
    double mostHeight = 100;
    double leastWidth = 0.01;
    double mostWidth = 10;
    double mostReach = 256;
};

/// Refuses (`BadSource`, naming the line) what is not a cover document of
/// this form within `limits`: a ring at least, each reaching past the one
/// before it; a kind at least, of distinct names, each on a layer at least
/// and with a mesh for a ring at least; no line that changes nothing (a
/// share of nought, a clear of nought, a ring no kind is drawn in); so many
/// layers and meshes in all; no identity of nought; and every
/// number finite and in its range, with a range's two ends apart in floats
/// of 32 bits too, as the device has them.
[[nodiscard]] result::Result<Cover> parseCover(std::string_view text, const CoverLimits& limits = {});

/// The document `cover` is, in the form `parseCover` reads back to it.
[[nodiscard]] std::string writeCover(const Cover& cover);

} // namespace rawframe::cover
