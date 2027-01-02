#include "user/lsp/diagnostic_map.h"

#include <catch2/catch_test_macros.hpp>

using namespace FeatherOS;

TEST_CASE("lsp diagnostics map to editor diagnostics", "[lsp][service]")
{
    std::vector<Lsp::Diagnostic> found(3);
    found[0] = {"", 4, 7, Lsp::Severity::Error, "expected ';'"};
    found[1] = {"", 9, 1, Lsp::Severity::Hint, "unused"};
    found[2] = {"", 12, 3, Lsp::Severity::Warning, "shadowed"};
    const auto mapped = Lsp::ToEditorDiagnostics("/p/a.cpp", found);
    REQUIRE(mapped.size() == 2);
    CHECK(mapped[0].file == "/p/a.cpp");
    CHECK(mapped[0].line == 4);
    CHECK(mapped[0].column == 7);
    CHECK(mapped[0].severity == Editor::Severity::Error);
    CHECK(mapped[1].severity == Editor::Severity::Warning);
    CHECK(mapped[1].message == "shadowed");
    CHECK(Lsp::ToEditorDiagnostics("/p/a.cpp", {}).empty());
}
