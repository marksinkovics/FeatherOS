#ifndef FEATHEROS_USER_EDITOR_VALUE_TREE_H
#define FEATHEROS_USER_EDITOR_VALUE_TREE_H

#include "debug_backend.h"

#include <stddef.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace FeatherOS::Editor
{

// The rows of a locals or watch list as a flat, indented tree. Children come from the debugger a
// page at a time when a row is expanded, so a huge object costs what is shown; expansion is kept
// by expression across stops, and a value that differs from the one at the previous stop is
// marked.
class ValueTree
{
public:
    static constexpr size_t PageSize = 32;
    static constexpr size_t MaximumDepth = 6;
    static constexpr size_t MaximumRows = 400;

    struct Row
    {
        size_t depth = 0;
        std::string name;
        std::string expression;
        std::string type;
        std::string value;
        bool ok = true;
        bool expandable = false;
        bool expanded = false;
        bool changed = false;
        // A "N more" row: the parent's expression and how many children are shown.
        bool more = false;
        size_t shown = 0;
        size_t total = 0;
    };

    using Source = std::function<bool(const std::string& expression, size_t first, size_t limit,
                                      std::vector<DebugValue>* rows, size_t* total)>;

    void SetSource(Source source);

    // Replaces the rows. `serial` identifies the stop the roots belong to: the values shown so
    // far become the baseline of "changed" when it differs, or when the roots are empty.
    // `compare` is false when the roots are not the innermost frame's.
    void SetRoots(const std::vector<DebugValue>& roots, uint64_t serial, bool compare);
    void ResetBaseline();
    // ResetBaseline and forget which rows were expanded.
    void Clear();

    size_t RowCount() const;
    const Row& At(size_t index) const;
    std::string Text(size_t index) const;

    // Expands or collapses a row, or shows the next page of a "more" row; false when the row has
    // nothing to open or the debugger could not answer.
    bool Activate(size_t index);

private:
    bool Expand(size_t index);
    void Collapse(size_t index);
    void Insert(size_t at, size_t depth, const std::vector<DebugValue>& values);
    void InsertMore(size_t at, size_t depth, const std::string& expression, size_t shown,
                    size_t total);
    void Snapshot();
    void Reexpand(size_t index);

    Source m_source;
    std::vector<Row> m_rows;
    std::set<std::string> m_expanded;
    std::map<std::string, std::string> m_baseline;
    uint64_t m_serial = UINT64_MAX;
    bool m_compare = true;
};

} // namespace FeatherOS::Editor

#endif
