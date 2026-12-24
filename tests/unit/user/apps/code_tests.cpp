#include <catch2/catch_test_macros.hpp>

#include "user/apps/code/model.h"
#include "user/apps/code/view.h"
#include "user/ui/art.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using namespace FeatherOS::CodeApp;

namespace
{

constexpr uint16_t KeyZ = 44;
constexpr uint8_t Command = UI::Mask(UI::Modifier::Super);

std::string Folder()
{
    char pattern[] = "/tmp/featheros-code-XXXXXX";
    REQUIRE(mkdtemp(pattern) != nullptr);
    return pattern;
}

void Write(const std::string& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary) << text;
}

std::string Read(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
}

class Rig
{
public:
    Rig() : host(UI::Size{960, 640}), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        view = std::make_unique<View>(
            window, [this] { ++finished; }, [this](const std::string& text) { title = text; });
    }

    void Start(const std::vector<std::string>& paths)
    {
        view->Start(paths, "");
        driver.Settle();
        driver.KeyFocus(true);
    }

    UI::OffscreenHost host;
    UI::Window window;
    UITest::Driver driver;
    std::unique_ptr<View> view;
    std::string title;
    int finished = 0;
};

} // namespace

TEST_CASE("code: the session text round trips", "[code]")
{
    Session session;
    session.active = 1;
    session.folder = "/home/a";
    session.tabs = {{"/home/a/x.c", 12, 40}, {"/home/a/y h.c", 0, 0}};
    const Session back = ParseSession(SerializeSession(session));
    CHECK(back.active == 1);
    CHECK(back.folder == "/home/a");
    REQUIRE(back.tabs.size() == 2);
    CHECK(back.tabs[1].path == "/home/a/y h.c");
    CHECK(back.tabs[0].caret == 12);
    CHECK(back.tabs[0].scroll_y == 40);
    CHECK(ParseSession("garbage").tabs.empty());
    CHECK(back.panel_open);
    session.panel_open = false;
    CHECK_FALSE(ParseSession(SerializeSession(session)).panel_open);
}

TEST_CASE("code: a file opens, edits, saves and reopens", "[code]")
{
    const std::string folder = Folder();
    const std::string path = folder + "/a.c";
    Write(path, "int a;\n");
    Rig rig;
    rig.Start({path});
    REQUIRE(rig.view->TabCount() == 1);
    CHECK(rig.title == "a.c - Code");
    rig.driver.Type("x");
    CHECK(rig.title.find("\xE2\x80\xA2") != std::string::npos);
    rig.view->SaveActive();
    CHECK(Read(path) == "xint a;\n");
    CHECK(rig.title == "a.c - Code");
    rig.driver.Tap(KeyZ, Command);
    CHECK(rig.view->Code().GetDocument()->Text() == "int a;\n");
    unlink(path.c_str());
    rmdir(folder.c_str());
}

TEST_CASE("code: replace all is one undo step", "[code]")
{
    const std::string folder = Folder();
    const std::string path = folder + "/b.c";
    Write(path, "foo bar foo\nfoo\n");
    Rig rig;
    rig.Start({path});
    rig.view->ShowFind();
    rig.view->ReplaceAllWith("foo", "baz");
    CHECK(rig.view->Code().GetDocument()->Text() == "baz bar baz\nbaz\n");
    rig.driver.Settle();
    rig.view->Code().Undo();
    CHECK(rig.view->Code().GetDocument()->Text() == "foo bar foo\nfoo\n");
    unlink(path.c_str());
    rmdir(folder.c_str());
}

TEST_CASE("code: a second file opens in a new tab and a text that is not UTF-8 is refused",
          "[code]")
{
    const std::string folder = Folder();
    Write(folder + "/a.c", "a\n");
    Write(folder + "/bad.bin", std::string("\xff\xfe\x00", 3));
    Rig rig;
    rig.Start({folder + "/a.c"});
    CHECK_FALSE(rig.view->OpenPath(folder + "/bad.bin"));
    CHECK(rig.view->TabCount() == 1);
    Write(folder + "/b.c", "b\n");
    CHECK(rig.view->OpenPath(folder + "/b.c"));
    CHECK(rig.view->TabCount() == 2);
    CHECK(rig.view->OpenPath(folder + "/a.c"));
    CHECK(rig.view->TabCount() == 2);
    CHECK(rig.view->ActiveTab() == 0);
    for (const char* name : {"a.c", "b.c", "bad.bin"})
    {
        unlink((folder + "/" + name).c_str());
    }
    rmdir(folder.c_str());
}
