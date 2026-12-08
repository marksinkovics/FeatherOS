#include "user/vt/scrollback.h"

#include <algorithm>

namespace FeatherOS::Vt
{

namespace
{

uint32_t TrimmedLength(const Cell* cells, uint32_t columns)
{
    while (columns > 0 && cells[columns - 1] == BlankCell)
    {
        --columns;
    }
    return columns;
}

} // namespace

Scrollback::Scrollback(uint32_t maximum_rows, size_t maximum_bytes)
    : m_ring(std::max<uint32_t>(maximum_rows, 1)),
      m_maximum_rows(static_cast<uint32_t>(m_ring.size())), m_maximum_bytes(maximum_bytes)
{
}

void Scrollback::DropOldest()
{
    Row& row = m_ring[m_head];
    m_bytes -= size_t{row.length} * sizeof(Cell);
    row.cells.reset();
    row.length = 0;
    m_head = (m_head + 1) % m_maximum_rows;
    --m_count;
    ++m_first;
}

void Scrollback::Push(const Cell* row, uint32_t columns)
{
    const uint32_t length = TrimmedLength(row, columns);
    const size_t bytes = size_t{length} * sizeof(Cell);
    while (m_count > 0 && (m_count >= m_maximum_rows || m_bytes + bytes > m_maximum_bytes))
    {
        DropOldest();
    }
    if (bytes > m_maximum_bytes)
    {
        ++m_first;
        return;
    }
    Row& slot = m_ring[(m_head + m_count) % m_maximum_rows];
    slot.length = length;
    if (length > 0)
    {
        slot.cells = std::make_unique<Cell[]>(length);
        std::copy(row, row + length, slot.cells.get());
    }
    m_bytes += bytes;
    ++m_count;
}

void Scrollback::Clear()
{
    while (m_count > 0)
    {
        DropOldest();
    }
}

uint32_t Scrollback::Rows() const
{
    return m_count;
}

size_t Scrollback::Bytes() const
{
    return m_bytes;
}

uint64_t Scrollback::FirstLine() const
{
    return m_first;
}

uint64_t Scrollback::EndLine() const
{
    return m_first + m_count;
}

const Cell* Scrollback::Cells(uint64_t line, uint32_t* length) const
{
    if (line < m_first || line >= m_first + m_count)
    {
        *length = 0;
        return nullptr;
    }
    const Row& row = m_ring[(m_head + static_cast<uint32_t>(line - m_first)) % m_maximum_rows];
    *length = row.length;
    return row.cells.get();
}

Transcript::Transcript(const Scrollback& scrollback, const Screen& screen, uint32_t rows,
                       uint32_t columns)
    : m_scrollback(scrollback), m_screen(screen), m_rows(rows), m_columns(columns)
{
}

uint64_t Transcript::ScreenLine() const
{
    return m_scrollback.EndLine();
}

uint64_t Transcript::FirstLine() const
{
    return m_scrollback.FirstLine();
}

uint64_t Transcript::EndLine() const
{
    return m_scrollback.EndLine() + m_rows;
}

const Cell* Transcript::Cells(uint64_t line, uint32_t* length) const
{
    if (line < m_scrollback.EndLine())
    {
        return m_scrollback.Cells(line, length);
    }
    if (line >= EndLine())
    {
        *length = 0;
        return nullptr;
    }
    const Cell* cells = m_screen.RowCells(static_cast<uint32_t>(line - m_scrollback.EndLine()));
    *length = TrimmedLength(cells, m_columns);
    return cells;
}

} // namespace FeatherOS::Vt
