#ifndef FEATHEROS_USER_SWIFTDIAG_SWIFT_DIAGNOSTICS_H
#define FEATHEROS_USER_SWIFTDIAG_SWIFT_DIAGNOSTICS_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SwiftDiag
{

enum class Severity
{
    Error,
    Warning,
    Remark,
    Note,
};

struct FixIt
{
    // The inserted text, as swift-frontend shows it ("<#Int#>" placeholders kept), and the 1-based
    // column on the diagnostic's line where it goes (0 when unknown).
    std::string text;
    uint32_t column = 0;
};

struct SwiftNote
{
    std::string file;
    uint32_t line = 0;
    uint32_t column = 0;
    std::string message;
    std::vector<FixIt> fixits;
};

// One error or warning with the notes that follow it. A diagnostic without a position (for
// instance "error: no such module") has an empty file and line 0.
struct SwiftDiagnostic
{
    std::string file;
    uint32_t line = 0;
    uint32_t column = 0;
    Severity severity = Severity::Error;
    std::string message;
    // The source line the compiler printed and the width of the marked range (1 for a bare caret).
    std::string sourceLine;
    uint32_t length = 1;
    std::vector<FixIt> fixits;
    std::vector<SwiftNote> notes;
};

// Parses the `-diagnostic-style=llvm` output of swift-frontend (also what clang prints, and the
// swiftc driver's `-diagnostic-style=llvm`). Other lines are ignored.
std::vector<SwiftDiagnostic> ParseSwiftDiagnostics(std::string_view output);

const char* SeverityName(Severity severity);

} // namespace FeatherOS::SwiftDiag

#endif
