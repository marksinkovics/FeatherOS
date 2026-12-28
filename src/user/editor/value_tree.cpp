#include "value_tree.h"

#include <algorithm>
#include <iterator>

namespace FeatherOS::Editor
{

void ValueTree::SetSource(Source source)
{
    m_source = std::move(source);
}

void ValueTree::ResetBaseline()
{
    m_baseline.clear();
    m_serial = UINT64_MAX;
    m_rows.clear();
}

void ValueTree::Clear()
{
    ResetBaseline();
    m_expanded.clear();
}

void ValueTree::Snapshot()
{
    if (m_rows.empty())
    {
        return;
    }
    m_baseline.clear();
    for (const Row& row : m_rows)
    {
        if (!row.more && row.ok)
        {
            m_baseline[row.expression] = row.value;
        }
    }
}

void ValueTree::SetRoots(const std::vector<DebugValue>& roots, uint64_t serial, bool compare)
{
    if (roots.empty() || serial != m_serial)
    {
        Snapshot();
    }
    m_serial = serial;
    m_compare = compare;
    m_rows.clear();
    Insert(0, 0, roots);
    for (size_t index = 0; index < m_rows.size(); ++index)
    {
        Reexpand(index);
    }
}

void ValueTree::Reexpand(size_t index)
{
    const Row& row = m_rows[index];
    if (row.expandable && !row.expanded && m_expanded.count(row.expression) != 0 &&
        m_rows.size() < MaximumRows)
    {
        Expand(index);
    }
}

void ValueTree::Insert(size_t at, size_t depth, const std::vector<DebugValue>& values)
{
    std::vector<Row> rows;
    for (const DebugValue& value : values)
    {
        if (m_rows.size() + rows.size() >= MaximumRows)
        {
            break;
        }
        Row row;
        row.depth = depth;
        row.name = value.name;
        row.expression = value.expression;
        row.type = value.type;
        row.value = value.value;
        row.ok = value.ok;
        row.expandable = value.expandable && depth < MaximumDepth;
        const auto before = m_baseline.find(value.expression);
        row.changed =
            m_compare && value.ok && before != m_baseline.end() && before->second != value.value;
        rows.push_back(std::move(row));
    }
    m_rows.insert(m_rows.begin() + static_cast<std::ptrdiff_t>(at),
                  std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
}

size_t ValueTree::RowCount() const
{
    return m_rows.size();
}

const ValueTree::Row& ValueTree::At(size_t index) const
{
    return m_rows[index];
}

std::string ValueTree::Text(size_t index) const
{
    const Row& row = m_rows[index];
    const std::string indent(row.depth * 2, ' ');
    if (row.more)
    {
        return indent + "  ... " + std::to_string(row.total - row.shown) +
               " more (activate to show)";
    }
    const char* marker = !row.expandable ? "  " : row.expanded ? "- " : "+ ";
    std::string text = indent + marker + row.name + " = " + row.value;
    if (!row.type.empty())
    {
        text += "   (" + row.type + ")";
    }
    return text;
}

void ValueTree::InsertMore(size_t at, size_t depth, const std::string& expression, size_t shown,
                           size_t total)
{
    if (shown >= total || m_rows.size() >= MaximumRows)
    {
        return;
    }
    Row more;
    more.depth = depth;
    more.more = true;
    more.expression = expression;
    more.shown = shown;
    more.total = total;
    m_rows.insert(m_rows.begin() + static_cast<std::ptrdiff_t>(at), std::move(more));
}

bool ValueTree::Expand(size_t index)
{
    std::vector<DebugValue> values;
    size_t total = 0;
    const std::string expression = m_rows[index].expression;
    if (!m_source || !m_source(expression, 0, PageSize, &values, &total))
    {
        return false;
    }
    const size_t depth = m_rows[index].depth + 1;
    const size_t before = m_rows.size();
    Insert(index + 1, depth, values);
    const size_t inserted = m_rows.size() - before;
    m_rows[index].expanded = true;
    m_rows[index].shown = inserted;
    m_rows[index].total = total;
    m_expanded.insert(expression);
    InsertMore(index + 1 + inserted, depth, expression, inserted, total);
    return true;
}

void ValueTree::Collapse(size_t index)
{
    Row& parent = m_rows[index];
    parent.expanded = false;
    m_expanded.erase(parent.expression);
    size_t end = index + 1;
    while (end < m_rows.size() && m_rows[end].depth > parent.depth)
    {
        ++end;
    }
    m_rows.erase(m_rows.begin() + static_cast<std::ptrdiff_t>(index + 1),
                 m_rows.begin() + static_cast<std::ptrdiff_t>(end));
}

bool ValueTree::Activate(size_t index)
{
    if (index >= m_rows.size())
    {
        return false;
    }
    if (m_rows[index].more)
    {
        const std::string expression = m_rows[index].expression;
        const size_t depth = m_rows[index].depth;
        const size_t first = m_rows[index].shown;
        std::vector<DebugValue> values;
        size_t total = 0;
        if (!m_source || !m_source(expression, first, PageSize, &values, &total))
        {
            return false;
        }
        size_t parent = index;
        while (parent > 0 && m_rows[parent].depth >= depth)
        {
            --parent;
        }
        if (m_rows[parent].expression != expression)
        {
            return false;
        }
        m_rows.erase(m_rows.begin() + static_cast<std::ptrdiff_t>(index));
        const size_t before = m_rows.size();
        Insert(index, depth, values);
        m_rows[parent].shown = first + (m_rows.size() - before);
        InsertMore(index + (m_rows.size() - before), depth, expression, m_rows[parent].shown,
                   total);
        return true;
    }
    if (!m_rows[index].expandable)
    {
        return false;
    }
    if (m_rows[index].expanded)
    {
        Collapse(index);
        return true;
    }
    return Expand(index);
}

} // namespace FeatherOS::Editor
