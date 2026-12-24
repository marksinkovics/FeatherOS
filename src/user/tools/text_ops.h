#ifndef FEATHEROS_USER_TOOLS_TEXT_OPS_H
#define FEATHEROS_USER_TOOLS_TEXT_OPS_H

#include <stddef.h>
#include <string>
#include <vector>

namespace FeatherOS::User::Tools
{

// tr's set syntax: ranges a-z, classes [:alpha:], escapes \n \t \\ \NNN, and [c*n] repeats.
std::string ExpandTrSet(const std::string& set);

struct TrOptions
{
    bool complement = false;
    bool delete_chars = false;
    bool squeeze = false;
};

// set1 and set2 are expanded sets; set2 empty with delete_chars or squeeze-only.
std::string Translate(const std::string& input, const std::string& set1, const std::string& set2,
                      const TrOptions& options);

// A cut list such as "1,3-5,7-" as ranges; end 0 is open. False for a malformed list.
struct Range
{
    size_t first;
    size_t last;
};
bool ParseCutList(const std::string& list, std::vector<Range>* ranges);
// Selected fields (or characters when delimiter is 0) of one line; false when a field cut on a
// line without the delimiter, which prints whole unless only_delimited.
bool CutLine(const std::string& line, const std::vector<Range>& ranges, char delimiter,
             bool by_field, bool only_delimited, std::string* output);

struct UniqOptions
{
    bool count = false;
    bool duplicates_only = false;
    bool unique_only = false;
    bool ignore_case = false;
    size_t skip_fields = 0;
    size_t skip_chars = 0;
};
std::string Uniq(const std::string& input, const UniqOptions& options);

// expr: integers, + - * / %, comparisons, & |, and regex match with ":"; sets *result and
// returns 0 (true result), 1 (null or 0), 2 (syntax error), 3 (other error).
int Expr(const std::vector<std::string>& words, std::string* result, std::string* error);

} // namespace FeatherOS::User::Tools

#endif
