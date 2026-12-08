#include <catch2/catch_test_macros.hpp>
#include "user/desktop/session/password_feed.h"
#include "user/desktop/session/removable.h"
#include "user/syscall_abi.h"

#include <cstring>
#include <new>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Session;
namespace User = FeatherOS::User;

namespace
{

constexpr uint32_t Person = 1000;

RemovablePeer Shell()
{
    RemovablePeer peer;
    peer.valid = true;
    peer.real_user = Person;
    peer.rights = User::RightPower | User::RightSignal;
    return peer;
}

MountPlan Plan(std::string_view disk, std::string_view type, std::string_view label)
{
    MountPlan plan;
    REQUIRE(PlanMount({disk, type, label}, Shell(), Person, &plan));
    return plan;
}

} // namespace

TEST_CASE("session T26: the mount point is /media and the kernel's disk name, never the label",
          "[session][removable][security]")
{
    for (const char* label : {"../etc", "/etc", "..", ".", "a/../../etc", "sda2", "", "etc\n",
                              "/media/../etc", "x y", "\xff\xfe"})
    {
        const MountPlan plan = Plan("sda1", "ext4", label);
        CHECK(std::string(plan.target) == "/media/sda1");
        CHECK(std::string(plan.source) == "sda1");
    }
    CHECK(std::string(Plan("vda6", "fat16", "../etc").target) == "/media/vda6");
    CHECK(std::string(Plan("nvme0n1p2", "ext2", "").target) == "/media/nvme0n1p2");
}

TEST_CASE("session T26: a disk name that is a path is refused", "[session][removable][security]")
{
    MountPlan plan;
    for (const char* name : {"", "../etc", "sda1/..", "/etc", "sda 1", "SDA1", "1sda", ".", "..",
                             "sda1\n", "sda1.", "a/b", "this_name_is_far_too_long"})
    {
        CHECK_FALSE(ValidDiskName(name));
        CHECK_FALSE(PlanMount({name, "ext4", "label"}, Shell(), Person, &plan));
    }
    for (const char* name : {"sda1", "vdb", "nvme0n1p1", "sdc12"})
    {
        CHECK(ValidDiskName(name));
    }
    CHECK_FALSE(PlanMount({"sda1", "ext4/..", "x"}, Shell(), Person, &plan));
    CHECK(IsMediaMountPoint("/media/sda1"));
    for (const char* path : {"/media", "/media/", "/media/..", "/media/../etc", "/media/sda1/x",
                             "/etc", "/mediax/sda1", "media/sda1"})
    {
        CHECK_FALSE(IsMediaMountPoint(path));
    }
}

TEST_CASE("session T26: removable mounts never run programs and never honour setuid bits",
          "[session][removable][security]")
{
    for (const char* type : {"ext2", "ext3", "ext4", "fat16"})
    {
        const MountPlan plan = Plan("sda1", type, "stick");
        CHECK((plan.flags & User::MountNoExecute) != 0);
        CHECK((plan.flags & User::MountSetuid) == 0);
        CHECK((plan.flags & User::MountReadOnly) == 0);
    }
}

TEST_CASE("session T26: every volume belongs to the asking session's user, FAT16 included",
          "[session][removable][security]")
{
    // The kernel accepts MountOwner on FAT16; without it the user sees uid 0 and cannot write.
    for (const char* type : {"ext2", "ext3", "ext4", "fat16"})
    {
        const MountPlan plan = Plan("sda1", type, "x");
        CHECK((plan.flags & User::MountOwner) != 0);
        CHECK(plan.owner == Person);
    }
}

TEST_CASE("session T26: who may ask: Power, the session's user, no view, no set-id start",
          "[session][removable][security][t30]")
{
    CHECK(JudgeMountRequest(Shell(), Person) == MountVerdict::Allowed);

    RemovablePeer peer = Shell();
    peer.rights = User::RightSignal;
    CHECK(JudgeMountRequest(peer, Person) == MountVerdict::Refused);

    peer = Shell();
    peer.real_user = 1001;
    CHECK(JudgeMountRequest(peer, Person) == MountVerdict::Refused);

    peer = Shell();
    peer.view = true;
    CHECK(JudgeMountRequest(peer, Person) == MountVerdict::Refused);

    peer = Shell();
    peer.set_id = true;
    CHECK(JudgeMountRequest(peer, Person) == MountVerdict::Disconnect);

    peer = Shell();
    peer.valid = false;
    CHECK(JudgeMountRequest(peer, Person) == MountVerdict::Refused);

    // A session of uid 0 or of no uid never gets a volume squashed to it.
    peer = Shell();
    peer.real_user = 0;
    CHECK(JudgeMountRequest(peer, 0) == MountVerdict::Refused);
    peer.real_user = 0xFFFFFFFFU;
    CHECK(JudgeMountRequest(peer, 0xFFFFFFFFU) == MountVerdict::Refused);

    MountPlan plan;
    peer = Shell();
    peer.rights = 0;
    CHECK_FALSE(PlanMount({"sda1", "ext4", ""}, peer, Person, &plan));
}

namespace
{

struct Pipe
{
    std::string bytes;
    size_t chunk = 1000;
    int fail_after = -1;
    int calls = 0;
};

ssize_t Take(void* context, const void* bytes, size_t length)
{
    Pipe* pipe = static_cast<Pipe*>(context);
    if (pipe->fail_after >= 0 && pipe->calls++ >= pipe->fail_after)
    {
        return -1;
    }
    const size_t taken = length < pipe->chunk ? length : pipe->chunk;
    pipe->bytes.append(static_cast<const char*>(bytes), taken);
    return static_cast<ssize_t>(taken);
}

ssize_t TakeNothing(void*, const void*, size_t)
{
    return 0;
}

bool Zero(const PasswordFeed& feed)
{
    // The object's own bytes: the buffer is its storage, so a forgotten feed is all zero.
    const unsigned char* raw = reinterpret_cast<const unsigned char*>(&feed);
    for (size_t index = 0; index < sizeof(feed); ++index)
    {
        if (raw[index] != 0)
        {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("session Q12: a password goes out as one line, in order, and is forgotten",
          "[session][password]")
{
    PasswordFeed feed;
    REQUIRE(feed.Add("old secret"));
    REQUIRE(feed.Add("new secret"));
    CHECK(feed.Lines() == 2);
    Pipe pipe;
    pipe.chunk = 3;
    CHECK(feed.Send(Take, &pipe));
    CHECK(pipe.bytes == "old secret\nnew secret\n");
    CHECK(feed.Lines() == 0);
    CHECK(Zero(feed));
}

TEST_CASE("session Q12: a password with a newline or a NUL, or too long, is refused",
          "[session][password]")
{
    PasswordFeed feed;
    CHECK_FALSE(feed.Add("one\ntwo"));
    CHECK_FALSE(feed.Add(std::string_view("a\0b", 3)));
    CHECK_FALSE(feed.AddNew("one\ntwo"));
    CHECK_FALSE(feed.Add(std::string(PasswordFeed::MaxLineLength + 1, 'x')));
    CHECK(feed.Lines() == 0);
    CHECK(feed.Add(std::string(PasswordFeed::MaxLineLength, 'x')));
    CHECK(feed.Add("y"));
    CHECK_FALSE(feed.Add("third"));
    CHECK(feed.Lines() == 2);
}

TEST_CASE("session Q12: an empty line is sent for an account with no password, but not as the new one",
          "[session][password]")
{
    PasswordFeed sudo;
    REQUIRE(sudo.Add(""));
    Pipe pipe;
    CHECK(sudo.Send(Take, &pipe));
    CHECK(pipe.bytes == "\n");

    PasswordFeed change;
    CHECK_FALSE(change.AddNew(""));
    CHECK(change.Lines() == 0);
    REQUIRE(change.Add(""));
    REQUIRE(change.AddNew("fresh"));
    CHECK(change.Lines() == 2);
    Pipe both;
    CHECK(change.Send(Take, &both));
    CHECK(both.bytes == "\nfresh\n");
}

TEST_CASE("session Q12: a failed or empty write still forgets", "[session][password]")
{
    PasswordFeed feed;
    Pipe pipe;
    CHECK_FALSE(feed.Send(Take, &pipe));
    REQUIRE(feed.Add("hunter2"));
    CHECK_FALSE(feed.Send(TakeNothing, &pipe));
    CHECK(Zero(feed));

    REQUIRE(feed.Add("hunter2"));
    pipe.chunk = 2;
    pipe.fail_after = 2;
    CHECK_FALSE(feed.Send(Take, &pipe));
    CHECK(Zero(feed));

}

TEST_CASE("session Q12: the destructor forgets what was never sent", "[session][password]")
{
    alignas(PasswordFeed) unsigned char storage[sizeof(PasswordFeed)];
    PasswordFeed* feed = new (storage) PasswordFeed;
    REQUIRE(feed->Add("leftover"));
    feed->~PasswordFeed();
    for (const unsigned char byte : storage)
    {
        CHECK(byte == 0);
    }
}
