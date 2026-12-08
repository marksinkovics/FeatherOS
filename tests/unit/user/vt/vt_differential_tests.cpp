#include <catch2/catch_test_macros.hpp>

#include "kernel/framebuffer/framebuffer.h"
#include "kernel/framebuffer/term.h"
#include "support/framebuffer_support.h"
#include "support/legacy_term.h"
#include "user/vt/screen.h"
#include "user/vt/vt_sessions.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

using FeatherOS::TermConfig;
namespace Vt = FeatherOS::Vt;
using LegacyTerm = FeatherOS::Legacy::Term;

namespace
{

// A framebuffer that gives a console of exactly content_rows by columns below its status bar.
struct Console
{
    Console(uint32_t content_rows, uint32_t columns)
        : width((columns + 2 * TermConfig::Padding) * TermConfig::CellWidth),
          height((content_rows + 1 + 2 * TermConfig::Padding) * TermConfig::CellHeight),
          pixels(width * height * 4)
    {
        descriptor.address = pixels.data();
        descriptor.width = width;
        descriptor.height = height;
        descriptor.pitch = width * 4;
        descriptor.bpp = 32;
        descriptor.memory_model = LIMINE_FRAMEBUFFER_RGB;
        descriptor.red_mask_size = 8;
        descriptor.red_mask_shift = 16;
        descriptor.green_mask_size = 8;
        descriptor.green_mask_shift = 8;
        descriptor.blue_mask_size = 8;
        back.resize(FramebufferSupport::RequiredBytes(descriptor));
        REQUIRE(FramebufferSupport::Init(framebuffer, descriptor, back.data(), back.size()));
    }

    uint64_t width;
    uint64_t height;
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> back;
    limine_framebuffer descriptor{};
    Framebuffer framebuffer;
};

// The new screen beside the old Term, which stays hidden so that it only keeps cells.
struct Pair
{
    Pair(Console& console, uint32_t content_rows, uint32_t columns)
        : rows(content_rows), columns(columns), main(content_rows * columns),
          alternate(content_rows * columns),
          screen(main.data(), alternate.data(), columns, Vt::Features::Console, nullptr),
          legacy(std::make_unique<LegacyTerm>())
    {
        legacy->SetShown(false);
        legacy->Init(&console.framebuffer);
        screen.Resize(rows, columns);
        REQUIRE(legacy->ContentRows() == rows);
        REQUIRE(legacy->Columns() == columns);
    }

    void Feed(const std::string& stream)
    {
        legacy->Print(stream.c_str());
        screen.Feed(stream.c_str(), stream.size());
    }

    // Empty when they agree.
    std::string Difference() const
    {
        if (screen.CursorRow() + 1 != legacy->CursorRow() ||
            screen.CursorColumn() != legacy->CursorColumn())
        {
            return "cursor " + std::to_string(screen.CursorRow() + 1) + "," +
                   std::to_string(screen.CursorColumn()) + " for " +
                   std::to_string(legacy->CursorRow()) + "," +
                   std::to_string(legacy->CursorColumn());
        }
        if (screen.CursorShown() != legacy->CursorEnabled())
        {
            return "cursor visibility";
        }
        if (screen.Alternate() != legacy->AlternateScreen())
        {
            return "alternate screen";
        }
        for (uint32_t row = 0; row < rows; ++row)
        {
            for (uint32_t column = 0; column < columns; ++column)
            {
                const Vt::Cell cell = screen.At(row, column);
                if ((cell & Vt::CodePointMask) != legacy->CharacterAt(row + 1, column) ||
                    ((cell & Vt::ReverseBit) != 0) != legacy->ReversedAt(row + 1, column))
                {
                    return "cell " + std::to_string(row) + "," + std::to_string(column);
                }
            }
        }
        return {};
    }

    uint32_t rows;
    uint32_t columns;
    std::vector<Vt::Cell> main;
    std::vector<Vt::Cell> alternate;
    Vt::Screen screen;
    std::unique_ptr<LegacyTerm> legacy;
};

std::string Printable(const std::string& stream)
{
    std::string out;
    for (const char character : stream)
    {
        const auto byte = static_cast<uint8_t>(character);
        if (byte >= 0x20 && byte < 0x7F && byte != '\\')
        {
            out += character;
            continue;
        }
        constexpr char Digits[] = "0123456789abcdef";
        out += "\\x";
        out += Digits[byte >> 4];
        out += Digits[byte & 15];
    }
    return out;
}

// Text, the sequences term.h lists, and sequences only a window acts on, which the old console
// consumed without effect. All of them whole: after a sequence cut short the old console and the
// DEC parser read the next bytes differently.
class Streams
{
public:
    explicit Streams(uint32_t seed) : m_random(seed) {}

    uint32_t Below(uint32_t bound)
    {
        return static_cast<uint32_t>(m_random() % bound);
    }

    std::string Next()
    {
        std::string stream;
        const uint32_t tokens = 1 + Below(8);
        for (uint32_t token = 0; token < tokens; ++token)
        {
            Append(stream);
        }
        return stream;
    }

private:
    std::string Number()
    {
        constexpr std::array<const char*, 9> Numbers = {"",  "0", "1",     "2",     "3",
                                                        "5", "9", "20000", "999999"};
        return Numbers[Below(Numbers.size())];
    }

    void Append(std::string& stream)
    {
        constexpr std::array<const char*, 14> Texts = {
            "a",  "hello", "~ $ ",       "          ",       "\t",   "\a",   "é",
            "€x", "😀",    "\xc2\x85q", "\xff",             "\xe2", "\x7f", "0;?[J"};
        constexpr std::array<const char*, 6> Modes = {"?25l",   "?25h", "?1049h",
                                                      "?1049l", "?7h",  "?1049;25h"};
        constexpr std::array<const char*, 6> Renditions = {"0", "7", "27", "", "0;7", "7;27;7;1"};
        constexpr char Movement[] = "ABCDGd";
        switch (Below(11))
        {
        case 0:
        case 1:
            stream += Texts[Below(Texts.size())];
            break;
        case 2:
            stream.append(1 + Below(30), static_cast<char>('!' + Below(94)));
            break;
        case 3:
            stream += "\r\n\n\b"[Below(4)];
            break;
        case 4:
            stream += "\x1b[" + Number() + Movement[Below(6)];
            break;
        case 5:
            stream += "\x1b[" + Number() + (Below(2) != 0 ? ";" + Number() : std::string()) +
                      (Below(2) != 0 ? "H" : "f");
            break;
        case 6:
            stream += "\x1b[" + std::to_string(Below(4)) + (Below(2) != 0 ? "J" : "K");
            break;
        case 7:
            stream += std::string("\x1b[") + Renditions[Below(Renditions.size())] + "m";
            break;
        case 8:
        {
            constexpr std::array<const char*, 4> Save = {"\x1b[s", "\x1b[u", "\x1b\x37",
                                                         "\x1b\x38"};
            stream += Save[Below(Save.size())];
            break;
        }
        case 9:
            stream += std::string("\x1b[") + Modes[Below(Modes.size())];
            break;
        case 10:
        {
            constexpr std::array<const char*, 18> WindowOnly = {
                "\x1b[31m",  "\x1b[7;44;92m", "\x1b[2;3r", "\x1b[r",     "\x1b[2L",  "\x1b[M",
                "\x1b[3@",   "\x1b[2P",       "\x1b[4X",   "\x1b[S",     "\x1b[2T",  "\x1b[6n",
                "\x1b[c",    "\x1b[?2004h",   "\x1b[?7l",  "\x1b\x44", "\x1b\x45", "\x1bM"};
            stream += WindowOnly[Below(WindowOnly.size())];
            break;
        }
        default:
            stream += "\n";
            break;
        }
    }

    std::mt19937 m_random;
};

} // namespace

TEST_CASE("the screen matches the old console over generated streams", "[vt]")
{
    constexpr uint32_t Total = 1'000'000;
    constexpr uint32_t PerGrid = 2000;
    constexpr std::array<std::array<uint32_t, 2>, 5> Grids = {
        {{4, 10}, {1, 5}, {2, 1}, {6, 17}, {5, 8}}};
    std::vector<std::unique_ptr<Console>> consoles;
    for (const auto& grid : Grids)
    {
        consoles.push_back(std::make_unique<Console>(grid[0], grid[1]));
    }
    Streams streams(44);
    std::unique_ptr<Pair> pair;
    for (uint32_t index = 0; index < Total; ++index)
    {
        if (index % PerGrid == 0)
        {
            const size_t grid = (index / PerGrid) % Grids.size();
            pair = std::make_unique<Pair>(*consoles[grid], Grids[grid][0], Grids[grid][1]);
        }
        const std::string stream = streams.Next();
        // In two writes, so that sequences and characters arrive split.
        const size_t split = streams.Below(static_cast<uint32_t>(stream.size() + 1));
        pair->Feed(stream.substr(0, split));
        pair->Feed(stream.substr(split));
        const std::string difference = pair->Difference();
        if (!difference.empty())
        {
            FAIL("stream " << index << " \"" << Printable(stream) << "\": " << difference);
        }
    }
}

TEST_CASE("the screen matches the old console over recorded sessions", "[vt]")
{
    for (const std::string& session : {VtSessions::Shell(), VtSessions::Vi(), VtSessions::Top()})
    {
        REQUIRE(session.size() > 200);
        for (const size_t piece : {size_t{1}, size_t{7}, size_t{64}})
        {
            Console console(45, 156);
            Pair pair(console, 45, 156);
            for (size_t start = 0; start < session.size(); start += piece)
            {
                pair.Feed(session.substr(start, piece));
                const std::string difference = pair.Difference();
                if (!difference.empty())
                {
                    FAIL("byte " << start << " in pieces of " << piece << ": " << difference);
                }
            }
        }
    }
}

// The whole Term, drawing included: the same calls leave the same pixels.
TEST_CASE("the console draws what the old console drew", "[vt][framebuffer]")
{
    constexpr uint32_t Rows = 4;
    constexpr uint32_t Columns = 12;
    Console console(Rows, Columns);
    Console legacy_console(Rows, Columns);
    const auto terminal = std::make_unique<FeatherOS::Term>();
    const auto legacy = std::make_unique<LegacyTerm>();
    terminal->Init(&console.framebuffer);
    legacy->Init(&legacy_console.framebuffer);

    Streams streams(7);
    for (uint32_t step = 0; step < 20000; ++step)
    {
        const uint32_t action = streams.Below(16);
        const bool flag = streams.Below(3) != 0;
        const std::string stream = streams.Next();
        const auto act = [&](auto& target)
        {
            switch (action)
            {
            case 0:
                target.SetStatus(stream.c_str(), flag ? "1/4 \x01" : "");
                break;
            case 1:
                target.EraseCharacter();
                break;
            case 2:
                target.SetCursorVisible(flag);
                break;
            case 3:
                target.ResetModes();
                break;
            case 4:
                target.SetShown(flag);
                break;
            case 5:
                target.SetGraphics(!flag, stream.size() % 2 != 0);
                break;
            case 6:
                target.Redraw();
                break;
            case 7:
                target.PrintLn(stream.c_str());
                break;
            default:
                target.Print(stream.c_str());
                break;
            }
        };
        act(*terminal);
        act(*legacy);

        bool same = terminal->CursorRow() == legacy->CursorRow() &&
                    terminal->CursorColumn() == legacy->CursorColumn();
        for (uint32_t row = 0; same && row <= Rows; ++row)
        {
            for (uint32_t column = 0; same && column < Columns; ++column)
            {
                same = terminal->CharacterAt(row, column) == legacy->CharacterAt(row, column) &&
                       terminal->ReversedAt(row, column) == legacy->ReversedAt(row, column);
            }
        }
        if (!same || std::memcmp(console.pixels.data(), legacy_console.pixels.data(),
                                 console.pixels.size()) != 0)
        {
            FAIL("step " << step << " action " << action << (same ? ": pixels" : ": cells"));
        }
    }
}
