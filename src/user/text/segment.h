#ifndef FEATHEROS_USER_TEXT_SEGMENT_H
#define FEATHEROS_USER_TEXT_SEGMENT_H

#include <stddef.h>
#include <stdint.h>

#include <string_view>

namespace FeatherOS::Text
{

// What the text library calls a cluster and a word. Today a cluster is one code point (one maximal
// invalid subpart is one cluster) and a word is the run of one kind of code point that
// UI::TextBuffer has always selected; Unicode's rules replace both bodies without changing a
// caller. No function allocates, and each looks at a constant number of bytes around its offset,
// never at the start of the text.

// The start of the cluster that holds `offset`: offset itself on a boundary. Offsets past the end
// give the size.
size_t ClusterStart(std::string_view text, size_t offset);
// The end of the cluster that holds `offset`; the size at and past the end.
size_t NextCluster(std::string_view text, size_t offset);
// The start of the last cluster that starts before `offset`; 0 for 0.
size_t PreviousCluster(std::string_view text, size_t offset);

// The end of the word after `offset`, skipping blanks first; the size when none is left.
size_t NextWord(std::string_view text, size_t offset);
// The start of the word before `offset`, skipping blanks first.
size_t PreviousWord(std::string_view text, size_t offset);
// The run of one kind of cluster around `offset` (a newline stands alone); [*begin, *end). An empty
// text gives 0, 0.
void WordAt(std::string_view text, size_t offset, size_t* begin, size_t* end);

} // namespace FeatherOS::Text

#endif
