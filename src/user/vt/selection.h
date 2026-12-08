#ifndef FEATHEROS_VT_SELECTION_H
#define FEATHEROS_VT_SELECTION_H

#include <stdint.h>

#include <string>

#include "user/vt/scrollback.h"

namespace FeatherOS::Vt
{

struct Position
{
    uint64_t line = 0;
    uint32_t column = 0;

    bool operator==(const Position&) const = default;
};

// What a selection grows by: one cell (a drag), one word (a double click) or one row (a triple
// click).
enum class Unit : uint8_t
{
    Cell,
    Word,
    Row,
};

// A range of cells between two positions, both included, in reading order. A word is a run of
// blanks, of letters, digits, underscores and anything past ASCII, or of other characters; a row
// ends at AnyColumn, which includes the cells past its text.
class Selection
{
public:
    static constexpr uint32_t AnyColumn = UINT32_MAX;

    // A drag starts empty: it holds a range once Extend reaches another cell.
    void Start(Position at, Unit unit, const LineSource& source);
    // Grows by the unit to `to`, which may be before the start.
    void Extend(Position to, const LineSource& source);
    // Everything up to the last line with text.
    void SelectAll(const LineSource& source);
    void Clear();
    // Lines before `first` are gone: cuts the range or ends it.
    void Dropped(uint64_t first);

    bool Empty() const;
    Position Begin() const;
    Position End() const;
    bool Contains(uint64_t line, uint32_t column) const;
    // UTF-8, trailing blanks cut from each row, `\n` between rows.
    std::string Text(const LineSource& source) const;

private:
    struct Range
    {
        Position begin;
        Position end;
    };

    Unit m_unit = Unit::Cell;
    bool m_active = false;
    bool m_empty = true;
    Range m_anchor;
    Range m_range;

    static Range Expand(Position at, Unit unit, const LineSource& source);
};

bool operator<(const Position& left, const Position& right);

} // namespace FeatherOS::Vt

#endif
