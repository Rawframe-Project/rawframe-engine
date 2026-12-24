// Column queries: the same matches and order as typed queries, handed out an
// archetype at a time by runtime ID.

#include "components.h"
#include "rawframe/test/test.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/errors.h"
#include "rawframe/world/query.h"

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

using namespace rawframe::world;
using namespace rawframe::world::testing;

RAWFRAME_TEST(ColumnQueriesMatchAsTypedQueriesDo) {
    World world{makeRegistry()};
    const Keys kKeys = keysOf(world.registry());
    std::vector<EntityHandle> entities;
    for (std::int32_t index = 0; index < 6; ++index) {
        const EntityHandle kEntity = *world.create();
        RAWFRAME_EXPECT(world.insert(kEntity, kKeys.position, Position{index, 0}).has_value());
        if (index % 2 == 0) {
            RAWFRAME_EXPECT(world.insert(kEntity, kKeys.velocity, Velocity{1, 2}).has_value());
        }
        if (index == 4) {
            RAWFRAME_EXPECT(world.insert(kEntity, kKeys.frozen, Frozen{}).has_value());
        }
        entities.push_back(kEntity);
    }
    const std::array<ColumnTerm, 3> kTerms = {ColumnTerm{kKeys.velocity.id, Access::Read},
                                              ColumnTerm{kKeys.position.id, Access::Write},
                                              ColumnTerm{kKeys.frozen.id, Access::Without}};
    auto motion = ColumnQuery::resolve(kTerms, world.registry());
    RAWFRAME_EXPECT(motion.has_value());
    if (!motion.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(motion->count(world) == 2);
    std::vector<EntityHandle> seen;
    motion->forEachChunk(world, [&seen](const ColumnChunk& chunk) {
        RAWFRAME_EXPECT(chunk.columns.size() == 2);
        auto* velocities = reinterpret_cast<const Velocity*>(chunk.columns[0]);
        auto* positions = reinterpret_cast<Position*>(chunk.columns[1]);
        for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
            positions[row].x += velocities[row].dx * 10;
            seen.push_back(chunk.entities[row]);
        }
    });
    RAWFRAME_EXPECT((seen == std::vector<EntityHandle>{entities[0], entities[2]}));
    RAWFRAME_EXPECT(world.get(entities[2], kKeys.position)->x == 12);
    RAWFRAME_EXPECT(world.get(entities[4], kKeys.position)->x == 4);

    auto typed = Query<Read<Velocity>, Write<Position>, Without<Frozen>>::resolve(world.registry());
    std::vector<EntityHandle> typedSeen;
    typed->forEach(world, [&typedSeen](EntityHandle entity, const Velocity&, Position&) {
        typedSeen.push_back(entity);
    });
    RAWFRAME_EXPECT(typedSeen == seen);
    RAWFRAME_EXPECT(motion->reads() == std::vector<rawframe::schema::ComponentRuntimeId>{kKeys.velocity.id});
    RAWFRAME_EXPECT(motion->writes() == std::vector<rawframe::schema::ComponentRuntimeId>{kKeys.position.id});
}

RAWFRAME_TEST(ColumnQueryTermsAreChecked) {
    World world{makeRegistry()};
    const Keys kKeys = keysOf(world.registry());
    const auto kRefused = [&world](std::span<const ColumnTerm> terms) {
        auto query = ColumnQuery::resolve(terms, world.registry());
        return !query.has_value() && query.error().code() == code(WorldError::InvalidQueryTerm);
    };
    const std::array<ColumnTerm, 1> kTagRead = {ColumnTerm{kKeys.frozen.id, Access::Read}};
    const std::array<ColumnTerm, 2> kTwice = {ColumnTerm{kKeys.position.id, Access::Read},
                                              ColumnTerm{kKeys.position.id, Access::Write}};
    const std::array<ColumnTerm, 1> kUnknown = {ColumnTerm{rawframe::schema::ComponentRuntimeId{99}, Access::Read}};
    RAWFRAME_EXPECT(kRefused(kTagRead));
    RAWFRAME_EXPECT(kRefused(kTwice));
    RAWFRAME_EXPECT(kRefused(kUnknown));
    const std::array<ColumnTerm, 1> kTagFilter = {ColumnTerm{kKeys.frozen.id, Access::With}};
    RAWFRAME_EXPECT(ColumnQuery::resolve(kTagFilter, world.registry()).has_value());
}

RAWFRAME_TEST(PlainDataIsDescribed) {
    RAWFRAME_EXPECT(rawframe::schema::describeComponent<Position>().plainData);
    RAWFRAME_EXPECT(!rawframe::schema::describeComponent<Tracked>().plainData);
}

RAWFRAME_TEST(AChunksVersionMovesOnlyWhenItCouldHaveChanged) {
    // Reading leaves it; a Write term, a mutable get, a value inserted
    // over one, and a row that comes or goes each move it. Another
    // archetype's chunk is not moved by any of them.
    World world{makeRegistry()};
    const Keys kKeys = keysOf(world.registry());
    const EntityHandle kFirst = *world.create();
    const EntityHandle kSecond = *world.create();
    const EntityHandle kElsewhere = *world.create();
    RAWFRAME_EXPECT(world.insert(kFirst, kKeys.position, Position{1, 0}).has_value() &&
                    world.insert(kSecond, kKeys.position, Position{2, 0}).has_value() &&
                    world.insert(kElsewhere, kKeys.position, Position{3, 0}).has_value() &&
                    world.insert(kElsewhere, kKeys.velocity, Velocity{1, 1}).has_value());
    const std::array<ColumnTerm, 2> kRead = {ColumnTerm{kKeys.position.id, Access::Read},
                                             ColumnTerm{kKeys.velocity.id, Access::Without}};
    const std::array<ColumnTerm, 2> kOthers = {ColumnTerm{kKeys.position.id, Access::Read},
                                               ColumnTerm{kKeys.velocity.id, Access::Read}};
    auto reader = *ColumnQuery::resolve(kRead, world.registry());
    auto others = *ColumnQuery::resolve(kOthers, world.registry());
    const auto kVersion = [&world](ColumnQuery& query) {
        std::uint64_t version = 0;
        query.forEachChunk(world, [&version](const ColumnChunk& chunk) {
            version = chunk.version(0);
        });
        return version;
    };
    const std::uint64_t kStart = kVersion(reader);
    const std::uint64_t kOtherStart = kVersion(others);
    RAWFRAME_EXPECT(kVersion(reader) == kStart && std::as_const(world).get(kFirst, kKeys.position)->x == 1 &&
                    kVersion(reader) == kStart);
    // A Write term, typed or not.
    const std::array<ColumnTerm, 2> kWrite = {ColumnTerm{kKeys.position.id, Access::Write},
                                              ColumnTerm{kKeys.velocity.id, Access::Without}};
    auto writer = *ColumnQuery::resolve(kWrite, world.registry());
    writer.forEachChunk(world, [](const ColumnChunk&) {});
    const std::uint64_t kWritten = kVersion(reader);
    RAWFRAME_EXPECT(kWritten > kStart);
    auto typed = *Query<Write<Position>, Without<Velocity>>::resolve(world.registry());
    typed.forEach(world, [](EntityHandle, Position&) {});
    const std::uint64_t kTyped = kVersion(reader);
    RAWFRAME_EXPECT(kTyped > kWritten);
    // A mutable get, a value inserted over one, a row added and one gone.
    RAWFRAME_EXPECT(world.get(kFirst, kKeys.position) != nullptr && kVersion(reader) > kTyped);
    const std::uint64_t kGot = kVersion(reader);
    RAWFRAME_EXPECT(world.insert(kFirst, kKeys.position, Position{9, 9}).has_value() && kVersion(reader) > kGot);
    const std::uint64_t kInserted = kVersion(reader);
    const EntityHandle kThird = *world.create();
    RAWFRAME_EXPECT(world.insert(kThird, kKeys.position, Position{4, 0}).has_value() && kVersion(reader) > kInserted);
    const std::uint64_t kAdded = kVersion(reader);
    RAWFRAME_EXPECT(world.destroy(kSecond).has_value() && kVersion(reader) > kAdded);
    // The other archetype's chunk saw none of it.
    RAWFRAME_EXPECT(kVersion(others) == kOtherStart);
    // Of three blocks a value written wakes its own; and one that goes wakes
    // its block and the last, whose row takes its place.
    std::vector<EntityHandle> rows;
    const auto kBlocks = [&] {
        std::array<std::uint64_t, 3> versions{};
        reader.forEachChunk(world, [&](const ColumnChunk& chunk) {
            rows.assign(chunk.entities.begin(), chunk.entities.end());
            for (std::size_t block = 0; block < 3 && block * ColumnChunk::kBlockRows < rows.size(); ++block) {
                versions.at(block) = chunk.version(block);
            }
        });
        return versions;
    };
    while (kBlocks()[2] == 0) {
        RAWFRAME_EXPECT(world.insert(*world.create(), kKeys.position, Position{}).has_value());
    }
    const auto kAsleep = kBlocks();
    *world.get(rows[ColumnChunk::kBlockRows], kKeys.position) = Position{1, 1};
    const auto kOneWritten = kBlocks();
    RAWFRAME_EXPECT(kOneWritten[0] == kAsleep[0] && kOneWritten[1] > kAsleep[1] && kOneWritten[2] == kAsleep[2]);
    RAWFRAME_EXPECT(world.insert(*world.create(), kKeys.position, Position{}).has_value() &&
                    world.destroy(rows[0]).has_value());
    const auto kOneGone = kBlocks();
    RAWFRAME_EXPECT(kOneGone[0] > kOneWritten[0] && kOneGone[1] == kOneWritten[1] && kOneGone[2] > kOneWritten[2]);
}
