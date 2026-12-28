#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/notices.h"

#include <string.h>

#include <string>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;

namespace
{

Wire::Notify Make(uint32_t id, const std::string& text, uint32_t flags = 0)
{
    Wire::Notify notify = {};
    notify.id = id;
    notify.flags = flags;
    memcpy(notify.text, text.data(), std::min<size_t>(text.size(), Wire::NoticeTextLength));
    return notify;
}

std::string Title(const Notice& notice)
{
    return std::string(notice.title.Bytes());
}

} // namespace

TEST_CASE("a notice splits into a title and a body and shows as a toast", "[notices]")
{
    NoticeModel model;
    CHECK(model.Post(3, Make(1, "Saved\nAll 4 files\nsecond line"), 1000));
    REQUIRE(model.Notices().size() == 1);
    CHECK(Title(model.Notices()[0]) == "Saved");
    CHECK(model.Notices()[0].body.Bytes() == "All 4 files\nsecond line");
    CHECK(model.Notices()[0].app == 3);
    CHECK(model.Notices()[0].id == 1);
    REQUIRE(model.Toasts().size() == 1);
    CHECK(model.Toasts()[0].shown_ms == 1000);
    CHECK(model.Toasts()[0].expires_ms == 6000);
}

TEST_CASE("a title of a notice is cut to 96 bytes and the text need not end in a NUL", "[notices]")
{
    NoticeModel model;
    Wire::Notify notify = {};
    memset(notify.text, 'a', sizeof(notify.text));
    CHECK(model.Post(1, notify, 0));
    REQUIRE(model.Notices().size() == 1);
    CHECK(model.Notices()[0].title.Size() == NoticeTitleBytes);
    CHECK(model.Notices()[0].body.Empty());
}

TEST_CASE("a title is cut at a character, not in the middle of one", "[notices]")
{
    NoticeModel model;
    std::string text;
    for (int i = 0; i < 60; ++i)
    {
        text += "\xC3\xA9";
    }
    CHECK(model.Post(1, Make(1, text), 0));
    CHECK(model.Notices()[0].title.Size() == 96);
    CHECK(model.Post(1, Make(2, "x" + text), 0));
    CHECK(model.Notices()[0].title.Size() == 95);
}

TEST_CASE("a notice with no text is dropped", "[notices]")
{
    NoticeModel model;
    CHECK_FALSE(model.Post(1, Make(1, ""), 0));
    CHECK(model.Notices().empty());
    CHECK(model.Toasts().empty());
}

TEST_CASE("the list is newest first and holds 64", "[notices]")
{
    NoticeModel model;
    for (uint32_t id = 1; id <= 70; ++id)
    {
        model.Post(1, Make(id, "n" + std::to_string(id)), id);
    }
    REQUIRE(model.Notices().size() == MaxNotices);
    CHECK(Title(model.Notices().front()) == "n70");
    CHECK(Title(model.Notices().back()) == "n7");
    for (size_t i = 1; i < model.Notices().size(); ++i)
    {
        CHECK(model.Notices()[i - 1].serial > model.Notices()[i].serial);
    }
}

TEST_CASE("four toasts at once: a fifth sends the oldest away, the list keeps it", "[notices]")
{
    NoticeModel model;
    for (uint32_t id = 1; id <= 5; ++id)
    {
        model.Post(1, Make(id, "n" + std::to_string(id)), id);
    }
    REQUIRE(model.Toasts().size() == MaxToasts);
    CHECK(model.Find(model.Toasts().front().serial)->id == 2);
    CHECK(model.Find(model.Toasts().back().serial)->id == 5);
    CHECK(model.Notices().size() == 5);
}

TEST_CASE("a toast that leaves by the ring leaves the list with its notice", "[notices]")
{
    NoticeModel model;
    for (uint32_t id = 1; id <= 70; ++id)
    {
        model.Post(1, Make(id, "n"), id);
    }
    for (const Toast& toast : model.Toasts())
    {
        CHECK(model.Find(toast.serial) != nullptr);
    }
}

TEST_CASE("a replacing notice takes the place of the app's same id as the newest", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(7, "first"), 0);
    model.Post(2, Make(7, "other app"), 10);
    model.Post(1, Make(8, "other id"), 20);
    CHECK(model.Post(1, Make(7, "second", Wire::NoticeReplaces), 30));
    REQUIRE(model.Notices().size() == 3);
    CHECK(Title(model.Notices()[0]) == "second");
    CHECK(Title(model.Notices()[1]) == "other id");
    CHECK(Title(model.Notices()[2]) == "other app");
    REQUIRE(model.Toasts().size() == 3);
    CHECK(model.Find(model.Toasts().back().serial)->title.Bytes() == "second");
    CHECK(model.Toasts().back().shown_ms == 30);
    CHECK(model.Toasts().back().expires_ms == 5030);
}

TEST_CASE("without the flag the same id is a second notice", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(7, "a"), 0);
    model.Post(1, Make(7, "b"), 1);
    CHECK(model.Notices().size() == 2);
}

TEST_CASE("a replacing notice that is alone is a new one", "[notices]")
{
    NoticeModel model;
    CHECK(model.Post(1, Make(7, "a", Wire::NoticeReplaces), 0));
    CHECK(model.Notices().size() == 1);
}

TEST_CASE("the seconds setting gives 5, 10 or no end", "[notices]")
{
    for (const auto& [seconds, expected] :
         {std::pair<uint32_t, int64_t>{5, 5100}, {10, 10100}, {0, -1}, {7, 5100}})
    {
        NoticeModel model;
        model.SetSeconds(seconds);
        model.Post(1, Make(1, "a"), 100);
        REQUIRE(model.Toasts().size() == 1);
        CHECK(model.Toasts()[0].expires_ms == expected);
    }
}

TEST_CASE("toasts go at their time, oldest first, and a toast with no end stays", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(1, "a"), 0);
    model.SetSeconds(10);
    model.Post(1, Make(2, "b"), 2000);
    model.SetSeconds(0);
    model.Post(1, Make(3, "c"), 3000);
    int64_t deadline = 0;
    REQUIRE(model.NextDeadline(&deadline));
    CHECK(deadline == 5000);
    CHECK_FALSE(model.Advance(4999));
    CHECK(model.Advance(5000));
    CHECK(model.Toasts().size() == 2);
    REQUIRE(model.NextDeadline(&deadline));
    CHECK(deadline == 12000);
    CHECK(model.Advance(1000000));
    REQUIRE(model.Toasts().size() == 1);
    CHECK(model.Find(model.Toasts()[0].serial)->id == 3);
    CHECK_FALSE(model.NextDeadline(&deadline));
    CHECK(model.Notices().size() == 3);
}

TEST_CASE("a press on a toast younger than 400 ms does nothing", "[notices]")
{
    NoticeModel model;
    model.Post(4, Make(9, "a"), 1000);
    CHECK_FALSE(model.Press(0, 1399).handled);
    CHECK(model.Toasts().size() == 1);
    const NoticePress press = model.Press(0, 1400);
    CHECK(press.handled);
    CHECK(press.activate);
    CHECK(press.app == 4);
    CHECK(press.id == 9);
    CHECK(model.Toasts().empty());
    CHECK(model.Notices().size() == 1);
}

TEST_CASE("a press on no toast is nothing", "[notices]")
{
    NoticeModel model;
    CHECK_FALSE(model.Press(0, 5000).handled);
    model.Post(1, Make(1, "a"), 0);
    CHECK_FALSE(model.Press(1, 5000).handled);
    CHECK(model.Toasts().size() == 1);
}

TEST_CASE("a press on a replaced toast guards the new one", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(1, "a"), 0);
    model.Post(1, Make(1, "b", Wire::NoticeReplaces), 2000);
    CHECK_FALSE(model.Press(0, 2200).handled);
    CHECK(model.Press(0, 2400).handled);
}

TEST_CASE("Do Not Disturb puts notices in the list and shows no toast", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(1, "before"), 0);
    REQUIRE(model.Toasts().size() == 1);
    model.SetDnd(true);
    CHECK(model.Dnd());
    CHECK(model.Toasts().empty());
    CHECK_FALSE(model.Post(1, Make(2, "during"), 10));
    CHECK_FALSE(model.PostOwn("Moved to Workspace 2", 20));
    CHECK(model.Toasts().empty());
    CHECK(model.Notices().size() == 3);
    model.SetDnd(false);
    CHECK(model.Post(1, Make(3, "after"), 30));
    CHECK(model.Toasts().size() == 1);
    CHECK(model.Notices().size() == 4);
}

TEST_CASE("the shell's own notices have no app and show once", "[notices]")
{
    NoticeModel model;
    CHECK(model.PostOwn("No windows", 0));
    CHECK(model.PostOwn("Moved to Workspace 2", 100));
    CHECK(model.PostOwn("No windows", 200));
    REQUIRE(model.Notices().size() == 2);
    CHECK(Title(model.Notices()[0]) == "No windows");
    CHECK(Title(model.Notices()[1]) == "Moved to Workspace 2");
    CHECK(model.Notices()[0].app == 0);
    REQUIRE(model.Toasts().size() == 2);
    CHECK(model.Toasts().back().shown_ms == 200);
    const NoticePress press = model.Press(1, 700);
    CHECK(press.handled);
    CHECK_FALSE(press.activate);
}

TEST_CASE("an app's notice of the same text is not the shell's", "[notices]")
{
    NoticeModel model;
    model.Post(5, Make(1, "No windows"), 0);
    model.PostOwn("No windows", 1);
    CHECK(model.Notices().size() == 2);
}

TEST_CASE("a toast is dismissed, a notice removed, the list cleared", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(1, "a"), 0);
    model.Post(1, Make(2, "b"), 0);
    model.Post(1, Make(3, "c"), 0);
    model.DismissToast(5);
    CHECK(model.Toasts().size() == 3);
    model.DismissToast(0);
    CHECK(model.Toasts().size() == 2);
    CHECK(model.Notices().size() == 3);
    model.Remove(model.Notices()[0].serial);
    CHECK(model.Notices().size() == 2);
    CHECK(model.Toasts().size() == 1);
    model.Remove(9999);
    CHECK(model.Notices().size() == 2);
    model.Clear();
    CHECK(model.Notices().empty());
    CHECK(model.Toasts().empty());
}

TEST_CASE("controls in a notice stay in the bytes for the view to draw as Foreign", "[notices]")
{
    NoticeModel model;
    model.Post(1, Make(1, "a\x1b[31m\nb\x07"), 0);
    REQUIRE(model.Notices().size() == 1);
    CHECK(Title(model.Notices()[0]) == "a\x1b[31m");
}

TEST_CASE("a sticky notice's toast stays until answered, through other toasts", "[notices]")
{
    NoticeModel model;
    model.SetSeconds(5);
    CHECK(model.PostSticky("Calc quit unexpectedly", NoticeAction::Reopen, "calc", 1000));
    const uint64_t serial = model.Notices()[0].serial;
    int64_t deadline = 0;
    CHECK_FALSE(model.NextDeadline(&deadline));
    CHECK_FALSE(model.Advance(1000000));
    for (uint32_t id = 1; id <= MaxToasts + 1; ++id)
    {
        model.Post(3, Make(id, "other"), 2000);
    }
    REQUIRE(model.Toasts().size() == MaxToasts);
    CHECK(model.Toasts()[0].serial == serial);
    // The body answers nothing.
    CHECK_FALSE(model.Press(0, 100000).handled);
    CHECK(model.Toasts().size() == MaxToasts);

    CHECK(model.Act(serial, 1000 + ToastPressGuardMs - 1).action == NoticeAction::None);
    const NoticeAnswer answer = model.Act(serial, 1000 + ToastPressGuardMs);
    CHECK(answer.action == NoticeAction::Reopen);
    CHECK(answer.target == "calc");
    CHECK(model.Find(serial) == nullptr);
    CHECK(model.Act(serial, 100000).action == NoticeAction::None);
}

TEST_CASE("details of a notice take a saved crash report's name", "[notices]")
{
    NoticeModel model;
    model.PostSticky("Calc quit unexpectedly", NoticeAction::Reopen, "calc", 0,
                     "It used memory that it may not");
    const uint64_t serial = model.Notices()[0].serial;
    CHECK(model.AppendDetails(serial, "Crash report saved: crash-2.txt on FEATHERLOG"));
    CHECK(model.Find(serial)->details ==
          "It used memory that it may not. Crash report saved: crash-2.txt on FEATHERLOG");
    CHECK_FALSE(model.AppendDetails(serial + 99, "x"));
    model.PostSticky("Notes quit unexpectedly", NoticeAction::None, "notes", 0);
    CHECK_FALSE(model.AppendDetails(model.Notices()[0].serial, "x"));
}

TEST_CASE("a later notice about the same app takes the earlier one's place", "[notices]")
{
    NoticeModel model;
    model.PostSticky("Calc quit unexpectedly", NoticeAction::Reopen, "calc", 0);
    model.PostSticky("Notes quit unexpectedly", NoticeAction::Reopen, "notes", 0);
    model.PostSticky(KeepsQuittingText("Calc"), NoticeAction::None, "calc", 10);
    REQUIRE(model.Notices().size() == 2);
    CHECK(Title(model.Notices()[0]) == "Calc keeps quitting");
    CHECK(model.Notices()[0].action == NoticeAction::None);
    CHECK(Title(model.Notices()[1]) == "Notes quit unexpectedly");
}

TEST_CASE("the third end of an app within 60 s is told apart (T12)", "[notices]")
{
    QuitHistory history;
    CHECK_FALSE(history.Ended("calc", 0));
    CHECK_FALSE(history.Ended("notes", 10));
    CHECK_FALSE(history.Ended("calc", 20000));
    CHECK(history.Ended("calc", QuitWindowMs));
    CHECK_FALSE(history.Ended("notes", 20));

    QuitHistory slow;
    CHECK_FALSE(slow.Ended("calc", 0));
    CHECK_FALSE(slow.Ended("calc", 30000));
    CHECK_FALSE(slow.Ended("calc", QuitWindowMs + 1));
}

TEST_CASE("notices T24: a screenshot notice has Show and its folder, and the press takes it",
          "[notices]")
{
    NoticeModel model;
    REQUIRE(model.Post(7, Make(1, "Screenshot saved\nshot.png", Wire::NoticeShowFolder), 0,
                       NoticeAction::ShowScreenshots, "/home/u/Pictures"));
    REQUIRE(model.Notices().size() == 1);
    const uint64_t serial = model.Notices()[0].serial;
    CHECK(model.Notices()[0].app == 7);
    CHECK(model.Notices()[0].action == NoticeAction::ShowScreenshots);
    CHECK(std::string(NoticeActionText(NoticeAction::ShowScreenshots)) == "Show");
    CHECK(model.Act(serial, ToastPressGuardMs - 1).action == NoticeAction::None);

    const NoticeAnswer answer = model.Act(serial, ToastPressGuardMs);
    CHECK(answer.action == NoticeAction::ShowScreenshots);
    CHECK(answer.target == "/home/u/Pictures");
    CHECK(model.Notices().empty());
    CHECK(model.Toasts().empty());
}

TEST_CASE("notices T24: Show works from the list under Do Not Disturb", "[notices]")
{
    NoticeModel model;
    model.SetDnd(true);
    CHECK_FALSE(model.Post(7, Make(1, "Screenshot saved", Wire::NoticeShowFolder), 0,
                           NoticeAction::ShowScreenshots, "/home/u/Screenshots"));
    CHECK(model.Toasts().empty());
    REQUIRE(model.Notices().size() == 1);
    CHECK(model.Act(model.Notices()[0].serial, 0).target == "/home/u/Screenshots");
    CHECK(model.Notices().empty());
}

TEST_CASE("notices T24: a press on the toast's body only dismisses it", "[notices]")
{
    NoticeModel model;
    model.Post(7, Make(1, "Screenshot saved", Wire::NoticeShowFolder), 0,
               NoticeAction::ShowScreenshots, "/home/u/Screenshots");
    const NoticePress press = model.Press(0, ToastPressGuardMs);
    CHECK(press.handled);
    CHECK(press.app == 7);
    CHECK(model.Toasts().empty());
    REQUIRE(model.Notices().size() == 1);
    CHECK(model.Notices()[0].action == NoticeAction::ShowScreenshots);
}

TEST_CASE("notices T24: the flag alone gives a notice no button", "[notices]")
{
    NoticeModel model;
    model.Post(7, Make(1, "Mine", Wire::NoticeShowFolder), 0);
    REQUIRE(model.Notices().size() == 1);
    CHECK(model.Notices()[0].action == NoticeAction::None);
}

TEST_CASE("Details turns a quit notice into its card, which keeps Reopen", "[shell][notices]")
{
    FeatherOS::Desktop::Shell::NoticeModel model;
    model.PostSticky("Win quit unexpectedly", FeatherOS::Desktop::Shell::NoticeAction::Reopen,
                     "win", 0, "It was killed. At 12:00, 1 time in this session");
    const uint64_t serial = model.Notices().front().serial;
    CHECK_FALSE(model.Expand(serial, 100));
    REQUIRE(model.Expand(serial, 1000));
    REQUIRE(model.Notices().size() == 1);
    const FeatherOS::Desktop::Shell::Notice& card = model.Notices().front();
    CHECK(std::string(card.body.Bytes()) == "It was killed. At 12:00, 1 time in this session");
    CHECK(card.details.empty());
    CHECK(card.action == FeatherOS::Desktop::Shell::NoticeAction::Reopen);
    CHECK(model.Toasts().size() == 1);
    CHECK_FALSE(model.Expand(card.serial, 5000));
}
