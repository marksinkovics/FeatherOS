#include <catch2/catch_test_macros.hpp>

#include "user/apps/files/host_files.h"
#include "user/apps/files/model.h"
#include "user/apps/files/operations.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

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
