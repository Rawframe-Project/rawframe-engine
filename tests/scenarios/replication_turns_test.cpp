// Who goes when not everything fits: a search through small Worlds of random
// entities, value sizes, budgets, comings, goings and rests, none of which may
// keep a value from its client for longer than the turns before it take, pass
// the player over twice in a row, nor show an entity that fits a publish as of
// two moments.

#include "rawframe/network_loopback/loopback.h"
#include "rawframe/test/test.h"
#include "rawframe/world/query.h"
#include "rawframe/world_replication/client.h"
#include "rawframe/world_replication/server.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <utility>
#include <vector>

using namespace rawframe;
using execution::ManualClock;
using execution::MonotonicDuration;

namespace {

/// A value of `Words` words: whose it is, when it was written, and filling.
template <std::size_t Words> struct Block {
    std::uint32_t whose = 0;
    std::uint32_t when = 0;
    std::array<std::uint32_t, Words - 2> filling{};
};
struct Small : Block<3> {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c01");
    static constexpr std::string_view kComponentName = "turns.small";
};
struct Middling : Block<15> {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c02");
    static constexpr std::string_view kComponentName = "turns.middling";
};
struct Wide : Block<50> {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c03");
    static constexpr std::string_view kComponentName = "turns.wide";
};
struct Large : Block<115> {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c04");
    static constexpr std::string_view kComponentName = "turns.large";
};
struct Huge : Block<230> {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c05");
    static constexpr std::string_view kComponentName = "turns.huge";
};
constexpr std::size_t kKinds = 5;
constexpr std::array<std::size_t, kKinds> kWire = {
    sizeof(Small), sizeof(Middling), sizeof(Wide), sizeof(Large), sizeof(Huge)};
/// What a record takes beside its value, and a publish beside its records, at
/// the most.
constexpr std::size_t kRecord = 10;
constexpr std::size_t kPublish = 32;

template <typename T> world_replication::ComponentCodec codecOf() {
    world_replication::ComponentCodec codec{.component = T::kComponentTypeId, .size = sizeof(T), .fields = {}};
    for (std::uint32_t at = 0; at < sizeof(T); at += sizeof(std::uint32_t)) {
        codec.fields.push_back({at, world_replication::WireKind::U32});
    }
    return codec;
}

/// Calls `each` with a null pointer of the kind's type.
template <typename Each> void ofKind(std::size_t kind, Each&& each) {
    switch (kind) {
    case 0:
        return each(static_cast<Small*>(nullptr));
    case 1:
        return each(static_cast<Middling*>(nullptr));
    case 2:
        return each(static_cast<Wide*>(nullptr));
    case 3:
        return each(static_cast<Large*>(nullptr));
    default:
        return each(static_cast<Huge*>(nullptr));
    }
}

/// One entity as the search moves it, and what its client had last.
struct Moved {
    world::EntityHandle entity;
    std::vector<std::size_t> kinds;
    /// Whether all its values are written together, and one tick in how many.
    bool together = true;
    std::uint32_t every = 1;
    std::uint32_t born = 0;
    /// When each kind was written last, and heard of last by the client; and
    /// for how many publishes with room for it it waited since.
    std::array<std::uint32_t, kKinds> written{};
    std::array<std::uint32_t, kKinds> heard{};
    std::array<std::uint32_t, kKinds> waited{};
    /// The same for a value that finds room only alone.
    std::array<std::uint32_t, kKinds> alone{};
};

/// What a World's search found against the rule.
struct Found {
    std::uint32_t longest = 0;
    std::uint32_t bound = 0;
    std::uint32_t longestAlone = 0;
    bool late = false;
    /// Two publishes in a row went without a moving player's values.
    bool passedOver = false;
    bool apart = false;
};

network::Compatibility compatibility() {
    network::Compatibility made{.protocol = network::protocolFingerprint()};
    made.game.bytes.fill(std::byte{7});
    return made;
}

Found searched(std::uint32_t seed) {
    std::minstd_rand random{seed + 1};
    const auto kOf = [&random](std::uint32_t most) {
        return static_cast<std::uint32_t>(random() / 7 % most);
    };
    constexpr std::array<std::size_t, 5> kBudgets = {120, 300, 600, 900, 1092};
    const std::size_t kBudget = kBudgets.at(kOf(kBudgets.size()));
    schema::RegistryBuilder builder;
    builder.add<Small>().add<Middling>().add<Wide>().add<Large>().add<Huge>();
    const std::shared_ptr<const schema::SchemaRegistry> kSchema = *builder.freeze();

    constexpr network::ProviderProfile kTransport{.maximumConnections = 2,
                                                  .maximumStreamsPerConnection = 4,
                                                  .maximumStreamSend = 1024,
                                                  .maximumDatagram = 1200,
                                                  .maximumQueuedEvents = 4096,
                                                  .maximumQueuedBytes = 1 << 20};
    constexpr network::SessionProfile kSessions{.maximumSessions = 2,
                                                .maximumPreAdmissionBytes = 4096,
                                                .maximumControlBuffer = 1 << 16,
                                                .maximumFramePayload = 4096,
                                                .maximumDatagramPayload = 1100,
                                                .admissionTimeout = MonotonicDuration{2'000'000'000}};
    ManualClock clock;
    network_loopback::LoopbackNetwork network{clock, {}};
    world::World serverWorld{kSchema};
    world::World clientWorld{kSchema};
    const auto kServerSide = *network.provider(kTransport);
    const auto kClientSide = *network.provider(kTransport);
    const std::vector kLanes = {world_replication::engineLane()};
    const auto kServerSessions = *network::Sessions::server(
        *kServerSide, clock, {.profile = kSessions, .expected = compatibility(), .lanes = kLanes, .seed = 1});
    const auto kClientSessions =
        *network::Sessions::client(*kClientSide, clock, {.profile = kSessions, .lanes = kLanes, .seed = 2});
    static_cast<void>(kServerSessions->listen({"server"}));

    // A server is not made with a kind that no publish holds.
    const auto kFits = [kBudget](std::size_t kind) {
        return kWire.at(kind) + kRecord + kPublish <= kBudget;
    };
    // The player: some of the three smaller kinds, all written in each tick it
    // moves in.
    Moved player;
    for (std::size_t kind = 0; kind < 3; ++kind) {
        if (kind == 0 || (kOf(2) == 0 && kFits(kind))) {
            player.kinds.push_back(kind);
        }
    }
    std::size_t players = 0;
    std::vector<schema::ComponentTypeId> playerComponents;
    for (const std::size_t kKind : player.kinds) {
        players += kRecord + kWire.at(kKind);
        ofKind(kKind, [&]<typename T>(T*) {
            playerComponents.push_back(T::kComponentTypeId);
        });
    }
    world_replication::ReplicationTable table;
    for (std::size_t kind = 0; kind < kKinds && kFits(kind); ++kind) {
        ofKind(kind, [&]<typename T>(T*) {
            table.components.push_back(codecOf<T>());
        });
    }
    const auto kServer = *world_replication::ReplicationServer::create(
        *kServerSessions, {.table = table, .playerComponents = playerComponents, .stateBytesPerPublish = kBudget});
    const auto kClient = *world_replication::ReplicationClient::create(*kClientSessions, clientWorld, {.table = table});
    std::vector<world::SystemDeclaration> declarations;
    static_cast<void>(kServer->declareSystems(*kSchema, declarations));
    auto schedule = *world::Schedule::compile(declarations, *kSchema);
    static_cast<void>(kClient->connect(
        {"server"}, {.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096}));

    std::vector<Moved> others;
    std::uint32_t names = 1;
    const auto kSpawn = [&](std::uint32_t tick) {
        Moved made{.entity = *serverWorld.create(), .together = kOf(3) != 0, .every = 1 + kOf(3), .born = tick};
        for (std::size_t kind = 0; kind < kKinds; ++kind) {
            // The larger, the fewer; and only what a publish holds at all.
            if (kOf(2 + static_cast<std::uint32_t>(kind)) == 0 && kFits(kind)) {
                made.kinds.push_back(kind);
            }
        }
        if (made.kinds.empty()) {
            made.kinds.push_back(0);
        }
        const std::uint32_t kName = names++;
        for (const std::size_t kKind : made.kinds) {
            made.written.at(kKind) = tick;
            ofKind(kKind, [&]<typename T>(T*) {
                T value;
                value.whose = kName;
                value.when = tick;
                static_cast<void>(serverWorld.insert(made.entity, *kSchema->key<T>(), value));
            });
        }
        others.push_back(made);
    };
    const std::uint32_t kEntities = 1 + kOf(8);
    for (std::uint32_t at = 0; at < kEntities; ++at) {
        kSpawn(1);
    }

    const auto kWrite = [&](Moved& moved, std::size_t kind, std::uint32_t tick) {
        ofKind(kind, [&]<typename T>(T*) {
            if (T* const kValue = serverWorld.get(moved.entity, *kSchema->key<T>()); kValue != nullptr) {
                kValue->when = tick;
                moved.written.at(kind) = tick;
            }
        });
    };

    // The player's value on the client: the one of the kind it has that no
    // other's name is on.
    const auto playerHeld = [&](world::World& world) {
        std::uint32_t when = 0;
        auto query = world::Query<world::Read<Small>>::resolve(*kSchema);
        query->forEach(world, [&](world::EntityHandle, const Small& value) {
            when = value.whose == 0 ? std::max(when, value.when) : when;
        });
        return when;
    };
    std::uint32_t playerHad = 0;
    std::uint32_t passed = 0;

    Found found;
    world::TickIndex at;
    bool moving = true;
    std::uint32_t moves = 0;
    constexpr std::uint32_t kTicks = 240;
    for (std::uint32_t tick = 1; tick <= kTicks; ++tick) {
        if (tick >= moves) {
            moving = kOf(3) != 0;
            moves = tick + 1 + kOf(40);
        }
        if (kOf(30) == 0) {
            kSpawn(tick);
        }
        if (kOf(40) == 0 && others.size() > 1) {
            const auto kGone = others.begin() + kOf(static_cast<std::uint32_t>(others.size()));
            static_cast<void>(serverWorld.destroy(kGone->entity));
            others.erase(kGone);
        }
        player.entity = kServer->player(network::ConnectionId{1});
        if (moving && !player.entity.isNull()) {
            for (const std::size_t kKind : player.kinds) {
                kWrite(player, kKind, tick);
            }
        }
        std::uint32_t values = 0;
        std::uint32_t large = 0;
        for (Moved& moved : others) {
            values += static_cast<std::uint32_t>(moved.kinds.size());
            large += static_cast<std::uint32_t>(std::ranges::count_if(moved.kinds, [&](std::size_t kind) {
                return kPublish + players + kRecord + kWire.at(kind) > kBudget;
            }));
            if (tick % moved.every != 0) {
                continue;
            }
            for (const std::size_t kKind : moved.kinds) {
                if (moved.together || kOf(2) == 0) {
                    kWrite(moved, kKind, tick);
                }
            }
        }
        clock.advance(MonotonicDuration::fromMilliseconds(16));
        kServer->pump(serverWorld, at);
        static_cast<void>(schedule.runTick(serverWorld, at, *world::TickRate::of(60)));
        kClient->pump();

        // What the client holds of each entity, by the name its values bear.
        std::map<std::uint32_t, std::array<std::uint32_t, kKinds>> held;
        for (std::size_t kind = 0; kind < kKinds; ++kind) {
            ofKind(kind, [&]<typename T>(T*) {
                auto query = world::Query<world::Read<T>>::resolve(*kSchema);
                query->forEach(clientWorld, [&](world::EntityHandle, const T& value) {
                    if (value.whose != 0) {
                        held[value.whose].at(kind) = value.when;
                    }
                });
            });
        }
        // A value waits its turn behind each other value once: whatever is sent
        // starts waiting anew. The way there, the client's word that it knows
        // the entity and a changed value's first look add a few ticks.
        constexpr std::uint32_t kWay = 8;
        found.bound = std::max(found.bound, values + kWay);
        // One the player leaves too little for goes alone, one a second.
        constexpr std::uint32_t kSecond = 60;
        const std::uint32_t kAlone = (kSecond * (large + 1)) + values + kWay;
        if (moving && kPublish + players <= kBudget && !player.entity.isNull()) {
            const std::uint32_t kHas = playerHeld(clientWorld);
            passed = kHas == playerHad && kHas != 0 ? passed + 1 : 0;
            playerHad = kHas;
            found.passedOver = found.passedOver || passed > 1;
        } else {
            passed = 0;
        }
        const std::size_t kLeft = kBudget - std::min(kBudget, kPublish + (moving ? players : 0));
        for (Moved& moved : others) {
            const std::uint32_t kName = [&] {
                std::uint32_t name = 0;
                ofKind(moved.kinds.front(), [&]<typename T>(T*) {
                    name = serverWorld.get(moved.entity, *kSchema->key<T>())->whose;
                });
                return name;
            }();
            const auto kHeld = held.find(kName);
            std::size_t whole = 0;
            for (const std::size_t kKind : moved.kinds) {
                whole += kRecord + kWire.at(kKind);
                const std::uint32_t kHas = kHeld != held.end() ? kHeld->second.at(kKind) : 0;
                if (kHas == moved.written.at(kKind) || kHas != moved.heard.at(kKind)) {
                    moved.waited.at(kKind) = 0;
                    moved.alone.at(kKind) = 0;
                } else if (kRecord + kWire.at(kKind) <= kLeft) {
                    ++moved.waited.at(kKind);
                } else {
                    ++moved.alone.at(kKind);
                }
                moved.heard.at(kKind) = kHas;
                found.longest = std::max(found.longest, moved.waited.at(kKind));
                found.longestAlone = std::max(found.longestAlone, moved.alone.at(kKind));
                found.late = found.late || moved.waited.at(kKind) > values + kWay || moved.alone.at(kKind) > kAlone;
            }
            // Written together and never too large to go beside the player's:
            // never of two moments.
            if (moved.together && whole + kPublish + players <= kBudget && kHeld != held.end()) {
                for (const std::size_t kKind : moved.kinds) {
                    found.apart = found.apart || kHeld->second.at(kKind) != kHeld->second.at(moved.kinds.front());
                }
            }
        }
    }
    return found;
}

} // namespace

RAWFRAME_TEST(NoValueWaitsLongerThanTheTurnsBeforeIt) {
    std::uint32_t late = 0;
    std::uint32_t apart = 0;
    std::uint32_t passed = 0;
    std::uint32_t longest = 0;
    std::uint32_t longestAlone = 0;
    constexpr std::uint32_t kWorlds = 2000;
    for (std::uint32_t seed = 0; seed < kWorlds; ++seed) {
        const Found kFound = searched(seed);
        longest = std::max(longest, kFound.longest);
        longestAlone = std::max(longestAlone, kFound.longestAlone);
        if ((kFound.late && late++ < 3) || (kFound.apart && apart++ < 3) || (kFound.passedOver && passed++ < 3)) {
            std::printf("world %u: a value waited %u publishes, at most %u may, and %u for one alone; of two moments "
                        "%d; the player passed over %d\n",
                        seed,
                        kFound.longest,
                        kFound.bound,
                        kFound.longestAlone,
                        kFound.apart ? 1 : 0,
                        kFound.passedOver ? 1 : 0);
        }
    }
    std::printf("%u worlds: %u with a value too late, %u with an entity of two moments, %u with the player passed "
                "over twice; the longest wait %u, of a value that goes alone %u\n",
                kWorlds,
                late,
                apart,
                passed,
                longest,
                longestAlone);
    RAWFRAME_EXPECT(late == 0 && apart == 0 && passed == 0);
}
