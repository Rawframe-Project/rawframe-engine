#pragma once

// The Kest project beside a description the cook reads, shared by the game
// and mod importers: a program they name compiles from its sources.

#include "rawframe/base/bits128.h"
#include "rawframe/cook/cook.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"

#include <memory>
#include <string_view>
#include <vector>

namespace rawframe::cook {

/// The Kest sources of the `kest.project` beside the description, named by
/// its sidecar, and their files.
struct KestProject {
    base::Bits128 sources{};
    std::vector<kest::SourceFile> files;
};

/// Reads the project beside the description; refused (`BadReference`,
/// naming `program`) without a sidecar that names rawframe.kest.
[[nodiscard]] result::Result<KestProject> projectBeside(Reads& reads, std::string_view program);

/// The program at `program`, compiled with the engine's library from
/// `project`'s files. Refused (`BadReference`) unless it is a plain path under
/// the description's directory that compiles: the error names the first
/// diagnostic, and `reads` is told the compiler's whole report.
[[nodiscard]] result::Result<std::shared_ptr<const kest::Program>>
compiled(Reads& reads, const KestProject& project, std::string_view program);

} // namespace rawframe::cook
