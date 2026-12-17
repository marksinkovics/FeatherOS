#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/overview_view.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/compositor/switcher_view.h"
#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/overview.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

namespace Desktop = FeatherOS::Desktop;
namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Overview;
using Wm::OverviewConfig;
using Wm::OverviewItemSize;

namespace
{

void Setup()
{
    static bool done = false;
    if (!done)
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        UITest::UseSystemFonts();
        done = true;
    }
}

std::vector<uint32_t> Windows(size_t count)
{
    std::vector<uint32_t> windows;
    for (size_t index = 0; index < count; ++index)
    {
        windows.push_back(static_cast<uint32_t>(10 + index));
    }
    return windows;
}

OverviewConfig Config(Wm::Size output, int32_t top = 28, uint32_t workspaces = 4,
                      uint32_t current = 1)
{
    OverviewConfig config;
    config.output = output;
    config.top = top;
    config.workspaces = workspaces;
    config.current = current;
    return config;
}

// A window of the given shape fitted into the box, as the thumbnails do (never enlarged).
Wm::Size Fitted(Wm::Size box, int32_t width, int32_t height)
{
    if (width <= box.width && height <= box.height)
    {
        return {width, height};
    }
    if (static_cast<int64_t>(box.width) * height <= static_cast<int64_t>(box.height) * width)
    {
        return {box.width, std::max(1, box.width * height / width)};
    }
    return {std::max(1, box.height * width / height), box.height};
}

// Thumbnails as the box allows: full, wide or tall, in turn.
std::vector<OverviewItemSize> Sizes(const Overview& overview, size_t count, int32_t label = 60,
                                    bool mixed = false)
{
    const Wm::Size box = overview.ThumbnailBox();
    std::vector<OverviewItemSize> sizes;
    for (size_t index = 0; index < count; ++index)
    {
        Wm::Size thumbnail = box;
        if (mixed && index % 3 == 1)
        {
            thumbnail = Fitted(box, 4000, 400);
        }
        else if (mixed && index % 3 == 2)
        {
            thumbnail = Fitted(box, 400, 4000);
        }
        sizes.push_back({thumbnail, label});
    }
    return sizes;
}

Overview Placed(const OverviewConfig& config, size_t count, int32_t label = 60,
                bool mixed = false)
{
    Overview overview;
    overview.Open();
    overview.SetWindows(Windows(count));
    overview.Configure(config);
    overview.Place(Sizes(overview, count, label, mixed));
    return overview;
}

auto Tuple(const Wm::Rectangle& rectangle)
{
    return std::make_tuple(rectangle.x, rectangle.y, rectangle.width, rectangle.height);
}

bool Overlaps(const Wm::Rectangle& a, const Wm::Rectangle& b)
{
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&
           b.y < a.y + a.height;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// T21: the model

TEST_CASE("the grid is the table of the design at 1024x768 and 1920x1080 with a bar of 28",
          "[overview]")
{
    struct Row
    {
        size_t windows;
        int columns;
        int rows;
        int32_t width;
        int32_t height;
    };
    const Row small[] = {{1, 1, 1, 976, 480}, {2, 2, 1, 472, 480}, {3, 3, 1, 304, 480},
                         {8, 4, 2, 220, 209}, {12, 5, 3, 169, 118}, {30, 7, 5, 112, 60}};
    const Row large[] = {{1, 1, 1, 1872, 821}, {2, 2, 1, 920, 821}, {3, 2, 2, 920, 379},
                         {8, 4, 2, 444, 379}, {12, 4, 3, 444, 232}, {30, 7, 5, 240, 114}};
    for (const bool wide : {false, true})
    {
        for (const Row& row : wide ? large : small)
        {
            const Wm::OverviewPlan plan = Wm::PlanOverview(
                Config(wide ? Wm::Size{1920, 1080} : Wm::Size{1024, 768}), row.windows, 0);
            INFO((wide ? "1920x1080" : "1024x768") << " with " << row.windows << " windows");
            CHECK(plan.grid_columns == row.columns);
            CHECK(plan.grid_rows == row.rows);
            CHECK(plan.box.width == row.width);
            CHECK(plan.box.height == row.height);
        }
    }
}

TEST_CASE("the strip, the main area and the hint of 1024x768 and 1920x1080", "[overview]")
{
    const Wm::OverviewPlan small = Wm::PlanOverview(Config({1024, 768}), 3, 0);
    CHECK(Tuple(small.panel) == Tuple(Wm::Rectangle{0, 28, 1024, 740}));
    CHECK(small.mini_height == 113);
    CHECK(Tuple(small.strip) == Tuple(Wm::Rectangle{0, 0, 1024, 156}));
    CHECK(Tuple(small.main) == Tuple(Wm::Rectangle{0, 156, 1024, 558}));
    CHECK(Tuple(small.hint) == Tuple(Wm::Rectangle{0, 714, 1024, 26}));
    CHECK(small.area_width == 992);
    CHECK(small.area_height == 526);

    const Wm::OverviewPlan large = Wm::PlanOverview(Config({1920, 1080}), 3, 0);
    CHECK(Tuple(large.panel) == Tuple(Wm::Rectangle{0, 28, 1920, 1052}));
    CHECK(large.mini_height == 84);
    CHECK(large.strip.height == 127);
    CHECK(large.area_width == 1888);
    CHECK(large.area_height == 1052 - 127 - 26 - 32);

    // Nothing reserved: the panel is the whole output.
    const Wm::OverviewPlan bare = Wm::PlanOverview(Config({1024, 768}, 0), 3, 0);
    CHECK(Tuple(bare.panel) == Tuple(Wm::Rectangle{0, 0, 1024, 768}));
    CHECK(bare.main.height == 768 - 156 - 26);
}

TEST_CASE("the columns of the strip: each workspace's mini, Add while there are fewer than nine, "
          "centred or from the left",
          "[overview]")
{
    const Wm::OverviewPlan plan = Wm::PlanOverview(Config({1024, 768}), 3, 0);
    REQUIRE(plan.columns.size() == 5);
    // 4 x 150, Add 0.8 of 113 = 90 wide, and four gaps of 12 are 738, centred in 1000 from 12.
    CHECK(plan.strip_content == 738);
    for (uint32_t index = 0; index < 4; ++index)
    {
        CHECK(plan.columns[index].workspace == index + 1);
        CHECK(Tuple(plan.columns[index].mini) == Tuple(Wm::Rectangle{143 + 162 * static_cast<int32_t>(index), 14, 150, 113}));
        CHECK(Tuple(plan.columns[index].label) == Tuple(Wm::Rectangle{143 + 162 * static_cast<int32_t>(index), 14 + 113 + 5, 150, 16}));
    }
    CHECK(plan.columns[4].workspace == 0);
    CHECK(Tuple(plan.columns[4].mini) == Tuple(Wm::Rectangle{143 + 648, 14, 90, 113}));

    // A label wider than the Add mini widens its column, and the mini stays in the middle.
    OverviewConfig config = Config({1024, 768});
    config.add_label_width = 120;
    const Wm::OverviewPlan wider = Wm::PlanOverview(config, 3, 0);
    CHECK(wider.columns[4].label.width == 120);
    CHECK(wider.columns[4].mini.width == 90);
    CHECK(wider.columns[4].mini.x == wider.columns[4].label.x + 15);

    // Nine workspaces fill more than the width and have no Add: the strip starts at the left and
    // scrolls.
    const Wm::OverviewPlan nine = Wm::PlanOverview(Config({1024, 768}, 28, 9), 3, 0);
    REQUIRE(nine.columns.size() == 9);
    CHECK(nine.strip_content == 9 * 150 + 8 * 12);
    CHECK(nine.columns[0].mini.x == 12);
    CHECK(nine.MaximumStripScroll() == 9 * 150 + 8 * 12 - 1000);
    const Wm::OverviewPlan scrolled = Wm::PlanOverview(Config({1024, 768}, 28, 9), 3, 100);
    CHECK(scrolled.columns[0].mini.x == 12 - 100);
    const Wm::OverviewPlan limited = Wm::PlanOverview(Config({1024, 768}, 28, 9), 3, 100000);
    CHECK(limited.columns[0].mini.x == 12 - nine.MaximumStripScroll());
    // The count is cut to 1 to 9.
    CHECK(Wm::PlanOverview(Config({1024, 768}, 28, 0), 0, 0).columns.size() == 2);
    CHECK(Wm::PlanOverview(Config({1024, 768}, 28, 40), 0, 0).columns.size() == 9);
}

TEST_CASE("an item is its thumbnail and 16 wide; the 16 decides how many fit in a row",
          "[overview]")
{
    // 256 windows at 800x600 fall to the smallest thumbnail, 80 x 60: an item is 96 wide, and
    // seven of them and six gaps fill the 768 exactly.
    const Overview overview = Placed(Config({800, 600}), 256);
    CHECK(overview.ThumbnailBox() == Wm::Size{80, 60});
    CHECK(overview.ItemPlace(0).item.width == 96);
    std::vector<int> rows;
    int32_t previous = INT32_MIN;
    for (size_t index = 0; index < overview.ItemCount(); ++index)
    {
        const int32_t y = overview.ItemPlace(index).item.y;
        if (y != previous)
        {
            rows.push_back(0);
            previous = y;
        }
        ++rows.back();
    }
    REQUIRE(rows.size() == 37);
    for (size_t index = 0; index + 1 < rows.size(); ++index)
    {
        CHECK(rows[index] == 7);
    }
    CHECK(rows.back() == 4);
    // A full row starts 16 from the left and ends 16 from the right.
    CHECK(overview.ItemPlace(0).item.x == 16);
    CHECK(overview.ItemPlace(6).item.x + overview.ItemPlace(6).item.width == 800 - 16);

    // 30 windows at 1024x768: seven 128 wide fill the 992 as well, and the last row is centred.
    const Overview thirty = Placed(Config({1024, 768}), 30);
    CHECK(thirty.ThumbnailBox() == Wm::Size{112, 60});
    CHECK(thirty.ItemPlace(0).item.x == 16);
    CHECK(thirty.ItemPlace(0).item.width == 128);
    CHECK(thirty.ItemPlace(6).item.x + 128 == 1024 - 16);
    const int32_t last_left = thirty.ItemPlace(28).item.x;
    CHECK(last_left == 16 + (992 - (2 * 128 + 16)) / 2);
}

TEST_CASE("an item's parts: the thumbnail and the label are centred in it, the label at most as "
          "wide as the box",
          "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 1, 60);
    // One window: the box is 976 x 480, the block 480 + 40 of 526, centred.
    const Wm::OverviewItemPlace place = overview.ItemPlace(0);
    CHECK(Tuple(place.item) == Tuple(Wm::Rectangle{16, 156 + 16 + (526 - 520) / 2, 992, 520}));
    CHECK(Tuple(place.thumbnail) == Tuple(Wm::Rectangle{16 + 8, place.item.y + 8, 976, 480}));
    CHECK(Tuple(place.label) == Tuple(Wm::Rectangle{16 + 8 + (976 - 60) / 2, place.thumbnail.y + 480 + 6, 60, 18}));
    CHECK(overview.ItemAt(place.item.x + 5, place.item.y + 5) == 0);

    // A narrow thumbnail is centred; a wider label widens the item.
    overview.Place({{{100, 50}, 150}});
    const Wm::OverviewItemPlace narrow = overview.ItemPlace(0);
    CHECK(narrow.item.width == 150 + 16);
    CHECK(narrow.thumbnail.x == narrow.item.x + 8 + (150 - 100) / 2);
    CHECK(narrow.thumbnail.width == 100);
    CHECK(narrow.item.height == 50 + 40);

    // At most 180, and at most the box's width.
    overview.Place({{{100, 50}, 400}});
    CHECK(overview.ItemPlace(0).label.width == 180);
    const Overview small = Placed(Config({800, 600}), 256, 300);
    CHECK(small.ItemPlace(0).label.width == 80);
    CHECK(small.ItemPlace(0).item.width == 96);
}

TEST_CASE("an item's border box is as tall as the tallest of its row, thumbnails at the top",
          "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 3);
    overview.Place({{{300, 100}, 40}, {{300, 200}, 40}, {{300, 150}, 40}});
    REQUIRE(overview.Placed());
    const int32_t height = overview.ItemPlace(0).item.height;
    CHECK(height == 200 + 40);
    for (size_t index = 0; index < 3; ++index)
    {
        CHECK(overview.ItemPlace(index).item.height == height);
        CHECK(overview.ItemPlace(index).item.y == overview.ItemPlace(0).item.y);
        CHECK(overview.ItemPlace(index).thumbnail.y == overview.ItemPlace(0).item.y + 8);
    }
    CHECK(overview.ItemPlace(0).label.y == overview.ItemPlace(0).thumbnail.y + 100 + 6);
}

TEST_CASE("an item's ring and target end at its label, not at the row's height", "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 2);
    overview.Place({{{300, 100}, 40}, {{300, 200}, 40}});
    REQUIRE(overview.Placed());
    const Wm::OverviewItemPlace tall = overview.ItemPlace(1);
    const Wm::OverviewItemPlace shortest = overview.ItemPlace(0);
    CHECK(tall.ring.height == tall.item.height);
    CHECK(shortest.item.height == tall.item.height);
    CHECK(shortest.ring.y == shortest.item.y);
    CHECK(shortest.ring.x == shortest.item.x);
    CHECK(shortest.ring.width == shortest.item.width);
    CHECK(shortest.ring.y + shortest.ring.height ==
          shortest.label.y + shortest.label.height + Wm::OverviewItemInset);
    CHECK(shortest.ring.height == 100 + 40);

    const int32_t x = shortest.item.x + 10;
    const int32_t last = shortest.ring.y + shortest.ring.height - 1;
    CHECK(overview.ItemAt(x, last) == 0);
    CHECK(overview.TargetAt(x, last).kind == Wm::OverviewKind::Window);
    CHECK(overview.ItemAt(x, last + 1) == -1);
    CHECK(overview.TargetAt(x, last + 1).kind == Wm::OverviewKind::None);
    CHECK(overview.ItemAt(x, shortest.item.y + shortest.item.height - 1) == -1);
}

TEST_CASE("I14: nothing of the grid goes under the strip or the hint, for 1 to 256 windows from "
          "800x600 up",
          "[overview]")
{
    const Wm::Size outputs[] = {{800, 600}, {1024, 768}, {1366, 768}, {1920, 1080}, {800, 1200},
                                {2560, 1600}};
    for (const Wm::Size output : outputs)
    {
        for (const bool mixed : {false, true})
        {
            for (size_t count = 1; count <= 256; ++count)
            {
                INFO(output.width << "x" << output.height << ", " << count << " windows");
                Overview overview = Placed(Config(output), count, 60, mixed);
                REQUIRE(overview.Placed());
                const Wm::OverviewPlan& plan = overview.Plan();
                const int32_t area_top = plan.main.y + Wm::OverviewMainPadding;
                const int32_t area_bottom = area_top + plan.area_height;
                for (size_t index = 0; index < count; ++index)
                {
                    const Wm::Rectangle item = overview.ItemPlace(index).item;
                    // At the left and the right the grid is inside the padding, and the first
                    // row is never above the main area.
                    REQUIRE(item.x >= Wm::OverviewMainPadding);
                    REQUIRE(item.x + item.width <= output.width - Wm::OverviewMainPadding);
                    REQUIRE(item.y >= area_top);
                    if (overview.MaximumScroll() == 0)
                    {
                        REQUIRE(item.y + item.height <= area_bottom);
                    }
                    REQUIRE_FALSE(Overlaps(item, plan.strip));
                }
                if (overview.MaximumScroll() > 0)
                {
                    // Too tall: from the top, and scrolled to its end the last row ends where
                    // the area does.
                    CHECK(overview.ItemPlace(0).item.y == area_top);
                    overview.SetScroll(overview.MaximumScroll());
                    overview.Place(Sizes(overview, count, 60, mixed));
                    int32_t bottom = 0;
                    for (size_t index = 0; index < count; ++index)
                    {
                        const Wm::Rectangle item = overview.ItemPlace(index).item;
                        bottom = std::max(bottom, item.y + item.height);
                    }
                    CHECK(bottom == area_bottom);
                }
                REQUIRE_FALSE(Overlaps(plan.strip, plan.hint));
                REQUIRE_FALSE(Overlaps(plan.main, plan.hint));
                REQUIRE_FALSE(Overlaps(plan.main, plan.strip));
            }
        }
    }
}

TEST_CASE("the first row of a grid that does not fit starts at the top of the main area, not "
          "centred",
          "[overview]")
{
    const Overview overview = Placed(Config({800, 600}), 256);
    REQUIRE(overview.MaximumScroll() > 0);
    CHECK(overview.ItemPlace(0).item.y == overview.Plan().main.y + 16);
    CHECK(overview.ItemPlace(0).item.y >= overview.Plan().strip.height);
}

TEST_CASE("the grid scrolls by the pixel, is cut to what the layout allows, and goes back when it "
          "fits",
          "[overview]")
{
    Overview overview = Placed(Config({800, 600}), 256);
    const int32_t maximum = overview.MaximumScroll();
    REQUIRE(maximum > 0);
    // 37 rows of 100 and 36 gaps of 16, in an area of 358.
    CHECK(maximum == 37 * 100 + 36 * 16 - 358);
    const int32_t top = overview.ItemPlace(0).item.y;
    overview.SetScroll(50);
    overview.Place(Sizes(overview, 256));
    CHECK(overview.Scroll() == 50);
    CHECK(overview.ItemPlace(0).item.y == top - 50);
    overview.SetScroll(1 << 30);
    CHECK(overview.Scroll() == maximum);
    overview.SetScroll(-5);
    CHECK(overview.Scroll() == 0);
    overview.SetScroll(maximum);
    // Fewer windows: the scroll is cut and the layout is made again.
    overview.SetWindows(Windows(4));
    overview.Configure(Config({800, 600}));
    overview.Place(Sizes(overview, 4));
    CHECK(overview.MaximumScroll() == 0);
    CHECK(overview.Scroll() == 0);
}

TEST_CASE("hit tests: items, the gap between them, the strip's columns and the hint", "[overview]")
{
    const Overview overview = Placed(Config({1024, 768}), 3);
    for (size_t index = 0; index < 3; ++index)
    {
        const Wm::Rectangle item = overview.ItemPlace(index).item;
        CHECK(overview.ItemAt(item.x, item.y) == static_cast<int>(index));
        CHECK(overview.ItemAt(item.x + item.width - 1, item.y + item.height - 1) ==
              static_cast<int>(index));
    }
    const Wm::Rectangle first = overview.ItemPlace(0).item;
    const Wm::Rectangle second = overview.ItemPlace(1).item;
    CHECK(overview.ItemAt(first.x + first.width + 8, first.y + 5) == -1);
    CHECK(second.x == first.x + first.width + 16);
    CHECK(overview.ItemAt(first.x + 5, first.y - 1) == -1);
    CHECK(overview.ItemAt(first.x + 5, 50) == -1);
    CHECK(overview.ItemAt(first.x + 5, overview.Plan().hint.y + 2) == -1);
    CHECK(overview.ItemAt(-5, first.y + 5) == -1);

    const Wm::OverviewPlan& plan = overview.Plan();
    for (size_t index = 0; index < plan.columns.size(); ++index)
    {
        const Wm::OverviewColumn& column = plan.columns[index];
        CHECK(overview.ColumnAt(column.mini.x + 3, column.mini.y + 3) == static_cast<int>(index));
        CHECK(overview.ColumnAt(column.label.x + 3, column.label.y + 3) ==
              static_cast<int>(index));
        CHECK(overview.ColumnAt(column.mini.x + column.mini.width - 1,
                                column.mini.y + column.mini.height - 1) ==
              static_cast<int>(index));
        // The gap of 12 after it.
        CHECK(overview.ColumnAt(column.label.x + column.label.width + 6, column.mini.y + 3) == -1);
    }
    CHECK(overview.ColumnAt(plan.columns[0].mini.x, 2) == -1);
    CHECK(overview.ColumnAt(plan.columns[0].mini.x + 3, plan.strip.height + 5) == -1);
}

TEST_CASE("an empty overview places nothing and still has its strip", "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 0);
    CHECK(overview.Placed());
    CHECK(overview.ItemCount() == 0);
    CHECK(overview.MaximumScroll() == 0);
    CHECK(overview.Plan().columns.size() == 5);
    CHECK(overview.ItemAt(500, 300) == -1);
    CHECK(overview.ThumbnailBox() == Wm::Size{0, 0});
}

TEST_CASE("the model needs to be open, configured and given a size for each window",
          "[overview]")
{
    Overview overview;
    overview.SetWindows(Windows(2));
    overview.Configure(Config({1024, 768}));
    overview.Place(Sizes(overview, 2));
    CHECK(!overview.Placed());
    overview.Open();
    CHECK(overview.IsOpen());
    overview.Place(Sizes(overview, 1));
    CHECK(!overview.Placed());
    overview.Place(Sizes(overview, 2));
    CHECK(overview.Placed());
    CHECK(overview.Contains(11));
    CHECK(!overview.Contains(12));
    // A new list, or a new configuration, drops a layout made for another.
    overview.SetWindows(Windows(3));
    CHECK(!overview.Placed());
    overview.Place(Sizes(overview, 3));
    CHECK(overview.Placed());
    overview.Configure(Config({800, 600}));
    CHECK(!overview.Placed());
    overview.Close();
    CHECK(!overview.IsOpen());
    CHECK(overview.Windows().empty());
    CHECK(overview.ItemPlace(0).item.width == 0);
    CHECK(overview.ItemAt(10, 10) == -1);
}

TEST_CASE("sizes a caller got wrong and outputs too small stay defined", "[overview]")
{
    for (const Wm::Size output :
         {Wm::Size{0, 0}, Wm::Size{1, 1}, Wm::Size{50, 50}, Wm::Size{400, 30}, Wm::Size{30, 400},
          Wm::Size{800, 600}})
    {
        for (const int32_t top : {-5, 0, 28, 700, 100000})
        {
            for (const size_t count : {size_t{0}, size_t{1}, size_t{7}, size_t{256}})
            {
                Overview overview;
                overview.Open();
                overview.SetWindows(Windows(count));
                overview.Configure(Config(output, top, 4, 9));
                std::vector<OverviewItemSize> sizes(count, OverviewItemSize{{-5, 100000}, -20});
                overview.Place(sizes);
                const Wm::OverviewPlan& plan = overview.Plan();
                CHECK(plan.main.height >= 0);
                CHECK(plan.hint.height >= 0);
                CHECK(plan.strip.height >= 0);
                CHECK(overview.MaximumScroll() >= 0);
                overview.SetScroll(1 << 30);
                overview.Place(sizes);
                for (size_t index = 0; index < overview.ItemCount(); ++index)
                {
                    CHECK(overview.ItemPlace(index).item.width >= Wm::OverviewItemExtraWidth);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The scene file's line

TEST_CASE("the scene file's overview line is read and written, and what is wrong with one is "
          "refused",
          "[overview]")
{
    const std::string frames =
        "frame 1 0,0,100,100 none 1 - a A\nframe 2 0,0,100,100 none 1 minimized a B\n"
        "frame 4 0,0,100,100 none 2 - a C\n";
    Desktop::SceneFile file;
    std::string error;
    REQUIRE(Desktop::ParseSceneFile(frames + "overview 40 7 4 1,2\n", &file, &error));
    REQUIRE(file.has_overview);
    CHECK(file.overview.scroll == 40);
    CHECK(file.overview.strip_scroll == 7);
    CHECK(file.overview.workspaces == 4);
    CHECK(file.overview.windows == std::vector<uint32_t>{1, 2});
    CHECK(!file.has_switcher);
    const std::string again = Desktop::FormatSceneFile(file);
    CHECK(again.find("overview 40 7 4 1,2\n") != std::string::npos);
    Desktop::SceneFile reread;
    REQUIRE(Desktop::ParseSceneFile(again, &reread, &error));
    CHECK(Desktop::FormatSceneFile(reread) == again);

    REQUIRE(Desktop::ParseSceneFile(frames + "overview 0 0 9 -\n", &file, &error));
    CHECK(file.overview.windows.empty());
    CHECK(Desktop::FormatSceneFile(file).find("overview 0 0 9 -\n") != std::string::npos);

    for (const char* bad :
         {"overview\n", "overview 0 0 4\n", "overview 0 0 0 1\n", "overview 0 0 10 1\n",
          "overview -1 0 4 1\n", "overview 0 -1 4 1\n", "overview 0 0 4 1,1\n",
          "overview 0 0 4 1,\n", "overview 0 0 4 0\n", "overview 0 0 4 x\n",
          "overview 0 0 4 9\n", "overview 0 0 4 -,1\n", "overview 0 0 4 1 2\n",
          "overview 0 0 4 1\noverview 0 0 4 1\n", "overview 0 0 4 1\nswitcher 0 0 1\n",
          "overview 0 0 4 1\nmenu 1 5,5 0 0 4 -\n"})
    {
        INFO(bad);
        CHECK(!Desktop::ParseSceneFile(frames + bad, &file, &error));
    }
}

TEST_CASE("the x is a round 22 px button at the item's top-right padding corner, 6 px beyond it",
          "[overview]")
{
    const Wm::Rectangle item{100, 200, 300, 250};
    const Wm::Rectangle close = Wm::OverviewClosePlace(item);
    CHECK(Tuple(close) == Tuple(Wm::Rectangle{100 + 300 - 2 - 22 + 6, 200 + 2 - 6, 22, 22}));
}

TEST_CASE("a mini has a round x at its top-right corner while more than one workspace is left",
          "[overview]")
{
    const Overview overview = Placed(Config({1024, 768}), 3);
    const Wm::OverviewColumn& column = overview.Plan().columns[1];
    const Wm::Rectangle close = Wm::OverviewClosePlace(column.mini);
    const Wm::OverviewTarget remove{Wm::OverviewKind::Remove, column.workspace};
    CHECK(overview.TargetAt(close.x + close.width / 2, close.y + close.height / 2) == remove);
    // The square's corner is outside the circle.
    CHECK(overview.TargetAt(close.x, close.y) != remove);
    Overview other = Placed(Config({1024, 768}), 3);
    other.SetHover({Wm::OverviewKind::Remove, 5});
    CHECK(other.Hover().kind == Wm::OverviewKind::None);
    other.SetHover(remove);
    CHECK(other.Hover() == remove);
    other.SetFocus(remove);
    CHECK(other.Focus().kind == Wm::OverviewKind::None);

    const Overview single = Placed(Config({1024, 768}, 28, 1), 3);
    const Wm::Rectangle only = Wm::OverviewClosePlace(single.Plan().columns[0].mini);
    CHECK(single.TargetAt(only.x + only.width / 2, only.y + only.height / 2).kind !=
          Wm::OverviewKind::Remove);
    Overview alone = Placed(Config({1024, 768}, 28, 1), 3);
    alone.SetHover({Wm::OverviewKind::Remove, 1});
    CHECK(alone.Hover().kind == Wm::OverviewKind::None);
}

TEST_CASE("targets: a mini, Add, an x (round), an item, and nothing in the gaps, the hint and "
          "outside the main area",
          "[overview]")
{
    const Overview overview = Placed(Config({1024, 768}), 3);
    const Wm::OverviewPlan& plan = overview.Plan();
    const auto at = [&](int32_t x, int32_t y) { return overview.TargetAt(x, y); };
    for (const Wm::OverviewColumn& column : plan.columns)
    {
        const Wm::OverviewTarget target = at(column.mini.x + 5, column.mini.y + 5);
        CHECK(target.kind == (column.workspace == 0 ? Wm::OverviewKind::Add
                                                     : Wm::OverviewKind::Space));
        CHECK(target.id == column.workspace);
        // The label counts as the mini.
        CHECK(at(column.label.x + 2, column.label.y + 2) == target);
    }
    CHECK(at(5, 5).kind == Wm::OverviewKind::None);
    for (size_t index = 0; index < 3; ++index)
    {
        const Wm::OverviewItemPlace place = overview.ItemPlace(index);
        const uint32_t window = overview.Windows()[index];
        CHECK(at(place.item.x + 10, place.item.y + 40) ==
              Wm::OverviewTarget({Wm::OverviewKind::Window, window}));
        const Wm::Rectangle close = Wm::OverviewClosePlace(place.item);
        const int32_t cx = close.x + close.width / 2;
        const int32_t cy = close.y + close.height / 2;
        CHECK(at(cx, cy) == Wm::OverviewTarget({Wm::OverviewKind::Close, window}));
        // The part outside the item is the x's, the corners of its square are not.
        CHECK(at(cx, close.y + 1).kind == Wm::OverviewKind::Close);
        CHECK(at(close.x, close.y).kind != Wm::OverviewKind::Close);
        CHECK(at(close.x + close.width - 1, close.y + close.height - 1).kind !=
              Wm::OverviewKind::Close);
        CHECK(at(close.x + close.width + 1, cy).kind != Wm::OverviewKind::Close);
    }
    const Wm::Rectangle first = overview.ItemPlace(0).item;
    CHECK(at(first.x + first.width + 8, first.y + 40).kind == Wm::OverviewKind::None);
    CHECK(at(first.x + 10, plan.hint.y + 2).kind == Wm::OverviewKind::None);
    // An x that the strip covers is not hit.
    Overview scrolled = Placed(Config({320, 240}), 3);
    scrolled.SetScroll(scrolled.MaximumScroll());
    scrolled.Place(Sizes(scrolled, 3));
    for (size_t index = 0; index < 3; ++index)
    {
        const Wm::Rectangle close = Wm::OverviewClosePlace(scrolled.ItemPlace(index).item);
        const int32_t cx = close.x + close.width / 2;
        const int32_t cy = close.y + close.height / 2;
        const bool visible = cy >= scrolled.Plan().main.y &&
                             cy < scrolled.Plan().main.y + scrolled.Plan().main.height;
        CHECK((scrolled.TargetAt(cx, cy).kind == Wm::OverviewKind::Close) == visible);
    }
}

TEST_CASE("hover and the keyboard's focus name only what exists, and the x is not focusable",
          "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 3);
    overview.SetHover({Wm::OverviewKind::Window, 11});
    CHECK(overview.Hover().id == 11);
    overview.SetHover({Wm::OverviewKind::Window, 99});
    CHECK(overview.Hover().kind == Wm::OverviewKind::None);
    overview.SetHover({Wm::OverviewKind::Close, 12});
    CHECK(overview.Hover().kind == Wm::OverviewKind::Close);
    overview.SetHover({Wm::OverviewKind::Space, 5});
    CHECK(overview.Hover().kind == Wm::OverviewKind::None);
    overview.SetHover({Wm::OverviewKind::Add, 0});
    CHECK(overview.Hover().kind == Wm::OverviewKind::Add);
    overview.SetFocus({Wm::OverviewKind::Close, 12});
    CHECK(overview.Focus().kind == Wm::OverviewKind::None);
    overview.SetFocus({Wm::OverviewKind::Space, 4});
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Space, 4}));
    // Lowering the count takes the workspace, and nine takes Add.
    overview.Configure(Config({1024, 768}, 28, 3));
    CHECK(overview.Focus().kind == Wm::OverviewKind::None);
    overview.SetHover({Wm::OverviewKind::Add, 0});
    overview.Configure(Config({1024, 768}, 28, 9));
    CHECK(overview.Hover().kind == Wm::OverviewKind::None);
    overview.SetHover({Wm::OverviewKind::Window, 10});
    overview.Close();
    CHECK(overview.Hover().kind == Wm::OverviewKind::None);
    CHECK(overview.Focus().kind == Wm::OverviewKind::None);
}

TEST_CASE("Tab order: the minis, Add, the items; wrapping, backwards, and without Add at nine",
          "[overview]")
{
    Overview overview = Placed(Config({1024, 768}, 28, 2), 2);
    const std::vector<Wm::OverviewTarget> order = {
        {Wm::OverviewKind::Space, 1}, {Wm::OverviewKind::Space, 2}, {Wm::OverviewKind::Add, 0},
        {Wm::OverviewKind::Window, 10}, {Wm::OverviewKind::Window, 11}};
    for (size_t round = 0; round < 2; ++round)
    {
        for (const Wm::OverviewTarget& target : order)
        {
            overview.StepFocus(false);
            CHECK(overview.Focus() == target);
        }
    }
    for (size_t index = order.size(); index > 0; --index)
    {
        overview.StepFocus(true);
        CHECK(overview.Focus() == order[index - 2 < order.size() ? index - 2 : order.size() - 1]);
    }
    // From nothing: first forwards, last backwards.
    overview.SetFocus({});
    overview.StepFocus(true);
    CHECK(overview.Focus() == order.back());
    overview.SetFocus({});
    overview.StepFocus(false);
    CHECK(overview.Focus() == order.front());

    Overview nine = Placed(Config({1024, 768}, 28, 9), 1);
    int adds = 0;
    for (int step = 0; step < 11; ++step)
    {
        nine.StepFocus(false);
        adds += nine.Focus().kind == Wm::OverviewKind::Add;
    }
    CHECK(adds == 0);

    Overview empty = Placed(Config({1024, 768}), 0);
    empty.StepFocus(false);
    CHECK(empty.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Space, 1}));
}

namespace
{

void Relayout(Overview& overview, const OverviewConfig& config, size_t count, bool mixed = false)
{
    overview.Configure(config);
    overview.Place(Sizes(overview, count, 60, mixed));
}

bool ColumnShown(const Overview& overview, size_t index)
{
    const Wm::OverviewColumn& column = overview.Plan().columns[index];
    return column.label.x >= Wm::OverviewStripSide &&
           column.label.x + column.label.width <=
               overview.Plan().strip.width - Wm::OverviewStripSide;
}

bool ItemShown(const Overview& overview, size_t index)
{
    const Wm::Rectangle item = overview.ItemPlace(index).item;
    const Wm::Rectangle main = overview.Plan().main;
    return item.y >= main.y + Wm::OverviewMainPadding &&
           item.y + item.height <= main.y + Wm::OverviewMainPadding + overview.Plan().area_height;
}

} // namespace

TEST_CASE("Tab scrolls the strip just enough that the keyboard's column is wholly shown, and no "
          "more",
          "[overview]")
{
    // Eight workspaces and Add: 1446 px of columns in 1000.
    const OverviewConfig config = Config({1024, 768}, 28, 8);
    Overview overview = Placed(config, 2);
    REQUIRE(overview.Plan().MaximumStripScroll() > 0);
    CHECK(overview.StripScroll() == 0);
    const size_t columns = overview.Plan().columns.size();
    for (size_t index = 0; index < columns; ++index)
    {
        const bool was_shown = index > 0 && ColumnShown(overview, index);
        const int32_t before = overview.StripScroll();
        overview.StepFocus(false);
        Relayout(overview, config, 2);
        INFO("column " << index);
        CHECK(ColumnShown(overview, index));
        if (was_shown)
        {
            // Already wholly shown: nothing moves.
            CHECK(overview.StripScroll() == before);
        }
    }
    CHECK(overview.StripScroll() == overview.Plan().MaximumStripScroll());
    // Two items, then round to the first mini, which brings the strip back.
    for (int step = 0; step < 3; ++step)
    {
        overview.StepFocus(false);
    }
    Relayout(overview, config, 2);
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Space, 1}));
    CHECK(ColumnShown(overview, 0));
    CHECK(overview.StripScroll() == 0);
    // Shift+Tab: the two items, Add, the last mini.
    for (int step = 0; step < 3; ++step)
    {
        overview.StepFocus(true);
    }
    Relayout(overview, config, 2);
    CHECK(overview.Focus().kind == Wm::OverviewKind::Add);
    CHECK(ColumnShown(overview, columns - 1));
    overview.StepFocus(true);
    Relayout(overview, config, 2);
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Space, 8}));
    CHECK(ColumnShown(overview, 7));
}

TEST_CASE("the strip shows the current workspace's mini when the workspace changes and when it "
          "opens, and the wheel can scroll it away",
          "[overview]")
{
    const OverviewConfig config = Config({1024, 768}, 28, 8, 8);
    Overview overview = Placed(config, 1);
    CHECK(ColumnShown(overview, 7));
    CHECK(overview.StripScroll() > 0);
    // The wheel moves it out of sight and the next layout leaves it there.
    overview.SetStripScroll(0);
    Relayout(overview, config, 1);
    CHECK(overview.StripScroll() == 0);
    CHECK(!ColumnShown(overview, 7));
    Relayout(overview, config, 1);
    CHECK(overview.StripScroll() == 0);
    // A new current workspace brings its mini, and only that.
    Relayout(overview, Config({1024, 768}, 28, 8, 7), 1);
    CHECK(ColumnShown(overview, 6));
    const int32_t shown = overview.StripScroll();
    Relayout(overview, Config({1024, 768}, 28, 8, 6), 1);
    CHECK(ColumnShown(overview, 5));
    CHECK(overview.StripScroll() <= shown);
    // Opened again, it starts over: from a fresh Open the current mini is shown.
    overview.Close();
    overview.Open();
    overview.SetWindows(Windows(1));
    Relayout(overview, Config({1024, 768}, 28, 8, 8), 1);
    CHECK(ColumnShown(overview, 7));
}

TEST_CASE("after Add the strip shows the new mini and Add", "[overview]")
{
    Overview overview = Placed(Config({800, 600}, 28, 5), 1);
    CHECK(overview.StripScroll() == 0);
    overview.RevealStripEnd();
    Relayout(overview, Config({800, 600}, 28, 6), 1);
    const size_t columns = overview.Plan().columns.size();
    REQUIRE(columns == 7);
    CHECK(overview.StripScroll() > 0);
    CHECK(ColumnShown(overview, columns - 1));
    CHECK(ColumnShown(overview, columns - 2));
    // With nine there is no Add: the last mini.
    overview.RevealStripEnd();
    Relayout(overview, Config({800, 600}, 28, 9), 1);
    CHECK(overview.Plan().columns.size() == 9);
    CHECK(ColumnShown(overview, 8));
    // The strip's own scroll stays where the wheel put it when nothing asks.
    overview.SetStripScroll(0);
    Relayout(overview, Config({800, 600}, 28, 9), 1);
    CHECK(overview.StripScroll() == 0);
}

TEST_CASE("Tab scrolls the grid just enough that the keyboard's item is wholly shown, as much as "
          "fits",
          "[overview]")
{
    const OverviewConfig config = Config({800, 600});
    Overview overview = Placed(config, 40, 60, true);
    REQUIRE(overview.MaximumScroll() > 0);
    CHECK(overview.Scroll() == 0);
    // Past the minis and Add, the items one after the other, then round again.
    for (int step = 0; step < 5; ++step)
    {
        overview.StepFocus(false);
    }
    for (size_t index = 0; index < 40; ++index)
    {
        overview.StepFocus(false);
        Relayout(overview, config, 40, true);
        INFO("item " << index);
        REQUIRE(overview.Focus() ==
                Wm::OverviewTarget({Wm::OverviewKind::Window, overview.Windows()[index]}));
        const Wm::Rectangle place = overview.ItemPlace(index).item;
        if (place.height <= overview.Plan().area_height)
        {
            CHECK(ItemShown(overview, index));
        }
        else
        {
            CHECK(place.y == overview.Plan().main.y + Wm::OverviewMainPadding);
        }
    }
    // Round to the first mini leaves the grid where it is.
    const int32_t at_end = overview.Scroll();
    overview.StepFocus(false);
    Relayout(overview, config, 40, true);
    CHECK(overview.Scroll() == at_end);
    // Backwards from nothing: the last item, at the bottom.
    overview.SetFocus({});
    overview.StepFocus(true);
    Relayout(overview, config, 40, true);
    CHECK(overview.Scroll() == overview.MaximumScroll());
    CHECK(ItemShown(overview, 39));
    // The wheel scrolls it away, and a layout does not bring it back.
    overview.SetScroll(0);
    Relayout(overview, config, 40, true);
    CHECK(overview.Scroll() == 0);
    CHECK(!ItemShown(overview, 39));
}

TEST_CASE("the item that takes the place of the focused one that went is shown", "[overview]")
{
    const OverviewConfig config = Config({800, 600});
    Overview overview = Placed(config, 40, 60, true);
    overview.SetFocus({Wm::OverviewKind::Window, 49});
    overview.SetScroll(0);
    overview.Place(Sizes(overview, 40, 60, true));
    REQUIRE(!ItemShown(overview, 39));
    std::vector<uint32_t> windows = Windows(40);
    windows.pop_back();
    overview.SetWindows(windows);
    overview.Place(Sizes(overview, 39, 60, true));
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Window, 48}));
    CHECK(ItemShown(overview, 38));
    CHECK(overview.Scroll() > 0);
}

TEST_CASE("the focused item that goes is replaced by the one in its place; a mini's focus stays",
          "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 4);
    overview.SetFocus({Wm::OverviewKind::Window, 11});
    overview.SetWindows({10, 12, 13});
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Window, 12}));
    overview.SetFocus({Wm::OverviewKind::Window, 13});
    overview.SetWindows({10, 12});
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Window, 12}));
    overview.SetWindows({});
    CHECK(overview.Focus().kind == Wm::OverviewKind::None);
    overview.SetFocus({Wm::OverviewKind::Space, 3});
    overview.SetWindows({10});
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Space, 3}));
    // A new list takes the place of the old one's: the same index.
    overview.SetFocus({Wm::OverviewKind::Window, 10});
    overview.SetWindows({20, 21});
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Window, 20}));
}

TEST_CASE("a drag names the window, follows the pointer, and the mini under it is the drop; it "
          "ends with the window",
          "[overview]")
{
    Overview overview = Placed(Config({1024, 768}), 3);
    CHECK(!overview.BeginDrag(99, 5, 5));
    CHECK(!overview.Dragging());
    REQUIRE(overview.BeginDrag(11, 400, 300));
    CHECK(overview.Dragging());
    CHECK(overview.DragWindow() == 11);
    CHECK(overview.DragX() == 400);
    CHECK(overview.DragY() == 300);
    CHECK(overview.DropWorkspace() == 0);
    const Wm::OverviewPlan& plan = overview.Plan();
    for (const Wm::OverviewColumn& column : plan.columns)
    {
        overview.MoveDrag(column.mini.x + 3, column.mini.y + 3);
        CHECK(overview.DropWorkspace() == column.workspace);
    }
    // Add and the grid are no drop.
    overview.MoveDrag(plan.columns.back().mini.x + 3, plan.columns.back().mini.y + 3);
    CHECK(overview.DropWorkspace() == 0);
    overview.MoveDrag(plan.columns[1].mini.x + 3, plan.columns[1].mini.y + 3);
    CHECK(overview.DropWorkspace() == 2);
    // The window goes: the drag ends with it; a list that keeps it keeps it, and the drop follows
    // a strip that moved.
    overview.SetWindows({10, 11});
    CHECK(overview.Dragging());
    overview.SetWindows({10, 12});
    CHECK(!overview.Dragging());
    CHECK(overview.DropWorkspace() == 0);
    REQUIRE(overview.BeginDrag(12, plan.columns[0].mini.x + 3, plan.columns[0].mini.y + 3));
    CHECK(overview.DropWorkspace() == 1);
    overview.Close();
    CHECK(!overview.Dragging());
    // Nothing begins on a closed overview.
    CHECK(!overview.BeginDrag(12, 0, 0));
}

TEST_CASE("the scene file's overview line carries hover, focus and a drag, and refuses what the "
          "grid does not list",
          "[overview]")
{
    const std::string frames =
        "frame 1 0,0,100,100 none 1 - a A\nframe 2 0,0,100,100 none 1 minimized a B\n"
        "frame 4 0,0,100,100 none 2 - a C\n";
    Desktop::SceneFile file;
    std::string error;
    const std::string line = "overview 0 0 4 1,2 hover=x2 focus=s3 drag=1,300,-20\n";
    REQUIRE(Desktop::ParseSceneFile(frames + line, &file, &error));
    CHECK(file.overview.hover == Wm::OverviewTarget({Wm::OverviewKind::Close, 2}));
    CHECK(file.overview.focus == Wm::OverviewTarget({Wm::OverviewKind::Space, 3}));
    CHECK(file.overview.drag_window == 1);
    CHECK(file.overview.drag_x == 300);
    CHECK(file.overview.drag_y == -20);
    const std::string again = Desktop::FormatSceneFile(file);
    CHECK(again.find(line) != std::string::npos);
    Desktop::SceneFile reread;
    REQUIRE(Desktop::ParseSceneFile(again, &reread, &error));
    CHECK(Desktop::FormatSceneFile(reread) == again);

    REQUIRE(Desktop::ParseSceneFile(frames + "overview 0 0 4 - hover=a\n", &file, &error));
    CHECK(file.overview.hover.kind == Wm::OverviewKind::Add);
    REQUIRE(Desktop::ParseSceneFile(frames + "overview 0 0 4 1 focus=w1 hover=w1\n", &file, &error));
    CHECK(Desktop::FormatSceneFile(file).find("hover=w1 focus=w1\n") != std::string::npos);

    for (const char* bad :
         {"overview 0 0 4 1 hover=\n", "overview 0 0 4 1 hover=w\n", "overview 0 0 4 1 hover=w2\n",
          "overview 0 0 4 1 hover=x2\n", "overview 0 0 4 1 focus=x1\n",
          "overview 0 0 4 1 hover=s5\n", "overview 0 0 4 1 hover=s0\n",
          "overview 0 0 9 1 hover=a\n", "overview 0 0 4 1 hover=w+1\n",
          "overview 0 0 4 1 hover=w1 hover=w1\n", "overview 0 0 4 1 drag=2,5,5\n",
          "overview 0 0 4 1 drag=1,5\n", "overview 0 0 4 1 drag=1,5,5,5\n",
          "overview 0 0 4 1 drag=0,5,5\n", "overview 0 0 4 1 drag=1,x,5\n",
          "overview 0 0 4 1 drag=1,5,5 drag=1,5,5\n", "overview 0 0 4 1 mark=w1\n",
          "overview 0 0 4 1 hover=w1 focus=w1 drag=1,5,5 hover=w1\n"})
    {
        INFO(bad);
        CHECK(!Desktop::ParseSceneFile(frames + bad, &file, &error));
    }
}

// ---------------------------------------------------------------------------------------------
// The view

namespace
{

struct ViewRig
{
    Desktop::Scene scene;
    Desktop::OverviewView view;
    Desktop::NodeId node = 0;
    Overview overview;
    std::vector<Desktop::OverviewEntry> entries;
    std::vector<std::vector<Desktop::OverviewSpaceWindow>> spaces;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    Desktop::Thumbnails thumbnails;
    Wm::Size output{1024, 768};

    ViewRig()
    {
        Setup();
        node = scene.Add(Desktop::Layer::Top);
    }

    void Show(size_t count, Wm::Size size = {1024, 768}, uint32_t workspaces = 4,
              uint32_t current = 1)
    {
        output = size;
        entries.clear();
        for (size_t index = 0; index < count; ++index)
        {
            Desktop::OverviewEntry entry;
            entry.window = static_cast<uint32_t>(10 + index);
            entry.name = "Window " + std::to_string(index);
            entry.app = "terminal";
            entries.push_back(entry);
        }
        spaces.resize(workspaces);
        overview.Close();
        overview.Open();
        overview.SetWindows(Windows(count));
        OverviewConfig config = Config(size, 28, workspaces, current);
        config.add_label_width = Desktop::OverviewAddLabelWidth();
        overview.Configure(config);
        overview.Place(
            Desktop::OverviewSizes(entries, thumbnails, overview.ThumbnailBox()));
        Apply();
    }

    bool Apply()
    {
        const Desktop::OverviewLook look =
            Desktop::MakeOverviewLook(overview, entries, spaces, theme, &thumbnails);
        const Wm::Rectangle panel = overview.Plan().panel;
        return view.Apply(scene, node, panel.x, panel.y, look);
    }

    Graphics::Surface Picture()
    {
        Graphics::Surface target(output.width, output.height);
        scene.SetOutput(output.width, output.height);
        scene.Paint(&target);
        return target;
    }

    // A pixel of the panel's coordinates.
    uint32_t At(const Graphics::Surface& picture, int32_t x, int32_t y) const
    {
        return picture.PixelAt(x, overview.Plan().panel.y + y) & 0xFFFFFF;
    }

    uint32_t Background() const
    {
        return Desktop::Mix(theme.desk, 0xFF000000U, 78) & 0xFFFFFF;
    }
};

bool SameRegion(const Graphics::Surface& a, const Graphics::Surface& b, const Wm::Rectangle& area)
{
    for (int32_t y = area.y; y < area.y + area.height; ++y)
    {
        for (int32_t x = area.x; x < area.x + area.width; ++x)
        {
            if (a.PixelAt(x, y) != b.PixelAt(x, y))
            {
                return false;
            }
        }
    }
    return true;
}

} // namespace

TEST_CASE("the overview's picture: the panel, the minis, Add, the labels and the hint",
          "[overview]")
{
    ViewRig rig;
    rig.spaces.resize(4);
    rig.spaces[0].push_back({{100, 100, 400, 300}, "terminal"});
    rig.Show(3);
    const Graphics::Surface picture = rig.Picture();
    const Wm::OverviewPlan& plan = rig.overview.Plan();
    // The bar's rows are not the overview's, and the panel is `desk` darkened to 78 percent.
    CHECK((picture.PixelAt(500, 10) & 0xFFFFFF) == 0);
    CHECK(rig.At(picture, 5, 300) == rig.Background());
    CHECK(rig.At(picture, 1000, 20) == rig.Background());

    // The current workspace's mini has the accent's border, the others the line's; inside, `desk`.
    const Wm::Rectangle one = plan.columns[0].mini;
    const Wm::Rectangle two = plan.columns[1].mini;
    CHECK(rig.At(picture, one.x + 75, one.y) == (rig.theme.accent & 0xFFFFFF));
    CHECK(rig.At(picture, one.x + 75, one.y + 1) == (rig.theme.accent & 0xFFFFFF));
    CHECK(rig.At(picture, one.x + 75, one.y + 2) != (rig.theme.accent & 0xFFFFFF));
    CHECK(rig.At(picture, two.x + 75, two.y) == (rig.theme.line & 0xFFFFFF));
    CHECK(rig.At(picture, two.x + 75, two.y + 60) == (rig.theme.desk & 0xFFFFFF));
    // The mini's corners are rounded: the panel shows at the corner.
    CHECK(rig.At(picture, two.x, two.y) == rig.Background());

    // The window of workspace 1 is at 150 / 1024 of its place, with a 1 px line, `surface` and a 3
    // px bar in the app's colour, from the mini's padding box (2 px in).
    const Desktop::OverviewLook& look = rig.view.Look();
    REQUIRE(look.minis[0].windows.size() == 1);
    const Graphics::Rectangle window = look.minis[0].windows[0].rectangle;
    CHECK(Tuple(window) == Tuple(Graphics::Rectangle{15, 15, 58, 44}));
    const int32_t left = one.x + 2 + window.x;
    const int32_t top = one.y + 2 + window.y;
    CHECK(rig.At(picture, left + 20, top) == (rig.theme.line & 0xFFFFFF));
    CHECK(rig.At(picture, left + 20, top + 1) ==
          (Desktop::TileForApp("terminal", rig.theme).color & 0xFFFFFF));
    CHECK(rig.At(picture, left + 20, top + 20) == (rig.theme.surface & 0xFFFFFF));
    CHECK(rig.At(picture, left, top + 20) == (rig.theme.line & 0xFFFFFF));
    CHECK(rig.At(picture, two.x + 20, two.y + 20) == (rig.theme.desk & 0xFFFFFF));

    // Add: a mini with a plus in the middle.
    const Wm::Rectangle add = plan.columns[4].mini;
    CHECK(rig.At(picture, add.x + 8, add.y + 8) == (rig.theme.desk & 0xFFFFFF));
    CHECK(rig.At(picture, add.x + add.width / 2, add.y + add.height / 2) !=
          (rig.theme.desk & 0xFFFFFF));

    // Labels are `text` for the current workspace and `muted` for the others, and so is the hint.
    const auto has = [&](const Wm::Rectangle& area, uint32_t color)
    {
        for (int32_t y = area.y; y < area.y + area.height; ++y)
        {
            for (int32_t x = area.x; x < area.x + area.width; ++x)
            {
                if (rig.At(picture, x, y) == (color & 0xFFFFFF))
                {
                    return true;
                }
            }
        }
        return false;
    };
    CHECK(has(plan.columns[0].label, rig.theme.text));
    CHECK(!has(plan.columns[0].label, rig.theme.muted));
    CHECK(has(plan.columns[1].label, rig.theme.muted));
    CHECK(!has(plan.columns[1].label, rig.theme.text));
    CHECK(has(plan.columns[4].label, rig.theme.muted));
    CHECK(has({plan.hint.x, plan.hint.y, plan.hint.width, 16}, rig.theme.muted));
    // The 10 px below the hint's line are empty.
    CHECK(!has({plan.hint.x, plan.hint.y + 16, plan.hint.width, 10}, rig.theme.muted));
}

TEST_CASE("the grid's items: the thumbnail's shadow, its place and the label", "[overview]")
{
    ViewRig rig;
    rig.Show(3);
    const Graphics::Surface picture = rig.Picture();
    const Wm::OverviewItemPlace place = rig.overview.ItemPlace(0);
    // No thumbnail is finished: `desk` with the app's tile, rounded.
    CHECK(rig.At(picture, place.thumbnail.x + 20, place.thumbnail.y + 20) ==
          (rig.theme.desk & 0xFFFFFF));
    CHECK(rig.At(picture, place.thumbnail.x, place.thumbnail.y) != (rig.theme.desk & 0xFFFFFF));
    // The shadow is below the thumbnail: darker than the panel.
    CHECK(rig.At(picture, place.thumbnail.x + place.thumbnail.width / 2,
                 place.thumbnail.y + place.thumbnail.height + 3) != rig.Background());
    // The label's text.
    bool text = false;
    for (int32_t x = place.label.x + 24; x < place.label.x + place.label.width; ++x)
    {
        for (int32_t y = place.label.y; y < place.label.y + place.label.height; ++y)
        {
            text = text || rig.At(picture, x, y) == (rig.theme.text & 0xFFFFFF);
        }
    }
    CHECK(text);
}

TEST_CASE("a hovered or focused item has the accent's border and the x; the x under the pointer "
          "is soft",
          "[overview]")
{
    ViewRig rig;
    rig.Show(3);
    const Graphics::Surface plain = rig.Picture();
    const Wm::Rectangle item = rig.overview.ItemPlace(1).item;
    const Wm::Rectangle close = Wm::OverviewClosePlace(item);
    const auto accent = rig.theme.accent & 0xFFFFFF;
    CHECK(rig.At(plain, item.x + item.width / 2, item.y) != accent);

    rig.overview.SetHover({Wm::OverviewKind::Window, rig.overview.Windows()[1]});
    REQUIRE(rig.Apply());
    const Graphics::Surface hovered = rig.Picture();
    // The thumbnail's shadow is drawn over the border, as the prototype's child over its parent.
    const auto near_accent = [&](uint32_t color)
    {
        for (const int shift : {0, 8, 16})
        {
            if (std::abs(static_cast<int>((color >> shift) & 0xFF) -
                         static_cast<int>((accent >> shift) & 0xFF)) > 24)
            {
                return false;
            }
        }
        return true;
    };
    CHECK(near_accent(rig.At(hovered, item.x + item.width / 2, item.y)));
    CHECK(near_accent(rig.At(hovered, item.x + item.width / 2, item.y + 1)));
    CHECK(!near_accent(rig.At(hovered, item.x + item.width / 2, item.y + 3)));
    CHECK(!near_accent(rig.At(plain, item.x + item.width / 2, item.y)));
    CHECK(rig.At(hovered, close.x + 11, close.y + 11) != rig.At(plain, close.x + 11, close.y + 11));
    // The other items are as they were.
    const Wm::Rectangle other = rig.overview.ItemPlace(0).item;
    CHECK(rig.At(hovered, other.x + other.width / 2, other.y) ==
          rig.At(plain, other.x + other.width / 2, other.y));
    CHECK(rig.At(hovered, close.x + 11, close.y + 3) == (rig.theme.raised & 0xFFFFFF));

    rig.overview.SetHover({Wm::OverviewKind::Close, rig.overview.Windows()[1]});
    REQUIRE(rig.Apply());
    const Graphics::Surface on_close = rig.Picture();
    CHECK(rig.At(on_close, close.x + 11, close.y + 3) != (rig.theme.raised & 0xFFFFFF));

    // The keyboard's is the same picture as the pointer's.
    rig.overview.SetHover({});
    rig.overview.SetFocus({Wm::OverviewKind::Window, rig.overview.Windows()[1]});
    REQUIRE(rig.Apply());
    CHECK(SameRegion(rig.Picture(), hovered, {0, 0, 1024, 768}));
    // Nothing changed, nothing damaged.
    CHECK(!rig.Apply());
}

TEST_CASE("a hovered or keyboard-focused mini shows the x while more than one workspace is left",
          "[overview]")
{
    ViewRig rig;
    rig.Show(3);
    const Wm::Rectangle two = rig.overview.Plan().columns[1].mini;
    const Wm::Rectangle close = Wm::OverviewClosePlace(two);
    const auto inside = [&](const Graphics::Surface& picture)
    { return rig.At(picture, close.x + 3, close.y + close.height / 2); };
    const uint32_t bare = inside(rig.Picture());
    CHECK(bare != (rig.theme.raised & 0xFFFFFF));
    rig.overview.SetHover({Wm::OverviewKind::Space, 2});
    REQUIRE(rig.Apply());
    CHECK(inside(rig.Picture()) == (rig.theme.raised & 0xFFFFFF));
    rig.overview.SetHover({Wm::OverviewKind::Remove, 2});
    REQUIRE(rig.Apply());
    CHECK(inside(rig.Picture()) == (rig.theme.accent_soft & 0xFFFFFF));
    rig.overview.SetHover({});
    rig.overview.SetFocus({Wm::OverviewKind::Space, 2});
    REQUIRE(rig.Apply());
    CHECK(inside(rig.Picture()) == (rig.theme.raised & 0xFFFFFF));
    rig.overview.SetFocus({});
    REQUIRE(rig.Apply());
    CHECK(inside(rig.Picture()) == bare);
}

TEST_CASE("a hovered mini has the muted border, the keyboard's and a drop's the accent's, and a "
          "drop is filled soft",
          "[overview]")
{
    ViewRig rig;
    rig.Show(3);
    const Wm::OverviewPlan& plan = rig.overview.Plan();
    const Wm::Rectangle two = plan.columns[1].mini;
    const Wm::Rectangle three = plan.columns[2].mini;
    // Clear of the dragged thumbnail, which the drop test centres on the mini's corner, and of the
    // x of a mini that is hovered or has the keyboard.
    const auto top = [&](const Graphics::Surface& picture, const Wm::Rectangle& mini)
    { return rig.At(picture, mini.x + 100, mini.y); };
    CHECK(top(rig.Picture(), two) == (rig.theme.line & 0xFFFFFF));
    rig.overview.SetHover({Wm::OverviewKind::Space, 2});
    REQUIRE(rig.Apply());
    CHECK(top(rig.Picture(), two) == (rig.theme.muted & 0xFFFFFF));
    rig.overview.SetHover({});
    rig.overview.SetFocus({Wm::OverviewKind::Space, 3});
    REQUIRE(rig.Apply());
    CHECK(top(rig.Picture(), three) == (rig.theme.accent & 0xFFFFFF));
    rig.overview.SetFocus({});
    const uint32_t desk = rig.At(rig.Picture(), two.x + 140, two.y + 60);
    REQUIRE(rig.overview.BeginDrag(rig.overview.Windows()[0], two.x + 5, two.y + 5));
    REQUIRE(rig.Apply());
    const Graphics::Surface dropped = rig.Picture();
    CHECK(top(dropped, two) == (rig.theme.accent & 0xFFFFFF));
    CHECK(rig.At(dropped, two.x + 140, two.y + 60) != desk);
    rig.overview.EndDrag();
    REQUIRE(rig.Apply());
    CHECK(rig.At(rig.Picture(), two.x + 140, two.y + 60) == desk);
}

TEST_CASE("the dragged thumbnail is drawn at 60 percent and opacity 217 centred on the pointer, "
          "and its own place in the grid is empty",
          "[overview]")
{
    ViewRig rig;
    rig.Show(3);
    const Graphics::Surface before = rig.Picture();
    const Wm::OverviewItemPlace place = rig.overview.ItemPlace(0);
    const int32_t px = 600;
    const int32_t py = 400;
    REQUIRE(rig.overview.BeginDrag(rig.overview.Windows()[0], px, py));
    REQUIRE(rig.Apply());
    const Desktop::OverviewLook& look = rig.view.Look();
    REQUIRE(look.has_ghost);
    const int32_t gw = (place.thumbnail.width * 60 + 50) / 100;
    const int32_t gh = (place.thumbnail.height * 60 + 50) / 100;
    CHECK(Tuple(look.ghost.place) == Tuple(Graphics::Rectangle{px - gw / 2, py - gh / 2, gw, gh}));
    const Graphics::Surface during = rig.Picture();
    // No thumbnail is finished: the app's tile in the middle, over the panel at 217/255.
    const uint32_t tile = look.ghost.tile.color;
    const uint32_t at_ghost = rig.At(during, px - 11, py);
    const auto channel = [](uint32_t color, int shift) { return (color >> shift) & 0xFF; };
    for (const int shift : {0, 8, 16})
    {
        const uint32_t back = channel(rig.Background(), shift);
        const uint32_t front = channel(tile, shift);
        const uint32_t want = (front * 217 + back * (255 - 217) + 127) / 255;
        CHECK(std::abs(static_cast<int>(channel(at_ghost, shift)) - static_cast<int>(want)) <= 3);
    }
    CHECK(at_ghost != (tile & 0xFFFFFF));
    // Outside the ghost the picture is as before, but for the item's emptied place: no thumbnail,
    // no label, the border (none here).
    CHECK(rig.At(during, place.thumbnail.x + 20, place.thumbnail.y + 20) == rig.Background());
    CHECK(rig.At(before, place.thumbnail.x + 20, place.thumbnail.y + 20) !=
          rig.At(during, place.thumbnail.x + 20, place.thumbnail.y + 20));
    const Wm::Rectangle second = rig.overview.ItemPlace(1).item;
    CHECK(rig.At(during, second.x + 40, second.y + 40) == rig.At(before, second.x + 40, second.y + 40));
}

TEST_CASE("an empty workspace says so in the middle of the main area", "[overview]")
{
    ViewRig rig;
    rig.Show(0, {1024, 768}, 4, 3);
    const Graphics::Surface picture = rig.Picture();
    const Wm::OverviewPlan& plan = rig.overview.Plan();
    CHECK(rig.view.Look().empty == "Workspace 3 has no windows");
    bool text = false;
    for (int32_t y = plan.main.y; y < plan.main.y + plan.main.height; ++y)
    {
        for (int32_t x = plan.main.x; x < plan.main.x + plan.main.width; ++x)
        {
            text = text || rig.At(picture, x, y) == (rig.theme.muted & 0xFFFFFF);
        }
    }
    CHECK(text);
    // Workspace 3 is the one marked.
    CHECK(rig.view.Look().minis[2].current);
    CHECK(!rig.view.Look().minis[0].current);
    const Wm::Rectangle mini = plan.columns[2].mini;
    CHECK(rig.At(picture, mini.x + 75, mini.y) == (rig.theme.accent & 0xFFFFFF));
}

TEST_CASE("I14 in pixels: the strip and the hint look the same with any number of windows",
          "[overview]")
{
    struct Case
    {
        Wm::Size output;
        size_t windows;
    };
    for (const Case& test : {Case{{800, 600}, 256}, Case{{800, 600}, 100}, Case{{1024, 768}, 30},
                             Case{{1024, 768}, 12}, Case{{1920, 1080}, 256}, Case{{1920, 1080}, 3}})
    {
        INFO(test.output.width << "x" << test.output.height << ", " << test.windows);
        ViewRig empty;
        empty.Show(0, test.output);
        const Graphics::Surface bare = empty.Picture();
        ViewRig rig;
        rig.Show(test.windows, test.output);
        Graphics::Surface picture = rig.Picture();
        const Wm::OverviewPlan& plan = rig.overview.Plan();
        const Wm::Rectangle strip{0, plan.panel.y, plan.strip.width, plan.strip.height};
        const Wm::Rectangle hint{0, plan.panel.y + plan.hint.y, plan.hint.width,
                                 plan.hint.height};
        CHECK(SameRegion(bare, picture, strip));
        CHECK(SameRegion(bare, picture, hint));
        // Nor above the bar.
        CHECK(SameRegion(bare, picture, {0, 0, test.output.width, plan.panel.y}));
        if (rig.overview.MaximumScroll() > 0)
        {
            rig.overview.SetScroll(rig.overview.MaximumScroll());
            rig.overview.Place(
                Desktop::OverviewSizes(rig.entries, rig.thumbnails, rig.overview.ThumbnailBox()));
            rig.Apply();
            picture = rig.Picture();
            CHECK(SameRegion(bare, picture, strip));
            CHECK(SameRegion(bare, picture, hint));
        }
    }
}

TEST_CASE("the view's node ends with the overview, and a look that is the same changes nothing",
          "[overview]")
{
    ViewRig rig;
    const Graphics::Surface before = rig.Picture();
    rig.Show(2);
    const Graphics::Surface open = rig.Picture();
    CHECK(open.Checksum() != before.Checksum());
    CHECK(!rig.Apply());
    rig.view.Hide(rig.scene, rig.node);
    CHECK(rig.Picture().Checksum() == before.Checksum());
    CHECK(rig.Apply());
    CHECK(rig.Picture().Checksum() == open.Checksum());
    // A different workspace, a different window set or theme looks different.
    rig.Show(2, {1024, 768}, 4, 2);
    CHECK(rig.Picture().Checksum() != open.Checksum());
    rig.Show(2);
    rig.theme = UI::BaseTheme(UI::ThemeId::Dusk);
    CHECK(!rig.Apply());
    rig.theme = UI::BaseTheme(UI::ThemeId::ContrastLight);
    CHECK(rig.Apply());
}

TEST_CASE("the add label's width is the text's, and the sizes fall back to the box without a "
          "thumbnail",
          "[overview]")
{
    Setup();
    CHECK(Desktop::OverviewAddLabelWidth() > 10);
    CHECK(Desktop::OverviewAddLabelWidth() < 60);
    Desktop::Thumbnails thumbnails;
    Desktop::OverviewEntry entry;
    entry.window = 5;
    entry.name = "Notes";
    entry.app = "notes";
    const std::vector<Wm::OverviewItemSize> sizes =
        Desktop::OverviewSizes({entry}, thumbnails, {220, 209});
    REQUIRE(sizes.size() == 1);
    CHECK(sizes[0].thumbnail == Wm::Size{220, 209});
    CHECK(sizes[0].label_width == Desktop::SwitcherLabelWidth("Notes"));
}

TEST_CASE("the overview's strip, hint and grid padding at 200%", "[overview]")
{
    Wm::OverviewConfig config = Config({1920, 1080});
    config.scale = 2000;
    const Wm::OverviewPlan plan = Wm::PlanOverview(config, 3, 0);
    CHECK(plan.mini_height == 169);
    CHECK(plan.strip.height == 28 + 169 + 10 + 32 + 16);
    CHECK(plan.hint.height == 52);
    CHECK(plan.area_width == 1920 - 2 * 32);
    CHECK(Tuple(Wm::OverviewClosePlace({100, 100, 200, 150}, 2000)) ==
          Tuple(Wm::Rectangle{100 + 200 - 4 - 44 + 12, 100 + 4 - 12, 44, 44}));
}

TEST_CASE("a placed overview at 200% keeps its items inside the main area", "[overview]")
{
    Wm::OverviewConfig config = Config({1920, 1080});
    config.scale = 2000;
    Wm::Overview overview;
    overview.Open();
    overview.SetWindows({1, 2, 3});
    overview.Configure(config);
    const Wm::Size box = overview.ThumbnailBox();
    overview.Place(std::vector<Wm::OverviewItemSize>(3, Wm::OverviewItemSize{box, 60}));
    REQUIRE(overview.Placed());
    const Wm::OverviewPlan& plan = overview.Plan();
    for (size_t index = 0; index < 3; ++index)
    {
        const Wm::OverviewItemPlace place = overview.ItemPlace(index);
        CHECK(place.thumbnail.x >= plan.main.x + 32);
        CHECK(place.label.height == 36);
        CHECK(place.item.width == place.thumbnail.width + 2 * (4 + 12));
    }
}
