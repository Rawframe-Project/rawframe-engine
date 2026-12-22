// A terrain walked on: the navmesh baked from its mesh is where the terrain
// is sampled, in cells split along either diagonal.

#include "rawframe/navigation/navmesh.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <cstdint>

using namespace rawframe;

RAWFRAME_TEST(ATerrainsNavmeshIsWhereItIsSampled) {
    // Every cell a saddle a meter deep, its middle a meter off were it split
    // the other way.
    terrain::Ground ground;
    ground.terrain.columns = 7;
    ground.terrain.rows = 7;
    ground.terrain.cell = 4;
    for (std::int32_t sample = 0; sample < 49; ++sample) {
        ground.terrain.heights.push_back(((sample % 7) + (sample / 7)) % 2 * 1000);
    }
    const auto kMade = terrain::meshOf(ground);
    auto navmesh = navigation::Navmesh::create({});
    RAWFRAME_EXPECT(kMade.has_value() && navmesh.has_value());
    if (!kMade.has_value() || !navmesh.has_value()) {
        return;
    }
    navigation::Mesh walked;
    for (const mesh::Vector3& kPosition : kMade->positions) {
        walked.vertices.push_back({kPosition[0], kPosition[1], kPosition[2]});
    }
    walked.indices.assign(kMade->indices.begin(), kMade->indices.end());
    RAWFRAME_EXPECT((*navmesh)->bake({&walked, 1}, {.minX = 0, .minZ = 0, .maxX = 24, .maxZ = 24}).has_value());
    // The middle of each cell an agent's radius and more from the edges.
    for (int row = 1; row < 5; ++row) {
        for (int column = 1; column < 5; ++column) {
            const double kAcross = (column * 4) + 2;
            const double kAlong = (row * 4) + 2;
            const auto kHeight = terrain::heightAt(ground.terrain, kAcross, kAlong);
            const auto kNear = (*navmesh)->nearest({kAcross, kHeight.value_or(0), kAlong});
            RAWFRAME_EXPECT(kHeight.has_value() && kNear.has_value());
            if (kHeight.has_value() && kNear.has_value()) {
                RAWFRAME_EXPECT(std::abs((*kNear)[0] - kAcross) < 0.3 && std::abs((*kNear)[2] - kAlong) < 0.3 &&
                                std::abs((*kNear)[1] - *kHeight) < 0.3);
            }
        }
    }
}
