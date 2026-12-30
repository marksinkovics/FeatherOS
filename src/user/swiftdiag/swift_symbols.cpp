#include "swift_symbols.h"

#include <limits.h>

#include <algorithm>

namespace FeatherOS::SwiftDiag
{

const char* SymbolKindName(SymbolKind kind)
{
    switch (kind)
    {
    case SymbolKind::Struct:
        return "struct";
    case SymbolKind::Class:
        return "class";
    case SymbolKind::Actor:
        return "actor";
    case SymbolKind::Enum:
        return "enum";
    case SymbolKind::Protocol:
        return "protocol";
    case SymbolKind::Extension:
        return "extension";
    case SymbolKind::TypeAlias:
        return "typealias";
    case SymbolKind::AssociatedType:
        return "associatedtype";
    case SymbolKind::Function:
        return "func";
    case SymbolKind::Initializer:
        return "init";
    case SymbolKind::Deinitializer:
        return "deinit";
    case SymbolKind::Subscript:
        return "subscript";
    case SymbolKind::Variable:
        return "var";
    case SymbolKind::EnumCase:
        return "case";
    case SymbolKind::Parameter:
        return "parameter";
    case SymbolKind::GenericParameter:
        return "generic";
    case SymbolKind::Operator:
        return "operator";
    case SymbolKind::PrecedenceGroup:
        return "precedencegroup";
    case SymbolKind::Macro:
        return "macro";
    }
    return "";
}

bool IsTypeKind(SymbolKind kind)
{
    return kind == SymbolKind::Struct || kind == SymbolKind::Class || kind == SymbolKind::Actor ||
           kind == SymbolKind::Enum || kind == SymbolKind::Protocol ||
           kind == SymbolKind::Extension;
}

namespace
{

constexpr uint32_t Forever = UINT32_MAX;
constexpr size_t LookAheadLimit = 60;

enum class BodyKind
{
    File,
    Type,
    Enum,
    Function,
    Block,
};

struct Scope
{
    BodyKind kind = BodyKind::Block;
    int symbol = -1;
    std::string qualified;
    uint32_t open = 0;
    int paren = 0;
    int range = -1;
    std::vector<int> locals;
};

struct Pending
{
    bool active = false;
    int symbol = -1;
    BodyKind body = BodyKind::Block;
    std::string qualified;
    bool signature = false;
    bool binding = false;
    uint32_t nameEnd = 0;
    std::vector<int> locals;
};

bool OnlyAngles(std::string_view text)
{
    return !text.empty() && text.find_first_not_of("<>") == std::string_view::npos;
}

int AngleDelta(const Token& token)
{
    if (token.kind != TokenKind::Operator || !OnlyAngles(token.text))
    {
        return 0;
    }
    int delta = 0;
    for (const char c : token.text)
    {
        delta += c == '<' ? 1 : -1;
    }
    return delta;
}

std::string Squash(std::string_view text)
{
    std::string out;
    bool space = false;
    for (const char c : text)
    {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r')
        {
            space = !out.empty();
            continue;
        }
        if (space)
        {
            out += ' ';
            space = false;
        }
        out += c;
    }
    return out;
}

class Scanner
{
public:
    Scanner(const std::string& path, std::string_view source, const std::vector<Token>& tokens)
        : m_path(path), m_source(source), m_tokens(tokens)
    {
    }

    FileScan Run()
    {
        Scope file;
        file.kind = BodyKind::File;
        Push(file, 0);
        size_t i = 0;
        while (i < m_tokens.size())
        {
            i = Step(i);
        }
        FinishPending(m_tokens.empty() ? 0 : m_tokens.size() - 1);
        while (!m_stack.empty())
        {
            Pop(static_cast<uint32_t>(m_source.size()), m_tokens.empty() ? 1 : LastLine(),
                LastColumn());
        }
        return std::move(m_out);
    }

private:
    uint32_t LastLine() const
    {
        return m_tokens.back().line;
    }
    uint32_t LastColumn() const
    {
        return m_tokens.back().column + static_cast<uint32_t>(m_tokens.back().text.size());
    }

    const Token* At(size_t index) const
    {
        return index < m_tokens.size() ? &m_tokens[index] : nullptr;
    }

    bool Punct(size_t index, char c) const
    {
        const Token* token = At(index);
        return token != nullptr && token->kind == TokenKind::Punctuation && token->text[0] == c;
    }

    bool Word(size_t index, std::string_view text) const
    {
        const Token* token = At(index);
        return token != nullptr &&
               (token->kind == TokenKind::Identifier || token->kind == TokenKind::Keyword) &&
               token->text == text;
    }

    bool Op(size_t index, std::string_view text) const
    {
        const Token* token = At(index);
        return token != nullptr && token->kind == TokenKind::Operator && token->text == text;
    }

    bool IsName(size_t index) const
    {
        const Token* token = At(index);
        return token != nullptr && token->kind == TokenKind::Identifier;
    }

    bool AfterDot(size_t index) const
    {
        return index > 0 && Op(index - 1, ".");
    }

    Scope& Top()
    {
        return m_stack.back();
    }

    void Push(Scope scope, uint32_t begin)
    {
        ScopeRange range;
        range.begin = begin;
        range.end = Forever;
        range.qualified = scope.qualified;
        range.isType = scope.kind == BodyKind::Type || scope.kind == BodyKind::Enum;
        range.symbol = scope.symbol;
        scope.range = static_cast<int>(m_out.scopes.size());
        scope.open = begin;
        m_out.scopes.push_back(range);
        m_stack.push_back(std::move(scope));
    }

    void Pop(uint32_t offset, uint32_t line, uint32_t column)
    {
        Scope scope = std::move(m_stack.back());
        m_stack.pop_back();
        for (const int local : scope.locals)
        {
            if (m_out.symbols[local].visibleEnd == Forever)
            {
                m_out.symbols[local].visibleEnd = offset;
            }
        }
        if (scope.symbol >= 0)
        {
            m_out.symbols[scope.symbol].endLine = line;
            m_out.symbols[scope.symbol].endColumn = column;
        }
        m_out.scopes[scope.range].end = offset;
    }

    SymbolScope CurrentScope()
    {
        switch (m_stack.back().kind)
        {
        case BodyKind::File:
            return SymbolScope::File;
        case BodyKind::Type:
        case BodyKind::Enum:
            return SymbolScope::Member;
        default:
            return SymbolScope::Local;
        }
    }

    int Declare(size_t nameIndex, SymbolKind kind, bool constant = false, bool forceLocal = false,
                std::string name = {})
    {
        const Token& token = m_tokens[nameIndex];
        Symbol symbol;
        symbol.name = name.empty() ? std::string(IdentifierName(token)) : std::move(name);
        symbol.kind = kind;
        symbol.scope = forceLocal ? SymbolScope::Local : CurrentScope();
        symbol.container = Top().qualified;
        symbol.file = m_path;
        symbol.line = token.line;
        symbol.column = token.column;
        symbol.endLine = token.line;
        symbol.endColumn = token.column + static_cast<uint32_t>(token.text.size());
        symbol.isConstant = constant;
        symbol.offset = token.offset;
        symbol.visibleBegin = 0;
        symbol.visibleEnd = Forever;
        symbol.parent = Top().symbol;
        if (symbol.scope == SymbolScope::Local)
        {
            const bool hoisted =
                IsTypeKind(kind) || kind == SymbolKind::Function || kind == SymbolKind::TypeAlias;
            symbol.visibleBegin = hoisted ? Top().open : token.offset;
        }
        const bool scoped = symbol.scope == SymbolScope::Local && !forceLocal;
        m_out.symbols.push_back(std::move(symbol));
        const int index = static_cast<int>(m_out.symbols.size() - 1);
        if (scoped)
        {
            Top().locals.push_back(index);
        }
        return index;
    }

    void FinishPending(size_t lastToken)
    {
        if (!m_pending.active)
        {
            return;
        }
        Symbol& symbol = m_out.symbols[m_pending.symbol];
        if (lastToken < m_tokens.size())
        {
            const Token& last = m_tokens[lastToken];
            const uint32_t end = last.offset + static_cast<uint32_t>(last.text.size());
            if (m_pending.signature && end > m_pending.nameEnd)
            {
                symbol.detail = Squash(m_source.substr(m_pending.nameEnd, end - m_pending.nameEnd));
            }
            symbol.endLine = last.line;
            symbol.endColumn = last.column + static_cast<uint32_t>(last.text.size());
            for (const int local : m_pending.locals)
            {
                m_out.symbols[local].visibleEnd = end;
            }
        }
        m_pending = Pending();
    }

    void BeginPending(int symbol, BodyKind body, const std::string& qualified, bool signature,
                      size_t nameToken)
    {
        FinishPending(nameToken > 0 ? nameToken - 1 : 0);
        m_pending.active = true;
        m_pending.symbol = symbol;
        m_pending.body = body;
        m_pending.qualified = qualified;
        m_pending.signature = signature;
        const Token& name = m_tokens[nameToken];
        m_pending.nameEnd = name.offset + static_cast<uint32_t>(name.text.size());
    }

    std::string Qualify(const std::string& name) const
    {
        const std::string& base = m_stack.back().qualified;
        return base.empty() ? name : base + "." + name;
    }

    size_t SkipBalanced(size_t index) const
    {
        const char open = m_tokens[index].text[0];
        const char close = open == '(' ? ')' : open == '[' ? ']' : '}';
        int depth = 0;
        for (size_t i = index; i < m_tokens.size(); i++)
        {
            if (m_tokens[i].kind != TokenKind::Punctuation)
            {
                continue;
            }
            if (m_tokens[i].text[0] == open)
            {
                depth++;
            }
            else if (m_tokens[i].text[0] == close && --depth == 0)
            {
                return i + 1;
            }
        }
        return m_tokens.size();
    }

    size_t Step(size_t i)
    {
        const Token& token = m_tokens[i];
        Scope& top = Top();
        if (m_pending.binding && token.newlineBefore && top.paren == 0 && i > 0)
        {
            FinishPending(i - 1);
        }
        if (token.kind == TokenKind::Punctuation)
        {
            switch (token.text[0])
            {
            case '{':
                OpenBrace(i);
                break;
            case '}':
                FinishPending(i - 1);
                if (m_stack.size() > 1)
                {
                    Pop(token.offset + 1, token.line, token.column + 1);
                }
                m_bindingList = false;
                break;
            case '(':
            case '[':
                top.paren++;
                break;
            case ')':
            case ']':
                top.paren = std::max(0, top.paren - 1);
                break;
            case ';':
                FinishPending(i - 1);
                m_bindingList = false;
                break;
            case ',':
                if (m_bindingList && top.paren == 0)
                {
                    m_expectBinding = true;
                }
                break;
            default:
                break;
            }
            return i + 1;
        }
        if (token.newlineBefore && top.paren == 0 && !m_expectBinding)
        {
            m_bindingList = false;
        }
        if (m_expectBinding)
        {
            m_expectBinding = false;
            if (IsName(i) && (Punct(i + 1, ':') || Op(i + 1, "=") || Punct(i + 1, ',')))
            {
                const int symbol = Declare(i, SymbolKind::Variable, m_bindingConstant);
                FillBindingType(symbol, i + 1);
                return i + 1;
            }
        }
        if (token.kind == TokenKind::Attribute)
        {
            const Token* next = At(i + 1);
            if (next != nullptr && Punct(i + 1, '(') &&
                next->offset == token.offset + token.text.size())
            {
                return SkipBalanced(i + 1);
            }
            return i + 1;
        }
        if (top.paren != 0 || AfterDot(i))
        {
            return i + 1;
        }
        if (token.kind != TokenKind::Keyword && token.kind != TokenKind::Identifier)
        {
            return i + 1;
        }
        const std::string_view text = token.text;
        if (text == "func")
        {
            return ParseFunction(i, SymbolKind::Function, i + 1);
        }
        if (text == "init")
        {
            return ParseFunction(i, SymbolKind::Initializer, i);
        }
        if (text == "subscript")
        {
            return ParseFunction(i, SymbolKind::Subscript, i);
        }
        if (text == "deinit")
        {
            const int symbol = Declare(i, SymbolKind::Deinitializer);
            BeginPending(symbol, BodyKind::Function, Qualify("deinit"), true, i);
            return i + 1;
        }
        if (text == "macro" && IsName(i + 1))
        {
            return ParseFunction(i, SymbolKind::Macro, i + 1);
        }
        if (text == "struct" || text == "enum" || text == "protocol" || text == "class" ||
            (text == "actor" && token.kind == TokenKind::Identifier))
        {
            return ParseType(i);
        }
        if (text == "extension")
        {
            return ParseExtension(i);
        }
        if (text == "typealias" || text == "associatedtype")
        {
            if (IsName(i + 1))
            {
                FinishPending(i - 1);
                const int symbol = Declare(i + 1, text == "typealias" ? SymbolKind::TypeAlias
                                                                      : SymbolKind::AssociatedType);
                (void)symbol;
                return i + 2;
            }
            return i + 1;
        }
        if (text == "var" || text == "let")
        {
            return ParseBinding(i);
        }
        if (text == "case" && Top().kind == BodyKind::Enum)
        {
            return ParseEnumCases(i);
        }
        if (text == "for")
        {
            ParseForBindings(i);
            return i + 1;
        }
        if (text == "import")
        {
            size_t j = i + 1;
            while (j < m_tokens.size() && !m_tokens[j].newlineBefore && !Punct(j, ';'))
            {
                j++;
            }
            return j;
        }
        if (text == "operator" && i > 0 && IsName(i - 1) &&
            (m_tokens[i - 1].text == "infix" || m_tokens[i - 1].text == "prefix" ||
             m_tokens[i - 1].text == "postfix") &&
            At(i + 1) != nullptr)
        {
            FinishPending(i - 1);
            Declare(i + 1, SymbolKind::Operator, false, false, std::string(m_tokens[i + 1].text));
            return i + 2;
        }
        if (text == "precedencegroup" && IsName(i + 1))
        {
            const int symbol = Declare(i + 1, SymbolKind::PrecedenceGroup);
            BeginPending(symbol, BodyKind::Block, Qualify(std::string(m_tokens[i + 1].text)), false,
                         i + 1);
            return i + 2;
        }
        return i + 1;
    }

    void OpenBrace(size_t i)
    {
        const Token& token = m_tokens[i];
        Scope scope;
        const bool usePending = m_pending.active && Top().paren == 0;
        if (usePending)
        {
            scope.kind = m_pending.body;
            scope.symbol = m_pending.symbol;
            scope.qualified = m_pending.qualified;
            scope.locals = std::move(m_pending.locals);
            Symbol& symbol = m_out.symbols[m_pending.symbol];
            if (m_pending.signature && i > 0)
            {
                const Token& last = m_tokens[i - 1];
                const uint32_t end = last.offset + static_cast<uint32_t>(last.text.size());
                if (end > m_pending.nameEnd)
                {
                    symbol.detail =
                        Squash(m_source.substr(m_pending.nameEnd, end - m_pending.nameEnd));
                }
            }
            m_pending = Pending();
        }
        else
        {
            scope.kind = BodyKind::Block;
            scope.qualified = Top().qualified;
        }
        const bool closureCandidate =
            scope.kind == BodyKind::Block && i > 0 && !Word(i - 1, "else") && !Word(i - 1, "do") &&
            !Word(i - 1, "defer") && !Word(i - 1, "repeat") && !Word(i - 1, "try");
        Push(std::move(scope), token.offset);
        if (closureCandidate)
        {
            ParseClosureParameters(i + 1);
        }
        m_bindingList = false;
    }

    // Generic parameters between '<' and the matching '>', declared into `locals`.
    size_t ParseGenerics(size_t index, std::vector<int>* locals)
    {
        if (At(index) == nullptr || m_tokens[index].kind != TokenKind::Operator ||
            m_tokens[index].text[0] != '<' || !OnlyAngles(m_tokens[index].text))
        {
            return index;
        }
        int depth = 0;
        bool expectName = false;
        size_t i = index;
        const size_t limit = std::min(m_tokens.size(), index + 400);
        for (; i < limit; i++)
        {
            const Token& token = m_tokens[i];
            if (token.kind == TokenKind::Punctuation && token.text[0] == '{')
            {
                return i;
            }
            const int delta = AngleDelta(token);
            if (delta != 0)
            {
                depth += delta;
                if (depth == 1 && delta > 0)
                {
                    expectName = true;
                }
                if (depth <= 0)
                {
                    return i + 1;
                }
                continue;
            }
            if (depth == 1 && token.kind == TokenKind::Punctuation && token.text[0] == ',')
            {
                expectName = true;
            }
            else if (depth == 1 && expectName && token.kind == TokenKind::Identifier)
            {
                if (token.text == "each" && IsName(i + 1))
                {
                    continue;
                }
                locals->push_back(Declare(i, SymbolKind::GenericParameter, false, true));
                expectName = false;
            }
            else if (depth == 1 && token.kind != TokenKind::Identifier)
            {
                expectName = false;
            }
        }
        return i;
    }

    size_t ParseParameters(size_t open, const std::string& container, std::vector<int>* locals)
    {
        size_t i = open + 1;
        while (i < m_tokens.size())
        {
            // One parameter: names before the colon, then type and default up to a depth 0 comma.
            std::vector<size_t> names;
            bool colon = false;
            bool defaultValue = false;
            int depth = 0;
            int angle = 0;
            size_t typeStart = 0;
            for (; i < m_tokens.size(); i++)
            {
                const Token& token = m_tokens[i];
                if (token.kind == TokenKind::Punctuation)
                {
                    const char c = token.text[0];
                    if (c == '(' || c == '[' || c == '{')
                    {
                        depth++;
                    }
                    else if (c == ')' || c == ']' || c == '}')
                    {
                        if (depth == 0)
                        {
                            break;
                        }
                        depth--;
                    }
                    else if (c == ',' && depth == 0 && angle <= 0)
                    {
                        break;
                    }
                    else if (c == ':' && depth == 0 && !colon)
                    {
                        colon = true;
                        typeStart = i + 1;
                    }
                    continue;
                }
                if (colon && !defaultValue)
                {
                    angle += AngleDelta(token);
                    if (Op(i, "="))
                    {
                        defaultValue = true;
                    }
                }
                else if (!colon && depth == 0 && token.kind == TokenKind::Identifier)
                {
                    names.push_back(i);
                }
            }
            if (!names.empty())
            {
                const size_t pick = names.size() >= 2 ? names[1] : names[0];
                if (m_tokens[pick].text != "_")
                {
                    const int symbol = Declare(pick, SymbolKind::Parameter, true, true);
                    m_out.symbols[symbol].container = container;
                    if (colon && typeStart < i)
                    {
                        const uint32_t begin = m_tokens[typeStart].offset;
                        size_t last = i - 1;
                        if (defaultValue)
                        {
                            while (last > typeStart && !Op(last, "="))
                            {
                                last--;
                            }
                            last = last > typeStart ? last - 1 : typeStart;
                        }
                        const Token& end = m_tokens[last];
                        const uint32_t finish = end.offset + static_cast<uint32_t>(end.text.size());
                        if (finish > begin)
                        {
                            m_out.symbols[symbol].detail =
                                Squash(m_source.substr(begin, finish - begin));
                        }
                    }
                    locals->push_back(symbol);
                }
            }
            if (i >= m_tokens.size())
            {
                return i;
            }
            if (Punct(i, ')'))
            {
                return i + 1;
            }
            i++;
        }
        return i;
    }

    size_t ParseFunction(size_t keyword, SymbolKind kind, size_t nameIndex)
    {
        const Token* name = At(nameIndex);
        if (name == nullptr ||
            (kind == SymbolKind::Function && name->kind != TokenKind::Identifier &&
             name->kind != TokenKind::Operator))
        {
            return keyword + 1;
        }
        FinishPending(keyword > 0 ? keyword - 1 : 0);
        const std::string display = kind == SymbolKind::Function || kind == SymbolKind::Macro
                                        ? std::string(IdentifierName(*name))
                                        : std::string(name->text);
        const int symbol = Declare(nameIndex, kind, false, false, display);
        const std::string qualified = Qualify(display);
        size_t i = nameIndex + 1;
        if (kind == SymbolKind::Initializer && (Op(i, "?") || Op(i, "!")) &&
            m_tokens[i].offset == name->offset + name->text.size())
        {
            m_out.symbols[symbol].name += std::string(m_tokens[i].text);
            i++;
        }
        BeginPending(symbol, BodyKind::Function, qualified, true, i - 1);
        i = ParseGenerics(i, &m_pending.locals);
        if (Punct(i, '('))
        {
            i = ParseParameters(i, qualified, &m_pending.locals);
        }
        return i;
    }

    size_t ParseType(size_t keyword)
    {
        const std::string_view text = m_tokens[keyword].text;
        if (!IsName(keyword + 1) || (keyword > 0 && Punct(keyword - 1, ':')) ||
            (keyword > 0 && Punct(keyword - 1, ',')))
        {
            return keyword + 1;
        }
        if (text == "class")
        {
            static constexpr std::string_view modifiers[] = {
                "final",    "override", "lazy",    "dynamic",  "required", "convenience",
                "mutating", "weak",     "unowned", "indirect", "optional", "nonisolated"};
            const std::string_view next = m_tokens[keyword + 1].text;
            if (std::find(std::begin(modifiers), std::end(modifiers), next) !=
                    std::end(modifiers) &&
                At(keyword + 2) != nullptr && !Punct(keyword + 2, '{') && !Punct(keyword + 2, ':'))
            {
                return keyword + 1;
            }
        }
        SymbolKind kind = SymbolKind::Struct;
        BodyKind body = BodyKind::Type;
        if (text == "enum")
        {
            kind = SymbolKind::Enum;
            body = BodyKind::Enum;
        }
        else if (text == "protocol")
        {
            kind = SymbolKind::Protocol;
        }
        else if (text == "class")
        {
            kind = SymbolKind::Class;
        }
        else if (text == "actor")
        {
            kind = SymbolKind::Actor;
        }
        FinishPending(keyword - (keyword > 0 ? 1 : 0));
        const size_t nameIndex = keyword + 1;
        const int symbol = Declare(nameIndex, kind);
        const std::string qualified = Qualify(m_out.symbols[symbol].name);
        BeginPending(symbol, body, qualified, true, nameIndex);
        return ParseGenerics(nameIndex + 1, &m_pending.locals);
    }

    size_t ParseExtension(size_t keyword)
    {
        size_t i = keyword + 1;
        if (!IsName(i))
        {
            return i;
        }
        const size_t first = i;
        std::string name(IdentifierName(m_tokens[i]));
        i++;
        while (Op(i, ".") && IsName(i + 1))
        {
            name += "." + std::string(IdentifierName(m_tokens[i + 1]));
            i += 2;
        }
        FinishPending(keyword > 0 ? keyword - 1 : 0);
        const int symbol = Declare(first, SymbolKind::Extension, false, false, name);
        BeginPending(symbol, BodyKind::Type, name, true, i - 1);
        return i;
    }

    void FillBindingType(int symbol, size_t colon)
    {
        if (!Punct(colon, ':'))
        {
            return;
        }
        int depth = 0;
        int angle = 0;
        size_t last = colon;
        for (size_t i = colon + 1; i < m_tokens.size(); i++)
        {
            const Token& token = m_tokens[i];
            if (token.newlineBefore && depth == 0 && angle <= 0)
            {
                break;
            }
            if (token.kind == TokenKind::Punctuation)
            {
                const char c = token.text[0];
                if (c == '(' || c == '[')
                {
                    depth++;
                }
                else if (c == ')' || c == ']')
                {
                    if (--depth < 0)
                    {
                        break;
                    }
                }
                else if ((c == '{' || c == '}' || c == ';') ||
                         (c == ',' && depth == 0 && angle <= 0))
                {
                    break;
                }
            }
            else if (token.kind == TokenKind::Operator)
            {
                if (token.text == "=" && depth == 0)
                {
                    break;
                }
                angle += AngleDelta(token);
            }
            last = i;
        }
        if (last > colon)
        {
            const uint32_t begin = m_tokens[colon + 1].offset;
            const Token& end = m_tokens[last];
            const uint32_t finish = end.offset + static_cast<uint32_t>(end.text.size());
            m_out.symbols[symbol].detail = ": " + Squash(m_source.substr(begin, finish - begin));
        }
    }

    size_t ParseBinding(size_t keyword)
    {
        const bool constant = m_tokens[keyword].text == "let";
        FinishPending(keyword > 0 ? keyword - 1 : 0);
        size_t i = keyword + 1;
        std::vector<int> declared;
        int depth = 0;
        while (i < m_tokens.size())
        {
            const Token& token = m_tokens[i];
            if (token.kind == TokenKind::Punctuation && token.text[0] == '(')
            {
                depth++;
            }
            else if (token.kind == TokenKind::Punctuation && token.text[0] == ')')
            {
                if (depth == 0)
                {
                    break;
                }
                depth--;
            }
            else if (token.kind == TokenKind::Punctuation && token.text[0] == ',' && depth > 0)
            {
            }
            else if (token.kind == TokenKind::Operator && (token.text == "." || token.text == "?"))
            {
            }
            else if (token.kind == TokenKind::Keyword &&
                     (token.text == "let" || token.text == "var") && depth > 0)
            {
            }
            else if (token.kind == TokenKind::Identifier)
            {
                const bool caseName = i > keyword + 1 && Op(i - 1, ".");
                const bool call =
                    Punct(i + 1, '(') && m_tokens[i + 1].offset == token.offset + token.text.size();
                if (token.text != "_" && !caseName && !call)
                {
                    declared.push_back(Declare(i, SymbolKind::Variable, constant));
                }
            }
            else
            {
                break;
            }
            i++;
        }
        if (declared.empty())
        {
            return keyword + 1;
        }
        for (const int symbol : declared)
        {
            FillBindingType(symbol, i);
        }
        m_bindingList = true;
        m_bindingConstant = constant;
        const int last = declared.back();
        const bool accessorOwner = declared.size() == 1;
        if (accessorOwner)
        {
            BeginPending(last, BodyKind::Block, Qualify(m_out.symbols[last].name), false,
                         static_cast<size_t>(i - 1));
            m_pending.binding = true;
        }
        return i;
    }

    size_t ParseEnumCases(size_t keyword)
    {
        FinishPending(keyword > 0 ? keyword - 1 : 0);
        size_t i = keyword + 1;
        while (IsName(i))
        {
            const int symbol = Declare(i, SymbolKind::EnumCase);
            i++;
            if (Punct(i, '(') && !m_tokens[i].newlineBefore)
            {
                const size_t end = SkipBalanced(i);
                const uint32_t begin = m_tokens[i].offset;
                const Token& close = m_tokens[end - 1];
                m_out.symbols[symbol].detail =
                    Squash(m_source.substr(begin, close.offset + close.text.size() - begin));
                i = end;
            }
            if (Op(i, "="))
            {
                i++;
                while (i < m_tokens.size() && !Punct(i, ',') && !m_tokens[i].newlineBefore)
                {
                    i++;
                }
            }
            if (Punct(i, ','))
            {
                i++;
                continue;
            }
            break;
        }
        return i;
    }

    void ParseForBindings(size_t keyword)
    {
        std::vector<size_t> names;
        size_t j = keyword + 1;
        const size_t limit = std::min(m_tokens.size(), keyword + 40);
        for (; j < limit; j++)
        {
            const Token& token = m_tokens[j];
            if (token.kind == TokenKind::Keyword && token.text == "in")
            {
                break;
            }
            if (Punct(j, '{') || Punct(j, '}') || Punct(j, ';') ||
                (token.kind == TokenKind::Keyword &&
                 (token.text == "let" || token.text == "var" || token.text == "case")))
            {
                return;
            }
            if (token.kind == TokenKind::Identifier && token.text != "_" && !Op(j - 1, ".") &&
                !Punct(j + 1, '(') && !Op(j + 1, "."))
            {
                names.push_back(j);
            }
        }
        if (j >= limit)
        {
            return;
        }
        for (const size_t name : names)
        {
            const int symbol = Declare(name, SymbolKind::Variable, true, true);
            Top().locals.push_back(symbol);
        }
    }

    void ParseClosureParameters(size_t start)
    {
        size_t j = start;
        if (Punct(j, '['))
        {
            j = SkipBalanced(j);
        }
        std::vector<size_t> names;
        bool parenthesised = Punct(j, '(');
        const size_t limit = std::min(m_tokens.size(), start + LookAheadLimit);
        int depth = 0;
        bool colon = false;
        bool found = false;
        for (; j < limit; j++)
        {
            const Token& token = m_tokens[j];
            if (token.kind == TokenKind::Keyword && token.text == "in" && depth == 0)
            {
                found = true;
                break;
            }
            if (token.kind == TokenKind::Punctuation)
            {
                const char c = token.text[0];
                if (c == '(' || c == '[')
                {
                    depth++;
                    colon = false;
                }
                else if (c == ')' || c == ']')
                {
                    depth--;
                }
                else if (c == ':' && depth == 1)
                {
                    colon = true;
                }
                else if (c == ',' && depth <= 1)
                {
                    colon = false;
                }
                else if (c == '{' || c == '}' || c == ';')
                {
                    return;
                }
                continue;
            }
            if (token.kind == TokenKind::Keyword && token.text != "in" && token.text != "inout" &&
                token.text != "throws" && token.text != "rethrows" && token.text != "self" &&
                token.text != "Self" && token.text != "Any")
            {
                return;
            }
            if (token.kind == TokenKind::Operator && depth == 0 && token.text != "->" &&
                token.text != "?" && token.text != "!" && token.text != ".")
            {
                return;
            }
            if (token.kind == TokenKind::Operator && depth == 1 && token.text == "=")
            {
                return;
            }
            if (token.kind == TokenKind::Identifier && token.text != "_" && !colon &&
                ((parenthesised && depth == 1) || (!parenthesised && depth == 0)))
            {
                names.push_back(j);
            }
            if (token.newlineBefore && j > start + 12)
            {
                return;
            }
        }
        if (!found)
        {
            return;
        }
        // For "(a b: Int)" style labels the last name before the colon is the binding.
        std::vector<size_t> bound;
        for (size_t k = 0; k < names.size(); k++)
        {
            const bool nextIsName = k + 1 < names.size() && !Punct(names[k] + 1, ',') &&
                                    !Punct(names[k] + 1, ':') && names[k + 1] == names[k] + 1;
            if (!nextIsName)
            {
                bound.push_back(names[k]);
            }
        }
        for (const size_t name : bound)
        {
            const int symbol = Declare(name, SymbolKind::Parameter, true, true);
            Top().locals.push_back(symbol);
        }
    }

    std::string m_path;
    std::string_view m_source;
    const std::vector<Token>& m_tokens;
    FileScan m_out;
    std::vector<Scope> m_stack;
    Pending m_pending;
    bool m_bindingList = false;
    bool m_expectBinding = false;
    bool m_bindingConstant = false;
};

} // namespace

FileScan ScanDeclarations(const std::string& path, std::string_view source,
                          const std::vector<Token>& tokens)
{
    return Scanner(path, source, tokens).Run();
}

} // namespace FeatherOS::SwiftDiag
