#include "rawframe/world_kest/commands.h"

#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/replication.h"

#include <algorithm>
#include <utility>

namespace rawframe::world_kest {

// Every command fits a datagram of its own when it travels unreliably.
static_assert(kMaximumCommandRecord <= world_replication::kMaximumUnreliableValue);

result::Result<std::vector<CommandKind>>
commandKindsOf(const GameDescription& game, const kest::Program& program, bool everyOne) {
    std::vector<CommandKind> kinds;
    for (std::size_t index = 0; index < game.commands.size(); ++index) {
        const GameCommand& command = game.commands[index];
        const auto kLayout = program.layout(command.kestType);
        if (!kLayout.has_value() && !everyOne) {
            continue;
        }
        if (!kLayout.has_value() || holdsEntity(*kLayout) || kLayout->size > kMaximumCommandRecord ||
            kLayout->size == 0) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::BadGameLine),
                             "a command's type is one the program lays out, of 1 to 1,024 bytes, holding no entity")
                    .error()
                    .withContext("command", command.name)};
        }
        // A door does not carry an enum, though a server could check one.
        auto form = formOf(*kLayout);
        if (!form.has_value() || std::ranges::any_of(form->fields, [](const world_replication::WireField& field) {
                return field.cases != 0;
            })) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::BadGameLine),
                             "a command's type may hold numbers, truths, optionals of these, structs and fixed arrays; "
                             "give each flag of a set a truth of its own, and an enum's case a number")
                    .error()
                    .withContext("command", command.name)
                    .withContext("type", command.kestType)};
        }
        kinds.push_back(CommandKind{.kind = static_cast<std::uint32_t>(index),
                                    .name = command.name,
                                    .kestType = command.kestType,
                                    .form = std::move(*form)});
    }
    return kinds;
}

} // namespace rawframe::world_kest
