#include "user/apps/files/transfer_ui.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace FeatherOS::FilesApp;

TEST_CASE("an eject is judged by disk, right and job in that order", "[files][eject]")
{
    Place removable;
    removable.kind = PlaceKind::Volume;
    removable.disk = "sda";
    Place fixed;
    fixed.kind = PlaceKind::Volume;

    for (const bool right : {false, true})
    {
        for (const bool job : {false, true})
        {
            CHECK(JudgeEject(fixed, right, job) == EjectVerdict::NotRemovable);
        }
    }
    CHECK(JudgeEject(removable, false, false) == EjectVerdict::NeedsRight);
    CHECK(JudgeEject(removable, false, true) == EjectVerdict::NeedsRight);
    CHECK(JudgeEject(removable, true, true) == EjectVerdict::CopyRunning);
    CHECK(JudgeEject(removable, true, false) == EjectVerdict::Allowed);
}

TEST_CASE("files T8: EntryOf joins the folder and the name and keeps the identity",
          "[files][paste]")
{
    Subject subject;
    subject.folder = "/home/me";
    subject.name = "a.txt";
    subject.shown.volume = 3;
    subject.shown.node = 77;
    FeatherOS::UI::FileListEntry entry;
    REQUIRE(EntryOf(subject, &entry));
    CHECK(entry.path == "/home/me/a.txt");
    CHECK(entry.volume == 3);
    CHECK(entry.node == 77);

    subject.folder = "/";
    REQUIRE(EntryOf(subject, &entry));
    CHECK(entry.path == "/a.txt");

    const FeatherOS::UI::FileListEntry kept = entry;
    for (const char* bad : {"a\nb", "a\tb", "..", ".", "", "x/y"})
    {
        subject.name = bad;
        CHECK_FALSE(EntryOf(subject, &entry));
        CHECK(entry.path == kept.path);
    }
    subject.name = std::string(256, 'x');
    CHECK_FALSE(EntryOf(subject, &entry));
}

TEST_CASE("files T15: the menu state follows its inputs", "[files][paste][eject]")
{
    for (unsigned bits = 0; bits < 256; ++bits)
    {
        MenuInputs in;
        in.selected = (bits & 1U) != 0;
        in.in_trash = (bits & 2U) != 0;
        in.job_running = (bits & 4U) != 0;
        in.paste_pending = (bits & 8U) != 0;
        in.dialog_open = (bits & 16U) != 0;
        in.read_only = (bits & 32U) != 0;
        in.ejectable = (bits & 64U) != 0;
        in.job_touches = (bits & 128U) != 0;
        const MenuState state = MenusFor(in);
        CHECK(state.copy == (in.selected && !in.in_trash && !in.dialog_open));
        CHECK(state.cut == (state.copy && !in.read_only));
        CHECK(state.paste == (!in.in_trash && !in.read_only && !in.job_running &&
                              !in.paste_pending && !in.dialog_open));
        CHECK(state.eject == (in.ejectable && !in.job_touches));
    }
    MenuInputs in;
    in.selected = true;
    CHECK_FALSE(MenusFor(in) == MenusFor({}));
    CHECK(MenusFor(in) == MenusFor(in));
}

TEST_CASE("files T11: progress text and fill follow the counts", "[files][paste]")
{
    CopyProgress progress;
    progress.state = CopyState::Planning;
    CHECK(ProgressText(progress) == "Preparing to copy...");
    CHECK(ProgressMilli(progress) == 0);

    progress.state = CopyState::Copying;
    progress.entries_total = 3;
    progress.entries_done = 1;
    CHECK(ProgressText(progress) == "Copying 1 of 3 items");
    CHECK(ProgressMilli(progress) == 333);

    progress.bytes_total = 2048;
    progress.bytes_done = 512;
    CHECK(ProgressText(progress) == "Copying 1 of 3 items, 512 bytes of 2.0 KiB");
    CHECK(ProgressMilli(progress) == 250);

    progress.bytes_done = 9999;
    CHECK(ProgressMilli(progress) == 1000);
    progress.bytes_total = UINT64_MAX;
    progress.bytes_done = UINT64_MAX / 2;
    CHECK(ProgressMilli(progress) >= 499);
    CHECK(ProgressMilli(progress) <= 500);

    progress.state = CopyState::Ending;
    CHECK(ProgressText(progress) == "Stopping...");
}

TEST_CASE("files T12: the question names the item, its path and the reason", "[files][paste]")
{
    CopyQuestion question;
    question.item = 1;
    question.relative = "sub/b.txt";
    question.failure = Failure::Denied;
    CHECK(QuestionBody(question, {"a", "photos"}) ==
          "photos\nsub/b.txt\nYou are not allowed to do that");
    question.item = 9;
    question.relative.clear();
    CHECK(QuestionBody(question, {"a"}) == "You are not allowed to do that");
}
