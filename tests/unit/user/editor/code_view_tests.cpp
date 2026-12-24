#include <catch2/catch_test_macros.hpp>

#include "user/editor/document.h"
#include "user/ui/art.h"
#include "user/ui/controls/code_view.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <memory>
#include <set>
#include <string>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using FeatherOS::Editor::Document;
using FeatherOS::Editor::Language;

namespace
{

constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyZ = 44;
constexpr uint16_t KeySlash = 53;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;
constexpr uint8_t Shift = UI::Mask(UI::Modifier::Shift);
constexpr uint8_t Command = UI::Mask(UI::Modifier::Super);

class Rig
{
public:
    explicit Rig(const std::string& text, Language language = Language::C)
        : host(UI::Size{480, 320}), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        document.Load(text);
        auto scroll = std::make_unique<UI::ScrollView>();
        auto code = std::make_unique<UI::CodeView>(window);
        view = code.get();
        view->SetDocument(&document);
        view->SetLanguage(language);
        scroll->SetContent(std::move(code));
        window.GetRoot().SetContent(std::move(scroll));
        window.SetFocus(view);
        driver.Settle();
        driver.KeyFocus(true);
    }

    void Type(const std::string& text)
    {
        driver.Type(text);
        driver.Settle();
    }

    Document document;
    UI::OffscreenHost host;
    UI::Window window;
    UITest::Driver driver;
    UI::CodeView* view = nullptr;
};

} // namespace

TEST_CASE("code view: typing inserts and the caret follows", "[editor][codeview]")
{
    Rig rig("int a;\n");
    rig.Type("x");
    CHECK(rig.document.Text() == "xint a;\n");
    CHECK(rig.view->Caret() == 1);
}

TEST_CASE("code view: undo and redo go through the document", "[editor][codeview]")
{
    Rig rig("");
    rig.Type("abc");
    CHECK(rig.document.Text() == "abc");
    rig.driver.Tap(KeyZ, Command);
    CHECK(rig.document.Text().empty());
    rig.driver.Tap(KeyZ, Command | Shift);
    CHECK(rig.document.Text() == "abc");
}

TEST_CASE("code view: arrows move and shift extends", "[editor][codeview]")
{
    Rig rig("ab\ncd\n");
    rig.driver.Tap(KeyRight);
    CHECK(rig.view->Caret() == 1);
    rig.driver.Tap(KeyDown);
    CHECK(rig.view->Caret() == 4);
    rig.driver.Tap(KeyLeft, Shift);
    CHECK(rig.view->Selected() == "c");
    rig.driver.Tap(KeyBackspace);
    CHECK(rig.document.Text() == "ab\nd\n");
}

TEST_CASE("code view: enter keeps the indent and opens a block", "[editor][codeview]")
{
    Rig rig("    if (x) {}");
    rig.view->SetSelection(12, 12);
    rig.driver.Tap(KeyEnter);
    CHECK(rig.document.Text() == "    if (x) {\n        \n    }");
    CHECK(rig.view->Caret() == 21);
}

TEST_CASE("code view: comment toggle uses the language marker", "[editor][codeview]")
{
    Rig rig("int a;\n");
    rig.driver.Tap(KeySlash, Command);
    CHECK(rig.document.Text() == "// int a;\n");
    rig.driver.Tap(KeySlash, Command);
    CHECK(rig.document.Text() == "int a;\n");
}

TEST_CASE("code view: a click places the caret and a double click selects a word",
          "[editor][codeview]")
{
    Rig rig("hello world\n");
    const int32_t x = rig.view->GutterWidth() + 20 + 7 * rig.view->CellWidth();
    rig.driver.Click(x, 12);
    rig.driver.Click(x, 12);
    rig.driver.Settle();
    CHECK(rig.view->HasSelection());
}

TEST_CASE("code view: only the visible lines are painted", "[editor][codeview]")
{
    std::string text;
    for (int line = 0; line < 5000; ++line)
    {
        text += "int v" + std::to_string(line) + " = " + std::to_string(line) + ";\n";
    }
    Rig rig(text);
    CHECK(rig.view->PaintedLines() < 60);
}

TEST_CASE("code view: the gutter and token colours reach the picture", "[editor][codeview]")
{
    Rig rig("int a = 1; // c\n");
    const std::vector<uint32_t> pixels = rig.driver.Pixels();
    std::set<uint32_t> colours(pixels.begin(), pixels.end());
    CHECK(colours.size() > 6);
}
