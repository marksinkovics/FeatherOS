#include <catch2/catch_test_macros.hpp>
#include "user/desktop/session/password_feed.h"
#include "user/desktop/session/removable.h"
#include "user/desktop/session/session_wire.h"
#include "user/syscall_abi.h"

#include <cstring>
#include <map>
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
    REQUIRE(PlanMount({disk, type, label}, Shell(), Person, "", &plan));
    return plan;
}

} // namespace

TEST_CASE("session T26: a label that is a path, hidden or too long mounts at the disk name",
          "[session][removable][security]")
{
    for (const char* label :
         {"../etc", "/etc", "..", ".", "a/../../etc", "", "etc\n", "/media/../etc", ".hidden",
          "tab\there", "del\x7f", "123456789012345678901234567890123", "\xff\xfe", "a\xc3",
          "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe0\x80\xaf"})
    {
        const MountPlan plan = Plan("sda1", "ext4", label);
        CHECK(std::string(plan.target) == "/media/sda1");
        CHECK(std::string(plan.source) == "sda1");
    }
    CHECK(std::string(Plan("vda6", "fat16", "../etc").target) == "/media/vda6");
    CHECK(std::string(Plan("nvme0n1p2", "ext2", "").target) == "/media/nvme0n1p2");
}

TEST_CASE("session M19: a plain label names the mount point; a taken one gets -2, -3",
          "[session][removable][security]")
{
    CHECK(std::string(Plan("sda1", "fat32", "x y").target) == "/media/x y");
    CHECK(std::string(Plan("sda1", "fat32", "sda2").target) == "/media/sda2");
    CHECK(std::string(Plan("sda1", "fat32", "\xf0\x9f\x92\xbe").target) ==
          "/media/\xf0\x9f\x92\xbe");
    CHECK(std::string(Plan("sda1", "fat32", "\xc3\xa9t\xc3\xa9").target) ==
          "/media/\xc3\xa9t\xc3\xa9");
    CHECK(std::string(Plan("sda1", "fat32", "12345678901234567890123456789012").target) ==
          "/media/12345678901234567890123456789012");

    MountPlan plan;
    REQUIRE(PlanMount({"sda1", "fat32", "STICK"}, Shell(), Person,
                      "vda1 / ext4 rw\nsdb1 /media/STICK fat32 rw\n", &plan));
    CHECK(std::string(plan.target) == "/media/STICK-2");
    REQUIRE(PlanMount({"sda1", "fat32", "MY STICK"}, Shell(), Person,
                      "sdb1 /media/MY\\040STICK fat32 rw\nsdc1 /media/MY\\040STICK-2 fat32 rw\n",
                      &plan));
    CHECK(std::string(plan.target) == "/media/MY STICK-3");
    REQUIRE(PlanMount({"sda1", "fat32", "../etc"}, Shell(), Person, "sdb1 /media/sda1 ext4 rw\n",
                      &plan));
    CHECK(std::string(plan.target) == "/media/sda1-2");
}

TEST_CASE("session M19: mounts are found by source, their points decoded", "[session][removable]")
{
    CHECK(UnescapeWord("MY\\040STICK") == "MY STICK");
    CHECK(UnescapeWord("a\\134b\\011") == "a\\b\t");
    CHECK(UnescapeWord("x\\9y\\04") == "x\\9y\\04");
    constexpr char mounts[] = "vda1 / ext4 rw\n"
                              "sda1 /mnt ext4 rw\n"
                              "sda1 /media/MY\\040STICK fat32 rw\n"
                              "sda2 /media/sda2 fat16 rw\n";
    CHECK(MediaPointOf(mounts, "sda1") == "/media/MY STICK");
    CHECK(MediaPointOf(mounts, "sda2") == "/media/sda2");
    CHECK(MediaPointOf(mounts, "sda") == "");
    CHECK(MediaPointOf(mounts, "vda1") == "");
    CHECK(MediaName("x y", "sda1") == "x y");
    CHECK(MediaName("../etc", "sda1") == "sda1");
}

TEST_CASE("session T26: a disk name that is a path is refused", "[session][removable][security]")
{
    MountPlan plan;
    for (const char* name : {"", "../etc", "sda1/..", "/etc", "sda 1", "SDA1", "1sda", ".", "..",
                             "sda1\n", "sda1.", "a/b", "this_name_is_far_too_long"})
    {
        CHECK_FALSE(ValidDiskName(name));
        CHECK_FALSE(PlanMount({name, "ext4", "label"}, Shell(), Person, "", &plan));
    }
    for (const char* name : {"sda1", "vdb", "nvme0n1p1", "sdc12"})
    {
        CHECK(ValidDiskName(name));
    }
    CHECK_FALSE(PlanMount({"sda1", "ext4/..", "x"}, Shell(), Person, "", &plan));
    CHECK(IsMediaMountPoint("/media/sda1"));
    CHECK(IsMediaMountPoint("/media/MY STICK-2"));
    for (const char* path : {"/media", "/media/", "/media/..", "/media/../etc", "/media/sda1/x",
                             "/etc", "/mediax/sda1", "media/sda1", "/media/.x", "/media/a\nb"})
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
    CHECK_FALSE(PlanMount({"sda1", "ext4", ""}, peer, Person, "", &plan));
}

namespace
{

constexpr char Listing[] = "vda    65536 512 virtio\n"
                           "vda1 32768 512 ext4\n"
                           "sda    65536 512 usb removable rw\n"
                           "sda1 32768 512 ext4\n"
                           "sda2 16384 512 fat16\n"
                           "sda3 1024 512 -\n"
                           "sdb    65536 512 usb removable rw ejected\n"
                           "sdb1 32768 512 fat16\n";

class FakeHost final : public RemovableHost
{
public:
    std::string Partitions() override
    {
        return partitions;
    }

    std::string Mounts() override
    {
        return mounts;
    }

    PathFacts Inspect(const char* path) override
    {
        const auto found = paths.find(path);
        return found == paths.end() ? PathFacts() : found->second;
    }

    int MakeDirectory(const char* path) override
    {
        calls.push_back(std::string("mkdir ") + path);
        PathFacts facts;
        facts.exists = true;
        facts.directory = true;
        paths.emplace(path, facts);
        return 0;
    }

    int RemoveDirectory(const char* path) override
    {
        calls.push_back(std::string("rmdir ") + path);
        paths.erase(path);
        return 0;
    }

    int Mount(const MountPlan& plan) override
    {
        calls.push_back(std::string("mount ") + plan.source + " " + plan.target + " " + plan.type);
        last = plan;
        return mount_error;
    }

    int Unmount(const char* target) override
    {
        calls.push_back(std::string("umount ") + target);
        return 0;
    }

    int Eject(const char* disk) override
    {
        calls.push_back(std::string("eject ") + disk);
        return 0;
    }

    std::string partitions = Listing;
    std::string mounts = "vda1 / ext4 rw\n";
    std::map<std::string, PathFacts> paths;
    std::vector<std::string> calls;
    MountPlan last;
    int mount_error = 0;
};

RemovableOutcome Run(FakeHost& host, uint32_t action, std::string_view disk,
                     const RemovablePeer& peer = Shell())
{
    return ExecuteRemovable(action, disk, peer, Person, host);
}

} // namespace

TEST_CASE("session T26: a removable partition mounts at /media/<disk> with the kernel's type",
          "[session][removable][security]")
{
    FakeHost host;
    const RemovableOutcome outcome = Run(host, RemovableMount, "sda2");
    CHECK(outcome.result == RemovableResult::Done);
    CHECK(host.calls == std::vector<std::string>{"mkdir /media", "mkdir /media/sda2",
                                                 "mount sda2 /media/sda2 fat16"});
    CHECK(host.last.owner == Person);
    CHECK((host.last.flags & User::MountNoExecute) != 0);
    CHECK((host.last.flags & User::MountSetuid) == 0);

    host.calls.clear();
    host.mounts += "sda2 /media/sda2 fat16 rw\n";
    CHECK(Run(host, RemovableMount, "sda2").result == RemovableResult::Failed);
    CHECK(Run(host, RemovableUnmount, "sda2").result == RemovableResult::Done);
    CHECK(host.calls == std::vector<std::string>{"umount /media/sda2", "rmdir /media/sda2"});
}

TEST_CASE("session M19: the executor mounts at the escaped label and suffixes a taken one",
          "[session][removable]")
{
    FakeHost host;
    host.partitions = "sda    65536 512 usb removable rw\n"
                      "sda1 32768 512 fat32 MY\\040STICK\n";
    host.mounts += "sdb1 /media/MY\\040STICK fat32 rw\n";
    CHECK(Run(host, RemovableMount, "sda1").result == RemovableResult::Done);
    CHECK(host.calls == std::vector<std::string>{"mkdir /media", "mkdir /media/MY STICK-2",
                                                 "mount sda1 /media/MY STICK-2 fat32"});
    host.calls.clear();
    host.mounts += "sda1 /media/MY\\040STICK-2 fat32 rw\n";
    CHECK(Run(host, RemovableMount, "sda1").result != RemovableResult::Done);
    CHECK(host.calls.empty());
}

TEST_CASE("session T26: only a listed partition of a removable, present disk",
          "[session][removable][security]")
{
    FakeHost host;
    // A fixed disk, an ejected one, an unknown name, no filesystem, a whole disk for a mount and a
    // partition for an eject, and names that are paths.
    for (const char* name : {"vda1", "sdb1", "sdc1", "sda3", "sda", "../etc", "", "media"})
    {
        CHECK(Run(host, RemovableMount, name).result == RemovableResult::Refused);
    }
    for (const char* name : {"vda", "sdb", "sda1"})
    {
        CHECK(Run(host, RemovableEject, name).result == RemovableResult::Refused);
    }
    CHECK(host.calls.empty());
    CHECK(Run(host, RemovableEject, "sda").result == RemovableResult::Done);
    CHECK(host.calls == std::vector<std::string>{"eject sda"});

    const RemovableListing listing = FindRemovable(Listing, "sda1", false);
    CHECK(listing.found);
    CHECK(std::string(listing.type) == "ext4");
}

TEST_CASE("session T26: nothing is mounted over a link or a directory a user made",
          "[session][removable][security]")
{
    FakeHost host;
    PathFacts root;
    root.exists = true;
    root.directory = true;
    host.paths["/media"] = root;
    PathFacts link;
    link.exists = true;
    host.paths["/media/sda1"] = link;
    CHECK(Run(host, RemovableMount, "sda1").result == RemovableResult::Failed);
    PathFacts users = root;
    users.owner = Person;
    host.paths["/media/sda1"] = users;
    CHECK(Run(host, RemovableMount, "sda1").result == RemovableResult::Failed);
    host.paths["/media"] = users;
    host.paths.erase("/media/sda1");
    CHECK(Run(host, RemovableMount, "sda1").result == RemovableResult::Failed);
    // uid 0's, but others or the group may write it, so a user could swap the point.
    PathFacts open = root;
    open.mode = 01777;
    host.paths["/media"] = open;
    CHECK(Run(host, RemovableMount, "sda1").result == RemovableResult::Failed);
    open.mode = 0775;
    host.paths["/media"] = root;
    host.paths["/media/sda1"] = open;
    CHECK(Run(host, RemovableMount, "sda1").result == RemovableResult::Failed);
    CHECK(host.calls.empty());
}

TEST_CASE("session T26: an eject never takes a volume of the disk mounted outside /media",
          "[session][removable][security]")
{
    FakeHost host;
    host.mounts += "sda1 /media/sda1 ext4 rw\n";
    CHECK(Run(host, RemovableEject, "sda").result == RemovableResult::Done);
    host.calls.clear();
    for (const char* line : {"sda2 /mnt fat16 rw\n", "sda2 /etc fat16 rw\n"})
    {
        FakeHost other;
        other.mounts += line;
        CHECK(Run(other, RemovableEject, "sda").result == RemovableResult::Refused);
        CHECK(other.calls.empty());
    }
}

TEST_CASE("session T26: an unmount takes only a /media mount of that disk",
          "[session][removable][security]")
{
    FakeHost host;
    host.mounts += "sda1 /mnt ext4 rw\nsda2 /media/MY\\040STICK fat16 rw\n";
    CHECK(Run(host, RemovableUnmount, "sda1").result == RemovableResult::Refused);
    CHECK(Run(host, RemovableUnmount, "vda1").result == RemovableResult::Refused);
    CHECK(host.calls.empty());
    CHECK(Run(host, RemovableUnmount, "sda2").result == RemovableResult::Done);
    CHECK(host.calls ==
          std::vector<std::string>{"umount /media/MY STICK", "rmdir /media/MY STICK"});
}

TEST_CASE("session T30: the executor refuses callers before it reads anything",
          "[session][removable][security][t30]")
{
    FakeHost host;
    RemovablePeer peer = Shell();
    peer.rights = User::RightSignal;
    CHECK(Run(host, RemovableMount, "sda1", peer).result == RemovableResult::Refused);
    peer = Shell();
    peer.real_user = 1001;
    CHECK(Run(host, RemovableEject, "sda", peer).result == RemovableResult::Refused);
    peer = Shell();
    peer.set_id = true;
    CHECK(Run(host, RemovableMount, "sda1", peer).result == RemovableResult::Disconnect);
    peer = Shell();
    peer.view = true;
    CHECK(Run(host, RemovableUnmount, "sda1", peer).result == RemovableResult::Refused);
    CHECK(host.calls.empty());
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

TEST_CASE(
    "session Q12: an empty line is sent for an account with no password, but not as the new one",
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
