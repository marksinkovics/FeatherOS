#ifndef FEATHEROS_USER_LSP_DIAGNOSTIC_MAP_H
#define FEATHEROS_USER_LSP_DIAGNOSTIC_MAP_H

#include "../editor/diagnostics.h"
#include "language_service.h"

#include <string>
#include <vector>

namespace FeatherOS::Lsp
{

// Errors and warnings only; information and hints are dropped.
std::vector<Editor::Diagnostic> ToEditorDiagnostics(const std::string& path,
                                                    const std::vector<Diagnostic>& found);

} // namespace FeatherOS::Lsp

#endif
