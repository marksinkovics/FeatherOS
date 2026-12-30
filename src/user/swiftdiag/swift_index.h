#ifndef FEATHEROS_USER_SWIFTDIAG_SWIFT_INDEX_H
#define FEATHEROS_USER_SWIFTDIAG_SWIFT_INDEX_H

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "swift_symbols.h"
#include "swift_tokens.h"

namespace FeatherOS::SwiftDiag
{

struct Location
{
    std::string file;
    uint32_t line = 1;
    uint32_t column = 1;
    uint32_t length = 0;
    // True when this is the declaration itself rather than a use.
    bool isDeclaration = false;
};

// The outline of one file: the symbols that are not locals, nested by container.
struct OutlineNode
{
    Symbol symbol;
    std::vector<OutlineNode> children;
};

// Declarations of a set of Swift files, kept as plain data. Positions are 1-based; columns count
// bytes. Nothing here reads files: the caller passes the text (a saved file or an editor
// buffer), so the index can follow unsaved edits.
class SwiftIndex
{
public:
    // Adds the file or replaces its text.
    void SetFile(const std::string& path, const std::string& text);
    void RemoveFile(const std::string& path);
    void Clear();
    bool HasFile(const std::string& path) const;
    size_t FileCount() const
    {
        return m_files.size();
    }

    OutlineNode Outline(const std::string& path) const;
    std::vector<Symbol> DocumentSymbols(const std::string& path) const;

    // Declarations the identifier at the position refers to, best first: the innermost local,
    // then members of the enclosing types and their supertypes, then file and module scope. A
    // member access `a.b` looks `b` up in the type of `a` when `a` names a type or `self`, and in
    // every type otherwise. Empty when the position is not on an identifier or nothing matches.
    std::vector<Symbol> Definition(const std::string& path, uint32_t line, uint32_t column) const;

    // Every use of the name at the position in the project, found by token (comments and string
    // literals are not searched). A local is searched only within its scope.
    std::vector<Location> References(const std::string& path, uint32_t line, uint32_t column,
                                     bool includeDeclaration = true) const;

    // Symbols whose name contains `query` (case-insensitive), outside locals.
    std::vector<Symbol> Search(const std::string& query, size_t limit = 100) const;

    // The identifier under the position, or empty.
    std::string IdentifierAt(const std::string& path, uint32_t line, uint32_t column) const;

private:
    struct File
    {
        std::string path;
        std::string text;
        std::vector<Token> tokens;
        FileScan scan;
    };

    const File* Find(const std::string& path) const;
    int TokenAt(const File& file, uint32_t line, uint32_t column) const;
    std::vector<Symbol> LookUp(const File& file, int token) const;
    std::vector<Symbol> Members(const std::string& type, int depth) const;
    std::vector<Symbol> EnclosingTypes(const File& file, uint32_t offset) const;

    std::map<std::string, std::unique_ptr<File>> m_files;
};

} // namespace FeatherOS::SwiftDiag

#endif
