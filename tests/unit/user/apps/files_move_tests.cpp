#include <catch2/catch_test_macros.hpp>

#include "files_fake.h"
#include "user/apps/files/copy.h"
#include "user/apps/files/operations.h"

#include <string>
#include <vector>

using namespace FeatherOS::FilesApp;
using namespace FeatherOS::FilesApp::Testing;

namespace
{

Subject Shown(FakeFiles& files, const std::string& folder, const std::string& name)
{
    return Subject{folder, name, files.InfoOf(folder + "/" + name)};
}

void Fill(FakeFiles& files)
{
    files.AddFile("/home/a/note.txt", "new");
    files.AddFile("/home/b/note.txt", "old");
    files.AddFile("/home/a/dir/inner", "new inner");
    files.AddFile("/home/b/dir/deep/kept", "old inner");
}

bool Hidden(const FakeFiles& files)
{
    for (const auto& [path, node] : files.nodes)
    {
        if (path.find("/.replac") != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("files move: a free name is taken in one rename", "[files][move]")
{
    FakeFiles files;
    Fill(files);
    files.AddDir("/home/c");
    Operations operations(files, "/home");
    const OpResult result =
        operations.Move(Shown(files, "/home/a", "note.txt"), "/home/c", OnClash::Report);
    REQUIRE(result.Ok());
    CHECK(files.Data("/home/c/note.txt") == "new");
    CHECK_FALSE(files.Has("/home/a/note.txt"));
}

TEST_CASE("files move: its own folder is left alone, another volume is a copy", "[files][move]")
{
    FakeFiles files;
    Fill(files);
    files.AddDir("/mnt/usb");
    files.SetVolume("/mnt/usb", 2);
    Operations operations(files, "/home");
    const Subject note = Shown(files, "/home/a", "note.txt");
    CHECK(operations.PlanDrop(note, "/home/a", false).same_folder);
    CHECK(operations.Move(note, "/home/a", OnClash::Replace, note.shown).Ok());
    CHECK(files.Data("/home/a/note.txt") == "new");
    CHECK(operations.PlanDrop(note, "/mnt/usb", false).copy);
    CHECK(operations.Move(note, "/mnt/usb", OnClash::Report).failure == Failure::OtherVolume);
    CHECK(files.Has("/home/a/note.txt"));
}

TEST_CASE("files move: into itself and protected places are refused", "[files][move]")
{
    FakeFiles files;
    Fill(files);
    files.AddFile("/system/bin/sh", "s");
    files.AddDir("/home/.trash/files");
    files.AddDir("/home/a/dir/sub");
    files.AddDir("/home/usb");
    files.mounts.insert("/home/usb");
    Operations operations(files, "/home");
    const Subject dir = Shown(files, "/home/a", "dir");
    CHECK(operations.Move(dir, "/home/a/dir", OnClash::Report).failure == Failure::IntoItself);
    CHECK(operations.Move(dir, "/home/a/dir/sub", OnClash::Report).failure ==
          Failure::IntoItself);
    CHECK(operations.PlanDrop(dir, "/home/a/dir/sub", true).failure == Failure::IntoItself);
    CHECK(operations.Move(dir, "/home/.trash/files", OnClash::Report).failure ==
          Failure::Protected);
    CHECK(operations.Move(dir, "/system/bin", OnClash::Report).failure == Failure::Protected);
    CHECK(operations.Move(Shown(files, "/system/bin", "sh"), "/home/b", OnClash::Report).failure ==
          Failure::Protected);
    CHECK(operations.Move(Shown(files, "/home", "usb"), "/home/b", OnClash::Report).failure ==
          Failure::Protected);
    CHECK(files.Has("/home/a/dir/inner"));
    CHECK(files.Has("/system/bin/sh"));
}

TEST_CASE("files move: a clash is reported; Keep Both takes the next name", "[files][move]")
{
    FakeFiles files;
    Fill(files);
    files.AddFile("/home/b/note copy.txt", "other");
    Operations operations(files, "/home");
    const Subject note = Shown(files, "/home/a", "note.txt");
    const DropPlan plan = operations.PlanDrop(note, "/home/b", false);
    CHECK(plan.taken);
    CHECK(plan.replaceable);
    CHECK(operations.Move(note, "/home/b", OnClash::Report).failure == Failure::Exists);
    const OpResult both = operations.Move(note, "/home/b", OnClash::KeepBoth);
    REQUIRE(both.Ok());
    CHECK(both.name == "note copy 2.txt");
    CHECK(files.Data("/home/b/note.txt") == "old");
    CHECK(files.Data("/home/b/note copy.txt") == "other");
    CHECK(files.Data("/home/b/note copy 2.txt") == "new");
}

TEST_CASE("files move: Replace puts a file or a folder in place of one", "[files][move]")
{
    FakeFiles files;
    Fill(files);
    Operations operations(files, "/home");
    const Subject note = Shown(files, "/home/a", "note.txt");
    REQUIRE(operations.Move(note, "/home/b", OnClash::Replace, files.InfoOf("/home/b/note.txt"))
                .Ok());
    CHECK(files.Data("/home/b/note.txt") == "new");
    CHECK_FALSE(files.Has("/home/a/note.txt"));

    const Subject dir = Shown(files, "/home/a", "dir");
    REQUIRE(operations.Move(dir, "/home/b", OnClash::Replace, files.InfoOf("/home/b/dir")).Ok());
    CHECK(files.Data("/home/b/dir/inner") == "new inner");
    CHECK_FALSE(files.Has("/home/b/dir/deep/kept"));
    CHECK_FALSE(files.Has("/home/a/dir"));
    CHECK_FALSE(Hidden(files));
}

TEST_CASE("files move: Replace refuses a folder over a file and a file over a folder",
          "[files][move]")
{
    FakeFiles files;
    files.AddFile("/home/a/x", "file");
    files.AddFile("/home/b/x/inside", "in");
    files.AddFile("/home/a/y/inside", "in");
    files.AddFile("/home/b/y", "file");
    Operations operations(files, "/home");
    for (const char* name : {"x", "y"})
    {
        const Subject subject = Shown(files, "/home/a", name);
        const DropPlan plan = operations.PlanDrop(subject, "/home/b", false);
        CHECK(plan.taken);
        CHECK_FALSE(plan.replaceable);
        CHECK(operations.Move(subject, "/home/b", OnClash::Replace, plan.present).failure ==
              Failure::KindMismatch);
    }
    CHECK(files.Data("/home/b/x/inside") == "in");
    CHECK(files.Data("/home/b/y") == "file");
}

TEST_CASE("files move: links are moved and replaced, never followed", "[files][move]")
{
    FakeFiles files;
    files.AddFile("/home/target", "precious");
    files.AddFile("/home/a/x", "new");
    files.AddLink("/home/b/x", "/home/target");
    files.AddLink("/home/a/to", "/home/target");
    Operations operations(files, "/home");
    REQUIRE(operations.Move(Shown(files, "/home/a", "to"), "/home/b", OnClash::Report).Ok());
    CHECK(files.nodes["/home/b/to"].kind == NodeKind::Link);
    REQUIRE(operations
                .Move(Shown(files, "/home/a", "x"), "/home/b", OnClash::Replace,
                      files.InfoOf("/home/b/x"))
                .Ok());
    CHECK(files.nodes["/home/b/x"].kind == NodeKind::File);
    CHECK(files.Data("/home/target") == "precious");
}

TEST_CASE("files move: Replace refuses a changed item and one that holds the source",
          "[files][move]")
{
    FakeFiles files;
    Fill(files);
    files.AddFile("/home/b/nest/nest/file", "deep");
    Operations operations(files, "/home");
    const Subject note = Shown(files, "/home/a", "note.txt");
    const FileInfo seen = files.InfoOf("/home/b/note.txt");
    files.Swap("/home/b/note.txt");
    CHECK(operations.Move(note, "/home/b", OnClash::Replace, seen).failure == Failure::Changed);
    CHECK(files.Data("/home/b/note.txt") == "old");

    const Subject inner = Shown(files, "/home/b/nest", "nest");
    const DropPlan plan = operations.PlanDrop(inner, "/home/b", false);
    CHECK(plan.taken);
    CHECK_FALSE(plan.replaceable);
    CHECK_FALSE(operations.Move(inner, "/home/b", OnClash::Replace, plan.present).Ok());
    CHECK(files.Data("/home/b/nest/nest/file") == "deep");
}

TEST_CASE("files move: whatever call fails, a replaced folder is never lost first",
          "[files][move]")
{
    for (const char* name : {"note.txt", "dir"})
    {
        const bool folder = std::string(name) == "dir";
        for (size_t at = 1; at < 60; ++at)
        {
            FakeFiles files;
            Fill(files);
            Operations operations(files, "/home");
            const Subject subject = Shown(files, "/home/a", name);
            const FileInfo seen = files.InfoOf(std::string("/home/b/") + name);
            files.fail_at = files.calls + at;
            const OpResult result = operations.Move(subject, "/home/b", OnClash::Replace, seen);
            INFO(name << " call " << at);
            CHECK(files.CountData(folder ? "new inner" : "new") == 1);
            const bool moved = files.Data(folder ? "/home/b/dir/inner" : "/home/b/note.txt") ==
                               (folder ? "new inner" : "new");
            if (!moved)
            {
                CHECK_FALSE(result.Ok());
                CHECK(files.CountData(folder ? "old inner" : "old") == 1);
            }
        }
    }
}

TEST_CASE("files move: a staged copy replaces only once it is whole", "[files][move]")
{
    FakeFiles files;
    Fill(files);
    Operations operations(files, "/home");
    const FileInfo seen = files.InfoOf("/home/b/note.txt");
    const OpResult stage = operations.Stage("/home/b");
    REQUIRE(stage.Ok());
    CHECK(stage.name == "/home/b/.replacing-1");

    // Nothing staged yet: the old file stays.
    CHECK_FALSE(operations.CommitStaged(stage.name, "note.txt", "/home/b", seen).Ok());
    CHECK(files.Data("/home/b/note.txt") == "old");

    CopyJob job;
    REQUIRE(operations.Copy({Shown(files, "/home/a", "note.txt")}, stage.name, files, {}, &job) ==
            Failure::None);
    while (job.Step())
    {
    }
    CHECK(files.Data("/home/b/note.txt") == "old");
    REQUIRE(operations.CommitStaged(stage.name, "note.txt", "/home/b", seen).Ok());
    CHECK(files.Data("/home/b/note.txt") == "new");
    CHECK(files.Data("/home/a/note.txt") == "new");
    CHECK_FALSE(Hidden(files));
}

TEST_CASE("files move: a staged folder swaps in; discarding removes only the stage",
          "[files][move]")
{
    FakeFiles files;
    Fill(files);
    Operations operations(files, "/home");
    const FileInfo seen = files.InfoOf("/home/b/dir");
    const OpResult stage = operations.Stage("/home/b");
    files.AddFile(stage.name + "/dir/inner", "copied");
    REQUIRE(operations.CommitStaged(stage.name, "dir", "/home/b", seen).Ok());
    CHECK(files.Data("/home/b/dir/inner") == "copied");
    CHECK_FALSE(files.Has("/home/b/dir/deep/kept"));
    CHECK_FALSE(Hidden(files));

    const OpResult other = operations.Stage("/home/b");
    files.AddFile(other.name + "/half", "h");
    CHECK(operations.DiscardStage("/home/b/dir").failure == Failure::Protected);
    CHECK(operations.DiscardStage(other.name).Ok());
    CHECK_FALSE(Hidden(files));
    CHECK(files.Data("/home/b/dir/inner") == "copied");
}

TEST_CASE("files move: a staged folder cannot replace a file", "[files][move]")
{
    FakeFiles files;
    files.AddFile("/home/b/x", "file");
    Operations operations(files, "/home");
    const OpResult stage = operations.Stage("/home/b");
    files.AddDir(stage.name + "/x");
    CHECK(operations.CommitStaged(stage.name, "x", "/home/b", files.InfoOf("/home/b/x")).failure ==
          Failure::KindMismatch);
    CHECK(files.Data("/home/b/x") == "file");
}

TEST_CASE("files move: a link never replaces the file it points at", "[files][move]")
{
    FakeFiles files;
    files.AddFile("/home/b/x", "only copy");
    files.AddLink("/home/a/x", "/home/b/x");
    files.AddDir("/home/b/.replacing-1");
    files.AddLink("/home/b/.replacing-1/x", "/home/b/x");
    Operations operations(files, "/home");
    const Subject link = Shown(files, "/home/a", "x");
    CHECK_FALSE(operations.PlanDrop(link, "/home/b", false).replaceable);
    CHECK_FALSE(operations.PlanDrop(link, "/home/b", true).replaceable);
    CHECK_FALSE(
        operations.Move(link, "/home/b", OnClash::Replace, files.InfoOf("/home/b/x")).Ok());
    CHECK_FALSE(operations
                    .CommitStaged("/home/b/.replacing-1", "x", "/home/b", files.InfoOf("/home/b/x"))
                    .Ok());
    CHECK(files.Data("/home/b/x") == "only copy");
}
