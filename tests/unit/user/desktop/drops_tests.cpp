#include <catch2/catch_test_macros.hpp>

#include "user/apps/files/host_files.h"
#include "user/desktop/shell/dock_model.h"
#include "user/desktop/shell/drops.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;

namespace
{

struct Folder
{
    std::string path;

    Folder()
    {
        std::string name = (std::filesystem::temp_directory_path() / "fdrop-XXXXXX").string();
        REQUIRE(mkdtemp(name.data()) != nullptr);
        path = std::filesystem::canonical(name).string();
    }
    ~Folder()
    {
        std::filesystem::remove_all(path);
    }

    UI::FileListEntry Write(const std::string& name, const std::string& contents) const
    {
        const std::string file = path + "/" + name;
        FILE* out = std::fopen(file.c_str(), "wb");
        REQUIRE(out != nullptr);
        std::fwrite(contents.data(), 1, contents.size(), out);
        std::fclose(out);
        return Entry(file);
    }

    static UI::FileListEntry Entry(const std::string& file)
    {
        struct stat status = {};
        REQUIRE(lstat(file.c_str(), &status) == 0);
        return {static_cast<uint64_t>(status.st_dev), static_cast<uint64_t>(status.st_ino), file};
    }
};

// The host has no /proc/mounts.
class NoMounts final : public FeatherOS::FilesApp::HostFiles
{
public:
    Trash::Error IsMountPoint(const std::string&, bool* mounted) override
    {
        *mounted = false;
        return Trash::Error::None;
    }
};

} // namespace

TEST_CASE("drops: the dock takes files on the Trash and on the apps that open them", "[dock][drag]")
{
    DockItem item;
    item.kind = DockKind::Trash;
    CHECK(DockDropAction(item, Wire::ClipboardKind::Files, 1) == Wire::DragMove);
    CHECK(DockDropAction(item, Wire::ClipboardKind::Text, 1) == 0);

    item.kind = DockKind::App;
    item.registered = true;
    item.id = "notes";
    CHECK(DockDropAction(item, Wire::ClipboardKind::Files, 1) == Wire::DragCopy);
    CHECK(DockDropAction(item, Wire::ClipboardKind::Files, 9) == 0);
    item.id = "files";
    CHECK(DockDropAction(item, Wire::ClipboardKind::Files, 1) == 0);
    // A program that was not launched only calls itself Viewer.
    item.id = "viewer";
    item.launched = false;
    CHECK(DockDropAction(item, Wire::ClipboardKind::Files, 1) == 0);
}

TEST_CASE("drops: documents open only for the app that takes their type", "[dock][drag]")
{
    const Folder folder;
    const UI::FileListEntry text = folder.Write("a.txt", "words");
    const UI::FileListEntry picture = folder.Write("b.png", "\x89PNG\r\n\x1a\nrest");
    Session::LaunchWith with;
    std::string failed;

    CHECK(OpenDocuments({text}, "notes", &with, &failed) == DocumentDrop::Ready);
    REQUIRE(with.documents.size() == 1);
    CHECK(with.documents[0].path == text.path);
    CHECK(with.documents[0].descriptor >= 0);
    CloseDocuments(with);
    CHECK(with.documents.empty());

    CHECK(OpenDocuments({picture}, "viewer", &with, &failed) == DocumentDrop::Ready);
    CloseDocuments(with);

    // One that does not fit opens none of them.
    CHECK(OpenDocuments({text, picture}, "notes", &with, &failed) == DocumentDrop::NotTaken);
    CHECK(with.documents.empty());
    CHECK(failed == "b.png");

    CHECK(OpenDocuments({Folder::Entry(folder.path)}, "notes", &with, &failed) ==
          DocumentDrop::NotTaken);

    UI::FileListEntry other = text;
    other.node += 1;
    CHECK(OpenDocuments({other}, "notes", &with, &failed) == DocumentDrop::Changed);

    const std::string link = folder.path + "/link.txt";
    REQUIRE(symlink(text.path.c_str(), link.c_str()) == 0);
    CHECK(OpenDocuments({Folder::Entry(link)}, "notes", &with, &failed) != DocumentDrop::Ready);
    CHECK(with.documents.empty());
}

TEST_CASE("drops: nothing in the Library is opened for a confined app", "[dock][drag]")
{
    const Folder folder;
    REQUIRE(mkdir((folder.path + "/Library").c_str(), 0700) == 0);
    const UI::FileListEntry secret = folder.Write("Library/a.txt", "words");
    REQUIRE(symlink((folder.path + "/Library").c_str(), (folder.path + "/alias").c_str()) == 0);
    const UI::FileListEntry aliased = Folder::Entry(folder.path + "/alias/a.txt");
    Session::LaunchWith with;
    std::string failed;
    for (const UI::FileListEntry& entry : {secret, aliased})
    {
        CHECK(OpenDocuments({entry}, "notes", &with, &failed, folder.path) ==
              DocumentDrop::Unreadable);
        CHECK(with.documents.empty());
    }
    CHECK(OpenDocuments({secret}, "notes", &with, &failed) == DocumentDrop::Ready);
    CloseDocuments(with);
}

TEST_CASE("drops: the Trash takes what the source meant and nothing else", "[dock][drag]")
{
    const Folder folder;
    const std::string home = folder.path + "/home";
    REQUIRE(mkdir(home.c_str(), 0700) == 0);
    const UI::FileListEntry kept = folder.Write("home/kept.txt", "a");
    const UI::FileListEntry moved = folder.Write("home/moved.txt", "b");
    UI::FileListEntry stale = kept;
    stale.node += 1;
    NoMounts files;

    const FileDrop done =
        TrashDropped(files, home, {stale, moved}, "2026-12-13T00:00:00");
    CHECK(done.moved == 1);
    CHECK(done.failed == "kept.txt");
    CHECK(done.reason == "It changed since the drag started");
    CHECK(access(kept.path.c_str(), F_OK) == 0);
    CHECK(access(moved.path.c_str(), F_OK) != 0);
    CHECK(access((home + "/.trash/files/moved.txt").c_str(), F_OK) == 0);

    // The home itself is above the trash.
    const FileDrop refused =
        TrashDropped(files, home, {Folder::Entry(home)}, "2026-12-13T00:00:00");
    CHECK(refused.moved == 0);
    CHECK_FALSE(refused.reason.empty());
}

TEST_CASE("drops: Home takes a file by moving it and keeps both of a name", "[desk][drag]")
{
    const Folder folder;
    const std::string home = folder.path + "/home";
    REQUIRE(mkdir(home.c_str(), 0700) == 0);
    folder.Write("home/a.txt", "old");
    const UI::FileListEntry moved = folder.Write("a.txt", "new");
    UI::FileListEntry stale = folder.Write("b.txt", "b");
    ++stale.node;

    NoMounts files;
    const FileDrop done = MoveDropped(files, home, {stale, moved});
    CHECK(done.moved == 1);
    CHECK(done.failed == "b.txt");
    CHECK(access(stale.path.c_str(), F_OK) == 0);
    CHECK(access(moved.path.c_str(), F_OK) != 0);
    CHECK(std::filesystem::file_size(home + "/a.txt") == 3);
    CHECK(std::distance(std::filesystem::directory_iterator(home),
                        std::filesystem::directory_iterator()) == 2);
}

TEST_CASE("drops: a folder is offered for copying only", "[desk][drag]")
{
    const Folder folder;
    const std::optional<UI::DragData> data = FolderDrag(folder.path);
    REQUIRE(data.has_value());
    CHECK(data->kind == Wire::ClipboardKind::Files);
    CHECK(data->actions == Wire::DragCopy);
    std::vector<UI::FileListEntry> entries;
    REQUIRE(UI::DecodeFileList(data->bytes, &entries));
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].path == folder.path);
    CHECK_FALSE(FolderDrag(folder.path + "/none").has_value());
}
