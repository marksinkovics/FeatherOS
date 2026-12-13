#include "user/apps/viewer/model.h"

#include <catch2/catch_test_macros.hpp>

namespace V = FeatherOS::ViewerApp;
using FeatherOS::UI::Point;
using FeatherOS::UI::Size;

namespace
{

V::Model Shown(int32_t width, int32_t height, int32_t viewport_width, int32_t viewport_height)
{
    V::Model model;
    model.SetViewport(viewport_width, viewport_height);
    model.SetPicture(width, height);
    return model;
}

} // namespace

TEST_CASE("viewer V2: a picture fits the window and is never enlarged by fitting", "[viewer]")
{
    V::Model large = Shown(400, 200, 200, 200);
    CHECK(large.GetMode() == V::Mode::Fit);
    CHECK(large.Percent() == 50);
    CHECK(large.Displayed().width == 200);
    CHECK(large.Displayed().height == 100);
    CHECK(large.Origin().x == 0);
    CHECK(large.Origin().y == 50);

    V::Model small = Shown(40, 20, 200, 200);
    CHECK(small.Percent() == 100);
    CHECK(small.Displayed().width == 40);
    CHECK(small.Origin().x == 80);
    CHECK(small.Origin().y == 90);
}

TEST_CASE("viewer V2: zoom steps run from 25 to 800 percent and stop there", "[viewer]")
{
    V::Model model = Shown(100, 100, 100, 100);
    int32_t last = model.Percent();
    for (int index = 0; index < 20; ++index)
    {
        model.ZoomInCentered();
        CHECK(model.Percent() >= last);
        last = model.Percent();
    }
    CHECK(model.Percent() == 800);
    CHECK(model.Displayed().width == 800);
    for (int index = 0; index < 20; ++index)
    {
        model.ZoomOutCentered();
    }
    CHECK(model.Percent() == 25);
    CHECK(model.Displayed().width == 25);
}

TEST_CASE("viewer V2: zoom about a point keeps the picture point under it", "[viewer]")
{
    V::Model model = Shown(400, 400, 100, 100);
    model.ActualSize();
    CHECK(model.GetMode() == V::Mode::Zoomed);
    CHECK(model.Percent() == 100);
    // The viewport's centre shows the picture's centre.
    CHECK(model.Origin().x == -150);
    CHECK(model.Origin().y == -150);

    model.ZoomIn({80, 20});
    CHECK(model.Percent() == 150);
    // The point at (230, 170) of the picture stays at (80, 20) of the view.
    CHECK(model.Origin().x + 230 * 3 / 2 == 80);
    CHECK(model.Origin().y + 170 * 3 / 2 == 20);
}

TEST_CASE("viewer V2: panning is clamped to the picture and does nothing while it fits", "[viewer]")
{
    V::Model model = Shown(400, 400, 100, 100);
    model.Pan(30, 30);
    CHECK(model.Origin().x == 0);
    CHECK(model.GetMode() == V::Mode::Fit);

    model.ActualSize();
    model.Pan(1000, 1000);
    CHECK(model.Origin().x == 0);
    CHECK(model.Origin().y == 0);
    model.Pan(-5000, -5000);
    CHECK(model.Origin().x == -300);
    CHECK(model.Origin().y == -300);
    model.Pan(10, 20);
    CHECK(model.Origin().x == -290);
    CHECK(model.Origin().y == -280);

    model.Fit();
    CHECK(model.GetMode() == V::Mode::Fit);
    CHECK(model.Percent() == 25);
}

TEST_CASE("viewer V2: a picture smaller than the window stays centred at any zoom in", "[viewer]")
{
    V::Model model = Shown(40, 20, 200, 200);
    model.ZoomInCentered();
    CHECK(model.Percent() == 150);
    CHECK(model.Displayed().width == 60);
    CHECK(model.Origin().x == 70);
    CHECK(model.Origin().y == 85);
}

TEST_CASE("viewer V2: no picture and no viewport are harmless", "[viewer]")
{
    V::Model model;
    CHECK_FALSE(model.HasPicture());
    model.ZoomInCentered();
    model.Pan(5, 5);
    model.ActualSize();
    CHECK(model.Displayed().width == 0);
    model.SetPicture(10, 10);
    CHECK(model.Displayed().width == 10);
    model.SetPicture(0, 0);
    CHECK_FALSE(model.HasPicture());
}

TEST_CASE("viewer V2: neighbours are the folder's PNG and BMP files in name order", "[viewer]")
{
    const std::vector<std::string> names = {"b.PNG", "a.bmp", "notes.txt", ".hidden.png",
                                            "c.png", ".",     "..",        "png"};
    const std::vector<std::string> kept = V::PictureNames(names, "a.bmp");
    REQUIRE(kept.size() == 3);
    CHECK(kept[0] == "a.bmp");
    CHECK(kept[1] == "b.PNG");
    CHECK(kept[2] == "c.png");

    CHECK(V::Neighbour(kept, "a.bmp", 1) == 1);
    CHECK(V::Neighbour(kept, "c.png", 1) == 0);
    CHECK(V::Neighbour(kept, "a.bmp", -1) == 2);
    CHECK(V::Neighbour(kept, "gone.png", 1) == 0);
    CHECK(V::Neighbour(kept, "gone.png", -1) == 2);
    CHECK(V::PictureNames({"a.jpg", "b.JPEG", "c.jpx"}, "a.jpg").size() == 2);

    std::vector<std::string> listed = names;
    listed.push_back("odd.txt");
    const std::vector<std::string> with_current = V::PictureNames(listed, "odd.txt");
    CHECK(with_current.size() == 4);
    CHECK(V::Neighbour({}, "x", 1) == 0);
}

TEST_CASE("viewer V2: the title is the name and the size", "[viewer]")
{
    CHECK(V::TitleFor("cat.png", 640, 480) == "cat.png - 640 x 480");
    CHECK(V::TitleFor("cat.png", 0, 0) == "cat.png");
}
