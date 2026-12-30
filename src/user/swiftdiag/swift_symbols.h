#ifndef FEATHEROS_USER_SWIFTDIAG_SWIFT_SYMBOLS_H
#define FEATHEROS_USER_SWIFTDIAG_SWIFT_SYMBOLS_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

#include "swift_tokens.h"

namespace FeatherOS::SwiftDiag
{

enum class SymbolKind
{
    Struct,
    Class,
    Actor,
    Enum,
    Protocol,
    Extension,
    TypeAlias,
    AssociatedType,
    Function,
    Initializer,
    Deinitializer,
    Subscript,
    Variable,
    EnumCase,
    Parameter,
    GenericParameter,
    Operator,
    PrecedenceGroup,
    Macro,
};

// File: top level of a file (visible in the whole module). Member: declared directly in a type
// body, found through its container. Local: parameters, generic parameters and everything inside a
// function, closure or other block; visible from `visibleBegin` to `visibleEnd`.
enum class SymbolScope
{
    File,
    Member,
    Local,
};

const char* SymbolKindName(SymbolKind kind);
bool IsTypeKind(SymbolKind kind);

struct Symbol
{
    std::string name;
    SymbolKind kind = SymbolKind::Variable;
    SymbolScope scope = SymbolScope::File;
    // Dotted names of the enclosing types (and functions for locals): "Outer.Inner". An
    // extension's members have the extended type's name.
    std::string container;
    std::string file;
    // The name token, 1-based; columns count bytes.
    uint32_t line = 1;
    uint32_t column = 1;
    // The end of the declaration: the closing brace of its body or its last token.
    uint32_t endLine = 1;
    uint32_t endColumn = 1;
    // Signature or type text after the name: "(_ a: Int) -> Int", ": Int", ": Base, Proto".
    std::string detail;
    bool isConstant = false;
    uint32_t offset = 0;
    uint32_t visibleBegin = 0;
    uint32_t visibleEnd = 0;
    // Index of the enclosing symbol in the same list, or -1.
    int parent = -1;
};

struct ScopeRange
{
    uint32_t begin = 0;
    uint32_t end = 0;
    std::string qualified;
    bool isType = false;
    int symbol = -1;
};

struct FileScan
{
    std::vector<Symbol> symbols;
    std::vector<ScopeRange> scopes;
};

// Reads the declarations of one Swift source from its tokens.
FileScan ScanDeclarations(const std::string& path, std::string_view source,
                          const std::vector<Token>& tokens);

} // namespace FeatherOS::SwiftDiag

#endif
