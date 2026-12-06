#include <catch2/catch_test_macros.hpp>

#include "user/auth/shadow_file.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;

struct Folder
{
    Folder()
    {
        char pattern[] = "/tmp/featheros-shadow-XXXXXX";
        REQUIRE(mkdtemp(pattern) != nullptr);
        path = pattern;
    }
    ~Folder()
    {
        unlink((path + "/shadow").c_str());
        unlink((path + "/shadow.new").c_str());
        rmdir(path.c_str());
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    std::string File(const char* name) const
    {
        return path + "/" + name;
    }

    std::string path;
};

void Put(const std::string& path, const std::string& text)
{
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    REQUIRE(descriptor >= 0);
    REQUIRE(write(descriptor, text.data(), text.size()) == static_cast<ssize_t>(text.size()));
    close(descriptor);
}

std::string Get(int descriptor)
{
    char buffer[256];
    const ssize_t count = pread(descriptor, buffer, sizeof(buffer), 0);
    REQUIRE(count >= 0);
    return std::string(buffer, static_cast<size_t>(count));
}

} // namespace

TEST_CASE("T20b: a shadow is replaced by rename, never written in place", "[auth]")
{
    Folder folder;
    Put(folder.File("shadow"), "root:*\n");
    // What a reader has open when the replacement lands must stay whole.
    const int reader = open(folder.File("shadow").c_str(), O_RDONLY);
    REQUIRE(reader >= 0);
    const std::string text = "root:*\nfeather:\n";
    REQUIRE(CommitFile(folder.File("shadow").c_str(), folder.File("shadow.new").c_str(),
                       text.data(), text.size(), 0) == Commit::Done);
    REQUIRE(Get(reader) == "root:*\n");
    close(reader);

    const int fresh = open(folder.File("shadow").c_str(), O_RDONLY);
    REQUIRE(fresh >= 0);
    REQUIRE(Get(fresh) == text);
    close(fresh);
    struct stat status;
    REQUIRE(stat(folder.File("shadow").c_str(), &status) == 0);
    REQUIRE((status.st_mode & 0777) == 0600);
    REQUIRE(access(folder.File("shadow.new").c_str(), F_OK) != 0);
}

TEST_CASE("T20b: a leftover of a killed run is truncated and the next run works", "[auth]")
{
    Folder folder;
    Put(folder.File("shadow"), "root:*\n");
    Put(folder.File("shadow.new"), std::string(300, 'x'));
    const std::string text = "root:\n";
    REQUIRE(CommitFile(folder.File("shadow").c_str(), folder.File("shadow.new").c_str(),
                       text.data(), text.size(), 0) == Commit::Done);
    const int descriptor = open(folder.File("shadow").c_str(), O_RDONLY);
    REQUIRE(descriptor >= 0);
    REQUIRE(Get(descriptor) == text);
    close(descriptor);
}

TEST_CASE("T20b: a write that cannot start leaves the old shadow", "[auth]")
{
    Folder folder;
    Put(folder.File("shadow"), "root:*\n");
    REQUIRE(CommitFile(folder.File("shadow").c_str(), (folder.path + "/missing/new").c_str(), "x",
                       1, 0) == Commit::Failed);
    const int descriptor = open(folder.File("shadow").c_str(), O_RDONLY);
    REQUIRE(descriptor >= 0);
    REQUIRE(Get(descriptor) == "root:*\n");
    close(descriptor);
}
