#include <catch2/catch_test_macros.hpp>

#include "user/file_copy.h"

#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

class Directory
{
public:
    Directory()
    {
        char pattern[] = "/tmp/featheros-file-copy-XXXXXX";
        const char* made = mkdtemp(pattern);
        if (made != nullptr)
        {
            path = made;
        }
    }

    ~Directory()
    {
        for (const char* name : {"source", "target", "other"})
        {
            unlink(In(name).c_str());
        }
        rmdir(path.c_str());
    }

    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;

    std::string In(const char* name) const { return path + "/" + name; }

    std::string path;
};

// Restores the host's mask whatever a test does.
class Mask
{
public:
    explicit Mask(mode_t mask) : previous(umask(mask)) {}
    ~Mask() { umask(previous); }
    Mask(const Mask&) = delete;
    Mask& operator=(const Mask&) = delete;

private:
    mode_t previous;
};

void Make(const std::string& path, mode_t mode)
{
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    REQUIRE(descriptor >= 0);
    REQUIRE(write(descriptor, "data", 4) == 4);
    close(descriptor);
    REQUIRE(chmod(path.c_str(), mode) == 0);
}

mode_t ModeOf(const std::string& path)
{
    struct stat status;
    REQUIRE(stat(path.c_str(), &status) == 0);
    return status.st_mode & 07777;
}

} // namespace

TEST_CASE("cp gives a new file the source's mode", "[user][file_copy]")
{
    const Mask mask(0);
    const Directory directory;
    REQUIRE(!directory.path.empty());
    for (const mode_t mode : {mode_t{0755}, mode_t{0600}, mode_t{0444}, mode_t{0666}})
    {
        Make(directory.In("source"), mode);
        unlink(directory.In("target").c_str());
        REQUIRE(FeatherOS::User::CopyFile("cp", directory.In("source").c_str(),
                                          directory.In("target").c_str()));
        CHECK(ModeOf(directory.In("target")) == mode);
        chmod(directory.In("source").c_str(), 0600);
    }
}

TEST_CASE("cp leaves the set-id bits behind", "[user][file_copy]")
{
    const Mask mask(0);
    const Directory directory;
    REQUIRE(!directory.path.empty());
    Make(directory.In("source"), 04755);
    REQUIRE(FeatherOS::User::CopyFile("cp", directory.In("source").c_str(),
                                      directory.In("target").c_str()));
    CHECK(ModeOf(directory.In("target")) == 0755);
}

TEST_CASE("cp applies the file mask to the source's mode", "[user][file_copy]")
{
    const Mask mask(027);
    const Directory directory;
    REQUIRE(!directory.path.empty());
    Make(directory.In("source"), 0777);
    REQUIRE(FeatherOS::User::CopyFile("cp", directory.In("source").c_str(),
                                      directory.In("target").c_str()));
    CHECK(ModeOf(directory.In("target")) == 0750);
}

TEST_CASE("cp over an existing file keeps that file's mode", "[user][file_copy]")
{
    const Mask mask(0);
    const Directory directory;
    REQUIRE(!directory.path.empty());
    Make(directory.In("source"), 0755);
    Make(directory.In("target"), 0640);
    REQUIRE(FeatherOS::User::CopyFile("cp", directory.In("source").c_str(),
                                      directory.In("target").c_str()));
    CHECK(ModeOf(directory.In("target")) == 0640);
}

TEST_CASE("cp of a missing source creates nothing", "[user][file_copy]")
{
    const Directory directory;
    REQUIRE(!directory.path.empty());
    CHECK_FALSE(FeatherOS::User::CopyFile("cp", directory.In("other").c_str(),
                                          directory.In("target").c_str()));
    struct stat status;
    CHECK(stat(directory.In("target").c_str(), &status) != 0);
}
