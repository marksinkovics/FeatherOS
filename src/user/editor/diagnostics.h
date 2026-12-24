#ifndef FEATHEROS_USER_EDITOR_DIAGNOSTICS_H
#define FEATHEROS_USER_EDITOR_DIAGNOSTICS_H

#include <stddef.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

enum class Severity
{
    Note,
    Warning,
    Error,
};

// `file` is empty for a message of a tool that names no file (`ld.lld: error: ...`); `line` and
// `column` are 1-based, 0 when absent.
struct Diagnostic
{
    std::string file;
    size_t line = 0;
    size_t column = 0;
    Severity severity = Severity::Error;
    std::string message;
};

enum class LineKind
{
    Plain,
    Error,
    Warning,
    Note,
    Progress,
    Failed,
};

std::string StripAnsi(std::string_view text);

// `file` made absolute against `folder` with "." and ".." resolved; an absolute `file` is only
// normalised.
std::string ResolvePath(std::string_view folder, std::string_view file);

// One line of gcc, clang, swiftc, ld.lld or ninja output (without its newline or colour codes).
bool ParseDiagnostic(std::string_view line, std::string_view folder, Diagnostic* out);
// `[12/34] CC foo.o`.
bool ParseProgress(std::string_view line, size_t* done, size_t* total);
LineKind Classify(std::string_view line);

// The diagnostics of a whole output; notes are kept.
std::vector<Diagnostic> ParseOutput(std::string_view text, std::string_view folder);

} // namespace FeatherOS::Editor

#endif
