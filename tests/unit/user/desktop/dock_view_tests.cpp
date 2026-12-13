#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/dock_view.h"
#include "user/ui/event.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;

namespace
{

constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyMenu = 127;

class MemorySource final : public Session::FileSource
{
public:
    std::map<std::string, std::string> files;

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        names->clear();
        for (const auto& file : files)
        {
            if (names->size() < limit)
            {
                names->push_back(file.first);
            }
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        const auto found = files.find(name);
        if (found == files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }
};

Session::Registry MakeRegistry(const std::vector<std::string>& ids)
{
    MemorySource source;
    for (const std::string& id : ids)
    {
        source.files[id + ".app"] = "name=App " + id + "\ncommand=/system/" + id + "\n";
    }
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

struct Heard
{
    std::vector<std::string> calls;
    std::vector<UI::Point> menu_at;
};

// Three pinned apps, one running unpinned, a separator between them: items a, b, c, |, d.
struct Fixture
{
    Session::Registry registry = MakeRegistry({"a", "b", "c", "d"});
    ShellMirror mirror;
    DockModel dock;
    Heard heard;
    std::unique_ptr<DockView> owned;
    DockView* view = nullptr;

    Fixture()
    {
        mirror.has_state = true;
        mirror.state.workspace = 1;
        Wire::ShellApp app = {};
        snprintf(app.app_id, sizeof(app.app_id), "d");
        app.flags = Wire::ShellAppLaunched;
        mirror.apps[1] = app;
        dock.SetPinned({"a", "b", "c"});
        dock.Update(mirror, registry, 0);
        dock.SetGeometry(44, DockAvailable(1024));

        DockView::Callbacks callbacks;
        callbacks.click = [this](size_t item) { heard.calls.push_back("click " + std::to_string(item)); };
        callbacks.menu = [this](size_t item, UI::Point at)
        {
            heard.calls.push_back("menu " + std::to_string(item));
            heard.menu_at.push_back(at);
        };
        callbacks.move = [this](int delta) { heard.calls.push_back("move " + std::to_string(delta)); };
        callbacks.enter = [this] { heard.calls.push_back("enter"); };
        callbacks.keyboard_menu = [this] { heard.calls.push_back("keyboard menu"); };
        callbacks.leave = [this] { heard.calls.push_back("leave"); };
        owned = std::make_unique<DockView>(dock, std::move(callbacks));
        view = owned.get();
        Rebuild();
    }

    void Rebuild()
    {
        view->Rebuild();
        const UI::Size size = DockView::BufferSize(dock.Layout());
        view->Arrange({0, 0, size.width, size.height});
    }

    UI::Widget* TileOf(size_t item) const
    {
        for (size_t i = 0; i < view->ChildCount(); ++i)
        {
            const UI::Rectangle bounds = view->ChildAt(i)->Bounds();
            const UI::Rectangle rect = view->ItemRect(item);
            if (bounds.x == rect.x && bounds.width == rect.width)
            {
                return view->ChildAt(i);
            }
        }
        return nullptr;
    }
};

UI::PointerEvent Pointer(UI::PointerKind kind, UI::Point at, UI::Button button = UI::Button::Left)
{
    UI::PointerEvent event;
    event.kind = kind;
    event.position = at;
    event.button = button;
    return event;
}

UI::KeyEvent Key(uint16_t code, uint8_t modifiers = 0,
                 UI::KeyAction action = UI::KeyAction::Press)
{
    UI::KeyEvent event;
    event.code = code;
    event.action = action;
    event.modifiers = modifiers;
    return event;
}

TEST_CASE("dock view: the layer of a hiding dock reserves nothing and takes a strip when hidden",
          "[dock]")
{
    const UI::Size buffer{200, 80};
    for (DockPosition position : {DockPosition::Bottom, DockPosition::Left, DockPosition::Right})
    {
        const size_t edge =
            position == DockPosition::Left ? 0 : (position == DockPosition::Right ? 2 : 3);
        const size_t opposite = (edge + 2) % 4;
        const Wire::SetLayer base = DockView::Placement(44, 1000, position);
        const Wire::SetLayer shown = DockView::AutoHidePlacement(base, buffer, false);
        CHECK(shown.exclusive == 0);
        CHECK(shown.margin[edge] == 0);
        CHECK(shown.inset[edge] == 0);
        CHECK(shown.inset[opposite] == base.inset[opposite]);
        const Wire::SetLayer hidden = DockView::AutoHidePlacement(base, buffer, true);
        const int32_t length = position == DockPosition::Bottom ? buffer.height : buffer.width;
        CHECK(length - hidden.inset[opposite] == DockRevealStrip);
        CHECK(Wire::ValidLayer(hidden));
    }
}

TEST_CASE("dock view: a slide out takes the items past the edge", "[dock]")
{
    Fixture fixture;
    fixture.view->Arrange({0, 0, 300, 80});
    const UI::Rectangle shown = fixture.view->ItemRect(0);
    fixture.view->SlideTo(true, false);
    CHECK(fixture.view->SlidOut());
    CHECK(fixture.view->ItemRect(0).y == shown.y + 56 + DockMargin + 2);
    fixture.view->SlideTo(false, false);
    CHECK(fixture.view->ItemRect(0).y == shown.y);
}

} // namespace

TEST_CASE("dock view: the buffer is the box and its insets, the layer sits at the bottom",
          "[dock]")
{
    Fixture fixture;
    const DockLayout& layout = fixture.dock.Layout();
    const UI::Rectangle box = DockView::BoxOf(layout);
    CHECK(box.x == DockInsetSide);
    CHECK(box.y == DockInsetSide);
    CHECK(box.width == layout.width);
    CHECK(box.height == layout.height);
    const UI::Size buffer = DockView::BufferSize(layout);
    CHECK(buffer.width == layout.width + 2 * DockInsetSide);
    CHECK(buffer.height == layout.height + DockInsetSide + DockInsetBottom);

    const Wire::SetLayer placement = DockView::Placement(44);
    CHECK(placement.layer == Wire::LayerDock);
    CHECK(placement.edges == Wire::EdgeBottom);
    CHECK(placement.margin[3] == DockMargin);
    CHECK(placement.exclusive == static_cast<uint32_t>(44 + DockShadowAllowance));
    CHECK(placement.keyboard == Wire::KeyboardOnDemand);
}

TEST_CASE("dock view: item places are the layout's inside the box; tiles follow the items",
          "[dock]")
{
    Fixture fixture;
    const DockLayout& layout = fixture.dock.Layout();
    REQUIRE(layout.slots.size() == 5);
    for (const DockSlot& slot : layout.slots)
    {
        const UI::Rectangle rect = fixture.view->ItemRect(slot.item);
        CHECK(rect.x == DockInsetSide + slot.rect.x);
        CHECK(rect.y == DockInsetSide + slot.rect.y);
        CHECK(rect.width == slot.rect.width);
        CHECK(rect.height == slot.rect.height);
    }
    CHECK(fixture.view->ItemRect(99).width == 0);

    // One tile per item that is no separator, each with its name as the tip and the label.
    REQUIRE(fixture.view->ChildCount() == 4);
    const std::vector<std::string> names = {"App a", "App b", "App c", "App d"};
    size_t tile = 0;
    for (const DockSlot& slot : layout.slots)
    {
        if (fixture.dock.Items()[slot.item].kind == DockKind::Separator)
        {
            continue;
        }
        const UI::Widget* child = fixture.view->ChildAt(tile);
        CHECK(child->Tip() == names[tile]);
        CHECK(child->Label() == names[tile]);
        // The tile reaches DockLift above its slot, for the hover lift.
        const UI::Rectangle rect = fixture.view->ItemRect(slot.item);
        CHECK(child->Bounds().x == rect.x);
        CHECK(child->Bounds().y == rect.y - DockLift);
        CHECK(child->Bounds().height == rect.height + DockLift);
        ++tile;
    }

    // Fewer pinned items: the next Rebuild has fewer tiles.
    fixture.dock.SetPinned({"a"});
    fixture.dock.Update(fixture.mirror, fixture.registry, 0);
    fixture.dock.SetGeometry(44, DockAvailable(1024));
    fixture.Rebuild();
    CHECK(fixture.view->ChildCount() == 2);
    CHECK(fixture.view->ChildAt(0)->Tip() == "App a");
    CHECK(fixture.view->ChildAt(1)->Tip() == "App d");
}

TEST_CASE("dock view: a left click that ends on the tile clicks its item", "[dock]")
{
    Fixture fixture;
    const size_t item = fixture.dock.Items().size() > 1 ? 1 : 0;
    UI::Widget* tile = fixture.TileOf(item);
    REQUIRE(tile != nullptr);

    CHECK(tile->OnPointer(Pointer(UI::PointerKind::Press, {5, 5})));
    CHECK(fixture.heard.calls.empty());
    CHECK(tile->OnPointer(Pointer(UI::PointerKind::Release, {5, 5})));
    CHECK(fixture.heard.calls == std::vector<std::string>{"click 1"});

    // A release outside the tile is no click; another button is no click either.
    fixture.heard.calls.clear();
    const UI::Rectangle bounds = tile->Bounds();
    tile->OnPointer(Pointer(UI::PointerKind::Press, {5, 5}));
    tile->OnPointer(Pointer(UI::PointerKind::Release, {bounds.width + 3, 5}));
    CHECK_FALSE(tile->OnPointer(Pointer(UI::PointerKind::Press, {5, 5}, UI::Button::Right)));
    CHECK(fixture.heard.calls.empty());
}

TEST_CASE("dock view: the context menu names the item and the point in the view", "[dock]")
{
    Fixture fixture;
    UI::Widget* tile = fixture.TileOf(2);
    REQUIRE(tile != nullptr);
    tile->OnContextMenu({7, 9}, false);
    REQUIRE(fixture.heard.calls == std::vector<std::string>{"menu 2"});
    CHECK(fixture.heard.menu_at.front().x == tile->Bounds().x + 7);
    CHECK(fixture.heard.menu_at.front().y == tile->Bounds().y + 9);
}

TEST_CASE("dock view: keys act only while the keyboard is in the dock", "[dock]")
{
    Fixture fixture;
    CHECK_FALSE(fixture.view->OnKey(Key(KeyRight)));
    CHECK_FALSE(fixture.view->OnKey(Key(UI::KeyEnter)));
    CHECK(fixture.heard.calls.empty());

    REQUIRE(fixture.dock.FocusDock());
    CHECK(fixture.view->OnKey(Key(KeyRight)));
    CHECK(fixture.view->OnKey(Key(KeyLeft)));
    CHECK(fixture.view->OnKey(Key(UI::KeyEnter)));
    CHECK(fixture.view->OnKey(Key(UI::KeyEscape)));
    CHECK(fixture.view->OnKey(Key(KeyMenu)));
    CHECK(fixture.view->OnKey(Key(KeyF10, UI::Mask(UI::Modifier::Shift))));
    CHECK(fixture.heard.calls == std::vector<std::string>{"move 1", "move -1", "enter", "leave",
                                                          "keyboard menu", "keyboard menu"});

    // F10 alone is not the menu key, a release does nothing, and other keys are not taken.
    fixture.heard.calls.clear();
    CHECK_FALSE(fixture.view->OnKey(Key(KeyF10)));
    CHECK_FALSE(fixture.view->OnKey(Key(KeyRight, 0, UI::KeyAction::Release)));
    CHECK_FALSE(fixture.view->OnKey(Key(30)));
    CHECK(fixture.heard.calls.empty());
}

TEST_CASE("dock view: the menu of rows keeps their order, rules and enabled state", "[dock]")
{
    std::vector<DockMenuItem> rows(4);
    rows[0].kind = DockMenuKind::Open;
    rows[0].label = "Open";
    rows[1].kind = DockMenuKind::Separator;
    rows[2].kind = DockMenuKind::Quit;
    rows[2].label = "Quit";
    rows[3].kind = DockMenuKind::DockSettings;
    rows[3].label = "Dock Settings";
    rows[3].enabled = false;

    std::vector<size_t> chosen;
    UI::MenuModel menu = MakeDockMenu(rows, [&chosen](size_t row) { chosen.push_back(row); });
    REQUIRE(menu.Count() == 4);
    CHECK(menu.At(0).text == "Open");
    CHECK(menu.At(1).kind == UI::MenuItem::Kind::Separator);
    CHECK(menu.At(2).text == "Quit");
    CHECK(menu.At(3).text == "Dock Settings");
    CHECK(menu.At(0).enabled);
    CHECK_FALSE(menu.At(3).enabled);

    // The action of a row is its index among all rows, rules counted.
    menu.At(2).action();
    menu.At(0).action();
    CHECK(chosen == std::vector<size_t>{2, 0});
}

TEST_CASE("dock at 200%: the box, the insets and the zone are twice as large", "[dock][scale]")
{
    Fixture fixture;
    const DockLayout one = fixture.dock.Layout();
    fixture.dock.SetGeometry(44, DockAvailable(2048, 2000), 2000);
    const DockLayout& two = fixture.dock.Layout();
    CHECK(two.width == 2 * one.width);
    CHECK(two.height == 2 * one.height);
    CHECK(DockView::BufferSize(two, 2000).width == 2 * DockView::BufferSize(one).width);
    CHECK(DockView::BufferSize(two, 2000).height == 2 * DockView::BufferSize(one).height);
    CHECK(DockView::Placement(44, 2000).exclusive == 2 * DockView::Placement(44).exclusive);
    CHECK(DockView::Placement(44, 2000).margin[3] == 2 * DockView::Placement(44).margin[3]);
}

TEST_CASE("dock view: at a side the buffer, box and layer follow the edge", "[dock]")
{
    Fixture fixture;
    fixture.dock.SetPosition(DockPosition::Left);
    fixture.dock.SetGeometry(44, DockAvailableVertical(768, 28));
    const DockLayout& layout = fixture.dock.Layout();
    CHECK(layout.width == 56);
    CHECK(layout.height == 209);

    const UI::Rectangle left = DockView::BoxOf(layout, 1000, DockPosition::Left);
    CHECK(left.x == DockInsetBottom);
    CHECK(left.y == DockInsetSide);
    const UI::Rectangle right = DockView::BoxOf(layout, 1000, DockPosition::Right);
    CHECK(right.x == DockInsetSide);
    CHECK(right.y == DockInsetSide);
    for (DockPosition position : {DockPosition::Left, DockPosition::Right})
    {
        const UI::Size buffer = DockView::BufferSize(layout, 1000, position);
        CHECK(buffer.width == layout.width + DockInsetSide + DockInsetBottom);
        CHECK(buffer.height == layout.height + 2 * DockInsetSide);
    }

    const Wire::SetLayer at_left = DockView::Placement(44, 1000, DockPosition::Left);
    CHECK(at_left.edges == Wire::EdgeLeft);
    CHECK(at_left.margin[0] == DockMargin);
    CHECK(at_left.inset[0] == DockInsetBottom);
    CHECK(at_left.inset[1] == DockInsetSide);
    CHECK(at_left.inset[2] == DockInsetSide);
    CHECK(at_left.inset[3] == DockInsetSide);
    CHECK(at_left.exclusive == static_cast<uint32_t>(44 + DockShadowAllowance));
    const Wire::SetLayer at_right = DockView::Placement(44, 1000, DockPosition::Right);
    CHECK(at_right.edges == Wire::EdgeRight);
    CHECK(at_right.margin[2] == DockMargin);
    CHECK(at_right.inset[2] == DockInsetBottom);
    CHECK(at_right.inset[0] == DockInsetSide);
    CHECK(at_right.exclusive == at_left.exclusive);
    // A layer with one edge and an exclusive zone is what the wire accepts.
    CHECK(Wire::ValidLayer(at_left));
    CHECK(Wire::ValidLayer(at_right));
}

TEST_CASE("dock view: a side dock moves along the column, with Up and Down", "[dock]")
{
    Fixture fixture;
    fixture.dock.SetPosition(DockPosition::Right);
    fixture.dock.SetGeometry(44, DockAvailableVertical(768, 28));
    fixture.view->Rebuild();
    const UI::Size size = DockView::BufferSize(fixture.dock.Layout(), 1000, DockPosition::Right);
    fixture.view->Arrange({0, 0, size.width, size.height});

    const UI::Rectangle first = fixture.view->ItemRect(0);
    const UI::Rectangle second = fixture.view->ItemRect(1);
    CHECK(first.x == second.x);
    CHECK(second.y == first.y + 44 + DockGap);
    // The tile has its room for the lift on the side away from the edge: on the left of a right dock.
    const UI::Widget* tile = nullptr;
    for (size_t i = 0; i < fixture.view->ChildCount(); ++i)
    {
        if (fixture.view->ChildAt(i)->Bounds().y == first.y)
        {
            tile = fixture.view->ChildAt(i);
        }
    }
    REQUIRE(tile != nullptr);
    CHECK(tile->Bounds().x == first.x - DockLift);
    CHECK(tile->Bounds().width == 44 + DockLift);

    constexpr uint16_t KeyUp = 103;
    constexpr uint16_t KeyDown = 108;
    REQUIRE(fixture.dock.FocusDock());
    CHECK(fixture.view->OnKey(Key(KeyDown)));
    CHECK(fixture.view->OnKey(Key(KeyUp)));
    CHECK_FALSE(fixture.view->OnKey(Key(KeyRight)));
    CHECK_FALSE(fixture.view->OnKey(Key(KeyLeft)));
    CHECK(fixture.heard.calls == std::vector<std::string>{"move 1", "move -1"});

    // At the bottom, Up and Down are not the dock's.
    fixture.dock.SetPosition(DockPosition::Bottom);
    fixture.heard.calls.clear();
    CHECK_FALSE(fixture.view->OnKey(Key(KeyDown)));
    CHECK(fixture.view->OnKey(Key(KeyRight)));
}

TEST_CASE("dock view: customize mode removes by the cross and reorders by a drag", "[dock]")
{
    Fixture fixture;
    std::vector<std::string> heard;
    UI::Point dropped{0, 0};
    DockView::Callbacks callbacks;
    callbacks.click = [&](size_t item) { heard.push_back("click " + std::to_string(item)); };
    callbacks.remove = [&](size_t item) { heard.push_back("remove " + std::to_string(item)); };
    callbacks.drop = [&](size_t item, UI::Point at)
    {
        heard.push_back("drop " + std::to_string(item));
        dropped = at;
    };
    DockView view(fixture.dock, std::move(callbacks));
    view.SetEditing(true);
    view.Rebuild();
    const UI::Size size = DockView::BufferSize(fixture.dock.Layout());
    view.Arrange({0, 0, size.width, size.height});
    const auto tile_of = [&](size_t item) -> UI::Widget*
    {
        for (size_t i = 0; i < view.ChildCount(); ++i)
        {
            if (view.ChildAt(i)->Bounds().x == view.ItemRect(item).x)
            {
                return view.ChildAt(i);
            }
        }
        return nullptr;
    };
    UI::Widget* tile = tile_of(1);
    REQUIRE(tile != nullptr);

    // A plain click launches nothing; the cross, at the icon's top right, removes.
    tile->OnPointer(Pointer(UI::PointerKind::Press, {5, 30}));
    tile->OnPointer(Pointer(UI::PointerKind::Release, {5, 30}));
    CHECK(heard.empty());
    tile->OnPointer(Pointer(UI::PointerKind::Press, {40, 8}));
    tile->OnPointer(Pointer(UI::PointerKind::Release, {40, 8}));
    CHECK(heard == std::vector<std::string>{"remove 1"});

    heard.clear();
    tile->OnPointer(Pointer(UI::PointerKind::Press, {20, 20}));
    tile->OnPointer(Pointer(UI::PointerKind::Move, {80, 20}));
    tile->OnPointer(Pointer(UI::PointerKind::Release, {80, 20}));
    CHECK(heard == std::vector<std::string>{"drop 1"});
    const UI::Rectangle box = DockView::BoxOf(fixture.dock.Layout());
    CHECK(dropped.x == tile->Bounds().x + 80 - box.x);

    // An item that is not pinned (the running one after the separator) takes no part.
    heard.clear();
    UI::Widget* running = tile_of(4);
    REQUIRE(running != nullptr);
    running->OnPointer(Pointer(UI::PointerKind::Press, {20, 20}));
    running->OnPointer(Pointer(UI::PointerKind::Move, {80, 20}));
    running->OnPointer(Pointer(UI::PointerKind::Release, {80, 20}));
    CHECK(heard.empty());

    // Delete removes the focused item.
    fixture.dock.FocusDock();
    view.OnKey(Key(111));
    CHECK(heard.size() == 1);
    CHECK(heard[0].rfind("remove ", 0) == 0);
}

TEST_CASE("dock view: a tile takes files only where the item would use them", "[dock][drag]")
{
    Fixture fixture;
    UI::Widget* tile = fixture.TileOf(0);
    REQUIRE(tile != nullptr);
    UI::DragInfo info;
    info.kind = Wire::ClipboardKind::Files;
    info.actions = Wire::DragCopy | Wire::DragMove;
    info.count = 1;
    // "a" opens no documents.
    CHECK(tile->OnDragOver(info, {1, 1}) == 0);

    fixture.dock.SetTrash(true);
    fixture.dock.Update(fixture.mirror, fixture.registry, 0);
    fixture.Rebuild();
    UI::Widget* trash = fixture.view->ChildAt(fixture.view->ChildCount() - 1);
    CHECK(trash->OnDragOver(info, {1, 1}) == Wire::DragMove);
    info.actions = Wire::DragCopy;
    CHECK(trash->OnDragOver(info, {1, 1}) == 0);
}
