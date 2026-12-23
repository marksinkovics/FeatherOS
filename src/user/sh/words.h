#ifndef FEATHEROS_USER_SH_WORDS_H
#define FEATHEROS_USER_SH_WORDS_H

#include <stddef.h>
#include <string>
#include <vector>

namespace FeatherOS::User::Sh
{

// What expansion needs from the shell that runs it.
int ParseInteger(const std::string& text);

class ExpansionHost
{
public:
    virtual ~ExpansionHost() = default;
    // A variable or special parameter ("?", "#", "$", "!", "-", "0", "1", ...). False if unset.
    virtual bool Get(const std::string& name, std::string* value) = 0;
    virtual bool Set(const std::string& name, const std::string& value) = 0;
    // $1, $2, ...
    virtual std::vector<std::string> Positionals() = 0;
    // Runs script with its output captured and returns that output.
    virtual std::string Substitute(const std::string& script) = 0;
    virtual bool NoUnset() = 0;
    virtual bool NoGlob() = 0;
};

// The index after the quote, expansion or backquote that starts at start, or npos if it does not
// end. A '$' that starts no construct gives start + 1.
size_t SkipQuoted(const std::string& text, size_t start);

// raw without its quoting characters, as a here-document delimiter is compared.
std::string RemoveQuotes(const std::string& raw);

// One word to the fields it makes: parameters, command and arithmetic substitution, splitting at
// IFS, then file names. Returns false with error set.
bool ExpandWord(ExpansionHost& host, const std::string& raw, std::vector<std::string>* fields,
                std::string* error);
// A word that stays one string: an assignment value, redirection target or case subject.
bool ExpandString(ExpansionHost& host, const std::string& raw, std::string* result,
                  std::string* error);
// A case or ${x#...} pattern: quoted characters come out escaped with a backslash.
bool ExpandPattern(ExpansionHost& host, const std::string& raw, std::string* pattern,
                   std::string* error);
bool ExpandHereDocument(ExpansionHost& host, const std::string& text, std::string* result,
                        std::string* error);

// sh pattern matching: * ? [set] [!set] and \ quoting.
bool MatchPattern(const std::string& pattern, const std::string& text);

// $(( )) arithmetic on 64-bit integers; names read variables through host.
bool EvaluateArithmetic(ExpansionHost& host, const std::string& expression, long long* value,
                        std::string* error);

} // namespace FeatherOS::User::Sh

#endif
