#include <catch2/catch_test_macros.hpp>

#include "user/apps/files/copy.h"
#include "user/apps/files/host_files.h"
#include "user/apps/files/model.h"
#include "user/apps/files/operations.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace FeatherOS::FilesApp;
namespace fs = std::filesystem;

namespace
{

// The host has no /proc/mounts to read, so no folder of the test is a mount point.
class TempFiles final : public HostFiles
{
public:
    FeatherOS::Desktop::Trash::Error IsMountPoint(const std::string&, bool* mounted) override
    {
        *mounted = false;
        return FeatherOS::Desktop::Trash::Error::None;
    }
};

class TempHome
{
public:
    TempHome()
    {
        std::string pattern = "/tmp/featheros-files-XXXXXX";
        REQUIRE(mkdtemp(pattern.data()) != nullptr);
        m_root = fs::canonical(pattern);
        fs::create_directory(m_root / "home");
    }
    ~TempHome()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }
    std::string Home() const
    {
        return (m_root / "home").string();
    }
    fs::path At(const std::string& name) const
    {
        return m_root / "home" / name;
    }
    void Write(const std::string& name, const std::string& data) const
    {
        std::ofstream(At(name)) << data;
    }
    static std::string Read(const fs::path& path)
    {
        std::ifstream stream(path);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    }

private:
    fs::path m_root;
};

// The identity is taken here with the host's own lstat, so that a fault in HostFiles::Lstat
// cannot hide itself by agreeing with itself.
Subject Shown(TempFiles&, const std::string& folder, const std::string& name)
{
    Subject subject;
    subject.folder = folder;
    subject.name = name;
    struct stat status;
    REQUIRE(lstat((folder + "/" + name).c_str(), &status) == 0);
    using FeatherOS::Desktop::Trash::NodeKind;
    subject.shown.kind = S_ISDIR(status.st_mode)   ? NodeKind::Directory
                         : S_ISLNK(status.st_mode) ? NodeKind::Link
                         : S_ISREG(status.st_mode) ? NodeKind::File
                                                   : NodeKind::Other;
    subject.shown.node = static_cast<uint64_t>(status.st_ino);
    subject.shown.volume = static_cast<uint64_t>(status.st_dev);
    return subject;
}

} // namespace

TEST_CASE("a real folder: new folder, rename, trash and put back", "[files][operations]")
{
    TempHome home;
    TempFiles files;
    Operations operations(files, home.Home());
    home.Write("a.txt", "payload");

    OpResult made = operations.NewFolder(home.Home());
    REQUIRE(made.Ok());
    CHECK(fs::is_directory(home.At("untitled folder")));
    CHECK(operations.NewFolder(home.Home()).name == "untitled folder 2");

    OpResult renamed = operations.Rename(Shown(files, home.Home(), "a.txt"), "b.txt");
    REQUIRE(renamed.Ok());
    CHECK_FALSE(fs::exists(home.At("a.txt")));
    CHECK(operations.Rename(Shown(files, home.Home(), "b.txt"), "untitled folder").failure ==
          Failure::Exists);

    OpResult trashed = operations.MoveToTrash(Shown(files, home.Home(), "b.txt"), "2026-12-06");
    REQUIRE(trashed.Ok());
    CHECK_FALSE(fs::exists(home.At("b.txt")));
    CHECK(TempHome::Read(home.At(".trash/files/b.txt")) == "payload");
    CHECK(TempHome::Read(home.At(".trash/info/b.txt.info")).find("b.txt") != std::string::npos);

    OpResult back = operations.PutBack(Shown(files, home.At(".trash/files").string(), "b.txt"));
    REQUIRE(back.Ok());
    CHECK(TempHome::Read(home.At("b.txt")) == "payload");
    CHECK_FALSE(fs::exists(home.At(".trash/info/b.txt.info")));
}

TEST_CASE("a real file replaced after the listing is refused and left alone", "[files][operations]")
{
    TempHome home;
    TempFiles files;
    Operations operations(files, home.Home());
    home.Write("a", "first");
    const Subject shown = Shown(files, home.Home(), "a");

    // The other file exists before the rename, so its node number cannot be the old one's.
    home.Write("other", "second");
    fs::rename(home.At("other"), home.At("a"));

    CHECK(operations.MoveToTrash(shown, "d").failure == Failure::Changed);
    CHECK(operations.Rename(shown, "z").failure == Failure::Changed);
    CHECK(TempHome::Read(home.At("a")) == "second");
    CHECK_FALSE(fs::exists(home.At("z")));
    CHECK_FALSE(fs::exists(home.At(".trash")));
}

TEST_CASE("a real link to a folder is moved as a link and its folder is not followed",
          "[files][operations]")
{
    TempHome home;
    TempFiles files;
    Operations operations(files, home.Home());
    fs::create_directory(home.At("real"));
    home.Write("real/inner", "inner");
    fs::create_directory_symlink(home.At("real"), home.At("ln"));

    OpResult trashed = operations.MoveToTrash(Shown(files, home.Home(), "ln"), "d");
    REQUIRE(trashed.Ok());
    CHECK(fs::is_symlink(home.At(".trash/files/ln")));
    CHECK_FALSE(fs::exists(fs::symlink_status(home.At("ln"))));
    CHECK(TempHome::Read(home.At("real/inner")) == "inner");

    fs::create_directory_symlink(home.At("real"), home.At("ln2"));
    REQUIRE(operations.Rename(Shown(files, home.Home(), "ln2"), "ln3").Ok());
    CHECK(fs::is_symlink(home.At("ln3")));
    CHECK(TempHome::Read(home.At("real/inner")) == "inner");

    // A link that points nowhere is still a name that can be trashed.
    fs::create_symlink("/nonexistent/target", home.At("dangling"));
    CHECK(operations.MoveToTrash(Shown(files, home.Home(), "dangling"), "d").Ok());
}

TEST_CASE("a real link to the trash or to a protected folder is not a way in",
          "[files][operations]")
{
    TempHome home;
    TempFiles files;
    Operations operations(files, home.Home());
    home.Write("a", "payload");
    REQUIRE(operations.MoveToTrash(Shown(files, home.Home(), "a"), "d").Ok());
    fs::create_directory_symlink(home.At(".trash/files"), home.At("ln"));
    fs::create_directory_symlink("/dev", home.At("dev"));

    const Subject kept = Shown(files, home.Home() + "/ln", "a");
    CHECK(operations.Rename(kept, "z").failure == Failure::Protected);
    CHECK(operations.MoveToTrash(kept, "d").failure == Failure::Protected);
    CHECK(operations.NewFolder(home.Home() + "/ln").failure == Failure::Protected);
    CHECK(TempHome::Read(home.At(".trash/files/a")) == "payload");
    CHECK_FALSE(fs::exists(home.At(".trash/files/z")));
    CHECK_FALSE(fs::exists(home.At(".trash/files/untitled folder")));
    CHECK(fs::exists(home.At(".trash/info/a.info")));

    const Subject null = Shown(files, home.Home() + "/dev", "null");
    CHECK(operations.Rename(null, "z").failure == Failure::Protected);
    CHECK(operations.MoveToTrash(null, "d").failure == Failure::Protected);
    CHECK(operations.NewFolder(home.Home() + "/dev").failure == Failure::Protected);
    CHECK(fs::exists("/dev/null"));
    CHECK_FALSE(fs::exists("/dev/z"));
}

TEST_CASE("the real model shows a link to a folder by the folder's real name", "[files]")
{
    TempHome home;
    TempFiles files;
    home.Write("a", "a");
    Operations operations(files, home.Home());
    REQUIRE(operations.MoveToTrash(Shown(files, home.Home(), "a"), "d").Ok());
    fs::create_directory_symlink(home.At(".trash/files"), home.At("ln"));
    Model model(files, home.Home());
    model.GoTo(home.Home() + "/ln");
    for (int steps = 0; steps < 100 && model.State() == Listing::Reading; ++steps)
    {
        model.Step();
    }
    CHECK(model.Path() == home.At(".trash/files").string());
    CHECK(model.InTrash());
}

TEST_CASE("the model lists a real folder in steps", "[files]")
{
    TempHome home;
    TempFiles files;
    for (int count = 0; count < 300; ++count)
    {
        home.Write("f" + std::to_string(1000 + count), "x");
    }
    fs::create_directory(home.At("dir"));
    home.Write(".hidden", "");
    Model model(files, home.Home());
    model.GoTo(home.Home());
    int steps = 0;
    while (model.State() == Listing::Reading)
    {
        model.Step();
        ++steps;
    }
    CHECK(steps >= 2);
    REQUIRE(model.Count() == 301);
    CHECK(model.At(0).name == "dir");
    CHECK(model.At(0).is_folder);
    CHECK(model.At(1).name == "f1000");
    CHECK(model.At(1).info.size == 1);
    model.SetShowHidden(true);
    CHECK(model.Count() == 302);
    model.GoTo((fs::path(home.Home()) / "missing").string());
    CHECK(model.State() == Listing::Failed);
}

TEST_CASE("a real exclusive create never touches a name that is taken", "[files][copy]")
{
    using FeatherOS::Desktop::Trash::Error;
    TempHome home;
    HostFiles files;
    home.Write("taken", "keep me");
    fs::create_symlink("nowhere", home.At("dangling"));
    struct stat before;
    REQUIRE(stat(home.At("taken").c_str(), &before) == 0);

    int64_t handle = 0;
    FileInfo created;
    CHECK(files.CreateExclusive(home.At("taken").string(), 0600, &handle, &created) ==
          Error::Exists);
    CHECK(files.CreateExclusive(home.At("dangling").string(), 0600, &handle, &created) ==
          Error::Exists);
    CHECK(files.CreateExclusive(home.At("none/inside").string(), 0600, &handle, &created) ==
          Error::NotFound);

    CHECK(TempHome::Read(home.At("taken")) == "keep me");
    struct stat after;
    REQUIRE(stat(home.At("taken").c_str(), &after) == 0);
    CHECK(after.st_ino == before.st_ino);
    CHECK(after.st_mode == before.st_mode);
    CHECK(fs::is_symlink(home.At("dangling")));
    CHECK_FALSE(fs::exists(home.At("nowhere")));
}

TEST_CASE("real chunked reads and writes, links and modes round-trip", "[files][copy]")
{
    using FeatherOS::Desktop::Trash::Error;
    using FeatherOS::Desktop::Trash::NodeKind;
    TempHome home;
    HostFiles files;
    const std::string path = home.At("file").string();

    int64_t handle = 0;
    FileInfo created;
    REQUIRE(files.CreateExclusive(path, 0640, &handle, &created) == Error::None);
    CHECK(handle != 0);
    CHECK(created.kind == NodeKind::File);
    CHECK(created.size == 0);
    CHECK((created.mode & 0777) == 0640);
    REQUIRE(files.WriteChunk(handle, "hello ", 6) == Error::None);
    REQUIRE(files.WriteChunk(handle, "world", 5) == Error::None);
    REQUIRE(files.CloseFile(handle) == Error::None);
    CHECK(TempHome::Read(home.At("file")) == "hello world");

    FileInfo opened;
    REQUIRE(files.OpenRead(path, &handle, &opened) == Error::None);
    CHECK(opened.node == created.node);
    CHECK(opened.volume == created.volume);
    CHECK(opened.size == 11);
    char buffer[8];
    size_t got = 0;
    std::string text;
    do
    {
        REQUIRE(files.ReadChunk(handle, buffer, sizeof(buffer), &got) == Error::None);
        text.append(buffer, got);
    } while (got != 0);
    CHECK(text == "hello world");
    REQUIRE(files.CloseFile(handle) == Error::None);

    REQUIRE(files.SetMode(path, 0755) == Error::None);
    FileInfo info;
    REQUIRE(files.Lstat(path, &info) == Error::None);
    CHECK((info.mode & 07777) == 0755);

    const std::string link = home.At("link").string();
    REQUIRE(files.MakeLink("../relative/target", link) == Error::None);
    CHECK(files.MakeLink("other", link) == Error::Exists);
    std::string target;
    REQUIRE(files.ReadLink(link, &target) == Error::None);
    CHECK(target == "../relative/target");
    CHECK(files.ReadLink(path, &target) != Error::None);
    CHECK(files.OpenRead(link, &handle, &opened) == Error::NotFound);
    CHECK(files.OpenRead(home.At("missing").string(), &handle, &opened) == Error::NotFound);

    VolumeInfo volume;
    REQUIRE(files.Volume(home.Home(), &volume) == Error::None);
    CHECK(volume.block_bytes != 0);
    CHECK_FALSE(volume.read_only);
    CHECK(files.Volume(home.At("missing").string(), &volume) == Error::NotFound);
}

TEST_CASE("a real create in a folder that refuses writes gives Denied", "[files][copy]")
{
    using FeatherOS::Desktop::Trash::Error;
    if (geteuid() == 0)
    {
        SKIP("root passes the access check");
    }
    TempHome home;
    HostFiles files;
    fs::create_directory(home.At("shut"));
    fs::permissions(home.At("shut"), fs::perms::owner_read | fs::perms::owner_exec);
    int64_t handle = 0;
    FileInfo created;
    CHECK(files.CreateExclusive(home.At("shut/a").string(), 0600, &handle, &created) ==
          Error::Denied);
    fs::permissions(home.At("shut"), fs::perms::owner_all);
}

namespace
{

Failure RealCopy(TempFiles& files, const TempHome& home, const std::vector<std::string>& names,
                 const std::string& destination, CopyJob& job)
{
    Operations operations(files, home.Home());
    std::vector<Subject> items;
    for (const std::string& name : names)
    {
        items.push_back(Shown(files, home.Home(), name));
    }
    return operations.Copy(items, destination, files, {}, &job);
}

size_t RealDrain(CopyJob& job)
{
    size_t steps = 0;
    while (job.Step())
    {
        REQUIRE(++steps < 100000);
    }
    return steps;
}

} // namespace

TEST_CASE("a real copy job copies files, folders, links and modes", "[files][copy]")
{
    TempHome home;
    TempFiles files;
    fs::create_directory(home.At("dst"));
    home.Write("a.txt", "payload");
    fs::permissions(home.At("a.txt"), fs::perms::owner_read | fs::perms::owner_write |
                                          fs::perms::group_read);
    fs::create_directory(home.At("tree"));
    home.Write("tree/inner", std::string(200000, 'z'));
    fs::create_symlink("inner", home.At("tree/ln"));
    fs::create_symlink("nowhere", home.At("tree/dangling"));

    CopyJob job;
    REQUIRE(RealCopy(files, home, {"a.txt", "tree"}, home.At("dst").string(), job) ==
            Failure::None);
    RealDrain(job);
    CHECK(job.Progress().state == CopyState::Done);
    CHECK(TempHome::Read(home.At("dst/a.txt")) == "payload");
    CHECK(fs::status(home.At("dst/a.txt")).permissions() ==
          fs::status(home.At("a.txt")).permissions());
    CHECK(TempHome::Read(home.At("dst/tree/inner")) == std::string(200000, 'z'));
    CHECK(fs::is_symlink(home.At("dst/tree/ln")));
    CHECK(fs::read_symlink(home.At("dst/tree/ln")) == "inner");
    CHECK(fs::read_symlink(home.At("dst/tree/dangling")) == "nowhere");
    CHECK(job.Results()[0].whole);
    CHECK(job.Results()[1].whole);
}

TEST_CASE("a real copy into a taken name keeps the old bytes", "[files][copy]")
{
    TempHome home;
    TempFiles files;
    home.Write("a.txt", "new");
    fs::create_directory(home.At("dst"));
    home.Write("dst/a.txt", "old");
    CopyJob job;
    REQUIRE(RealCopy(files, home, {"a.txt"}, home.At("dst").string(), job) == Failure::None);
    RealDrain(job);
    CHECK(TempHome::Read(home.At("dst/a.txt")) == "old");
    CHECK(TempHome::Read(home.At("dst/a copy.txt")) == "new");
    CHECK(job.Results()[0].made == "a copy.txt");
}

TEST_CASE("a real copy of a folder into itself is refused", "[files][copy]")
{
    TempHome home;
    TempFiles files;
    fs::create_directories(home.At("a/sub"));
    home.Write("a/f", "f");
    fs::create_symlink(home.At("a/sub"), home.At("ln"));
    CopyJob job;
    CHECK(RealCopy(files, home, {"a"}, home.At("a").string(), job) == Failure::IntoItself);
    CHECK(RealCopy(files, home, {"a"}, home.At("a/sub").string(), job) == Failure::IntoItself);
    CHECK(RealCopy(files, home, {"a"}, home.At("ln").string(), job) == Failure::IntoItself);
    CHECK_FALSE(fs::exists(home.At("a/sub/a")));
}

TEST_CASE("a real copy into a folder that refuses writes stops with Denied", "[files][copy]")
{
    if (geteuid() == 0)
    {
        SKIP("root passes the access check");
    }
    TempHome home;
    TempFiles files;
    home.Write("a.txt", "x");
    fs::create_directory(home.At("shut"));
    fs::permissions(home.At("shut"), fs::perms::owner_read | fs::perms::owner_exec);
    CopyJob job;
    const Failure started = RealCopy(files, home, {"a.txt"}, home.At("shut").string(), job);
    if (started == Failure::None)
    {
        RealDrain(job);
        CHECK(job.Progress().state == CopyState::Stopped);
        CHECK(job.Stop() == Failure::Denied);
    }
    else
    {
        CHECK(started == Failure::Denied);
    }
    fs::permissions(home.At("shut"), fs::perms::owner_all);
    CHECK_FALSE(fs::exists(home.At("shut/a.txt")));
}

TEST_CASE("a real copy cancelled in the middle of a file leaves no partial file",
          "[files][copy]")
{
    TempHome home;
    TempFiles files;
    home.Write("big", std::string(1000000, 'q'));
    fs::create_directory(home.At("dst"));
    CopyJob job;
    REQUIRE(RealCopy(files, home, {"big"}, home.At("dst").string(), job) == Failure::None);
    while (job.Step() && job.Progress().bytes_done == 0)
    {
    }
    REQUIRE(job.Progress().bytes_done > 0);
    REQUIRE(job.Progress().bytes_done < 1000000);
    job.Cancel();
    RealDrain(job);
    CHECK(job.Progress().state == CopyState::Cancelled);
    CHECK_FALSE(fs::exists(home.At("dst/big")));
    CHECK(TempHome::Read(home.At("big")) == std::string(1000000, 'q'));
}

TEST_CASE("files real: Replace swaps a file or a full folder on a real disk", "[files][move]")
{
    TempHome temp;
    fs::create_directories(temp.At("a/dir"));
    fs::create_directories(temp.At("b/dir/deep"));
    temp.Write("a/x", "new");
    temp.Write("b/x", "old");
    temp.Write("a/dir/inner", "new inner");
    temp.Write("b/dir/deep/kept", "old inner");
    TempFiles files;
    Operations operations(files, temp.Home());
    for (const char* name : {"x", "dir"})
    {
        const Subject subject = Shown(files, temp.At("a").string(), name);
        const Subject old = Shown(files, temp.At("b").string(), name);
        const OpResult result =
            operations.Move(subject, temp.At("b").string(), OnClash::Replace, old.shown);
        INFO(name << ": " << Describe(result.failure));
        REQUIRE(result.Ok());
        CHECK_FALSE(fs::exists(temp.At("a") / name));
    }
    CHECK(TempHome::Read(temp.At("b/x")) == "new");
    CHECK(TempHome::Read(temp.At("b/dir/inner")) == "new inner");
    CHECK_FALSE(fs::exists(temp.At("b/dir/deep")));
    CHECK_FALSE(fs::exists(temp.At("b/.replaced-1")));
}
