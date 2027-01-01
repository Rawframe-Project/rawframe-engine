#pragma once

// A compiled Kest program. Kest's own C API stays behind this
// module's headers; nothing above it includes kest.h.

#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::kest {

/// The first diagnostic of a compiler report on one line,
/// `file:line:column: message [code]`, for where only a line fits (an
/// error's context, a log field); the report's first line when it is not
/// in that shape, and nothing for an empty report.
[[nodiscard]] std::string firstDiagnostic(std::string_view report);

/// One source file handed to the compiler: where a build would have found it,
/// and its text. Nothing is read from a disk.
struct SourceFile {
    std::string path;
    std::string text;
};

struct CompileSettings {
    /// Where `std` lives: the path prefix of the library's SourceFiles.
    std::string library;
    /// The most memory reading, checking, and compiling may take. Compiling is
    /// where cost is unbounded, so this is never "as much as there is".
    std::size_t roomBytes = std::size_t{64} * 1024 * 1024;
    /// The most work it may take, in Kest's count, which is the same on every
    /// machine (kest_build_work), so a program that compiles in one place
    /// compiles in all. A small source can ask for minutes of it within the
    /// room, so this is finite too. A game's takes some hundred thousand, 45
    /// thousand of it the library's mathematics; this is some tenth of a
    /// second.
    std::uint64_t work = 2'000'000;

    friend bool operator==(const CompileSettings&, const CompileSettings&) = default;
};

/// Immutable once compiled and shared by every machine started from it, which
/// keep it alive. Compile and start machines from one thread at a time: Kest
/// writes a failed start's report into the build.
/// What one scalar of a laid-out type is. `Tag` is an enum's case, a
/// four-byte whole number the machine checks names a case wherever it reads
/// one; `Payload` is what a case carries, which only its tag says the
/// kind of. `Held` is the byte after an optional's value that says whether it
/// is there, nought or one. `Other` covers what the engine does not read field
/// by field yet: flags, handles, text.
enum class FieldKind : std::uint8_t {
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64,
    Bool,
    Tag,
    Payload,
    Held,
    Other
};

/// One scalar of a type: where it sits and what the program calls it, as a
/// path (`x`, `where.x`, `cells[2]`).
struct Field {
    std::string name;
    std::size_t offset = 0;
    FieldKind kind = FieldKind::Other;
    /// A `Tag`'s enum's cases, by name, in the order of their numbers.
    std::vector<std::string> cases;
};

/// How the program lays a type out where memory is shared.
struct TypeLayout {
    std::size_t size = 0;
    std::size_t alignment = 0;
    /// Changes whenever the shape does: a field moved, widened, renamed, or a
    /// case or flag inserted. What a save or schema check keeps beside bytes.
    std::uint64_t mark = 0;
    /// Every scalar, in memory order. A type with a `Payload` among them is
    /// read by its tags, never piece by piece; one whose enums carry nothing
    /// is pieces like any other, its tags among them.
    std::vector<Field> fields;
};

/// A type's layout without its fields, for who asks only whether there is
/// one, or whether two are the same.
struct TypeShape {
    std::size_t size = 0;
    std::size_t alignment = 0;
    std::uint64_t mark = 0;
};

class Program {
public:
    struct State;

    /// Compiles the program at `path` and what it imports, read from disk:
    /// imports beside it, `std` from `settings.library`. For hosts and tools
    /// that load scripts from files; `compile` is the form that reads nothing.
    [[nodiscard]] static result::Result<std::shared_ptr<const Program>>
    compileFile(const std::string& path, const CompileSettings& settings, std::string* report = nullptr);

    /// Compiles `files`: the first is the program and the rest are what it
    /// imports, the standard library's among them. On failure `report`, if
    /// given, receives the compiler's text.
    [[nodiscard]] static result::Result<std::shared_ptr<const Program>>
    compile(std::span<const SourceFile> files, const CompileSettings& settings, std::string* report = nullptr);

    explicit Program(std::unique_ptr<State> state) noexcept;
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program();

    /// The doors the program asks for, as `Capability.function` names, in the
    /// order it first reaches them. A door nothing reaches is not asked for.
    [[nodiscard]] std::vector<std::string> doorsRequested() const;
    /// The capabilities it asks for: each door's receiver, once each. What a
    /// program may do is exactly what it is bound, so this is the list a host
    /// reads before deciding.
    [[nodiscard]] std::vector<std::string> capabilitiesRequested() const;

    /// The layout of a type the program declares, by the name a lend uses
    /// (`Position`, or `game.Position` where two modules have one).
    [[nodiscard]] result::Result<TypeLayout> layout(std::string_view type) const;
    /// The same type without its fields, which a large one has thousands of.
    [[nodiscard]] result::Result<TypeShape> shape(std::string_view type) const;
    /// How many fields `layout` would answer, and cases of them, counted no
    /// further than one past `most`.
    [[nodiscard]] result::Result<std::size_t> parts(std::string_view type, std::size_t most) const;

    /// For this module's own sources.
    [[nodiscard]] State& state() const noexcept {
        return *state_;
    }

private:
    std::unique_ptr<State> state_;
};

} // namespace rawframe::kest
