#include <catch2/catch_test_macros.hpp>

#include "user/text/utf8.h"
#include "user/vt/screen.h"

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;

namespace
{

// Everything a screen sends out, in one string, with the host's bounds checked.
struct Recorder : Vt::Host
{
    void ScrolledOut(const Vt::Cell* row, uint32_t columns) override
    {
        for (uint32_t column = 0; column < columns; ++column)
        {
            hash = hash * 31 + row[column];
        }
    }
    void Reply(const char* bytes, uint32_t length) override
    {
        broken = broken || length > Vt::MaximumReplyBytes;
        out.append(bytes, length);
    }
    void TitleChanged(const char* utf8, uint32_t length) override
    {
        broken = broken || length > Vt::MaximumTitleBytes ||
                 !FeatherOS::Text::IsValidUtf8(utf8, length);
        out.append(utf8, length);
    }

    uint64_t hash = 0;
    std::string out;
    bool broken = false;
};

// Storage of exactly the largest size, so that the sanitizer sees a write past it.
struct Terminal
{
    Terminal(uint32_t rows, uint32_t columns)
        : main(static_cast<size_t>(rows) * columns), alternate(main.size()),
          screen(main.data(), alternate.data(), columns, Vt::Features::Window, &host), rows(rows),
          columns(columns)
    {
        screen.Resize(rows, columns);
    }

    void Resize(uint32_t new_rows, uint32_t new_columns)
    {
        rows = new_rows;
        columns = new_columns;
        screen.Resize(rows, columns);
    }

    bool Sound() const
    {
        if (host.broken || screen.CursorRow() >= rows || screen.CursorColumn() >= columns ||
            screen.RegionTop() > screen.RegionBottom() || screen.RegionBottom() >= rows)
        {
            return false;
        }
        for (uint32_t row = 0; row < rows; ++row)
        {
            for (uint32_t column = 0; column < columns; ++column)
            {
                const Vt::Cell cell = screen.At(row, column);
                if (((cell >> Vt::ForegroundShift) & Vt::ColourMask) > 16 ||
                    (cell >> Vt::BackgroundShift) > 16)
                {
                    return false;
                }
            }
        }
        return true;
    }

    bool Same(const Terminal& other) const
    {
        return main == other.main && alternate == other.alternate &&
               screen.CursorRow() == other.screen.CursorRow() &&
               screen.CursorColumn() == other.screen.CursorColumn() &&
               screen.CursorShown() == other.screen.CursorShown() &&
               screen.Alternate() == other.screen.Alternate() &&
               screen.BracketedPaste() == other.screen.BracketedPaste() &&
               screen.RegionTop() == other.screen.RegionTop() &&
               screen.RegionBottom() == other.screen.RegionBottom() &&
               host.hash == other.host.hash && host.out == other.host.out;
    }

    Recorder host;
    std::vector<Vt::Cell> main;
    std::vector<Vt::Cell> alternate;
    Vt::Screen screen;
    uint32_t rows;
    uint32_t columns;
};

class Bytes
{
public:
    explicit Bytes(uint32_t seed) : m_random(seed) {}

    uint32_t Below(uint32_t bound)
    {
        return static_cast<uint32_t>(m_random() % bound);
    }

    std::string Raw(size_t length)
    {
        std::string out(length, '\0');
        for (char& byte : out)
        {
            byte = static_cast<char>(m_random());
        }
        return out;
    }

    // Mostly well formed sequences, with huge and many parameters, cut and run into each other.
    std::string Shaped(size_t length)
    {
        std::string out;
        while (out.size() < length)
        {
            Append(out);
        }
        return out;
    }

private:
    void Append(std::string& out)
    {
        constexpr std::array<const char*, 12> Numbers = {
            "", "0", "1", "2", "5", "6", "7", "25", "1049", "2004", "65535", "4294967297"};
        constexpr std::array<const char*, 10> Texts = {
            "a", "hello world ", "é€😀", "\r\n", "\n\n\n", "\t\b", "\xff\xe2", "\xc2\x9b", "\x18",
            "0;title"};
        constexpr char Finals[] = "ABCDGdHfJKmsurSTLM@PXnchlqt";
        switch (Below(8))
        {
        case 0:
        case 1:
            out += Texts[Below(Texts.size())];
            break;
        case 2:
        case 3:
        case 4:
        {
            out += "\x1b[";
            if (Below(6) == 0)
            {
                out += "<=>?"[Below(4)];
            }
            const uint32_t count = Below(20) == 0 ? 20 : Below(4);
            for (uint32_t index = 0; index < count; ++index)
            {
                out += index == 0 ? "" : ";";
                out += Below(3) == 0 ? std::to_string(Below(120))
                                     : std::string(Numbers[Below(Numbers.size())]);
            }
            if (Below(20) == 0)
            {
                out += "  !"[Below(3)];
            }
            out += Finals[Below(sizeof(Finals) - 1)];
            break;
        }
        case 5:
            out += "\x1b";
            out += "78DEM]P_X^\\(#=c["[Below(16)];
            break;
        case 6:
            out += Below(2) != 0 ? "\x07" : "\x1b\\";
            break;
        default:
            out += static_cast<char>(Below(256));
            break;
        }
    }

    std::mt19937 m_random;
};

struct Grid
{
    uint32_t rows;
    uint32_t columns;
    // A larger grid costs more per byte.
    size_t bytes;
};

constexpr std::array<Grid, 5> Grids = {{{1, 1, 2'500'000},
                                        {2, 3, 2'500'000},
                                        {4, 20, 2'400'000},
                                        {24, 80, 2'000'000},
                                        {100, 320, 600'000}}};

} // namespace

TEST_CASE("ten million bytes keep the screen sound across resizes", "[vt]")
{
    Bytes bytes(1044);
    for (const Grid& grid : Grids)
    {
        Terminal terminal(grid.rows, grid.columns);
        size_t fed = 0;
        for (uint32_t step = 0; fed < grid.bytes; ++step)
        {
            if (bytes.Below(16) == 0)
            {
                terminal.Resize(1 + bytes.Below(grid.rows), 1 + bytes.Below(grid.columns));
            }
            else if (bytes.Below(16) == 0)
            {
                terminal.Resize(grid.rows, grid.columns);
            }
            const size_t length = 1 + bytes.Below(4096);
            const std::string piece = step % 4 == 0 ? bytes.Raw(length) : bytes.Shaped(length);
            terminal.screen.Feed(piece.data(), piece.size());
            terminal.host.out.clear();
            fed += piece.size();
            if (!terminal.Sound())
            {
                FAIL(grid.rows << "x" << grid.columns << " after " << fed << " bytes");
            }
        }
    }
}

TEST_CASE("feeding in one piece and byte by byte gives equal screens", "[vt]")
{
    Bytes bytes(2044);
    for (const Grid& grid : Grids)
    {
        Terminal whole(grid.rows, grid.columns);
        Terminal single(grid.rows, grid.columns);
        for (uint32_t step = 0; step < 300; ++step)
        {
            if (bytes.Below(16) == 0)
            {
                const uint32_t rows = 1 + bytes.Below(grid.rows);
                const uint32_t columns = 1 + bytes.Below(grid.columns);
                whole.Resize(rows, columns);
                single.Resize(rows, columns);
            }
            const size_t length = 1 + bytes.Below(256);
            const std::string piece = step % 4 == 0 ? bytes.Raw(length) : bytes.Shaped(length);
            whole.screen.Feed(piece.data(), piece.size());
            for (const char byte : piece)
            {
                single.screen.Feed(&byte, 1);
            }
            if (!whole.Same(single))
            {
                FAIL(grid.rows << "x" << grid.columns << " at step " << step);
            }
        }
    }
}
