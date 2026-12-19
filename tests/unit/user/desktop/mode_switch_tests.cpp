#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/mode_switch.h"

#include <vector>

namespace W = FeatherOS::Desktop::Wire;
using FeatherOS::Desktop::ModeControl;
using FeatherOS::Desktop::ModeSwitch;

namespace
{

class FakeDisplay final : public ModeControl
{
public:
    size_t Modes(W::ModeEntry* out, size_t capacity) override
    {
        size_t count = 0;
        for (const W::ModeEntry& mode : listed)
        {
            if (count < capacity)
            {
                out[count++] = mode;
            }
        }
        return count;
    }
    bool Changeable() override
    {
        return changeable;
    }
    W::ModeEntry Current() override
    {
        return current;
    }
    bool Apply(uint32_t width, uint32_t height) override
    {
        applied.push_back({width, height});
        if (fail_next > 0)
        {
            --fail_next;
            return false;
        }
        current = {width, height};
        return true;
    }

    std::vector<W::ModeEntry> listed = {{1280, 800}, {1024, 768}, {800, 600}};
    bool changeable = true;
    W::ModeEntry current = {1280, 800};
    std::vector<W::ModeEntry> applied;
    int fail_next = 0;
};

} // namespace

TEST_CASE("mode switch: a trial is kept, reverted or timed out", "[desktop][modes]")
{
    FakeDisplay display;
    ModeSwitch modes;
    modes.SetControl(&display);

    ModeSwitch::Outcome out = modes.Request(3, 1024, 768, 100);
    CHECK(out.status == W::ModeTrial);
    CHECK(out.asker == 3);
    CHECK(out.size.width == 1024);
    CHECK(out.timeout_ms == W::ModeConfirmMs);
    CHECK(modes.Trial());
    CHECK(modes.Deadline() == 100 + W::ModeConfirmMs);

    SECTION("keep ends the trial and leaves the mode")
    {
        out = modes.Answer(3, true);
        CHECK(out.status == W::ModeKept);
        CHECK_FALSE(modes.Trial());
        CHECK(modes.Deadline() == -1);
        CHECK(display.current.width == 1024);
        CHECK(modes.Expire(1000000).status == 0);
    }
    SECTION("revert applies the previous mode")
    {
        out = modes.Answer(3, false);
        CHECK(out.status == W::ModeReverted);
        CHECK(out.size.width == 1280);
        CHECK(display.current.width == 1280);
    }
    SECTION("the time runs out")
    {
        CHECK(modes.Expire(100 + W::ModeConfirmMs - 1).status == 0);
        out = modes.Expire(100 + W::ModeConfirmMs);
        CHECK(out.status == W::ModeReverted);
        CHECK(out.asker == 3);
        CHECK(display.current.width == 1280);
        CHECK_FALSE(modes.Trial());
    }
    SECTION("an answer from another client changes nothing")
    {
        CHECK(modes.Answer(4, true).status == 0);
        CHECK(modes.Trial());
        CHECK(display.current.width == 1024);
    }
    SECTION("a second request waits for the first")
    {
        CHECK(modes.Request(4, 800, 600, 200).status == W::ModeBusy);
        CHECK(display.current.width == 1024);
    }
    SECTION("the asker leaving undoes the trial")
    {
        modes.DropClient(4);
        CHECK(modes.Trial());
        modes.DropClient(3);
        CHECK_FALSE(modes.Trial());
        CHECK(display.current.width == 1280);
    }
    SECTION("a revert the display refuses is reported as failed")
    {
        display.fail_next = 1;
        out = modes.Answer(3, false);
        CHECK(out.status == W::ModeFailed);
        CHECK_FALSE(modes.Trial());
    }
}

TEST_CASE("mode switch: refusals and the list", "[desktop][modes]")
{
    FakeDisplay display;
    ModeSwitch modes;

    CHECK(modes.Request(1, 1024, 768, 0).status == W::ModeRefused);
    W::Modes none;
    modes.Fill(&none);
    CHECK(none.count == 0);
    CHECK(none.flags == 0);

    modes.SetControl(&display);
    CHECK(modes.Request(1, 1, 1, 0).status == W::ModeRefused);
    CHECK(modes.Request(1, 1280, 800, 0).status == W::ModeRefused);
    display.fail_next = 1;
    CHECK(modes.Request(1, 1024, 768, 0).status == W::ModeFailed);
    CHECK_FALSE(modes.Trial());
    CHECK(display.current.width == 1280);

    display.changeable = false;
    CHECK(modes.Request(1, 1024, 768, 0).status == W::ModeRefused);

    W::Modes list;
    modes.Fill(&list);
    CHECK(list.width == 1280);
    CHECK(list.count == 3);
    CHECK((list.flags & W::ModesChangeable) == 0);
    CHECK(W::ValidModes(list));

    display.changeable = true;
    CHECK(modes.Request(1, 1024, 768, 0).status == W::ModeTrial);
    modes.Fill(&list);
    CHECK((list.flags & (W::ModesChangeable | W::ModesTrial)) ==
          (W::ModesChangeable | W::ModesTrial));
}
