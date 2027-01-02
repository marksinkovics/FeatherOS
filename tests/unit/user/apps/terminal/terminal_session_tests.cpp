#include <catch2/catch_test_macros.hpp>

#include "user/apps/terminal/app.h"
#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/pane.h"
#include "user/apps/terminal/session.h"
#include "user/ui/clipboard.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"
#include "user/vt/screen.h"

#include <sys/stat.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace UI = FeatherOS::UI;
namespace Vt = FeatherOS::Vt;
using namespace FeatherOS::Apps::Terminal;

namespace
{

constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyPageUp = 104;

class FakePty final : public Pty
{
public:
    explicit FakePty(Emulator& screen_) : screen(screen_) {}

    Io Read(char* buffer, size_t capacity, size_t* count) override
    {
        ++reads;
        if (pending.empty())
        {
            return closed ? Io::Closed : Io::WouldBlock;
        }
        const size_t taken = std::min({capacity, pending.size(), chunk});
        pending.copy(buffer, taken);
        pending.erase(0, taken);
        *count = taken;
        return Io::Done;
    }

    Io Write(const char* bytes, size_t length, size_t* count) override
    {
        if (room == 0)
        {
            return Io::WouldBlock;
        }
        const size_t put = std::min(length, room);
        written.append(bytes, put);
        if (room != SIZE_MAX)
        {
            room -= put;
        }
        *count = put;
        return Io::Done;
    }

    void SetSize(uint32_t rows, uint32_t columns) override
    {
        sizes.push_back({rows, columns, screen.Rows(), screen.Columns()});
    }

    int64_t ForegroundGroup() override
    {
        return foreground;
    }

    int64_t ShellGroup() override
    {
        return 5;
    }

    std::string ForegroundName() override
    {
        return "vi";
    }

    bool Poll(int* result) override
    {
        if (!exited)
        {
            return false;
        }
        *result = status;
        return true;
    }

    struct Size
    {
        uint32_t rows, columns, emulator_rows, emulator_columns;
    };

    Emulator& screen;
    std::string pending;
    std::string written;
    size_t room = SIZE_MAX;
    size_t chunk = SIZE_MAX;
    bool closed = false;
    bool exited = false;
    int status = 0;
    int64_t foreground = 5;
    size_t reads = 0;
    std::vector<Size> sizes;
};

std::string RowText(const Emulator& emulator, uint32_t row)
{
    std::string text;
    for (uint32_t column = 0; column < emulator.Columns(); ++column)
    {
        const Vt::Cell cell = emulator.Screen().At(row, column) & Vt::CodePointMask;
        text.push_back(cell == 0 ? ' ' : static_cast<char>(cell));
    }
    while (!text.empty() && text.back() == ' ')
    {
        text.pop_back();
    }
    return text;
}

bool ScreenHas(const Emulator& emulator, const std::string& wanted)
{
    for (uint32_t row = 0; row < emulator.Rows(); ++row)
    {
        if (RowText(emulator, row).find(wanted) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

struct Plain
{
    Plain() : emulator(24, 80), pty(emulator), session(pty, emulator) {}

    Emulator emulator;
    FakePty pty;
    Session session;
};

} // namespace

TEST_CASE("terminal T10: a flood is read in rounds of at most 64 KiB", "[terminal]")
{
    Plain rig;
    rig.pty.pending.assign(size_t{1} << 20, 'x');
    size_t rounds = 0;
    size_t total = 0;
    for (;;)
    {
        const size_t fed = rig.session.Pump();
        if (fed == 0)
        {
            break;
        }
        CHECK(fed <= Session::ReadPerRound);
        total += fed;
        ++rounds;
    }
    CHECK(total == (size_t{1} << 20));
    CHECK(rounds == 16);
}

TEST_CASE("terminal T10: a master that takes nothing bounds the queue and says so once",
          "[terminal]")
{
    Plain rig;
    rig.pty.room = 0;
    const std::string key(100, 'k');
    for (int index = 0; index < 100; ++index)
    {
        rig.session.Type(key.data(), key.size());
    }
    CHECK(rig.session.WantsWrite());
    CHECK(rig.session.Flush());
    CHECK(rig.session.Pump() == 0);
    rig.pty.room = SIZE_MAX;
    CHECK_FALSE(rig.session.Flush());
    CHECK(rig.pty.written.size() <= Session::QueueBytes);
    CHECK(rig.pty.written.size() >= Session::QueueBytes - key.size());
    size_t lost = 0;
    for (uint32_t row = 0; row < rig.emulator.Rows(); ++row)
    {
        if (RowText(rig.emulator, row) == "[input lost]")
        {
            ++lost;
        }
    }
    CHECK(lost == 1);
}

TEST_CASE("terminal T10: replies fill half of the queue and typed bytes keep the rest",
          "[terminal]")
{
    Plain rig;
    rig.pty.room = 0;
    std::string requests;
    for (int index = 0; index < 1000; ++index)
    {
        requests += "\x1b[c";
    }
    rig.pty.pending = requests;
    rig.pty.chunk = 3;
    while (rig.session.Pump() != 0)
    {
    }
    rig.session.Flush();
    const std::string typed(Session::QueueBytes / 2, 't');
    rig.session.Type(typed.data(), typed.size());
    rig.pty.room = SIZE_MAX;
    rig.session.Flush();
    CHECK(rig.pty.written.size() <= Session::QueueBytes);
    CHECK(std::count(rig.pty.written.begin(), rig.pty.written.end(), 't') ==
          static_cast<std::ptrdiff_t>(typed.size()));
    CHECK(rig.pty.written.find("\x1b[") != std::string::npos);
}

TEST_CASE("terminal T10: a shell that ends with 0 closes, with another status it waits",
          "[terminal]")
{
    {
        Plain rig;
        rig.pty.exited = true;
        rig.session.CheckExit();
        CHECK(rig.session.GetState() == Session::State::Closed);
    }
    {
        Plain rig;
        rig.pty.pending = "last words";
        rig.pty.exited = true;
        rig.pty.status = 3;
        rig.session.CheckExit();
        CHECK(rig.session.GetState() == Session::State::Ended);
        CHECK(rig.session.Status() == 3);
        CHECK(ScreenHas(rig.emulator, "last words"));
        CHECK(ScreenHas(rig.emulator, "[ended: 3]"));
        rig.session.Type("a", 1);
        CHECK(rig.pty.written.empty());
    }
    {
        Plain rig;
        rig.pty.exited = true;
        rig.pty.status = 128 + 9;
        rig.session.CheckExit();
        CHECK(ScreenHas(rig.emulator, "[ended: 137]"));
    }
}

TEST_CASE("terminal T10: a resize changes the emulator first and then the pseudo-terminal",
          "[terminal]")
{
    Plain rig;
    rig.session.Start();
    rig.session.Resize(30, 100);
    REQUIRE(rig.pty.sizes.size() == 2);
    CHECK(rig.pty.sizes[0].rows == 24);
    CHECK(rig.pty.sizes[0].columns == 80);
    CHECK(rig.pty.sizes[1].rows == 30);
    CHECK(rig.pty.sizes[1].columns == 100);
    CHECK(rig.pty.sizes[1].emulator_rows == 30);
    CHECK(rig.pty.sizes[1].emulator_columns == 100);
}

TEST_CASE("terminal T10: the launch note is typed clean with an Enter", "[terminal]")
{
    {
        Plain rig;
        rig.session.TypeNote(std::string("echo \x01hi\x1b there\x7f"));
        CHECK(rig.pty.written == "echo hi there\r");
    }
    {
        Plain rig;
        rig.session.TypeNote("");
        rig.session.TypeNote("\x01\x02");
        CHECK(rig.pty.written.empty());
    }
    {
        Plain rig;
        rig.session.TypeNote(std::string(400, 'n'));
        CHECK(rig.pty.written == std::string(Session::NoteBytes, 'n') + "\r");
    }
}

TEST_CASE("terminal: bytes typed during a paste follow the whole paste", "[terminal]")
{
    Plain rig;
    rig.pty.room = 2;
    REQUIRE(rig.session.Paste("abcdef"));
    rig.session.Type("X", 1);
    rig.pty.room = SIZE_MAX;
    CHECK_FALSE(rig.session.Flush());
    CHECK(rig.pty.written == "abcdefX");
}

TEST_CASE("terminal T10: a paste is filtered, bracketed on request and written in pieces",
          "[terminal]")
{
    Plain rig;
    rig.pty.room = 2;
    REQUIRE(rig.session.Paste(std::string("a\x01") + std::string("b\r\nc")));
    CHECK(rig.session.WantsWrite());
    CHECK_FALSE(rig.session.Paste("second"));
    for (int index = 0; index < 8; ++index)
    {
        rig.pty.room = 2;
        rig.session.Flush();
    }
    CHECK(rig.pty.written == "ab\rc");
    CHECK_FALSE(rig.session.WantsWrite());
    const std::string request = "\x1b[?2004h";
    rig.emulator.Feed(request.data(), request.size());
    rig.pty.room = SIZE_MAX;
    rig.pty.written.clear();
    REQUIRE(rig.session.Paste("x"));
    CHECK(rig.pty.written == "\x1b[200~x\x1b[201~");
}

TEST_CASE("terminal T10: a hung-up master is not read again", "[terminal]")
{
    Plain rig;
    rig.pty.closed = true;
    CHECK(rig.session.Pump() == 0);
    CHECK(rig.session.HungUp());
    const size_t reads = rig.pty.reads;
    CHECK(rig.session.Pump() == 0);
    CHECK(rig.pty.reads == reads);
}

namespace
{

class FakeServices final : public Services
{
public:
    bool NewWindow() override
    {
        ++windows;
        return true;
    }

    void SetTitle(const std::string& text) override
    {
        titles.push_back(text);
    }

    void LogScreen(const std::string& text) override
    {
        logged.push_back(text);
    }

    int windows = 0;
    std::vector<std::string> titles;
    std::vector<std::string> logged;
};

struct AppRig
{
    AppRig()
        : emulator(24, 80), pty(emulator), session(pty, emulator), host(GridView::SizeFor(24, 80)),
          window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
        app = std::make_unique<App>(window, session, emulator, services, [this] { ++finished; });
        app->Start("");
        driver.Settle();
        driver.KeyFocus(true);
        UI::Clipboard::Clear();
    }

    void Feed(const std::string& bytes)
    {
        pty.pending += bytes;
        app->Serve();
        driver.Settle();
    }

    UI::Point Cell(uint32_t row, uint32_t column) const
    {
        return {GridView::Padding + static_cast<int32_t>(column) * GridView::CellWidth() + 2,
                GridView::Padding + static_cast<int32_t>(row) * GridView::CellHeight() + 2};
    }

    Emulator emulator;
    FakePty pty;
    Session session;
    FakeServices services;
    UI::OffscreenHost host;
    UI::Window window;
    UITest::Driver driver;
    std::unique_ptr<App> app;
    int finished = 0;
};

} // namespace

TEST_CASE("terminal T10: keys reach the shell and Ctrl+C is an interrupt", "[terminal][ui]")
{
    AppRig rig;
    rig.driver.Type("ls");
    rig.driver.Tap(28);
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Control));
    CHECK(rig.pty.written == "ls\r\x03");
}

TEST_CASE("terminal T10: both key pairs copy and paste, Ctrl+C does not", "[terminal][ui]")
{
    AppRig rig;
    rig.Feed("hello world\r\n");
    const UI::Point from = rig.Cell(0, 0);
    const UI::Point to = rig.Cell(0, 4);
    rig.driver.Press(from.x, from.y);
    rig.driver.Move(to.x, to.y);
    rig.driver.Release(to.x, to.y);
    rig.app->Copy();
    REQUIRE(UI::Clipboard::Get() == "hello");
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Super));
    CHECK(UI::Clipboard::Get() == "hello");
    UI::Clipboard::Clear();
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Control));
    CHECK(UI::Clipboard::Empty());
    rig.driver.Press(from.x, from.y);
    rig.driver.Move(to.x, to.y);
    rig.driver.Release(to.x, to.y);
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Shift));
    CHECK(UI::Clipboard::Get() == "hello");
    rig.pty.written.clear();
    UI::Clipboard::Set("pasted");
    rig.driver.Tap(KeyV, UI::Mask(UI::Modifier::Super));
    CHECK(rig.pty.written == "pasted");
    rig.pty.written.clear();
    rig.driver.Tap(KeyV, UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Shift));
    CHECK(rig.pty.written == "pasted");
}

TEST_CASE("terminal T10: a double click selects a word", "[terminal][ui]")
{
    AppRig rig;
    rig.Feed("alpha beta\r\n");
    const UI::Point at = rig.Cell(0, 7);
    rig.driver.Click(at.x, at.y);
    rig.driver.Click(at.x, at.y);
    rig.app->Copy();
    CHECK(UI::Clipboard::Get() == "beta");
}

TEST_CASE("terminal T10: the close question is asked while a job runs", "[terminal][ui]")
{
    AppRig rig;
    rig.pty.foreground = 9;
    rig.driver.Tap(KeyW, UI::Mask(UI::Modifier::Super));
    rig.driver.Settle();
    CHECK(rig.finished == 0);
    CHECK(rig.window.DialogOpen());
}

TEST_CASE("terminal T10: the shell at its prompt closes at once", "[terminal][ui]")
{
    AppRig rig;
    rig.driver.Tap(KeyW, UI::Mask(UI::Modifier::Super));
    CHECK(rig.finished == 1);
    CHECK_FALSE(rig.window.DialogOpen());
}

TEST_CASE("terminal T10: Shift+Page Up scrolls back and a key returns to the end", "[terminal][ui]")
{
    AppRig rig;
    std::string lines;
    for (int index = 0; index < 100; ++index)
    {
        lines += "line " + std::to_string(index) + "\r\n";
    }
    rig.Feed(lines);
    rig.driver.Tap(KeyPageUp, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.app->View().Offset() == 23);
    rig.driver.Type("a");
    CHECK(rig.app->View().Offset() == 0);
}

TEST_CASE("terminal: an ended window stays for a modifier, a copy and a scroll", "[terminal][ui]")
{
    constexpr uint16_t KeyLeftControl = 29;
    constexpr uint16_t KeyLeftShift = 42;
    AppRig rig;
    rig.Feed("hello\r\n");
    rig.pty.exited = true;
    rig.pty.status = 3;
    rig.driver.Run(200, 50);
    REQUIRE(rig.app->Ended());
    rig.driver.Tap(KeyLeftControl, UI::Mask(UI::Modifier::Control));
    rig.driver.Tap(KeyLeftShift, UI::Mask(UI::Modifier::Shift));
    rig.driver.Tap(KeyC, UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Shift));
    rig.driver.Tap(KeyPageUp, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.finished == 0);
    rig.driver.Tap(28);
    CHECK(rig.finished == 1);
}

TEST_CASE("terminal T10: the window's size sets the grid and the pseudo-terminal", "[terminal][ui]")
{
    AppRig rig;
    rig.host.Resize(GridView::SizeFor(30, 100));
    rig.window.Resized();
    rig.driver.Settle();
    rig.driver.Run(300, 50);
    rig.driver.Settle();
    CHECK(rig.emulator.Rows() == 30);
    CHECK(rig.emulator.Columns() == 100);
    REQUIRE_FALSE(rig.pty.sizes.empty());
    CHECK(rig.pty.sizes.back().rows == 30);
    CHECK(rig.pty.sizes.back().columns == 100);
}

TEST_CASE("terminal T10: the stream's title is the window's, a shell's exit 0 closes",
          "[terminal][ui]")
{
    AppRig rig;
    rig.Feed("\x1b]0;a title\x07");
    REQUIRE_FALSE(rig.services.titles.empty());
    CHECK(rig.services.titles.back() == "a title");
    rig.pty.exited = true;
    rig.driver.Run(200, 50);
    CHECK(rig.finished == 1);
}

TEST_CASE("terminal T10: the quiet screen is logged once", "[terminal][ui]")
{
    AppRig rig;
    rig.Feed("logged text");
    rig.driver.Run(500, 50);
    REQUIRE(rig.services.logged.size() == 1);
    CHECK(rig.services.logged[0] == "logged text");
    rig.driver.Run(500, 50);
    CHECK(rig.services.logged.size() == 1);
}

namespace
{

bool Drop(AppRig& rig, const UI::DropData& data)
{
    UI::DragInfo info;
    info.kind = data.kind;
    info.actions = FeatherOS::Desktop::Wire::DragCopy;
    info.count = 1;
    UI::Root& root = rig.window.GetRoot();
    return root.Drop(data, info, rig.Cell(1, 1), FeatherOS::Desktop::Wire::DragCopy);
}

UI::DropData Dropped(const std::string& text, bool restricted = false)
{
    UI::DropData data;
    data.text = text;
    data.restricted = restricted;
    return data;
}

UI::FileListEntry Entry(const std::filesystem::path& path)
{
    struct stat status = {};
    REQUIRE(lstat(path.c_str(), &status) == 0);
    return {static_cast<uint64_t>(status.st_dev), static_cast<uint64_t>(status.st_ino),
            path.string()};
}

} // namespace

TEST_CASE("terminal drop: a file types its quoted path and no newline", "[terminal][drag]")
{
    AppRig rig;
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "featheros_terminal_drop";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
    std::ofstream(folder / "a b|c") << "x";
    std::ofstream(folder / "say \"hi\"") << "x";
    UI::DropData data;
    data.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    data.files = {Entry(folder / "a b|c"), Entry(folder)};
    CHECK(Drop(rig, data));
    CHECK(rig.pty.written ==
          "\"" + (folder / "a b|c").string() + "\" \"" + folder.string() + "\" ");

    rig.pty.written.clear();
    data.files = {Entry(folder / "say \"hi\"")};
    CHECK_FALSE(Drop(rig, data));
    data.files = {Entry(folder / "a b|c")};
    data.files[0].node += 1;
    CHECK_FALSE(Drop(rig, data));
    CHECK(rig.pty.written.empty());
    std::filesystem::remove_all(folder);
}

TEST_CASE("terminal drop: text is filtered as R9 says", "[terminal][drag]")
{
    AppRig rig;
    CHECK(Drop(rig, Dropped("ls\x1b -l\r\n\n")));
    CHECK(rig.pty.written == "ls -l");
    rig.pty.written.clear();
    CHECK(Drop(rig, Dropped("a\nb\n")));
    CHECK(rig.pty.written == "a\rb");
    rig.pty.written.clear();
    CHECK_FALSE(Drop(rig, Dropped("a\nb", true)));
    CHECK_FALSE(Drop(rig, Dropped("\n\n")));
    CHECK(rig.pty.written.empty());
    CHECK(Drop(rig, Dropped("one\n", true)));
    CHECK(rig.pty.written == "one");

    rig.Feed("\x1b[?2004h");
    rig.pty.written.clear();
    CHECK_FALSE(Drop(rig, Dropped("one\n", true)));
    CHECK(Drop(rig, Dropped("one\n")));
    CHECK(rig.pty.written == "\x1b[200~one\r\x1b[201~");
}

TEST_CASE("terminal session: a dropped line break cannot hide behind what the filter removes",
          "[terminal][drag]")
{
    CHECK(DroppedText("cmd\n\x01", false) == "cmd");
    CHECK(DroppedText("a\r\nb\r\n\x1b", false) == "a\rb");
    const std::string cut(Session::PasteBytes - 1, 'x');
    CHECK(DroppedText(cut + "\nmore", false) == cut);
    CHECK(DroppedText("cmd\n", true) == "cmd\n");
}

namespace
{

struct PaneLog
{
    std::string pending;
    std::string written;
    bool exited = false;
    int status = 0;
};

class PanePty final : public Pty
{
public:
    explicit PanePty(PaneLog& log) : m_log(log) {}

    Io Read(char* buffer, size_t capacity, size_t* count) override
    {
        if (m_log.pending.empty())
        {
            return Io::WouldBlock;
        }
        const size_t taken = std::min(capacity, m_log.pending.size());
        m_log.pending.copy(buffer, taken);
        m_log.pending.erase(0, taken);
        *count = taken;
        return Io::Done;
    }

    Io Write(const char* bytes, size_t length, size_t* count) override
    {
        m_log.written.append(bytes, length);
        *count = length;
        return Io::Done;
    }

    void SetSize(uint32_t, uint32_t) override {}
    int64_t ForegroundGroup() override { return 5; }
    int64_t ShellGroup() override { return 5; }
    std::string ForegroundName() override { return "sh"; }

    bool Poll(int* result) override
    {
        *result = m_log.status;
        return m_log.exited;
    }

private:
    PaneLog& m_log;
};

} // namespace

TEST_CASE("terminal pane: an embedded terminal takes keys when focused and shows output",
          "[terminal][ui]")
{
    UI::OffscreenHost host(GridView::SizeFor(24, 80));
    UI::Window window(host);
    UITest::Driver driver(host, window);
    UITest::UseSystemFonts();
    window.SetTextSource(&UI::KeyToCodePoint);
    window.SetReduceMotion(true);
    window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
    PaneLog log;
    int finished = 0;
    {
        Pane pane(window, std::make_unique<PanePty>(log), [&finished] { ++finished; });
        std::unique_ptr<TerminalView> view = pane.TakeView();
        REQUIRE(view != nullptr);
        CHECK(pane.TakeView() == nullptr);
        TerminalView* grid = view.get();
        window.GetRoot().SetContent(std::move(view));
        driver.Settle();
        CHECK(window.SetFocus(grid));
        driver.KeyFocus(true);
        driver.Type("ls");
        CHECK(log.written == "ls");
        log.pending = "hello\r\n";
        pane.Serve();
        CHECK(pane.ScreenText().find("hello") != std::string::npos);
        log.exited = true;
        driver.Run(200, 50);
        CHECK(finished == 1);
    }
    driver.Run(200, 50);
}
