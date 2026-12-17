#include <catch2/catch_test_macros.hpp>

#include "files_fake.h"
#include "user/apps/files/model.h"
#include "user/apps/files/places.h"

#include <string>
#include <vector>

using namespace FeatherOS::FilesApp;
using namespace FeatherOS::FilesApp::Testing;

namespace
{

void ReadAll(Model& model)
{
    for (int steps = 0; steps < 1000 && model.State() == Listing::Reading; ++steps)
    {
        model.Step();
    }
}

std::vector<std::string> Names(const Model& model)
{
    std::vector<std::string> names;
    for (size_t index = 0; index < model.Count(); ++index)
    {
        names.push_back(model.At(index).name);
    }
    return names;
}

} // namespace

TEST_CASE("folders come first, then names with case folded", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/b.txt", "");
    files.AddFile("/home/B.txt", "");
    files.AddDir("/home/zeta");
    files.AddDir("/home/alpha");
    files.AddFile("/home/a.txt", "");
    Model model(files, "/home");
    model.GoTo("/home");
    ReadAll(model);
    CHECK(model.State() == Listing::Done);
    CHECK(Names(model) ==
          std::vector<std::string>{"alpha", "zeta", "a.txt", "B.txt", "b.txt"});
    CHECK(model.At(0).is_folder);
    CHECK_FALSE(model.At(2).is_folder);
}

namespace
{

void FillSorted(FakeFiles& files)
{
    files.AddDir("/home/zeta");
    files.AddDir("/home/Alpha");
    files.AddFile("/home/big", std::string(300, 'x'));
    files.AddFile("/home/Mid", std::string(20, 'x'));
    files.AddFile("/home/tiny", "x");
    files.AddFile("/home/same", "x");
    files.nodes["/home/big"].modified = 100;
    files.nodes["/home/Mid"].modified = 300;
    files.nodes["/home/tiny"].modified = 200;
    files.nodes["/home/same"].modified = 200;
}

} // namespace

TEST_CASE("files F3: the sort key and direction order files, folders stay first", "[files]")
{
    FakeFiles files;
    FillSorted(files);
    Model model(files, "/home");
    model.GoTo("/home");
    ReadAll(model);
    using Names3 = std::vector<std::string>;
    CHECK(Names(model) == Names3{"Alpha", "zeta", "big", "Mid", "same", "tiny"});

    model.SetSort(SortKey::Name, true);
    CHECK(Names(model) == Names3{"zeta", "Alpha", "tiny", "same", "Mid", "big"});

    model.SetSort(SortKey::Size, false);
    CHECK(Names(model) == Names3{"Alpha", "zeta", "same", "tiny", "Mid", "big"});
    model.SetSort(SortKey::Size, true);
    CHECK(Names(model) == Names3{"Alpha", "zeta", "big", "Mid", "same", "tiny"});

    model.SetSort(SortKey::Modified, false);
    CHECK(Names(model) == Names3{"Alpha", "zeta", "big", "same", "tiny", "Mid"});
    model.SetSort(SortKey::Modified, true);
    CHECK(Names(model) == Names3{"Alpha", "zeta", "Mid", "same", "tiny", "big"});
    CHECK(model.Sort() == SortKey::Modified);
    CHECK(model.SortDescending());
}

TEST_CASE("files F3: the selection is a name and survives a sort", "[files]")
{
    FakeFiles files;
    FillSorted(files);
    Model model(files, "/home");
    model.GoTo("/home");
    ReadAll(model);
    model.Select("Mid");
    CHECK(model.SelectedIndex() == 3);
    model.SetSort(SortKey::Size, false);
    CHECK(model.SelectedIndex() == 4);
}

TEST_CASE("hidden names are off until asked for", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/.profile", "");
    files.AddFile("/home/visible", "");
    files.AddDir("/home/.config");
    Model model(files, "/home");
    model.GoTo("/home");
    ReadAll(model);
    CHECK(Names(model) == std::vector<std::string>{"visible"});
    model.SetShowHidden(true);
    CHECK(Names(model) == std::vector<std::string>{".config", ".profile", "visible"});
    model.SetShowHidden(false);
    CHECK(model.Count() == 1);
}

TEST_CASE("one item is selected, by name, and it survives a listing and a hidden toggle", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/.hidden", "");
    files.AddFile("/home/a", "");
    files.AddFile("/home/b", "");
    Model model(files, "/home");
    model.GoTo("/home");
    ReadAll(model);
    CHECK(model.Selected() == nullptr);
    model.Select("b");
    REQUIRE(model.Selected() != nullptr);
    CHECK(model.Selected()->name == "b");
    CHECK(model.SelectedIndex() == 1);
    files.AddFile("/home/0", "");
    model.Reload();
    ReadAll(model);
    CHECK(model.Selected()->name == "b");
    CHECK(model.SelectedIndex() == 2);
    model.Select(".hidden");
    CHECK(model.Selected() == nullptr);
    model.SetShowHidden(true);
    CHECK(model.Selected() != nullptr);
    model.GoTo("/");
    CHECK(model.Selected() == nullptr);
    model.Select("a");
    model.ClearSelection();
    CHECK(model.SelectedIndex() == -1);
}

TEST_CASE("history goes back and forward and a new place clears the forward ones", "[files]")
{
    FakeFiles files;
    files.AddDir("/home/a");
    files.AddDir("/home/b");
    Model model(files, "/home");
    CHECK_FALSE(model.CanBack());
    CHECK_FALSE(model.Back());
    model.GoTo("/home/a");
    model.GoTo("/home/b");
    CHECK(model.Path() == "/home/b");
    CHECK(model.Back());
    CHECK(model.Path() == "/home/a");
    CHECK(model.CanForward());
    CHECK(model.Back());
    CHECK(model.Path() == "/home");
    CHECK_FALSE(model.CanBack());
    CHECK(model.Forward());
    CHECK(model.Path() == "/home/a");
    model.GoTo("/home/b");
    CHECK_FALSE(model.CanForward());
    CHECK_FALSE(model.Forward());
    model.GoTo("/home/b");
    CHECK(model.Back());
    CHECK(model.Path() == "/home/a");
}

TEST_CASE("the history keeps 64 places", "[files]")
{
    FakeFiles files;
    files.AddDir("/home/a");
    files.AddDir("/home/b");
    Model model(files, "/home");
    for (int count = 0; count < 100; ++count)
    {
        model.GoTo(count % 2 == 0 ? "/home/a" : "/home/b");
    }
    int back = 0;
    while (model.Back())
    {
        ++back;
    }
    CHECK(back == static_cast<int>(MaxHistory));
}

TEST_CASE("up goes to the parent and stops at the root", "[files]")
{
    FakeFiles files;
    files.AddDir("/home/a/b");
    Model model(files, "/home/a/b");
    model.GoTo("/home/a/b");
    CHECK(model.Up());
    CHECK(model.Path() == "/home/a");
    CHECK(model.Up());
    CHECK(model.Up());
    CHECK(model.Path() == "/");
    CHECK_FALSE(model.Up());
}

TEST_CASE("the trash is a place of its own", "[files]")
{
    FakeFiles files;
    files.AddDir("/home/.trash/files");
    files.AddFile("/home/.trash/files/x", "");
    Model model(files, "/home");
    model.GoTo("/home");
    CHECK_FALSE(model.InTrash());
    model.GoTo("/home/.trash/files");
    CHECK(model.InTrash());
    ReadAll(model);
    CHECK(Names(model) == std::vector<std::string>{"x"});
}

TEST_CASE("a folder is read 256 names a step and 10 000 are kept", "[files]")
{
    FakeFiles files;
    files.AddDir("/home/big");
    for (int count = 0; count < 10050; ++count)
    {
        files.AddFile("/home/big/f" + std::to_string(100000 + count), "");
    }
    Model model(files, "/home");
    model.GoTo("/home/big");
    int steps = 0;
    size_t before = 0;
    while (model.State() == Listing::Reading)
    {
        model.Step();
        ++steps;
        CHECK(model.Count() - before <= NamesPerStep);
        before = model.Count();
    }
    CHECK(steps >= 10000 / 256);
    CHECK(model.State() == Listing::Done);
    CHECK(model.Count() == MaxItems);
    CHECK(model.More());
    CHECK(model.At(0).name == "f100000");
    CHECK(files.closed.count(1) == 1);
}

TEST_CASE("a folder that cannot be opened or read fails with its cause", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/a", "");
    Model model(files, "/home");
    model.GoTo("/nowhere");
    CHECK(model.State() == Listing::Failed);
    CHECK(model.Cause() == FeatherOS::Desktop::Trash::Error::NotFound);
    CHECK(model.Count() == 0);

    files.calls = 0;
    files.fail_at = 3;
    model.GoTo("/home");
    CHECK(model.State() == Listing::Reading);
    model.Step();
    CHECK(model.State() == Listing::Failed);
    CHECK(files.closed.count(1) == 1);
    CHECK(model.Step() == Listing::Failed);
}

TEST_CASE("a name that is gone by its lstat is left out and one with bad bytes is kept", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/a", "");
    files.AddFile(std::string("/home/bad\xff\xfe", 11), "");
    files.AddFile("/home/gone", "");
    Model model(files, "/home");
    model.GoTo("/home");
    files.nodes.erase("/home/gone");
    ReadAll(model);
    REQUIRE(model.Count() == 2);
    CHECK(model.At(0).name == "a");
    CHECK(model.At(1).name == std::string("bad\xff\xfe", 5));
    CHECK(model.At(1).display.Size() == 5);
}

TEST_CASE("places are the fixed ones and a row for each mounted volume", "[files]")
{
    const std::string mounts =
        "none / ext2 rw 0 0\n"
        "proc /proc proc rw 0 0\n"
        "devpts /dev/pts devpts rw 0 0\n"
        "tmp /tmp tmpfs rw 0 0\n"
        "usb0 /mnt/usb fat16 rw 0 0\n"
        "usb0 /mnt/usb fat16 rw 0 0\n"
        "bad ../up ext2 rw 0 0\n"
        "oneword\n"
        "disk2 /media/two ext4 ro 0 0\n";
    CHECK(VolumePoints(mounts) == std::vector<std::string>{"/mnt/usb", "/media/two"});
    const std::vector<Place> places = BuildPlaces("/home/mark", mounts, "");
    REQUIRE(places.size() == 8);
    CHECK(places[0].label == "Home");
    CHECK(places[0].path == "/home/mark");
    CHECK(places[1].path == "/");
    CHECK(places[2].path == "/system");
    CHECK(places[3].path == "/bin");
    CHECK(places[4].path == "/tmp");
    CHECK(places[5].kind == PlaceKind::Trash);
    CHECK(places[5].path == "/home/mark/.trash/files");
    CHECK(places[6].label == "usb");
    CHECK(places[6].kind == PlaceKind::Volume);
    CHECK(places[7].path == "/media/two");
    CHECK(BuildPlaces("/home/mark", "", "").size() == 6);
}

TEST_CASE("a volume row has its type and mode, the detail adds the free space", "[files]")
{
    const std::string mounts =
        "none / ext2 rw 0 0\n"
        "stick /media/stick fat16 rw 0 0\n"
        "cd /media/cd iso9660 ro 0 0\n"
        "short /media/short\n";
    const std::vector<Volume> volumes = Volumes(mounts);
    REQUIRE(volumes.size() == 3);
    CHECK(volumes[0].type == "fat16");
    CHECK_FALSE(volumes[0].read_only);
    CHECK(volumes[1].read_only);
    CHECK(volumes[2].type.empty());

    const std::vector<Place> places = BuildPlaces("/home/mark", mounts, "");
    REQUIRE(places.size() == 9);
    CHECK(RowText(places[6]) == "stick");
    CHECK(RowText(places[7]) == "cd (ro)");
    CHECK(RowText(places[0]) == "Home");
    CHECK(places[6] == BuildPlaces("/home/mark", mounts, "")[6]);
    CHECK_FALSE(places[6] == places[7]);

    CHECK(VolumeDetail(places[6], nullptr) == "fat16");
    const uint64_t free_bytes = 3 * 1024 * 1024;
    CHECK(VolumeDetail(places[7], &free_bytes) == "iso9660, read-only\n3.0 MiB free");
    CHECK(VolumeDetail(places[8], nullptr) == "volume");
}

TEST_CASE("a volume's disk is the removable disk its source is listed under", "[files][eject]")
{
    const std::string partitions =
        "vda    170000 512 virtio\n"
        "vda1   130000 512 ext4\n"
        "vda2   16384 512 fat16\n"
        "sda    4096 512 usb removable rw\n"
        "sda1   4096 512 fat16\n"
        "sdb    4096 512 usb removable ro ejected\n"
        "sdb1   4096 512 fat16\n"
        "sdc    4096 512 usb\n"
        "sdc1   4096 512 fat16\n"
        "sdd    2048 512 usb removable ro\n"
        "sdd1   2048 512 ext2\n";
    CHECK(RemovableDiskOf(partitions, "sda1") == "sda");
    CHECK(RemovableDiskOf(partitions, "sdd1") == "sdd");
    CHECK(RemovableDiskOf(partitions, "vda2") == "");
    CHECK(RemovableDiskOf(partitions, "sdb1") == "");
    CHECK(RemovableDiskOf(partitions, "sdc1") == "");
    CHECK(RemovableDiskOf(partitions, "sde1") == "");
    CHECK(RemovableDiskOf(partitions, "") == "");
    CHECK(RemovableDiskOf(partitions, "sda") == "");
    CHECK(RemovableDiskOf("", "sda1") == "");
    CHECK(RemovableDiskOf("sda1 4096 512 fat16\nsda 4096 512 usb removable rw\n", "sda1") == "");
    CHECK(RemovableDiskOf("sda 4096 512 usb removable rw\nsda1 4096 512 fat16", "sda1") == "sda");

    const std::string mounts =
        "vda1 / ext4 rw 0 0\n"
        "vda2 /fat fat16 rw 0 0\n"
        "sda1 /media/../etc fat16 rw 0 0\n"
        "sda1 /media/sda1 fat16 rw 0 0\n"
        "sdb1 /media/sdb1 fat16 rw 0 0\n";
    const std::vector<Place> places = BuildPlaces("/home/mark", mounts, partitions);
    // sdd1, removable and mounted nowhere, is offered last.
    REQUIRE(places.size() == 10);
    CHECK(places[9].mountable);
    CHECK(places[9].source == "sdd1");
    CHECK(places[6].path == "/fat");
    CHECK(places[6].source == "vda2");
    CHECK(places[6].disk.empty());
    CHECK(places[7].path == "/media/sda1");
    CHECK(places[7].source == "sda1");
    CHECK(places[7].disk == "sda");
    CHECK(places[8].disk.empty());
    CHECK(places[0].disk.empty());
    CHECK(places[0].source.empty());
    CHECK_FALSE(places[7] == BuildPlaces("/home/mark", mounts, "")[7]);

    const std::vector<Place> labelled =
        BuildPlaces("/home/mark", "sda1 /media/../etc fat16 rw 0 0\nsda1 /media/sda1 fat16 rw 0 0\n",
                    partitions);
    REQUIRE(labelled.size() == 8);
    CHECK(labelled[6].path == "/media/sda1");
    CHECK(labelled[6].disk == "sda");
}

TEST_CASE("the volume of a path is the longest mount point above it", "[files]")
{
    const std::vector<Place> places =
        BuildPlaces("/home/mark", "a /media/a fat16 rw 0 0\nb /media/a/b ext2 rw 0 0\n", "");
    REQUIRE(VolumeOf(places, "/media/a/x/y") != nullptr);
    CHECK(VolumeOf(places, "/media/a/x/y")->path == "/media/a");
    CHECK(VolumeOf(places, "/media/a/b/c")->path == "/media/a/b");
    CHECK(VolumeOf(places, "/media/a")->path == "/media/a");
    CHECK(VolumeOf(places, "/media/ab") == nullptr);
    CHECK(VolumeOf(places, "/home/mark") == nullptr);
}

TEST_CASE("a text of thousands of mounts gives at most 32 places", "[files]")
{
    std::string mounts;
    for (int count = 0; count < 500; ++count)
    {
        mounts += "d /mnt/v" + std::to_string(count) + " ext2 rw 0 0\n";
    }
    CHECK(BuildPlaces("/home/mark", mounts, "").size() == MaxPlaces);
}

TEST_CASE("a link to a folder is listed and shown by the folder's real name", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/.trash/files/x", "x");
    files.AddFile("/home/sub/a", "a");
    files.AddLink("/home/ln", "/home/.trash/files");
    files.AddLink("/home/ln2", "/home/sub");
    files.AddLink("/home/dangling", "/home/gone");
    Model model(files, "/home");
    model.GoTo("/home/ln");
    ReadAll(model);
    CHECK(model.Path() == "/home/.trash/files");
    CHECK(model.InTrash());
    CHECK(Names(model) == std::vector<std::string>{"x"});
    model.GoTo("/home/ln2");
    ReadAll(model);
    CHECK(model.Path() == "/home/sub");
    CHECK(Names(model) == std::vector<std::string>{"a"});
    model.GoTo("/home/dangling");
    CHECK(model.State() == Listing::Failed);
    CHECK(model.Cause() == FeatherOS::Desktop::Trash::Error::NotFound);
}

TEST_CASE("files places M51.1: a removable volume mounted nowhere is a row that mounts it",
          "[files][places][removable]")
{
    const std::string partitions = "vda    65536 512 virtio\nvda1 1024 512 ext4\n"
                                   "sda    4096 512 usb removable rw\nsda1 1024 512 fat16\n"
                                   "sda2 1024 512 ext4\nsda3 1024 512 -\n"
                                   "sdb    4096 512 usb removable rw ejected\nsdb1 1024 512 fat16\n";
    const std::vector<Place> places = BuildPlaces(
        "/home/feather", "vda1 / ext4 rw 0 0\nsda2 /media/sda2 ext4 rw 0 0\n", partitions);
    std::vector<const Place*> offered;
    for (const Place& place : places)
    {
        if (place.mountable)
        {
            offered.push_back(&place);
        }
    }
    REQUIRE(offered.size() == 1);
    CHECK(offered[0]->source == "sda1");
    CHECK(offered[0]->path == "/media/sda1");
    CHECK(offered[0]->disk == "sda");
    CHECK(RowText(*offered[0]) == "sda1 (not mounted)");
    CHECK(VolumeOf(places, "/media/sda1/a") == nullptr);
    CHECK(VolumeOf(places, "/media/sda2/a")->source == "sda2");
}

TEST_CASE("files places M19: a labelled volume shows its label and its decoded mount point",
          "[files][places][removable]")
{
    const std::string partitions = "sda    4096 512 usb removable rw\n"
                                   "sda1 1024 512 fat32 MY\\040STICK\n"
                                   "sda2 1024 512 fat32 ../etc\n"
                                   "sdb    4096 512 usb removable rw\n"
                                   "sdb1 1024 512 fat32 DATA\n";
    const std::vector<Place> places = BuildPlaces(
        "/home/feather", "vda1 / ext4 rw 0 0\nsdb1 /media/DATA\\040-2 fat32 rw 0 0\n", partitions);
    std::vector<const Place*> offered;
    const Place* mounted = nullptr;
    for (const Place& place : places)
    {
        if (place.mountable)
        {
            offered.push_back(&place);
        }
        else if (place.source == "sdb1")
        {
            mounted = &place;
        }
    }
    REQUIRE(offered.size() == 2);
    CHECK(offered[0]->path == "/media/MY STICK");
    CHECK(RowText(*offered[0]) == "MY STICK (not mounted)");
    CHECK(offered[1]->path == "/media/sda2");
    REQUIRE(mounted != nullptr);
    CHECK(mounted->path == "/media/DATA -2");
    CHECK(mounted->disk == "sdb");
}

TEST_CASE("several names are selected; a listing keeps them and a visit clears them", "[files]")
{
    FakeFiles files;
    files.AddFile("/home/a", "");
    files.AddFile("/home/b", "");
    files.AddFile("/home/c", "");
    Model model(files, "/home");
    model.GoTo("/home");
    ReadAll(model);
    model.SelectNames({"c", "a"}, "c");
    CHECK(model.SelectedCount() == 2);
    CHECK(model.SelectedIndices() == std::vector<size_t>{0, 2});
    REQUIRE(model.Selected() != nullptr);
    CHECK(model.Selected()->name == "c");
    files.AddFile("/home/0", "");
    model.Reload();
    ReadAll(model);
    CHECK(model.SelectedIndices() == std::vector<size_t>{1, 3});
    model.SelectNames({"a", "b"}, "x");
    CHECK(model.Selected()->name == "a");
    model.Select("b");
    CHECK(model.SelectedCount() == 1);
    model.SelectNames({"a", "b"}, "a");
    model.GoTo("/");
    CHECK(model.SelectedCount() == 0);
}
