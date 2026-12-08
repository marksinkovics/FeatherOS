#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/compositor/switcher_view.h"
#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/switcher.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace Desktop = FeatherOS::Desktop;
namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Switcher;
using Wm::SwitcherItemSize;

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

std::vector<uint32_t> Windows(uint32_t count)
{
    std::vector<uint32_t> windows;
    for (uint32_t index = 0; index < count; ++index)
    {
        windows.push_back(10 + index);
    }
    return windows;
}

std::vector<SwitcherItemSize> Sizes(size_t count, Wm::Size thumbnail = {180, 112},
                                    int32_t label = 60)
{
    return std::vector<SwitcherItemSize>(count, SwitcherItemSize{thumbnail, label});
}

} // namespace

// ---------------------------------------------------------------------------------------------
// T19: the model

TEST_CASE("the first step of the switcher goes to the second window, the only one when there is "
          "one, and back to the last",
          "[switcher]")
{
    Switcher switcher;
    CHECK(!switcher.IsOpen());
    CHECK(switcher.Selected() == -1);
    CHECK(switcher.SelectedWindow() == 0);
    CHECK(!switcher.Open({}, false, true));
    CHECK(!switcher.IsOpen());

    for (const uint32_t count : {1U, 2U, 3U, 7U, 256U})
    {
        const std::vector<uint32_t> windows = Windows(count);
        REQUIRE(switcher.Open(windows, false, true));
        const int expected = count == 1 ? 0 : 1;
        CHECK(switcher.Selected() == expected);
        CHECK(switcher.SelectedWindow() == windows[static_cast<size_t>(expected)]);
        CHECK(switcher.Windows() == windows);
        REQUIRE(switcher.Open(windows, true, false));
        CHECK(switcher.Selected() == static_cast<int>(count) - 1);
        CHECK(switcher.SelectedWindow() == windows.back());
    }
    // Held only when a held key opened it, and only while it is open.
    REQUIRE(switcher.Open(Windows(3), false, true));
    CHECK(switcher.Held());
    switcher.Close();
    CHECK(!switcher.Held());
    CHECK(!switcher.IsOpen());
    REQUIRE(switcher.Open(Windows(3), false, false));
    CHECK(!switcher.Held());
}

TEST_CASE("the switcher steps on and back and wraps", "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(3), false, true));
    CHECK(switcher.Selected() == 1);
    switcher.Step(false);
    CHECK(switcher.Selected() == 2);
    switcher.Step(false);
    CHECK(switcher.Selected() == 0);
    switcher.Step(false);
    CHECK(switcher.Selected() == 1);
    switcher.Step(true);
    CHECK(switcher.Selected() == 0);
    switcher.Step(true);
    CHECK(switcher.Selected() == 2);
    REQUIRE(switcher.Open(Windows(3), true, true));
    CHECK(switcher.Selected() == 2);
    switcher.Step(true);
    CHECK(switcher.Selected() == 1);
    // One window: every step stays.
    REQUIRE(switcher.Open(Windows(1), false, true));
    switcher.Step(false);
    CHECK(switcher.Selected() == 0);
    switcher.Step(true);
    CHECK(switcher.Selected() == 0);
    // A closed switcher does not step.
    switcher.Close();
    switcher.Step(false);
    CHECK(switcher.Selected() == -1);
    // Select takes an index inside the list only.
    REQUIRE(switcher.Open(Windows(4), false, false));
    CHECK(switcher.Select(3));
    CHECK(switcher.SelectedWindow() == 13);
    CHECK(!switcher.Select(4));
    CHECK(!switcher.Select(-1));
    CHECK(switcher.Selected() == 3);
}

TEST_CASE("a window that goes leaves the list; the selection stays on its window or takes the next",
          "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(5), false, true));
    REQUIRE(switcher.Select(2));
    // Before the selected one: the selection follows its window.
    CHECK(switcher.Remove(10));
    CHECK(switcher.SelectedWindow() == 12);
    CHECK(switcher.Selected() == 1);
    // After it: nothing changes.
    CHECK(switcher.Remove(14));
    CHECK(switcher.SelectedWindow() == 12);
    // The selected one: the next takes its place.
    CHECK(switcher.Remove(12));
    CHECK(switcher.SelectedWindow() == 13);
    CHECK(switcher.Windows() == std::vector<uint32_t>{11, 13});
    // The selected one when it was last: the first.
    CHECK(switcher.Remove(13));
    CHECK(switcher.SelectedWindow() == 11);
    // A window not in the list does nothing.
    CHECK(!switcher.Remove(99));
    CHECK(switcher.IsOpen());
    // The last window closes it.
    CHECK(switcher.Remove(11));
    CHECK(!switcher.IsOpen());
    CHECK(!switcher.Held());
    CHECK(!switcher.Remove(11));
}

TEST_CASE("the switcher's box is the prototype's: padding 12, gap 8, items 120 wide at least, "
          "centred",
          "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(3), false, true));
    CHECK(!switcher.Placed());
    CHECK(switcher.Box().width == 0);
    // Three 180x112 thumbnails: items are 180 + 2 * 10 = 200 wide and 112 + 45 = 157 tall.
    switcher.Place(Sizes(3), {1024, 768});
    REQUIRE(switcher.Placed());
    const Wm::Rectangle box = switcher.Box();
    CHECK(box.width == 12 + 3 * 200 + 2 * 8 + 12 + 2);
    CHECK(box.height == 157 + 24 + 2);
    CHECK(box.x == (1024 - box.width) / 2);
    CHECK(box.y == (768 - box.height) / 2);
    CHECK(switcher.Scroll() == 0);
    CHECK(switcher.MaximumScroll() == 0);
    const Wm::SwitcherItemPlace first = switcher.ItemPlace(0);
    CHECK(first.item.x == 1 + 12);
    CHECK(first.item.y == 1 + 12);
    CHECK(first.item.width == 200);
    CHECK(first.item.height == 157);
    CHECK(switcher.ItemPlace(1).item.x == 1 + 12 + 200 + 8);
    CHECK(switcher.ItemPlace(2).item.x == 1 + 12 + 2 * (200 + 8));
    // The thumbnail fills the item's width inside the border and padding, and sits over the
    // label, 7 px between them, the label's bottom 10 px above the item's.
    CHECK(first.thumbnail.x == first.item.x + 10);
    CHECK(first.thumbnail.width == 180);
    CHECK(first.thumbnail.y == first.item.y + 10);
    CHECK(first.label.height == 18);
    CHECK(first.label.y == first.item.y + first.item.height - 10 - 18);
    CHECK(first.thumbnail.y + first.thumbnail.height + 7 == first.label.y);
    CHECK(first.label.width == 60);
    CHECK(first.label.x == first.item.x + 10 + (180 - 60) / 2);
    CHECK(switcher.ItemPlace(3).item.width == 0);
}

TEST_CASE("items are 120 wide at least, as tall as the tallest, and bottom-aligned", "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(3), false, true));
    const std::vector<SwitcherItemSize> sizes = {
        {{60, 40}, 48}, {{180, 112}, 24}, {{100, 70}, 150}};
    switcher.Place(sizes, {1024, 768});
    // 60 wide thumbnails and a 48 wide label: the minimum; a 150 wide label sets the third.
    CHECK(switcher.ItemPlace(0).item.width == 120);
    CHECK(switcher.ItemPlace(1).item.width == 200);
    CHECK(switcher.ItemPlace(2).item.width == 170);
    for (size_t index = 0; index < 3; ++index)
    {
        const Wm::SwitcherItemPlace place = switcher.ItemPlace(index);
        CHECK(place.item.height == 157);
        CHECK(place.label.y == place.item.y + 157 - 18 - 10);
        CHECK(place.thumbnail.y + place.thumbnail.height + 7 == place.label.y);
        const int32_t inside = place.item.width - 20;
        CHECK(place.thumbnail.x == place.item.x + 10 + (inside - place.thumbnail.width) / 2);
    }
    CHECK(switcher.ItemPlace(0).thumbnail.y > switcher.ItemPlace(1).thumbnail.y);
    // A hit test sees the items, and not the gaps, the padding or the border.
    const Wm::SwitcherItemPlace second = switcher.ItemPlace(1);
    CHECK(switcher.ItemAt(second.item.x + 5, second.item.y + 5) == 1);
    CHECK(switcher.ItemAt(second.item.x - 1, second.item.y + 5) == -1);
    CHECK(switcher.ItemAt(second.item.x + 5, second.item.y - 1) == -1);
    CHECK(switcher.ItemAt(second.item.x + second.item.width, second.item.y + 5) == -1);
    CHECK(switcher.ItemAt(0, 0) == -1);
    CHECK(switcher.ItemAt(-5, 20) == -1);
    CHECK(switcher.ItemAt(switcher.Box().width, 20) == -1);
    const Wm::SwitcherItemPlace first = switcher.ItemPlace(0);
    CHECK(switcher.ItemAt(first.item.x, 2) == -1);
    CHECK(switcher.ItemAt(first.item.x, first.item.y) == 0);
}

TEST_CASE("a box wider than the output less 24 scrolls the selected item into view by the least",
          "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(3), false, true));
    switcher.Place(Sizes(3), {400, 300});
    // 640 wide in 376: the border leaves 374 to show, 266 to scroll.
    CHECK(switcher.Box().width == 376);
    CHECK(switcher.Box().x == 12);
    CHECK(switcher.MaximumScroll() == 640 - 374);
    // The second item (from 220 to 420) shows by the least that moves its right edge in.
    CHECK(switcher.Selected() == 1);
    CHECK(switcher.Scroll() == 420 - 374);
    CHECK(switcher.ItemPlace(1).item.x == 1 + 220 - 46);
    // The last one brings its padding in with it, the first one too.
    switcher.Step(false);
    CHECK(switcher.Scroll() == 266);
    switcher.Step(false);
    CHECK(switcher.Scroll() == 0);
    // An item in view does not scroll; one cut at the left edge moves its left edge to it.
    switcher.SetScroll(100);
    CHECK(switcher.Select(1));
    CHECK(switcher.Scroll() == 100);
    switcher.SetScroll(266);
    CHECK(switcher.Select(1));
    CHECK(switcher.Scroll() == 220);
}

TEST_CASE("the scroll is cut to what the items allow and survives a new layout", "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(3), false, true));
    switcher.Place(Sizes(3), {400, 300});
    switcher.SetScroll(100000);
    CHECK(switcher.Scroll() == 266);
    switcher.SetScroll(-5);
    CHECK(switcher.Scroll() == 0);
    switcher.SetScroll(100);
    CHECK(switcher.Scroll() == 100);
    // A wider output: nothing to scroll.
    switcher.Place(Sizes(3), {1024, 768});
    CHECK(switcher.Scroll() == 0);
    switcher.SetScroll(30);
    CHECK(switcher.Scroll() == 0);
    // Sizes for another number of windows are refused.
    switcher.Place(Sizes(2), {400, 300});
    CHECK(switcher.Box().width == 12 + 3 * 200 + 2 * 8 + 12 + 2);
}

TEST_CASE("256 windows: the box stays in the output, the selection always shows, every step is a "
          "step",
          "[switcher]")
{
    Switcher switcher;
    const std::vector<uint32_t> windows = Windows(256);
    REQUIRE(switcher.Open(windows, false, true));
    switcher.Place(Sizes(256), {1024, 768});
    CHECK(switcher.Box().width == 1024 - 24);
    CHECK(switcher.Box().x == 12);
    const int32_t inner = switcher.Box().width - 2 * Wm::SwitcherBorder;
    for (int step = 0; step < 520; ++step)
    {
        const int before = switcher.Selected();
        const bool back = step % 7 == 3;
        switcher.Step(back);
        const int expected = (before + (back ? -1 : 1) + 256) % 256;
        REQUIRE(switcher.Selected() == expected);
        const Wm::SwitcherItemPlace place = switcher.ItemPlace(static_cast<size_t>(expected));
        REQUIRE(place.item.x >= Wm::SwitcherBorder);
        REQUIRE(place.item.x + place.item.width <= Wm::SwitcherBorder + inner);
        REQUIRE(switcher.Scroll() >= 0);
        REQUIRE(switcher.Scroll() <= switcher.MaximumScroll());
    }
    // Windows go from random places until none is left.
    std::mt19937 random(7);
    std::vector<uint32_t> left = windows;
    while (left.size() > 1)
    {
        const size_t index = random() % left.size();
        const uint32_t selected = switcher.SelectedWindow();
        const bool was_selected = left[index] == selected;
        REQUIRE(switcher.Remove(left[index]));
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(index));
        REQUIRE(switcher.Windows() == left);
        if (!was_selected)
        {
            REQUIRE(switcher.SelectedWindow() == selected);
        }
        else
        {
            REQUIRE(switcher.SelectedWindow() == left[index % left.size()]);
        }
    }
    REQUIRE(switcher.IsOpen());
    REQUIRE(switcher.Remove(left[0]));
    REQUIRE(!switcher.IsOpen());
}

TEST_CASE("an output narrower than the margins and sizes a caller got wrong stay defined",
          "[switcher]")
{
    Switcher switcher;
    REQUIRE(switcher.Open(Windows(2), false, true));
    switcher.Place(Sizes(2), {10, 10});
    CHECK(switcher.Box().width >= 1);
    switcher.Place({{{-5, -5}, -1}, {{1 << 30, 1 << 30}, 1 << 30}}, {1024, 768});
    CHECK(switcher.Box().width > 0);
    CHECK(switcher.Box().height > 0);
    CHECK(switcher.ItemPlace(0).item.width == 120);
}

// ---------------------------------------------------------------------------------------------
// The tile and the scene line

TEST_CASE("a tile is the app's, and the shapes tile of elements for any other", "[switcher]")
{
    Setup();
    const UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    CHECK(Desktop::TileForApp("terminal", theme).glyph ==
          UI::MakeAppTile(UI::AppId::Terminal, theme).glyph);
    CHECK(Desktop::TileForApp("terminal", theme).color ==
          UI::MakeAppTile(UI::AppId::Terminal, theme).color);
    CHECK(Desktop::TileForApp("nothing", theme).glyph ==
          UI::MakeAppTile(UI::AppId::Elements, theme).glyph);
    CHECK(Desktop::TileForApp("", theme).color == UI::MakeAppTile(UI::AppId::Elements, theme).color);
    CHECK(Desktop::TileForApp(nullptr, theme).glyph == UI::GlyphId::Shapes);
}

TEST_CASE("the scene file's switcher line is read and written, and what is wrong with one is "
          "refused",
          "[switcher]")
{
    const std::string frames =
        "frame 1 0,0,100,100 none 1 - a A\nframe 2 0,0,100,100 none 1 minimized a B\n"
        "frame 4 0,0,100,100 none 2 - a C\n";
    Desktop::SceneFile file;
    std::string error;
    REQUIRE(Desktop::ParseSceneFile(frames + "switcher 1 40 4,2,1\n", &file, &error));
    REQUIRE(file.has_switcher);
    CHECK(file.switcher.selected == 1);
    CHECK(file.switcher.scroll == 40);
    CHECK(file.switcher.windows == std::vector<uint32_t>{4, 2, 1});
    const std::string again = Desktop::FormatSceneFile(file);
    CHECK(again.find("switcher 1 40 4,2,1\n") != std::string::npos);
    Desktop::SceneFile reread;
    REQUIRE(Desktop::ParseSceneFile(again, &reread, &error));
    CHECK(Desktop::FormatSceneFile(reread) == again);
    CHECK(Desktop::ParseSceneFile(frames, &file, &error));
    CHECK(!file.has_switcher);

    for (const char* bad : {"switcher 3 0 1,2,4\n", "switcher 0 0 1,1\n", "switcher 0 0\n",
                            "switcher -1 0 1\n", "switcher 0 -2 1\n", "switcher 0 0 1,x\n",
                            "switcher 0 0 \n", "switcher 0 0 9\n", "switcher 0 0 0\n",
                            "switcher 0 0 1\nswitcher 0 0 1\n", "switcher 0 0 1 1\n"})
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
    Desktop::SwitcherView view;
    Desktop::NodeId node = 0;
    Switcher switcher;
    std::vector<Desktop::SwitcherEntry> entries;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    Desktop::Thumbnails thumbnails;

    ViewRig()
    {
        Setup();
        scene.SetOutput(1024, 768);
        node = scene.Add(Desktop::Layer::Top);
    }

    void Show(uint32_t count, int selected)
    {
        entries.clear();
        for (uint32_t index = 0; index < count; ++index)
        {
            Desktop::SwitcherEntry entry;
            entry.window = 10 + index;
            entry.name = "Window " + std::to_string(index);
            entry.app = "terminal";
            entries.push_back(entry);
        }
        REQUIRE(switcher.Open(Windows(count), false, true));
        switcher.Select(selected);
        switcher.Place(Desktop::SwitcherSizes(entries, thumbnails), {1024, 768});
        Apply();
    }

    bool Apply()
    {
        const Desktop::SwitcherLook look =
            Desktop::MakeSwitcherLook(switcher, entries, theme, &thumbnails);
        const Wm::Rectangle box = switcher.Box();
        return view.Apply(scene, node, box.x, box.y, look);
    }

    Graphics::Surface Picture()
    {
        Graphics::Surface target(1024, 768);
        scene.SetOutput(1024, 768);
        scene.Paint(&target);
        return target;
    }

    uint32_t At(const Graphics::Surface& picture, int32_t x, int32_t y)
    {
        const Wm::Rectangle box = switcher.Box();
        return picture.PixelAt(box.x + x, box.y + y) & 0xFFFFFF;
    }
};

} // namespace

TEST_CASE("the switcher's picture: the box, the selected item and an item's parts", "[switcher]")
{
    ViewRig rig;
    rig.Show(3, 1);
    const Graphics::Surface picture = rig.Picture();
    const Wm::Rectangle box = rig.switcher.Box();
    // The border and the box, and nothing but them beyond the shadow.
    CHECK(rig.At(picture, box.width / 2, 0) == (rig.theme.line & 0xFFFFFF));
    CHECK(rig.At(picture, box.width / 2, 3) == (rig.theme.raised & 0xFFFFFF));
    CHECK((picture.PixelAt(box.x - 60, box.y - 60) & 0xFFFFFF) == 0);
    // The selected item has the accent's border.
    const Wm::SwitcherItemPlace selected = rig.switcher.ItemPlace(1);
    const int32_t middle = selected.item.x + selected.item.width / 2;
    CHECK(rig.At(picture, middle, selected.item.y) == (rig.theme.accent & 0xFFFFFF));
    CHECK(rig.At(picture, middle, selected.item.y + 1) == (rig.theme.accent & 0xFFFFFF));
    CHECK(rig.At(picture, middle, selected.item.y + 2) != (rig.theme.accent & 0xFFFFFF));
    const Wm::SwitcherItemPlace other = rig.switcher.ItemPlace(0);
    CHECK(rig.At(picture, other.item.x + other.item.width / 2, other.item.y) ==
          (rig.theme.raised & 0xFFFFFF));
    // No thumbnail is drawn yet: the desk shows in its place, with the tile of the app on it.
    CHECK(rig.At(picture, other.thumbnail.x + 20, other.thumbnail.y + 20) ==
          (rig.theme.desk & 0xFFFFFF));
    CHECK(rig.At(picture, other.thumbnail.x + other.thumbnail.width / 2,
                 other.thumbnail.y + other.thumbnail.height / 2) !=
          (rig.theme.desk & 0xFFFFFF));
    // The thumbnail's corners are rounded.
    CHECK(rig.At(picture, other.thumbnail.x, other.thumbnail.y) == (rig.theme.raised & 0xFFFFFF));
    CHECK(rig.At(picture, other.thumbnail.x + 4, other.thumbnail.y + 4) ==
          (rig.theme.desk & 0xFFFFFF));
    // The label's text is in `text`: some pixel of its row is.
    bool text = false;
    for (int32_t x = other.label.x + 24; x < other.label.x + other.label.width; ++x)
    {
        for (int32_t y = other.label.y; y < other.label.y + other.label.height; ++y)
        {
            text = text || rig.At(picture, x, y) == (rig.theme.text & 0xFFFFFF);
        }
    }
    CHECK(text);
}

TEST_CASE("the view's node ends with the switcher: nothing of the box, its shadow or its layer is "
          "left",
          "[switcher]")
{
    ViewRig rig;
    const Graphics::Surface before = rig.Picture();
    rig.Show(2, 1);
    const Graphics::Surface open = rig.Picture();
    CHECK(open.Checksum() != before.Checksum());
    // The shadow reaches below the box.
    const Wm::Rectangle box = rig.switcher.Box();
    CHECK((open.PixelAt(box.x + box.width / 2, box.y + box.height + 6) & 0xFFFFFF) !=
          (rig.theme.desk & 0xFFFFFF));
    rig.view.Hide(rig.scene, rig.node);
    CHECK(rig.Picture().Checksum() == before.Checksum());
    // The same look again shows it as it was, and a different one differs.
    CHECK(rig.Apply());
    CHECK(rig.Picture().Checksum() == open.Checksum());
    CHECK(!rig.Apply());
    rig.switcher.Step(false);
    CHECK(rig.Apply());
    CHECK(rig.Picture().Checksum() != open.Checksum());
}

TEST_CASE("a finished thumbnail is drawn at its place, rounded, and half faded when minimized",
          "[switcher]")
{
    ViewRig rig;
    // A window's thumbnail as the desk makes it: the title strip and the flat content.
    Graphics::Surface buffer(300, 200);
    buffer.Fill(0x30A050);
    const Desktop::NodeId content = rig.scene.Add(Desktop::Layer::Normal);
    rig.scene.SetSource(content, &buffer);
    Desktop::FrameLook look;
    look.theme = rig.theme;
    look.style = Desktop::StyleOf(look.theme, Wm::ButtonLayout::Left);
    look.frame = {302, 234};
    look.buffer = {300, 200};
    look.title = "Green";
    const Wm::Rectangle area = Wm::ContentRect(look.frame, look.style);
    rig.scene.SetSourceOffset(content, 0, 0, area.width, area.height);
    Desktop::ThumbnailSpec spec;
    spec.window = 10;
    spec.content = content;
    spec.look = look;
    spec.box = {180, 112};
    rig.thumbnails.Set({spec});
    rig.thumbnails.Touch(10, {300, 200});
    for (int64_t now = 1000; rig.thumbnails.Pending() && now < 100000; now += 200)
    {
        rig.thumbnails.Advance(rig.scene, now);
    }
    const Graphics::Surface* finished = rig.thumbnails.Finished(10);
    REQUIRE(finished != nullptr);
    rig.Show(2, 1);
    Graphics::Surface picture = rig.Picture();
    const Wm::SwitcherItemPlace place = rig.switcher.ItemPlace(0);
    CHECK(place.thumbnail.width == finished->Width());
    CHECK(place.thumbnail.height == finished->Height());
    const int32_t cx = place.thumbnail.width / 2;
    const int32_t cy = place.thumbnail.height * 3 / 4;
    CHECK(rig.At(picture, place.thumbnail.x + cx, place.thumbnail.y + cy) ==
          (finished->PixelAt(cx, cy) & 0xFFFFFF));
    CHECK(rig.At(picture, place.thumbnail.x + cx, place.thumbnail.y + cy) == 0x30A050);
    // The corners are cut: the first pixel is the item's background, as the padding's is.
    CHECK(rig.At(picture, place.thumbnail.x, place.thumbnail.y) ==
          rig.At(picture, place.thumbnail.x - 1, place.thumbnail.y + 20));
    CHECK(rig.At(picture, place.thumbnail.x, place.thumbnail.y) !=
          (finished->PixelAt(0, 0) & 0xFFFFFF));
    CHECK(rig.At(picture, place.thumbnail.x + 5, place.thumbnail.y + 5) ==
          (finished->PixelAt(5, 5) & 0xFFFFFF));
    // Minimized: half way between the picture and what is behind it.
    rig.entries[0].minimized = true;
    CHECK(rig.Apply());
    picture = rig.Picture();
    const uint32_t faded = rig.At(picture, place.thumbnail.x + cx, place.thumbnail.y + cy);
    const uint32_t behind = rig.theme.raised & 0xFFFFFF;
    CHECK(faded != 0x30A050);
    for (const int shift : {0, 8, 16})
    {
        const int low = static_cast<int>((behind >> shift) & 0xFF);
        const int high = static_cast<int>((0x30A050U >> shift) & 0xFF);
        const int got = static_cast<int>((faded >> shift) & 0xFF);
        CHECK(std::abs(got - (low + high) / 2) <= 2);
    }
}

TEST_CASE("a label is the tile and the name, at most 180 wide, and a long name ends in an ellipsis",
          "[switcher]")
{
    Setup();
    CHECK(Desktop::SwitcherLabelWidth("") == 18);
    const int32_t short_width = Desktop::SwitcherLabelWidth("Notes");
    CHECK(short_width > 24);
    CHECK(short_width < 180);
    CHECK(Desktop::SwitcherLabelWidth(std::string(200, 'W')) == 180);

    ViewRig rig;
    rig.Show(1, 0);
    rig.entries[0].name = std::string(100, 'W');
    rig.switcher.Place(Desktop::SwitcherSizes(rig.entries, rig.thumbnails), {1024, 768});
    rig.Apply();
    const Wm::SwitcherItemPlace place = rig.switcher.ItemPlace(0);
    CHECK(place.label.width == 180);
    const Graphics::Surface picture = rig.Picture();
    // Nothing of the name is drawn beyond the label.
    const int32_t right = place.label.x + place.label.width;
    for (int32_t y = place.label.y; y < place.label.y + place.label.height; ++y)
    {
        for (int32_t x = right; x < right + 10; ++x)
        {
            CHECK(rig.At(picture, x, y) != (rig.theme.text & 0xFFFFFF));
        }
    }
}

TEST_CASE("the switcher's box and padding at 200%", "[switcher]")
{
    const Wm::Size output{1920, 1080};
    const std::vector<SwitcherItemSize> sizes(3, SwitcherItemSize{{440, 280}, 80});
    Switcher one;
    Switcher two;
    two.SetScale(2000);
    REQUIRE(two.Scale() == 2000);
    for (Switcher* model : {&one, &two})
    {
        REQUIRE(model->Open({1, 2, 3}, false, false));
        model->Place(sizes, output);
        REQUIRE(model->Placed());
    }
    const Wm::Rectangle box_one = one.Box();
    const Wm::Rectangle box_two = two.Box();
    CHECK(box_two.width > box_one.width);
    CHECK(box_two.height > box_one.height);
    CHECK(box_two.x >= 0);
    CHECK(box_two.x + box_two.width <= output.width);
}
