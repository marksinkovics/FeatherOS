#include <catch2/catch_test_macros.hpp>

#include "user/apps/files/delete_now.h"
#include "user/apps/files/folder_watch.h"
#include "user/apps/files/properties.h"

using namespace FeatherOS::FilesApp;
using FeatherOS::Desktop::Trash::NodeKind;

TEST_CASE("files info: mode letters and octal", "[files][info]")
{
    CHECK(ModeLetters(0755) == "rwxr-xr-x");
    CHECK(ModeLetters(0644) == "rw-r--r--");
    CHECK(ModeLetters(0) == "---------");
    CHECK(ModeLetters(0777) == "rwxrwxrwx");
    CHECK(ModeLetters(04755) == "rwsr-xr-x");
    CHECK(ModeLetters(04644) == "rwSr--r--");
    CHECK(ModeLetters(02755) == "rwxr-sr-x");
    CHECK(ModeLetters(02745) == "rwxr-Sr-x");
    CHECK(ModeLetters(01777) == "rwxrwxrwt");
    CHECK(ModeLetters(01776) == "rwxrwxrwT");
    // Bits above the twelve are not shown.
    CHECK(ModeLetters(0100644) == "rw-r--r--");
    CHECK(ModeOctal(0755) == "0755");
    CHECK(ModeOctal(0) == "0000");
    CHECK(ModeOctal(04755) == "4755");
    CHECK(ModeOctal(07777) == "7777");
    CHECK(ModeOctal(0100644) == "0644");
}

TEST_CASE("files info: each switch is the permission bit of its place", "[files][info]")
{
    const uint32_t mode = 0640;
    const bool expected[SwitchCount] = {true, true, false, true, false, false, false, false, false};
    for (size_t index = 0; index < SwitchCount; ++index)
    {
        CHECK(SwitchOn(mode, index) == expected[index]);
        CHECK(std::string(SwitchLabel(index)).size() > 0);
    }
    CHECK_FALSE(SwitchOn(0777, SwitchCount));
    CHECK(std::string(SwitchLabel(0)) == "Owner read");
    CHECK(std::string(SwitchLabel(8)) == "Others execute");
}

TEST_CASE("files info: nine switches make the mode and keep the set-id and sticky bits",
          "[files][info]")
{
    for (uint32_t permissions = 0; permissions <= 0777; ++permissions)
    {
        bool on[SwitchCount];
        for (size_t index = 0; index < SwitchCount; ++index)
        {
            on[index] = SwitchOn(permissions, index);
        }
        CHECK(ModeWithSwitches(0, on) == permissions);
        CHECK(ModeWithSwitches(07000, on) == (07000 | permissions));
        // Whatever the old permission bits were, only the switches decide them.
        CHECK(ModeWithSwitches(04777, on) == (04000 | permissions));
    }
    const bool none[SwitchCount] = {};
    CHECK(ModeWithSwitches(0100755, none) == 0);
    const bool all[SwitchCount] = {true, true, true, true, true, true, true, true, true};
    CHECK(ModeWithSwitches(01000, all) == 01777);
}

TEST_CASE("files info: only the owner or the administrator, only for files and folders",
          "[files][info]")
{
    FileInfo file;
    file.kind = NodeKind::File;
    file.owner = 1000;
    CHECK(MayChangeMode(1000, file, false, false));
    CHECK(MayChangeMode(0, file, false, false));
    CHECK_FALSE(MayChangeMode(1001, file, false, false));
    CHECK_FALSE(MayChangeMode(1000, file, true, false));
    CHECK_FALSE(MayChangeMode(1000, file, false, true));
    file.kind = NodeKind::Directory;
    CHECK(MayChangeMode(1000, file, false, false));
    file.kind = NodeKind::Link;
    CHECK_FALSE(MayChangeMode(1000, file, false, false));
    file.kind = NodeKind::Other;
    CHECK_FALSE(MayChangeMode(0, file, false, false));
}

TEST_CASE("files info: the rows name every fact once", "[files][info]")
{
    FileInfo info;
    info.kind = NodeKind::File;
    info.size = 1536;
    info.changed = 86400 * 365;
    info.mode = 0640;
    const std::vector<InfoRow> rows = InfoRows(info, "a.txt", "mark", "staff");
    REQUIRE(rows.size() == 7);
    CHECK(rows[0].label == "Name");
    CHECK(rows[0].value == "a.txt");
    CHECK(rows[1].value == "File");
    CHECK(rows[2].value == "1.5 KiB");
    CHECK(rows[3].value == "1971-01-01 00:00");
    CHECK(rows[4].value == "mark");
    CHECK(rows[5].value == "staff");
    CHECK(rows[6].label == "Mode");
    CHECK(rows[6].value == "rw-r----- (0640)");
    info.kind = NodeKind::Directory;
    CHECK(InfoRows(info, "d", "o", "g")[1].value == "Folder");
    CHECK(InfoRows(info, "d", "o", "g")[2].value == "-");
}

TEST_CASE("files delete now: the verdict is the first reason in order", "[files][delete]")
{
    DeleteInputs in;
    CHECK(JudgeDeleteNow(in) == DeleteVerdict::Allowed);
    in.read_only = true;
    CHECK(JudgeDeleteNow(in) == DeleteVerdict::ReadOnly);
    in.job_touches = true;
    CHECK(JudgeDeleteNow(in) == DeleteVerdict::CopyRunning);
    in.in_trash = true;
    CHECK(JudgeDeleteNow(in) == DeleteVerdict::InTrash);
    CHECK(std::string(DescribeVerdict(DeleteVerdict::Allowed)).empty());
    for (const DeleteVerdict verdict :
         {DeleteVerdict::InTrash, DeleteVerdict::CopyRunning, DeleteVerdict::ReadOnly})
    {
        CHECK_FALSE(std::string(DescribeVerdict(verdict)).empty());
    }
}

TEST_CASE("files delete now: the question names the item and says it cannot be undone",
          "[files][delete]")
{
    const DeleteQuestion file = QuestionFor("a.txt", NodeKind::File, false);
    CHECK(file.title == "Delete immediately?");
    CHECK(file.body.find("\"a.txt\"") != std::string::npos);
    CHECK(file.body.find("cannot be undone") != std::string::npos);
    CHECK(file.body.find("Trash") == std::string::npos);
    CHECK(file.body.find("everything in it") == std::string::npos);

    const DeleteQuestion folder = QuestionFor("d", NodeKind::Directory, false);
    CHECK(folder.body.find("everything in it") != std::string::npos);

    const DeleteQuestion usb = QuestionFor("a.txt", NodeKind::File, true);
    CHECK(usb.body.find("cannot be moved to the Trash") != std::string::npos);
    CHECK(usb.title == "Delete immediately?");
}

TEST_CASE("files refresh: one look every two seconds, a list only when the time moved",
          "[files][refresh]")
{
    FolderWatch watch;
    int looks = 0;
    int64_t now_changed = 100;
    bool readable = true;
    const auto stat = [&](int64_t* changed)
    {
        ++looks;
        *changed = now_changed;
        return readable;
    };
    CHECK_FALSE(watch.Poll(10000, stat));
    CHECK(looks == 0);
    watch.Arm(10000, 100);
    CHECK(watch.Armed());
    CHECK_FALSE(watch.Poll(10000, stat));
    CHECK_FALSE(watch.Poll(11999, stat));
    CHECK(looks == 0);
    CHECK_FALSE(watch.Poll(12000, stat));
    CHECK(looks == 1);
    now_changed = 101;
    CHECK_FALSE(watch.Poll(13000, stat));
    CHECK(looks == 1);
    CHECK(watch.Poll(14000, stat));
    CHECK(looks == 2);
    // The moved time is taken as seen: the next look finds nothing new.
    CHECK_FALSE(watch.Poll(16000, stat));
    CHECK(looks == 3);
}

TEST_CASE("files refresh: a failed look lists nothing and is tried again later", "[files][refresh]")
{
    FolderWatch watch;
    int64_t reading = 5;
    bool readable = false;
    const auto stat = [&](int64_t* changed)
    {
        *changed = reading;
        return readable;
    };
    watch.Arm(0, 5);
    reading = 6;
    CHECK_FALSE(watch.Poll(2000, stat));
    readable = true;
    CHECK_FALSE(watch.Poll(2500, stat));
    CHECK(watch.Poll(4000, stat));
}

TEST_CASE("files refresh: arming again takes the new time, a clock that went back is due",
          "[files][refresh]")
{
    FolderWatch watch;
    int64_t reading = 7;
    const auto stat = [&](int64_t* changed)
    {
        *changed = reading;
        return true;
    };
    watch.Arm(5000, 5);
    watch.Arm(6000, 7);
    CHECK_FALSE(watch.Poll(8000, stat));
    reading = 8;
    CHECK(watch.Poll(10000, stat));
    reading = 9;
    CHECK(watch.Poll(100, stat));
    watch.Disarm();
    reading = 10;
    CHECK_FALSE(watch.Poll(50000, stat));
    CHECK_FALSE(watch.Armed());
}
