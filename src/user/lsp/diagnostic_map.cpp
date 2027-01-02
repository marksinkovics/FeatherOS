#include "diagnostic_map.h"

namespace FeatherOS::Lsp
{

std::vector<Editor::Diagnostic> ToEditorDiagnostics(const std::string& path,
                                                    const std::vector<Diagnostic>& found)
{
    std::vector<Editor::Diagnostic> mapped;
    for (const Diagnostic& item : found)
    {
        if (item.severity != Severity::Error && item.severity != Severity::Warning)
        {
            continue;
        }
        Editor::Diagnostic diagnostic;
        diagnostic.file = path;
        diagnostic.line = static_cast<size_t>(item.line);
        diagnostic.column = static_cast<size_t>(item.column);
        diagnostic.severity = item.severity == Severity::Warning ? Editor::Severity::Warning
                                                                 : Editor::Severity::Error;
        diagnostic.message = item.message;
        mapped.push_back(std::move(diagnostic));
    }
    return mapped;
}

} // namespace FeatherOS::Lsp
