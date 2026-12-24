#include <ctype.h>
#include "awk_engine.h"

#include <math.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <map>
#include <unordered_map>

extern char** environ;

namespace FeatherOS::User::Tools
{

namespace
{

enum class Kind : unsigned char
{
    Uninit,
    Num,
    Str,
    StrNum,
};

struct Value
{
    Kind kind = Kind::Uninit;
    double num = 0;
    std::string str;
};

using Array = std::map<std::string, Value>;

struct Var
{
    Value value;
    std::shared_ptr<Array> array;
};

bool LooksNumeric(const std::string& text, double* number)
{
    const char* start = text.c_str();
    while (*start == ' ' || *start == '\t' || *start == '\n')
    {
        ++start;
    }
    if (*start == '\0')
    {
        return false;
    }
    char* end = nullptr;
    const double result = strtod(start, &end);
    if (end == start)
    {
        return false;
    }
    while (*end == ' ' || *end == '\t' || *end == '\n')
    {
        ++end;
    }
    if (*end != '\0')
    {
        return false;
    }
    *number = result;
    return true;
}

Value MakeNum(double number)
{
    Value value;
    value.kind = Kind::Num;
    value.num = number;
    return value;
}

Value MakeStr(const std::string& text)
{
    Value value;
    value.kind = Kind::Str;
    value.str = text;
    return value;
}

Value MakeInput(const std::string& text)
{
    Value value;
    value.str = text;
    value.kind = LooksNumeric(text, &value.num) ? Kind::StrNum : Kind::Str;
    return value;
}

enum class Tok : unsigned char
{
    End,
    Newline,
    Number,
    String,
    Ere,
    FuncName,
    Name,
    Builtin,
    Begin,
    EndKw,
    Function,
    If,
    Else,
    While,
    For,
    Do,
    Break,
    Continue,
    Next,
    Exit,
    Return,
    Delete,
    In,
    Getline,
    Print,
    Printf,
    LBrace,
    RBrace,
    LParen,
    RParen,
    LBracket,
    RBracket,
    Semicolon,
    Comma,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Caret,
    Not,
    Greater,
    Less,
    Pipe,
    Question,
    Colon,
    Tilde,
    NoMatch,
    Dollar,
    Assign,
    AddAssign,
    SubAssign,
    MulAssign,
    DivAssign,
    ModAssign,
    PowAssign,
    Equal,
    LessEqual,
    GreaterEqual,
    NotEqual,
    Incr,
    Decr,
    And,
    Or,
    Append,
};

struct Token
{
    Tok kind;
    std::string text;
    double number = 0;
    int line = 0;
};

enum class Op : unsigned char
{
    Num,
    Str,
    Regex,
    Var,
    Field,
    Index,
    Assign,
    Cond,
    Or,
    And,
    In,
    Match,
    NoMatch,
    Compare,
    Concat,
    Binary,
    Neg,
    Plus,
    Not,
    PreInc,
    PostInc,
    Call,
    UserCall,
    Getline,
    Group,
};

struct Node
{
    Op op = Op::Num;
    std::string text;
    double number = 0;
    int scope = 0;
    int index = 0;
    Tok token = Tok::End;
    std::vector<std::unique_ptr<Node>> kids;
};

using NodePtr = std::unique_ptr<Node>;

enum class Stmt : unsigned char
{
    Expr,
    Print,
    Printf,
    If,
    While,
    Do,
    For,
    ForIn,
    Block,
    Break,
    Continue,
    Next,
    Exit,
    Return,
    Delete,
    DeleteAll,
};

struct Statement
{
    Stmt kind = Stmt::Expr;
    std::vector<NodePtr> exprs;
    std::vector<std::unique_ptr<Statement>> body;
    // print redirection: 0 none, '>' file, 'a' append, '|' command
    char redirect = 0;
    NodePtr target;
    int scope = 0;
    int index = 0;
};

using StatementPtr = std::unique_ptr<Statement>;

struct Function
{
    std::string name;
    int parameters = 0;
    StatementPtr body;
};

struct Rule
{
    NodePtr first;
    NodePtr second;
    StatementPtr action;
    bool active = false;
    // 0 normal, 1 BEGIN, 2 END
    int special = 0;
};

enum class Flow : unsigned char
{
    Normal,
    Break,
    Continue,
    Next,
    Exit,
    Return,
};

const char* const Builtins[] = {"length",  "substr",  "index", "split", "sub",   "gsub",
                                "match",   "sprintf", "sin",   "cos",   "atan2", "exp",
                                "log",     "sqrt",    "int",   "rand",  "srand", "tolower",
                                "toupper", "system",  "close", "fflush"};

enum Special
{
    NF = 0,
    NR,
    FNR,
    FS,
    OFS,
    ORS,
    RS,
    FILENAME,
    SUBSEP,
    RSTART,
    RLENGTH,
    CONVFMT,
    ENVIRON,
    ARGC,
    ARGV,
    OFMT,
    SpecialCount,
};

const char* const SpecialNames[] = {"NF",      "NR",       "FNR",    "FS",     "OFS",     "ORS",
                                    "RS",      "FILENAME", "SUBSEP", "RSTART", "RLENGTH", "CONVFMT",
                                    "ENVIRON", "ARGC",     "ARGV",   "OFMT"};

} // namespace

struct AwkImpl
{
    std::vector<Token> tokens;
    size_t at = 0;
    std::string error;
    std::vector<Rule> rules;
    std::vector<Function> functions;
    std::unordered_map<std::string, int> function_index;
    std::unordered_map<std::string, int> globals;
    std::vector<std::string> local_names;
    bool in_function = false;
    int no_gt = 0;
    int no_in = 0;

    std::vector<Var> variables;
    std::vector<std::vector<Var>> frames;
    std::string record;
    std::vector<std::string> fields;
    bool split_done = true;
    bool record_dirty = false;
    long nf = 0;
    std::string* captured = nullptr;
    const std::string* stdin_text = nullptr;
    struct Reader
    {
        std::string data;
        size_t pos = 0;
    };
    std::map<std::string, Reader> readers;
    struct Output
    {
        FILE* stream = nullptr;
        bool pipe = false;
    };
    std::map<std::string, Output> outputs;
    std::map<std::string, std::unique_ptr<regex_t>> regexes;
    std::vector<std::string> operands;
    size_t operand_at = 0;
    bool main_open = false;
    Reader main_reader;
    bool used_file = false;
    Flow pending = Flow::Normal;
    Value return_value;
    int exit_code = 0;
    std::string field_separator_option;
    std::vector<std::pair<std::string, std::string>> assignments;
    bool has_end_rules = false;

    AwkImpl();
    ~AwkImpl();

    // parsing
    bool Fail(const std::string& message);
    const Token& Peek(size_t ahead = 0) const;
    bool Accept(Tok kind);
    bool Expect(Tok kind, const char* what);
    void SkipNewlines();
    void SkipTerminators();
    bool Lex(const std::string& source);
    bool ParseProgram();
    StatementPtr ParseBlock();
    StatementPtr ParseStatement();
    StatementPtr ParseSimple();
    bool EndOfSimple();
    NodePtr ParseExpression();
    NodePtr ParseTernary();
    NodePtr ParseOr();
    NodePtr ParseAnd();
    NodePtr ParseIn();
    NodePtr ParseMatch();
    NodePtr ParseCompare();
    NodePtr ParseConcat();
    NodePtr ParseAdditive();
    NodePtr ParseMultiplicative();
    NodePtr ParseUnary();
    NodePtr ParsePower();
    NodePtr ParsePostfix();
    NodePtr ParsePrimary();
    NodePtr ParseGetline(NodePtr command);
    NodePtr MakeVar(const std::string& name);
    bool StartsOperand() const;
    bool ParseExpressionList(std::vector<NodePtr>* list, Tok close);

    // running
    Var& Variable(int scope, int index);
    Value GetSpecial(int index);
    void SetSpecial(int index, const Value& value);
    std::string ToStr(const Value& value, bool for_output = false);
    double ToNum(const Value& value);
    bool ToBool(const Value& value);
    void EnsureSplit();
    void SplitRecord();
    void RebuildRecord();
    void SetRecord(const std::string& text);
    Value GetField(long index);
    void SetField(long index, const std::string& text);
    void SetNf(long count);
    std::vector<std::string> SplitText(const std::string& text, const std::string& separator);
    regex_t* Compile(const std::string& pattern);
    bool Matches(const std::string& text, const std::string& pattern);
    std::string RegexSource(Node* node);
    Value Eval(Node* node);
    void Store(Node* target, const Value& value);
    Array* ArrayFor(Node* node);
    std::string Subscript(Node* node);
    Value Compare(const Value& left, const Value& right, Tok op);
    Value CallBuiltin(Node* node);
    Value CallUser(Node* node);
    Value Substitute(Node* node, bool global);
    std::string Format(const std::vector<Value>& args);
    Value DoGetline(Node* node);
    bool ReadRecord(Reader* reader, std::string* record);
    bool NextMainRecord(std::string* record);
    bool OpenNextFile();
    Flow Exec(Statement* statement);
    Flow ExecList(std::vector<StatementPtr>& list);
    void Write(Statement* statement, const std::string& text);
    void WriteStdout(const std::string& text);
    void CloseAll();
    int Run(const std::vector<std::string>& files, const std::string* stdin_input,
            std::string* output);
    void ApplyAssignment(const std::string& text);
};

AwkImpl::AwkImpl()
{
    variables.resize(SpecialCount);
    for (int index = 0; index < SpecialCount; ++index)
    {
        globals[SpecialNames[index]] = index;
    }
    variables[ENVIRON].array = std::make_shared<Array>();
    variables[ARGV].array = std::make_shared<Array>();
    variables[FS].value = MakeStr(" ");
    variables[OFS].value = MakeStr(" ");
    variables[ORS].value = MakeStr("\n");
    variables[RS].value = MakeStr("\n");
    variables[SUBSEP].value = MakeStr("\034");
    variables[CONVFMT].value = MakeStr("%.6g");
    variables[OFMT].value = MakeStr("%.6g");
    variables[NF].value = MakeNum(0);
    variables[NR].value = MakeNum(0);
    variables[FNR].value = MakeNum(0);
    variables[RSTART].value = MakeNum(0);
    variables[RLENGTH].value = MakeNum(-1);
}

AwkImpl::~AwkImpl()
{
    CloseAll();
    for (auto& entry : regexes)
    {
        regfree(entry.second.get());
    }
}

bool AwkImpl::Fail(const std::string& message)
{
    if (error.empty())
    {
        error = "line " + std::to_string(Peek().line) + ": " + message;
    }
    return false;
}

const Token& AwkImpl::Peek(size_t ahead) const
{
    return tokens[std::min(at + ahead, tokens.size() - 1)];
}

bool AwkImpl::Accept(Tok kind)
{
    if (Peek().kind == kind)
    {
        ++at;
        return true;
    }
    return false;
}

bool AwkImpl::Expect(Tok kind, const char* what)
{
    if (Accept(kind))
    {
        return true;
    }
    return Fail(std::string("syntax error: expected ") + what);
}

void AwkImpl::SkipNewlines()
{
    while (Peek().kind == Tok::Newline)
    {
        ++at;
    }
}

void AwkImpl::SkipTerminators()
{
    while (Peek().kind == Tok::Newline || Peek().kind == Tok::Semicolon)
    {
        ++at;
    }
}

bool AwkImpl::Lex(const std::string& source)
{
    int line = 1;
    auto last_is_operand = [&]()
    {
        if (tokens.empty())
        {
            return false;
        }
        switch (tokens.back().kind)
        {
        case Tok::Number:
        case Tok::String:
        case Tok::Name:
        case Tok::RParen:
        case Tok::RBracket:
        case Tok::Dollar:
        case Tok::Incr:
        case Tok::Decr:
        case Tok::Builtin:
            return true;
        default:
            return false;
        }
    };
    auto add = [&](Tok kind, const std::string& text = "")
    {
        Token token;
        token.kind = kind;
        token.text = text;
        token.line = line;
        tokens.push_back(token);
    };
    size_t i = 0;
    while (i < source.size())
    {
        const char c = source[i];
        if (c == ' ' || c == '\t' || c == '\r')
        {
            ++i;
        }
        else if (c == '\\' && i + 1 < source.size() && source[i + 1] == '\n')
        {
            i += 2;
            ++line;
        }
        else if (c == '\\' && i + 2 < source.size() && source[i + 1] == '\r' &&
                 source[i + 2] == '\n')
        {
            i += 3;
            ++line;
        }
        else if (c == '\n')
        {
            add(Tok::Newline);
            ++line;
            ++i;
        }
        else if (c == '#')
        {
            while (i < source.size() && source[i] != '\n')
            {
                ++i;
            }
        }
        else if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < source.size() &&
                                            source[i + 1] >= '0' && source[i + 1] <= '9'))
        {
            char* end = nullptr;
            const double number = strtod(source.c_str() + i, &end);
            add(Tok::Number);
            tokens.back().number = number;
            i = static_cast<size_t>(end - source.c_str());
        }
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
        {
            size_t j = i;
            while (j < source.size() &&
                   ((source[j] >= 'a' && source[j] <= 'z') ||
                    (source[j] >= 'A' && source[j] <= 'Z') || source[j] == '_' ||
                    (source[j] >= '0' && source[j] <= '9')))
            {
                ++j;
            }
            const std::string word = source.substr(i, j - i);
            i = j;
            static const std::pair<const char*, Tok> keywords[] = {{"BEGIN", Tok::Begin},
                                                                   {"END", Tok::EndKw},
                                                                   {"function", Tok::Function},
                                                                   {"func", Tok::Function},
                                                                   {"if", Tok::If},
                                                                   {"else", Tok::Else},
                                                                   {"while", Tok::While},
                                                                   {"for", Tok::For},
                                                                   {"do", Tok::Do},
                                                                   {"break", Tok::Break},
                                                                   {"continue", Tok::Continue},
                                                                   {"next", Tok::Next},
                                                                   {"exit", Tok::Exit},
                                                                   {"return", Tok::Return},
                                                                   {"delete", Tok::Delete},
                                                                   {"in", Tok::In},
                                                                   {"getline", Tok::Getline},
                                                                   {"print", Tok::Print},
                                                                   {"printf", Tok::Printf}};
            bool done = false;
            for (const auto& keyword : keywords)
            {
                if (word == keyword.first)
                {
                    add(keyword.second, word);
                    done = true;
                    break;
                }
            }
            if (done)
            {
                continue;
            }
            for (const char* name : Builtins)
            {
                if (word == name)
                {
                    add(Tok::Builtin, word);
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                add(i < source.size() && source[i] == '(' ? Tok::FuncName : Tok::Name, word);
            }
        }
        else if (c == '"')
        {
            std::string text;
            ++i;
            while (i < source.size() && source[i] != '"')
            {
                if (source[i] == '\n')
                {
                    return Fail("newline in string");
                }
                if (source[i] == '\\' && i + 1 < source.size())
                {
                    ++i;
                    switch (source[i])
                    {
                    case 'n':
                        text += '\n';
                        break;
                    case 't':
                        text += '\t';
                        break;
                    case 'r':
                        text += '\r';
                        break;
                    case '\\':
                        text += '\\';
                        break;
                    case '"':
                        text += '"';
                        break;
                    case '/':
                        text += '/';
                        break;
                    case 'a':
                        text += '\a';
                        break;
                    case 'b':
                        text += '\b';
                        break;
                    case 'f':
                        text += '\f';
                        break;
                    case 'v':
                        text += '\v';
                        break;
                    case '\n':
                        ++line;
                        break;
                    default:
                        if (source[i] >= '0' && source[i] <= '7')
                        {
                            int value = 0;
                            int digits = 0;
                            while (digits < 3 && i < source.size() && source[i] >= '0' &&
                                   source[i] <= '7')
                            {
                                value = value * 8 + (source[i] - '0');
                                ++i;
                                ++digits;
                            }
                            --i;
                            text += static_cast<char>(value);
                        }
                        else
                        {
                            text += '\\';
                            text += source[i];
                        }
                    }
                    ++i;
                    continue;
                }
                text += source[i++];
            }
            if (i >= source.size())
            {
                return Fail("unterminated string");
            }
            ++i;
            add(Tok::String, text);
        }
        else if (c == '/' && !last_is_operand())
        {
            std::string text;
            ++i;
            bool in_set = false;
            while (i < source.size() && (source[i] != '/' || in_set))
            {
                if (source[i] == '\n')
                {
                    return Fail("newline in regex");
                }
                if (source[i] == '\\' && i + 1 < source.size())
                {
                    if (source[i + 1] == '/')
                    {
                        text += '/';
                    }
                    else
                    {
                        text += source[i];
                        text += source[i + 1];
                    }
                    i += 2;
                    continue;
                }
                if (source[i] == '[')
                {
                    in_set = true;
                }
                else if (source[i] == ']')
                {
                    in_set = false;
                }
                text += source[i++];
            }
            if (i >= source.size())
            {
                return Fail("unterminated regex");
            }
            ++i;
            add(Tok::Ere, text);
        }
        else
        {
            static const std::pair<const char*, Tok> operators[] = {
                {"**=", Tok::PowAssign},   {"+=", Tok::AddAssign}, {"-=", Tok::SubAssign},
                {"*=", Tok::MulAssign},    {"/=", Tok::DivAssign}, {"%=", Tok::ModAssign},
                {"^=", Tok::PowAssign},    {"==", Tok::Equal},     {"<=", Tok::LessEqual},
                {">=", Tok::GreaterEqual}, {"!=", Tok::NotEqual},  {"++", Tok::Incr},
                {"--", Tok::Decr},         {"&&", Tok::And},       {"||", Tok::Or},
                {">>", Tok::Append},       {"!~", Tok::NoMatch},   {"**", Tok::Caret},
                {"{", Tok::LBrace},        {"}", Tok::RBrace},     {"(", Tok::LParen},
                {")", Tok::RParen},        {"[", Tok::LBracket},   {"]", Tok::RBracket},
                {";", Tok::Semicolon},     {",", Tok::Comma},      {"+", Tok::Plus},
                {"-", Tok::Minus},         {"*", Tok::Star},       {"/", Tok::Slash},
                {"%", Tok::Percent},       {"^", Tok::Caret},      {"!", Tok::Not},
                {">", Tok::Greater},       {"<", Tok::Less},       {"|", Tok::Pipe},
                {"?", Tok::Question},      {":", Tok::Colon},      {"~", Tok::Tilde},
                {"$", Tok::Dollar},        {"=", Tok::Assign}};
            bool matched = false;
            for (const auto& entry : operators)
            {
                const size_t length = strlen(entry.first);
                if (source.compare(i, length, entry.first) == 0)
                {
                    add(entry.second);
                    i += length;
                    matched = true;
                    break;
                }
            }
            if (!matched)
            {
                return Fail(std::string("unexpected character '") + c + "'");
            }
        }
    }
    add(Tok::Newline);
    add(Tok::End);
    return true;
}

NodePtr AwkImpl::MakeVar(const std::string& name)
{
    auto node = std::make_unique<Node>();
    node->op = Op::Var;
    node->text = name;
    for (size_t index = 0; index < local_names.size(); ++index)
    {
        if (local_names[index] == name)
        {
            node->scope = 1;
            node->index = static_cast<int>(index);
            return node;
        }
    }
    auto found = globals.find(name);
    if (found == globals.end())
    {
        found = globals.emplace(name, static_cast<int>(variables.size())).first;
        variables.emplace_back();
    }
    node->index = found->second;
    return node;
}

bool AwkImpl::StartsOperand() const
{
    switch (Peek().kind)
    {
    case Tok::Number:
    case Tok::String:
    case Tok::Ere:
    case Tok::FuncName:
    case Tok::Name:
    case Tok::Builtin:
    case Tok::Dollar:
    case Tok::Not:
    case Tok::LParen:
    case Tok::Minus:
    case Tok::Plus:
    case Tok::Incr:
    case Tok::Decr:
        return true;
    default:
        return false;
    }
}

bool AwkImpl::ParseExpressionList(std::vector<NodePtr>* list, Tok close)
{
    SkipNewlines();
    if (Peek().kind == close)
    {
        return true;
    }
    while (true)
    {
        NodePtr item = ParseExpression();
        if (item == nullptr)
        {
            return false;
        }
        list->push_back(std::move(item));
        SkipNewlines();
        if (!Accept(Tok::Comma))
        {
            return true;
        }
        SkipNewlines();
    }
}

NodePtr AwkImpl::ParseExpression()
{
    return ParseTernary();
}

NodePtr AwkImpl::ParseTernary()
{
    NodePtr condition = ParseOr();
    if (condition == nullptr)
    {
        return nullptr;
    }
    if (Accept(Tok::Question))
    {
        SkipNewlines();
        NodePtr yes = ParseTernary();
        SkipNewlines();
        if (yes == nullptr || !Expect(Tok::Colon, "':'"))
        {
            return nullptr;
        }
        SkipNewlines();
        NodePtr no = ParseTernary();
        if (no == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Cond;
        node->kids.push_back(std::move(condition));
        node->kids.push_back(std::move(yes));
        node->kids.push_back(std::move(no));
        return node;
    }
    const Tok kind = Peek().kind;
    const bool lvalue =
        condition->op == Op::Var || condition->op == Op::Field || condition->op == Op::Index;
    if (lvalue && (kind == Tok::Assign || kind == Tok::AddAssign || kind == Tok::SubAssign ||
                   kind == Tok::MulAssign || kind == Tok::DivAssign || kind == Tok::ModAssign ||
                   kind == Tok::PowAssign))
    {
        ++at;
        SkipNewlines();
        NodePtr value = ParseTernary();
        if (value == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Assign;
        node->token = kind;
        node->kids.push_back(std::move(condition));
        node->kids.push_back(std::move(value));
        return node;
    }
    return condition;
}

NodePtr AwkImpl::ParseOr()
{
    NodePtr left = ParseAnd();
    while (left != nullptr && Peek().kind == Tok::Or)
    {
        ++at;
        SkipNewlines();
        NodePtr right = ParseAnd();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Or;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseAnd()
{
    NodePtr left = ParseIn();
    while (left != nullptr && Peek().kind == Tok::And)
    {
        ++at;
        SkipNewlines();
        NodePtr right = ParseIn();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::And;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseIn()
{
    NodePtr left = ParseMatch();
    while (left != nullptr && no_in == 0 && Peek().kind == Tok::In)
    {
        ++at;
        if (Peek().kind != Tok::Name)
        {
            Fail("expected array name after in");
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::In;
        node->kids.push_back(std::move(left));
        node->kids.push_back(MakeVar(Peek().text));
        ++at;
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseMatch()
{
    NodePtr left = ParseCompare();
    while (left != nullptr && (Peek().kind == Tok::Tilde || Peek().kind == Tok::NoMatch))
    {
        const bool negate = Peek().kind == Tok::NoMatch;
        ++at;
        NodePtr right = ParseCompare();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = negate ? Op::NoMatch : Op::Match;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseCompare()
{
    NodePtr left = ParseConcat();
    while (left != nullptr && Peek().kind == Tok::Pipe && Peek(1).kind == Tok::Getline)
    {
        ++at;
        left = ParseGetline(std::move(left));
        if (left == nullptr)
        {
            return nullptr;
        }
    }
    if (left == nullptr)
    {
        return nullptr;
    }
    const Tok kind = Peek().kind;
    if (kind == Tok::Less || kind == Tok::LessEqual || kind == Tok::Equal ||
        kind == Tok::NotEqual || kind == Tok::GreaterEqual || (kind == Tok::Greater && no_gt == 0))
    {
        ++at;
        NodePtr right = ParseConcat();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Compare;
        node->token = kind;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        return node;
    }
    return left;
}

NodePtr AwkImpl::ParseConcat()
{
    NodePtr left = ParseAdditive();
    while (left != nullptr && StartsOperand() && Peek().kind != Tok::Minus &&
           Peek().kind != Tok::Plus && !(Peek().kind == Tok::Not))
    {
        NodePtr right = ParseAdditive();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Concat;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseAdditive()
{
    NodePtr left = ParseMultiplicative();
    while (left != nullptr && (Peek().kind == Tok::Plus || Peek().kind == Tok::Minus))
    {
        const Tok kind = Peek().kind;
        ++at;
        NodePtr right = ParseMultiplicative();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Binary;
        node->token = kind;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseMultiplicative()
{
    NodePtr left = ParseUnary();
    while (left != nullptr &&
           (Peek().kind == Tok::Star || Peek().kind == Tok::Slash || Peek().kind == Tok::Percent))
    {
        const Tok kind = Peek().kind;
        ++at;
        NodePtr right = ParseUnary();
        if (right == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Binary;
        node->token = kind;
        node->kids.push_back(std::move(left));
        node->kids.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

NodePtr AwkImpl::ParseUnary()
{
    const Tok kind = Peek().kind;
    if (kind == Tok::Not || kind == Tok::Minus || kind == Tok::Plus)
    {
        ++at;
        NodePtr operand = ParseUnary();
        if (operand == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = kind == Tok::Not ? Op::Not : kind == Tok::Minus ? Op::Neg : Op::Plus;
        node->kids.push_back(std::move(operand));
        return node;
    }
    return ParsePower();
}

NodePtr AwkImpl::ParsePower()
{
    NodePtr base = ParsePostfix();
    if (base != nullptr && Peek().kind == Tok::Caret)
    {
        ++at;
        NodePtr exponent;
        if (Peek().kind == Tok::Minus || Peek().kind == Tok::Plus || Peek().kind == Tok::Not)
        {
            exponent = ParseUnary();
        }
        else
        {
            exponent = ParsePower();
        }
        if (exponent == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Binary;
        node->token = Tok::Caret;
        node->kids.push_back(std::move(base));
        node->kids.push_back(std::move(exponent));
        return node;
    }
    return base;
}

NodePtr AwkImpl::ParsePostfix()
{
    NodePtr primary = ParsePrimary();
    if (primary != nullptr && (Peek().kind == Tok::Incr || Peek().kind == Tok::Decr) &&
        (primary->op == Op::Var || primary->op == Op::Field || primary->op == Op::Index))
    {
        auto node = std::make_unique<Node>();
        node->op = Op::PostInc;
        node->number = Peek().kind == Tok::Incr ? 1 : -1;
        ++at;
        node->kids.push_back(std::move(primary));
        return node;
    }
    return primary;
}

NodePtr AwkImpl::ParseGetline(NodePtr command)
{
    // At the getline token; a command, when given, was parsed before "|".
    ++at;
    auto node = std::make_unique<Node>();
    node->op = Op::Getline;
    node->number = command != nullptr ? 2 : 0;
    NodePtr target;
    if (Peek().kind == Tok::Name || Peek().kind == Tok::Dollar)
    {
        target = ParsePrimary();
        if (target == nullptr)
        {
            return nullptr;
        }
    }
    NodePtr file;
    if (command == nullptr && Peek().kind == Tok::Less)
    {
        ++at;
        file = ParsePostfix();
        if (file == nullptr)
        {
            return nullptr;
        }
        node->number = 1;
    }
    node->kids.push_back(target != nullptr ? std::move(target) : nullptr);
    node->kids.push_back(command != nullptr ? std::move(command) : std::move(file));
    return node;
}

NodePtr AwkImpl::ParsePrimary()
{
    const Token token = Peek();
    switch (token.kind)
    {
    case Tok::Number:
    {
        ++at;
        auto node = std::make_unique<Node>();
        node->op = Op::Num;
        node->number = token.number;
        return node;
    }
    case Tok::String:
    {
        ++at;
        auto node = std::make_unique<Node>();
        node->op = Op::Str;
        node->text = token.text;
        return node;
    }
    case Tok::Ere:
    {
        ++at;
        auto node = std::make_unique<Node>();
        node->op = Op::Regex;
        node->text = token.text;
        return node;
    }
    case Tok::Dollar:
    {
        ++at;
        NodePtr operand;
        if (Peek().kind == Tok::Incr || Peek().kind == Tok::Decr)
        {
            const bool up = Peek().kind == Tok::Incr;
            ++at;
            NodePtr inner = ParsePrimary();
            if (inner == nullptr)
            {
                return nullptr;
            }
            operand = std::make_unique<Node>();
            operand->op = Op::PreInc;
            operand->number = up ? 1 : -1;
            operand->kids.push_back(std::move(inner));
        }
        else if (Peek().kind == Tok::Minus)
        {
            ++at;
            NodePtr inner = ParsePrimary();
            if (inner == nullptr)
            {
                return nullptr;
            }
            operand = std::make_unique<Node>();
            operand->op = Op::Neg;
            operand->kids.push_back(std::move(inner));
        }
        else
        {
            operand = ParsePrimary();
        }
        if (operand == nullptr)
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Field;
        node->kids.push_back(std::move(operand));
        return node;
    }
    case Tok::Incr:
    case Tok::Decr:
    {
        ++at;
        NodePtr inner = ParsePrimary();
        if (inner == nullptr ||
            (inner->op != Op::Var && inner->op != Op::Field && inner->op != Op::Index))
        {
            Fail("++ needs a variable");
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::PreInc;
        node->number = token.kind == Tok::Incr ? 1 : -1;
        node->kids.push_back(std::move(inner));
        return node;
    }
    case Tok::Minus:
    case Tok::Plus:
    case Tok::Not:
        return ParseUnary();
    case Tok::LParen:
    {
        ++at;
        const int saved_gt = no_gt;
        const int saved_in = no_in;
        no_gt = 0;
        no_in = 0;
        SkipNewlines();
        NodePtr inner = ParseExpression();
        SkipNewlines();
        if (inner != nullptr && Peek().kind == Tok::Comma)
        {
            // (i, j) in array
            auto list = std::make_unique<Node>();
            list->op = Op::Concat;
            list->text = "subscript";
            list->kids.push_back(std::move(inner));
            while (Accept(Tok::Comma))
            {
                SkipNewlines();
                NodePtr more = ParseExpression();
                if (more == nullptr)
                {
                    return nullptr;
                }
                list->kids.push_back(std::move(more));
            }
            inner = std::move(list);
        }
        no_gt = saved_gt;
        no_in = saved_in;
        if (inner == nullptr || !Expect(Tok::RParen, "')'"))
        {
            return nullptr;
        }
        auto node = std::make_unique<Node>();
        node->op = Op::Group;
        node->kids.push_back(std::move(inner));
        return node;
    }
    case Tok::Getline:
        return ParseGetline(nullptr);
    case Tok::Name:
    {
        ++at;
        NodePtr variable = MakeVar(token.text);
        if (Peek().kind == Tok::LBracket)
        {
            ++at;
            const int saved_gt = no_gt;
            const int saved_in = no_in;
            no_gt = 0;
            no_in = 0;
            auto node = std::make_unique<Node>();
            node->op = Op::Index;
            node->kids.push_back(std::move(variable));
            if (!ParseExpressionList(&node->kids, Tok::RBracket) || !Expect(Tok::RBracket, "']'"))
            {
                return nullptr;
            }
            no_gt = saved_gt;
            no_in = saved_in;
            return node;
        }
        return variable;
    }
    case Tok::FuncName:
    case Tok::Builtin:
    {
        ++at;
        auto node = std::make_unique<Node>();
        node->op = token.kind == Tok::FuncName ? Op::UserCall : Op::Call;
        node->text = token.text;
        if (token.kind == Tok::Builtin && Peek().kind != Tok::LParen)
        {
            if (token.text != "length")
            {
                Fail("builtin needs arguments");
                return nullptr;
            }
            return node;
        }
        ++at;
        const int saved_gt = no_gt;
        const int saved_in = no_in;
        no_gt = 0;
        no_in = 0;
        if (!ParseExpressionList(&node->kids, Tok::RParen) || !Expect(Tok::RParen, "')'"))
        {
            return nullptr;
        }
        no_gt = saved_gt;
        no_in = saved_in;
        return node;
    }
    default:
        Fail("syntax error");
        return nullptr;
    }
}

bool AwkImpl::EndOfSimple()
{
    const Tok kind = Peek().kind;
    if (kind == Tok::Semicolon || kind == Tok::Newline)
    {
        ++at;
        return true;
    }
    if (kind == Tok::RBrace || kind == Tok::End)
    {
        return true;
    }
    return Fail("syntax error: unexpected token");
}

StatementPtr AwkImpl::ParseSimple()
{
    auto statement = std::make_unique<Statement>();
    const Tok kind = Peek().kind;
    if (kind == Tok::Print || kind == Tok::Printf)
    {
        ++at;
        statement->kind = kind == Tok::Print ? Stmt::Print : Stmt::Printf;
        ++no_gt;
        bool grouped = false;
        if (Peek().kind == Tok::LParen)
        {
            size_t depth = 0;
            size_t scan = at;
            while (tokens[scan].kind != Tok::End)
            {
                if (tokens[scan].kind == Tok::LParen)
                {
                    ++depth;
                }
                else if (tokens[scan].kind == Tok::RParen && --depth == 0)
                {
                    break;
                }
                ++scan;
            }
            const Tok after = tokens[std::min(scan + 1, tokens.size() - 1)].kind;
            grouped = after == Tok::Semicolon || after == Tok::Newline || after == Tok::RBrace ||
                      after == Tok::Greater || after == Tok::Append || after == Tok::Pipe ||
                      after == Tok::End;
        }
        if (grouped)
        {
            ++at;
            no_gt = 0;
            if (!ParseExpressionList(&statement->exprs, Tok::RParen) || !Expect(Tok::RParen, "')'"))
            {
                return nullptr;
            }
            no_gt = 1;
        }
        else if (Peek().kind != Tok::Semicolon && Peek().kind != Tok::Newline &&
                 Peek().kind != Tok::RBrace && Peek().kind != Tok::Greater &&
                 Peek().kind != Tok::Append && Peek().kind != Tok::Pipe)
        {
            if (!ParseExpressionList(&statement->exprs, Tok::Semicolon))
            {
                return nullptr;
            }
        }
        --no_gt;
        if (Peek().kind == Tok::Greater || Peek().kind == Tok::Append || Peek().kind == Tok::Pipe)
        {
            statement->redirect = Peek().kind == Tok::Greater  ? '>'
                                  : Peek().kind == Tok::Append ? 'a'
                                                               : '|';
            ++at;
            ++no_gt;
            statement->target = ParseConcat();
            --no_gt;
            if (statement->target == nullptr)
            {
                return nullptr;
            }
        }
        return EndOfSimple() ? std::move(statement) : nullptr;
    }
    if (kind == Tok::Delete)
    {
        ++at;
        if (Peek().kind != Tok::Name)
        {
            Fail("delete needs an array");
            return nullptr;
        }
        NodePtr variable = MakeVar(Peek().text);
        ++at;
        statement->scope = variable->scope;
        statement->index = variable->index;
        if (Accept(Tok::LBracket))
        {
            statement->kind = Stmt::Delete;
            if (!ParseExpressionList(&statement->exprs, Tok::RBracket) ||
                !Expect(Tok::RBracket, "']'"))
            {
                return nullptr;
            }
        }
        else
        {
            statement->kind = Stmt::DeleteAll;
        }
        return EndOfSimple() ? std::move(statement) : nullptr;
    }
    if (kind == Tok::Break || kind == Tok::Continue || kind == Tok::Next)
    {
        ++at;
        statement->kind = kind == Tok::Break      ? Stmt::Break
                          : kind == Tok::Continue ? Stmt::Continue
                                                  : Stmt::Next;
        return EndOfSimple() ? std::move(statement) : nullptr;
    }
    if (kind == Tok::Exit || kind == Tok::Return)
    {
        ++at;
        statement->kind = kind == Tok::Exit ? Stmt::Exit : Stmt::Return;
        if (Peek().kind != Tok::Semicolon && Peek().kind != Tok::Newline &&
            Peek().kind != Tok::RBrace)
        {
            NodePtr value = ParseExpression();
            if (value == nullptr)
            {
                return nullptr;
            }
            statement->exprs.push_back(std::move(value));
        }
        return EndOfSimple() ? std::move(statement) : nullptr;
    }
    NodePtr expression = ParseExpression();
    if (expression == nullptr)
    {
        return nullptr;
    }
    statement->kind = Stmt::Expr;
    statement->exprs.push_back(std::move(expression));
    return EndOfSimple() ? std::move(statement) : nullptr;
}

StatementPtr AwkImpl::ParseBlock()
{
    if (!Expect(Tok::LBrace, "'{'"))
    {
        return nullptr;
    }
    auto block = std::make_unique<Statement>();
    block->kind = Stmt::Block;
    SkipTerminators();
    while (Peek().kind != Tok::RBrace)
    {
        if (Peek().kind == Tok::End)
        {
            Fail("missing }");
            return nullptr;
        }
        StatementPtr inner = ParseStatement();
        if (inner == nullptr)
        {
            return nullptr;
        }
        block->body.push_back(std::move(inner));
        SkipTerminators();
    }
    ++at;
    return block;
}

StatementPtr AwkImpl::ParseStatement()
{
    const Tok kind = Peek().kind;
    if (kind == Tok::LBrace)
    {
        return ParseBlock();
    }
    if (kind == Tok::Semicolon)
    {
        ++at;
        auto empty = std::make_unique<Statement>();
        empty->kind = Stmt::Block;
        return empty;
    }
    auto statement = std::make_unique<Statement>();
    if (kind == Tok::If)
    {
        ++at;
        statement->kind = Stmt::If;
        if (!Expect(Tok::LParen, "'('"))
        {
            return nullptr;
        }
        NodePtr condition = ParseExpression();
        if (condition == nullptr || !Expect(Tok::RParen, "')'"))
        {
            return nullptr;
        }
        statement->exprs.push_back(std::move(condition));
        SkipNewlines();
        StatementPtr then = ParseStatement();
        if (then == nullptr)
        {
            return nullptr;
        }
        statement->body.push_back(std::move(then));
        const size_t save = at;
        SkipTerminators();
        if (Peek().kind == Tok::Else)
        {
            ++at;
            SkipNewlines();
            StatementPtr otherwise = ParseStatement();
            if (otherwise == nullptr)
            {
                return nullptr;
            }
            statement->body.push_back(std::move(otherwise));
        }
        else
        {
            at = save;
        }
        return statement;
    }
    if (kind == Tok::While)
    {
        ++at;
        statement->kind = Stmt::While;
        if (!Expect(Tok::LParen, "'('"))
        {
            return nullptr;
        }
        NodePtr condition = ParseExpression();
        if (condition == nullptr || !Expect(Tok::RParen, "')'"))
        {
            return nullptr;
        }
        statement->exprs.push_back(std::move(condition));
        if (Peek().kind == Tok::Semicolon)
        {
            ++at;
            auto empty = std::make_unique<Statement>();
            empty->kind = Stmt::Block;
            statement->body.push_back(std::move(empty));
            return statement;
        }
        SkipNewlines();
        StatementPtr body = ParseStatement();
        if (body == nullptr)
        {
            return nullptr;
        }
        statement->body.push_back(std::move(body));
        return statement;
    }
    if (kind == Tok::Do)
    {
        ++at;
        statement->kind = Stmt::Do;
        SkipNewlines();
        StatementPtr body = ParseStatement();
        if (body == nullptr)
        {
            return nullptr;
        }
        statement->body.push_back(std::move(body));
        SkipTerminators();
        if (!Expect(Tok::While, "while") || !Expect(Tok::LParen, "'('"))
        {
            return nullptr;
        }
        NodePtr condition = ParseExpression();
        if (condition == nullptr || !Expect(Tok::RParen, "')'"))
        {
            return nullptr;
        }
        statement->exprs.push_back(std::move(condition));
        return EndOfSimple() ? std::move(statement) : nullptr;
    }
    if (kind == Tok::For)
    {
        ++at;
        if (!Expect(Tok::LParen, "'('"))
        {
            return nullptr;
        }
        if (Peek().kind == Tok::Name && Peek(1).kind == Tok::In && Peek(2).kind == Tok::Name &&
            Peek(3).kind == Tok::RParen)
        {
            statement->kind = Stmt::ForIn;
            NodePtr key = MakeVar(Peek().text);
            NodePtr array = MakeVar(Peek(2).text);
            at += 4;
            statement->exprs.push_back(std::move(key));
            statement->exprs.push_back(std::move(array));
            SkipNewlines();
            StatementPtr body = ParseStatement();
            if (body == nullptr)
            {
                return nullptr;
            }
            statement->body.push_back(std::move(body));
            return statement;
        }
        statement->kind = Stmt::For;
        // exprs: init, condition, step (any may be null); body[0] is the loop body.
        for (int part = 0; part < 3; ++part)
        {
            const Tok end = part < 2 ? Tok::Semicolon : Tok::RParen;
            if (Peek().kind == end)
            {
                statement->exprs.push_back(nullptr);
            }
            else
            {
                NodePtr expression = ParseExpression();
                if (expression == nullptr)
                {
                    return nullptr;
                }
                statement->exprs.push_back(std::move(expression));
            }
            if (!Expect(end, part < 2 ? "';'" : "')'"))
            {
                return nullptr;
            }
            SkipNewlines();
        }
        StatementPtr body;
        if (Peek().kind == Tok::Semicolon)
        {
            ++at;
            body = std::make_unique<Statement>();
            body->kind = Stmt::Block;
        }
        else
        {
            body = ParseStatement();
        }
        if (body == nullptr)
        {
            return nullptr;
        }
        statement->body.push_back(std::move(body));
        return statement;
    }
    return ParseSimple();
}

bool AwkImpl::ParseProgram()
{
    SkipTerminators();
    while (Peek().kind != Tok::End)
    {
        if (Peek().kind == Tok::Function)
        {
            ++at;
            if (Peek().kind != Tok::FuncName && Peek().kind != Tok::Name)
            {
                return Fail("function needs a name");
            }
            Function function;
            function.name = Peek().text;
            ++at;
            if (!Expect(Tok::LParen, "'('"))
            {
                return false;
            }
            local_names.clear();
            while (Peek().kind == Tok::Name)
            {
                local_names.push_back(Peek().text);
                ++at;
                Accept(Tok::Comma);
                SkipNewlines();
            }
            if (!Expect(Tok::RParen, "')'"))
            {
                return false;
            }
            function.parameters = static_cast<int>(local_names.size());
            SkipNewlines();
            in_function = true;
            function.body = ParseBlock();
            in_function = false;
            local_names.clear();
            if (function.body == nullptr)
            {
                return false;
            }
            function_index[function.name] = static_cast<int>(functions.size());
            functions.push_back(std::move(function));
        }
        else
        {
            Rule rule;
            if (Peek().kind == Tok::Begin || Peek().kind == Tok::EndKw)
            {
                rule.special = Peek().kind == Tok::Begin ? 1 : 2;
                ++at;
                SkipNewlines();
                if (Peek().kind != Tok::LBrace)
                {
                    return Fail("BEGIN and END need an action");
                }
            }
            else if (Peek().kind != Tok::LBrace)
            {
                rule.first = ParseExpression();
                if (rule.first == nullptr)
                {
                    return false;
                }
                if (Accept(Tok::Comma))
                {
                    SkipNewlines();
                    rule.second = ParseExpression();
                    if (rule.second == nullptr)
                    {
                        return false;
                    }
                }
            }
            if (Peek().kind == Tok::LBrace)
            {
                rule.action = ParseBlock();
                if (rule.action == nullptr)
                {
                    return false;
                }
            }
            if (rule.special == 2)
            {
                has_end_rules = true;
            }
            rules.push_back(std::move(rule));
        }
        SkipTerminators();
    }
    return true;
}

Var& AwkImpl::Variable(int scope, int index)
{
    return scope == 1 ? frames.back()[static_cast<size_t>(index)]
                      : variables[static_cast<size_t>(index)];
}

std::string AwkImpl::ToStr(const Value& value, bool for_output)
{
    if (value.kind == Kind::Num || (value.kind == Kind::Uninit && false))
    {
        const double number = value.num;
        if (number == floor(number) && fabs(number) < 1e16)
        {
            char text[32];
            snprintf(text, sizeof(text), "%lld", static_cast<long long>(number));
            return text;
        }
        const std::string& format = variables[for_output ? OFMT : CONVFMT].value.str;
        char text[128];
        snprintf(text, sizeof(text), format.c_str(), number);
        return text;
    }
    return value.str;
}

double AwkImpl::ToNum(const Value& value)
{
    switch (value.kind)
    {
    case Kind::Num:
    case Kind::StrNum:
        return value.num;
    case Kind::Str:
        return strtod(value.str.c_str(), nullptr);
    default:
        return 0;
    }
}

bool AwkImpl::ToBool(const Value& value)
{
    switch (value.kind)
    {
    case Kind::Num:
    case Kind::StrNum:
        return value.num != 0;
    case Kind::Str:
        return !value.str.empty();
    default:
        return false;
    }
}

std::vector<std::string> AwkImpl::SplitText(const std::string& text, const std::string& separator)
{
    std::vector<std::string> parts;
    if (text.empty())
    {
        return parts;
    }
    if (separator == " ")
    {
        size_t i = 0;
        while (i < text.size())
        {
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n'))
            {
                ++i;
            }
            if (i >= text.size())
            {
                break;
            }
            size_t j = i;
            while (j < text.size() && text[j] != ' ' && text[j] != '\t' && text[j] != '\n')
            {
                ++j;
            }
            parts.push_back(text.substr(i, j - i));
            i = j;
        }
        return parts;
    }
    if (separator.size() == 1 && separator[0] != '\\')
    {
        size_t from = 0;
        while (true)
        {
            const size_t found = text.find(separator[0], from);
            if (found == std::string::npos)
            {
                parts.push_back(text.substr(from));
                break;
            }
            parts.push_back(text.substr(from, found - from));
            from = found + 1;
        }
        return parts;
    }
    regex_t* regex = separator.empty() ? nullptr : Compile(separator);
    if (regex == nullptr)
    {
        for (const char c : text)
        {
            parts.push_back(std::string(1, c));
        }
        return parts;
    }
    size_t from = 0;
    while (true)
    {
        regmatch_t match;
        match.rm_so = static_cast<regoff_t>(from);
        match.rm_eo = static_cast<regoff_t>(text.size());
        if (from > text.size() ||
            regexec(regex, text.c_str(), 1, &match, REG_STARTEND | (from > 0 ? REG_NOTBOL : 0)) !=
                0 ||
            match.rm_eo == match.rm_so)
        {
            parts.push_back(text.substr(from));
            break;
        }
        parts.push_back(text.substr(from, static_cast<size_t>(match.rm_so) - from));
        from = static_cast<size_t>(match.rm_eo);
    }
    return parts;
}

void AwkImpl::SplitRecord()
{
    split_done = true;
    std::string separator = ToStr(variables[FS].value);
    if (variables[RS].value.str.empty() && separator == " ")
    {
        separator = " ";
    }
    fields = SplitText(record, separator);
    nf = static_cast<long>(fields.size());
}

void AwkImpl::EnsureSplit()
{
    if (!split_done)
    {
        SplitRecord();
    }
}

void AwkImpl::RebuildRecord()
{
    record.clear();
    const std::string ofs = ToStr(variables[OFS].value);
    for (long i = 0; i < nf; ++i)
    {
        if (i > 0)
        {
            record += ofs;
        }
        record += fields[static_cast<size_t>(i)];
    }
    record_dirty = false;
}

void AwkImpl::SetRecord(const std::string& text)
{
    record = text;
    split_done = false;
    record_dirty = false;
}

Value AwkImpl::GetField(long index)
{
    if (index == 0)
    {
        if (record_dirty)
        {
            RebuildRecord();
        }
        return MakeInput(record);
    }
    EnsureSplit();
    if (index < 0 || index > nf)
    {
        Value empty;
        empty.kind = Kind::Str;
        return empty;
    }
    return MakeInput(fields[static_cast<size_t>(index - 1)]);
}

void AwkImpl::SetNf(long count)
{
    EnsureSplit();
    if (count < 0)
    {
        count = 0;
    }
    fields.resize(static_cast<size_t>(count));
    nf = count;
    record_dirty = true;
}

void AwkImpl::SetField(long index, const std::string& text)
{
    if (index == 0)
    {
        SetRecord(text);
        return;
    }
    EnsureSplit();
    if (index > nf)
    {
        fields.resize(static_cast<size_t>(index));
        nf = index;
    }
    fields[static_cast<size_t>(index - 1)] = text;
    record_dirty = true;
}

Value AwkImpl::GetSpecial(int index)
{
    if (index == NF)
    {
        EnsureSplit();
        return MakeNum(static_cast<double>(nf));
    }
    return variables[static_cast<size_t>(index)].value;
}

void AwkImpl::SetSpecial(int index, const Value& value)
{
    if (index == NF)
    {
        SetNf(static_cast<long>(ToNum(value)));
        return;
    }
    variables[static_cast<size_t>(index)].value = value;
}

regex_t* AwkImpl::Compile(const std::string& pattern)
{
    auto found = regexes.find(pattern);
    if (found != regexes.end())
    {
        return found->second.get();
    }
    auto regex = std::make_unique<regex_t>();
    if (regcomp(regex.get(), pattern.c_str(), REG_EXTENDED) != 0)
    {
        return nullptr;
    }
    regex_t* raw = regex.get();
    regexes[pattern] = std::move(regex);
    return raw;
}

bool AwkImpl::Matches(const std::string& text, const std::string& pattern)
{
    regex_t* regex = Compile(pattern);
    return regex != nullptr && regexec(regex, text.c_str(), 0, nullptr, 0) == 0;
}

std::string AwkImpl::RegexSource(Node* node)
{
    if (node->op == Op::Regex)
    {
        return node->text;
    }
    return ToStr(Eval(node));
}

Array* AwkImpl::ArrayFor(Node* node)
{
    Var& variable = Variable(node->scope, node->index);
    if (variable.array == nullptr)
    {
        variable.array = std::make_shared<Array>();
    }
    return variable.array.get();
}

std::string AwkImpl::Subscript(Node* node)
{
    std::string key;
    const std::string separator = ToStr(variables[SUBSEP].value);
    for (size_t index = 1; index < node->kids.size(); ++index)
    {
        if (index > 1)
        {
            key += separator;
        }
        key += ToStr(Eval(node->kids[index].get()));
    }
    return key;
}

void AwkImpl::Store(Node* target, const Value& value)
{
    switch (target->op)
    {
    case Op::Var:
        if (target->scope == 0 && target->index < SpecialCount)
        {
            SetSpecial(target->index, value);
        }
        else
        {
            Variable(target->scope, target->index).value = value;
        }
        break;
    case Op::Field:
        SetField(static_cast<long>(ToNum(Eval(target->kids[0].get()))), ToStr(value));
        break;
    case Op::Index:
    {
        const std::string key = Subscript(target);
        (*ArrayFor(target->kids[0].get()))[key] = value;
        break;
    }
    case Op::Group:
        Store(target->kids[0].get(), value);
        break;
    default:
        break;
    }
}

Value AwkImpl::Compare(const Value& left, const Value& right, Tok op)
{
    int order;
    const bool left_num =
        left.kind == Kind::Num || left.kind == Kind::StrNum || left.kind == Kind::Uninit;
    const bool right_num =
        right.kind == Kind::Num || right.kind == Kind::StrNum || right.kind == Kind::Uninit;
    if (left_num && right_num)
    {
        const double a = ToNum(left);
        const double b = ToNum(right);
        order = a < b ? -1 : a > b ? 1 : 0;
    }
    else
    {
        const int result = ToStr(left).compare(ToStr(right));
        order = result < 0 ? -1 : result > 0 ? 1 : 0;
    }
    bool truth = false;
    switch (op)
    {
    case Tok::Less:
        truth = order < 0;
        break;
    case Tok::LessEqual:
        truth = order <= 0;
        break;
    case Tok::Equal:
        truth = order == 0;
        break;
    case Tok::NotEqual:
        truth = order != 0;
        break;
    case Tok::Greater:
        truth = order > 0;
        break;
    default:
        truth = order >= 0;
        break;
    }
    return MakeNum(truth ? 1 : 0);
}

std::string AwkImpl::Format(const std::vector<Value>& args)
{
    if (args.empty())
    {
        return "";
    }
    const std::string format = ToStr(args[0]);
    std::string out;
    size_t next = 1;
    for (size_t i = 0; i < format.size(); ++i)
    {
        if (format[i] != '%')
        {
            out += format[i];
            continue;
        }
        if (i + 1 < format.size() && format[i + 1] == '%')
        {
            out += '%';
            ++i;
            continue;
        }
        std::string spec = "%";
        ++i;
        while (i < format.size() && strchr("-+ #0", format[i]) != nullptr)
        {
            spec += format[i++];
        }
        auto number_part = [&]()
        {
            if (i < format.size() && format[i] == '*')
            {
                spec +=
                    std::to_string(next < args.size() ? static_cast<long>(ToNum(args[next++])) : 0);
                ++i;
            }
            else
            {
                while (i < format.size() && format[i] >= '0' && format[i] <= '9')
                {
                    spec += format[i++];
                }
            }
        };
        number_part();
        if (i < format.size() && format[i] == '.')
        {
            spec += format[i++];
            number_part();
        }
        while (i < format.size() && (format[i] == 'l' || format[i] == 'h' || format[i] == 'q'))
        {
            ++i;
        }
        if (i >= format.size())
        {
            out += spec;
            break;
        }
        const char conversion = format[i];
        const Value argument = next < args.size() ? args[next++] : Value();
        char buffer[512];
        std::string text;
        switch (conversion)
        {
        case 'd':
        case 'i':
        {
            spec += "lld";
            const double number = ToNum(argument);
            snprintf(buffer, sizeof(buffer), spec.c_str(), static_cast<long long>(number));
            text = buffer;
            break;
        }
        case 'o':
        case 'x':
        case 'X':
        case 'u':
        {
            spec += "ll";
            spec += conversion;
            snprintf(buffer, sizeof(buffer), spec.c_str(),
                     static_cast<unsigned long long>(static_cast<long long>(ToNum(argument))));
            text = buffer;
            break;
        }
        case 'e':
        case 'E':
        case 'f':
        case 'F':
        case 'g':
        case 'G':
            spec += conversion;
            snprintf(buffer, sizeof(buffer), spec.c_str(), ToNum(argument));
            text = buffer;
            break;
        case 'c':
        {
            std::string character;
            if (argument.kind == Kind::Num || argument.kind == Kind::StrNum)
            {
                character = std::string(1, static_cast<char>(static_cast<int>(ToNum(argument))));
            }
            else
            {
                character = ToStr(argument).substr(0, 1);
            }
            spec += 's';
            snprintf(buffer, sizeof(buffer), spec.c_str(), character.c_str());
            text = buffer;
            break;
        }
        case 's':
        {
            spec += 's';
            const std::string value = ToStr(argument);
            const int size = snprintf(nullptr, 0, spec.c_str(), value.c_str());
            std::string big(static_cast<size_t>(size) + 1, '\0');
            snprintf(big.data(), big.size(), spec.c_str(), value.c_str());
            big.resize(static_cast<size_t>(size));
            text = big;
            break;
        }
        default:
            text = spec + conversion;
            break;
        }
        out += text;
    }
    return out;
}

Value AwkImpl::Substitute(Node* node, bool global)
{
    if (node->kids.size() < 2)
    {
        Fail("sub needs two arguments");
        return MakeNum(0);
    }
    const std::string pattern = RegexSource(node->kids[0].get());
    const std::string replacement = ToStr(Eval(node->kids[1].get()));
    Node* target = node->kids.size() > 2 ? node->kids[2].get() : nullptr;
    Node whole;
    if (target == nullptr)
    {
        whole.op = Op::Field;
        auto zero = std::make_unique<Node>();
        zero->op = Op::Num;
        whole.kids.push_back(std::move(zero));
        target = &whole;
    }
    const std::string text = ToStr(Eval(target));
    regex_t* regex = Compile(pattern);
    if (regex == nullptr)
    {
        return MakeNum(0);
    }
    std::string result;
    size_t position = 0;
    size_t copied = 0;
    int count = 0;
    while (position <= text.size())
    {
        regmatch_t match;
        match.rm_so = static_cast<regoff_t>(position);
        match.rm_eo = static_cast<regoff_t>(text.size());
        if (regexec(regex, text.c_str(), 1, &match,
                    REG_STARTEND | (position > 0 ? REG_NOTBOL : 0)) != 0)
        {
            break;
        }
        const size_t start = static_cast<size_t>(match.rm_so);
        const size_t end = static_cast<size_t>(match.rm_eo);
        result.append(text, copied, start - copied);
        for (size_t i = 0; i < replacement.size(); ++i)
        {
            if (replacement[i] == '\\' && i + 1 < replacement.size() &&
                (replacement[i + 1] == '&' || replacement[i + 1] == '\\'))
            {
                result += replacement[++i];
            }
            else if (replacement[i] == '&')
            {
                result.append(text, start, end - start);
            }
            else
            {
                result += replacement[i];
            }
        }
        ++count;
        copied = end;
        if (end == start)
        {
            if (end < text.size())
            {
                result += text[end];
            }
            copied = end + 1;
            position = end + 1;
        }
        else
        {
            position = end;
        }
        if (!global)
        {
            break;
        }
    }
    if (count > 0)
    {
        if (copied < text.size())
        {
            result.append(text, copied, std::string::npos);
        }
        Store(target, MakeStr(result));
    }
    return MakeNum(count);
}

void AwkImpl::WriteStdout(const std::string& text)
{
    if (captured != nullptr)
    {
        *captured += text;
    }
    else
    {
        fwrite(text.data(), 1, text.size(), stdout);
    }
}

void AwkImpl::Write(Statement* statement, const std::string& text)
{
    if (statement->redirect == 0)
    {
        WriteStdout(text);
        return;
    }
    const std::string name = ToStr(Eval(statement->target.get()));
    if (name == "/dev/stdout" || name == "-")
    {
        WriteStdout(text);
        return;
    }
    auto found = outputs.find(name);
    if (found == outputs.end())
    {
        Output output;
        if (name == "/dev/stderr")
        {
            output.stream = stderr;
        }
        else if (statement->redirect == '|')
        {
            fflush(stdout);
            output.stream = popen(name.c_str(), "w"); // NOLINT(bugprone-command-processor)
            output.pipe = true;
        }
        else
        {
            output.stream = fopen(name.c_str(), statement->redirect == 'a' ? "a" : "w");
        }
        if (output.stream == nullptr)
        {
            error = "can't redirect to " + name;
            exit_code = 2;
            return;
        }
        found = outputs.emplace(name, output).first;
    }
    fwrite(text.data(), 1, text.size(), found->second.stream);
}

void AwkImpl::CloseAll()
{
    for (auto& entry : outputs)
    {
        if (entry.second.pipe)
        {
            pclose(entry.second.stream);
        }
        else if (entry.second.stream != stderr)
        {
            fclose(entry.second.stream);
        }
    }
    outputs.clear();
}

bool AwkImpl::ReadRecord(Reader* reader, std::string* out)
{
    if (reader->pos >= reader->data.size())
    {
        return false;
    }
    const std::string separator = variables[RS].value.str;
    if (separator.empty())
    {
        size_t start = reader->pos;
        while (start < reader->data.size() && reader->data[start] == '\n')
        {
            ++start;
        }
        if (start >= reader->data.size())
        {
            reader->pos = start;
            return false;
        }
        const size_t end = reader->data.find("\n\n", start);
        if (end == std::string::npos)
        {
            *out = reader->data.substr(start);
            if (!out->empty() && out->back() == '\n')
            {
                out->pop_back();
            }
            reader->pos = reader->data.size();
        }
        else
        {
            *out = reader->data.substr(start, end - start);
            reader->pos = end + 2;
        }
        return true;
    }
    const size_t end = reader->data.find(separator[0], reader->pos);
    if (end == std::string::npos)
    {
        *out = reader->data.substr(reader->pos);
        reader->pos = reader->data.size();
    }
    else
    {
        *out = reader->data.substr(reader->pos, end - reader->pos);
        reader->pos = end + 1;
    }
    return true;
}

namespace
{

bool SlurpFile(const std::string& name, const std::string* stdin_text, std::string* data)
{
    data->clear();
    if (name == "-" || name == "/dev/stdin")
    {
        if (stdin_text != nullptr)
        {
            *data = *stdin_text;
            return true;
        }
        char buffer[4096];
        size_t count;
        while ((count = fread(buffer, 1, sizeof(buffer), stdin)) > 0)
        {
            data->append(buffer, count);
        }
        return true;
    }
    FILE* file = fopen(name.c_str(), "r");
    if (file == nullptr)
    {
        return false;
    }
    char buffer[4096];
    size_t count;
    // NOLINTNEXTLINE(clang-analyzer-unix.Stream)
    while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
    {
        data->append(buffer, count);
    }
    fclose(file);
    return true;
}

} // namespace

void AwkImpl::ApplyAssignment(const std::string& text)
{
    const size_t equals = text.find('=');
    const std::string name = text.substr(0, equals);
    std::string value;
    for (size_t i = equals + 1; i < text.size(); ++i)
    {
        if (text[i] == '\\' && i + 1 < text.size())
        {
            ++i;
            value += text[i] == 'n' ? '\n' : text[i] == 't' ? '\t' : text[i];
        }
        else
        {
            value += text[i];
        }
    }
    auto found = globals.find(name);
    if (found == globals.end())
    {
        found = globals.emplace(name, static_cast<int>(variables.size())).first;
        variables.emplace_back();
    }
    if (found->second < SpecialCount)
    {
        SetSpecial(found->second, MakeInput(value));
    }
    else
    {
        variables[static_cast<size_t>(found->second)].value = MakeInput(value);
    }
}

bool AwkImpl::OpenNextFile()
{
    while (true)
    {
        long argc = static_cast<long>(ToNum(variables[ARGC].value));
        if (static_cast<long>(operand_at) >= argc)
        {
            if (used_file)
            {
                return false;
            }
            used_file = true;
            SlurpFile("-", stdin_text, &main_reader.data);
            main_reader.pos = 0;
            return true;
        }
        auto& argv = *variables[ARGV].array;
        auto found = argv.find(std::to_string(operand_at++));
        if (found == argv.end() || found->second.str.empty())
        {
            continue;
        }
        const std::string name = found->second.str;
        if (name.find('=') != std::string::npos && name[0] != '/' && name[0] != '.' &&
            (isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_'))
        {
            ApplyAssignment(name);
            continue;
        }
        used_file = true;
        if (!SlurpFile(name, stdin_text, &main_reader.data))
        {
            fprintf(stderr, "awk: can't open file %s\n", name.c_str());
            exit_code = 2;
            continue;
        }
        main_reader.pos = 0;
        variables[FILENAME].value = MakeStr(name);
        variables[FNR].value = MakeNum(0);
        return true;
    }
}

bool AwkImpl::NextMainRecord(std::string* out)
{
    while (true)
    {
        if (!main_open)
        {
            if (!OpenNextFile())
            {
                return false;
            }
            main_open = true;
        }
        if (ReadRecord(&main_reader, out))
        {
            variables[NR].value = MakeNum(ToNum(variables[NR].value) + 1);
            variables[FNR].value = MakeNum(ToNum(variables[FNR].value) + 1);
            return true;
        }
        main_open = false;
    }
}

Value AwkImpl::DoGetline(Node* node)
{
    Node* target = node->kids[0].get();
    std::string text;
    const int mode = static_cast<int>(node->number);
    if (mode == 0)
    {
        if (!NextMainRecord(&text))
        {
            return MakeNum(0);
        }
    }
    else
    {
        const std::string name = ToStr(Eval(node->kids[1].get()));
        const std::string key = (mode == 2 ? "|" : "<") + name;
        auto found = readers.find(key);
        if (found == readers.end())
        {
            Reader reader;
            if (mode == 2)
            {
                fflush(stdout);
                FILE* pipe = popen(name.c_str(), "r"); // NOLINT(bugprone-command-processor)
                if (pipe == nullptr)
                {
                    return MakeNum(-1);
                }
                char buffer[4096];
                size_t count;
                while ((count = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
                {
                    reader.data.append(buffer, count);
                }
                pclose(pipe);
            }
            else if (!SlurpFile(name, stdin_text, &reader.data))
            {
                return MakeNum(-1);
            }
            found = readers.emplace(key, std::move(reader)).first;
        }
        if (!ReadRecord(&found->second, &text))
        {
            return MakeNum(0);
        }
        if (mode == 2 || target == nullptr)
        {
            variables[NR].value = MakeNum(ToNum(variables[NR].value) + (mode == 2 ? 1 : 0));
        }
    }
    if (target == nullptr)
    {
        SetRecord(text);
    }
    else
    {
        Store(target, MakeInput(text));
    }
    return MakeNum(1);
}

Value AwkImpl::CallUser(Node* node)
{
    auto found = function_index.find(node->text);
    if (found == function_index.end())
    {
        Fail("calling undefined function " + node->text);
        error = "calling undefined function " + node->text;
        exit_code = 2;
        pending = Flow::Exit;
        return Value();
    }
    Function& function = functions[static_cast<size_t>(found->second)];
    std::vector<Var> frame(static_cast<size_t>(function.parameters));
    for (size_t index = 0; index < node->kids.size(); ++index)
    {
        Node* argument = node->kids[index].get();
        if (index >= frame.size())
        {
            Eval(argument);
            continue;
        }
        if (argument->op == Op::Var)
        {
            Var& source = Variable(argument->scope, argument->index);
            if (source.array == nullptr && source.value.kind == Kind::Uninit)
            {
                source.array = std::make_shared<Array>();
            }
            frame[index].array = source.array;
            if (source.array == nullptr || source.value.kind != Kind::Uninit)
            {
                frame[index].value = argument->scope == 0 && argument->index < SpecialCount
                                         ? GetSpecial(argument->index)
                                         : source.value;
            }
        }
        else
        {
            frame[index].value = Eval(argument);
        }
    }
    if (frames.size() > 200)
    {
        error = "function call nesting too deep";
        exit_code = 2;
        pending = Flow::Exit;
        return Value();
    }
    frames.push_back(std::move(frame));
    return_value = Value();
    const Flow flow = Exec(function.body.get());
    frames.pop_back();
    if (flow == Flow::Next || flow == Flow::Exit)
    {
        pending = flow;
    }
    Value result = return_value;
    return_value = Value();
    return result;
}

Value AwkImpl::CallBuiltin(Node* node)
{
    const std::string& name = node->text;
    auto arg = [&](size_t index) { return Eval(node->kids[index].get()); };
    const size_t count = node->kids.size();
    if (name == "length")
    {
        if (count == 0)
        {
            return MakeNum(static_cast<double>(ToStr(GetField(0)).size()));
        }
        Node* first = node->kids[0].get();
        if (first->op == Op::Var)
        {
            Var& variable = Variable(first->scope, first->index);
            if (variable.array != nullptr && variable.value.kind == Kind::Uninit)
            {
                return MakeNum(static_cast<double>(variable.array->size()));
            }
        }
        return MakeNum(static_cast<double>(ToStr(arg(0)).size()));
    }
    if (name == "substr")
    {
        if (count < 2)
        {
            return MakeStr("");
        }
        const std::string text = ToStr(arg(0));
        double start = floor(ToNum(arg(1)) + 0.5);
        double length = count > 2 ? floor(ToNum(arg(2)) + 0.5) : 1e18;
        double end = start + length;
        if (start < 1)
        {
            start = 1;
        }
        if (end > static_cast<double>(text.size()) + 1)
        {
            end = static_cast<double>(text.size()) + 1;
        }
        if (end <= start)
        {
            return MakeStr("");
        }
        return MakeStr(
            text.substr(static_cast<size_t>(start - 1), static_cast<size_t>(end - start)));
    }
    if (name == "index" && count == 2)
    {
        const size_t found = ToStr(arg(0)).find(ToStr(arg(1)));
        return MakeNum(found == std::string::npos ? 0 : static_cast<double>(found + 1));
    }
    if (name == "split" && count >= 2)
    {
        const std::string text = ToStr(arg(0));
        std::string separator = ToStr(variables[FS].value);
        if (count > 2)
        {
            separator = node->kids[2]->op == Op::Regex ? node->kids[2]->text : ToStr(arg(2));
        }
        Array* array = ArrayFor(node->kids[1].get());
        array->clear();
        const std::vector<std::string> parts = SplitText(text, separator);
        for (size_t index = 0; index < parts.size(); ++index)
        {
            (*array)[std::to_string(index + 1)] = MakeInput(parts[index]);
        }
        return MakeNum(static_cast<double>(parts.size()));
    }
    if (name == "sub" || name == "gsub")
    {
        return Substitute(node, name == "gsub");
    }
    if (name == "match" && count >= 2)
    {
        const std::string text = ToStr(arg(0));
        regex_t* regex = Compile(RegexSource(node->kids[1].get()));
        regmatch_t match;
        long start = 0;
        long length = -1;
        if (regex != nullptr && regexec(regex, text.c_str(), 1, &match, 0) == 0)
        {
            start = static_cast<long>(match.rm_so) + 1;
            length = static_cast<long>(match.rm_eo - match.rm_so);
        }
        variables[RSTART].value = MakeNum(static_cast<double>(start));
        variables[RLENGTH].value = MakeNum(static_cast<double>(length));
        return MakeNum(static_cast<double>(start));
    }
    if (name == "sprintf")
    {
        std::vector<Value> args;
        args.reserve(count);
        for (size_t index = 0; index < count; ++index)
        {
            args.push_back(arg(index));
        }
        return MakeStr(Format(args));
    }
    if (name == "tolower" || name == "toupper")
    {
        std::string text = count > 0 ? ToStr(arg(0)) : "";
        for (char& c : text)
        {
            c = static_cast<char>(name == "tolower" ? tolower(static_cast<unsigned char>(c))
                                                    : toupper(static_cast<unsigned char>(c)));
        }
        return MakeStr(text);
    }
    if (name == "atan2" && count == 2)
    {
        return MakeNum(atan2(ToNum(arg(0)), ToNum(arg(1))));
    }
    if (name == "rand")
    {
        return MakeNum(static_cast<double>(rand()) / (static_cast<double>(RAND_MAX) + 1.0));
    }
    if (name == "srand")
    {
        srand(count > 0 ? static_cast<unsigned>(ToNum(arg(0))) : 1U);
        return MakeNum(0);
    }
    if (name == "system")
    {
        if (count == 0)
        {
            return MakeNum(0);
        }
        const std::string command = ToStr(arg(0));
        fflush(stdout);
        for (auto& entry : outputs)
        {
            fflush(entry.second.stream);
        }
        if (captured != nullptr && !captured->empty())
        {
            fwrite(captured->data(), 1, captured->size(), stdout);
            captured->clear();
            fflush(stdout);
        }
        const int status = system(command.c_str()); // NOLINT(bugprone-command-processor)
        return MakeNum(status == -1 ? -1 : (status >> 8) & 0xff);
    }
    if (name == "close")
    {
        if (count == 0)
        {
            return MakeNum(-1);
        }
        const std::string target = ToStr(arg(0));
        int result = -1;
        auto output = outputs.find(target);
        if (output != outputs.end())
        {
            result = output->second.pipe ? (pclose(output->second.stream) >> 8) & 0xff
                                         : fclose(output->second.stream);
            outputs.erase(output);
        }
        result = readers.erase("<" + target) + readers.erase("|" + target) > 0 ? 0 : result;
        return MakeNum(result);
    }
    if (name == "fflush")
    {
        fflush(stdout);
        for (auto& entry : outputs)
        {
            fflush(entry.second.stream);
        }
        return MakeNum(0);
    }
    if (count < 1)
    {
        return MakeNum(0);
    }
    const double x = ToNum(arg(0));
    if (name == "sin")
    {
        return MakeNum(sin(x));
    }
    if (name == "cos")
    {
        return MakeNum(cos(x));
    }
    if (name == "exp")
    {
        return MakeNum(exp(x));
    }
    if (name == "log")
    {
        return MakeNum(log(x));
    }
    if (name == "sqrt")
    {
        return MakeNum(sqrt(x));
    }
    if (name == "int")
    {
        return MakeNum(trunc(x));
    }
    return MakeNum(0);
}

Value AwkImpl::Eval(Node* node)
{
    switch (node->op)
    {
    case Op::Num:
        return MakeNum(node->number);
    case Op::Str:
        return MakeStr(node->text);
    case Op::Regex:
        return MakeNum(Matches(ToStr(GetField(0)), node->text) ? 1 : 0);
    case Op::Group:
        return Eval(node->kids[0].get());
    case Op::Var:
        if (node->scope == 0 && node->index < SpecialCount)
        {
            return GetSpecial(node->index);
        }
        return Variable(node->scope, node->index).value;
    case Op::Field:
        return GetField(static_cast<long>(ToNum(Eval(node->kids[0].get()))));
    case Op::Index:
    {
        const std::string key = Subscript(node);
        Array* array = ArrayFor(node->kids[0].get());
        return (*array)[key];
    }
    case Op::Assign:
    {
        Node* target = node->kids[0].get();
        Value value = Eval(node->kids[1].get());
        if (node->token != Tok::Assign)
        {
            const double left = ToNum(Eval(target));
            const double right = ToNum(value);
            double result = 0;
            switch (node->token)
            {
            case Tok::AddAssign:
                result = left + right;
                break;
            case Tok::SubAssign:
                result = left - right;
                break;
            case Tok::MulAssign:
                result = left * right;
                break;
            case Tok::DivAssign:
                if (right == 0)
                {
                    error = "division by zero in /=";
                    exit_code = 2;
                    pending = Flow::Exit;
                }
                else
                {
                    result = left / right;
                }
                break;
            case Tok::ModAssign:
                result = right == 0 ? 0 : fmod(left, right);
                break;
            default:
                result = pow(left, right);
                break;
            }
            value = MakeNum(result);
        }
        else if (value.kind == Kind::Uninit)
        {
            value.kind = Kind::Str;
        }
        Store(target, value);
        return value;
    }
    case Op::Cond:
        return ToBool(Eval(node->kids[0].get())) ? Eval(node->kids[1].get())
                                                 : Eval(node->kids[2].get());
    case Op::Or:
        return MakeNum(ToBool(Eval(node->kids[0].get())) || ToBool(Eval(node->kids[1].get())) ? 1
                                                                                              : 0);
    case Op::And:
        return MakeNum(ToBool(Eval(node->kids[0].get())) && ToBool(Eval(node->kids[1].get())) ? 1
                                                                                              : 0);
    case Op::In:
    {
        Node* left = node->kids[0].get();
        std::string key;
        if (left->op == Op::Group && left->kids[0]->op == Op::Concat &&
            left->kids[0]->text == "subscript")
        {
            const std::string separator = ToStr(variables[SUBSEP].value);
            for (size_t index = 0; index < left->kids[0]->kids.size(); ++index)
            {
                if (index > 0)
                {
                    key += separator;
                }
                key += ToStr(Eval(left->kids[0]->kids[index].get()));
            }
        }
        else
        {
            key = ToStr(Eval(left));
        }
        Array* array = ArrayFor(node->kids[1].get());
        return MakeNum(array->count(key) > 0 ? 1 : 0);
    }
    case Op::Match:
    case Op::NoMatch:
    {
        const std::string text = ToStr(Eval(node->kids[0].get()));
        const bool matched = Matches(text, RegexSource(node->kids[1].get()));
        return MakeNum((matched == (node->op == Op::Match)) ? 1 : 0);
    }
    case Op::Compare:
    {
        const Value left = Eval(node->kids[0].get());
        const Value right = Eval(node->kids[1].get());
        return Compare(left, right, node->token);
    }
    case Op::Concat:
    {
        std::string text;
        for (auto& kid : node->kids)
        {
            text += ToStr(Eval(kid.get()));
        }
        return MakeStr(text);
    }
    case Op::Binary:
    {
        const double left = ToNum(Eval(node->kids[0].get()));
        const double right = ToNum(Eval(node->kids[1].get()));
        switch (node->token)
        {
        case Tok::Plus:
            return MakeNum(left + right);
        case Tok::Minus:
            return MakeNum(left - right);
        case Tok::Star:
            return MakeNum(left * right);
        case Tok::Slash:
            if (right == 0)
            {
                error = "division by zero";
                exit_code = 2;
                pending = Flow::Exit;
                return MakeNum(0);
            }
            return MakeNum(left / right);
        case Tok::Percent:
            if (right == 0)
            {
                error = "division by zero in %";
                exit_code = 2;
                pending = Flow::Exit;
                return MakeNum(0);
            }
            return MakeNum(fmod(left, right));
        default:
            return MakeNum(pow(left, right));
        }
    }
    case Op::Neg:
        return MakeNum(-ToNum(Eval(node->kids[0].get())));
    case Op::Plus:
        return MakeNum(ToNum(Eval(node->kids[0].get())));
    case Op::Not:
        return MakeNum(ToBool(Eval(node->kids[0].get())) ? 0 : 1);
    case Op::PreInc:
    case Op::PostInc:
    {
        Node* target = node->kids[0].get();
        const double old = ToNum(Eval(target));
        Store(target, MakeNum(old + node->number));
        return MakeNum(node->op == Op::PreInc ? old + node->number : old);
    }
    case Op::Call:
        return CallBuiltin(node);
    case Op::UserCall:
        return CallUser(node);
    case Op::Getline:
        return DoGetline(node);
    }
    return Value();
}

Flow AwkImpl::ExecList(std::vector<StatementPtr>& list)
{
    for (auto& statement : list)
    {
        const Flow flow = Exec(statement.get());
        if (flow != Flow::Normal)
        {
            return flow;
        }
    }
    return Flow::Normal;
}

Flow AwkImpl::Exec(Statement* statement)
{
    auto check = [&]() { return pending != Flow::Normal; };
    switch (statement->kind)
    {
    case Stmt::Block:
        return ExecList(statement->body);
    case Stmt::Expr:
    {
        Eval(statement->exprs[0].get());
        if (check())
        {
            const Flow flow = pending;
            pending = Flow::Normal;
            return flow;
        }
        return Flow::Normal;
    }
    case Stmt::Print:
    {
        std::string text;
        if (statement->exprs.empty())
        {
            text = ToStr(GetField(0));
        }
        const std::string ofs = ToStr(variables[OFS].value);
        for (size_t index = 0; index < statement->exprs.size(); ++index)
        {
            if (index > 0)
            {
                text += ofs;
            }
            text += ToStr(Eval(statement->exprs[index].get()), true);
        }
        text += ToStr(variables[ORS].value);
        Write(statement, text);
        break;
    }
    case Stmt::Printf:
    {
        std::vector<Value> args;
        args.reserve(statement->exprs.size());
        for (auto& expression : statement->exprs)
        {
            args.push_back(Eval(expression.get()));
        }
        Write(statement, Format(args));
        break;
    }
    case Stmt::If:
    {
        const bool truth = ToBool(Eval(statement->exprs[0].get()));
        if (check())
        {
            const Flow flow = pending;
            pending = Flow::Normal;
            return flow;
        }
        if (truth)
        {
            return Exec(statement->body[0].get());
        }
        if (statement->body.size() > 1)
        {
            return Exec(statement->body[1].get());
        }
        break;
    }
    case Stmt::While:
    case Stmt::Do:
    {
        bool first = statement->kind == Stmt::Do;
        while (first || ToBool(Eval(statement->exprs[0].get())))
        {
            first = false;
            const Flow flow = Exec(statement->body[0].get());
            if (flow == Flow::Break)
            {
                break;
            }
            if (flow != Flow::Normal && flow != Flow::Continue)
            {
                return flow;
            }
            if (statement->kind == Stmt::Do && !ToBool(Eval(statement->exprs[0].get())))
            {
                break;
            }
            if (statement->kind == Stmt::Do)
            {
                first = true;
            }
        }
        break;
    }
    case Stmt::For:
    {
        if (statement->exprs[0] != nullptr)
        {
            Eval(statement->exprs[0].get());
        }
        while (statement->exprs[1] == nullptr || ToBool(Eval(statement->exprs[1].get())))
        {
            const Flow flow = Exec(statement->body[0].get());
            if (flow == Flow::Break)
            {
                break;
            }
            if (flow != Flow::Normal && flow != Flow::Continue)
            {
                return flow;
            }
            if (statement->exprs[2] != nullptr)
            {
                Eval(statement->exprs[2].get());
            }
        }
        break;
    }
    case Stmt::ForIn:
    {
        Node* key = statement->exprs[0].get();
        Array* array = ArrayFor(statement->exprs[1].get());
        std::vector<std::string> keys;
        for (const auto& entry : *array)
        {
            keys.push_back(entry.first);
        }
        for (const std::string& name : keys)
        {
            if (array->count(name) == 0)
            {
                continue;
            }
            Store(key, MakeInput(name));
            const Flow flow = Exec(statement->body[0].get());
            if (flow == Flow::Break)
            {
                break;
            }
            if (flow != Flow::Normal && flow != Flow::Continue)
            {
                return flow;
            }
        }
        break;
    }
    case Stmt::Break:
        return Flow::Break;
    case Stmt::Continue:
        return Flow::Continue;
    case Stmt::Next:
        return Flow::Next;
    case Stmt::Exit:
        if (!statement->exprs.empty())
        {
            exit_code = static_cast<int>(ToNum(Eval(statement->exprs[0].get())));
        }
        return Flow::Exit;
    case Stmt::Return:
        if (!statement->exprs.empty())
        {
            return_value = Eval(statement->exprs[0].get());
        }
        return Flow::Return;
    case Stmt::Delete:
    {
        Var& variable = Variable(statement->scope, statement->index);
        if (variable.array != nullptr)
        {
            Node holder;
            holder.op = Op::Index;
            std::string key;
            const std::string separator = ToStr(variables[SUBSEP].value);
            for (size_t index = 0; index < statement->exprs.size(); ++index)
            {
                if (index > 0)
                {
                    key += separator;
                }
                key += ToStr(Eval(statement->exprs[index].get()));
            }
            variable.array->erase(key);
        }
        break;
    }
    case Stmt::DeleteAll:
    {
        Var& variable = Variable(statement->scope, statement->index);
        if (variable.array != nullptr)
        {
            variable.array->clear();
        }
        break;
    }
    }
    if (check())
    {
        const Flow flow = pending;
        pending = Flow::Normal;
        return flow;
    }
    return Flow::Normal;
}

int AwkImpl::Run(const std::vector<std::string>& files, const std::string* stdin_input,
                 std::string* output)
{
    captured = output;
    stdin_text = stdin_input;
    exit_code = 0;
    variables[ARGV].array->clear();
    (*variables[ARGV].array)["0"] = MakeStr("awk");
    for (size_t index = 0; index < files.size(); ++index)
    {
        (*variables[ARGV].array)[std::to_string(index + 1)] = MakeStr(files[index]);
    }
    variables[ARGC].value = MakeNum(static_cast<double>(files.size() + 1));
    operand_at = 1;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry)
    {
        const char* equals = strchr(*entry, '=');
        if (equals != nullptr)
        {
            (*variables[ENVIRON].array)[std::string(*entry, static_cast<size_t>(equals - *entry))] =
                MakeInput(equals + 1);
        }
    }
    if (!field_separator_option.empty())
    {
        variables[FS].value =
            MakeStr(field_separator_option == "t" ? "\t" : field_separator_option);
    }
    for (const auto& assignment : assignments)
    {
        ApplyAssignment(assignment.first + "=" + assignment.second);
    }
    bool exiting = false;
    for (Rule& rule : rules)
    {
        if (rule.special == 1 && !exiting)
        {
            if (Exec(rule.action.get()) == Flow::Exit)
            {
                exiting = true;
            }
        }
    }
    bool need_main = false;
    for (Rule& rule : rules)
    {
        if (rule.special == 0 || (rule.special == 2 && false))
        {
            need_main = true;
        }
    }
    if (has_end_rules)
    {
        need_main = true;
    }
    if (!exiting && need_main)
    {
        std::string text;
        while (!exiting && NextMainRecord(&text))
        {
            SetRecord(text);
            for (Rule& rule : rules)
            {
                if (rule.special != 0)
                {
                    continue;
                }
                bool selected = true;
                if (rule.first != nullptr)
                {
                    if (rule.second == nullptr)
                    {
                        selected = ToBool(Eval(rule.first.get()));
                    }
                    else if (!rule.active)
                    {
                        if (ToBool(Eval(rule.first.get())))
                        {
                            rule.active = !ToBool(Eval(rule.second.get()));
                        }
                        else
                        {
                            selected = false;
                        }
                    }
                    else if (ToBool(Eval(rule.second.get())))
                    {
                        rule.active = false;
                    }
                }
                if (pending != Flow::Normal)
                {
                    exiting = pending == Flow::Exit;
                    pending = Flow::Normal;
                    break;
                }
                if (!selected)
                {
                    continue;
                }
                Flow flow = Flow::Normal;
                if (rule.action == nullptr)
                {
                    WriteStdout(ToStr(GetField(0)) + ToStr(variables[ORS].value));
                }
                else
                {
                    flow = Exec(rule.action.get());
                }
                if (flow == Flow::Next)
                {
                    break;
                }
                if (flow == Flow::Exit)
                {
                    exiting = true;
                    break;
                }
            }
        }
    }
    const int saved = exit_code;
    // exit in BEGIN or a main rule still runs END rules; an exit inside END stops them.
    for (Rule& rule : rules)
    {
        if (rule.special == 2)
        {
            if (Exec(rule.action.get()) == Flow::Exit)
            {
                break;
            }
        }
    }
    (void)saved;
    CloseAll();
    return exit_code;
}

Awk::Awk() : m_impl(new AwkImpl) {}
Awk::~Awk() = default;

bool Awk::Compile(const std::string& program, std::string* error)
{
    if (!m_impl->Lex(program) || !m_impl->ParseProgram())
    {
        *error = m_impl->error;
        return false;
    }
    return true;
}

void Awk::SetFieldSeparator(const std::string& separator)
{
    m_impl->field_separator_option = separator;
}

void Awk::Assign(const std::string& name, const std::string& value)
{
    m_impl->assignments.emplace_back(name, value);
}

int Awk::Run(const std::vector<std::string>& operands, const std::string* stdin_text,
             std::string* captured)
{
    return m_impl->Run(operands, stdin_text, captured);
}

const std::string& Awk::Error() const
{
    return m_impl->error;
}

} // namespace FeatherOS::User::Tools
