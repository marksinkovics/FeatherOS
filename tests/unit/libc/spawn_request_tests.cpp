#include <catch2/catch_test_macros.hpp>

#include "libc/spawn_request.h"

#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace
{

using FeatherOS::LibC::SpawnRequestResult;

SpawnRequestResult Build(const char* path, std::initializer_list<const char*> arguments,
                         std::string* line)
{
    std::vector<char*> argv;
    for (const char* argument : arguments)
    {
        argv.push_back(const_cast<char*>(argument));
    }
    argv.push_back(nullptr);
    char text[FeatherOS::User::MaximumCommandLineLength];
    const SpawnRequestResult result = FeatherOS::LibC::BuildCommandLine(path, argv.data(), text);
    *line = text;
    return result;
}

std::vector<std::string> Candidates(const char* search, const char* file)
{
    std::vector<std::string> candidates;
    char candidate[FeatherOS::User::MaximumPathLength];
    while (FeatherOS::LibC::NextSearchCandidate(&search, file, candidate))
    {
        candidates.emplace_back(candidate);
    }
    return candidates;
}

} // namespace

TEST_CASE("spawn requests shorten /system paths and quote words with spaces")
{
    std::string line;
    REQUIRE(Build("/system/ls", {"ls", "/home"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "ls /home");
    REQUIRE(Build("cat", {"ignored", "my notes.txt", "", "x"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "cat \"my notes.txt\" \"\" x");
    REQUIRE(Build("echo", {"echo"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "echo");
}

TEST_CASE("spawn requests pass other paths on for the kernel to resolve")
{
    std::string line;
    REQUIRE(Build("/bin/tool", {"tool", "a"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "/bin/tool a");
    REQUIRE(Build("./ls", {"ls"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "./ls");
    REQUIRE(Build("/system/", {"x"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "/system/");
    REQUIRE(Build("/system/sub/tool", {"tool"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "/system/sub/tool");
    REQUIRE(Build("/tmp/my tool", {"tool", "x"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "\"/tmp/my tool\" x");
}

TEST_CASE("spawn requests quote and escape double quotes and backslashes")
{
    std::string line;
    REQUIRE(Build("cc", {"cc", "-DNAME=\"x\"", "a\\b", "c d\\"}, &line) ==
            SpawnRequestResult::Done);
    REQUIRE(line == "cc \"-DNAME=\\\"x\\\"\" a\\b \"c d\\\\\"");
    REQUIRE(Build("/tmp/\"x\"", {"x"}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "\"/tmp/\\\"x\\\"\"");
}

TEST_CASE("spawn requests reject paths and arguments the kernel cannot run")
{
    std::string line;
    REQUIRE(Build("", {"x"}, &line) == SpawnRequestResult::NotFound);
    // The command line holds 16383 characters and 128 words, the command name included.
    const uint64_t most = FeatherOS::User::MaximumCommandLineLength - 1;
    REQUIRE(most == 16383);
    const std::string long_argument(most - 4, 'p');
    REQUIRE(Build("cat", {"cat", long_argument.c_str()}, &line) == SpawnRequestResult::Done);
    REQUIRE(line == "cat " + long_argument);
    REQUIRE(Build("cat", {"cat", (long_argument + "x").c_str()}, &line) ==
            SpawnRequestResult::TooBig);
    const std::string long_path = "/" + std::string(most - 1, 'p');
    REQUIRE(Build(long_path.c_str(), {"x"}, &line) == SpawnRequestResult::Done);
    REQUIRE(Build((long_path + "q").c_str(), {"x"}, &line) == SpawnRequestResult::TooBig);
    std::vector<std::string> words(FeatherOS::User::MaximumArgumentCount, "w");
    std::vector<char*> argv;
    for (std::string& word : words)
    {
        argv.push_back(word.data());
    }
    argv.push_back(nullptr);
    char text[FeatherOS::User::MaximumCommandLineLength];
    REQUIRE(FeatherOS::LibC::BuildCommandLine("echo", argv.data(), text) ==
            SpawnRequestResult::Done);
    REQUIRE(std::string(text).size() == 2 * FeatherOS::User::MaximumArgumentCount - 1 + 3);
    argv.back() = words[0].data();
    argv.push_back(nullptr);
    REQUIRE(FeatherOS::LibC::BuildCommandLine("echo", argv.data(), text) ==
            SpawnRequestResult::TooBig);
}

TEST_CASE("spawn environments pack NAME=value strings into one block")
{
    char block[FeatherOS::User::MaximumEnvironmentSize];
    char home[] = "HOME=/home";
    char path[] = "PATH=/system";
    char* variables[] = {home, path, nullptr};
    REQUIRE(FeatherOS::LibC::BuildEnvironmentBlock(variables, block) == SpawnRequestResult::Done);
    REQUIRE(std::string(block, 25) == std::string("HOME=/home\0PATH=/system\0\0", 25));
    REQUIRE(FeatherOS::LibC::BuildEnvironmentBlock(nullptr, block) == SpawnRequestResult::Done);
    REQUIRE(block[0] == '\0');

    char unnamed[] = "=value";
    char* bad[] = {unnamed, nullptr};
    REQUIRE(FeatherOS::LibC::BuildEnvironmentBlock(bad, block) == SpawnRequestResult::Invalid);
    std::string large = "BIG=" + std::string(FeatherOS::User::MaximumEnvironmentSize, 'x');
    char* too_big[] = {large.data(), nullptr};
    REQUIRE(FeatherOS::LibC::BuildEnvironmentBlock(too_big, block) == SpawnRequestResult::TooBig);
}

TEST_CASE("spawn environments fill the whole block with the most variables")
{
    constexpr uint64_t Variables = FeatherOS::User::MaximumEnvironmentVariables;
    constexpr uint64_t Bytes = FeatherOS::User::MaximumEnvironmentSize;
    const auto entries = [](uint64_t count, uint64_t bytes) {
        std::vector<std::string> text;
        uint64_t used = 0;
        const uint64_t each = (bytes - 1) / count;
        for (uint64_t index = 0; index < count; ++index)
        {
            const uint64_t length = index + 1 < count ? each : bytes - 1 - used;
            std::string entry = "V" + std::to_string(index) + "=";
            entry.resize(length - 1, 'x');
            text.push_back(entry);
            used += length;
        }
        return text;
    };
    struct Block
    {
        char data[Bytes];
    };
    const auto build = [](std::vector<std::string>& text, Block* block) {
        std::vector<char*> variables;
        for (std::string& entry : text)
        {
            variables.push_back(entry.data());
        }
        variables.push_back(nullptr);
        return FeatherOS::LibC::BuildEnvironmentBlock(variables.data(), block->data);
    };
    auto block = std::make_unique<Block>();
    std::vector<std::string> full = entries(Variables, Bytes);
    REQUIRE(build(full, block.get()) == SpawnRequestResult::Done);
    REQUIRE(block->data[Bytes - 1] == '\0');
    REQUIRE(block->data[Bytes - 2] == '\0');
    std::vector<std::string> one_byte_over = entries(Variables, Bytes + 1);
    REQUIRE(build(one_byte_over, block.get()) == SpawnRequestResult::TooBig);
    std::vector<std::string> one_too_many = entries(Variables + 1, Bytes);
    REQUIRE(build(one_too_many, block.get()) == SpawnRequestResult::TooBig);
}

TEST_CASE("PATH searches join each directory to the file")
{
    REQUIRE(Candidates("/system:/bin", "ls") == std::vector<std::string>{"/system/ls", "/bin/ls"});
    REQUIRE(Candidates("::/bin/:", "ls") == std::vector<std::string>{"/bin/ls"});
    REQUIRE(Candidates("", "ls").empty());
    // A candidate must fit in a path, terminator included.
    const size_t longest = FeatherOS::User::MaximumPathLength - 1 - sizeof("//ls") + 1;
    const std::string long_directory = "/" + std::string(longest + 1, 'd');
    const std::string search = long_directory + ":/" + std::string(longest, 'e') + ":/bin";
    REQUIRE(Candidates(search.c_str(), "ls") ==
            std::vector<std::string>{"/" + std::string(longest, 'e') + "/ls", "/bin/ls"});
}
