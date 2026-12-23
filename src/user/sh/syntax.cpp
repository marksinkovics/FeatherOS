#include "user/sh/syntax.h"

#include "user/sh/words.h"

#include <ctype.h>
#include <stdlib.h>

namespace FeatherOS::User::Sh
{

namespace
{

enum class TokenType : unsigned char
{
    Word,
    IoNumber,
    Operator,
    Newline,
    End,
    Error,
};

struct Token
{
    TokenType type = TokenType::End;
    std::string text;
    int line = 0;
};

bool IsBlank(char c)
{
    return c == ' ' || c == '\t';
}

bool IsOperatorStart(char c)
{
    return c == '|' || c == '&' || c == ';' || c == '(' || c == ')' || c == '<' || c == '>';
}

struct PendingHereDocument
{
    std::shared_ptr<HereDocument> document;
    std::string delimiter;
    bool strip_tabs;
};

class Lexer
{
public:
    explicit Lexer(const std::string& text) : text_(text) {}

    Token Next();
    void AddHereDocument(const PendingHereDocument& pending)
    {
        pending_.push_back(pending);
    }
    const std::string& Message() const
    {
        return message_;
    }
    int Line() const
    {
        return line_;
    }

private:
    void SkipBlanks();
    void ReadHereDocuments();
    bool ScanWord(std::string* word);

    const std::string& text_;
    size_t position_ = 0;
    int line_ = 1;
    std::vector<PendingHereDocument> pending_;
    std::string message_;
};

void Lexer::SkipBlanks()
{
    for (;;)
    {
        if (position_ < text_.size() && IsBlank(text_[position_]))
        {
            ++position_;
        }
        else if (position_ + 1 < text_.size() && text_[position_] == '\\' &&
                 text_[position_ + 1] == '\n')
        {
            position_ += 2;
            ++line_;
        }
        else
        {
            return;
        }
    }
}

void Lexer::ReadHereDocuments()
{
    for (const PendingHereDocument& pending : pending_)
    {
        for (;;)
        {
            if (position_ >= text_.size())
            {
                break;
            }
            size_t end = text_.find('\n', position_);
            const bool last = end == std::string::npos;
            if (last)
            {
                end = text_.size();
            }
            std::string line = text_.substr(position_, end - position_);
            position_ = last ? end : end + 1;
            ++line_;
            if (pending.strip_tabs)
            {
                line.erase(0, line.find_first_not_of('\t'));
            }
            if (line == pending.delimiter)
            {
                break;
            }
            pending.document->body += line;
            pending.document->body += '\n';
        }
    }
    pending_.clear();
}

bool Lexer::ScanWord(std::string* word)
{
    while (position_ < text_.size())
    {
        const char c = text_[position_];
        if (c == '\\')
        {
            if (position_ + 1 >= text_.size())
            {
                *word += c;
                ++position_;
            }
            else if (text_[position_ + 1] == '\n')
            {
                position_ += 2;
                ++line_;
            }
            else
            {
                word->append(text_, position_, 2);
                position_ += 2;
            }
        }
        else if (c == '\'')
        {
            const size_t close = text_.find('\'', position_ + 1);
            if (close == std::string::npos)
            {
                message_ = "unterminated single quote";
                return false;
            }
            for (size_t index = position_; index <= close; ++index)
            {
                line_ += text_[index] == '\n' ? 1 : 0;
            }
            word->append(text_, position_, close + 1 - position_);
            position_ = close + 1;
        }
        else if (c == '"' || c == '`' || c == '$')
        {
            const size_t end = SkipQuoted(text_, position_);
            if (end == std::string::npos)
            {
                message_ = c == '"'   ? "unterminated double quote"
                           : c == '`' ? "unterminated backquote"
                                      : "unterminated expansion";
                return false;
            }
            for (size_t index = position_; index < end; ++index)
            {
                line_ += text_[index] == '\n' ? 1 : 0;
            }
            word->append(text_, position_, end - position_);
            position_ = end;
        }
        else if (IsBlank(c) || c == '\n' || IsOperatorStart(c))
        {
            break;
        }
        else
        {
            *word += c;
            ++position_;
        }
    }
    return true;
}

Token Lexer::Next()
{
    SkipBlanks();
    Token token;
    token.line = line_;
    if (position_ >= text_.size())
    {
        return token;
    }
    const char c = text_[position_];
    if (c == '#')
    {
        while (position_ < text_.size() && text_[position_] != '\n')
        {
            ++position_;
        }
        return Next();
    }
    if (c == '\n')
    {
        ++position_;
        ++line_;
        ReadHereDocuments();
        token.type = TokenType::Newline;
        return token;
    }
    if (IsOperatorStart(c))
    {
        static const char* const Operators[] = {"<<-", "&&", "||", ";;", ">>", "<<", "<&", ">&",
                                                "<>",  "|",  "&",  ";",  "(",  ")",  "<",  ">"};
        for (const char* op : Operators)
        {
            const std::string text = op;
            if (text_.compare(position_, text.size(), text) == 0)
            {
                position_ += text.size();
                token.type = TokenType::Operator;
                token.text = text;
                return token;
            }
        }
    }
    if (!ScanWord(&token.text))
    {
        token.type = TokenType::Error;
        return token;
    }
    token.type = TokenType::Word;
    if (position_ < text_.size() && (text_[position_] == '<' || text_[position_] == '>') &&
        token.text.find_first_not_of("0123456789") == std::string::npos)
    {
        token.type = TokenType::IoNumber;
    }
    return token;
}

bool IsName(const std::string& text)
{
    if (text.empty() || isdigit(static_cast<unsigned char>(text[0])) != 0)
    {
        return false;
    }
    for (const char c : text)
    {
        if (isalnum(static_cast<unsigned char>(c)) == 0 && c != '_')
        {
            return false;
        }
    }
    return true;
}

class Parser
{
public:
    explicit Parser(const std::string& text) : lexer_(text)
    {
        Advance();
    }

    std::shared_ptr<List> ParseProgram(ParseError* error);

private:
    void Advance();
    bool IsWord(const char* text) const
    {
        return token_.type == TokenType::Word && token_.text == text;
    }
    bool IsOperator(const char* text) const
    {
        return token_.type == TokenType::Operator && token_.text == text;
    }
    bool AtStop() const;
    void Fail(const std::string& message);
    void SkipNewlines();
    bool Expect(const char* word);
    std::shared_ptr<List> ParseList();
    bool ParseAndOr(AndOr* result);
    bool ParsePipeline(Pipeline* result);
    std::shared_ptr<Command> ParseCommand();
    std::shared_ptr<Command> ParseSimple();
    std::shared_ptr<Command> ParseIf();
    std::shared_ptr<Command> ParseFor();
    std::shared_ptr<Command> ParseWhile(bool until);
    std::shared_ptr<Command> ParseCase();
    std::shared_ptr<Command> ParseFunction(const std::string& name);
    bool ParseRedirect(std::vector<Redirect>* redirects);
    void ParseRedirects(std::vector<Redirect>* redirects);
    bool IsRedirectStart() const
    {
        return token_.type == TokenType::IoNumber ||
               (token_.type == TokenType::Operator &&
                (token_.text == "<" || token_.text == ">" || token_.text == ">>" ||
                 token_.text == "<<" || token_.text == "<<-" || token_.text == "<&" ||
                 token_.text == ">&" || token_.text == "<>"));
    }

    Lexer lexer_;
    Token token_;
    bool failed_ = false;
    std::string message_;
    int error_line_ = 0;
};

void Parser::Advance()
{
    token_ = lexer_.Next();
    if (token_.type == TokenType::Error)
    {
        Fail(lexer_.Message());
    }
}

void Parser::Fail(const std::string& message)
{
    if (!failed_)
    {
        failed_ = true;
        message_ = message;
        error_line_ = token_.line;
    }
    token_ = Token{};
}

void Parser::SkipNewlines()
{
    while (token_.type == TokenType::Newline)
    {
        Advance();
    }
}

bool Parser::AtStop() const
{
    if (token_.type == TokenType::End)
    {
        return true;
    }
    if (token_.type == TokenType::Operator)
    {
        return token_.text == ")" || token_.text == ";;";
    }
    if (token_.type == TokenType::Word)
    {
        static const char* const Stops[] = {"then", "else", "elif", "fi",
                                            "do",   "done", "esac", "}"};
        for (const char* stop : Stops)
        {
            if (token_.text == stop)
            {
                return true;
            }
        }
    }
    return false;
}

bool Parser::Expect(const char* word)
{
    if (!IsWord(word))
    {
        Fail(std::string("expected '") + word + "'");
        return false;
    }
    Advance();
    return true;
}

std::shared_ptr<List> Parser::ParseProgram(ParseError* error)
{
    std::shared_ptr<List> list = ParseList();
    if (!failed_ && token_.type != TokenType::End)
    {
        Fail("unexpected '" + token_.text + "'");
    }
    if (failed_)
    {
        error->message = message_;
        error->line = error_line_;
        return nullptr;
    }
    return list;
}

std::shared_ptr<List> Parser::ParseList()
{
    auto list = std::make_shared<List>();
    for (;;)
    {
        SkipNewlines();
        while (IsOperator(";"))
        {
            Advance();
            SkipNewlines();
        }
        if (failed_ || AtStop())
        {
            break;
        }
        AndOr item;
        if (!ParseAndOr(&item))
        {
            break;
        }
        if (IsOperator("&"))
        {
            item.background = true;
            Advance();
        }
        else if (IsOperator(";") || token_.type == TokenType::Newline)
        {
            Advance();
        }
        else if (!AtStop())
        {
            Fail("unexpected '" + token_.text + "'");
        }
        list->items.push_back(std::move(item));
    }
    return list;
}

bool Parser::ParseAndOr(AndOr* result)
{
    if (!ParsePipeline(&result->first))
    {
        return false;
    }
    while (IsOperator("&&") || IsOperator("||"))
    {
        AndOrStep step;
        step.on_success = token_.text == "&&";
        Advance();
        SkipNewlines();
        if (!ParsePipeline(&step.pipeline))
        {
            return false;
        }
        result->rest.push_back(std::move(step));
    }
    return !failed_;
}

bool Parser::ParsePipeline(Pipeline* result)
{
    if (IsWord("!"))
    {
        result->negate = true;
        Advance();
    }
    for (;;)
    {
        std::shared_ptr<Command> command = ParseCommand();
        if (command == nullptr)
        {
            return false;
        }
        result->commands.push_back(std::move(command));
        if (!IsOperator("|"))
        {
            return !failed_;
        }
        Advance();
        SkipNewlines();
    }
}

std::shared_ptr<Command> Parser::ParseCommand()
{
    if (failed_)
    {
        return nullptr;
    }
    std::shared_ptr<Command> command;
    const int line = token_.line;
    if (IsWord("if"))
    {
        command = ParseIf();
    }
    else if (IsWord("for"))
    {
        command = ParseFor();
    }
    else if (IsWord("while") || IsWord("until"))
    {
        command = ParseWhile(token_.text == "until");
    }
    else if (IsWord("case"))
    {
        command = ParseCase();
    }
    else if (IsWord("{") || IsOperator("("))
    {
        const bool group = IsWord("{");
        Advance();
        command = std::make_shared<Command>();
        command->kind = group ? CommandKind::Group : CommandKind::Subshell;
        command->body = ParseList();
        if (!failed_)
        {
            if (group)
            {
                Expect("}");
            }
            else if (IsOperator(")"))
            {
                Advance();
            }
            else
            {
                Fail("expected ')'");
            }
        }
    }
    else
    {
        if (AtStop())
        {
            Fail("unexpected '" + token_.text + "'");
            return nullptr;
        }
        command = ParseSimple();
        if (command != nullptr && command->kind == CommandKind::Function)
        {
            command->line = line;
            return command;
        }
        if (command != nullptr)
        {
            command->line = line;
        }
        return failed_ ? nullptr : command;
    }
    if (failed_ || command == nullptr)
    {
        return nullptr;
    }
    command->line = line;
    ParseRedirects(&command->redirects);
    return failed_ ? nullptr : command;
}

bool Parser::ParseRedirect(std::vector<Redirect>* redirects)
{
    Redirect redirect;
    bool numbered = false;
    if (token_.type == TokenType::IoNumber)
    {
        redirect.descriptor = ParseInteger(token_.text);
        numbered = true;
        Advance();
    }
    const std::string op = token_.text;
    if (op == "<")
    {
        redirect.op = RedirectOp::Input;
    }
    else if (op == ">")
    {
        redirect.op = RedirectOp::Output;
    }
    else if (op == ">>")
    {
        redirect.op = RedirectOp::Append;
    }
    else if (op == "<>")
    {
        redirect.op = RedirectOp::ReadWrite;
    }
    else if (op == "<&")
    {
        redirect.op = RedirectOp::DuplicateInput;
    }
    else if (op == ">&")
    {
        redirect.op = RedirectOp::DuplicateOutput;
    }
    else if (op == "<<" || op == "<<-")
    {
        redirect.op = RedirectOp::HereDocument;
    }
    else
    {
        Fail("bad redirection");
        return false;
    }
    if (!numbered)
    {
        redirect.descriptor =
            (redirect.op == RedirectOp::Input || redirect.op == RedirectOp::ReadWrite ||
             redirect.op == RedirectOp::DuplicateInput || redirect.op == RedirectOp::HereDocument)
                ? 0
                : 1;
    }
    Advance();
    if (token_.type != TokenType::Word)
    {
        Fail("a redirection needs a word");
        return false;
    }
    redirect.target = token_.text;
    if (redirect.op == RedirectOp::HereDocument)
    {
        redirect.here = std::make_shared<HereDocument>();
        redirect.here->expand = IsPlainWord(token_.text);
        lexer_.AddHereDocument({redirect.here, RemoveQuotes(token_.text), op == "<<-"});
    }
    Advance();
    redirects->push_back(std::move(redirect));
    return true;
}

void Parser::ParseRedirects(std::vector<Redirect>* redirects)
{
    while (!failed_ && IsRedirectStart())
    {
        if (!ParseRedirect(redirects))
        {
            return;
        }
    }
}

std::shared_ptr<Command> Parser::ParseSimple()
{
    auto command = std::make_shared<Command>();
    while (!failed_)
    {
        if (IsRedirectStart())
        {
            if (!ParseRedirect(&command->redirects))
            {
                return nullptr;
            }
        }
        else if (token_.type == TokenType::Word)
        {
            const size_t equals = token_.text.find('=');
            if (command->words.empty() && equals != std::string::npos &&
                IsName(token_.text.substr(0, equals)))
            {
                command->assignments.push_back(
                    {token_.text.substr(0, equals), token_.text.substr(equals + 1)});
                Advance();
                continue;
            }
            const std::string word = token_.text;
            Advance();
            if (command->words.empty() && command->assignments.empty() &&
                command->redirects.empty() && IsOperator("(") && IsName(word))
            {
                return ParseFunction(word);
            }
            command->words.push_back(word);
        }
        else
        {
            break;
        }
    }
    if (failed_)
    {
        return nullptr;
    }
    if (command->words.empty() && command->assignments.empty() && command->redirects.empty())
    {
        Fail("unexpected '" + token_.text + "'");
        return nullptr;
    }
    return command;
}

std::shared_ptr<Command> Parser::ParseFunction(const std::string& name)
{
    Advance();
    if (!IsOperator(")"))
    {
        Fail("expected ')' in a function definition");
        return nullptr;
    }
    Advance();
    SkipNewlines();
    auto command = std::make_shared<Command>();
    command->kind = CommandKind::Function;
    command->name = name;
    command->function_body = ParseCommand();
    return command->function_body == nullptr ? nullptr : command;
}

std::shared_ptr<Command> Parser::ParseIf()
{
    auto command = std::make_shared<Command>();
    command->kind = CommandKind::If;
    Advance();
    for (;;)
    {
        IfClause clause;
        clause.condition = ParseList();
        if (!Expect("then"))
        {
            return nullptr;
        }
        clause.body = ParseList();
        command->clauses.push_back(std::move(clause));
        if (failed_)
        {
            return nullptr;
        }
        if (IsWord("elif"))
        {
            Advance();
            continue;
        }
        break;
    }
    if (IsWord("else"))
    {
        Advance();
        command->otherwise = ParseList();
    }
    return Expect("fi") ? command : nullptr;
}

std::shared_ptr<Command> Parser::ParseFor()
{
    auto command = std::make_shared<Command>();
    command->kind = CommandKind::For;
    Advance();
    if (token_.type != TokenType::Word || !IsName(token_.text))
    {
        Fail("expected a variable name after 'for'");
        return nullptr;
    }
    command->name = token_.text;
    Advance();
    SkipNewlines();
    if (IsWord("in"))
    {
        command->has_words = true;
        Advance();
        while (token_.type == TokenType::Word)
        {
            command->words.push_back(token_.text);
            Advance();
        }
    }
    if (IsOperator(";") || token_.type == TokenType::Newline)
    {
        Advance();
    }
    SkipNewlines();
    if (!Expect("do"))
    {
        return nullptr;
    }
    command->body = ParseList();
    return Expect("done") ? command : nullptr;
}

std::shared_ptr<Command> Parser::ParseWhile(bool until)
{
    auto command = std::make_shared<Command>();
    command->kind = CommandKind::While;
    command->until = until;
    Advance();
    command->condition = ParseList();
    if (!Expect("do"))
    {
        return nullptr;
    }
    command->body = ParseList();
    return Expect("done") ? command : nullptr;
}

std::shared_ptr<Command> Parser::ParseCase()
{
    auto command = std::make_shared<Command>();
    command->kind = CommandKind::Case;
    Advance();
    if (token_.type != TokenType::Word)
    {
        Fail("expected a word after 'case'");
        return nullptr;
    }
    command->words.push_back(token_.text);
    Advance();
    SkipNewlines();
    if (!Expect("in"))
    {
        return nullptr;
    }
    for (;;)
    {
        SkipNewlines();
        if (failed_)
        {
            return nullptr;
        }
        if (IsWord("esac"))
        {
            Advance();
            return command;
        }
        CaseItem item;
        if (IsOperator("("))
        {
            Advance();
        }
        for (;;)
        {
            if (token_.type != TokenType::Word)
            {
                Fail("expected a case pattern");
                return nullptr;
            }
            item.patterns.push_back(token_.text);
            Advance();
            if (IsOperator("|"))
            {
                Advance();
                continue;
            }
            break;
        }
        if (!IsOperator(")"))
        {
            Fail("expected ')' after a case pattern");
            return nullptr;
        }
        Advance();
        item.body = ParseList();
        command->items.push_back(std::move(item));
        if (failed_)
        {
            return nullptr;
        }
        if (IsOperator(";;"))
        {
            Advance();
        }
        else if (!IsWord("esac"))
        {
            Fail("expected ';;' or 'esac'");
            return nullptr;
        }
    }
}

} // namespace

std::shared_ptr<List> Parse(const std::string& text, ParseError* error)
{
    Parser parser(text);
    return parser.ParseProgram(error);
}

bool IsPlainWord(const std::string& raw)
{
    return raw.find_first_of("'\"\\") == std::string::npos;
}

} // namespace FeatherOS::User::Sh
