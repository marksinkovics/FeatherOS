#include <catch2/catch_test_macros.hpp>

#include "kernel/security/access.h"
#include "kernel/security/credentials.h"
#include "user/syscall_abi.h"

#include <cstdint>
#include <vector>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

using Security::ChainNode;

constexpr uint32_t Directory = User::ModeDirectory;
constexpr uint32_t Regular = User::ModeRegular;
constexpr uint32_t Link = User::ModeSymbolicLink;

Security::Snapshot Subject(uint32_t user, uint32_t group, std::vector<uint32_t> supplementary = {})
{
    Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = user;
    fields.group = fields.real_group = fields.saved_group = group;
    fields.group_count = static_cast<uint32_t>(supplementary.size());
    for (size_t index = 0; index < supplementary.size(); ++index)
    {
        fields.groups[index] = supplementary[index];
    }
    return Security::Snapshot(Security::Create(fields));
}

// The node of the mode tests: owned by 1000, group 2000.
constexpr uint32_t Owner = 1000;
constexpr uint32_t Group = 2000;

struct Who
{
    const char* name;
    Security::Snapshot credentials;
    bool root;
    bool owner;
    bool group;
};

std::vector<Who> Subjects()
{
    std::vector<Who> subjects;
    subjects.push_back({"owner", Subject(Owner, 1), false, true, false});
    subjects.push_back({"owner and group", Subject(Owner, Group), false, true, true});
    subjects.push_back({"group", Subject(1001, Group), false, false, true});
    subjects.push_back({"supplementary", Subject(1002, 1, {7, Group}), false, false, true});
    subjects.push_back({"other", Subject(1003, 1, {7, 8}), false, false, false});
    subjects.push_back({"uid 0", Subject(0, 1), true, false, false});
    return subjects;
}

// Independent of the rule under test: pick the class, then shift the bits.
bool Model(const Who& who, uint32_t mode, uint32_t bits)
{
    if (who.root)
    {
        return true;
    }
    const uint32_t shift = who.owner ? 6 : (who.group ? 3 : 0);
    return (((mode >> shift) & 7) & bits) == bits;
}

} // namespace

TEST_CASE("access T2: MayAccess for every mode, class and bit matches the model",
          "[security][access]")
{
    const std::vector<Who> subjects = Subjects();
    uint64_t compared = 0;
    for (uint32_t mode = 0; mode < 512; ++mode)
    {
        for (const Who& who : subjects)
        {
            for (uint32_t bits = 1; bits <= 7; ++bits)
            {
                const ChainNode node{Regular | mode, Owner, Group};
                INFO(who.name << " mode " << std::oct << mode << " bits " << bits);
                REQUIRE(Security::MayAccess(*who.credentials, node, bits) ==
                        Model(who, mode, bits));
                ++compared;
            }
        }
    }
    CHECK(compared == 512 * 6 * 7);
}

TEST_CASE("access T2: type and set-ID bits do not change the answer", "[security][access]")
{
    const Security::Snapshot other = Subject(1003, 1);
    CHECK(Security::MayAccess(*other, {Directory | 04755, Owner, Group}, Security::MayExecute));
    CHECK_FALSE(Security::MayAccess(*other, {Directory | 06750, Owner, Group},
                                    Security::MayExecute));
}

TEST_CASE("access T2: the group class does not fall through to other", "[security][access]")
{
    const ChainNode node{Regular | 0707, Owner, Group};
    const Security::Snapshot effective = Subject(1001, Group);
    const Security::Snapshot supplementary = Subject(1002, 1, {Group});
    const Security::Snapshot other = Subject(1003, 1);
    for (uint32_t bits = 1; bits <= 7; ++bits)
    {
        CHECK_FALSE(Security::MayAccess(*effective, node, bits));
        CHECK_FALSE(Security::MayAccess(*supplementary, node, bits));
        CHECK(Security::MayAccess(*other, node, bits));
    }
    // The owner class does not fall through either.
    const Security::Snapshot owner = Subject(Owner, 1);
    CHECK_FALSE(Security::MayAccess(*owner, {Regular | 0077, Owner, Group}, Security::MayRead));
}

TEST_CASE("access T2: InGroup is the effective group or a counted supplementary one",
          "[security][access]")
{
    const Security::Snapshot subject = Subject(1000, 5, {6, 7});
    CHECK(Security::InGroup(*subject, 5));
    CHECK(Security::InGroup(*subject, 6));
    CHECK(Security::InGroup(*subject, 7));
    CHECK_FALSE(Security::InGroup(*subject, 8));
    CHECK_FALSE(Security::InGroup(*Subject(1000, 5), 6));
    // Slots past group_count are not groups, even if filled.
    Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = 1000;
    fields.group_count = 1;
    fields.groups[0] = 6;
    fields.groups[1] = 9;
    const Security::Snapshot counted(Security::Create(fields));
    CHECK(Security::InGroup(*counted, 6));
    CHECK_FALSE(Security::InGroup(*counted, 9));
}

namespace
{

struct Row
{
    const char* what;
    uint32_t caller;
    ChainNode directory;
    ChainNode entry;
    bool allowed;
};

constexpr ChainNode TmpDirectory{Directory | 01777, 0, 0};

} // namespace

TEST_CASE("access T2: a sticky directory lets only an owner remove an entry", "[security][access]")
{
    const std::vector<Row> rows = {
        {"entry's owner", 1000, TmpDirectory, {Regular | 0600, 1000, 1000}, true},
        {"another user", 1001, TmpDirectory, {Regular | 0666, 1000, 1000}, false},
        {"the directory's owner", 1001, {Directory | 01777, 1001, 0},
         {Regular | 0600, 1000, 1000}, true},
        {"uid 0", 0, TmpDirectory, {Regular | 0600, 1000, 1000}, true},
        {"not sticky", 1001, {Directory | 0777, 0, 0}, {Regular | 0600, 1000, 1000}, true},
        {"sticky without other write", 1001, {Directory | 01755, 0, 0},
         {Regular | 0600, 1000, 1000}, false},
    };
    for (const Row& row : rows)
    {
        INFO(row.what);
        const Security::Snapshot caller = Subject(row.caller, row.caller);
        CHECK(Security::MayRemoveEntry(*caller, row.directory, row.entry) == row.allowed);
    }
}

TEST_CASE("access T2: a link in a sticky directory is followed only for an owner",
          "[security][access]")
{
    const std::vector<Row> rows = {
        {"the caller's own link", 1000, TmpDirectory, {Link | 0777, 1000, 1000}, true},
        {"another user's link", 1001, TmpDirectory, {Link | 0777, 1000, 1000}, false},
        {"the directory owner's link", 1001, TmpDirectory, {Link | 0777, 0, 0}, true},
        {"another user's link, by uid 0", 0, TmpDirectory, {Link | 0777, 1000, 1000}, false},
        {"sticky without other write", 1001, {Directory | 01755, 0, 0},
         {Link | 0777, 1000, 1000}, true},
        {"other write without sticky", 1001, {Directory | 0777, 0, 0},
         {Link | 0777, 1000, 1000}, true},
    };
    for (const Row& row : rows)
    {
        INFO(row.what);
        const Security::Snapshot caller = Subject(row.caller, row.caller);
        CHECK(Security::MayFollowLink(*caller, row.directory, row.entry) == row.allowed);
    }
}

TEST_CASE("access T2: a creating open of an existing file in a sticky directory needs an owner",
          "[security][access]")
{
    const std::vector<Row> rows = {
        {"the caller's file", 1000, TmpDirectory, {Regular | 0666, 1000, 1000}, true},
        {"another user's file", 1001, TmpDirectory, {Regular | 0666, 1000, 1000}, false},
        {"the directory owner's file", 1001, TmpDirectory, {Regular | 0666, 0, 0}, true},
        {"another user's file, by uid 0", 0, TmpDirectory, {Regular | 0666, 1000, 1000}, false},
        {"another kind is not covered", 1001, TmpDirectory, {Directory | 0777, 1000, 1000}, true},
        {"not sticky", 1001, {Directory | 0777, 0, 0}, {Regular | 0666, 1000, 1000}, true},
    };
    for (const Row& row : rows)
    {
        INFO(row.what);
        const Security::Snapshot caller = Subject(row.caller, row.caller);
        CHECK(Security::MayOpenCreateExisting(*caller, row.directory, row.entry) == row.allowed);
    }
}

TEST_CASE("access T2: a hard link needs a file the caller owns or a regular one it may read and write",
          "[security][access]")
{
    struct File
    {
        const char* what;
        uint32_t caller;
        ChainNode file;
        bool allowed;
    };
    const std::vector<File> files = {
        {"own, no bits", 1000, {Regular | 0000, 1000, 1000}, true},
        {"other, read and write", 1001, {Regular | 0666, 1000, 1000}, true},
        {"other, read only", 1001, {Regular | 0644, 1000, 1000}, false},
        {"other, write only", 1001, {Regular | 0622, 1000, 1000}, false},
        {"group, read and write", 1002, {Regular | 0660, 1000, 2000}, true},
        {"group, read only", 1002, {Regular | 0640, 1000, 2000}, false},
        {"uid 0 on another's file", 0, {Regular | 0000, 1000, 1000}, true},
        {"own link", 1000, {Link | 0777, 1000, 1000}, true},
        {"another's link", 1001, {Link | 0777, 1000, 1000}, false},
        {"another's directory", 1001, {Directory | 0777, 1000, 1000}, false},
        {"uid 0 on a link", 0, {Link | 0777, 1000, 1000}, true},
    };
    for (const File& row : files)
    {
        INFO(row.what);
        const Security::Snapshot caller = Subject(row.caller, row.caller, {2000});
        CHECK(Security::MayLinkHard(*caller, row.file) == row.allowed);
    }
}

TEST_CASE("ViewAllows: no view allows every path, a view only what its entries give",
          "[security][access]")
{
    const char* const paths[] = {"/", "/etc/shadow", "/dev/fb0"};
    for (const char* path : paths)
    {
        INFO(path);
        CHECK(Security::ViewAllows(nullptr, path, 0));
        CHECK(Security::ViewAllows(nullptr, path, User::ViewWrite));
    }
    const Security::ViewPath entry{"/dev", 4, User::ViewRead};
    const Security::View* view = Security::MakeView(&entry, 1);
    REQUIRE(view != nullptr);
    CHECK(Security::ViewAllows(view, "/dev/fb0", User::ViewRead));
    CHECK_FALSE(Security::ViewAllows(view, "/dev/fb0", User::ViewWrite));
    CHECK_FALSE(Security::ViewAllows(view, "/etc/shadow", 0));
    Security::Release(view);
}
