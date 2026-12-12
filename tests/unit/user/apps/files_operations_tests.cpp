#include <catch2/catch_test_macros.hpp>

#include "files_fake.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/places.h"

#include <functional>
#include <string>
#include <vector>

using namespace FeatherOS::FilesApp;
using namespace FeatherOS::FilesApp::Testing;

namespace
{

Subject Shown(FakeFiles& files, const std::string& folder, const std::string& name)
{
    Subject subject;
    subject.folder = folder;
    subject.name = name;
    subject.shown = files.InfoOf(folder + "/" + name);
    return subject;
}

constexpr const char* Date = "2026-12-06 10:00";

// The library's Restore links the item into place and unlinks the trash's own name for it, and
// removes the info file; Put removes the info file of a move that failed. No other name goes.
bool UnderTrash(const std::string& path)
{
    return path.compare(0, 13, "/home/.trash/") == 0;
}

} // namespace

TEST_CASE("new folder is untitled folder, then numbered", "[files][operations]")
{
    FakeFiles files;
    Operations operations(files, "/home");
    OpResult first = operations.NewFolder("/home");
    CHECK(first.Ok());
    CHECK(first.name == "untitled folder");
    OpResult second = operations.NewFolder("/home");
    CHECK(second.name == "untitled folder 2");
    CHECK(files.Has("/home/untitled folder 2"));
    CHECK(files.unlinked.empty());
}

TEST_CASE("new folder refuses the trash, the system and a folder that is gone",
          "[files][operations]")
{
    FakeFiles files;
    files.AddDir("/system");
    files.AddDir("/proc");
    files.AddDir("/home/.trash/files");
    Operations operations(files, "/home");
    CHECK(operations.NewFolder("/home/.trash/files").failure == Failure::Protected);
    CHECK(operations.NewFolder("/home/.trash").failure == Failure::Protected);
    CHECK(operations.NewFolder("/system").failure == Failure::Protected);
    CHECK(operations.NewFolder("/proc").failure == Failure::Protected);
    CHECK(operations.NewFolder("relative").failure == Failure::Protected);
    CHECK(operations.NewFolder("/home/gone").failure == Failure::Changed);
}

TEST_CASE("rename refuses the names it must", "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/a", "a");
    files.AddFile("/home/b", "b");
    Operations operations(files, "/home");
    const Subject a = Shown(files, "/home", "a");
    CHECK(operations.Rename(a, "").failure == Failure::BadName);
    CHECK(operations.Rename(a, "/").failure == Failure::BadName);
    CHECK(operations.Rename(a, ".").failure == Failure::BadName);
    CHECK(operations.Rename(a, "..").failure == Failure::BadName);
    CHECK(operations.Rename(a, "x/y").failure == Failure::BadName);
    CHECK(operations.Rename(a, std::string("x\0y", 3)).failure == Failure::BadName);
    CHECK(operations.Rename(a, std::string(256, 'n')).failure == Failure::NameTooLong);
    CHECK(operations.Rename(a, "b").failure == Failure::Exists);
    CHECK(files.Data("/home/a") == "a");
    CHECK(files.Data("/home/b") == "b");
}

TEST_CASE("rename moves the node and takes the name it was given", "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/a", "payload");
    files.AddDir("/home/d");
    files.AddFile("/home/d/in", "inner");
    Operations operations(files, "/home");
    OpResult renamed = operations.Rename(Shown(files, "/home", "a"), "caf\xc3\xa9");
    CHECK(renamed.Ok());
    CHECK(renamed.name == "caf\xc3\xa9");
    CHECK_FALSE(files.Has("/home/a"));
    CHECK(files.Data("/home/caf\xc3\xa9") == "payload");
    CHECK(operations.Rename(Shown(files, "/home", "d"), "e").Ok());
    CHECK(files.Data("/home/e/in") == "inner");
    CHECK(operations.Rename(Shown(files, "/home", "e"), "e").Ok());
    CHECK(files.unlinked.empty());
}

TEST_CASE("rename refuses the places it must", "[files][operations]")
{
    FakeFiles files;
    files.AddDir("/system/x");
    files.AddDir("/proc");
    files.AddDir("/mnt/usb");
    files.AddDir("/home/.trash/files");
    files.AddFile("/home/f", "");
    files.mounts.insert("/mnt/usb");
    Operations operations(files, "/home");
    CHECK(operations.Rename(Shown(files, "/", "system"), "s2").failure == Failure::Protected);
    CHECK(operations.Rename(Shown(files, "/system", "x"), "y").failure == Failure::Protected);
    CHECK(operations.Rename(Shown(files, "/", "proc"), "p2").failure == Failure::Protected);
    CHECK(operations.Rename(Shown(files, "/mnt", "usb"), "u2").failure == Failure::Protected);
    CHECK(operations.Rename(Shown(files, "/", "home"), "h2").failure == Failure::Protected);
    CHECK(operations.Rename(Shown(files, "/home", ".trash"), "t").failure == Failure::Protected);
    CHECK(operations.Rename(Shown(files, "/home", "f"), ".trash").failure == Failure::Protected);
    CHECK(files.Has("/system/x"));
    CHECK(files.Has("/home/f"));
}

TEST_CASE("a file swapped after the listing is refused: changed, look again", "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/a", "payload");
    Operations operations(files, "/home");
    const Subject shown = Shown(files, "/home", "a");
    files.Swap("/home/a");
    CHECK(operations.Rename(shown, "b").failure == Failure::Changed);
    CHECK(operations.MoveToTrash(shown, Date).failure == Failure::Changed);
    CHECK(files.Has("/home/a"));
    CHECK_FALSE(files.Has("/home/b"));
    CHECK_FALSE(files.Has("/home/.trash"));
    CHECK(std::string(Describe(Failure::Changed)).find("Look again") != std::string::npos);

    files.nodes.erase("/home/a");
    CHECK(operations.Rename(shown, "b").failure == Failure::Changed);
    CHECK(operations.MoveToTrash(shown, Date).failure == Failure::Changed);

    files.AddDir("/home/a");
    CHECK(operations.MoveToTrash(shown, Date).failure == Failure::Changed);
    CHECK(files.Has("/home/a"));
}

TEST_CASE("a link to the trash or to the system is not a way in", "[files][operations]")
{
    for (const char* place : {"/home/.trash/files", "/home/.trash", "/system", "/proc"})
    {
        CAPTURE(place);
        FakeFiles files;
        files.AddDir("/system");
        files.AddFile("/system/y", "system");
        files.AddFile("/home/.trash/files/x", "kept");
        files.AddDir("/proc");
        files.AddFile("/proc/x", "proc");
        files.AddLink("/home/ln", place);
        Operations operations(files, "/home");
        const std::string inside = std::string(place) == "/home/.trash" ? "files" : "x";
        const std::string name = std::string(place) == "/system" ? "y" : inside;
        Subject subject;
        subject.folder = "/home/ln";
        subject.name = name;
        subject.shown = files.InfoOf("/home/ln/" + name);
        REQUIRE(subject.shown.node != 0);

        CHECK(operations.Rename(subject, "renamed").failure == Failure::Protected);
        CHECK(operations.MoveToTrash(subject, Date).failure == Failure::Protected);
        CHECK(operations.NewFolder("/home/ln").failure == Failure::Protected);
        CHECK(files.Has("/system/y"));
        CHECK(files.Has("/home/.trash/files/x"));
        CHECK_FALSE(files.Has("/home/ln/renamed"));
        CHECK_FALSE(files.Has(std::string(place) + "/renamed"));
        CHECK_FALSE(files.Has(std::string(place) + "/untitled folder"));
        CHECK(files.unlinked.empty());
        CHECK(files.Has("/home/ln"));
    }
}

TEST_CASE("a link to an ordinary folder acts in that folder, a dangling one is refused",
          "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/sub/a", "a");
    files.AddLink("/home/ln", "/home/sub");
    files.AddLink("/home/dangling", "/home/gone");
    Operations operations(files, "/home");
    Subject subject;
    subject.folder = "/home/ln";
    subject.name = "a";
    subject.shown = files.InfoOf("/home/ln/a");
    CHECK(operations.Rename(subject, "b").Ok());
    CHECK(files.Has("/home/sub/b"));
    CHECK(operations.NewFolder("/home/dangling").failure == Failure::Changed);
    subject.folder = "/home/dangling";
    CHECK(operations.MoveToTrash(subject, Date).failure == Failure::Changed);
}

TEST_CASE("a folder that is a link to the trash is put back from as the trash", "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/docs/a", "a");
    Operations operations(files, "/home");
    const OpResult trashed = operations.MoveToTrash(Shown(files, "/home/docs", "a"), Date);
    REQUIRE(trashed.Ok());
    files.AddLink("/home/ln", "/home/.trash/files");
    Subject subject;
    subject.folder = "/home/ln";
    subject.name = trashed.name;
    subject.shown = files.InfoOf("/home/ln/" + trashed.name);
    CHECK(operations.PutBack(subject).Ok());
    CHECK(files.Has("/home/docs/a"));
}

TEST_CASE("a name swapped between the identity check and the call moves the new node, losing "
          "nothing",
          "[files][operations]")
{
    // The check narrows the window; the calls take paths, so it cannot close it.
    FakeFiles files;
    files.AddFile("/home/a", "payload");
    Operations operations(files, "/home");
    const Subject shown = Shown(files, "/home", "a");
    bool swapped = false;
    files.after_lstat = [&](const std::string& path) {
        if (!swapped && path == "/home/a")
        {
            swapped = true;
            files.Swap("/home/a");
        }
    };
    CHECK(operations.Rename(shown, "b").Ok());
    CHECK(swapped);
    CHECK(files.Has("/home/b"));
    CHECK_FALSE(files.Has("/home/a"));
    CHECK(files.CountData("payload") == 1);

    swapped = false;
    files.AddFile("/home/c", "second");
    const Subject other = Shown(files, "/home", "c");
    files.after_lstat = [&](const std::string& path) {
        if (!swapped && path == "/home/c")
        {
            swapped = true;
            files.Swap("/home/c");
        }
    };
    CHECK(operations.MoveToTrash(other, Date).Ok());
    CHECK(swapped);
    CHECK(files.CountData("second") == 1);
    CHECK(files.Has("/home/.trash/files/c"));
    CHECK(files.unlinked.empty());
}

TEST_CASE("move to trash keeps the item and its origin, and put back returns it",
          "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/docs/a.txt", "payload");
    Operations operations(files, "/home");
    OpResult trashed = operations.MoveToTrash(Shown(files, "/home/docs", "a.txt"), Date);
    REQUIRE(trashed.Ok());
    CHECK(trashed.name == "a.txt");
    CHECK_FALSE(files.Has("/home/docs/a.txt"));
    CHECK(files.Data("/home/.trash/files/a.txt") == "payload");
    CHECK(files.Data("/home/.trash/info/a.txt.info").find("path=/home/docs/a.txt") !=
          std::string::npos);

    OpResult back = operations.PutBack(Shown(files, "/home/.trash/files", "a.txt"));
    CHECK(back.Ok());
    CHECK(back.name == "/home/docs/a.txt");
    CHECK(files.Data("/home/docs/a.txt") == "payload");
    CHECK_FALSE(files.Has("/home/.trash/info/a.txt.info"));
    for (const std::string& path : files.unlinked)
    {
        CHECK(UnderTrash(path));
    }
}

TEST_CASE("put back refuses what is not in the trash's folder or changed", "[files][operations]")
{
    FakeFiles files;
    files.AddFile("/home/a", "a");
    Operations operations(files, "/home");
    CHECK(operations.PutBack(Shown(files, "/home", "a")).failure == Failure::Protected);
    REQUIRE(operations.MoveToTrash(Shown(files, "/home", "a"), Date).Ok());
    const Subject item = Shown(files, "/home/.trash/files", "a");
    files.Swap("/home/.trash/files/a");
    CHECK(operations.PutBack(item).failure == Failure::Changed);
    CHECK(files.Has("/home/.trash/files/a"));
    CHECK(operations.PutBack(Shown(files, "/home/.trash/files", "gone")).failure ==
          Failure::Changed);
    Subject odd = item;
    odd.name = "../a";
    CHECK(operations.PutBack(odd).failure == Failure::BadName);
}

TEST_CASE("move to trash refuses the places it must and the trash itself", "[files][operations]")
{
    FakeFiles files;
    files.AddDir("/system");
    files.AddDir("/mnt/usb");
    files.AddFile("/home/f", "");
    files.mounts.insert("/mnt/usb");
    Operations operations(files, "/home");
    REQUIRE(operations.MoveToTrash(Shown(files, "/home", "f"), Date).Ok());
    CHECK(operations.MoveToTrash(Shown(files, "/", "system"), Date).failure == Failure::Protected);
    CHECK(operations.MoveToTrash(Shown(files, "/mnt", "usb"), Date).failure == Failure::Protected);
    CHECK(operations.MoveToTrash(Shown(files, "/home", ".trash"), Date).failure ==
          Failure::Protected);
    CHECK(operations.MoveToTrash(Shown(files, "/home/.trash/files", "f"), Date).failure ==
          Failure::Protected);
    CHECK(operations.MoveToTrash(Shown(files, "/", "home"), Date).failure == Failure::Protected);
    CHECK(files.unlinked.empty());
}

TEST_CASE("a file on another volume gets the sentence and stays where it is", "[files][operations]")
{
    FakeFiles files;
    files.AddDir("/mnt/usb");
    files.SetVolume("/mnt/usb", 2);
    files.AddFile("/mnt/usb/f", "payload");
    Operations operations(files, "/home");
    OpResult result = operations.MoveToTrash(Shown(files, "/mnt/usb", "f"), Date);
    CHECK(result.failure == Failure::OtherVolume);
    CHECK(std::string(Describe(result.failure)) ==
          "This file cannot be moved to the Trash from here");
    CHECK(files.Data("/mnt/usb/f") == "payload");
    CHECK(files.CountData("payload") == 1);
    CHECK_FALSE(files.Has("/home/.trash/info/f.info"));
}

TEST_CASE("a link to a folder is trashed as a link and its target is not touched",
          "[files][operations]")
{
    FakeFiles files;
    files.AddDir("/home/real");
    files.AddFile("/home/real/inner", "inner");
    files.AddLink("/home/ln", "/home/real");
    Operations operations(files, "/home");
    OpResult result = operations.MoveToTrash(Shown(files, "/home", "ln"), Date);
    REQUIRE(result.Ok());
    CHECK(files.nodes["/home/.trash/files/ln"].kind == NodeKind::Link);
    CHECK(files.Data("/home/real/inner") == "inner");
    CHECK_FALSE(files.Has("/home/ln"));
    CHECK(files.unlinked.empty());

    files.AddLink("/home/ln2", "/home/real");
    CHECK(operations.Rename(Shown(files, "/home", "ln2"), "ln3").Ok());
    CHECK(files.nodes["/home/ln3"].kind == NodeKind::Link);
    CHECK(files.Has("/home/real/inner"));
}

TEST_CASE("every refusal has a sentence", "[files][operations]")
{
    const Failure all[] = {Failure::BadName,     Failure::NameTooLong, Failure::Exists,
                           Failure::Changed,     Failure::NotFound,    Failure::Protected,
                           Failure::OtherVolume, Failure::Busy,        Failure::NotSupported,
                           Failure::TooMany,     Failure::TrashBroken, Failure::NoOrigin,
                           Failure::Failed,      Failure::NoSpace,     Failure::ReadOnly,
                           Failure::DriveGone,   Failure::Denied,      Failure::IntoItself,
                           Failure::TooDeep,     Failure::TooLarge,    Failure::NameNotAllowed,
                           Failure::NoLinksHere, Failure::Special,     Failure::OtherDisk,
                           Failure::Cancelled,   Failure::Renamed};
    for (const Failure failure : all)
    {
        CHECK(std::string(Describe(failure)).size() > 5);
    }
    CHECK(std::string(Describe(Failure::None)).empty());
}

namespace
{

// Runs once to count the calls, then once for each call failing alone, on a fresh fake each time.
void Sweep(const std::function<void(FakeFiles&)>& setup,
           const std::function<OpResult(FakeFiles&, Operations&)>& run,
           const std::function<void(FakeFiles&, const OpResult&)>& invariant,
           const std::string& rollback = "")
{
    size_t total = 0;
    {
        FakeFiles files;
        setup(files);
        Operations operations(files, "/home");
        files.calls = 0;
        const OpResult result = run(files, operations);
        CHECK(result.Ok());
        total = files.calls;
    }
    REQUIRE(total > 0);
    for (size_t at = 1; at <= total; ++at)
    {
        FakeFiles files;
        setup(files);
        Operations operations(files, "/home");
        files.calls = 0;
        files.fail_at = at;
        const OpResult result = run(files, operations);
        INFO("call " << at << " of " << total);
        invariant(files, result);
        for (const std::string& path : files.unlinked)
        {
            // Restore undoes its own link at the origin when it cannot unlink the trash's name.
            CHECK((UnderTrash(path) || path == rollback));
        }
    }
}

} // namespace

TEST_CASE("new folder leaves nothing or one folder whichever call fails", "[files][operations]")
{
    Sweep([](FakeFiles&) {},
          [](FakeFiles&, Operations& operations) { return operations.NewFolder("/home"); },
          [](FakeFiles& files, const OpResult& result) {
              CHECK(files.Has("/home/untitled folder") == result.Ok());
          });
}

TEST_CASE("rename leaves the file under one name whichever call fails", "[files][operations]")
{
    Sweep([](FakeFiles& files) { files.AddFile("/home/a", "payload"); },
          [](FakeFiles& files, Operations& operations) {
              return operations.Rename(Shown(files, "/home", "a"), "b");
          },
          [](FakeFiles& files, const OpResult& result) {
              CHECK(files.CountData("payload") == 1);
              CHECK(files.Has("/home/b") == result.Ok());
              CHECK(files.Has("/home/a") == !result.Ok());
          });
}

TEST_CASE("move to trash leaves the item in place or in the trash with its origin",
          "[files][operations]")
{
    Sweep([](FakeFiles& files) { files.AddFile("/home/a", "payload"); },
          [](FakeFiles& files, Operations& operations) {
              return operations.MoveToTrash(Shown(files, "/home", "a"), Date);
          },
          [](FakeFiles& files, const OpResult& result) {
              CHECK(files.CountData("payload") == 1);
              const bool in_trash = files.Has("/home/.trash/files/a");
              CHECK(in_trash == !files.Has("/home/a"));
              CHECK(in_trash == result.Ok());
              if (in_trash)
              {
                  CHECK(files.Has("/home/.trash/info/a.info"));
              }
          });
}

TEST_CASE("put back leaves the item in the trash or at its origin", "[files][operations]")
{
    Sweep(
        [](FakeFiles& files) {
            files.AddFile("/home/.trash/files/a", "payload");
            files.AddFile("/home/.trash/info/a.info", "path=/home/a\ndate=d\n");
        },
        [](FakeFiles& files, Operations& operations) {
            return operations.PutBack(Shown(files, "/home/.trash/files", "a"));
        },
        [](FakeFiles& files, const OpResult&) {
            CHECK(files.CountData("payload") == 1);
            CHECK(files.Has("/home/a") != files.Has("/home/.trash/files/a"));
        },
        "/home/a");
}

TEST_CASE("delete now removes a file and nothing else", "[files][operations][delete]")
{
    FakeFiles files;
    files.AddFile("/home/docs/a.txt", "a");
    files.AddFile("/home/docs/b.txt", "b");
    Operations operations(files, "/home");
    CHECK(operations.DeleteNow(Shown(files, "/home/docs", "a.txt")).Ok());
    CHECK_FALSE(files.Has("/home/docs/a.txt"));
    CHECK(files.Data("/home/docs/b.txt") == "b");
    CHECK(files.unlinked == std::vector<std::string>{"/home/docs/a.txt"});
}

TEST_CASE("delete now takes a folder with everything in it and follows no link",
          "[files][operations][delete]")
{
    FakeFiles files;
    files.AddFile("/home/keep/inner", "keep");
    files.AddFile("/home/tree/one", "1");
    files.AddFile("/home/tree/sub/deep/two", "2");
    files.AddFile("/home/tree/sub/three", "3");
    files.AddDir("/home/tree/empty");
    files.AddLink("/home/tree/to_dir", "/home/keep");
    files.AddLink("/home/tree/sub/to_file", "/home/keep/inner");
    files.AddLink("/home/tree/dangling", "/home/nothing");
    Operations operations(files, "/home");
    const OpResult result = operations.DeleteNow(Shown(files, "/home", "tree"));
    CHECK(result.Ok());
    CHECK_FALSE(files.Has("/home/tree"));
    CHECK_FALSE(files.Has("/home/tree/sub/deep/two"));
    CHECK(files.Data("/home/keep/inner") == "keep");
    for (const std::string& path : files.unlinked)
    {
        CHECK(path.compare(0, 11, "/home/tree/") == 0);
    }
    CHECK(files.unlinked.size() == 6);
}

TEST_CASE("delete now on a link to a folder removes the link only", "[files][operations][delete]")
{
    FakeFiles files;
    files.AddFile("/home/real/inner", "inner");
    files.AddLink("/home/ln", "/home/real");
    Operations operations(files, "/home");
    CHECK(operations.DeleteNow(Shown(files, "/home", "ln")).Ok());
    CHECK_FALSE(files.Has("/home/ln"));
    CHECK(files.Data("/home/real/inner") == "inner");
    CHECK(files.unlinked == std::vector<std::string>{"/home/ln"});
}

TEST_CASE("delete now works on a file of another volume than the trash",
          "[files][operations][delete]")
{
    FakeFiles files;
    files.AddDir("/mnt/usb");
    files.SetVolume("/mnt/usb", 2);
    files.AddFile("/mnt/usb/f", "payload");
    files.SetVolume("/mnt/usb/f", 2);
    files.AddFile("/mnt/usb/d/x", "x");
    files.SetVolume("/mnt/usb/d", 2);
    files.SetVolume("/mnt/usb/d/x", 2);
    Operations operations(files, "/home");
    CHECK(operations.MoveToTrash(Shown(files, "/mnt/usb", "f"), Date).failure ==
          Failure::OtherVolume);
    CHECK(operations.DeleteNow(Shown(files, "/mnt/usb", "f")).Ok());
    CHECK(operations.DeleteNow(Shown(files, "/mnt/usb", "d")).Ok());
    CHECK_FALSE(files.Has("/mnt/usb/f"));
    CHECK_FALSE(files.Has("/mnt/usb/d"));
}

TEST_CASE("delete now refuses the places a trash move refuses", "[files][operations][delete]")
{
    FakeFiles files;
    files.AddFile("/system/x", "x");
    files.AddDir("/proc");
    files.AddFile("/mnt/usb/y", "y");
    files.mounts.insert("/mnt/usb");
    files.AddFile("/home/.trash/files/t", "t");
    files.AddFile("/home/f", "f");
    Operations operations(files, "/home");
    CHECK(operations.DeleteNow(Shown(files, "/", "system")).failure == Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/system", "x")).failure == Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/", "proc")).failure == Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/mnt", "usb")).failure == Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/home", ".trash")).failure == Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/home/.trash/files", "t")).failure ==
          Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/", "home")).failure == Failure::Protected);
    CHECK(operations.DeleteNow(Shown(files, "/home", "f")).Ok());
    CHECK(files.unlinked == std::vector<std::string>{"/home/f"});
    CHECK(files.Has("/system/x"));
    CHECK(files.Has("/mnt/usb/y"));
    CHECK(files.Has("/home/.trash/files/t"));
}

TEST_CASE("delete now does not enter a folder that is another volume's mount",
          "[files][operations][delete]")
{
    FakeFiles files;
    files.AddFile("/home/media/first", "1");
    files.AddFile("/home/media/stick/precious", "p");
    files.SetVolume("/home/media/stick", 2);
    files.SetVolume("/home/media/stick/precious", 2);
    Operations operations(files, "/home");
    const OpResult result = operations.DeleteNow(Shown(files, "/home", "media"));
    CHECK(result.failure == Failure::Protected);
    CHECK(files.Data("/home/media/stick/precious") == "p");
    for (const std::string& path : files.unlinked)
    {
        CHECK(path.compare(0, 18, "/home/media/stick/") != 0);
    }
}

TEST_CASE("delete now refuses a listing that no longer matches", "[files][operations][delete]")
{
    FakeFiles files;
    files.AddFile("/home/a", "a");
    files.AddFile("/home/d/x", "x");
    Operations operations(files, "/home");
    const Subject file = Shown(files, "/home", "a");
    const Subject folder = Shown(files, "/home", "d");
    files.Swap("/home/a");
    CHECK(operations.DeleteNow(file).failure == Failure::Changed);
    files.nodes.erase("/home/d/x");
    files.nodes.erase("/home/d");
    files.AddFile("/home/d", "now a file");
    CHECK(operations.DeleteNow(folder).failure == Failure::Changed);
    CHECK(operations.DeleteNow(Shown(files, "/home", "gone")).failure == Failure::Changed);
    Subject bad = file;
    bad.name = "../a";
    CHECK(operations.DeleteNow(bad).failure == Failure::BadName);
    CHECK(files.unlinked.empty());
    CHECK(files.Has("/home/a"));
}

TEST_CASE("delete now stops at the depth limit and names its other failures",
          "[files][operations][delete]")
{
    {
        FakeFiles files;
        std::string path = "/home/deep";
        for (int level = 0; level < 70; ++level)
        {
            path += "/d";
        }
        files.AddFile(path + "/leaf", "x");
        Operations operations(files, "/home");
        CHECK(operations.DeleteNow(Shown(files, "/home", "deep")).failure == Failure::TooDeep);
        CHECK(files.Has(path + "/leaf"));
    }
    {
        FakeFiles files;
        files.AddFile("/home/a", "a");
        Operations operations(files, "/home");
        const Subject subject = Shown(files, "/home", "a");
        files.volumes[1].read_only = true;
        CHECK(operations.DeleteNow(subject).failure == Failure::ReadOnly);
        CHECK(files.Has("/home/a"));
    }
    // The last call of a successful delete is the unlink; failing it names the reason.
    const auto last_call_fails = [](Error error)
    {
        size_t total = 0;
        {
            FakeFiles files;
            files.AddFile("/home/a", "a");
            Operations operations(files, "/home");
            const Subject subject = Shown(files, "/home", "a");
            files.calls = 0;
            REQUIRE(operations.DeleteNow(subject).Ok());
            total = files.calls;
        }
        FakeFiles files;
        files.AddFile("/home/a", "a");
        Operations operations(files, "/home");
        const Subject subject = Shown(files, "/home", "a");
        files.calls = 0;
        files.fail_at = total;
        files.fail_error = error;
        const Failure failure = operations.DeleteNow(subject).failure;
        CHECK(files.Has("/home/a"));
        return failure;
    };
    CHECK(last_call_fails(Error::Denied) == Failure::Denied);
    CHECK(last_call_fails(Error::Io) == Failure::DriveGone);
    CHECK(last_call_fails(Error::Busy) == Failure::Busy);
    CHECK(last_call_fails(Error::Other) == Failure::Failed);
}

TEST_CASE("delete now leaves nothing outside the item whichever call fails",
          "[files][operations][delete]")
{
    const auto setup = [](FakeFiles& files)
    {
        files.AddFile("/home/keep/inner", "keep");
        files.AddFile("/home/tree/one", "1");
        files.AddFile("/home/tree/sub/two", "2");
        files.AddLink("/home/tree/ln", "/home/keep");
        files.AddFile("/home/other", "o");
    };
    size_t total = 0;
    {
        FakeFiles files;
        setup(files);
        Operations operations(files, "/home");
        files.calls = 0;
        CHECK(operations.DeleteNow(Shown(files, "/home", "tree")).Ok());
        total = files.calls;
    }
    REQUIRE(total > 5);
    for (size_t at = 1; at <= total; ++at)
    {
        FakeFiles files;
        setup(files);
        Operations operations(files, "/home");
        files.calls = 0;
        files.fail_at = at;
        const OpResult result = operations.DeleteNow(Shown(files, "/home", "tree"));
        INFO("call " << at << " of " << total);
        CHECK(files.Data("/home/keep/inner") == "keep");
        CHECK(files.Data("/home/other") == "o");
        CHECK(files.Has("/home/keep"));
        CHECK(files.Has("/home/tree") == !result.Ok());
        for (const std::string& path : files.unlinked)
        {
            CHECK(path.compare(0, 11, "/home/tree/") == 0);
        }
    }
}

TEST_CASE("set mode changes the nine bits and keeps the rest", "[files][operations][mode]")
{
    FakeFiles files;
    files.AddFile("/home/a", "a");
    files.AddDir("/home/d");
    files.nodes["/home/a"].mode = 04644;
    files.nodes["/home/d"].mode = 01755;
    Operations operations(files, "/home");
    CHECK(operations.SetMode(Shown(files, "/home", "a"), 0600).Ok());
    CHECK(files.nodes["/home/a"].mode == 04600);
    CHECK(operations.SetMode(Shown(files, "/home", "d"), 0770).Ok());
    CHECK(files.nodes["/home/d"].mode == 01770);
    // A caller that passes more than nine bits cannot set the set-id bits.
    CHECK(operations.SetMode(Shown(files, "/home", "a"), 06777).Ok());
    CHECK(files.nodes["/home/a"].mode == 04777);
    CHECK(files.unlinked.empty());
}

TEST_CASE("set mode refuses links, other kinds, protected places and a changed listing",
          "[files][operations][mode]")
{
    FakeFiles files;
    files.AddFile("/home/real", "r");
    files.nodes["/home/real"].mode = 0644;
    files.AddLink("/home/ln", "/home/real");
    files.AddOther("/home/dev");
    files.AddFile("/system/x", "x");
    files.AddFile("/home/.trash/files/t", "t");
    files.AddFile("/home/a", "a");
    files.nodes["/home/a"].mode = 0644;
    Operations operations(files, "/home");
    CHECK(operations.SetMode(Shown(files, "/home", "ln"), 0).failure == Failure::NoMode);
    CHECK(operations.SetMode(Shown(files, "/home", "dev"), 0).failure == Failure::NoMode);
    CHECK(operations.SetMode(Shown(files, "/system", "x"), 0).failure == Failure::Protected);
    CHECK(operations.SetMode(Shown(files, "/home/.trash/files", "t"), 0).failure ==
          Failure::Protected);
    const Subject shown = Shown(files, "/home", "a");
    files.Swap("/home/a");
    CHECK(operations.SetMode(shown, 0).failure == Failure::Changed);
    CHECK(files.nodes["/home/real"].mode == 0644);
    CHECK(files.nodes["/home/a"].mode == 0);
    CHECK_FALSE(std::string(Describe(Failure::NoMode)).empty());
}

TEST_CASE("set mode names a read-only disk and one that cannot hold modes",
          "[files][operations][mode]")
{
    FakeFiles files;
    files.AddFile("/home/a", "a");
    files.nodes["/home/a"].mode = 0644;
    Operations operations(files, "/home");
    const Subject subject = Shown(files, "/home", "a");
    files.volumes[1].read_only = true;
    CHECK(operations.SetMode(subject, 0).failure == Failure::ReadOnly);
    files.volumes[1].read_only = false;
    files.volumes[1].kind = VolumeKind::Fat16;
    CHECK(operations.SetMode(subject, 0).failure == Failure::NotSupported);
    CHECK(files.nodes["/home/a"].mode == 0644);
}

TEST_CASE("set mode leaves the old mode or the new one whichever call fails",
          "[files][operations][mode]")
{
    Sweep(
        [](FakeFiles& files)
        {
            files.AddFile("/home/a", "a");
            files.nodes["/home/a"].mode = 0644;
        },
        [](FakeFiles& files, Operations& operations)
        { return operations.SetMode(Shown(files, "/home", "a"), 0600); },
        [](FakeFiles& files, const OpResult& result)
        { CHECK(files.nodes["/home/a"].mode == (result.Ok() ? 0600u : 0644u)); });
}
