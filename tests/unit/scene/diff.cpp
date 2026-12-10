#include "scene/diff.h"

#include <algorithm>
#include <vector>

namespace FeatherOS::Testing
{

namespace
{

std::vector<std::string> SplitLines(const std::string& text)
{
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = text.find('\n', start);
        if (end == std::string::npos)
        {
            lines.push_back(text.substr(start) + "<no newline>");
            break;
        }
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

enum class Kind
{
    Same,
    Removed,
    Added,
};

struct Op
{
    Kind kind;
    size_t number;
    const std::string* text;
};

std::vector<Op> Script(const std::vector<std::string>& expected,
                       const std::vector<std::string>& actual)
{
    const size_t rows = expected.size();
    const size_t columns = actual.size();
    // The length of the longest common run of the tails, so the walk below goes forward.
    std::vector<std::vector<size_t>> common(rows + 1, std::vector<size_t>(columns + 1, 0));
    for (size_t row = rows; row-- > 0;)
    {
        for (size_t column = columns; column-- > 0;)
        {
            common[row][column] = expected[row] == actual[column]
                                      ? common[row + 1][column + 1] + 1
                                      : std::max(common[row + 1][column], common[row][column + 1]);
        }
    }
    std::vector<Op> script;
    size_t row = 0;
    size_t column = 0;
    while (row < rows || column < columns)
    {
        if (row < rows && column < columns && expected[row] == actual[column])
        {
            script.push_back({Kind::Same, row + 1, &expected[row]});
            ++row;
            ++column;
        }
        else if (row < rows && (column == columns || common[row + 1][column] >= common[row][column + 1]))
        {
            script.push_back({Kind::Removed, row + 1, &expected[row]});
            ++row;
        }
        else
        {
            script.push_back({Kind::Added, column + 1, &actual[column]});
            ++column;
        }
    }
    return script;
}

} // namespace

std::string LineDiff(const std::string& expected, const std::string& actual, size_t max_lines,
                     size_t context)
{
    if (expected == actual)
    {
        return "";
    }
    const std::vector<std::string> expected_lines = SplitLines(expected);
    const std::vector<std::string> actual_lines = SplitLines(actual);
    const std::vector<Op> script = Script(expected_lines, actual_lines);

    std::vector<bool> shown(script.size(), false);
    for (size_t at = 0; at < script.size(); ++at)
    {
        if (script[at].kind == Kind::Same)
        {
            continue;
        }
        const size_t from = at > context ? at - context : 0;
        const size_t to = at + context + 1 < script.size() ? at + context + 1 : script.size();
        for (size_t near = from; near < to; ++near)
        {
            shown[near] = true;
        }
    }

    std::vector<std::string> output;
    bool gap = false;
    for (size_t at = 0; at < script.size(); ++at)
    {
        if (!shown[at])
        {
            gap = !output.empty();
            continue;
        }
        if (gap)
        {
            output.push_back("...");
            gap = false;
        }
        const Op& op = script[at];
        const char* mark = op.kind == Kind::Same ? "  " : op.kind == Kind::Removed ? "- " : "+ ";
        output.push_back(mark + std::to_string(op.number) + ": " + *op.text);
    }

    std::string diff;
    for (size_t at = 0; at < output.size() && at < max_lines; ++at)
    {
        diff += output[at] + "\n";
    }
    if (output.size() > max_lines)
    {
        diff += "... " + std::to_string(output.size() - max_lines) + " more\n";
    }
    return diff;
}

} // namespace FeatherOS::Testing
