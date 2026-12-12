#include "scene/golden.h"
#include "scene/picture.h"
#include "scene/scene.h"

#include "user/apps/viewer/app.h"
#include "user/apps/viewer_pictures.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace
{

namespace UI = FeatherOS::UI;
namespace V = FeatherOS::ViewerApp;
namespace T = FeatherOS::TestSupport;
using FeatherOS::Testing::Scene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;
constexpr uint16_t KeyEqual = 13;
constexpr uint16_t KeyMinus = 12;
constexpr uint16_t KeyPageDown = 109;
constexpr uint32_t Red = 0xFF0000;
constexpr uint32_t Green = 0x00FF00;
constexpr uint32_t Blue = 0x0000FF;
constexpr uint32_t White = 0xFFFFFF;

class FakeSource : public V::Source
{
public:
    bool List(const std::string&, std::vector<std::string>* names) override
    {
        for (const auto& [name, bytes] : files)
        {
            names->push_back(name);
        }
        return true;
    }

    V::Loaded Load(const std::string& path) override
    {
        loads.push_back(path);
        const auto found = files.find(path.substr(path.rfind('/') + 1));
        if (found == files.end())
        {
            V::Loaded loaded;
            loaded.problem = V::Problem::Unreadable;
            return loaded;
        }
        return V::Interpret(found->second);
    }

    std::map<std::string, std::string> files;
    std::vector<std::string> loads;
};

struct Shown
{
    Scene scene{Width, Height};
    FakeSource source;
    std::unique_ptr<V::View> view;

    Shown(std::map<std::string, std::string> files, const std::string& name)
    {
        source.files = std::move(files);
        UI::Application& application = scene.Launch("viewer");
        application.SetStill(true);
        const std::string path = "/home/feather/" + name;
        view = V::Open(application, source, path, source.Load(path));
        REQUIRE(view != nullptr);
        REQUIRE(scene.WaitIdle());
    }

    void Press(uint16_t code, uint32_t modifiers = 0)
    {
        scene.Key(code, modifiers);
        REQUIRE(scene.WaitIdle());
    }

    // The window's content and, inside it, the picture's pane.
    FeatherOS::Graphics::Surface Content()
    {
        return FeatherOS::Testing::Capture(
            scene, FeatherOS::Testing::WindowArea(scene, scene.Find("viewer"))());
    }

    UI::Rectangle Pane()
    {
        const UI::Rectangle whole =
            FeatherOS::Testing::WindowArea(scene, scene.Find("viewer"))();
        const UI::Rectangle at = scene.ScreenOf(scene.Find("viewer/Image"));
        return {at.x - whole.x, at.y - whole.y, at.width, at.height};
    }

    // The pixel at a fraction of the pane, in 1/16ths.
    uint32_t Sample(int32_t across, int32_t down)
    {
        const UI::Rectangle pane = Pane();
        return Content().PixelAt(pane.x + pane.width * across / 16,
                                 pane.y + pane.height * down / 16) &
               0xFFFFFF;
    }
};

void Picture(Shown& shown, const char* name)
{
    const char* directory = std::getenv("FEATHEROS_PICTURE_OUT");
    if (directory != nullptr)
    {
        CHECK(FeatherOS::Testing::Screenshot(shown.scene, shown.scene.Find("viewer"),
                                             std::string(directory) + "/" + name));
    }
}

} // namespace

TEST_CASE("harness: a large picture fits the window and zooms about the middle", "[harness][viewer]")
{
    // Wider than any window, so fitting shrinks it and the pane is filled left to right.
    Shown shown({{"big.png", T::QuadrantPng(2400, 1200)}}, "big.png");
    V::Model& model = shown.view->GetModel();
    CHECK(model.GetMode() == V::Mode::Fit);
    CHECK(model.Percent() < 100);
    CHECK(shown.view->Message().empty());
    Picture(shown, "viewer_fit.png");

    CHECK(shown.Sample(4, 4) == Red);
    CHECK(shown.Sample(12, 4) == Green);
    CHECK(shown.Sample(4, 12) == Blue);
    CHECK(shown.Sample(12, 12) == White);

    // Zoomed in, the middle of the pane is still the middle of the picture: a corner of all four.
    shown.Press(KeyEqual);
    shown.Press(KeyEqual);
    CHECK(model.GetMode() == V::Mode::Zoomed);
    Picture(shown, "viewer_zoomed.png");
    CHECK(shown.Sample(7, 7) == Red);
    CHECK(shown.Sample(9, 7) == Green);
    CHECK(shown.Sample(7, 9) == Blue);
    CHECK(shown.Sample(9, 9) == White);

    shown.Press(33);
    CHECK(model.GetMode() == V::Mode::Fit);
}

TEST_CASE("harness: a small picture shows at 200 percent with the keys", "[harness][viewer]")
{
    Shown shown({{"small.png", T::QuadrantPng(64, 48)}}, "small.png");
    V::Model& model = shown.view->GetModel();
    CHECK(model.Percent() == 100);
    CHECK(shown.scene.Describe().windows.size() == 1);

    shown.Press(KeyEqual);
    shown.Press(KeyEqual);
    CHECK(model.Percent() == 200);
    CHECK(model.Displayed().width == 128);
    CHECK(model.Displayed().height == 96);
    const UI::Rectangle pane = shown.Pane();
    const UI::Point origin = model.Origin();
    const FeatherOS::Graphics::Surface content = shown.Content();
    auto at = [&](int32_t x, int32_t y)
    { return content.PixelAt(pane.x + origin.x + x, pane.y + origin.y + y) & 0xFFFFFF; };
    CHECK(at(10, 10) == Red);
    CHECK(at(118, 10) == Green);
    CHECK(at(10, 86) == Blue);
    CHECK(at(118, 86) == White);
    // The window is larger than the picture, so the picture's edge is background.
    CHECK(at(-3, 10) != Red);
    Picture(shown, "viewer_200.png");

    shown.Press(KeyMinus);
    CHECK(model.Percent() == 150);
    shown.Press(11);
    CHECK(model.Percent() == 100);
    shown.Press(33);
    CHECK(model.GetMode() == V::Mode::Fit);
}

TEST_CASE("harness: a picture that cannot be shown is one line", "[harness][viewer]")
{
    Shown shown({{"bad.png", T::QuadrantPng(8, 8).substr(0, 60)}, {"text.png", "hello"}},
                "bad.png");
    CHECK(shown.view->Message() == "This file is damaged");
    CHECK_FALSE(shown.view->GetModel().HasPicture());
    const Scene::Element line = shown.scene.Find("viewer/Label:This file is damaged");
    CHECK(line.placed);
    CHECK(shown.scene.Search("viewer/Image").empty());
    Picture(shown, "viewer_error.png");

    shown.Press(106);
    CHECK(shown.view->Path() == "/home/feather/text.png");
    CHECK(shown.view->Message() == "This kind of picture is not supported");
    shown.scene.Find("viewer/Label:This kind of picture is not supported");

    shown.Press(106);
    CHECK(shown.view->Path() == "/home/feather/bad.png");
}

TEST_CASE("harness: the arrow keys step through the folder's pictures", "[harness][viewer]")
{
    Shown shown({{"a.png", T::QuadrantPng(64, 48)},
                 {"b.png", T::QuadrantPng(32, 32)},
                 {"c.txt", "not a picture"}},
                "a.png");
    CHECK(shown.view->GetModel().Displayed().width == 64);
    shown.Press(106);
    CHECK(shown.view->Path() == "/home/feather/b.png");
    CHECK(shown.view->GetModel().Displayed().width == 32);
    shown.Press(KeyPageDown);
    CHECK(shown.view->Path() == "/home/feather/a.png");
    shown.Press(105);
    CHECK(shown.view->Path() == "/home/feather/b.png");
    CHECK(shown.source.loads.size() == 4);
}

TEST_CASE("harness: Escape closes the window", "[harness][viewer]")
{
    Shown shown({{"a.png", T::QuadrantPng(64, 48)}}, "a.png");
    shown.Press(1);
    CHECK(shown.scene.Describe().windows.empty());
}
