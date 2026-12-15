#include <catch2/catch_test_macros.hpp>

#include "files_fake.h"
#include "user/apps/files/copy.h"
#include "user/apps/files/operations.h"

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::FilesApp;
using namespace FeatherOS::FilesApp::Testing;

namespace
{

constexpr uint64_t Usb = 2;
constexpr uint64_t Other = 3;

std::vector<Subject> Items(FakeFiles& files, const std::vector<std::string>& paths)
{
    std::vector<Subject> items;
    for (const std::string& path : paths)
    {
        Subject subject;
        const size_t slash = path.rfind('/');
        subject.folder = slash == 0 ? "/" : path.substr(0, slash);
        subject.name = path.substr(slash + 1);
        subject.shown = files.InfoOf(path);
        items.push_back(subject);
    }
    return items;
}

Failure Start(FakeFiles& files, const std::vector<std::string>& sources, const std::string& dest,
              CopyJob& job, CopyAsk ask = {})
{
    Operations operations(files, "/home");
    return operations.Copy(Items(files, sources), dest, files, std::move(ask), &job);
}

size_t Drain(CopyJob& job, size_t limit = 20000)
{
    size_t steps = 0;
    while (job.Step())
    {
        REQUIRE(++steps < limit);
    }
    return steps;
}

// Copies and runs to the end; the start must be accepted.
void Run(FakeFiles& files, const std::vector<std::string>& sources, const std::string& dest,
         CopyJob& job, CopyAsk ask = {})
{
    REQUIRE(Start(files, sources, dest, job, std::move(ask)) == Failure::None);
    Drain(job);
}

std::string Pattern(size_t size)
{
    std::string data(size, '\0');
    for (size_t index = 0; index < size; ++index)
    {
        data[index] = static_cast<char>('a' + (index * 7 + index / 251) % 26);
    }
    return data;
}

void MakeUsb(FakeFiles& files, VolumeKind kind, const std::string& path = "/mnt/usb")
{
    files.AddDir(path);
    files.SetVolume(path, Usb);
    files.volumes[Usb].kind = kind;
}

// I3: only files the job made are removed, and nothing that existed before is changed.
void Audit(FakeFiles& files, const std::map<std::string, FakeNode>& before)
{
    for (const std::string& path : files.unlinked)
    {
        CHECK(std::count(files.made.begin(), files.made.end(), path) > 0);
    }
    for (const auto& [path, node] : before)
    {
        const auto it = files.nodes.find(path);
        REQUIRE(it != files.nodes.end());
        CHECK(it->second.node == node.node);
        CHECK(it->second.kind == node.kind);
        CHECK(it->second.data == node.data);
        CHECK(it->second.target == node.target);
        CHECK(it->second.mode == node.mode);
    }
    CHECK(files.OpenHandles() == 0);
}

// A file made by the job that holds less than its source: only a removal that failed may leave it.
std::vector<std::string> Partials(FakeFiles& files, const std::string& dest,
                                  const std::map<std::string, std::string>& sources)
{
    std::vector<std::string> partial;
    for (const std::string& path : files.made)
    {
        const auto it = files.nodes.find(path);
        if (it == files.nodes.end() || it->second.kind != NodeKind::File)
        {
            continue;
        }
        const auto source = sources.find(path.substr(dest.size() + 1));
        if (source == sources.end() || it->second.data != source->second)
        {
            partial.push_back(path);
        }
    }
    return partial;
}

bool LeftNames(const CopyJob& job, const std::string& path, const std::string& dest)
{
    for (const ItemResult& result : job.Results())
    {
        if (!result.left.empty() && dest + "/" + result.left == path)
        {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("a file of every size is copied whole with its mode", "[files][copy]")
{
    for (const size_t size : {size_t{0}, size_t{1}, size_t{65536}, size_t{204801}})
    {
        CAPTURE(size);
        FakeFiles files;
        files.AddFile("/home/src/f", Pattern(size));
        files.nodes["/home/src/f"].mode = 0640;
        files.AddFile("/home/src/set", "x");
        files.nodes["/home/src/set"].mode = 04755;
        files.AddDir("/home/dst");
        const auto before = files.nodes;
        CopyJob job;
        Run(files, {"/home/src/f", "/home/src/set"}, "/home/dst", job);
        CHECK(job.Progress().state == CopyState::Done);
        CHECK(files.Data("/home/dst/f") == Pattern(size));
        CHECK(files.nodes["/home/dst/f"].mode == 0640);
        CHECK(files.nodes["/home/dst/set"].mode == 0755);
        REQUIRE(job.Results().size() == 2);
        CHECK(job.Results()[0].whole);
        CHECK(job.Results()[0].made == "f");
        CHECK(job.Results()[1].whole);
        CHECK(job.Stop() == Failure::None);
        CHECK(files.syncs == 1);
        CHECK(files.unlinked.empty());
        Audit(files, before);
    }
}

TEST_CASE("a taken name gives the next free name and nothing is replaced", "[files][copy]")
{
    SECTION("a file's suffix goes before the last dot")
    {
        FakeFiles files;
        files.AddFile("/home/src/a.txt", "new");
        files.AddFile("/home/dst/a.txt", "old");
        std::vector<std::string> looked;
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/a.txt"}, "/home/dst", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string& path)
        {
            if (call == "lstat")
            {
                looked.push_back(path);
            }
        };
        Drain(job);
        CHECK(job.Results()[0].made == "a copy.txt");
        CHECK(files.Data("/home/dst/a.txt") == "old");
        CHECK(files.Data("/home/dst/a copy.txt") == "new");
        for (const std::string& path : looked)
        {
            CHECK(path != "/home/dst/a.txt");
        }

        CopyJob again;
        Run(files, {"/home/src/a.txt"}, "/home/dst", again);
        CHECK(again.Results()[0].made == "a copy 2.txt");
        CHECK(files.Data("/home/dst/a copy.txt") == "new");
    }
    SECTION("folders, links and names without a stem take it at the end")
    {
        FakeFiles files;
        files.AddFile("/home/src/.bashrc", "rc");
        files.AddFile("/home/src/Makefile", "mk");
        files.AddDir("/home/src/x");
        files.AddFile("/home/src/x/inner", "in");
        files.AddLink("/home/src/l", "target");
        for (const char* name : {".bashrc", "Makefile", "x", "l"})
        {
            files.AddFile(std::string("/home/dst/") + name, "old");
        }
        CopyJob job;
        Run(files, {"/home/src/.bashrc", "/home/src/Makefile", "/home/src/x", "/home/src/l"},
            "/home/dst", job);
        CHECK(job.Results()[0].made == ".bashrc copy");
        CHECK(job.Results()[1].made == "Makefile copy");
        CHECK(job.Results()[2].made == "x copy");
        CHECK(job.Results()[3].made == "l copy");
        CHECK(files.nodes["/home/dst/x copy"].kind == NodeKind::Directory);
        CHECK(files.Data("/home/dst/x copy/inner") == "in");
        CHECK(files.nodes["/home/dst/l copy"].target == "target");
    }
    SECTION("999 taken names give TooMany for that item only")
    {
        FakeFiles files;
        files.AddFile("/home/src/a.txt", "new");
        files.AddFile("/home/src/b.txt", "bee");
        files.AddFile("/home/dst/a.txt", "old");
        files.AddFile("/home/dst/a copy.txt", "old");
        for (int number = 2; number <= 999; ++number)
        {
            files.AddFile("/home/dst/a copy " + std::to_string(number) + ".txt", "old");
        }
        CopyJob job;
        Run(files, {"/home/src/a.txt", "/home/src/b.txt"}, "/home/dst", job);
        CHECK(job.Results()[0].failure == Failure::TooMany);
        CHECK(job.Results()[0].made.empty());
        CHECK_FALSE(job.Results()[0].whole);
        CHECK(job.Results()[1].whole);
        CHECK(files.Data("/home/dst/b.txt") == "bee");
        CHECK(job.Progress().state == CopyState::Done);
    }
    SECTION("a long FAT16 name loses stem characters to make room for the suffix")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Fat16);
        const std::string name = std::string(59, 'x') + ".txt";
        files.AddFile("/home/src/" + name, "new");
        files.AddFile("/mnt/usb/" + name, "old");
        CopyJob job;
        Run(files, {"/home/src/" + name}, "/mnt/usb", job);
        const std::string& made = job.Results()[0].made;
        CHECK(made.size() <= 63);
        CHECK(made.substr(made.size() - 9) == " copy.txt");
        CHECK(files.Data("/mnt/usb/" + made) == "new");
    }
    SECTION("a copy into the source's own folder")
    {
        FakeFiles files;
        files.AddFile("/home/a/f", "data");
        CopyJob job;
        Run(files, {"/home/a/f"}, "/home/a", job);
        CHECK(job.Results()[0].made == "f copy");
        CHECK(files.Data("/home/a/f") == "data");
        CHECK(files.Data("/home/a/f copy") == "data");
    }
}

TEST_CASE("CopyName cuts on a UTF-8 boundary", "[files][copy]")
{
    CHECK(CopyName("a.txt", 1, true, 255) == "a copy.txt");
    CHECK(CopyName("a.tar.gz", 3, true, 255) == "a.tar copy 3.gz");
    CHECK(CopyName(".bashrc", 1, true, 255) == ".bashrc copy");
    CHECK(CopyName("d.d", 1, false, 255) == "d.d copy");
    const std::string accents = "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
    const std::string cut = CopyName(accents, 1, false, 11);
    CHECK(cut == "\xC3\xA9\xC3\xA9\xC3\xA9 copy");
    CHECK(CopyName("abc", 1, false, 4).empty());
    CHECK(NameFits("caf\xC3\xA9", VolumeKind::Ext));
    CHECK_FALSE(NameFits("caf\xC3\xA9", VolumeKind::Fat16));
    CHECK_FALSE(NameFits("a:b", VolumeKind::Fat16));
    CHECK_FALSE(NameFits("a ", VolumeKind::Fat16));
    CHECK_FALSE(NameFits(std::string(64, 'a'), VolumeKind::Fat16));
    CHECK(NameFits(std::string(63, 'a'), VolumeKind::Fat16));
}

TEST_CASE("a name made just before the create is never replaced", "[files][copy]")
{
    for (const char* made : {"file", "folder", "link"})
    {
        CAPTURE(made);
        FakeFiles files;
        files.AddFile("/home/src/f", "payload");
        files.AddDir("/home/dst");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/f"}, "/home/dst", job) == Failure::None);
        const auto before = files.nodes;
        bool done = false;
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "open_read" && !done)
            {
                done = true;
                const std::string kind = made;
                if (kind == "file")
                {
                    files.AddFile("/home/dst/f", "mine");
                }
                else if (kind == "folder")
                {
                    files.AddDir("/home/dst/f");
                }
                else
                {
                    files.AddLink("/home/dst/f", "nowhere");
                }
            }
        };
        const auto taken = std::map<std::string, FakeNode>(before);
        Drain(job);
        REQUIRE(done);
        CHECK(job.Results()[0].made == "f copy");
        CHECK(files.Data("/home/dst/f copy") == "payload");
        if (std::string(made) == "file")
        {
            CHECK(files.Data("/home/dst/f") == "mine");
        }
        else if (std::string(made) == "folder")
        {
            CHECK(files.nodes["/home/dst/f"].kind == NodeKind::Directory);
        }
        else
        {
            CHECK(files.nodes["/home/dst/f"].target == "nowhere");
        }
        CHECK(files.unlinked.empty());
    }
    SECTION("a folder name and a link name taken at the moment of the create")
    {
        FakeFiles files;
        files.AddDir("/home/src/d");
        files.AddLink("/home/src/l", "t");
        files.AddDir("/home/dst");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/d", "/home/src/l"}, "/home/dst", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "volume" && !files.Has("/home/dst/d"))
            {
                files.AddFile("/home/dst/d", "mine");
            }
            if (call == "readlink" && !files.Has("/home/dst/l"))
            {
                files.AddFile("/home/dst/l", "mine");
            }
        };
        Drain(job);
        CHECK(job.Results()[0].made == "d copy");
        CHECK(job.Results()[1].made == "l copy");
        CHECK(files.Data("/home/dst/d") == "mine");
        CHECK(files.Data("/home/dst/l") == "mine");
    }
    SECTION("FAT16 ignores case: A.TXT blocks a.txt")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Fat16);
        files.AddFile("/home/src/a.txt", "lower");
        files.AddFile("/mnt/usb/A.TXT", "upper");
        CopyJob job;
        Run(files, {"/home/src/a.txt"}, "/mnt/usb", job);
        CHECK(job.Results()[0].made == "a copy.txt");
        CHECK(files.Data("/mnt/usb/A.TXT") == "upper");
    }
}

TEST_CASE("a folder tree is made node by node under final names", "[files][copy]")
{
    FakeFiles files;
    files.AddDir("/home/src/t");
    files.nodes["/home/src/t"].mode = 0750;
    files.AddFile("/home/src/t/one", "1");
    files.nodes["/home/src/t/one"].mode = 0640;
    files.AddDir("/home/src/t/empty");
    files.AddDir("/home/src/t/ro");
    files.nodes["/home/src/t/ro"].mode = 0555;
    files.AddFile("/home/src/t/ro/inner", "locked");
    files.AddFile("/home/src/t/ro/deeper/leaf", "leaf");
    files.nodes["/home/src/t/ro/deeper"].mode = 0500;
    files.AddLink("/home/src/t/ro/ln", "../one");
    files.AddDir("/home/dst");
    const auto before = files.nodes;
    std::vector<std::string> events;
    CopyJob job;
    REQUIRE(Start(files, {"/home/src/t"}, "/home/dst", job) == Failure::None);
    files.after_call = [&](const std::string& call, const std::string& path)
    {
        if (call == "close_file" || call == "chmod")
        {
            events.push_back(call + ":" + path);
        }
    };
    Drain(job);
    CHECK(job.Results()[0].whole);
    CHECK(files.nodes["/home/dst/t"].mode == 0750);
    CHECK(files.nodes["/home/dst/t/ro"].mode == 0555);
    CHECK(files.nodes["/home/dst/t/ro/deeper"].mode == 0500);
    CHECK(files.nodes["/home/dst/t/one"].mode == 0640);
    CHECK(files.nodes["/home/dst/t/empty"].kind == NodeKind::Directory);
    CHECK(files.nodes["/home/dst/t/ro/ln"].target == "../one");
    CHECK(files.Data("/home/dst/t/ro/deeper/leaf") == "leaf");
    for (const char* path : {"t", "t/one", "t/empty", "t/ro", "t/ro/inner", "t/ro/deeper",
                             "t/ro/deeper/leaf", "t/ro/ln"})
    {
        CHECK(std::count(files.made.begin(), files.made.end(), std::string("/home/dst/") + path) ==
              1);
    }
    const auto at = [&](const std::string& event)
    {
        const auto it = std::find(events.begin(), events.end(), event);
        REQUIRE(it != events.end());
        return it - events.begin();
    };
    CHECK(at("close_file:/home/dst/t/one") < at("chmod:/home/dst/t/one"));
    CHECK(at("close_file:/home/dst/t/ro/inner") < at("chmod:/home/dst/t/ro/inner"));
    CHECK(at("chmod:/home/dst/t/ro/deeper") < at("chmod:/home/dst/t/ro"));
    CHECK(at("chmod:/home/dst/t/ro") < at("chmod:/home/dst/t"));
    CHECK(at("chmod:/home/dst/t/ro/deeper/leaf") < at("chmod:/home/dst/t/ro/deeper"));
    Audit(files, before);
}

TEST_CASE("the plan refuses what is too deep, too many or too long", "[files][copy]")
{
    SECTION("65 levels")
    {
        FakeFiles files;
        std::string path = "/home/deep";
        for (int level = 1; level < 65; ++level)
        {
            path += "/d";
        }
        files.AddDir(path);
        files.AddDir("/home/dst");
        CopyJob job;
        Run(files, {"/home/deep"}, "/home/dst", job);
        CHECK(job.Progress().state == CopyState::Stopped);
        CHECK(job.Stop() == Failure::TooDeep);
        CHECK(files.made.empty());
        CHECK(job.Results()[0].failure == Failure::TooDeep);
    }
    SECTION("64 levels are fine")
    {
        FakeFiles files;
        std::string path = "/home/deep";
        for (int level = 1; level < 64; ++level)
        {
            path += "/d";
        }
        files.AddDir(path);
        files.AddDir("/home/dst");
        CopyJob job;
        Run(files, {"/home/deep"}, "/home/dst", job);
        CHECK(job.Progress().state == CopyState::Done);
    }
    SECTION("10001 entries")
    {
        FakeFiles files;
        for (int folder = 0; folder < 3; ++folder)
        {
            for (int file = 0; file < 3334; ++file)
            {
                files.AddFile("/home/many/" + std::to_string(folder) + "/" + std::to_string(file),
                              "");
            }
        }
        files.AddDir("/home/dst");
        CopyJob job;
        Run(files, {"/home/many"}, "/home/dst", job);
        CHECK(job.Stop() == Failure::TooMany);
        CHECK(files.made.empty());
    }
    SECTION("a path of 1024 bytes")
    {
        FakeFiles files;
        std::string path = "/home/long";
        std::string below;
        while (path.size() + below.size() < 1024)
        {
            below += "/" + std::string(100, 'n');
        }
        files.AddFile(path + below + "/f", "x");
        files.AddDir("/home/dst");
        CopyJob job;
        Run(files, {path}, "/home/dst", job);
        CHECK(job.Stop() == Failure::NameTooLong);
        CHECK(files.made.empty());
    }
}

TEST_CASE("a folder is never copied into itself", "[files][copy]")
{
    FakeFiles files;
    files.AddFile("/home/a/f", "f");
    files.AddDir("/home/a/sub");
    files.AddLink("/home/ln", "/home/a/sub");
    MakeUsb(files, VolumeKind::Fat16);
    files.AddFile("/mnt/usb/Docs/sub/g", "g");
    CopyJob job;

    CHECK(Start(files, {"/home/a"}, "/home/a", job) == Failure::IntoItself);
    CHECK(Start(files, {"/home/a"}, "/home/a/sub", job) == Failure::IntoItself);
    CHECK(Start(files, {"/home/a"}, "/home/ln", job) == Failure::IntoItself);
    CHECK(files.made.empty());

    SECTION("FAT16 names that differ in case reach the same folder")
    {
        std::vector<Subject> items = Items(files, {"/mnt/usb/Docs"});
        items[0].name = "docs";
        Operations operations(files, "/home");
        CHECK(operations.Copy(items, "/mnt/usb/Docs/sub", files, {}, &job) ==
              Failure::IntoItself);
        CHECK(files.made.empty());
    }
    SECTION("the parent and a link to a folder are allowed")
    {
        files.AddLink("/home/a/self", "/home/a");
        Run(files, {"/home/a/sub"}, "/home/a", job);
        CHECK(job.Results()[0].made == "sub copy");
        CopyJob second;
        Run(files, {"/home/a/self"}, "/home/a", second);
        CHECK(second.Results()[0].made == "self copy");
        CHECK(files.nodes["/home/a/self copy"].kind == NodeKind::Link);
    }
}

TEST_CASE("links are copied as links and never followed", "[files][copy]")
{
    FakeFiles files;
    files.AddFile("/home/src/t/file", "file");
    files.AddLink("/home/src/t/abs", "/etc/passwd");
    files.AddLink("/home/src/t/rel", "../file");
    files.AddLink("/home/src/t/dangling", "nowhere");
    files.AddLink("/home/src/t/out", "/home");
    files.AddLink("/home/src/t/self", "self");
    files.AddDir("/home/dst");
    SECTION("onto a volume with links")
    {
        std::vector<std::string> reached;
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/t"}, "/home/dst", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string& path)
        {
            if (call == "open_read" || call == "opendir" || call == "read_chunk")
            {
                reached.push_back(path);
            }
        };
        Drain(job);
        for (const char* name : {"abs", "rel", "dangling", "out", "self"})
        {
            CAPTURE(name);
            CHECK(files.nodes["/home/dst/t/" + std::string(name)].kind == NodeKind::Link);
            CHECK(files.nodes["/home/dst/t/" + std::string(name)].target ==
                  files.nodes["/home/src/t/" + std::string(name)].target);
        }
        for (const std::string& path : reached)
        {
            CHECK(path.find("/abs") == std::string::npos);
            CHECK(path.find("/rel") == std::string::npos);
            CHECK(path.find("/dangling") == std::string::npos);
            CHECK(path.find("/out") == std::string::npos);
            CHECK(path.find("/self") == std::string::npos);
        }
    }
    SECTION("onto FAT16 each link is reported and the rest is copied")
    {
        MakeUsb(files, VolumeKind::Fat16);
        int asked = 0;
        CopyJob job;
        Run(files, {"/home/src/t"}, "/mnt/usb", job,
            [&](const CopyQuestion&)
            {
                ++asked;
                return CopyAnswer::Stop;
            });
        CHECK(asked == 0);
        CHECK(job.Progress().state == CopyState::Done);
        CHECK(files.Data("/mnt/usb/t/file") == "file");
        CHECK_FALSE(files.Has("/mnt/usb/t/abs"));
        CHECK(job.Results()[0].skipped == 5);
        CHECK_FALSE(job.Results()[0].whole);
        int no_links = 0;
        for (const EntryProblem& problem : job.Problems())
        {
            no_links += problem.failure == Failure::NoLinksHere ? 1 : 0;
        }
        CHECK(no_links == 5);
    }
    SECTION("a link as the item itself onto FAT16")
    {
        MakeUsb(files, VolumeKind::Fat16);
        CopyJob job;
        Run(files, {"/home/src/t/abs"}, "/mnt/usb", job);
        CHECK(job.Results()[0].failure == Failure::NoLinksHere);
        CHECK(job.Results()[0].made.empty());
    }
    SECTION("a link as the item itself onto FAT32 or exFAT")
    {
        for (const VolumeKind kind : {VolumeKind::Fat32, VolumeKind::ExFat})
        {
            MakeUsb(files, kind);
            CopyJob job;
            Run(files, {"/home/src/t/abs"}, "/mnt/usb", job);
            CHECK(job.Results()[0].failure == Failure::NoLinksHere);
            CHECK(job.Results()[0].made.empty());
        }
    }
}

TEST_CASE("a special file is skipped and a swapped file is Changed", "[files][copy]")
{
    SECTION("a FIFO")
    {
        FakeFiles files;
        files.AddFile("/home/src/t/f", "f");
        files.AddOther("/home/src/t/fifo");
        files.AddDir("/home/dst");
        CopyJob job;
        Run(files, {"/home/src/t"}, "/home/dst", job);
        CHECK(job.Results()[0].skipped == 1);
        CHECK(job.Problems()[0].failure == Failure::Special);
        CHECK(job.Problems()[0].relative == "fifo");
        CHECK_FALSE(files.Has("/home/dst/t/fifo"));
        for (const std::string& path : files.opened)
        {
            CHECK(path != "/home/src/t/fifo");
        }
    }
    for (const char* becomes : {"fifo", "link"})
    {
        CAPTURE(becomes);
        FakeFiles files;
        files.AddFile("/home/src/f", "payload");
        files.AddFile("/home/src/g", "other");
        files.AddDir("/home/dst");
        int asked = 0;
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/f", "/home/src/g"}, "/home/dst", job,
                      [&](const CopyQuestion&)
                      {
                          ++asked;
                          return CopyAnswer::Stop;
                      }) == Failure::None);
        bool swapped = false;
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "volume" && !swapped)
            {
                swapped = true;
                files.nodes.erase("/home/src/f");
                if (std::string(becomes) == "fifo")
                {
                    files.AddOther("/home/src/f");
                }
                else
                {
                    files.AddLink("/home/src/f", "/home/src/g");
                }
            }
        };
        Drain(job);
        CHECK(asked == 0);
        CHECK(job.Results()[0].failure == Failure::Changed);
        CHECK(job.Results()[0].made.empty());
        CHECK(files.Data("/home/dst/g") == "other");
        CHECK(files.unlinked.empty());
    }
}

TEST_CASE("a subject changed since the listing and a file that grows are Changed",
          "[files][copy]")
{
    SECTION("replaced before the start")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "payload");
        files.AddDir("/home/dst");
        const std::vector<Subject> items = Items(files, {"/home/src/f"});
        files.Swap("/home/src/f");
        Operations operations(files, "/home");
        CopyJob job;
        CHECK(operations.Copy(items, "/home/dst", files, {}, &job) == Failure::Changed);
        CHECK(files.made.empty());
    }
    SECTION("replaced after the plan")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "payload");
        files.AddFile("/home/src/g", "gee");
        files.AddDir("/home/dst");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/f", "/home/src/g"}, "/home/dst", job) == Failure::None);
        bool swapped = false;
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "volume" && !swapped)
            {
                swapped = true;
                files.Swap("/home/src/f");
            }
        };
        Drain(job);
        CHECK(job.Results()[0].failure == Failure::Changed);
        CHECK(files.Data("/home/dst/g") == "gee");
        CHECK_FALSE(files.Has("/home/dst/f"));
    }
    SECTION("one item given twice is copied once")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "payload");
        files.AddDir("/home/dst");
        CopyJob job;
        Run(files, {"/home/src/f", "/home/src/f"}, "/home/dst", job);
        CHECK(job.Results().size() == 1);
        CHECK(files.CountData("payload") == 2);
        CHECK_FALSE(files.Has("/home/dst/f copy"));
    }
    SECTION("a file that grows while it is copied")
    {
        FakeFiles files;
        files.AddFile("/home/src/a", Pattern(1000));
        files.AddFile("/home/src/b", Pattern(150000));
        files.AddDir("/home/dst");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/a", "/home/src/b"}, "/home/dst", job) == Failure::None);
        int reads = 0;
        files.after_call = [&](const std::string& call, const std::string& path)
        {
            if (call == "read_chunk" && path == "/home/src/b" && ++reads == 1)
            {
                files.nodes["/home/src/b"].data += "more";
            }
        };
        Drain(job);
        CHECK(job.Results()[0].whole);
        CHECK(job.Results()[1].failure == Failure::Changed);
        CHECK(job.Results()[1].made.empty());
        CHECK_FALSE(files.Has("/home/dst/b"));
        CHECK(files.Data("/home/dst/a") == Pattern(1000));
        REQUIRE(files.unlinked.size() == 1);
        CHECK(files.unlinked[0] == "/home/dst/b");
    }
    SECTION("a file that shrinks")
    {
        FakeFiles files;
        files.AddFile("/home/src/b", Pattern(150000));
        files.AddDir("/home/dst");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/b"}, "/home/dst", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "read_chunk")
            {
                files.nodes["/home/src/b"].data.resize(100);
            }
        };
        Drain(job);
        CHECK(job.Results()[0].failure == Failure::Changed);
        CHECK_FALSE(files.Has("/home/dst/b"));
    }
}

TEST_CASE("a read-only destination writes nothing", "[files][copy]")
{
    SECTION("refused at the start")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Ext);
        files.volumes[Usb].read_only = true;
        files.AddFile("/home/src/f", "x");
        CopyJob job;
        CHECK(Start(files, {"/home/src/f"}, "/mnt/usb", job) == Failure::ReadOnly);
        CHECK(files.made.empty());
    }
    SECTION("turned read-only after the first file")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Ext);
        files.AddFile("/home/src/a", "aa");
        files.AddFile("/home/src/b", "bb");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/a", "/home/src/b"}, "/mnt/usb", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string& path)
        {
            if (call == "chmod" && path == "/mnt/usb/a")
            {
                files.volumes[Usb].read_only = true;
            }
        };
        Drain(job);
        CHECK(job.Progress().state == CopyState::Stopped);
        CHECK(job.Stop() == Failure::ReadOnly);
        CHECK(job.Results()[0].whole);
        CHECK(job.Results()[1].failure == Failure::ReadOnly);
        CHECK(job.Results()[1].made.empty());
        CHECK(files.Data("/mnt/usb/a") == "aa");
        CHECK_FALSE(files.Has("/mnt/usb/b"));
    }
    SECTION("turned read-only under a file in progress: the removal is refused too")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Ext);
        files.AddFile("/home/src/a", "aa");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/a"}, "/mnt/usb", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "create_exclusive")
            {
                files.volumes[Usb].read_only = true;
            }
        };
        Drain(job);
        CHECK(job.Stop() == Failure::ReadOnly);
        CHECK(job.Results()[0].left == "a");
        CHECK(files.Has("/mnt/usb/a"));
        CHECK_FALSE(job.Results()[0].whole);
    }
}

TEST_CASE("the job checks the room before and while it copies", "[files][copy]")
{
    FakeFiles files;
    MakeUsb(files, VolumeKind::Ext);
    files.AddFile("/home/src/a", Pattern(10000));
    files.AddFile("/home/src/b", Pattern(10000));
    FakeVolume& usb = files.volumes[Usb];
    usb.limited = true;

    SECTION("a plan that does not fit is refused")
    {
        usb.free_bytes = 20000;
        CopyJob job;
        Run(files, {"/home/src/a", "/home/src/b"}, "/mnt/usb", job);
        CHECK(job.Stop() == Failure::NoSpace);
        CHECK(files.made.empty());
        CHECK(job.Progress().state == CopyState::Stopped);
    }
    SECTION("free bytes that shrink stop the job before the next write")
    {
        usb.free_bytes = 100000;
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/a", "/home/src/b"}, "/mnt/usb", job) == Failure::None);
        int writes_after = 0;
        bool lowered = false;
        files.after_call = [&](const std::string& call, const std::string& path)
        {
            if (lowered && call == "write_chunk")
            {
                ++writes_after;
            }
            if (call == "close_file" && path == "/mnt/usb/a")
            {
                lowered = true;
                files.volumes[Usb].free_bytes = 100;
            }
        };
        Drain(job);
        CHECK(job.Stop() == Failure::NoSpace);
        CHECK(writes_after == 0);
        CHECK(job.Results()[0].whole);
        CHECK(job.Results()[1].failure == Failure::NoSpace);
        CHECK(files.Data("/mnt/usb/a") == Pattern(10000));
        CHECK_FALSE(files.Has("/mnt/usb/b"));
    }
    SECTION("a write that gives NoSpace removes the file in progress")
    {
        usb.free_bytes = 100000;
        usb.block_bytes = 1;
        files.AddDir("/home/src/d");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/d", "/home/src/a", "/home/src/b"}, "/mnt/usb", job) ==
                Failure::None);
        int creates = 0;
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "create_exclusive" && ++creates == 2)
            {
                files.volumes[Usb].free_bytes = 100;
            }
        };
        Drain(job);
        CHECK(job.Stop() == Failure::NoSpace);
        CHECK(files.Data("/mnt/usb/a") == Pattern(10000));
        CHECK_FALSE(files.Has("/mnt/usb/b"));
        CHECK(files.Has("/mnt/usb/d"));
        REQUIRE(files.unlinked.size() == 1);
        CHECK(files.unlinked[0] == "/mnt/usb/b");
        CHECK(job.Results()[1].whole);
        CHECK(job.Results()[2].made.empty());
    }
}

TEST_CASE("a destination pulled at any call ends the job in a few steps", "[files][copy]")
{
    const auto setup = [](FakeFiles& files)
    {
        files.AddFile("/home/src/t/a", Pattern(70000));
        files.AddFile("/home/src/t/b", Pattern(3000));
        files.AddDir("/home/src/t/d");
        files.AddFile("/home/src/t/d/c", "c");
        files.AddFile("/home/src/z", "z");
        MakeUsb(files, VolumeKind::Ext);
    };
    size_t total = 0;
    {
        FakeFiles files;
        setup(files);
        CopyJob job;
        Run(files, {"/home/src/t", "/home/src/z"}, "/mnt/usb", job);
        total = files.calls;
    }
    REQUIRE(total > 20);
    for (size_t pulled = 1; pulled <= total; ++pulled)
    {
        CAPTURE(pulled);
        FakeFiles files;
        setup(files);
        files.pull_volume = Usb;
        files.pull_volume_at = pulled;
        CopyJob job;
        const Failure started = Start(files, {"/home/src/t", "/home/src/z"}, "/mnt/usb", job);
        if (started != Failure::None)
        {
            continue;
        }
        Drain(job, 200);
        CHECK(job.Progress().state != CopyState::Done);
        CHECK(files.OpenHandles() == 0);
        const std::map<std::string, std::string> sources = {
            {"t/a", Pattern(70000)}, {"t/b", Pattern(3000)}, {"t/d/c", "c"}, {"z", "z"}};
        for (const std::string& path : Partials(files, "/mnt/usb", sources))
        {
            CHECK(LeftNames(job, path, "/mnt/usb"));
        }
    }
}

TEST_CASE("a source pulled stops the job at once with one error", "[files][copy]")
{
    FakeFiles files;
    files.AddFile("/mnt/src/a", Pattern(1000));
    files.SetVolume("/mnt/src", Other);
    files.AddFile("/mnt/src/b", Pattern(150000));
    files.AddFile("/mnt/src/c", "c");
    files.AddDir("/home/dst");
    int asked = 0;
    CopyJob job;
    REQUIRE(Start(files, {"/mnt/src/a", "/mnt/src/b", "/mnt/src/c"}, "/home/dst", job,
                  [&](const CopyQuestion&)
                  {
                      ++asked;
                      return CopyAnswer::Continue;
                  }) == Failure::None);
    files.after_call = [&](const std::string& call, const std::string& path)
    {
        if (call == "read_chunk" && path == "/mnt/src/b" && files.pull_volume == 0)
        {
            files.pull_volume = Other;
            files.pull_volume_at = 1;
        }
    };
    Drain(job);
    CHECK(asked == 0);
    CHECK(job.Stop() == Failure::DriveGone);
    CHECK(job.Progress().state == CopyState::Stopped);
    CHECK(files.Data("/home/dst/a") == Pattern(1000));
    CHECK_FALSE(files.Has("/home/dst/b"));
    CHECK_FALSE(files.Has("/home/dst/c"));
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("an unreadable file asks Continue or Stop", "[files][copy]")
{
    const auto setup = [](FakeFiles& files)
    {
        files.AddFile("/home/src/t/a", "aa");
        files.AddFile("/home/src/t/b", "bb");
        files.AddFile("/home/src/t/c", "cc");
        files.AddDir("/home/dst");
        files.denied.insert("/home/src/t/b");
    };
    SECTION("Continue skips that file only")
    {
        FakeFiles files;
        setup(files);
        std::vector<CopyQuestion> asked;
        CopyJob job;
        Run(files, {"/home/src/t"}, "/home/dst", job,
            [&](const CopyQuestion& question)
            {
                asked.push_back(question);
                return CopyAnswer::Continue;
            });
        REQUIRE(asked.size() == 1);
        CHECK(asked[0].item == 0);
        CHECK(asked[0].relative == "b");
        CHECK(asked[0].failure == Failure::Denied);
        CHECK(job.Progress().state == CopyState::Done);
        CHECK(job.Results()[0].skipped == 1);
        CHECK_FALSE(job.Results()[0].whole);
        CHECK(files.Data("/home/dst/t/a") == "aa");
        CHECK(files.Data("/home/dst/t/c") == "cc");
        CHECK_FALSE(files.Has("/home/dst/t/b"));
    }
    SECTION("Stop ends the job and keeps what is finished")
    {
        FakeFiles files;
        setup(files);
        CopyJob job;
        Run(files, {"/home/src/t"}, "/home/dst", job,
            [](const CopyQuestion&) { return CopyAnswer::Stop; });
        CHECK(job.Progress().state == CopyState::Stopped);
        CHECK(job.Stop() == Failure::Denied);
        CHECK(files.Data("/home/dst/t/a") == "aa");
        CHECK_FALSE(files.Has("/home/dst/t/b"));
        CHECK_FALSE(files.Has("/home/dst/t/c"));
        CHECK(job.Results()[0].failure == Failure::Denied);
    }
    SECTION("no callback means Stop")
    {
        FakeFiles files;
        setup(files);
        CopyJob job;
        Run(files, {"/home/src/t"}, "/home/dst", job);
        CHECK(job.Stop() == Failure::Denied);
    }
    SECTION("Later waits without touching the file system")
    {
        FakeFiles files;
        setup(files);
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/t"}, "/home/dst", job,
                      [](const CopyQuestion&) { return CopyAnswer::Later; }) == Failure::None);
        size_t steps = 0;
        while (job.Question() == nullptr)
        {
            REQUIRE(job.Step());
            REQUIRE(++steps < 1000);
        }
        CHECK(job.Progress().state == CopyState::Asking);
        const size_t calls = files.calls;
        for (int again = 0; again < 5; ++again)
        {
            CHECK(job.Step());
        }
        CHECK(files.calls == calls);
        job.Answer(CopyAnswer::Later);
        CHECK(job.Progress().state == CopyState::Asking);
        job.Answer(CopyAnswer::Continue);
        CHECK(job.Question() == nullptr);
        Drain(job);
        CHECK(job.Progress().state == CopyState::Done);
        CHECK(files.Data("/home/dst/t/c") == "cc");
    }
    SECTION("two unreadable files ask twice")
    {
        FakeFiles files;
        setup(files);
        files.denied.insert("/home/src/t/c");
        int asked = 0;
        CopyJob job;
        Run(files, {"/home/src/t"}, "/home/dst", job,
            [&](const CopyQuestion&)
            {
                ++asked;
                return CopyAnswer::Continue;
            });
        CHECK(asked == 2);
        CHECK(job.Results()[0].skipped == 2);
    }
    SECTION("an unreadable folder asks before anything is written")
    {
        FakeFiles files;
        setup(files);
        files.AddFile("/home/src/t/sub/x", "x");
        files.denied.erase("/home/src/t/b");
        files.denied.insert("/home/src/t/sub");
        size_t made_when_asked = 99;
        std::string relative;
        CopyJob job;
        Run(files, {"/home/src/t"}, "/home/dst", job,
            [&](const CopyQuestion& question)
            {
                made_when_asked = files.made.size();
                relative = question.relative;
                return CopyAnswer::Continue;
            });
        CHECK(made_when_asked == 0);
        CHECK(relative == "sub");
        CHECK_FALSE(files.Has("/home/dst/t/sub"));
        CHECK(files.Data("/home/dst/t/a") == "aa");
        CHECK(job.Results()[0].skipped == 1);
    }
}

TEST_CASE("problems of the destination stop the job without a question", "[files][copy]")
{
    SECTION("Denied on a create")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "x");
        files.AddDir("/home/dst");
        files.denied.insert("/home/dst");
        int asked = 0;
        CopyJob job;
        Run(files, {"/home/src/f"}, "/home/dst", job,
            [&](const CopyQuestion&)
            {
                ++asked;
                return CopyAnswer::Continue;
            });
        CHECK(asked == 0);
        CHECK(job.Stop() == Failure::Denied);
        CHECK(job.Progress().state == CopyState::Stopped);
    }
    SECTION("the trash and /system are refused")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "x");
        files.AddDir("/home/.trash/files");
        files.AddDir("/system/lib");
        CopyJob job;
        CHECK(Start(files, {"/home/src/f"}, "/home/.trash/files", job) == Failure::Protected);
        CHECK(Start(files, {"/home/src/f"}, "/system/lib", job) == Failure::Protected);
        CHECK(files.made.empty());
    }
    SECTION("a destination that is gone")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "x");
        files.AddDir("/home/dst");
        CopyJob job;
        REQUIRE(Start(files, {"/home/src/f"}, "/home/dst", job) == Failure::None);
        files.after_call = [&](const std::string& call, const std::string&)
        {
            if (call == "volume")
            {
                files.nodes.erase("/home/dst");
            }
        };
        Drain(job);
        CHECK(job.Stop() == Failure::NotFound);
        CHECK(job.Progress().state == CopyState::Stopped);
    }
    SECTION("a destination that is not a folder")
    {
        FakeFiles files;
        files.AddFile("/home/src/f", "x");
        files.AddFile("/home/dst", "file");
        CopyJob job;
        CHECK(Start(files, {"/home/src/f"}, "/home/dst", job) == Failure::Changed);
    }
}

TEST_CASE("a copy leaves out another volume and refuses generated places", "[files][copy]")
{
    FakeFiles files;
    files.AddFile("/home/src/t/a", "a");
    files.AddDir("/home/src/t/m");
    files.SetVolume("/home/src/t/m", Other);
    files.AddFile("/home/src/t/m/inner", "inner");
    files.AddDir("/home/dst");
    files.AddFile("/proc/x", "p");
    files.AddFile("/dev/y", "d");
    files.AddFile("/system/z", "s");
    int asked = 0;
    CopyJob job;
    Run(files, {"/home/src/t"}, "/home/dst", job,
        [&](const CopyQuestion&)
        {
            ++asked;
            return CopyAnswer::Stop;
        });
    CHECK(asked == 0);
    CHECK_FALSE(files.Has("/home/dst/t/m"));
    CHECK(files.Data("/home/dst/t/a") == "a");
    CHECK(job.Results()[0].skipped == 1);
    REQUIRE(job.Problems().size() == 1);
    CHECK(job.Problems()[0].failure == Failure::OtherDisk);
    CHECK(job.Problems()[0].relative == "m");

    CopyJob refused;
    CHECK(Start(files, {"/proc/x"}, "/home/dst", refused) == Failure::Protected);
    CHECK(Start(files, {"/dev/y"}, "/home/dst", refused) == Failure::Protected);
    CopyJob allowed;
    Run(files, {"/system/z"}, "/home/dst", allowed);
    CHECK(files.Data("/home/dst/z") == "s");
}

namespace
{

void Tree(FakeFiles& files)
{
    files.AddDir("/home/src/t");
    files.nodes["/home/src/t"].mode = 0555;
    files.AddFile("/home/src/t/a", Pattern(70000));
    files.AddFile("/home/src/t/sub/b", Pattern(3000));
    files.nodes["/home/src/t/sub"].mode = 0500;
    files.AddLink("/home/src/t/l", "a");
    files.AddFile("/home/src/u", "u");
    files.AddFile("/home/src/v/w", Pattern(130000));
    files.AddDir("/home/dst");
}

const std::vector<std::string> TreeItems = {"/home/src/t", "/home/src/u", "/home/src/v"};

} // namespace

TEST_CASE("Cancel after any step leaves no partial file and keeps the modes", "[files][copy]")
{
    size_t total = 0;
    {
        FakeFiles files;
        Tree(files);
        CopyJob job;
        REQUIRE(Start(files, TreeItems, "/home/dst", job) == Failure::None);
        total = Drain(job);
    }
    REQUIRE(total > 5);
    const std::map<std::string, std::string> sources = {{"t/a", Pattern(70000)},
                                                         {"t/sub/b", Pattern(3000)},
                                                         {"u", "u"},
                                                         {"v/w", Pattern(130000)}};
    for (size_t at = 0; at <= total; ++at)
    {
        CAPTURE(at);
        FakeFiles files;
        Tree(files);
        const auto before = files.nodes;
        CopyJob job;
        REQUIRE(Start(files, TreeItems, "/home/dst", job) == Failure::None);
        size_t steps = 0;
        bool running = true;
        while (steps < at && running)
        {
            running = job.Step();
            ++steps;
        }
        job.Cancel();
        size_t after = 0;
        while (job.Step())
        {
            REQUIRE(++after < 30);
        }
        const CopyState state = job.Progress().state;
        CHECK((state == CopyState::Cancelled || state == CopyState::Done));
        CHECK(Partials(files, "/home/dst", sources).empty());
        if (files.Has("/home/dst/t"))
        {
            CHECK(files.nodes["/home/dst/t"].mode == 0555);
        }
        if (files.Has("/home/dst/t/sub"))
        {
            CHECK(files.nodes["/home/dst/t/sub"].mode == 0500);
        }
        Audit(files, before);
    }
}

TEST_CASE("Cancel while asking ends the job at once", "[files][copy]")
{
    FakeFiles files;
    files.AddFile("/home/src/t/a", "aa");
    files.AddFile("/home/src/t/b", "bb");
    files.AddDir("/home/dst");
    files.denied.insert("/home/src/t/b");
    CopyJob job;
    REQUIRE(Start(files, {"/home/src/t"}, "/home/dst", job,
                  [](const CopyQuestion&) { return CopyAnswer::Later; }) == Failure::None);
    while (job.Question() == nullptr)
    {
        REQUIRE(job.Step());
    }
    job.Cancel();
    Drain(job, 20);
    CHECK(job.Progress().state == CopyState::Cancelled);
    CHECK(job.Stop() == Failure::Cancelled);
    CHECK(files.Data("/home/dst/t/a") == "aa");
    CHECK_FALSE(files.Has("/home/dst/t/b"));
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("every call failing in turn never breaks the invariants", "[files][copy]")
{
    const auto setup = [](FakeFiles& files)
    {
        files.AddFile("/home/src/t/a", Pattern(70000));
        files.AddFile("/home/src/t/sub/b", Pattern(300));
        files.AddLink("/home/src/t/l", "a");
        files.AddFile("/home/src/u", "u");
        files.AddDir("/home/dst");
    };
    const std::vector<std::string> sources = {"/home/src/t", "/home/src/u"};
    const std::map<std::string, std::string> contents = {
        {"t/a", Pattern(70000)}, {"t/sub/b", Pattern(300)}, {"u", "u"}};
    size_t total = 0;
    {
        FakeFiles files;
        setup(files);
        CopyJob job;
        Run(files, sources, "/home/dst", job);
        total = files.calls;
    }
    REQUIRE(total > 30);
    for (const Error error : {Error::Other, Error::Io, Error::NoSpace, Error::Denied})
    {
        for (const CopyAnswer answer : {CopyAnswer::Continue, CopyAnswer::Stop})
        {
            for (size_t at = 1; at <= total + 5; ++at)
            {
                CAPTURE(static_cast<int>(error), static_cast<int>(answer), at);
                FakeFiles files;
                setup(files);
                const auto before = files.nodes;
                files.fail_at = at;
                files.fail_error = error;
                std::string failed_call;
                bool asked_now = false;
                bool call_after_ask = false;
                files.after_call = [&](const std::string& call, const std::string&)
                {
                    if (files.calls == at)
                    {
                        failed_call = call;
                    }
                    call_after_ask = call_after_ask || asked_now;
                };
                CopyJob job;
                const Failure started =
                    Start(files, sources, "/home/dst", job,
                          [&](const CopyQuestion& question)
                          {
                              asked_now = true;
                              CHECK((question.failure == Failure::Denied ||
                                     question.failure == Failure::DriveGone));
                              return answer;
                          });
                if (started != Failure::None)
                {
                    continue;
                }
                size_t steps = 0;
                for (;;)
                {
                    asked_now = false;
                    if (!job.Step())
                    {
                        break;
                    }
                    REQUIRE(++steps < 5000);
                }
                CHECK_FALSE(call_after_ask);
                CHECK(files.OpenHandles() == 0);
                Audit(files, before);
                for (const std::string& path : Partials(files, "/home/dst", contents))
                {
                    CHECK((failed_call == "lstat" || failed_call == "unlink"));
                    CHECK(LeftNames(job, path, "/home/dst"));
                }
            }
        }
    }
}

TEST_CASE("a step stays within its bounds", "[files][copy]")
{
    FakeFiles files;
    for (int index = 0; index < 150; ++index)
    {
        files.AddFile("/home/src/t/f" + std::to_string(index), "x");
    }
    files.AddFile("/home/src/t/big", Pattern(300000));
    files.AddFile("/home/src/t/sub/deep/g", "g");
    files.AddLink("/home/src/t/l", "big");
    files.AddFile("/home/src/u", "u");
    files.AddDir("/home/dst");
    files.denied.insert("/home/src/t/f7");
    CopyJob job;
    bool asked = false;
    REQUIRE(Start(files, {"/home/src/t", "/home/src/u"}, "/home/dst", job,
                  [&](const CopyQuestion&)
                  {
                      asked = true;
                      return CopyAnswer::Continue;
                  }) == Failure::None);
    size_t lstats = 0;
    size_t operations = 0;
    bool after_ask = false;
    files.after_call = [&](const std::string& call, const std::string&)
    {
        after_ask = after_ask || asked;
        if (call == "lstat")
        {
            ++lstats;
        }
        if (call != "read_chunk" && call != "write_chunk" && call != "read_names" &&
            call != "opendir")
        {
            ++operations;
        }
    };
    const auto names_read = [&]
    {
        size_t names = 0;
        for (const auto& listing : files.listings)
        {
            names += listing.next;
        }
        return names;
    };
    size_t steps = 0;
    for (;;)
    {
        lstats = 0;
        operations = 0;
        asked = false;
        after_ask = false;
        const size_t names = names_read();
        const uint64_t bytes = job.Progress().bytes_done;
        const bool planning = job.Progress().state == CopyState::Planning;
        const bool more = job.Step();
        CHECK(lstats <= 64);
        CHECK(names_read() - names <= 256);
        CHECK(job.Progress().bytes_done - bytes <= 65536);
        if (!planning)
        {
            CHECK(operations <= 8);
        }
        CHECK_FALSE(after_ask);
        if (!more)
        {
            break;
        }
        REQUIRE(++steps < 5000);
    }
    CHECK(job.Progress().state == CopyState::Done);
}

TEST_CASE("progress only grows and ends at equal numbers", "[files][copy]")
{
    FakeFiles files;
    Tree(files);
    CopyJob job;
    REQUIRE(Start(files, TreeItems, "/home/dst", job) == Failure::None);
    CopyProgress last = job.Progress();
    for (;;)
    {
        const bool more = job.Step();
        const CopyProgress now = job.Progress();
        CHECK(now.bytes_done >= last.bytes_done);
        CHECK(now.entries_done >= last.entries_done);
        if (last.bytes_total != 0)
        {
            CHECK(now.bytes_total == last.bytes_total);
        }
        last = now;
        if (!more)
        {
            break;
        }
    }
    CHECK(last.bytes_total == 70000 + 3000 + 1 + 130000);
    CHECK(last.bytes_done == last.bytes_total);
    CHECK(last.entries_done == last.entries_total);
    CHECK(last.entries_total == 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1);
}

TEST_CASE("FAT16 refuses names it cannot hold and keeps case-blind names apart", "[files][copy]")
{
    SECTION("names it cannot hold")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Fat16);
        files.AddFile("/home/src/t/caf\xC3\xA9", "1");
        files.AddFile("/home/src/t/" + std::string(64, 'n'), "2");
        files.AddFile("/home/src/t/a:b", "3");
        files.AddFile("/home/src/t/fine", "4");
        int asked = 0;
        CopyJob job;
        Run(files, {"/home/src/t"}, "/mnt/usb", job,
            [&](const CopyQuestion&)
            {
                ++asked;
                return CopyAnswer::Stop;
            });
        CHECK(asked == 0);
        CHECK(job.Results()[0].skipped == 3);
        CHECK(files.Data("/mnt/usb/t/fine") == "4");
        for (const EntryProblem& problem : job.Problems())
        {
            CHECK(problem.failure == Failure::NameNotAllowed);
        }
    }
    SECTION("B and b in one folder")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Fat16);
        files.AddFile("/home/src/t/B", "upper");
        files.AddFile("/home/src/t/b", "lower");
        CopyJob job;
        Run(files, {"/home/src/t"}, "/mnt/usb", job);
        CHECK(files.Data("/mnt/usb/t/B") == "upper");
        CHECK(files.Data("/mnt/usb/t/b copy") == "lower");
        REQUIRE(job.Problems().size() == 1);
        CHECK(job.Problems()[0].failure == Failure::Renamed);
        CHECK(job.Problems()[0].relative == "b");
        CHECK(job.Results()[0].whole);
    }
    SECTION("a file of 4 GiB")
    {
        FakeFiles files;
        MakeUsb(files, VolumeKind::Fat16);
        files.AddFile("/home/src/big", "x");
        files.nodes["/home/src/big"].data.clear();
        CopyJob job;
        Run(files, {"/home/src/big"}, "/mnt/usb", job);
        CHECK(job.Progress().state == CopyState::Done);
    }
}

TEST_CASE("a file replaced under the job is never removed", "[files][copy]")
{
    FakeFiles files;
    MakeUsb(files, VolumeKind::Ext);
    files.volumes[Usb].limited = true;
    files.volumes[Usb].free_bytes = 100000;
    files.AddFile("/home/src/a", Pattern(10000));
    CopyJob job;
    REQUIRE(Start(files, {"/home/src/a"}, "/mnt/usb", job) == Failure::None);
    files.after_call = [&](const std::string& call, const std::string& path)
    {
        if (call == "create_exclusive")
        {
            files.volumes[Usb].free_bytes = 10;
        }
        if (call == "write_chunk")
        {
            files.Swap(path);
        }
    };
    Drain(job);
    CHECK(job.Stop() == Failure::NoSpace);
    CHECK(files.unlinked.empty());
    CHECK(files.Has("/mnt/usb/a"));
    CHECK(job.Results()[0].left == "a");
    CHECK_FALSE(job.Results()[0].whole);
}
