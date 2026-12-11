#include <catch2/catch_test_macros.hpp>

#include "fake_files.h"
#include "user/screenshot/saver.h"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace S = FeatherOS::Screenshot;
namespace G = FeatherOS::Graphics;
using FakeScreenshot::FakeFiles;

namespace
{

const std::string Folder = "/home/u/Screenshots";
const std::string Name = "Screenshot 2026-12-10 at 09.05.07.png";
const std::string Final = Folder + "/" + Name;

const uint32_t Pixels[4] = {0xFF102030, 0xFF405060, 0xFF708090, 0xFFA0B0C0};

S::SaveRequest Request(pid_t pid)
{
    S::SaveRequest request;
    request.folder = Folder;
    request.pid = pid;
    request.time.tm_year = 126;
    request.time.tm_mon = 11;
    request.time.tm_mday = 10;
    request.time.tm_hour = 9;
    request.time.tm_min = 5;
    request.time.tm_sec = 7;
    request.image = {Pixels, 2, 2, 2, G::PixelFormat::Xrgb};
    return request;
}

std::string Part(pid_t pid)
{
    return Folder + "/.screenshot-" + std::to_string(pid) + ".part";
}

std::string Complete()
{
    FakeFiles files;
    REQUIRE(S::Save(files, Request(1)).error == 0);
    return files.nodes.at(Final).data;
}

size_t Entries(const FakeFiles& files)
{
    size_t count = 0;
    for (const auto& [path, node] : files.nodes)
    {
        count += path.starts_with(Folder + "/") ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("screenshot.saver: a save leaves the one file, a whole PNG", "[screenshot][saver]")
{
    FakeFiles files;
    files.write_limit = 7; // short writes are finished
    const S::Saved saved = S::Save(files, Request(40));
    CHECK(saved.error == 0);
    CHECK(saved.name == Name);
    CHECK(saved.name.size() == 37);
    CHECK(Entries(files) == 1);
    CHECK(files.OpenCount() == 0);
    const std::string& png = files.nodes.at(Final).data;
    CHECK(png == Complete());
    REQUIRE(png.size() > 20);
    CHECK(png.substr(1, 3) == "PNG");
    CHECK(png.substr(png.size() - 8, 4) == "IEND");
}

TEST_CASE("screenshot.saver: a crash after any call leaves what the table says",
          "[screenshot][saver]")
{
    const std::string whole = Complete();
    FakeFiles clean;
    REQUIRE(S::Save(clean, Request(40)).error == 0);
    const int calls = static_cast<int>(clean.calls.size());
    const auto first_open =
        std::find(clean.calls.begin(), clean.calls.end(), "open") - clean.calls.begin();
    const auto rename =
        std::find(clean.calls.begin(), clean.calls.end(), "rename") - clean.calls.begin();
    REQUIRE(rename == calls - 1);

    for (int after = 0; after <= calls; ++after)
    {
        CAPTURE(after);
        FakeFiles files;
        files.die_after = after;
        S::Save(files, Request(40));
        const bool part = files.nodes.count(Part(40)) != 0;
        const bool named = files.nodes.count(Final) != 0;
        const std::string left = named ? files.nodes.at(Final).data : std::string();
        // I10: nothing, empty, or whole.
        CHECK((!named || left.empty() || left == whole));
        CHECK(part == (after > first_open && after < calls));
        // The reservation is the third call from the end: open, close, rename.
        CHECK(named == (after >= calls - 2));
        CHECK((left == whole) == (after == calls));

        files.die_after = -1;
        files.calls.clear();
        const S::Saved again = S::Save(files, Request(41));
        REQUIRE(again.error == 0);
        CHECK(files.nodes.count(Part(40)) == 0);
        CHECK(files.nodes.count(Part(41)) == 0);
        // What the first run left under the name stays, and the second takes another.
        CHECK(again.name == (named ? "Screenshot 2026-12-10 at 09.05.07 (2).png" : Name));
        CHECK(files.nodes.at(Folder + "/" + again.name).data == whole);
        if (named)
        {
            CHECK(files.nodes.at(Final).data == left);
        }
        CHECK(Entries(files) == (named ? 2U : 1U));
    }
}

TEST_CASE("screenshot.saver: an existing name is never replaced", "[screenshot][saver]")
{
    FakeFiles files;
    files.nodes[Folder] = {true, ""};
    files.nodes[Final] = {false, "mine"};
    const S::Saved saved = S::Save(files, Request(40));
    CHECK(saved.error == 0);
    CHECK(saved.name == "Screenshot 2026-12-10 at 09.05.07 (2).png");
    CHECK(files.nodes.at(Final).data == "mine");
}

TEST_CASE("screenshot.saver: two savers in one second get two names", "[screenshot][saver]")
{
    FakeFiles files;
    // The first is between its part and its reservation when the second runs.
    struct Between
    {
        FakeFiles* files;
        S::Saved other;
        bool ran = false;
    } between{&files, {}};
    S::SaveRequest first = Request(40);
    static uint32_t tall[2 * 128];
    first.image = {tall, 2, 128, 2, G::PixelFormat::Xrgb};
    files.alive = {40, 41};
    first.context = &between;
    first.between = [](void* context)
    {
        auto* state = static_cast<Between*>(context);
        if (!state->ran)
        {
            state->ran = true;
            state->other = S::Save(*state->files, Request(41));
        }
    };
    const S::Saved saved = S::Save(files, first);
    REQUIRE(between.ran);
    CHECK(between.other.error == 0);
    CHECK(saved.error == 0);
    CHECK(saved.name != between.other.name);
    CHECK(Entries(files) == 2);
}

TEST_CASE("screenshot.saver: only a dead writer's part is swept", "[screenshot][saver]")
{
    FakeFiles files;
    files.nodes[Folder] = {true, ""};
    files.nodes[Part(50)] = {false, "live"};
    files.nodes[Part(51)] = {false, "dead"};
    // Our own number is from before a restart.
    files.nodes[Part(40)] = {false, "old"};
    const std::string others[] = {Folder + "/.screenshot-.part", Folder + "/.screenshot-5x.part",
                                  Folder + "/.screenshot-99999999999.part",
                                  Folder + "/screenshot-51.part", Folder + "/notes.txt"};
    for (const std::string& other : others)
    {
        files.nodes[other] = {false, "keep"};
    }
    files.alive = {50};
    CHECK(S::Save(files, Request(40)).error == 0);
    CHECK(files.nodes.at(Part(50)).data == "live");
    CHECK(files.nodes.count(Part(51)) == 0);
    CHECK(files.nodes.count(Part(40)) == 0);
    for (const std::string& other : others)
    {
        CHECK(files.nodes.count(other) == 1);
    }

    // A probe that is refused is not a dead process.
    files.nodes[Part(51)] = {false, "other"};
    files.fail["probe"] = EPERM;
    CHECK(S::Save(files, Request(40)).error == 0);
    CHECK(files.nodes.count(Part(51)) == 1);
}

TEST_CASE("screenshot.saver: a failure leaves no part and no name", "[screenshot][saver]")
{
    for (const auto& [call, error] : {std::pair<const char*, int>{"write", ENOSPC},
                                      {"close", ENOSPC},
                                      {"rename", EROFS},
                                      {"mkdir", EACCES}})
    {
        CAPTURE(call);
        FakeFiles files;
        files.fail[call] = error;
        const S::Saved saved = S::Save(files, Request(40));
        CHECK(saved.error == error);
        CHECK(saved.name.empty());
        CHECK(Entries(files) == 0);
        CHECK(files.OpenCount() == 0);
    }
    FakeFiles files;
    files.nodes[Folder] = {false, "a file"};
    CHECK(S::Save(files, Request(40)).error == ENOTDIR);
    CHECK(files.nodes.at(Folder).data == "a file");
}

TEST_CASE("screenshot.saver: the 99th number is the last", "[screenshot][saver]")
{
    FakeFiles files;
    files.nodes[Folder] = {true, ""};
    files.nodes[Final] = {false, "1"};
    for (int number = 2; number < S::MaxNameNumber; ++number)
    {
        files.nodes[Folder + "/Screenshot 2026-12-10 at 09.05.07 (" + std::to_string(number) +
                    ").png"] = {false, "taken"};
    }
    CHECK(S::Save(files, Request(40)).name == "Screenshot 2026-12-10 at 09.05.07 (99).png");
    const size_t before = Entries(files);
    const S::Saved saved = S::Save(files, Request(40));
    CHECK(saved.error == EEXIST);
    CHECK(Entries(files) == before);
}

TEST_CASE("screenshot.saver: the same order on a real filesystem", "[screenshot][saver]")
{
    char pattern[] = "/tmp/featheros-shot-XXXXXX";
    REQUIRE(mkdtemp(pattern) != nullptr);
    const std::filesystem::path root = pattern;
    S::PosixFiles files;
    S::SaveRequest request = Request(getpid());
    request.folder = (root / "Screenshots").string();
    const S::Saved first = S::Save(files, request);
    const S::Saved second = S::Save(files, request);
    CHECK(first.error == 0);
    CHECK(second.error == 0);
    CHECK(first.name != second.name);
    size_t count = 0;
    for (const auto& item : std::filesystem::directory_iterator(request.folder))
    {
        CHECK(item.file_size() > 0);
        ++count;
    }
    CHECK(count == 2);
    std::ofstream(root / "plain") << "x";
    request.folder = (root / "plain").string();
    CHECK(S::Save(files, request).error == ENOTDIR);
    std::filesystem::remove_all(root);
}
