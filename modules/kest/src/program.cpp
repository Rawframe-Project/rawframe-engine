#include "rawframe/kest/program.h"

#include "rawframe/kest/errors.h"
#include "state.h"

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

namespace rawframe::kest {

namespace {

FieldKind fieldKind(std::uint8_t kind) noexcept {
    switch (kind) {
    case KEST_L_I8:
        return FieldKind::I8;
    case KEST_L_I16:
        return FieldKind::I16;
    case KEST_L_I32:
        return FieldKind::I32;
    case KEST_L_I64:
        return FieldKind::I64;
    case KEST_L_U8:
        return FieldKind::U8;
    case KEST_L_U16:
        return FieldKind::U16;
    case KEST_L_U32:
        return FieldKind::U32;
    case KEST_L_U64:
        return FieldKind::U64;
    case KEST_L_F32:
        return FieldKind::F32;
    case KEST_L_F64:
        return FieldKind::F64;
    case KEST_L_BOOL:
        return FieldKind::Bool;
    case KEST_L_TAG:
        return FieldKind::Tag;
    case KEST_L_PAYLOAD:
        return FieldKind::Payload;
    case KEST_L_HELD:
        return FieldKind::Held;
    default:
        return FieldKind::Other;
    }
}

result::Status checkAbi() {
    // The header and the library must be one version of Kest: every struct
    // below is a promise only the matching library keeps.
    if (kest_abi_version() != KEST_ABI_VERSION) {
        return result::fail(result::ErrorClass::Internal,
                            kKestDomain,
                            code(KestError::AbiMismatch),
                            "the linked Kest library is not the version its header describes");
    }
    return {};
}

/// What a build is handed: the library named, if one is, `errors` to take its
/// report as text, and the room and the work it may take.
KestBuildOptions buildOptions(const CompileSettings& settings, Report& errors) {
    KestBuildOptions options = kest_build_options();
    options.library = settings.library.empty() ? nullptr : settings.library.c_str();
    options.write = &Report::write;
    options.own = &errors;
    options.form = KEST_FORM_TEXT;
    options.room = settings.roomBytes;
    options.work = settings.work;
    return options;
}

result::Result<std::shared_ptr<const Program>> finish(KestBuild* build, const Report& errors, std::string* report) {
    if (build == nullptr) {
        if (report != nullptr) {
            *report = errors.text();
        }
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           kKestDomain,
                                                           code(KestError::DoesNotCompile),
                                                           "the Kest program does not compile")
                                                  .error()
                                                  .withContext("diagnostic", firstDiagnostic(errors.text()))};
    }
    auto state = std::make_unique<Program::State>();
    state->build = build;
    return std::make_shared<const Program>(std::move(state));
}

} // namespace

std::string firstDiagnostic(std::string_view report) {
    const auto kLine = [&report](std::size_t from) {
        const std::size_t kEnd = std::min(report.find('\n', from), report.size());
        return report.substr(from, kEnd - from);
    };
    const std::string_view kFirst = kLine(0);
    // `error[K0201]: message`, then ` --> file:line:column`.
    const std::size_t kCodeOpen = kFirst.find('[');
    const std::size_t kCodeClose = kFirst.find("]: ");
    const std::size_t kNext = report.find('\n');
    const std::string_view kSecond = kNext == std::string_view::npos ? std::string_view{} : kLine(kNext + 1);
    const std::size_t kArrow = kSecond.find("--> ");
    if (kCodeOpen == std::string_view::npos || kCodeClose == std::string_view::npos || kCodeClose < kCodeOpen ||
        kArrow == std::string_view::npos) {
        return std::string{kFirst};
    }
    std::string made{kSecond.substr(kArrow + 4)};
    made += ": ";
    made += kFirst.substr(kCodeClose + 3);
    made += " [";
    made += kFirst.substr(kCodeOpen + 1, kCodeClose - kCodeOpen - 1);
    made += "]";
    return made;
}

Program::Program(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Program::~Program() = default;

result::Result<std::shared_ptr<const Program>>
Program::compile(std::span<const SourceFile> files, const CompileSettings& settings, std::string* report) {
    RAWFRAME_TRY(checkAbi());
    if (files.empty() || settings.roomBytes == 0 || settings.work == 0) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kKestDomain,
                            code(KestError::DoesNotCompile),
                            "a program needs at least one file, and finite room and work to compile in");
    }
    std::vector<KestFile> handed;
    handed.reserve(files.size());
    for (const SourceFile& file : files) {
        handed.push_back(KestFile{.path = file.path.c_str(), .text = file.text.c_str(), .length = file.text.size()});
    }
    Report errors{kMaximumBuildReportBytes};
    const KestBuildOptions kOptions = buildOptions(settings, errors);
    KestBuild* const kBuild = kest_build_from(handed.data(), static_cast<std::uint32_t>(handed.size()), &kOptions);
    return finish(kBuild, errors, report);
}

result::Result<std::shared_ptr<const Program>>
Program::compileFile(const std::string& path, const CompileSettings& settings, std::string* report) {
    RAWFRAME_TRY(checkAbi());
    if (path.empty() || settings.roomBytes == 0 || settings.work == 0) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kKestDomain,
                            code(KestError::DoesNotCompile),
                            "a program needs a path, and finite room and work to compile in");
    }
    Report errors{kMaximumBuildReportBytes};
    const KestBuildOptions kOptions = buildOptions(settings, errors);
    KestBuild* const kBuild = kest_build(path.c_str(), &kOptions);
    return finish(kBuild, errors, report);
}

std::vector<std::string> Program::doorsRequested() const {
    std::vector<std::string> names;
    for (std::uint32_t at = 0; const char* const kName = kest_build_extern(state_->build, at); ++at) {
        names.emplace_back(kName);
    }
    return names;
}

std::vector<std::string> Program::capabilitiesRequested() const {
    std::vector<std::string> names;
    for (std::uint32_t at = 0; const char* const kName = kest_build_capability(state_->build, at); ++at) {
        names.emplace_back(kName);
    }
    return names;
}

namespace {

/// What Kest laid out of the one type named `type`.
result::Result<const KestLayout*> laidOut(const KestBuild* build, std::string_view type) {
    const std::string kName{type};
    const KestLayout* found = nullptr;
    if (kest_build_layout(build, kName.c_str(), &found) != 1 || found == nullptr) {
        // Named, so what asked for it is found.
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::NotFound,
                                                           kKestDomain,
                                                           code(KestError::UnknownType),
                                                           "the program declares no one type of this name")
                                                  .error()
                                                  .withContext("type", kName)};
    }
    return found;
}

/// The name of an enum field's case `tag`, or none past the last: Kest
/// answers one for each number that is a case.
const char* caseOf(const KestLayout* layout, std::uint16_t piece, std::int32_t tag) {
    return tag < std::numeric_limits<std::uint16_t>::max() ? kest_case_of(layout, piece, tag, nullptr, nullptr)
                                                           : nullptr;
}

} // namespace

result::Result<TypeShape> Program::shape(std::string_view type) const {
    RAWFRAME_TRY_ASSIGN(const KestLayout* const kFound, laidOut(state_->build, type));
    return TypeShape{.size = kFound->size, .alignment = kFound->align, .mark = kest_layout_mark(kFound)};
}

result::Result<std::size_t> Program::parts(std::string_view type, std::size_t most) const {
    RAWFRAME_TRY_ASSIGN(const KestLayout* const kFound, laidOut(state_->build, type));
    std::size_t parts = kFound->count;
    for (std::uint16_t index = 0; index < kFound->count && parts <= most; ++index) {
        if (fieldKind(kFound->pieces[index].kind) == FieldKind::Tag) {
            for (std::int32_t tag = 0; parts <= most && caseOf(kFound, index, tag) != nullptr; ++tag) {
                ++parts;
            }
        }
    }
    return parts;
}

result::Result<TypeLayout> Program::layout(std::string_view type) const {
    RAWFRAME_TRY_ASSIGN(const KestLayout* const found, laidOut(state_->build, type));
    TypeLayout layout{.size = found->size, .alignment = found->align, .mark = kest_layout_mark(found), .fields = {}};
    for (std::uint16_t index = 0; index < found->count; ++index) {
        const KestPiece& piece = found->pieces[index];
        Field field{
            .name = piece.name != nullptr ? piece.name : "", .offset = piece.offset, .kind = fieldKind(piece.kind)};
        if (field.kind == FieldKind::Tag) {
            for (std::int32_t tag = 0; const char* const kCase = caseOf(found, index, tag); ++tag) {
                field.cases.emplace_back(kCase);
            }
        }
        layout.fields.push_back(std::move(field));
    }
    return layout;
}

} // namespace rawframe::kest
