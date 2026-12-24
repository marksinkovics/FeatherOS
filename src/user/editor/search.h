#ifndef FEATHEROS_USER_EDITOR_SEARCH_H
#define FEATHEROS_USER_EDITOR_SEARCH_H

#include <stddef.h>

#include <optional>
#include <string_view>
#include <vector>

#include "document.h"

namespace FeatherOS::Editor
{

struct SearchOptions
{
    // Case folding is for ASCII letters only.
    bool match_case = false;
    // The match is not touched by a letter, digit, underscore or non-ASCII byte on either side.
    bool whole_word = false;
    // Reserved for a regular-expression mode: a search with it set finds nothing until one exists.
    bool regex = false;
};

struct Match
{
    size_t offset = 0;
    size_t length = 0;

    bool operator==(const Match& other) const = default;
};

// Forward: the first match that starts at or after `from`. Backward: the last match that ends at or
// before `from`. With `wrap` the search goes on from the other end of the text and may return a
// match that crosses `from`. An empty needle matches nothing.
std::optional<Match> FindNext(std::string_view text, std::string_view needle, size_t from,
                              bool forward, bool wrap, const SearchOptions& options);

// Every match that does not overlap an earlier one, at most `limit` of them.
std::vector<Match> FindAll(std::string_view text, std::string_view needle,
                           const SearchOptions& options, size_t limit = 100000);

// Replaces every match in one undo group; returns how many.
size_t ReplaceAll(Document& document, std::string_view needle, std::string_view replacement,
                  const SearchOptions& options);

bool IsWordByte(unsigned char byte);

} // namespace FeatherOS::Editor

#endif
