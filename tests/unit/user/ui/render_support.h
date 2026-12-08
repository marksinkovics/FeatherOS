#ifndef FEATHEROS_TESTS_UI_RENDER_SUPPORT_H
#define FEATHEROS_TESTS_UI_RENDER_SUPPORT_H

// What the toolkit's control tests share: a driver that feeds a window host events and time, and
// the sheets (design section 6): one picture per control and theme with every state of the
// control, pinned by checksum. A sheet is a grid of cells; each cell is a window of its own, so
// a state that needs the focus or a pointer can sit beside another that needs the same.
// FEATHEROS_UI_DUMP=dir writes every sheet as a PNG there; a sheet that differs from its pin is
// written (to that directory, else to the temporary one) and its path is in the failure.

#include <catch2/catch_test_macros.hpp>

#include "user/graphics/surface.h"
#include "user/ui/fonts.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/tokens.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace UITest
{

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

inline const std::string& FontDirectory()
{
    static const std::string directory = std::string(FEATHEROS_FONT_DIRECTORY) + "/";
    return directory;
}

inline void UseSystemFonts()
{
    UI::SetFontDirectory(FontDirectory().c_str());
}

// A window over an off-screen host and the clock it runs on.
struct Driver
{
    Driver(UI::OffscreenHost& host_, UI::Window& window_) : host(host_), window(window_)
    {
    }

    UI::OffscreenHost& host;
    UI::Window& window;
    uint64_t now = 0;

    void Send(const UI::HostEvent& event)
    {
        window.Dispatch(event, now);
    }

    // Moves the clock and fires the timers that are due.
    void Advance(uint64_t ms)
    {
        now += ms;
        host.SetNow(now);
        window.Run(now);
    }

    // The clock in steps: a timer fires at most once per step.
    void Run(uint64_t ms, uint64_t step)
    {
        for (uint64_t done = 0; done < ms; done += step)
        {
            Advance(std::min(step, ms - done));
        }
    }

    bool Frame()
    {
        return window.Frame(now);
    }

    // Frames until nothing is damaged.
    void Settle()
    {
        window.GetRoot().Layout();
        for (int round = 0; round < 8 && window.GetRoot().HasDamage(); ++round)
        {
            window.Frame(now);
        }
    }

    void Key(uint16_t code, UI::KeyAction action, uint8_t modifiers = 0)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::Key;
        event.key = {code, action, modifiers};
        Send(event);
    }

    void Tap(uint16_t code, uint8_t modifiers = 0)
    {
        Key(code, UI::KeyAction::Press, modifiers);
        Key(code, UI::KeyAction::Release, modifiers);
    }

    // Types ASCII text on a US keyboard, one press and release per character.
    void Type(const std::string& text)
    {
        for (const char character : text)
        {
            for (const uint8_t modifiers : {uint8_t{0}, uint8_t{UI::Mask(UI::Modifier::Shift)}})
            {
                bool found = false;
                for (uint16_t code = 2; code < 100 && !found; ++code)
                {
                    if (UI::KeyToCodePoint(code, modifiers) == static_cast<char32_t>(character))
                    {
                        Tap(code, modifiers);
                        found = true;
                    }
                }
                if (found)
                {
                    break;
                }
            }
        }
    }

    // An input method's preedit and commit, as the host delivers them.
    void Preedit(const std::string& text, uint32_t cursor_begin, uint32_t cursor_end,
                 uint32_t segment_begin = 0, uint32_t segment_end = 0)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::Preedit;
        event.text_size = static_cast<uint16_t>(text.size());
        std::copy(text.begin(), text.end(), event.text);
        event.cursor_begin = cursor_begin;
        event.cursor_end = cursor_end;
        event.segment_begin = segment_begin;
        event.segment_end = segment_end;
        Send(event);
    }

    void PreeditEnd()
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::Preedit;
        event.preedit_end = true;
        Send(event);
    }

    void Commit(const std::string& text)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::Commit;
        event.text_size = static_cast<uint16_t>(text.size());
        std::copy(text.begin(), text.end(), event.text);
        Send(event);
    }

    void KeyFocus(bool gained)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::KeyFocus;
        event.pressed = gained;
        Send(event);
    }

    static UI::HostEvent Pointer(UI::HostEventKind kind, int32_t x, int32_t y,
                                 uint8_t modifiers = 0)
    {
        UI::HostEvent event;
        event.kind = kind;
        event.position = {x, y};
        event.modifiers = modifiers;
        return event;
    }

    void Enter(int32_t x, int32_t y)
    {
        Send(Pointer(UI::HostEventKind::PointerEnter, x, y));
    }

    void Leave()
    {
        Send(Pointer(UI::HostEventKind::PointerLeave, 0, 0));
    }

    void Move(int32_t x, int32_t y, uint8_t modifiers = 0)
    {
        Send(Pointer(UI::HostEventKind::PointerMove, x, y, modifiers));
    }

    void Press(int32_t x, int32_t y, uint8_t modifiers = 0)
    {
        UI::HostEvent event = Pointer(UI::HostEventKind::PointerButton, x, y, modifiers);
        event.button = UI::Button::Left;
        event.pressed = true;
        Send(event);
    }

    void Release(int32_t x, int32_t y)
    {
        UI::HostEvent event = Pointer(UI::HostEventKind::PointerButton, x, y);
        event.button = UI::Button::Left;
        event.pressed = false;
        Send(event);
    }

    void Click(int32_t x, int32_t y, uint8_t modifiers = 0)
    {
        Press(x, y, modifiers);
        Release(x, y);
    }

    // The pixels of the window as the host holds them.
    std::vector<uint32_t> Pixels() const
    {
        const Graphics::Surface& surface = host.Compose();
        return std::vector<uint32_t>(surface.Pixels(),
                                     surface.Pixels() + static_cast<size_t>(surface.Width()) *
                                                            static_cast<size_t>(surface.Height()));
    }
};

// What one cell of a sheet shows: a window of `size`, set up by `build`, which adds the content
// and brings the control into the state to be pictured.
struct SheetCell
{
    std::string name;
    UI::Size size;
    std::function<void(Driver&)> build;
};

constexpr int32_t SheetMargin = 12;
constexpr int32_t SheetGap = 12;

// The same cells always give the same picture: cells fill rows left to right, `columns` to a row,
// each column as wide as its widest cell and each row as tall as its tallest, over the theme's
// `surface`, at a time of 0 ms.
inline Graphics::Surface RenderSheet(const UI::Theme& theme, const std::vector<SheetCell>& cells,
                                     size_t columns)
{
    UseSystemFonts();
    std::vector<Graphics::Surface> pictures;
    for (const SheetCell& cell : cells)
    {
        UI::OffscreenHost host(cell.size);
        UI::Window window(host);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        Driver driver(host, window);
        cell.build(driver);
        driver.Settle();
        pictures.push_back(host.Compose());
    }
    std::vector<int32_t> column_width(columns, 0);
    std::vector<int32_t> row_height((cells.size() + columns - 1) / columns, 0);
    for (size_t index = 0; index < cells.size(); ++index)
    {
        column_width[index % columns] = std::max(column_width[index % columns], cells[index].size.width);
        row_height[index / columns] = std::max(row_height[index / columns], cells[index].size.height);
    }
    int32_t width = SheetMargin;
    for (const int32_t column : column_width)
    {
        width += column + SheetGap;
    }
    width += SheetMargin - SheetGap;
    int32_t height = SheetMargin;
    for (const int32_t row : row_height)
    {
        height += row + SheetGap;
    }
    height += SheetMargin - SheetGap;
    Graphics::Surface sheet(width, height);
    sheet.Fill(theme.surface & Graphics::ColorMask);
    int32_t y = SheetMargin;
    for (size_t row = 0; row < row_height.size(); ++row)
    {
        int32_t x = SheetMargin;
        for (size_t column = 0; column < columns && row * columns + column < cells.size(); ++column)
        {
            sheet.Blit(&pictures[row * columns + column], x, y);
            x += column_width[column] + SheetGap;
        }
        y += row_height[row] + SheetGap;
    }
    return sheet;
}

inline uint32_t Crc32(const uint8_t* data, size_t size, uint32_t crc = 0)
{
    static const std::vector<uint32_t> table = []
    {
        std::vector<uint32_t> entries(256);
        for (uint32_t value = 0; value < 256; ++value)
        {
            uint32_t entry = value;
            for (int bit = 0; bit < 8; ++bit)
            {
                entry = (entry & 1) != 0 ? 0xEDB88320U ^ (entry >> 1) : entry >> 1;
            }
            entries[value] = entry;
        }
        return entries;
    }();
    crc = ~crc;
    for (size_t index = 0; index < size; ++index)
    {
        crc = table[(crc ^ data[index]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

// An uncompressed PNG, so no library is needed to look at a picture.
inline bool WritePng(const std::filesystem::path& path, const Graphics::Surface& surface)
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::vector<uint8_t> raw;
    const int32_t width = surface.Width();
    const int32_t height = surface.Height();
    for (int32_t row = 0; row < height; ++row)
    {
        raw.push_back(0);
        for (int32_t column = 0; column < width; ++column)
        {
            const uint32_t pixel = surface.PixelAt(column, row);
            raw.push_back(static_cast<uint8_t>(pixel >> 16));
            raw.push_back(static_cast<uint8_t>(pixel >> 8));
            raw.push_back(static_cast<uint8_t>(pixel));
        }
    }
    std::vector<uint8_t> zlib = {0x78, 0x01};
    uint32_t low = 1;
    uint32_t high = 0;
    for (const uint8_t byte : raw)
    {
        low = (low + byte) % 65521;
        high = (high + low) % 65521;
    }
    for (size_t offset = 0; offset < raw.size() || offset == 0; offset += 65535)
    {
        const size_t length = std::min<size_t>(65535, raw.size() - offset);
        const bool last = offset + length >= raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(static_cast<uint8_t>(length));
        zlib.push_back(static_cast<uint8_t>(length >> 8));
        zlib.push_back(static_cast<uint8_t>(~length));
        zlib.push_back(static_cast<uint8_t>((~length) >> 8));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + length));
        if (last)
        {
            break;
        }
    }
    const uint32_t adler = high << 16 | low;
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        zlib.push_back(static_cast<uint8_t>(adler >> shift));
    }

    std::ofstream file(path, std::ios::binary);
    auto put32 = [&file](uint32_t value)
    {
        const char bytes[4] = {static_cast<char>(value >> 24), static_cast<char>(value >> 16),
                               static_cast<char>(value >> 8), static_cast<char>(value)};
        file.write(bytes, 4);
    };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& body)
    {
        put32(static_cast<uint32_t>(body.size()));
        std::vector<uint8_t> typed(type, type + 4);
        typed.insert(typed.end(), body.begin(), body.end());
        file.write(reinterpret_cast<const char*>(typed.data()),
                   static_cast<std::streamsize>(typed.size()));
        put32(Crc32(typed.data(), typed.size()));
    };
    const char signature[] = {static_cast<char>(0x89), 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    file.write(signature, 8);
    std::vector<uint8_t> header;
    for (const uint32_t value : {static_cast<uint32_t>(width), static_cast<uint32_t>(height)})
    {
        for (int shift = 24; shift >= 0; shift -= 8)
        {
            header.push_back(static_cast<uint8_t>(value >> shift));
        }
    }
    header.insert(header.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", header);
    chunk("IDAT", zlib);
    chunk("IEND", {});
    return file.good();
}

// Checks one control's sheet in each of the eight themes against `pins`, in the order of
// UI::ThemeId. A pin of 0 stands for one not taken yet: the failure then names the checksum.
inline void CheckSheets(const std::string& control, const uint32_t (&pins)[UI::ThemeCount],
                        const std::vector<SheetCell>& cells, size_t columns = 2)
{
    const char* dump = std::getenv("FEATHEROS_UI_DUMP");
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        const UI::Theme& theme = UI::BaseTheme(static_cast<UI::ThemeId>(index));
        const Graphics::Surface sheet = RenderSheet(theme, cells, columns);
        const uint32_t actual = sheet.Checksum();
        const std::filesystem::path directory =
            dump != nullptr && dump[0] != '\0'
                ? std::filesystem::path(dump)
                : std::filesystem::temp_directory_path() / "featheros-ui-sheets";
        std::string slug;
        for (const char* letter = theme.name; *letter != '\0'; ++letter)
        {
            const bool word = (*letter >= 'a' && *letter <= 'z') || (*letter >= 'A' && *letter <= 'Z') ||
                              (*letter >= '0' && *letter <= '9');
            if (word)
            {
                slug += static_cast<char>(*letter | 0x20);
            }
            else if (!slug.empty() && slug.back() != '-')
            {
                slug += '-';
            }
        }
        const std::filesystem::path path = directory / (control + "-" + slug + ".png");
        if (dump != nullptr || actual != pins[index])
        {
            WritePng(path, sheet);
        }
        std::ostringstream message;
        message << "sheet " << control << " in theme " << theme.name << ": checksum 0x" << std::hex
                << std::setw(8) << std::setfill('0') << actual << ", pinned 0x" << std::setw(8)
                << pins[index] << ", picture " << path.string();
        INFO(message.str());
        CHECK(actual == pins[index]);
    }
}

} // namespace UITest

#endif
