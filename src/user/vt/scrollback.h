#ifndef FEATHEROS_VT_SCROLLBACK_H
#define FEATHEROS_VT_SCROLLBACK_H

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <vector>

#include "user/vt/screen.h"

namespace FeatherOS::Vt
{

// Lines are numbered for good: a line keeps its number while it scrolls from the screen into the
// history, and the numbers of dropped lines are not used again. That is what a selection holds.
class LineSource
{
public:
    // The lines from FirstLine() up to, not including, EndLine() exist.
    virtual uint64_t FirstLine() const = 0;
    virtual uint64_t EndLine() const = 0;
    // The cells of a line without its trailing blanks, or null outside the lines.
    virtual const Cell* Cells(uint64_t line, uint32_t* length) const = 0;

protected:
    ~LineSource() = default;
};

// The rows that left the main screen, oldest first. A row is kept up to its last cell that is not
// a plain blank.
class Scrollback final : public LineSource
{
public:
    static constexpr uint32_t DefaultRows = 5000;
    static constexpr size_t DefaultBytes = size_t{4} << 20;

    explicit Scrollback(uint32_t maximum_rows = DefaultRows, size_t maximum_bytes = DefaultBytes);

    // Drops the oldest rows until the row fits both limits. A row alone over the byte limit is
    // dropped, but its number is used.
    void Push(const Cell* row, uint32_t columns);
    // Drops every row; the numbers go on.
    void Clear();

    uint32_t Rows() const;
    // The cells held, in bytes.
    size_t Bytes() const;

    uint64_t FirstLine() const override;
    uint64_t EndLine() const override;
    const Cell* Cells(uint64_t line, uint32_t* length) const override;

private:
    struct Row
    {
        std::unique_ptr<Cell[]> cells;
        uint32_t length = 0;
    };

    std::vector<Row> m_ring;
    uint32_t m_maximum_rows;
    size_t m_maximum_bytes;
    uint32_t m_head = 0;
    uint32_t m_count = 0;
    size_t m_bytes = 0;
    // The number of the oldest row held.
    uint64_t m_first = 0;

    void DropOldest();
};

// The scrollback followed by the rows of a screen, as one run of lines.
class Transcript final : public LineSource
{
public:
    Transcript(const Scrollback& scrollback, const Screen& screen, uint32_t rows, uint32_t columns);

    // The number of the screen's first row.
    uint64_t ScreenLine() const;
    uint64_t FirstLine() const override;
    uint64_t EndLine() const override;
    const Cell* Cells(uint64_t line, uint32_t* length) const override;

private:
    const Scrollback& m_scrollback;
    const Screen& m_screen;
    uint32_t m_rows;
    uint32_t m_columns;
};

} // namespace FeatherOS::Vt

#endif
