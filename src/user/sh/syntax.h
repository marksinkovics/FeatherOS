#ifndef FEATHEROS_USER_SH_SYNTAX_H
#define FEATHEROS_USER_SH_SYNTAX_H

#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::User::Sh
{

enum class RedirectOp : unsigned char
{
    // < file
    Input,
    // > file
    Output,
    // >> file
    Append,
    // <> file
    ReadWrite,
    // n<&m and n>&m
    DuplicateInput,
    DuplicateOutput,
    // << and <<-
    HereDocument,
};

struct HereDocument
{
    std::string body;
    // A quoted delimiter turns expansion of the body off.
    bool expand = true;
};

struct Redirect
{
    RedirectOp op = RedirectOp::Output;
    int descriptor = 1;
    // The unexpanded word naming the file or descriptor.
    std::string target;
    std::shared_ptr<HereDocument> here;
};

struct Assignment
{
    std::string name;
    std::string value;
};

struct Command;
struct List;

struct IfClause
{
    std::shared_ptr<List> condition;
    std::shared_ptr<List> body;
};

struct CaseItem
{
    std::vector<std::string> patterns;
    std::shared_ptr<List> body;
};

enum class CommandKind : unsigned char
{
    Simple,
    If,
    For,
    While,
    Case,
    Group,
    Subshell,
    Function,
};

struct Command
{
    CommandKind kind = CommandKind::Simple;
    std::vector<Redirect> redirects;
    // Simple.
    std::vector<Assignment> assignments;
    std::vector<std::string> words;
    // If: clauses are if and elif; otherwise is the else part, or null.
    std::vector<IfClause> clauses;
    std::shared_ptr<List> otherwise;
    // For: name and words; Case: words[0] is the subject; Function: name.
    std::string name;
    bool has_words = false;
    std::vector<CaseItem> items;
    // While: until inverts the test.
    bool until = false;
    std::shared_ptr<List> condition;
    // For, While, Group, Subshell and Function bodies.
    std::shared_ptr<List> body;
    std::shared_ptr<Command> function_body;
    int line = 0;
};

struct Pipeline
{
    bool negate = false;
    std::vector<std::shared_ptr<Command>> commands;
};

struct AndOrStep
{
    // True for "&&", false for "||".
    bool on_success = true;
    Pipeline pipeline;
};

struct AndOr
{
    Pipeline first;
    std::vector<AndOrStep> rest;
    bool background = false;
};

struct List
{
    std::vector<AndOr> items;
};

struct ParseError
{
    std::string message;
    int line = 0;
};

// Parses a whole script. Returns null and fills error on a syntax error.
std::shared_ptr<List> Parse(const std::string& text, ParseError* error);

// True if raw, taken as one word, holds no quote or expansion syntax.
bool IsPlainWord(const std::string& raw);

} // namespace FeatherOS::User::Sh

#endif
