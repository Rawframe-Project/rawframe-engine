// Who goes when not everything fits: a search through small Worlds of random
// players, entities, value sizes, budgets, comings, goings and rests, none of
// which may keep a value from its client for longer than the turns before it
// take, pass the player over twice in a row, show an entity that fits a publish
// as of two moments, leave room that something waiting fits in, nor have the
// player stand aside for nothing. Nothing is lost here and no answer is late.

#include "rawframe/network_loopback/loopback.h"
#include "rawframe/test/test.h"
#include "rawframe/world/query.h"
#include "rawframe/world_replication/client.h"
#include "rawframe/world_replication/server.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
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

/// A value: whose it is, when it was written, and filling, of which each World
/// sends as many words as it draws.
struct Block {
    std::uint32_t whose = 0;
    std::uint32_t when = 0;
    std::array<std::uint32_t, 228> filling{};
};
struct Kind0 : Block {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c01");
    static constexpr std::string_view kComponentName = "turns.kind0";
};
struct Kind1 : Block {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c02");
    static constexpr std::string_view kComponentName = "turns.kind1";
};
struct Kind2 : Block {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c03");
    static constexpr std::string_view kComponentName = "turns.kind2";
};
struct Kind3 : Block {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c04");
    static constexpr std::string_view kComponentName = "turns.kind3";
};
struct Kind4 : Block {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c05");
    static constexpr std::string_view kComponentName = "turns.kind4";
};
struct Kind5 : Block {
    static constexpr auto kComponentTypeId = schema::ComponentTypeId::fromText("1a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c06");
    static constexpr std::string_view kComponentName = "turns.kind5";
};
constexpr std::size_t kKinds = 6;
/// What a record takes beside its value, at the most and at the least, and a
/// publish beside its records, at the most.
constexpr std::size_t kRecord = 10;
constexpr std::size_t kLeastRecord = 2;
constexpr std::size_t kPublish = 32;
/// The most one datagram takes; a budget past it is several.
constexpr std::size_t kDatagram = 1100;

template <typename T> world_replication::ComponentCodec codecOf(std::size_t bytes) {
    world_replication::ComponentCodec codec{.component = T::kComponentTypeId, .size = sizeof(T), .fields = {}};
    for (std::uint32_t at = 0; at < bytes; at += sizeof(std::uint32_t)) {
        codec.fields.push_back({at, world_replication::WireKind::U32});
    }
    return codec;
}

/// Calls `each` with a null pointer of the kind's type.
template <typename Each> void ofKind(std::size_t kind, Each&& each) {
    switch (kind) {
    case 0:
        return each(static_cast<Kind0*>(nullptr));
    case 1:
        return each(static_cast<Kind1*>(nullptr));
    case 2:
        return each(static_cast<Kind2*>(nullptr));
    case 3:
        return each(static_cast<Kind3*>(nullptr));
    case 4:
        return each(static_cast<Kind4*>(nullptr));
    default:
        return each(static_cast<Kind5*>(nullptr));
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
    /// How many publishes of each it may wait for, by what waited before it.
    std::array<std::uint32_t, kKinds> most{};
    std::array<std::uint32_t, kKinds> mostAlone{};
    /// The name its values bear, whether each came in the last publish, and for
    /// how many the client has known it.
    std::uint32_t name = 0;
    std::array<bool, kKinds> came{};
    std::uint32_t known = 0;
};

/// What a World's search found against the rule.
struct Found {
    std::uint32_t longest = 0;
    std::uint32_t bound = 0;
    std::uint32_t longestAlone = 0;
    bool late = false;
    /// A value of the player's waited for longer than its own turns.
    bool passedOver = false;
    bool apart = false;
    /// A publish had room for what it left waiting.
    bool idle = false;
    /// The player's went later for nothing that needed it.
    bool forNothing = false;

    [[nodiscard]] bool any() const noexcept {
        return late || passedOver || apart || idle || forNothing;
    }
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
    constexpr std::array<std::size_t, 8> kBudgets = {120, 300, 600, 900, 1092, 1500, 2400, 3276};
    const std::size_t kBudget = kOf(3) != 0 ? kBudgets.at(kOf(kBudgets.size())) : 1100 + kOf(2400);
    schema::RegistryBuilder builder;
    builder.add<Kind0>().add<Kind1>().add<Kind2>().add<Kind3>().add<Kind4>().add<Kind5>();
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

    // Now and then so many entities that small values wait for a second too. In
    // many of those Worlds most have a value too large to go beside the
    // player's, of which a publish holds two at a time and not three.
    const bool kCrowded = kOf(12) == 0;
    const bool kLarge = kCrowded && kBudget < kDatagram && kOf(3) != 0;
    // How long each kind is, most of them short, and some as long as another:
    // no longer than a publish holds, since a server is not made with one.
    std::array<std::size_t, kKinds> wire{};
    const auto kMost = static_cast<std::uint32_t>(
        std::min(sizeof(Block), std::min<std::size_t>(kBudget, 1000) - kRecord - kPublish) / sizeof(std::uint32_t));
    for (std::size_t kind = 0; kind < kKinds; ++kind) {
        wire.at(kind) = kind > 0 && kOf(3) == 0
                            ? wire.at(kOf(static_cast<std::uint32_t>(kind)))
                            : (3 + std::min(kOf(kMost - 2), kOf(kMost - 2))) * sizeof(std::uint32_t);
    }
    // The player: some of the kinds, which may be more than a publish holds, all
    // written in each tick it moves in.
    Moved player;
    for (std::size_t kind = 0; kind < kKinds; ++kind) {
        if (kOf(2) == 0) {
            player.kinds.push_back(kind);
        }
    }
    if (kLarge) {
        player.kinds = {0, 1, 2};
        // And one that finds room beside some of the player's and not beside
        // others, nor beside the large one.
        const std::size_t kHolds = kBudget - kPublish;
        const auto kWith = [&](std::initializer_list<std::size_t> kinds) {
            std::size_t bytes = 0;
            for (const std::size_t kKind : kinds) {
                bytes += kRecord + wire.at(kKind);
            }
            return bytes;
        };
        for (std::uint32_t tries = 0; tries < 1000; ++tries) {
            for (std::size_t kind = 0; kind < 5; ++kind) {
                wire.at(kind) = (3 + kOf(kMost - 2)) * sizeof(std::uint32_t);
            }
            if (kWith({0, 1}) <= kHolds && kWith({0, 1, 2}) > kHolds && kWith({0, 1, 4}) > kHolds &&
                kWith({0, 2, 4}) <= kHolds && kWith({2, 3}) <= kHolds && kWith({2, 3, 4}) > kHolds &&
                kWith({0, 2, 3}) > kHolds) {
                break;
            }
        }
    }
    // Often its values fill a publish to within a header's bytes: they just
    // fit, or just do not.
    if (!kLarge && player.kinds.size() > 1 && kOf(2) == 0) {
        std::size_t others = 0;
        for (const std::size_t kKind : player.kinds) {
            others += kKind != player.kinds.back() ? kLeastRecord + wire.at(kKind) : 0;
        }
        const std::size_t kFull = kBudget - std::min<std::size_t>(kBudget, kOf(3 * kPublish));
        const std::size_t kLast = (kFull - std::min(kFull, others)) / sizeof(std::uint32_t);
        if (kLast >= 3 && kLast <= kMost) {
            wire.at(player.kinds.back()) = kLast * sizeof(std::uint32_t);
        }
    }
    std::size_t players = 0;
    std::size_t playersLeast = 0;
    std::vector<schema::ComponentTypeId> playerComponents;
    for (const std::size_t kKind : player.kinds) {
        players += kRecord + wire.at(kKind);
        playersLeast += kLeastRecord + wire.at(kKind);
        ofKind(kKind, [&]<typename T>(T*) {
            playerComponents.push_back(T::kComponentTypeId);
        });
    }
    world_replication::ReplicationTable table;
    for (std::size_t kind = 0; kind < kKinds; ++kind) {
        ofKind(kind, [&]<typename T>(T*) {
            table.components.push_back(codecOf<T>(wire.at(kind)));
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
    const std::uint32_t kEntities = kCrowded ? 40 + kOf(40) : 1 + kOf(8);
    const auto kSpawn = [&](std::uint32_t tick) {
        Moved made{.entity = *serverWorld.create(), .together = kOf(3) != 0, .every = 1 + kOf(3), .born = tick};
        for (std::size_t kind = 0; kind < kKinds; ++kind) {
            // The larger, the fewer, but for the one kind.
            if (kLarge ? kind == 3 && kOf(8) != 0 : kOf(2 + static_cast<std::uint32_t>(wire.at(kind) / 150)) == 0) {
                made.kinds.push_back(kind);
            }
        }
        if (made.kinds.empty()) {
            made.kinds.push_back(kLarge ? 4 : 0);
        }
        made.name = names++;
        for (const std::size_t kKind : made.kinds) {
            made.written.at(kKind) = tick;
            ofKind(kKind, [&]<typename T>(T*) {
                T value;
                value.whose = made.name;
                value.when = tick;
                static_cast<void>(serverWorld.insert(made.entity, *kSchema->key<T>(), value));
            });
        }
        others.push_back(made);
    };
    for (std::uint32_t at = 0; at < kEntities; ++at) {
        kSpawn(1);
    }

    // What `bytes` of records leave of a publish, at the least.
    const auto kLeaves = [kBudget](std::size_t bytes) {
        const std::size_t kDatagrams = kBudget > kDatagram ? (bytes / (kDatagram / 2)) + 2 : 1;
        return kBudget - std::min(kBudget, bytes + (kDatagrams * kPublish));
    };

    const auto kWrite = [&](Moved& moved, std::size_t kind, std::uint32_t tick) {
        ofKind(kind, [&]<typename T>(T*) {
            if (T* const kValue = serverWorld.get(moved.entity, *kSchema->key<T>()); kValue != nullptr) {
                kValue->when = tick;
                moved.written.at(kind) = tick;
            }
        });
    };

    Found found;
    world::TickIndex at;
    bool moving = true;
    std::uint32_t withoutLarge = 0;
    std::uint32_t moves = 0;
    // In half of the Worlds the player never rests, as each rest lets all that
    // waits go.
    const bool kRests = kOf(2) == 0;
    // Longer than a value may wait, or none could be late here.
    std::uint32_t ticks = 240;
    for (std::uint32_t tick = 1; tick <= ticks; ++tick) {
        if (tick >= moves) {
            moving = !kRests || kOf(3) != 0;
            moves = tick + 1 + kOf(40);
        }
        if (kOf(30) == 0 && others.size() < 2 * kEntities) {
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
                return kLeaves(players) < kRecord + wire.at(kind);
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
                    // The player's own bear no name.
                    held[value.whose].at(kind) = value.when;
                });
            });
        }
        // A value waits its turn behind each other value once: whatever is sent
        // starts waiting anew. The way there, the client's word that it knows
        // the entity and a changed value's first look add a few ticks.
        constexpr std::uint32_t kWay = 8;
        found.bound = std::max(found.bound, values + kWay);
        // One the player leaves too little for goes alone once it waited a
        // second, in every other publish.
        constexpr std::uint32_t kSecond = 60;
        const std::uint32_t kAlone = kSecond + (2 * large) + values + kWay;
        ticks = std::max(ticks, kAlone + (2 * kSecond));

        // What this publish brought of an entity: bytes, at the most.
        const auto kNews = [&](Moved& moved, std::uint32_t name) {
            const auto kHeld = held.find(name);
            std::size_t bytes = 0;
            for (const std::size_t kKind : moved.kinds) {
                const std::uint32_t kHas = kHeld != held.end() ? kHeld->second.at(kKind) : 0;
                moved.came.at(kKind) = kHas != moved.heard.at(kKind);
                moved.heard.at(kKind) = kHas;
                bytes += moved.came.at(kKind) ? kRecord + wire.at(kKind) : 0;
            }
            moved.known = kHeld != held.end() ? moved.known + 1 : 0;
            return bytes;
        };
        const auto kWaits = [](const Moved& moved, std::size_t kind) {
            return !moved.came.at(kind) && moved.heard.at(kind) != moved.written.at(kind);
        };
        const std::size_t kOwn = kNews(player, 0);
        std::size_t all = kOwn;
        for (Moved& moved : others) {
            all += kNews(moved, moved.name);
        }
        const std::size_t kLeft = kLeaves(kOwn);
        const std::size_t kEnd = kLeaves(all);
        // The player stood aside where one of its own would have found room and
        // did not go.
        const bool kKnown = player.known > kWay;
        const bool kAside = kKnown && std::ranges::any_of(player.kinds, [&](std::size_t kind) {
                                return kWaits(player, kind) && kRecord + wire.at(kind) <= kLeft;
                            });
        // Its own waits for as many publishes as it has others, and where all go
        // at once for none, and for one in two more that others go alone in.
        const std::uint32_t kTurns = kLeaves(players) > 0 ? 1 : 2 * static_cast<std::uint32_t>(player.kinds.size());
        for (const std::size_t kKind : player.kinds) {
            player.waited.at(kKind) = kKnown && kWaits(player, kKind) ? player.waited.at(kKind) + 1 : 0;
            found.passedOver = found.passedOver || player.waited.at(kKind) > kTurns;
        }
        // Whether some value came that does not fit beside the player's.
        const bool kOver = kLeaves(players) == 0;
        bool largeCame = false;
        std::uint32_t due = 0;
        std::uint32_t before = 0;
        for (Moved& moved : others) {
            std::size_t whole = 0;
            std::size_t waiting = 0;
            std::size_t least = kBudget;
            bool came = false;
            for (const std::size_t kKind : moved.kinds) {
                const std::size_t kBytes = kRecord + wire.at(kKind);
                whole += kBytes;
                came = came || moved.came.at(kKind);
                largeCame = largeCame || (moved.came.at(kKind) && kBytes > kLeaves(players));
                if (!kWaits(moved, kKind)) {
                    moved.waited.at(kKind) = 0;
                    moved.alone.at(kKind) = 0;
                    moved.most.at(kKind) = values + kWay;
                    moved.mostAlone.at(kKind) = kAlone;
                    continue;
                }
                waiting += kBytes;
                least = std::min(least, kBytes);
                ++(kBytes <= kLeft && !kAside ? moved.waited : moved.alone).at(kKind);
                // Too large for certain, by the least its record and the
                // player's could take.
                const std::size_t kLeast = wire.at(kKind) + kLeastRecord + playersLeast;
                const std::uint32_t kWaited = moved.waited.at(kKind) + moved.alone.at(kKind);
                (kOwn >= players && kLeast + kPublish > kBudget ? due : before) =
                    std::max(kOwn >= players && kLeast + kPublish > kBudget ? due : before, kWaited);
                found.longest = std::max(found.longest, moved.waited.at(kKind));
                found.longestAlone = std::max(found.longestAlone, moved.alone.at(kKind));
                // What comes later waits behind it.
                moved.most.at(kKind) = moved.most.at(kKind) == 0 ? values + kWay : moved.most.at(kKind);
                moved.mostAlone.at(kKind) = moved.mostAlone.at(kKind) == 0 ? kAlone : moved.mostAlone.at(kKind);
                found.late = found.late || moved.waited.at(kKind) > moved.most.at(kKind) ||
                             moved.alone.at(kKind) > moved.mostAlone.at(kKind);
            }
            // What is left holds neither all that waits of an entity nor, where
            // some of it went, any of the rest.
            found.idle = found.idle || (moved.known > kWay && waiting > 0 && (came ? least : waiting) <= kEnd);
            // Written together and never too large to go beside the player's:
            // never of two moments.
            if (moved.together && moved.known > 0 && whole <= kLeaves(players)) {
                for (const std::size_t kKind : moved.kinds) {
                    found.apart = found.apart || moved.heard.at(kKind) != moved.heard.at(moved.kinds.front());
                }
            }
        }
        // Where one has waited past its second, and longer than all that find
        // room, one of those too large goes in every other publish.
        withoutLarge = due > std::max(kSecond, before) + kWay && !largeCame ? withoutLarge + 1 : 0;
        found.forNothing = found.forNothing || (kAside && !kOver && !largeCame) || withoutLarge > 1;
    }
    return found;
}

} // namespace

RAWFRAME_TEST(NoValueWaitsLongerThanTheTurnsBeforeIt) {
    std::uint32_t late = 0;
    std::uint32_t apart = 0;
    std::uint32_t passed = 0;
    std::uint32_t idle = 0;
    std::uint32_t forNothing = 0;
    std::uint32_t broken = 0;
    std::uint32_t longest = 0;
    std::uint32_t longestAlone = 0;
    constexpr std::uint32_t kWorlds = 2000;
    for (std::uint32_t seed = 0; seed < kWorlds; ++seed) {
        const Found kFound = searched(seed);
        longest = std::max(longest, kFound.longest);
        longestAlone = std::max(longestAlone, kFound.longestAlone);
        late += kFound.late ? 1 : 0;
        apart += kFound.apart ? 1 : 0;
        passed += kFound.passedOver ? 1 : 0;
        idle += kFound.idle ? 1 : 0;
        forNothing += kFound.forNothing ? 1 : 0;
        if (kFound.any() && broken++ < 6) {
            std::printf("world %u: a value waited %u publishes, at most %u may, and %u for one alone; late %d, of two "
                        "moments %d, the player passed over %d, room left idle %d, aside for nothing %d\n",
                        seed,
                        kFound.longest,
                        kFound.bound,
                        kFound.longestAlone,
                        kFound.late ? 1 : 0,
                        kFound.apart ? 1 : 0,
                        kFound.passedOver ? 1 : 0,
                        kFound.idle ? 1 : 0,
                        kFound.forNothing ? 1 : 0);
        }
    }
    std::printf("%u worlds: %u with a value too late, %u with an entity of two moments, %u with the player passed "
                "over, %u with room left idle, %u with the player aside for nothing; the longest wait %u, of a "
                "value that goes alone %u\n",
                kWorlds,
                late,
                apart,
                passed,
                idle,
                forNothing,
                longest,
                longestAlone);
    RAWFRAME_EXPECT(broken == 0);
}
