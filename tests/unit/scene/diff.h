#ifndef FEATHEROS_TESTS_UNIT_SCENE_DIFF_H
#define FEATHEROS_TESTS_UNIT_SCENE_DIFF_H

#include <stddef.h>

#include <string>

namespace FeatherOS::Testing
{

// A line diff, empty when the texts are equal. A line that only the expected text has is
// `- N: text` (N is its line in the expected text), one that only the actual text has is
// `+ N: text` (its line in the actual text), a line around a change `  N: text` (expected's
// number), and a gap between changes `...`. After `max_lines` lines of output it ends with
// `... N more`. A last line with no newline reads `text<no newline>`.
std::string LineDiff(const std::string& expected, const std::string& actual, size_t max_lines = 60,
                     size_t context = 2);

} // namespace FeatherOS::Testing

#endif
