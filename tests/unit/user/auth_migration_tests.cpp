#include <catch2/catch_test_macros.hpp>

#include "user/auth/migration.h"

#include <algorithm>
#include <errno.h>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace
{

using namespace FeatherOS::User::Auth;

struct Node
{
    uint32_t mode;
    uint32_t user = 0;
    uint32_t group = 0;
    uint64_t device = 1;
};

// A tree whose names are map keys. A path through a link is not resolved but recorded: the walk
// must never ask for one, nor change the mode of a link.
class FakeSystem final : public MigrationSystem
{
public:
    std::map<std::string, std::shared_ptr<Node>> nodes;
    std::string version = PendingSecurityVersion;
    std::vector<std::string> lines;
    std::vector<std::string> followed;
    std::set<std::string> unreadable;
    // Changes still made before the power goes; every one after fails.
    int budget = -1;
    int made = 0;
    int probe_error = 0;
    bool key = true;
    unsigned prompts = 0;

    void Directory(const std::string& path, uint32_t mode = 0755, uint32_t user = 0,
                   uint32_t group = 0)
    {
        nodes[path] = std::make_shared<Node>(Node{S_IFDIR | mode, user, group});
    }
    void File(const std::string& path, uint32_t mode = 0644, uint32_t user = 0, uint32_t group = 0)
    {
        nodes[path] = std::make_shared<Node>(Node{S_IFREG | mode, user, group});
    }
    void Link(const std::string& path, uint32_t user = 0)
    {
        nodes[path] = std::make_shared<Node>(Node{S_IFLNK | 0777, user, user});
    }
    void HardLink(const std::string& path, const std::string& other)
    {
        nodes[path] = nodes.at(other);
    }
    uint32_t Mode(const std::string& path) const
    {
        return nodes.at(path)->mode & 07777;
    }
    uint32_t User(const std::string& path) const
    {
        return nodes.at(path)->user;
    }
    bool Has(const std::string& path) const
    {
        return nodes.count(path) != 0;
    }
    bool Printed(const std::string& part) const
    {
        for (const std::string& line : lines)
        {
            if (line.find(part) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }
    std::string State() const
    {
        std::string state = version;
        for (const auto& [path, node] : nodes)
        {
            state += path + " " + std::to_string(node->mode) + " " + std::to_string(node->user) +
                     ":" + std::to_string(node->group) + "\n";
        }
        return state;
    }

    int Look(const char* path, NodeInfo* info) override
    {
        const int error = Check(path);
        if (error != 0)
        {
            return error;
        }
        const auto& node = nodes.at(path);
        uint64_t links = 0;
        for (const auto& entry : nodes)
        {
            links += entry.second == node ? 1 : 0;
        }
        *info = {node->mode, node->user, node->group, links, node->device};
        return 0;
    }

    int OpenDirectory(const char* path, void** directory) override
    {
        const int error = Check(path);
        if (error != 0)
        {
            return error;
        }
        if (S_ISLNK(nodes.at(path)->mode))
        {
            followed.emplace_back(path);
        }
        if (unreadable.count(path) != 0)
        {
            return EIO;
        }
        auto* listing = new Listing;
        const std::string prefix = std::string(path) == "/" ? "/" : std::string(path) + "/";
        listing->names = {".", ".."};
        for (const auto& entry : nodes)
        {
            const std::string& name = entry.first;
            if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0 &&
                name.find('/', prefix.size()) == std::string::npos)
            {
                listing->names.push_back(name.substr(prefix.size()));
            }
        }
        *directory = listing;
        return 0;
    }

    int NextName(void* directory, const char** name) override
    {
        auto* listing = static_cast<Listing*>(directory);
        *name = listing->next < listing->names.size() ? listing->names[listing->next++].c_str()
                                                      : nullptr;
        return 0;
    }

    void CloseDirectory(void* directory) override
    {
        delete static_cast<Listing*>(directory);
    }

    int SetOwner(const char* path, uint32_t user, uint32_t group) override
    {
        if (user == KeepOwner && group == KeepOwner)
        {
            return probe_error;
        }
        const int error = Change(path);
        if (error != 0)
        {
            return error;
        }
        Node& node = *nodes.at(path);
        node.user = user == KeepOwner ? node.user : user;
        node.group = group == KeepOwner ? node.group : group;
        if (S_ISREG(node.mode))
        {
            node.mode &= ~06000U;
        }
        return 0;
    }

    int SetMode(const char* path, uint32_t mode) override
    {
        const int error = Change(path);
        if (error != 0)
        {
            return error;
        }
        Node& node = *nodes.at(path);
        if (S_ISLNK(node.mode))
        {
            followed.emplace_back(path);
        }
        node.mode = (node.mode & S_IFMT) | mode;
        return 0;
    }

    int Remove(const char* path) override
    {
        const int error = Change(path);
        if (error == 0)
        {
            nodes.erase(path);
        }
        return error;
    }

    int MakeDirectory(const char* path, uint32_t mode) override
    {
        if (!Spend())
        {
            return EIO;
        }
        Directory(path, mode);
        return 0;
    }

    int ReadVersion(char* text, size_t capacity, size_t* length) override
    {
        if (version.empty())
        {
            return ENOENT;
        }
        *length = version.copy(text, capacity);
        return 0;
    }

    int WriteVersion(const char* text) override
    {
        if (!Spend())
        {
            return EIO;
        }
        version = text;
        return 0;
    }

    void Print(const char* line) override
    {
        lines.emplace_back(line);
    }

    bool WaitForKey(const char* prompt) override
    {
        ++prompts;
        lines.emplace_back(prompt);
        return key;
    }

private:
    struct Listing
    {
        std::vector<std::string> names;
        size_t next = 0;
    };

    int Check(const std::string& path)
    {
        for (size_t slash = path.find('/', 1); slash != std::string::npos;
             slash = path.find('/', slash + 1))
        {
            const auto parent = nodes.find(path.substr(0, slash));
            if (parent != nodes.end() && S_ISLNK(parent->second->mode))
            {
                followed.push_back(path);
            }
        }
        return nodes.count(path) != 0 ? 0 : ENOENT;
    }

    bool Spend()
    {
        if (budget == 0)
        {
            return false;
        }
        budget -= budget > 0 ? 1 : 0;
        ++made;
        return true;
    }

    int Change(const std::string& path)
    {
        const int error = Check(path);
        if (error != 0)
        {
            return error;
        }
        return Spend() ? 0 : EIO;
    }
};

// T27's image, with what the walk must leave alone.
void OldDisk(FakeSystem& disk)
{
    disk.Directory("/", 0777);
    disk.Directory("/bin", 0777);
    disk.File("/bin/ls", 0777);
    disk.Link("/bin/home");
    disk.File("/bin/sudo", 0777);
    disk.Directory("/sbin", 0777);
    disk.File("/sbin/su", 04777);
    disk.Directory("/etc", 0777);
    disk.File("/etc/hosts", 0666);
    disk.File("/etc/shadow", 0600);
    disk.Directory("/etc/init.d", 0777);
    disk.File("/etc/init.d/planted", 0666);
    disk.File("/etc/init.disabled", 0666);
    disk.Directory("/extra", 0777);
    disk.Directory("/extra/inside", 0777);
    disk.File("/readme", 0666);
    disk.Directory("/tmp", 01777);
    disk.Directory("/media", 0777);
    disk.Directory("/home", 0777);
    disk.HardLink("/home/x", "/bin/ls");
    disk.File("/home/notes", 0666);
    disk.File("/home/suid", 04755);
    disk.Link("/home/etc");
    disk.Directory("/home/work", 0777);
    disk.File("/home/work/a", 0666);
    disk.Directory("/home/bob", 0755, 1001, 1001);
    disk.File("/home/bob/rooted", 0644);
    disk.File("/home/theirs", 0644, 1001, 1001);
    disk.File("/home/shared", 0644, 0, 5);
    disk.Directory("/dev", 0777);
    disk.nodes["/dev"]->device = 2;
    disk.File("/dev/null", 0666);
    disk.nodes["/dev/null"]->device = 2;
}

} // namespace

TEST_CASE("T27: an old disk is listed, and after the key tightened", "[auth]")
{
    FakeSystem disk;
    OldDisk(disk);
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE(disk.prompts == 1);
    REQUIRE(disk.version == "2\n");
    REQUIRE(disk.followed.empty());

    for (const char* path :
         {"/", "/bin", "/bin/ls", "/sbin", "/etc", "/etc/init.d", "/extra"})
    {
        INFO(path);
        REQUIRE(disk.Mode(path) == 0755);
        REQUIRE(disk.User(path) == 0);
    }
    REQUIRE(disk.Mode("/etc/hosts") == 0644);
    REQUIRE(disk.Mode("/etc/shadow") == 0600);
    REQUIRE(disk.Mode("/etc/init.d/planted") == 0644);
    REQUIRE(disk.Mode("/bin/sudo") == 0644);
    REQUIRE(disk.Mode("/sbin/su") == 04644);
    REQUIRE(disk.Has("/bin/home"));

    // Not in the list: left as they were.
    REQUIRE(disk.Mode("/extra/inside") == 0777);
    REQUIRE(disk.Mode("/readme") == 0666);
    REQUIRE(disk.Mode("/home") == 0777);
    REQUIRE(disk.Mode("/media") == 0777);
    REQUIRE(disk.Mode("/tmp") == 01777);
    REQUIRE(disk.Mode("/dev") == 0777);

    for (const char* path : {"/home/notes", "/home/suid", "/home/etc", "/home/work",
                             "/home/work/a", "/home/feather"})
    {
        INFO(path);
        REQUIRE(disk.User(path) == HomeUser);
        REQUIRE(disk.nodes.at(path)->group == HomeUser);
    }
    REQUIRE(disk.Mode("/home/suid") == 0755);
    REQUIRE(disk.Mode("/home/notes") == 0666);
    REQUIRE(disk.User("/home/x") == 0);
    REQUIRE(disk.User("/home/bob") == 1001);
    REQUIRE(disk.User("/home/bob/rooted") == 0);
    REQUIRE(disk.User("/home/theirs") == 1001);
    REQUIRE(disk.User("/home/shared") == 0);

    REQUIRE(disk.Printed("init: change /extra: owner 0:0 -> 0:0, mode 0777 -> 0755"));
    REQUIRE(disk.Printed("leave /home/x: more than one link"));
    REQUIRE(disk.Printed("leave /home/bob:"));
    REQUIRE(disk.Printed("leave /bin/home: a link"));
    REQUIRE(disk.Printed("leave /sbin/su: its set-id bits stay"));
    REQUIRE(disk.Printed("service file on this disk: /etc/init.d/planted"));
    REQUIRE(disk.Printed("service file on this disk: /etc/init.disabled"));
    REQUIRE(disk.Printed("found /bin/sudo"));
    REQUIRE(disk.Printed("create /home/feather"));

    const std::string state = disk.State();
    const int made = disk.made;
    disk.lines.clear();
    REQUIRE(RunMigration(disk) == Migration::NotNeeded);
    REQUIRE(disk.State() == state);
    REQUIRE(disk.made == made);
    REQUIRE(disk.lines.empty());
}

TEST_CASE("7.3: without a key nothing changes until the next boot", "[auth]")
{
    FakeSystem disk;
    OldDisk(disk);
    disk.key = false;
    FakeSystem untouched;
    OldDisk(untouched);
    untouched.version = ListedSecurityVersion;
    REQUIRE(RunMigration(disk) == Migration::Deferred);
    REQUIRE(disk.State() == untouched.State());
    REQUIRE(disk.Printed("init: change /extra"));
    disk.lines.clear();
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE(disk.prompts == 1);
    REQUIRE(disk.version == "2\n");
    REQUIRE(disk.Mode("/extra") == 0755);
    REQUIRE(disk.Printed("init: change /extra"));
}

TEST_CASE("7.3: a boot that stops anywhere is finished by a later one", "[auth]")
{
    FakeSystem whole;
    OldDisk(whole);
    whole.HardLink("/bin/passwd", "/bin/ls");
    REQUIRE(RunMigration(whole) == Migration::Done);
    for (int budget = 0; budget < whole.made; ++budget)
    {
        INFO(budget);
        FakeSystem disk;
        OldDisk(disk);
        disk.HardLink("/bin/passwd", "/bin/ls");
        disk.budget = budget;
        REQUIRE(RunMigration(disk) == Migration::Failed);
        REQUIRE(disk.version != "2\n");
        disk.budget = -1;
        REQUIRE(RunMigration(disk) == Migration::Done);
        REQUIRE(disk.State() == whole.State());
        REQUIRE(disk.followed.empty());
    }
}

TEST_CASE("7.3: a privileged name that is a link or has other names is removed", "[auth]")
{
    FakeSystem disk;
    disk.Directory("/");
    disk.Directory("/bin");
    disk.File("/bin/ls", 0755);
    disk.HardLink("/bin/sudo", "/bin/ls");
    disk.Link("/bin/su", 1001);
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE_FALSE(disk.Has("/bin/sudo"));
    REQUIRE_FALSE(disk.Has("/bin/su"));
    REQUIRE(disk.Mode("/bin/ls") == 0755);
    REQUIRE(disk.followed.empty());
}

TEST_CASE("7.3: a link where a directory is expected is not followed", "[auth]")
{
    FakeSystem disk;
    disk.Directory("/");
    disk.Link("/bin");
    disk.File("/bin/sudo", 0777);
    disk.Link("/etc", 1001);
    disk.File("/etc/hosts", 0666);
    disk.Link("/home");
    disk.File("/home/notes", 0666);
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE(disk.followed.empty());
    REQUIRE(disk.Mode("/bin/sudo") == 0777);
    REQUIRE(disk.Mode("/etc/hosts") == 0666);
    REQUIRE(disk.User("/home/notes") == 0);
    REQUIRE(disk.User("/etc") == 0);
    REQUIRE_FALSE(disk.Has("/home/feather"));
    REQUIRE(disk.Printed("leave /home: not a directory"));
}

TEST_CASE("7.3: a disk with nothing to change gets its home without a key", "[auth]")
{
    FakeSystem disk;
    disk.Directory("/");
    disk.Directory("/etc");
    disk.File("/etc/passwd");
    disk.Directory("/home");
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE(disk.prompts == 0);
    REQUIRE(disk.User("/home/feather") == HomeUser);
    REQUIRE(disk.Mode("/home/feather") == 0755);
    REQUIRE(disk.User("/home") == 0);
}

TEST_CASE("7.3: a root without /home gets none", "[auth]")
{
    FakeSystem disk;
    disk.Directory("/");
    disk.Directory("/etc");
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE_FALSE(disk.Has("/home"));
    REQUIRE_FALSE(disk.Has("/home/feather"));
}

TEST_CASE("7.3: versions, read-only and squashed volumes", "[auth]")
{
    FakeSystem disk;
    OldDisk(disk);
    const std::string before = disk.State();
    for (const char* version : {"", "2\n", "3\n", "1", "11111111111111111111\n"})
    {
        INFO(version);
        disk.version = version;
        RunMigration(disk);
        REQUIRE(disk.made == 0);
        REQUIRE(disk.version == version);
    }
    disk.version = PendingSecurityVersion;
    disk.probe_error = EROFS;
    REQUIRE(RunMigration(disk) == Migration::ReadOnly);
    REQUIRE(disk.State() == before);
    disk.probe_error = EPERM;
    REQUIRE(RunMigration(disk) == Migration::Done);
    REQUIRE(disk.version == "2\n");
    REQUIRE(disk.made == 1);
}

TEST_CASE("7.3: /home's lines are cut, the system's changes and removals never", "[auth]")
{
    FakeSystem disk;
    disk.Directory("/");
    disk.Directory("/bin");
    disk.Directory("/etc");
    disk.Directory("/home");
    disk.Link("/bin/sudo");
    constexpr unsigned Count = MigrationShownLines + 20;
    for (unsigned index = 0; index < Count; ++index)
    {
        disk.File("/home/f" + std::to_string(index));
        disk.File("/etc/f" + std::to_string(index), 0666);
    }
    disk.key = false;
    REQUIRE(RunMigration(disk) == Migration::Deferred);
    const auto lines_with = [&](const std::string& part)
    {
        return std::count_if(disk.lines.begin(), disk.lines.end(), [&](const std::string& line)
                             { return line.find(part) != std::string::npos; });
    };
    REQUIRE(lines_with("init: change /home/") == MigrationShownLines);
    REQUIRE(lines_with("init: change /etc/f") == Count);
    REQUIRE(disk.Printed("init: remove /bin/sudo"));
    REQUIRE(disk.Printed("20 of these lines not shown"));
}

TEST_CASE("7.3: hostile names, depth and unreadable directories", "[auth]")
{
    FakeSystem disk;
    disk.Directory("/");
    disk.Directory("/etc");
    disk.File("/etc/a\033[2Jb\nc", 0666);
    disk.Directory("/home");
    std::string deep = "/home";
    for (unsigned level = 0; level < MigrationMaximumDepth + 5; ++level)
    {
        deep += "/d";
        disk.Directory(deep);
    }
    std::string wide = "/etc";
    for (unsigned level = 0; level < 5; ++level)
    {
        wide += "/" + std::string(255, 'n');
        disk.Directory(wide);
    }
    disk.File("/etc/" + std::string(1019, 'm'), 0666);
    REQUIRE(RunMigration(disk) == Migration::Done);
    for (const std::string& line : disk.lines)
    {
        REQUIRE(line.find('\033') == std::string::npos);
        REQUIRE(line.find('\n') == std::string::npos);
    }
    REQUIRE(disk.Printed("/etc/a?[2Jb?c"));
    REQUIRE(disk.Printed("too deep to walk"));
    REQUIRE(disk.Printed("too long to walk"));
    REQUIRE(disk.User(deep) == 0);

    disk.version = PendingSecurityVersion;
    disk.unreadable.insert("/etc");
    REQUIRE(RunMigration(disk) == Migration::Failed);
    REQUIRE(disk.version != "2\n");
}

TEST_CASE("7.3: the two rules", "[auth]")
{
    const NodeInfo theirs{S_IFREG | 06777, 1000, 1000, 1, 1};
    const Decision system = DecideSystem(theirs, false);
    REQUIRE(system.set_owner);
    REQUIRE(system.group == KeepOwner);
    // The set-id bits of another owner never become uid 0's.
    REQUIRE(system.mode == 0755);
    REQUIRE_FALSE(DecideHome(theirs).set_owner);
    REQUIRE_FALSE(DecideHome(theirs).set_mode);
    const Decision link = DecideSystem({S_IFLNK | 0777, 0, 0, 1, 1}, true);
    REQUIRE_FALSE(link.set_mode);
    REQUIRE_FALSE(link.descend);
}
