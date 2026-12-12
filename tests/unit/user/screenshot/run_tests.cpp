#include <catch2/catch_test_macros.hpp>

#include "../desktop/fake_peer.h"
#include "fake_files.h"
#include "user/screenshot/run.h"

#include <cerrno>
#include <string>
#include <vector>

namespace S = FeatherOS::Screenshot;
namespace W = FeatherOS::Desktop::Wire;
using FakePeers::FakePeer;
using FakeScreenshot::FakeFiles;

namespace
{

struct Rig
{
    FakePeer peer;
    FakeFiles files;
    std::string note = "screen";

    int Run()
    {
        S::RunRequest request;
        request.note = note;
        request.home = "/home/u";
        request.pid = 40;
        request.time.tm_year = 126;
        request.time.tm_mday = 1;
        return S::Run(peer, files, request);
    }

    std::vector<W::Notify> Notices() const
    {
        std::vector<W::Notify> notices;
        for (const W::Message& message : peer.requests)
        {
            if (message.opcode == W::Opcode::Notify)
            {
                notices.push_back(message.body.notify);
            }
        }
        return notices;
    }

    void CheckNotSaved(const std::string& reason)
    {
        CHECK(Run() == S::ExitNotSaved);
        const std::vector<W::Notify> notices = Notices();
        REQUIRE(notices.size() == 1);
        CHECK(std::string(notices[0].text) == "Screenshot not saved\n" + reason);
        CHECK(notices[0].flags == 0);
        CHECK(W::ValidNotify(notices[0]));
        CHECK(peer.violations.empty());
        CHECK(peer.bad_unmaps == 0);
        CHECK(peer.mappings.empty());
    }
};

} // namespace

TEST_CASE("screenshot.run: a saved shot is told once, with the file's name and Show",
          "[screenshot][run]")
{
    Rig rig;
    rig.note = "rect 1 2 3 4 to=documents";
    CHECK(rig.Run() == S::ExitSaved);
    REQUIRE(rig.peer.capture_requests.size() == 1);
    CHECK(rig.peer.capture_requests[0].kind == W::CaptureRectangle);
    const std::vector<W::Notify> notices = rig.Notices();
    REQUIRE(notices.size() == 1);
    const std::string name = "Screenshot 2026-01-01 at 00.00.00.png";
    CHECK(std::string(notices[0].text) == "Screenshot saved\n" + name);
    CHECK(notices[0].flags == (W::NoticeShowFolder | W::NoticeShowFile));
    CHECK(W::ValidNotify(notices[0]));
    CHECK(rig.files.nodes.count("/home/u/Documents/" + name) == 1);
    CHECK(rig.peer.violations.empty());
    CHECK(rig.peer.mappings.empty());
}

TEST_CASE("screenshot.run: each refusal of a capture is told once", "[screenshot][run]")
{
    for (const auto& [status, reason] :
         {std::pair<uint32_t, const char*>{W::CaptureClosed, "the screen is locked"},
          {W::CaptureNoWindow, "the window is gone"},
          {W::CaptureGone, "the window is gone"},
          {W::CaptureEmpty, "the area is off the screen"},
          {W::CaptureBusy, "the capture failed"},
          {W::CaptureRate, "the capture failed"}})
    {
        CAPTURE(status);
        Rig rig;
        rig.peer.capture_answer = {0, status, 0, 0, 0, 0, 0};
        rig.CheckNotSaved(reason);
        CHECK(rig.files.calls.empty());
    }
}

TEST_CASE("screenshot.run: no answer in 2 s is told as too long", "[screenshot][run]")
{
    Rig rig;
    rig.peer.answer_capture = false;
    const int64_t before = rig.peer.now;
    rig.CheckNotSaved("took too long");
    CHECK(rig.peer.now - before >= S::CaptureTimeoutMs);
    CHECK(rig.peer.hung_waits == 0);
}

TEST_CASE("screenshot.run: a buffer that cannot be made is a screen too large",
          "[screenshot][run]")
{
    Rig rig;
    rig.peer.fail_memory = true;
    rig.CheckNotSaved("screen too large to capture");
    CHECK(rig.peer.capture_requests.empty());
}

TEST_CASE("screenshot.run: a window picture too small is retried once", "[screenshot][run]")
{
    for (const bool succeeds : {true, false})
    {
        CAPTURE(succeeds);
        Rig rig;
        rig.note = "window 3";
        rig.peer.capture_answer = {0, W::CaptureTooSmall, 0, 0, 700, 500, 0};
        rig.peer.on_wait = [&]
        {
            if (succeeds && rig.peer.capture_requests.size() == 1)
            {
                rig.peer.capture_answer = {0, W::CaptureDone, 0, 0, 2, 2, 0};
            }
        };
        if (succeeds)
        {
            CHECK(rig.Run() == S::ExitSaved);
            CHECK(rig.Notices().size() == 1);
        }
        else
        {
            rig.CheckNotSaved("screen too large to capture");
        }
        CHECK(rig.peer.capture_requests.size() == 2);
        CHECK(rig.peer.violations.empty());
    }
}

TEST_CASE("screenshot.run: only a window picture is retried", "[screenshot][run]")
{
    Rig rig;
    rig.peer.capture_answer = {0, W::CaptureTooSmall, 0, 0, 700, 500, 0};
    rig.CheckNotSaved("screen too large to capture");
    CHECK(rig.peer.capture_requests.size() == 1);
}

TEST_CASE("screenshot.run: a file that cannot be saved is told once", "[screenshot][run]")
{
    for (const auto& [call, error, reason] :
         {std::tuple<const char*, int, const char*>{"write", ENOSPC, "the disk is full"},
          {"mkdir", EROFS, "the folder cannot be written"},
          {"open", EACCES, "the folder cannot be written"},
          {"open", ENOTDIR, "the folder cannot be written"},
          {"open", EEXIST, "a file of that name exists"}})
    {
        CAPTURE(call, error);
        Rig rig;
        rig.files.fail[call] = error;
        rig.CheckNotSaved(reason);
    }
}

TEST_CASE("screenshot.run: without the role it exits 2 and tells nothing", "[screenshot][run]")
{
    Rig rig;
    rig.peer.answer_capture = false;
    bool said = false;
    rig.peer.on_wait = [&]
    {
        if (!said && !rig.peer.capture_requests.empty())
        {
            said = true;
            W::Error error = {};
            error.code = static_cast<uint32_t>(W::ErrorCode::NotPermitted);
            rig.peer.Say(0, error);
            rig.peer.server_eof = true;
        }
    };
    CHECK(rig.Run() == S::ExitNotPermitted);
    CHECK(rig.Notices().empty());
    CHECK(rig.files.calls.empty());
    CHECK(rig.peer.mappings.empty());
}

TEST_CASE("screenshot.run: a bad note captures nothing", "[screenshot][run]")
{
    Rig rig;
    rig.note = "everything";
    CHECK(rig.Run() == S::ExitNotSaved);
    CHECK(rig.peer.requests.empty());
}
