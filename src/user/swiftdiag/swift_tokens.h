#ifndef FEATHEROS_USER_SWIFTDIAG_SWIFT_TOKENS_H
#define FEATHEROS_USER_SWIFTDIAG_SWIFT_TOKENS_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SwiftDiag
{

enum class TokenKind
{
    Identifier,
    Keyword,
    Number,
    String,
    Operator,
    Punctuation,
    Attribute,
    Directive,
};

// Lines and columns are 1-based; a column counts bytes, as the Swift compiler's diagnostics do.
// `text` points into the source passed to Tokenize, which must outlive the tokens. A String token
// covers a whole literal; the tokens of its interpolations follow it.
struct Token
{
    TokenKind kind = TokenKind::Punctuation;
    std::string_view text;
    uint32_t offset = 0;
    uint32_t line = 1;
    uint32_t column = 1;
    // True when a line break lies between the previous token and this one.
    bool newlineBefore = false;
};

// Comments are dropped. Backtick identifiers are Identifier tokens with the backticks in `text`.
std::vector<Token> Tokenize(std::string_view source);

bool IsSwiftKeyword(std::string_view word);

// The name a token declares or refers to: backticks removed.
std::string_view IdentifierName(const Token& token);

} // namespace FeatherOS::SwiftDiag

#endif
