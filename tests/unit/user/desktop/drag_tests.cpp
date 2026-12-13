#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/drag.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/file_list.h"

#include <cstring>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;

namespace
{

constexpr uint32_t Left = 0x110;
constexpr uint32_t Source = 7;
constexpr uint32_t Other = 8;
constexpr SurfaceId Window = 1;
constexpr SurfaceId Target = 2;
constexpr SurfaceId Second = 3;
constexpr uint32_t Text = static_cast<uint32_t>(W::ClipboardKind::Text);
constexpr uint32_t Files = static_cast<uint32_t>(W::ClipboardKind::Files);
constexpr uint32_t Id = 40;

uint32_t ClientOf(SurfaceId surface)
{
    return surface == Window ? Source : Other;
}

class FakeHost final : public DragHost
{
public:
    std::vector<std::string> log;
    bool grab = true;
    std::string content;
    DragOffer offered = {};
    std::vector<DragReason> ends;
    std::vector<uint32_t> end_actions;
    std::vector<SurfaceId> drops;
    bool drop_restricted = false;

    std::vector<std::string> Take()
    {
        std::vector<std::string> taken;
        taken.swap(log);
        return taken;
    }

    bool DragGrab(SurfaceId surface, uint32_t button) override
    {
        log.push_back("grab " + std::to_string(surface) + " " + std::to_string(button));
        return grab;
    }
    void DragEnter(SurfaceId surface, const DragOffer& offer, int32_t x, int32_t y) override
    {
        offered = offer;
        log.push_back("enter " + std::to_string(surface) + " " + std::to_string(x) + "," +
                      std::to_string(y));
    }
    void DragMotion(SurfaceId surface, uint32_t, int32_t x, int32_t y, uint32_t) override
    {
        log.push_back("motion " + std::to_string(surface) + " " + std::to_string(x) + "," +
                      std::to_string(y));
    }
    void DragLeave(SurfaceId surface, uint32_t) override
    {
        log.push_back("leave " + std::to_string(surface));
    }
    void DragDrop(SurfaceId surface, const DragOffer& offer, uint32_t action, int32_t, int32_t,
                  uint32_t, bool source_restricted, const std::string& bytes) override
    {
        offered = offer;
        content = bytes;
        drops.push_back(surface);
        drop_restricted = source_restricted;
        log.push_back("drop " + std::to_string(surface) + " " + std::to_string(action));
    }
    void DragRaise(SurfaceId surface) override
    {
        log.push_back("raise " + std::to_string(surface));
    }
    void DragEnd(uint32_t client, uint32_t id, uint32_t action, DragReason reason) override
    {
        ends.push_back(reason);
        end_actions.push_back(action);
        log.push_back("end " + std::to_string(client) + " " + std::to_string(id) + " " +
                      std::to_string(action));
    }
};

using Log = std::vector<std::string>;

W::ClipboardSet Chunk(std::string_view bytes, uint32_t kind = Text,
                      uint32_t flags = W::ClipboardFirst | W::ClipboardLast, uint32_t id = Id)
{
    W::ClipboardSet chunk = {};
    chunk.serial = id;
    chunk.flags = flags | W::ClipboardDrag | (kind << W::ClipboardKindShift);
    chunk.length = static_cast<uint32_t>(bytes.size());
    std::memcpy(chunk.text, bytes.data(), bytes.size());
    return chunk;
}

constexpr DragGate Open = {Window, true, false, false};

struct Fixture
{
    FakeHost host;
    Drag drag{&host};

    void Start(uint32_t kind = Text, const DragGate& gate = Open, int64_t now = 0)
    {
        drag.Start(Source, {Id, kind, W::DragActions, Left}, gate, now);
    }
    void Dragging()
    {
        Start();
        drag.Content(Source, Chunk("hello"), 1);
        REQUIRE(drag.State() == DragState::Dragging);
        host.Take();
    }
    void Over(SurfaceId surface, int32_t x = 5, int32_t y = 6, int64_t now = 10)
    {
        drag.Over(surface, ClientOf(surface), x, y, 0, now);
    }
    void Accept(SurfaceId surface, uint32_t action = W::DragCopy)
    {
        drag.Accept(ClientOf(surface), surface, {host.offered.drag, action});
    }
    void Release(SurfaceId surface, int64_t now = 20)
    {
        drag.Release(Left, surface, 5, 6, 0, now);
    }
    // Ended with nothing dropped, for this reason.
    void Ended(DragReason reason)
    {
        CHECK(drag.State() == DragState::Cancelled);
        CHECK(host.ends == std::vector<DragReason>{reason});
        CHECK(host.end_actions == std::vector<uint32_t>{0});
        CHECK(host.drops.empty());
        CHECK(drag.Label().empty());
        CHECK(drag.Deadline() == -1);
    }
};

} // namespace

TEST_CASE("drag: content, grab, enter, accept and drop", "[drag]")
{
    Fixture f;
    f.Start();
    CHECK(f.drag.State() == DragState::Collecting);
    CHECK(f.drag.Deadline() == W::ClipboardSetMs);
    f.drag.Content(Source, Chunk("hel", Text, W::ClipboardFirst), 1);
    f.Over(Target);
    CHECK(f.host.Take().empty());
    f.drag.Content(Source, Chunk("lo", Text, W::ClipboardLast), 2);
    CHECK(f.host.Take() == Log{"grab 1 272"});
    CHECK(f.drag.State() == DragState::Dragging);

    f.Over(Target);
    f.Over(Target);
    f.Over(Target, 7, 8);
    CHECK(f.host.Take() == Log{"enter 2 5,6", "motion 2 7,8"});
    CHECK(f.host.offered.count == 1);
    CHECK(f.host.offered.kind == Text);
    f.Accept(Target);
    CHECK(f.drag.Accepted() == W::DragCopy);
    f.Release(Target);
    CHECK(f.host.Take() == Log{"drop 2 1", "end 7 40 1"});
    CHECK(f.host.content == "hello");
    CHECK_FALSE(f.host.drop_restricted);
    CHECK(f.drag.State() == DragState::Dropped);
    CHECK(f.drag.Label().empty());

    f.drag.Cancel(DragReason::Escape);
    f.Release(Target);
    f.drag.ClientGone(Source);
    f.Over(Target);
    CHECK(f.host.Take().empty());
}

TEST_CASE("drag: a files drag counts its items and says when its source is restricted", "[drag]")
{
    const std::string list = "1:2 /a\n1:3 /b\n";
    Fixture f;
    f.Start(Files);
    f.drag.Content(Source, Chunk(list, Files), 1);
    f.Over(Target);
    CHECK(f.host.offered.count == 2);
    f.Accept(Target, W::DragMove);
    f.Release(Target);
    CHECK(f.host.content == list);
    CHECK(f.host.end_actions == std::vector<uint32_t>{W::DragMove});

    Fixture restricted;
    restricted.Start(Text, {Window, true, false, true});
    restricted.drag.Content(Source, Chunk("x"), 1);
    restricted.Over(Target);
    restricted.Accept(Target);
    restricted.Release(Target);
    CHECK(restricted.host.drop_restricted);
}

TEST_CASE("drag: refused starts answer an end and leave the running drag alone", "[drag]")
{
    for (const DragGate& gate : {DragGate{0, true, false, false}, DragGate{Window, false, false, false},
                                 DragGate{Window, true, true, false}})
    {
        Fixture f;
        f.Start(Text, gate);
        CHECK(f.host.Take() == Log{"end 7 40 0"});
        CHECK(f.host.ends == std::vector<DragReason>{DragReason::Refused});
        CHECK(f.drag.State() == DragState::Idle);
        f.drag.Content(Source, Chunk("x"), 1);
        CHECK(f.host.Take().empty());
    }
    // R2.
    Fixture files;
    files.Start(Files, {Window, true, false, true});
    CHECK(files.host.ends == std::vector<DragReason>{DragReason::Refused});

    Fixture busy;
    busy.Dragging();
    busy.drag.Start(Other, {9, Text, W::DragCopy, Left}, {Target, true, false, false}, 5);
    CHECK(busy.host.Take() == Log{"end 8 9 0"});
    CHECK(busy.drag.State() == DragState::Dragging);
}

TEST_CASE("drag: the content has to arrive whole, valid, in time and before the release",
          "[drag]")
{
    Fixture early;
    early.Start();
    early.Release(Window);
    early.Ended(DragReason::ReleasedEarly);
    early.drag.Content(Source, Chunk("x"), 1);
    CHECK(early.drag.State() == DragState::Cancelled);

    Fixture late;
    late.Start();
    late.drag.Tick(W::ClipboardSetMs - 1);
    CHECK(late.drag.State() == DragState::Collecting);
    late.drag.Tick(W::ClipboardSetMs);
    late.Ended(DragReason::Timeout);

    Fixture slow;
    slow.Start();
    slow.drag.Content(Source, Chunk("x"), W::ClipboardSetMs);
    slow.Ended(DragReason::Timeout);

    for (const W::ClipboardSet& chunk :
         {Chunk("x", Files), Chunk(""), Chunk("\xFF"), Chunk("x", Text, W::ClipboardLast),
          Chunk(std::string_view("a\0b", 3))})
    {
        Fixture f;
        f.Start();
        f.drag.Content(Source, chunk, 1);
        f.Ended(DragReason::BadContent);
    }
    Fixture list;
    list.Start(Files);
    list.drag.Content(Source, Chunk("not a list", Files), 1);
    list.Ended(DragReason::BadContent);

    Fixture large;
    large.Start();
    const std::string full(W::ClipboardChunkLength, 'a');
    large.drag.Content(Source, Chunk(full, Text, W::ClipboardFirst), 1);
    for (uint32_t index = 0; index < W::MaxClipboardBytes / W::ClipboardChunkLength; ++index)
    {
        large.drag.Content(Source, Chunk(full, Text, 0), 1);
    }
    large.Ended(DragReason::BadContent);

    // Another client, or another drag of the source, is not this drag's content.
    Fixture strangers;
    strangers.Start();
    strangers.drag.Content(Other, Chunk("x"), 1);
    strangers.drag.Content(Source, Chunk("x", Text, W::ClipboardFirst | W::ClipboardLast, Id + 1),
                           1);
    CHECK(strangers.drag.State() == DragState::Collecting);

    Fixture ungrabbed;
    ungrabbed.host.grab = false;
    ungrabbed.Start();
    ungrabbed.drag.Content(Source, Chunk("x"), 1);
    ungrabbed.Ended(DragReason::NotGrabbed);
}

TEST_CASE("drag R4: the content goes only to the accepting surface under the pointer", "[drag]")
{
    Fixture none;
    none.Dragging();
    none.Over(Target);
    none.Release(Target);
    none.Ended(DragReason::NotAccepted);

    Fixture stale;
    stale.Dragging();
    stale.Over(Target);
    stale.Accept(Target);
    stale.Over(Second);
    stale.Over(Target);
    CHECK(stale.drag.Accepted() == 0);
    stale.Release(Target);
    stale.Ended(DragReason::NotAccepted);

    Fixture elsewhere;
    elsewhere.Dragging();
    elsewhere.Over(Target);
    elsewhere.Accept(Target);
    elsewhere.Release(0);
    elsewhere.Ended(DragReason::NotAccepted);

    Fixture wrong;
    wrong.Dragging();
    wrong.Over(Target);
    wrong.drag.Accept(Other, Second, {wrong.host.offered.drag, W::DragCopy});
    wrong.drag.Accept(Source, Target, {wrong.host.offered.drag, W::DragCopy});
    wrong.drag.Accept(Other, Target, {wrong.host.offered.drag + 1, W::DragCopy});
    CHECK(wrong.drag.Accepted() == 0);
    wrong.Accept(Target);
    wrong.Accept(Target, 0);
    CHECK(wrong.drag.Accepted() == 0);

    // An action that was not offered.
    Fixture copy;
    copy.drag.Start(Source, {Id, Text, W::DragCopy, Left}, Open, 0);
    copy.drag.Content(Source, Chunk("x"), 1);
    copy.Over(Target);
    copy.Accept(Target, W::DragMove);
    CHECK(copy.drag.Accepted() == 0);
}

TEST_CASE("drag R5: every other end cancels, and another button is ignored", "[drag]")
{
    for (const DragReason reason : {DragReason::Escape, DragReason::Closed, DragReason::Hidden,
                                    DragReason::LostInput})
    {
        Fixture f;
        f.Dragging();
        f.Over(Target);
        f.Accept(Target);
        f.host.Take();
        f.drag.Cancel(reason);
        CHECK(f.host.Take() == Log{"leave 2", "end 7 40 0"});
        f.Ended(reason);
        f.Release(Target);
        CHECK(f.host.Take().empty());

        Fixture collecting;
        collecting.Start();
        collecting.drag.Cancel(reason);
        collecting.Ended(reason);
    }

    Fixture button;
    button.Dragging();
    button.drag.Release(Left + 1, Target, 0, 0, 0, 5);
    CHECK(button.drag.State() == DragState::Dragging);

    Fixture by_source;
    by_source.Dragging();
    by_source.drag.CancelBySource(Other, Id);
    by_source.drag.CancelBySource(Source, Id + 1);
    CHECK(by_source.drag.State() == DragState::Dragging);
    by_source.drag.CancelBySource(Source, Id);
    by_source.Ended(DragReason::SourceCancel);
}

TEST_CASE("drag: a source or a target that goes", "[drag]")
{
    Fixture window;
    window.Dragging();
    window.drag.SurfaceRemoved(Window);
    window.Ended(DragReason::SourceGone);

    Fixture client;
    client.Start();
    client.drag.ClientGone(Source);
    client.Ended(DragReason::SourceGone);

    // Over itself: a surface that went is told nothing.
    Fixture self;
    self.Dragging();
    self.Over(Window);
    self.host.Take();
    self.drag.SurfaceRemoved(Window);
    CHECK(self.host.Take() == Log{"end 7 40 0"});

    Fixture hovered;
    hovered.Dragging();
    hovered.Over(Target);
    hovered.host.Take();
    hovered.drag.SurfaceRemoved(Target);
    hovered.drag.SurfaceRemoved(Second);
    CHECK(hovered.host.Take().empty());
    CHECK(hovered.drag.State() == DragState::Dragging);

    for (const bool whole_client : {false, true})
    {
        Fixture accepted;
        accepted.Dragging();
        accepted.Over(Target);
        accepted.Accept(Target);
        accepted.host.Take();
        if (whole_client)
        {
            accepted.drag.ClientGone(Other);
        }
        else
        {
            accepted.drag.SurfaceRemoved(Target);
        }
        CHECK(accepted.host.Take() == Log{"end 7 40 0"});
        accepted.Ended(DragReason::TargetGone);
    }
}

TEST_CASE("drag: a surface hovered for 700 ms is raised once", "[drag]")
{
    Fixture f;
    f.Dragging();
    CHECK(f.drag.Deadline() == -1);
    f.Over(Target, 5, 6, 100);
    CHECK(f.drag.Deadline() == 100 + DragRaiseMs);
    f.Over(Target, 9, 9, 500);
    f.drag.Tick(100 + DragRaiseMs - 1);
    f.host.Take();
    f.drag.Tick(100 + DragRaiseMs);
    f.drag.Tick(5000);
    CHECK(f.host.Take() == Log{"raise 2"});
    CHECK(f.drag.Deadline() == -1);
    f.Over(Second, 1, 1, 6000);
    f.Over(0, 1, 1, 6001);
    f.host.Take();
    f.drag.Tick(9000);
    CHECK(f.host.Take().empty());
}

TEST_CASE("drag: random sequences keep R4, R5 and one end a start", "[drag]")
{
    std::mt19937 random(45);
    for (uint32_t run = 0; run < 2000; ++run)
    {
        Fixture f;
        int64_t now = 0;
        bool held = false;
        SurfaceId under = 0;
        SurfaceId accepted = 0;
        size_t starts = 0;
        for (uint32_t step = 0; step < 60; ++step)
        {
            const SurfaceId surface = random() % 4;
            const size_t drops = f.host.drops.size();
            now += random() % 200;
            switch (random() % 12)
            {
            case 0:
                held = held || !f.drag.Active();
                ++starts;
                f.Start(Text, {held ? Window : 0, true, false, false}, now);
                break;
            case 1:
                f.drag.Content(Source, Chunk("x"), now);
                break;
            case 2:
            case 3:
                f.Over(surface, 5, 6, now);
                if (surface != under)
                {
                    under = surface;
                    accepted = 0;
                }
                break;
            case 4:
            case 5:
                if (f.drag.State() == DragState::Dragging && surface != 0)
                {
                    f.Accept(surface);
                    accepted = surface == under ? surface : accepted;
                }
                break;
            case 6:
                f.drag.Release(Left, surface, 5, 6, 0, now);
                held = false;
                if (f.host.drops.size() > drops)
                {
                    CHECK(surface == under);
                    CHECK(surface == accepted);
                    CHECK(f.host.drops.back() == surface);
                }
                break;
            case 7:
                f.drag.SurfaceRemoved(surface);
                if (surface == under)
                {
                    under = 0;
                    accepted = 0;
                }
                break;
            case 8:
                f.drag.Cancel(DragReason::Escape);
                break;
            case 9:
                f.drag.Tick(now);
                break;
            case 10:
                f.drag.CancelBySource(Source, Id);
                break;
            default:
                f.drag.ClientGone(random() % 2 == 0 ? Source : Other);
                under = 0;
                accepted = 0;
                break;
            }
            if (!f.drag.Active())
            {
                under = 0;
                accepted = 0;
            }
            // R5: no drag outlives the button.
            if (f.drag.State() == DragState::Dragging)
            {
                CHECK(held);
            }
            CHECK(f.host.ends.size() + (f.drag.Active() ? 1 : 0) == starts);
        }
    }
}
