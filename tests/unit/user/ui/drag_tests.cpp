#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/widget.h"
#include "user/ui/window.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace FeatherOS;

namespace
{

class DragHost final : public UI::OffscreenHost
{
public:
    DragHost() : UI::OffscreenHost({400, 200}) {}

    bool StartDrag(const UI::DragData& data) override
    {
        started.push_back(data.bytes);
        return true;
    }
    void AcceptDrag(uint32_t drag, uint32_t action) override
    {
        accepted.push_back({drag, action});
    }

    std::vector<std::string> started;
    std::vector<std::pair<uint32_t, uint32_t>> accepted;
};

// A source on the left half, a target on the right.
class Board final : public UI::Widget
{
public:
    bool OnPointer(const UI::PointerEvent& event) override
    {
        kinds.push_back(event.kind);
        return true;
    }
    std::optional<UI::DragData> DragContent(UI::Point position) override
    {
        if (position.x >= 200)
        {
            return std::nullopt;
        }
        UI::DragData data;
        data.bytes = "words";
        return data;
    }
    uint32_t OnDragOver(const UI::DragInfo&, UI::Point position) override
    {
        return position.x >= 200 ? Desktop::Wire::DragCopy : 0;
    }
    void OnDragLeave() override
    {
        ++left;
    }
    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        dropped.push_back(data.text);
        return true;
    }

    std::vector<UI::PointerKind> kinds;
    std::vector<std::string> dropped;
    int left = 0;
};

struct Fixture
{
    DragHost host;
    std::unique_ptr<UI::Window> window;
    Board* board = nullptr;

    Fixture()
    {
        UITest::UseSystemFonts();
        window = std::make_unique<UI::Window>(host);
        auto content = std::make_unique<Board>();
        board = content.get();
        window->GetRoot().SetContent(std::move(content));
        window->GetRoot().Layout();
    }

    void Send(UI::HostEventKind kind, UI::Point at, bool pressed = false)
    {
        UI::HostEvent event;
        event.kind = kind;
        event.position = at;
        event.pressed = pressed;
        window->Dispatch(event, 0);
    }

    void Over(uint32_t drag, int32_t x)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::DragOver;
        event.drag = {drag, Desktop::Wire::ClipboardKind::Text, Desktop::Wire::DragCopy, 1, 0};
        event.position = {x, 50};
        window->Dispatch(event, 0);
    }
};

} // namespace

TEST_CASE("ui drag: a held press starts one drag after 4 pixels, and no release follows",
          "[ui][drag]")
{
    Fixture f;
    f.Send(UI::HostEventKind::PointerEnter, {50, 50});
    f.Send(UI::HostEventKind::PointerButton, {50, 50}, true);
    f.Send(UI::HostEventKind::PointerMove, {53, 50});
    CHECK(f.host.started.empty());
    f.Send(UI::HostEventKind::PointerMove, {60, 50});
    f.Send(UI::HostEventKind::PointerMove, {70, 50});
    CHECK(f.host.started == std::vector<std::string>{"words"});
    f.Send(UI::HostEventKind::PointerLeave, {70, 50});
    REQUIRE(!f.board->kinds.empty());
    CHECK(std::count(f.board->kinds.begin(), f.board->kinds.end(), UI::PointerKind::Cancel) == 1);
    CHECK(f.window->GetRoot().Captured() == nullptr);
}

TEST_CASE("ui drag: a target answers only a change and takes the drop", "[ui][drag]")
{
    Fixture f;
    f.Over(7, 100);
    CHECK(f.host.accepted.empty());
    f.Over(7, 250);
    f.Over(7, 260);
    CHECK(f.host.accepted ==
          std::vector<std::pair<uint32_t, uint32_t>>{{7, Desktop::Wire::DragCopy}});
    f.Over(7, 100);
    CHECK(f.board->left == 1);
    CHECK(f.host.accepted.back() == std::pair<uint32_t, uint32_t>{7, 0});

    f.Over(7, 250);
    auto data = std::make_shared<UI::DropData>();
    data->text = "words";
    UI::HostEvent drop;
    drop.kind = UI::HostEventKind::Drop;
    drop.drag = {7, Desktop::Wire::ClipboardKind::Text, Desktop::Wire::DragCopy, 1, 0};
    drop.position = {250, 50};
    drop.drag_action = Desktop::Wire::DragCopy;
    drop.drop = data;
    f.window->Dispatch(drop, 0);
    CHECK(f.board->dropped == std::vector<std::string>{"words"});
    CHECK(f.board->left == 2);
}
