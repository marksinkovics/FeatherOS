#include "swift_index.h"

#include <algorithm>

namespace FeatherOS::SwiftDiag
{

namespace
{

constexpr int SupertypeDepth = 4;

std::string Lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string LastComponent(const std::string& name)
{
    const size_t dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(dot + 1);
}

// "Outer.Inner" matches "Inner" and itself; extensions are named by what the author wrote.
bool SameType(const std::string& container, const std::string& type)
{
    if (container == type)
    {
        return true;
    }
    return LastComponent(container) == LastComponent(type) &&
           (container.find('.') == std::string::npos || type.find('.') == std::string::npos);
}

// The type names after the colon of a declaration's detail: ": Base, Proto where T: X".
std::vector<std::string> Supertypes(const std::string& detail)
{
    std::vector<std::string> names;
    size_t colon = std::string::npos;
    int angle = 0;
    for (size_t i = 0; i < detail.size(); i++)
    {
        if (detail[i] == '<')
        {
            angle++;
        }
        else if (detail[i] == '>')
        {
            angle--;
        }
        else if (detail[i] == ':' && angle == 0)
        {
            colon = i;
            break;
        }
        else if (detail.compare(i, 5, "where") == 0 && angle == 0)
        {
            break;
        }
    }
    if (colon == std::string::npos)
    {
        return names;
    }
    std::string current;
    angle = 0;
    for (size_t i = colon + 1; i <= detail.size(); i++)
    {
        const char c = i < detail.size() ? detail[i] : ',';
        if (c == '<')
        {
            angle++;
        }
        else if (c == '>')
        {
            angle--;
        }
        if ((c == ',' && angle == 0) ||
            (i + 5 < detail.size() && detail.compare(i, 5, "where") == 0 && angle == 0 &&
             (i == 0 || detail[i - 1] == ' ')))
        {
            const size_t begin = current.find_first_not_of(' ');
            if (begin != std::string::npos)
            {
                std::string name = current.substr(begin);
                const size_t generic = name.find('<');
                if (generic != std::string::npos)
                {
                    name.resize(generic);
                }
                while (!name.empty() && name.back() == ' ')
                {
                    name.pop_back();
                }
                names.push_back(name);
            }
            current.clear();
            if (c != ',')
            {
                break;
            }
        }
        else
        {
            current += c;
        }
    }
    return names;
}

} // namespace

void SwiftIndex::SetFile(const std::string& path, const std::string& text)
{
    auto file = std::make_unique<File>();
    file->path = path;
    file->text = text;
    file->tokens = Tokenize(file->text);
    file->scan = ScanDeclarations(path, file->text, file->tokens);
    m_files[path] = std::move(file);
}

void SwiftIndex::RemoveFile(const std::string& path)
{
    m_files.erase(path);
}

void SwiftIndex::Clear()
{
    m_files.clear();
}

bool SwiftIndex::HasFile(const std::string& path) const
{
    return m_files.count(path) != 0;
}

const SwiftIndex::File* SwiftIndex::Find(const std::string& path) const
{
    const auto found = m_files.find(path);
    return found == m_files.end() ? nullptr : found->second.get();
}

int SwiftIndex::TokenAt(const File& file, uint32_t line, uint32_t column) const
{
    int atEnd = -1;
    for (size_t i = 0; i < file.tokens.size(); i++)
    {
        const Token& token = file.tokens[i];
        if (token.line > line)
        {
            break;
        }
        const bool word = token.kind == TokenKind::Identifier || token.kind == TokenKind::Keyword;
        if (token.line != line || !word)
        {
            continue;
        }
        if (column >= token.column && column < token.column + token.text.size())
        {
            return static_cast<int>(i);
        }
        if (column == token.column + token.text.size())
        {
            atEnd = static_cast<int>(i);
        }
    }
    return atEnd;
}

std::string SwiftIndex::IdentifierAt(const std::string& path, uint32_t line, uint32_t column) const
{
    const File* file = Find(path);
    if (file == nullptr)
    {
        return {};
    }
    const int token = TokenAt(*file, line, column);
    return token < 0 ? std::string() : std::string(IdentifierName(file->tokens[token]));
}

std::vector<Symbol> SwiftIndex::EnclosingTypes(const File& file, uint32_t offset) const
{
    std::vector<const ScopeRange*> chain;
    for (const ScopeRange& range : file.scan.scopes)
    {
        if (range.isType && range.begin <= offset && offset < range.end)
        {
            chain.push_back(&range);
        }
    }
    // Scopes are recorded in the order they open, so the innermost is last.
    std::reverse(chain.begin(), chain.end());
    std::vector<Symbol> types;
    for (const ScopeRange* range : chain)
    {
        if (range->symbol >= 0)
        {
            types.push_back(file.scan.symbols[range->symbol]);
        }
    }
    return types;
}

std::vector<Symbol> SwiftIndex::Members(const std::string& type, int depth) const
{
    std::vector<Symbol> found;
    std::vector<std::string> supers;
    for (const auto& entry : m_files)
    {
        for (const Symbol& symbol : entry.second->scan.symbols)
        {
            if (symbol.scope == SymbolScope::Member && SameType(symbol.container, type))
            {
                found.push_back(symbol);
            }
            else if (IsTypeKind(symbol.kind) && symbol.scope != SymbolScope::Local &&
                     (symbol.name == type || symbol.name == LastComponent(type)) && depth > 0)
            {
                for (const std::string& name : Supertypes(symbol.detail))
                {
                    supers.push_back(name);
                }
            }
        }
    }
    for (const std::string& name : supers)
    {
        if (name != type && depth > 0)
        {
            for (Symbol& symbol : Members(name, depth - 1))
            {
                found.push_back(std::move(symbol));
            }
        }
    }
    return found;
}

std::vector<Symbol> SwiftIndex::LookUp(const File& file, int tokenIndex) const
{
    const Token& token = file.tokens[tokenIndex];
    const std::string name(IdentifierName(token));
    const uint32_t offset = token.offset;
    std::vector<Symbol> result;

    const bool dotted = tokenIndex > 0 && file.tokens[tokenIndex - 1].kind == TokenKind::Operator &&
                        file.tokens[tokenIndex - 1].text == ".";
    if (dotted)
    {
        std::vector<Symbol> receivers;
        bool known = false;
        if (tokenIndex >= 2 && !file.tokens[tokenIndex - 1].newlineBefore)
        {
            const Token& before = file.tokens[tokenIndex - 2];
            if (before.text == "self" || before.text == "Self")
            {
                for (const Symbol& type : EnclosingTypes(file, offset))
                {
                    receivers.push_back(type);
                }
                known = !receivers.empty();
            }
            else if (before.kind == TokenKind::Identifier)
            {
                for (const Symbol& symbol : LookUp(file, tokenIndex - 2))
                {
                    if (IsTypeKind(symbol.kind))
                    {
                        receivers.push_back(symbol);
                    }
                    else if (symbol.kind == SymbolKind::TypeAlias)
                    {
                        receivers.push_back(symbol);
                    }
                }
                known = !receivers.empty();
            }
        }
        for (const Symbol& type : receivers)
        {
            const std::string qualified =
                type.container.empty() ? type.name : type.container + "." + type.name;
            for (Symbol& member : Members(qualified, SupertypeDepth))
            {
                if (member.name == name)
                {
                    result.push_back(std::move(member));
                }
            }
        }
        if (result.empty() && !known)
        {
            for (const auto& entry : m_files)
            {
                for (const Symbol& symbol : entry.second->scan.symbols)
                {
                    if (symbol.scope == SymbolScope::Member && symbol.name == name)
                    {
                        result.push_back(symbol);
                    }
                }
            }
        }
        return result;
    }

    const Symbol* local = nullptr;
    for (const Symbol& symbol : file.scan.symbols)
    {
        if (symbol.scope == SymbolScope::Local && symbol.name == name &&
            symbol.visibleBegin <= offset && offset < symbol.visibleEnd)
        {
            if (local == nullptr || symbol.visibleBegin > local->visibleBegin ||
                (symbol.visibleBegin == local->visibleBegin && symbol.offset > local->offset))
            {
                local = &symbol;
            }
        }
    }
    if (local != nullptr)
    {
        result.push_back(*local);
        return result;
    }

    for (const Symbol& type : EnclosingTypes(file, offset))
    {
        const std::string qualified = type.kind == SymbolKind::Extension || type.container.empty()
                                          ? type.name
                                          : type.container + "." + type.name;
        for (Symbol& member : Members(qualified, SupertypeDepth))
        {
            if (member.name == name)
            {
                result.push_back(std::move(member));
            }
        }
        if (!result.empty())
        {
            return result;
        }
    }

    for (const Symbol& symbol : file.scan.symbols)
    {
        if (symbol.scope == SymbolScope::File && symbol.name == name &&
            symbol.kind != SymbolKind::Extension)
        {
            result.push_back(symbol);
        }
    }
    if (!result.empty())
    {
        return result;
    }
    for (const auto& entry : m_files)
    {
        if (entry.second.get() == &file)
        {
            continue;
        }
        for (const Symbol& symbol : entry.second->scan.symbols)
        {
            if (symbol.scope == SymbolScope::File && symbol.name == name &&
                symbol.kind != SymbolKind::Extension)
            {
                result.push_back(symbol);
            }
        }
    }
    return result;
}

std::vector<Symbol> SwiftIndex::Definition(const std::string& path, uint32_t line,
                                           uint32_t column) const
{
    const File* file = Find(path);
    if (file == nullptr)
    {
        return {};
    }
    const int token = TokenAt(*file, line, column);
    if (token < 0 || file->tokens[token].kind != TokenKind::Identifier)
    {
        return {};
    }
    return LookUp(*file, token);
}

std::vector<Location> SwiftIndex::References(const std::string& path, uint32_t line,
                                             uint32_t column, bool includeDeclaration) const
{
    std::vector<Location> locations;
    const File* origin = Find(path);
    if (origin == nullptr)
    {
        return locations;
    }
    const int token = TokenAt(*origin, line, column);
    if (token < 0 || origin->tokens[token].kind != TokenKind::Identifier)
    {
        return locations;
    }
    const std::string name(IdentifierName(origin->tokens[token]));
    const std::vector<Symbol> definitions = LookUp(*origin, token);
    const bool local = !definitions.empty() && definitions.front().scope == SymbolScope::Local;
    for (const auto& entry : m_files)
    {
        const File& file = *entry.second;
        if (local && file.path != definitions.front().file)
        {
            continue;
        }
        for (const Token& candidate : file.tokens)
        {
            if (candidate.kind != TokenKind::Identifier || IdentifierName(candidate) != name)
            {
                continue;
            }
            if (local && (candidate.offset < definitions.front().visibleBegin ||
                          candidate.offset >= definitions.front().visibleEnd))
            {
                continue;
            }
            Location where;
            where.file = file.path;
            where.line = candidate.line;
            where.column = candidate.column;
            where.length = static_cast<uint32_t>(candidate.text.size());
            for (const Symbol& symbol : file.scan.symbols)
            {
                if (symbol.offset == candidate.offset)
                {
                    where.isDeclaration = true;
                    break;
                }
            }
            if (where.isDeclaration && !includeDeclaration)
            {
                continue;
            }
            locations.push_back(where);
        }
    }
    return locations;
}

std::vector<Symbol> SwiftIndex::DocumentSymbols(const std::string& path) const
{
    std::vector<Symbol> symbols;
    const File* file = Find(path);
    if (file == nullptr)
    {
        return symbols;
    }
    for (const Symbol& symbol : file->scan.symbols)
    {
        if (symbol.scope != SymbolScope::Local)
        {
            symbols.push_back(symbol);
        }
    }
    return symbols;
}

OutlineNode SwiftIndex::Outline(const std::string& path) const
{
    OutlineNode root;
    const File* file = Find(path);
    if (file == nullptr)
    {
        return root;
    }
    const std::vector<Symbol>& all = file->scan.symbols;
    std::vector<int> order;
    for (size_t i = 0; i < all.size(); i++)
    {
        if (all[i].scope != SymbolScope::Local)
        {
            order.push_back(static_cast<int>(i));
        }
    }
    std::vector<int> owner(all.size(), -1);
    for (const int index : order)
    {
        int parent = all[index].parent;
        while (parent >= 0 && all[parent].scope == SymbolScope::Local)
        {
            parent = all[parent].parent;
        }
        owner[index] = parent;
    }
    struct Builder
    {
        const std::vector<Symbol>& all;
        const std::vector<int>& order;
        const std::vector<int>& owner;
        OutlineNode Build(int index) const
        {
            OutlineNode node;
            node.symbol = all[index];
            for (const int child : order)
            {
                if (owner[child] == index)
                {
                    node.children.push_back(Build(child));
                }
            }
            return node;
        }
    };
    const Builder builder{all, order, owner};
    for (const int index : order)
    {
        if (owner[index] < 0)
        {
            root.children.push_back(builder.Build(index));
        }
    }
    return root;
}

std::vector<Symbol> SwiftIndex::Search(const std::string& query, size_t limit) const
{
    std::vector<Symbol> found;
    const std::string needle = Lower(query);
    for (const auto& entry : m_files)
    {
        for (const Symbol& symbol : entry.second->scan.symbols)
        {
            if (symbol.scope != SymbolScope::Local &&
                Lower(symbol.name).find(needle) != std::string::npos)
            {
                found.push_back(symbol);
                if (found.size() >= limit)
                {
                    return found;
                }
            }
        }
    }
    return found;
}

} // namespace FeatherOS::SwiftDiag
