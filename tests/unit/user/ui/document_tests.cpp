#include <catch2/catch_test_macros.hpp>

#include "fake_files.h"
#include "user/ui/directory_lister.h"
#include "user/ui/document.h"

#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace FeatherOS::UI;
using namespace FeatherOS::UI::TestFiles;

namespace
{

constexpr char Path[] = "/home/a.txt";

std::unique_ptr<Document> Open(FakeFiles& files, const std::string& path = Path,
                               bool is_new = false)
{
    return DocumentFactory::FromPath(files, path, is_new);
}

// The invariant of I20 at every call: the name holds the whole old content or the whole new one,
// with the old mode once it is the new one; a new file may be missing too.
void WatchSave(FakeFiles& files, const std::string& path, bool exists, bool* violated)
{
    const std::string old_data = "old";
    const uint32_t old_mode = 0755;
    // A file that Save makes gets 0644.
    const uint32_t new_mode = exists ? old_mode : 0644;
    files.before_call = [&files, path, exists, old_data, old_mode, new_mode, violated](size_t)
    {
        const auto it = files.nodes.find(path);
        if (it == files.nodes.end())
        {
            if (exists)
            {
                *violated = true;
            }
            return;
        }
        const bool old_state = exists && it->second.data == old_data && it->second.mode == old_mode;
        const bool new_state = it->second.data == "new" && it->second.mode == new_mode;
        if (it->second.kind != FileKind::File || (!old_state && !new_state))
        {
            *violated = true;
        }
    };
}

} // namespace

TEST_CASE("a saved file replaces the old one and keeps its mode", "[document]")
{
    for (const uint32_t mode : {0755U, 0600U, 0640U, 0444U, 0644U, 0777U})
    {
        FakeFiles files;
        files.AddFile(Path, "old", mode);
        auto document = Open(files);
        REQUIRE(document->Save("new contents") == Error::None);
        CHECK(files.Data(Path) == "new contents");
        CHECK(files.nodes[Path].mode == mode);
        CHECK(files.Temporaries("/home").empty());
        CHECK(files.Children("/home").size() == 1);
    }
}

TEST_CASE("the permission bits above 0777 are not copied", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old", 04755);
    REQUIRE(Open(files)->Save("x") == Error::None);
    CHECK(files.nodes[Path].mode == 0755);
}

TEST_CASE("a new file gets mode 0644 and is no longer new", "[document]")
{
    FakeFiles files;
    files.AddDir("/home");
    auto document = Open(files, "/home/new.txt", true);
    CHECK(document->IsNew());
    REQUIRE(document->Save("hello") == Error::None);
    CHECK_FALSE(document->IsNew());
    CHECK(files.Data("/home/new.txt") == "hello");
    CHECK(files.nodes["/home/new.txt"].mode == 0644);
    CHECK(files.Temporaries("/home").empty());
    REQUIRE(document->Save("again") == Error::None);
    CHECK(files.Data("/home/new.txt") == "again");
}

TEST_CASE("a failed save keeps a document new", "[document]")
{
    FakeFiles files;
    files.read_only = true;
    auto document = Open(files, "/home/new.txt", true);
    CHECK(document->Save("x") == Error::ReadOnly);
    CHECK(document->IsNew());
    CHECK_FALSE(files.Has("/home/new.txt"));
}

TEST_CASE(
    "the temporary is made with the old mode and the file system's refusal of modes is no error",
    "[document]")
{
    FakeFiles files;
    files.keeps_modes = false;
    files.AddFile(Path, "old", 0600);
    REQUIRE(Open(files)->Save("new") == Error::None);
    CHECK(files.Data(Path) == "new");
    CHECK(files.Temporaries("/home").empty());
}

TEST_CASE("a file system that ignores the mode of a created file still gets it set", "[document]")
{
    // The mode is asked at creation and again by SetMode; either alone keeps it, and the second is
    // what makes a umask or a kernel that ignores the first harmless.
    FakeFiles files;
    files.AddFile(Path, "old", 0755);
    std::vector<uint32_t> asked;
    files.before_call = [&files, &asked](size_t)
    {
        for (const auto& [path, node] : files.nodes)
        {
            if (path.find(".tmp") != std::string::npos)
            {
                asked.push_back(node.mode);
            }
        }
    };
    REQUIRE(Open(files)->Save("new") == Error::None);
    CHECK(files.nodes[Path].mode == 0755);
    CHECK(!asked.empty());
    CHECK(std::all_of(asked.begin(), asked.end(), [](uint32_t mode) { return mode == 0755; }));
}

TEST_CASE("save fails at every call in turn and the name keeps the old or the new content",
          "[document]")
{
    for (const bool exists : {true, false})
    {
        size_t total = 0;
        {
            FakeFiles files;
            if (exists)
            {
                files.AddFile(Path, "old", 0755);
            }
            REQUIRE(Open(files, Path, !exists)->Save("new") == Error::None);
            total = files.calls;
        }
        // Resolve (and a link check), Stat, create, write, mode, sync, close, Stat, rename.
        REQUIRE(total >= 9);
        for (size_t at = 1; at <= total; ++at)
        {
            INFO("exists " << exists << ", call " << at);
            FakeFiles files;
            if (exists)
            {
                files.AddFile(Path, "old", 0755);
            }
            bool violated = false;
            WatchSave(files, Path, exists, &violated);
            files.fail_at = at;
            auto document = Open(files, Path, !exists);
            const Error error = document->Save("new");
            files.before_call(0);
            files.before_call = nullptr;
            CHECK_FALSE(violated);
            CHECK(error != Error::None);
            CHECK(files.Data(Path) == (exists ? "old" : "<none>"));
            if (exists)
            {
                CHECK(files.nodes[Path].mode == 0755);
            }
            CHECK(files.Temporaries("/home").empty());
            CHECK(files.OpenHandles() == 0);
            CHECK(document->IsNew() == !exists);
            // And a retry after the fault works.
            files.fail_at = 0;
            CHECK(document->Save("new") == Error::None);
            CHECK(files.Data(Path) == "new");
            CHECK(files.nodes[Path].mode == (exists ? 0755U : 0644U));
        }
    }
}

TEST_CASE("a power cut after any call leaves the old or the new content and never touches a stale "
          "temporary",
          "[document]")
{
    for (const bool exists : {true, false})
    {
        for (const bool stale_same_pid : {false, true})
        {
            size_t total = 0;
            {
                FakeFiles files;
                if (exists)
                {
                    files.AddFile(Path, "old", 0755);
                }
                REQUIRE(Open(files, Path, !exists)->Save("new") == Error::None);
                total = files.calls;
            }
            for (size_t at = 1; at <= total + 1; ++at)
            {
                INFO("exists " << exists << ", stale " << stale_same_pid << ", cut at " << at);
                FakeFiles files;
                if (exists)
                {
                    files.AddFile(Path, "old", 0755);
                }
                files.AddFile("/home/.a.txt.5.tmp", "someone else's", 0600);
                bool violated = false;
                WatchSave(files, Path, exists, &violated);
                files.crash_from = at;
                (void)Open(files, Path, !exists)->Save("new");
                files.before_call(0);
                CHECK_FALSE(violated);
                files.before_call = nullptr;
                files.crash_from = 0;
                const std::string data = files.Data(Path);
                CHECK((data == "new" || data == (exists ? "old" : "<none>")));

                // After the reboot a process of the same number saves again, past what the first
                // left.
                if (stale_same_pid)
                {
                    files.pid = 7;
                }
                else
                {
                    files.pid = 8;
                }
                files.calls = 0;
                auto again = Open(files, Path, !exists);
                REQUIRE(again->Save("newer") == Error::None);
                CHECK(files.Data(Path) == "newer");
                CHECK(files.Data("/home/.a.txt.5.tmp") == "someone else's");
                CHECK(files.nodes["/home/.a.txt.5.tmp"].mode == 0600);
            }
        }
    }
}

TEST_CASE("a temporary of an earlier run with the same name is left and another name is taken",
          "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old", 0755);
    files.AddFile("/home/.a.txt.7.tmp", "stale 0", 0600);
    files.AddFile("/home/.a.txt.7.1.tmp", "stale 1", 0600);
    REQUIRE(Open(files)->Save("new") == Error::None);
    CHECK(files.Data(Path) == "new");
    CHECK(files.Data("/home/.a.txt.7.tmp") == "stale 0");
    CHECK(files.Data("/home/.a.txt.7.1.tmp") == "stale 1");
    CHECK(files.Temporaries("/home").size() == 2);
    for (const std::string& line : files.mutations)
    {
        CHECK(line.find("unlink") == std::string::npos);
    }
}

TEST_CASE("every temporary name is taken", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old");
    files.AddFile("/home/.a.txt.7.tmp", "s");
    for (int number = 1; number < DocumentTempTries; ++number)
    {
        files.AddFile("/home/.a.txt.7." + std::to_string(number) + ".tmp", "s");
    }
    CHECK(Open(files)->Save("new") == Error::Failed);
    CHECK(files.Data(Path) == "old");
    CHECK(files.Temporaries("/home").size() == static_cast<size_t>(DocumentTempTries));
}

TEST_CASE("nothing is deleted by pattern: only the saver's own temporary goes", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old");
    files.AddFile("/home/.a.txt.5.tmp", "other");
    files.AddFile("/home/.a.txt.tmp", "user's file");
    files.AddFile("/home/.b.txt.7.tmp", "b");
    files.fail_at = 7;
    CHECK(Open(files)->Save("new") != Error::None);
    CHECK(files.Data("/home/.a.txt.5.tmp") == "other");
    CHECK(files.Data("/home/.a.txt.tmp") == "user's file");
    CHECK(files.Data("/home/.b.txt.7.tmp") == "b");
    CHECK(files.Temporaries("/home").size() == 3);
}

TEST_CASE("a failed cleanup leaves a temporary and the old file", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old", 0755);
    files.fail_at = 7;
    files.unlink_fails = true;
    CHECK(Open(files)->Save("new") == Error::Failed);
    CHECK(files.Data(Path) == "old");
    CHECK(files.nodes[Path].mode == 0755);
    CHECK(files.Temporaries("/home").size() == 1);
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("each kind of failure has its error and leaves the old file", "[document]")
{
    struct Case
    {
        size_t call;
        FileError fault;
        Error expected;
    };
    // The calls of a save of an existing file: 1 Resolve, 2 Stat, 3 create, 4 write, 5 mode,
    // 6 sync, 7 close, 8 Stat, 9 rename.
    const Case cases[] = {
        {3, FileError::ReadOnly, Error::ReadOnly}, {3, FileError::Denied, Error::NotPermitted},
        {3, FileError::NoSpace, Error::NoSpace},   {4, FileError::NoSpace, Error::NoSpace},
        {4, FileError::TooBig, Error::TooLarge},   {5, FileError::Denied, Error::NotPermitted},
        {6, FileError::NoSpace, Error::NoSpace},   {7, FileError::NoSpace, Error::NoSpace},
        {9, FileError::Busy, Error::Busy},         {9, FileError::Denied, Error::NotPermitted},
        {9, FileError::ReadOnly, Error::ReadOnly}, {9, FileError::Failed, Error::Failed},
    };
    for (const Case& test : cases)
    {
        INFO("call " << test.call << ", fault " << static_cast<int>(test.fault));
        FakeFiles files;
        files.AddFile(Path, "old", 0755);
        files.fail_at = test.call;
        files.fail_error = test.fault;
        CHECK(Open(files)->Save("new") == test.expected);
        CHECK(files.Data(Path) == "old");
        CHECK(files.Temporaries("/home").empty());
        CHECK(files.OpenHandles() == 0);
    }
}

TEST_CASE("a full disk stops the write and removes the temporary", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old", 0755);
    files.capacity = 10;
    CHECK(Open(files)->Save("much more than ten bytes") == Error::NoSpace);
    CHECK(files.Data(Path) == "old");
    CHECK(files.Temporaries("/home").empty());
}

TEST_CASE("a write that makes no progress is a failure, not a loop", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old");
    files.zero_writes = true;
    CHECK(Open(files)->Save("new") == Error::Failed);
    CHECK(files.Data(Path) == "old");
    CHECK(files.Temporaries("/home").empty());
}

TEST_CASE("partial writes are completed", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old");
    files.write_chunk = 3;
    const std::string text(100, 'x');
    REQUIRE(Open(files)->Save(text) == Error::None);
    CHECK(files.Data(Path) == text);
}

TEST_CASE("an empty file is saved", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old");
    REQUIRE(Open(files)->Save("") == Error::None);
    CHECK(files.Data(Path).empty());
    CHECK(files.Has(Path));
}

TEST_CASE("a file that is open elsewhere is Busy, then saved once it is closed", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old", 0755);
    files.held.insert(Path);
    auto document = Open(files);
    CHECK(document->Save("new") == Error::Busy);
    CHECK(files.Data(Path) == "old");
    CHECK(files.Temporaries("/home").empty());
    files.held.clear();
    CHECK(document->Save("new") == Error::None);
    CHECK(files.Data(Path) == "new");
    CHECK(files.nodes[Path].mode == 0755);
}

TEST_CASE("a file of another owner is refused before anything is made", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, "old");
    files.nodes[Path].owner = 2;
    files.user = 1;
    CHECK(Open(files)->Save("new") == Error::NotPermitted);
    CHECK(files.Data(Path) == "old");
    CHECK(files.mutations.empty());

    files.user = 2;
    CHECK(Open(files)->Save("new") == Error::None);
    CHECK(files.nodes[Path].owner == 0);
}

TEST_CASE("a symbolic link is resolved and stays a link", "[document]")
{
    FakeFiles files;
    files.AddFile("/data/real.txt", "old", 0755);
    files.AddLink("/home/a.txt", "/data/real.txt");
    REQUIRE(Open(files)->Save("new") == Error::None);
    CHECK(files.Data("/data/real.txt") == "new");
    CHECK(files.nodes["/data/real.txt"].mode == 0755);
    CHECK(files.nodes["/home/a.txt"].kind == FileKind::Link);
    CHECK(files.Temporaries("/home").empty());
    CHECK(files.Temporaries("/data").empty());
    for (const std::string& line : files.mutations)
    {
        CHECK(line.find("/home") == std::string::npos);
    }

    files.AddLink("/home/b.txt", "a.txt");
    REQUIRE(Open(files, "/home/b.txt")->Save("newer") == Error::None);
    CHECK(files.Data("/data/real.txt") == "newer");
    CHECK(files.nodes["/home/b.txt"].kind == FileKind::Link);
}

TEST_CASE("a path through a linked folder saves in the real folder", "[document]")
{
    FakeFiles files;
    files.AddFile("/data/dir/f.txt", "old");
    files.AddLink("/home/ln", "/data/dir");
    REQUIRE(Open(files, "/home/ln/f.txt")->Save("new") == Error::None);
    CHECK(files.Data("/data/dir/f.txt") == "new");
    CHECK(files.Temporaries("/data/dir").empty());
    CHECK(files.Temporaries("/home").empty());

    auto fresh = Open(files, "/home/ln/g.txt", true);
    REQUIRE(fresh->Save("made") == Error::None);
    CHECK(files.Data("/data/dir/g.txt") == "made");
}

TEST_CASE("a broken link, a link loop and a link to a folder are not replaced", "[document]")
{
    FakeFiles files;
    files.AddLink("/home/dangling", "/nowhere/x");
    files.AddLink("/home/loop1", "/home/loop2");
    files.AddLink("/home/loop2", "/home/loop1");
    files.AddDir("/data/folder");
    files.AddLink("/home/tofolder", "/data/folder");
    CHECK(Open(files, "/home/dangling")->Save("x") == Error::NotAFile);
    CHECK(Open(files, "/home/loop1")->Save("x") == Error::Failed);
    CHECK(Open(files, "/home/tofolder")->Save("x") == Error::NotAFile);
    CHECK(files.nodes["/home/dangling"].kind == FileKind::Link);
    CHECK(files.nodes["/home/loop1"].kind == FileKind::Link);
    CHECK(files.nodes["/home/tofolder"].kind == FileKind::Link);
    CHECK(files.mutations.empty());
}

TEST_CASE("a folder, a missing folder and a file in place of a folder are refused", "[document]")
{
    FakeFiles files;
    files.AddDir("/home/folder");
    files.AddFile("/home/plain", "x");
    CHECK(Open(files, "/home/folder")->Save("x") == Error::NotAFile);
    CHECK(Open(files, "/home/folder/", true)->Save("x") == Error::NotAFile);
    CHECK(Open(files, "/missing/x.txt", true)->Save("x") == Error::NotFound);
    CHECK(Open(files, "/home/plain/x.txt", true)->Save("x") == Error::NotFound);
    CHECK(Open(files, "/home/missing/deeper/x.txt", true)->Save("x") == Error::NotFound);
    CHECK(files.mutations.empty());
    CHECK(files.Data("/home/plain") == "x");
}

TEST_CASE("names of 255 bytes are saved and their temporary is shorter", "[document]")
{
    const std::string longest(255, 'n');
    FakeFiles files;
    files.AddFile("/home/" + longest, "old", 0755);
    REQUIRE(Open(files, "/home/" + longest)->Save("new") == Error::None);
    CHECK(files.Data("/home/" + longest) == "new");
    CHECK(files.nodes["/home/" + longest].mode == 0755);
    CHECK(files.Temporaries("/home").empty());
    for (const std::string& line : files.mutations)
    {
        const size_t slash = line.rfind('/');
        CHECK(line.size() - slash - 1 <= 255);
    }

    const std::string fresh(255, 'f');
    auto document = Open(files, "/home/" + fresh, true);
    REQUIRE(document->Save("made") == Error::None);
    CHECK(files.Data("/home/" + fresh) == "made");
    CHECK(document->Name().Size() == 255);

    const std::string too_long(256, 't');
    CHECK(Open(files, "/home/" + too_long, true)->Save("x") == Error::Failed);
    CHECK(files.Temporaries("/home").empty());
}

TEST_CASE("two temporaries of two long names do not meet", "[document]")
{
    // Names that agree in their first 200 bytes get the same cut; the number or O_EXCL tells them
    // apart and neither is lost.
    const std::string base(210, 'q');
    FakeFiles files;
    files.AddFile("/home/" + base + "1", "one");
    files.AddFile("/home/" + base + "2", "two");
    files.AddFile("/home/." + base.substr(0, DocumentTempNameBytes) + ".7.tmp", "stale");
    REQUIRE(Open(files, "/home/" + base + "1")->Save("ONE") == Error::None);
    REQUIRE(Open(files, "/home/" + base + "2")->Save("TWO") == Error::None);
    CHECK(files.Data("/home/" + base + "1") == "ONE");
    CHECK(files.Data("/home/" + base + "2") == "TWO");
    CHECK(files.Temporaries("/home").size() == 1);
}

TEST_CASE("a name that is not valid UTF-8 is kept byte for byte", "[document]")
{
    const std::string name = "/home/\xFF\xFE.txt";
    FakeFiles files;
    files.AddFile(name, "old");
    auto document = Open(files, name);
    CHECK(document->Name().Bytes() == "\xFF\xFE.txt");
    REQUIRE(document->Save("new") == Error::None);
    CHECK(files.Data(name) == "new");
    std::string path;
    REQUIRE(RawPath::Of(*document, &path));
    CHECK(path == name);
}

TEST_CASE("read returns the whole file through short reads", "[document]")
{
    const std::string text = []
    {
        std::string built;
        for (int index = 0; index < 20000; ++index)
        {
            built += static_cast<char>('a' + index % 26);
        }
        return built;
    }();
    for (const size_t chunk : {size_t{1}, size_t{7}, size_t{8191}, size_t{100000}})
    {
        FakeFiles files;
        files.AddFile(Path, text);
        files.read_chunk = chunk;
        std::string bytes;
        REQUIRE(Open(files)->Read(&bytes) == Error::None);
        CHECK(bytes == text);
    }
}

TEST_CASE("read stops at the limit", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, std::string(100, 'x'));
    auto document = Open(files);
    std::string bytes = "stale";
    CHECK(document->Read(&bytes, 100) == Error::None);
    CHECK(bytes.size() == 100);
    CHECK(document->Read(&bytes, 99) == Error::TooLarge);
    CHECK(bytes.empty());
    CHECK(document->Read(&bytes, 0) == Error::TooLarge);
    files.AddFile("/home/empty", "");
    CHECK(Open(files, "/home/empty")->Read(&bytes, 0) == Error::None);
    CHECK(bytes.empty());
}

TEST_CASE("read measures the file as it reads: a file that grew is TooLarge", "[document]")
{
    FakeFiles files;
    files.AddFile(Path, std::string(10, 'x'));
    files.read_chunk = 4;
    files.before_call = [&files](size_t call)
    {
        // The status call is the first, opening the second; the file grows after them.
        if (call == 3)
        {
            files.nodes[Path].data = std::string(50, 'y');
        }
    };
    std::string bytes;
    CHECK(Open(files)->Read(&bytes, 20) == Error::TooLarge);
    CHECK(bytes.empty());
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("read of a missing file, a folder or a count past the request", "[document]")
{
    FakeFiles files;
    files.AddDir("/home/folder");
    std::string bytes;
    CHECK(Open(files, "/home/none", true)->Read(&bytes) == Error::NotFound);
    CHECK(Open(files, "/home/folder")->Read(&bytes) == Error::NotAFile);
    files.AddFile(Path, "data");
    files.read_overrun = true;
    CHECK(Open(files)->Read(&bytes) == Error::Damaged);
    CHECK(bytes.empty());
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("read follows a link", "[document]")
{
    FakeFiles files;
    files.AddFile("/data/real", "target");
    files.AddLink(Path, "/data/real");
    std::string bytes;
    REQUIRE(Open(files)->Read(&bytes) == Error::None);
    CHECK(bytes == "target");
}

TEST_CASE("read fails at every call in turn without leaking a handle", "[document]")
{
    size_t total = 0;
    {
        FakeFiles files;
        files.AddFile(Path, "some text");
        std::string bytes;
        REQUIRE(Open(files)->Read(&bytes) == Error::None);
        total = files.calls;
    }
    for (size_t at = 1; at <= total; ++at)
    {
        FakeFiles files;
        files.AddFile(Path, "some text");
        files.fail_at = at;
        std::string bytes = "stale";
        const Error error = Open(files)->Read(&bytes);
        // The close of a read is not reported.
        if (at == total)
        {
            CHECK(error == Error::None);
        }
        else
        {
            CHECK(error != Error::None);
            CHECK(bytes.empty());
        }
        CHECK(files.OpenHandles() == 0);
    }
}

TEST_CASE("the name of a document is the last part of its path", "[document]")
{
    FakeFiles files;
    CHECK(Open(files, "/a/b/c.txt")->Name().Bytes() == "c.txt");
    CHECK(Open(files, "plain")->Name().Bytes() == "plain");
    CHECK(Open(files, "/a/b/c.txt", true)->IsNew());
}

TEST_CASE("every error has a sentence without a path", "[document]")
{
    for (int value = 0; value <= static_cast<int>(Error::Failed); ++value)
    {
        const std::string text = DescribeDocumentError(static_cast<Error>(value));
        CHECK_FALSE(text.empty());
        CHECK(text.find('/') == std::string::npos);
    }
}

namespace
{

void Fill(FakeFiles& files, const std::string& directory, size_t count)
{
    files.AddDir(directory);
    for (size_t index = 0; index < count; ++index)
    {
        files.AddFile(directory + "/f" + std::to_string(index), std::string(index, 'x'));
    }
}

DirectoryLister::State Run(DirectoryLister& lister, size_t* steps = nullptr)
{
    size_t taken = 0;
    while (lister.Step() == DirectoryLister::State::Reading)
    {
        ++taken;
    }
    if (steps != nullptr)
    {
        *steps = taken;
    }
    return lister.GetState();
}

} // namespace

TEST_CASE("the lister sorts folders first, then by bytes, and marks hidden names", "[document]")
{
    FakeFiles files;
    files.AddDir("/d");
    files.AddFile("/d/b.txt", "bb");
    files.AddFile("/d/B.txt", "B");
    files.AddFile("/d/.hidden", "h");
    files.AddFile("/d/\xC3\xA9", "e");
    files.AddFile("/d/z", "");
    files.AddDir("/d/zdir");
    files.AddDir("/d/Adir");
    files.AddDir("/d/.hdir");
    DirectoryLister lister(files, "/d");
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    std::vector<std::string> names;
    for (const DirectoryEntry& entry : lister.Entries())
    {
        names.push_back(entry.name);
    }
    const std::vector<std::string> expected = {".hdir", "Adir",  "zdir", ".hidden",
                                               "B.txt", "b.txt", "z",    "\xC3\xA9"};
    CHECK(names == expected);
    CHECK(lister.Entries()[0].hidden);
    CHECK(lister.Entries()[0].kind == EntryKind::Directory);
    CHECK_FALSE(lister.Entries()[1].hidden);
    CHECK(lister.Entries()[3].hidden);
    CHECK(lister.Entries()[5].size == 2);
    CHECK_FALSE(lister.More());
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("the lister marks links and broken links", "[document]")
{
    FakeFiles files;
    files.AddDir("/d");
    files.AddFile("/data/real", "12345");
    files.AddDir("/data/dir");
    files.AddLink("/d/tofile", "/data/real");
    files.AddLink("/d/todir", "/data/dir");
    files.AddLink("/d/dangling", "/nowhere");
    files.AddLink("/d/loop1", "/d/loop2");
    files.AddLink("/d/loop2", "/d/loop1");
    DirectoryLister lister(files, "/d");
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    std::map<std::string, DirectoryEntry> by_name;
    for (const DirectoryEntry& entry : lister.Entries())
    {
        by_name[entry.name] = entry;
    }
    CHECK(by_name["tofile"].kind == EntryKind::File);
    CHECK(by_name["tofile"].link);
    CHECK(by_name["tofile"].size == 5);
    CHECK(by_name["todir"].kind == EntryKind::Directory);
    CHECK(by_name["todir"].link);
    CHECK(by_name["dangling"].kind == EntryKind::BrokenLink);
    CHECK(by_name["loop1"].kind == EntryKind::BrokenLink);
    CHECK(by_name["dangling"].link);
    CHECK(lister.Entries()[0].name == "todir");
}

TEST_CASE("the lister reads 256 names a step and keeps 10 000", "[document]")
{
    FakeFiles files;
    Fill(files, "/big", 12000);
    DirectoryLister lister(files, "/big");
    size_t largest = 0;
    size_t steps = 0;
    while (lister.GetState() == DirectoryLister::State::Reading)
    {
        const size_t before = files.names_read;
        lister.Step();
        largest = std::max(largest, files.names_read - before);
        ++steps;
    }
    CHECK(largest == 256);
    CHECK(steps >= 40);
    CHECK(lister.GetState() == DirectoryLister::State::Done);
    CHECK(lister.Entries().size() == 10000);
    CHECK(lister.More());
    CHECK(std::is_sorted(lister.Entries().begin(), lister.Entries().end(),
                         [](const auto& left, const auto& right)
                         { return left.name < right.name; }));
    // One name past the limit shows there are more; the kernel is not asked for the other 1999.
    CHECK(files.names_read == 10001);
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("exactly 10 000 names are all there is; 10 001 is more", "[document]")
{
    for (const size_t count : {size_t{0}, size_t{1}, size_t{255}, size_t{256}, size_t{257},
                               size_t{9999}, size_t{10000}, size_t{10001}})
    {
        INFO("count " << count);
        FakeFiles files;
        Fill(files, "/big", count);
        DirectoryLister lister(files, "/big");
        REQUIRE(Run(lister) == DirectoryLister::State::Done);
        CHECK(lister.Entries().size() == std::min<size_t>(count, 10000));
        CHECK(lister.More() == (count > 10000));
    }
}

TEST_CASE("a step asked for more than 256 names reads 256", "[document]")
{
    FakeFiles files;
    Fill(files, "/big", 600);
    DirectoryLister lister(files, "/big");
    lister.Step(100000);
    CHECK(files.names_read == 256);
    lister.Step(0);
    CHECK(files.names_read == 257);
}

TEST_CASE("the lister's cancel stops it at once and closes the folder", "[document]")
{
    FakeFiles files;
    Fill(files, "/big", 300);
    DirectoryLister lister(files, "/big");
    lister.Step();
    REQUIRE(files.OpenHandles() == 1);
    const size_t calls = files.calls;
    lister.Cancel();
    CHECK(lister.GetState() == DirectoryLister::State::Cancelled);
    CHECK(files.OpenHandles() == 0);
    CHECK(lister.Step() == DirectoryLister::State::Cancelled);
    CHECK(files.calls == calls);

    DirectoryLister early(files, "/big");
    early.Cancel();
    CHECK(early.Step() == DirectoryLister::State::Cancelled);
    CHECK(files.calls == calls);

    DirectoryLister finished(files, "/home");
    REQUIRE(Run(finished) == DirectoryLister::State::Done);
    finished.Cancel();
    CHECK(finished.GetState() == DirectoryLister::State::Done);
}

TEST_CASE("a lister that is dropped closes its folder", "[document]")
{
    FakeFiles files;
    Fill(files, "/big", 300);
    {
        DirectoryLister lister(files, "/big");
        lister.Step();
        CHECK(files.OpenHandles() == 1);
    }
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("the lister refuses a missing folder and a file", "[document]")
{
    FakeFiles files;
    files.AddFile("/home/plain", "x");
    DirectoryLister missing(files, "/nope");
    CHECK(missing.Step() == DirectoryLister::State::Failed);
    CHECK(missing.Error() == Error::NotFound);
    DirectoryLister file(files, "/home/plain");
    CHECK(file.Step() == DirectoryLister::State::Failed);
    CHECK(file.Error() == Error::NotAFile);
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("the lister survives a fault at every call", "[document]")
{
    size_t total = 0;
    {
        FakeFiles files;
        Fill(files, "/d", 5);
        files.AddLink("/d/bad", "/nowhere");
        DirectoryLister lister(files, "/d");
        REQUIRE(Run(lister) == DirectoryLister::State::Done);
        total = files.calls;
    }
    for (size_t at = 1; at <= total; ++at)
    {
        FakeFiles files;
        Fill(files, "/d", 5);
        files.AddLink("/d/bad", "/nowhere");
        files.fail_at = at;
        {
            DirectoryLister lister(files, "/d");
            const DirectoryLister::State state = Run(lister);
            CHECK(
                (state == DirectoryLister::State::Done || state == DirectoryLister::State::Failed));
            CHECK(lister.Entries().size() <= 6);
            if (state == DirectoryLister::State::Failed)
            {
                CHECK(lister.Error() != Error::None);
            }
        }
        CHECK(files.OpenHandles() == 0);
    }
}

TEST_CASE("the lister skips names that cannot be names and keeps odd ones", "[document]")
{
    FakeFiles files;
    files.AddDir("/d");
    files.AddFile("/d/\xFF\xFE", "x");
    files.AddFile("/d/\xE2\x80\xAE"
                  "rtl",
                  "x");
    files.listing_extra = {"", "a/b", std::string("nul\0x", 5), std::string(256, 'l')};
    DirectoryLister lister(files, "/d");
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    REQUIRE(lister.Entries().size() == 2);
    CHECK(lister.Entries()[0].display.Bytes() == lister.Entries()[0].name);
}

TEST_CASE("the lister keeps going past a name that vanished", "[document]")
{
    FakeFiles files;
    files.AddDir("/d");
    files.AddFile("/d/a", "1");
    files.listing_extra = {"ghost"};
    DirectoryLister lister(files, "/d");
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    REQUIRE(lister.Entries().size() == 1);
    CHECK(lister.Entries()[0].name == "a");
}

TEST_CASE("the lister of the root has no double slash", "[document]")
{
    FakeFiles files;
    files.AddFile("/top", "x");
    DirectoryLister lister(files, "/");
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    bool found = false;
    for (const DirectoryEntry& entry : lister.Entries())
    {
        found = found || (entry.name == "top" && entry.size == 1);
    }
    CHECK(found);
}

TEST_CASE("a folder of hostile names that are all unusable ends", "[document]")
{
    FakeFiles files;
    files.AddDir("/d");
    files.listing_extra.assign(DirectoryNamesRead + 5000, "a/b");
    DirectoryLister lister(files, "/d");
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    CHECK(lister.Entries().empty());
    CHECK(lister.More());
    CHECK(files.names_read == DirectoryNamesRead + 1);
}

namespace
{

std::string TemporaryFolder()
{
    const char* base = getenv("TMPDIR");
    std::string pattern = std::string(base != nullptr ? base : "/tmp") + "/featheros-doc-XXXXXX";
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    REQUIRE(mkdtemp(buffer.data()) != nullptr);
    return buffer.data();
}

void Write(const std::string& path, const std::string& text, mode_t mode)
{
    FILE* file = fopen(path.c_str(), "w");
    REQUIRE(file != nullptr);
    fwrite(text.data(), 1, text.size(), file);
    fclose(file);
    REQUIRE(chmod(path.c_str(), mode) == 0);
}

} // namespace

TEST_CASE("the system's files save, read and list in a real folder", "[document]")
{
    const std::string folder = TemporaryFolder();
    const std::string file = folder + "/a.txt";
    const std::string link = folder + "/link.txt";
    const std::string fresh = folder + "/fresh.txt";
    Write(file, "old", 0755);
    REQUIRE(symlink("a.txt", link.c_str()) == 0);

    auto through_link = DocumentFactory::FromPath(link, false);
    REQUIRE(through_link->Save("new contents") == Error::None);
    std::string bytes;
    auto document = DocumentFactory::FromPath(file, false);
    REQUIRE(document->Read(&bytes) == Error::None);
    CHECK(bytes == "new contents");
    struct stat status;
    REQUIRE(lstat(link.c_str(), &status) == 0);
    CHECK(S_ISLNK(status.st_mode));
    REQUIRE(stat(file.c_str(), &status) == 0);
    CHECK((status.st_mode & 0777) == 0755);

    auto made = DocumentFactory::FromPath(fresh, true);
    REQUIRE(made->Save("hello") == Error::None);
    CHECK_FALSE(made->IsNew());
    REQUIRE(made->Read(&bytes) == Error::None);
    CHECK(bytes == "hello");

    CHECK(DocumentFactory::FromPath(folder, false)->Read(&bytes) == Error::NotAFile);
    CHECK(DocumentFactory::FromPath(folder, false)->Save("x") == Error::NotAFile);
    CHECK(DocumentFactory::FromPath(folder + "/none/x", true)->Save("x") == Error::NotFound);
    CHECK(DocumentFactory::FromPath(folder + "/none", false)->Read(&bytes) == Error::NotFound);

    DirectoryLister lister(SystemDocumentFiles(), folder);
    REQUIRE(Run(lister) == DirectoryLister::State::Done);
    std::vector<std::string> names;
    for (const DirectoryEntry& entry : lister.Entries())
    {
        names.push_back(entry.name);
    }
    CHECK(names == std::vector<std::string>{"a.txt", "fresh.txt", "link.txt"});
    CHECK(lister.Entries()[2].link);
    CHECK(lister.Entries()[2].size == 12);

    REQUIRE(unlink(link.c_str()) == 0);
    REQUIRE(unlink(file.c_str()) == 0);
    REQUIRE(unlink(fresh.c_str()) == 0);
    REQUIRE(rmdir(folder.c_str()) == 0);
}

TEST_CASE("a descriptor whose path names its node is saved in place", "[document][descriptor]")
{
    FakeFiles files;
    files.AddFile(Path, "old", 0644);
    files.nodes[Path].id = 11;
    files.descriptors[5] = Path;
    auto document = DocumentFactory::FromDescriptor(files, 5, Path);
    REQUIRE(document != nullptr);
    CHECK_FALSE(document->ReadOnly());
    CHECK(document->Save("new") == Error::None);
    CHECK(files.Data(Path) == "new");
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("a descriptor with a foreign path is read-only and never saved", "[document][descriptor]")
{
    FakeFiles files;
    files.AddFile("/secret/key", "the bytes", 0600);
    files.nodes["/secret/key"].id = 11;
    files.AddFile(Path, "other", 0644);
    files.nodes[Path].id = 12;
    files.descriptors[5] = "/secret/key";
    auto document = DocumentFactory::FromDescriptor(files, 5, Path);
    REQUIRE(document != nullptr);
    CHECK(document->ReadOnly());
    CHECK(document->Save("overwritten") == Error::ReadOnly);
    CHECK(files.Data(Path) == "other");
    CHECK(files.Data("/secret/key") == "the bytes");
    std::string bytes;
    CHECK(document->Read(&bytes) == Error::None);
    CHECK(bytes == "the bytes");
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("a descriptor-only document keeps up to the limit it was made with",
          "[document][descriptor]")
{
    FakeFiles files;
    files.AddFile("/secret/key", std::string(5000, 'x'), 0600);
    files.nodes["/secret/key"].id = 11;
    files.descriptors[5] = "/secret/key";
    auto small = DocumentFactory::FromDescriptor(files, 5, Path, 4096);
    REQUIRE(small != nullptr);
    std::string bytes;
    CHECK(small->Read(&bytes) == Error::TooLarge);

    files.descriptors[6] = "/secret/key";
    auto large = DocumentFactory::FromDescriptor(files, 6, Path, 8192);
    REQUIRE(large != nullptr);
    CHECK(large->Read(&bytes, 8192) == Error::None);
    CHECK(bytes.size() == 5000);
}

TEST_CASE("a descriptor and a path on two volumes, or with no node numbers, are not one file",
          "[document][descriptor]")
{
    for (const int variant : {0, 1})
    {
        FakeFiles files;
        files.AddFile(Path, "data", 0644);
        files.nodes[Path].id = variant == 0 ? 11 : 0;
        files.nodes[Path].volume = 1;
        files.AddFile("/mnt/a.txt", "data", 0644);
        files.nodes["/mnt/a.txt"].id = variant == 0 ? 11 : 0;
        files.nodes["/mnt/a.txt"].volume = variant == 0 ? 2 : 1;
        files.descriptors[5] = "/mnt/a.txt";
        auto document = DocumentFactory::FromDescriptor(files, 5, Path);
        REQUIRE(document != nullptr);
        CHECK(document->ReadOnly());
        CHECK(document->Save("x") == Error::ReadOnly);
    }
}

TEST_CASE("a held descriptor keeps the name it came with and is never saved", "[document][descriptor]")
{
    FakeFiles files;
    files.AddFile("/other/x", "bytes", 0644);
    files.descriptors[5] = "/other/x";
    files.descriptors[6] = "/other/x";
    auto named = DocumentFactory::FromHeld(files, 5, "changes.txt");
    REQUIRE(named != nullptr);
    CHECK(named->Name().Bytes() == "changes.txt");
    CHECK(named->ReadOnly());
    std::string bytes;
    CHECK(named->Read(&bytes) == Error::None);
    CHECK(bytes == "bytes");
    auto unnamed = DocumentFactory::FromHeld(files, 6, "");
    REQUIRE(unnamed != nullptr);
    CHECK(unnamed->Name().Bytes() == "Untitled");
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("a launch document of a confined app keeps the name its claim ends in",
          "[document][descriptor]")
{
    FakeFiles files;
    files.AddFile("/home/u/changes.txt", "bytes", 0644);
    files.descriptors[5] = "/home/u/changes.txt";
    auto document = DocumentFactory::FromDescriptor(files, 5, "/changes.txt");
    REQUIRE(document != nullptr);
    CHECK(document->Name().Bytes() == "changes.txt");
    CHECK(document->ReadOnly());
}

TEST_CASE("a descriptor that is no regular file makes no document and is closed",
          "[document][descriptor]")
{
    FakeFiles files;
    files.AddDir("/home");
    files.descriptors[5] = "/home";
    CHECK(DocumentFactory::FromDescriptor(files, 5, "/home/x") == nullptr);
    CHECK(DocumentFactory::FromDescriptor(files, 6, "/home/x") == nullptr);
    CHECK(files.adopted == std::vector<int>{5, 6});
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("a held document too large to read says so", "[document][descriptor]")
{
    FakeFiles files;
    files.AddFile("/other/big", std::string(100, 'x'), 0644);
    files.descriptors[5] = "/other/big";
    auto document = DocumentFactory::FromDescriptor(files, 5, "/home/x");
    REQUIRE(document != nullptr);
    std::string bytes;
    CHECK(document->Read(&bytes, 10) == Error::TooLarge);
    CHECK(bytes.empty());
}
