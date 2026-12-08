#ifndef FEATHEROS_VT_SCREEN_H
#define FEATHEROS_VT_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#include "user/text/utf8.h"
#include "user/vt/features.h"

// The terminal core, shared by the kernel's console and the Terminal app. It allocates nothing
// and calls nothing but its Host: the embedder owns the cells.
namespace FeatherOS::Vt
{

// The code point in bits 0 to 20, reverse video in bit 21, the foreground in bits 22 to 26 and the
// background in bits 27 to 31. A colour is 0 for the default, else 1 to 16.
using Cell = uint32_t;
inline constexpr Cell CodePointMask = 0x1FFFFF;
inline constexpr Cell ReverseBit = 1U << 21;
inline constexpr Cell BlankCell = ' ';
inline constexpr uint32_t ForegroundShift = 22;
inline constexpr uint32_t BackgroundShift = 27;
inline constexpr Cell ColourMask = 0x1F;

inline constexpr uint32_t MaximumParameters = 16;
// A larger parameter counts as this one.
inline constexpr uint32_t MaximumParameter = 65535;
inline constexpr uint32_t MaximumTitleBytes = 127;
inline constexpr uint32_t MaximumReplyBytes = 16;
// The console has no string terminator to wait for: a string ends at a line feed or after this many
// code points.
inline constexpr uint32_t MaximumConsoleStringCodePoints = 256;

// One bit per row.
struct DamageSet
{
    static constexpr uint32_t Bits = 320;
    static constexpr uint32_t Words = Bits / 32;
    uint32_t words[Words] = {};

    bool Has(uint32_t row) const;
    void Add(uint32_t row);
};

// What leaves the grid. Every call may be a no-op.
class Host
{
public:
    // A row of the main screen that scrolls out of it, before it is overwritten.
    virtual void ScrolledOut(const Cell* row, uint32_t columns) = 0;
    // At most 16 bytes, digits and CSI.
    virtual void Reply(const char* bytes, uint32_t length) = 0;
    // At most 127 bytes of valid UTF-8.
    virtual void TitleChanged(const char* utf8, uint32_t length) = 0;

protected:
    ~Host() = default;
};

class Screen
{
public:
    // No storage: ignores everything until a screen with storage is assigned to it.
    constexpr Screen() = default;
    // main and alternate each hold stride cells for every row Resize will be given. host may be
    // null.
    Screen(Cell* main, Cell* alternate, uint32_t stride, Features features, Host* host);

    // At most DamageSet::Bits rows and stride columns. Cuts or pads without reflow.
    void Resize(uint32_t rows, uint32_t columns);
    // Takes any bytes, in pieces of any size.
    void Feed(const char* bytes, size_t length);

    // 0 outside the screen.
    Cell At(uint32_t row, uint32_t column) const;
    // The shown screen's row, which must be below the row count.
    const Cell* RowCells(uint32_t row) const;
    uint32_t CursorRow() const;
    uint32_t CursorColumn() const;
    bool CursorShown() const;
    bool Alternate() const;
    bool BracketedPaste() const;
    // The scroll region's first and last row.
    uint32_t RegionTop() const;
    uint32_t RegionBottom() const;

    // Blanks the cell before the cursor and moves back onto it, across a line wrap if needed.
    // False at the top left corner, where there is none.
    bool EraseCharacter();
    // Back to the main screen, normal video and every mode as at the start, with the cursor shown
    // and an unfinished sequence dropped.
    void ResetModes();
    // Drops an unfinished sequence or string and nothing else.
    void EndSequence();

    // The rows to repaint since the last call, after moving what is painted up by scrolled rows
    // (at most the row count). The cursor is not part of it.
    void TakeDamage(DamageSet* rows, int32_t* scrolled);

private:
    // The DEC ANSI parser's states. DCS, SOS, PM and APC strings share IgnoreString.
    enum class State : uint8_t
    {
        Ground,
        Escape,
        EscapeIntermediate,
        ControlEntry,
        ControlParameter,
        ControlIntermediate,
        ControlIgnore,
        OscString,
        IgnoreString,
    };

    enum class OscPart : uint8_t
    {
        Number,
        Text,
        Invalid,
    };

    Cell* m_main = nullptr;
    Cell* m_alternate = nullptr;
    // The shown one of the two.
    Cell* m_active = nullptr;
    Host* m_host = nullptr;
    Features m_features = Features::Console;
    uint32_t m_stride = 0;
    uint32_t m_rows = 0;
    uint32_t m_columns = 0;
    uint32_t m_row = 0;
    uint32_t m_column = 0;
    uint32_t m_top = 0;
    uint32_t m_bottom = 0;
    // The main screen's cursor and rendition, kept while the alternate screen is shown.
    uint32_t m_main_row = 0;
    uint32_t m_main_column = 0;
    Cell m_main_attribute = 0;
    uint32_t m_saved_row = 0;
    uint32_t m_saved_column = 0;
    Cell m_saved_attribute = 0;
    // Applied to the characters written next.
    Cell m_attribute = 0;
    State m_state = State::Ground;
    Text::Utf8Decoder m_decoder;
    uint32_t m_parameters[MaximumParameters] = {};
    // Stops one past MaximumParameters; the parameters from there on are dropped.
    uint32_t m_parameter_count = 0;
    // '<', '=', '>' or '?' at the start of a control sequence, else 0.
    char m_private = 0;
    OscPart m_osc_part = OscPart::Number;
    bool m_osc_digits = false;
    bool m_title_full = false;
    uint32_t m_osc_number = 0;
    uint32_t m_title_length = 0;
    uint32_t m_string_length = 0;
    char m_title[MaximumTitleBytes] = {};
    // Programs hide the cursor with CSI ?25 l.
    bool m_cursor_shown = true;
    bool m_wrap = true;
    // The last column was written and the next character starts a new row.
    bool m_wrap_pending = false;
    bool m_bracketed_paste = false;
    DamageSet m_damage;
    uint32_t m_scrolled = 0;

    bool Has(Features feature) const;
    void Accept(char32_t code_point);
    void Print(char32_t character);
    void Execute(char32_t control);
    void AcceptEscape(char32_t character);
    void AcceptControl(char32_t character);
    void AcceptOsc(char32_t character);
    void FinishOsc();
    void Dispatch(char command);
    // 0 for a parameter that was not given.
    uint32_t Parameter(uint32_t index) const;
    // A movement's or an edit's parameter: at least 1.
    uint32_t Count(uint32_t index) const;
    void SetModes(bool set);
    void SelectRendition();
    void SelectColour(uint32_t shift, uint32_t colour);
    void SetRegion();
    void Report();
    void ReportAttributes();
    void SaveCursor();
    void RestoreCursor();
    void MoveCursor(uint32_t row, uint32_t column);
    void MoveUp(uint32_t count);
    void MoveDown(uint32_t count);
    void LineFeed();
    void ReverseLineFeed();
    void EraseDisplay(uint32_t mode);
    void EraseLine(uint32_t mode);
    void InsertCharacters(uint32_t count);
    void DeleteCharacters(uint32_t count);
    void ClearCells(uint32_t row, uint32_t first_column, uint32_t end_column);
    Cell* Row(uint32_t row);
    void CopyRow(uint32_t from, uint32_t to);
    void SwitchScreen(bool alternate);
    // history: rows leaving the whole main screen go to the host.
    void ScrollUp(uint32_t top, uint32_t bottom, uint32_t count, bool history);
    void ScrollDown(uint32_t top, uint32_t bottom, uint32_t count);
    void DamageRows(uint32_t first, uint32_t last);
    void DamageAll();
};

} // namespace FeatherOS::Vt

#endif
