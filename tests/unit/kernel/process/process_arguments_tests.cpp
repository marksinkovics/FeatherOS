#include <catch2/catch_test_macros.hpp>

#include "kernel/process_arguments.h"

#include <cstddef>
#include <cstring>
#include <memory>
#include <string>

namespace
{

constexpr uint64_t UserAddress = 0x0000400000802000;

// Resolves a user-space argument pointer back into the kernel-side copy of the block.
std::string ArgumentAt(const FeatherOS::User::ProgramArguments& arguments, uint64_t index)
{
    const uint64_t address = reinterpret_cast<uint64_t>(arguments.argument_values[index]);
    const uint64_t storage =
        UserAddress + offsetof(FeatherOS::User::ProgramArguments, argument_storage);
    REQUIRE(address >= storage);
    REQUIRE(address - storage < sizeof(arguments.argument_storage));
    return std::string(arguments.argument_storage + (address - storage));
}

} // namespace

TEST_CASE("program arguments split the command line at spaces")
{
    FeatherOS::User::ProgramArguments arguments;
    std::memset(&arguments, 0xA5, sizeof(arguments));
    REQUIRE(FeatherOS::Process::BuildProgramArguments("  calc 12   30 ", UserAddress, &arguments));

    REQUIRE(std::string(arguments.command_line) == "  calc 12   30 ");
    REQUIRE(arguments.process_id == 0);
    REQUIRE(arguments.argument_count == 3);
    REQUIRE(ArgumentAt(arguments, 0) == "calc");
    REQUIRE(ArgumentAt(arguments, 1) == "12");
    REQUIRE(ArgumentAt(arguments, 2) == "30");
    REQUIRE(arguments.argument_values[3] == nullptr);
}

TEST_CASE("program arguments accept an empty command line")
{
    FeatherOS::User::ProgramArguments arguments;
    REQUIRE(FeatherOS::Process::BuildProgramArguments("", UserAddress, &arguments));
    REQUIRE(arguments.argument_count == 0);
    REQUIRE(arguments.command_line[0] == '\0');
}

TEST_CASE("program arguments fill storage with a maximum-length line")
{
    const std::string line(FeatherOS::User::MaximumCommandLineLength - 1, 'x');
    FeatherOS::User::ProgramArguments arguments;
    REQUIRE(FeatherOS::Process::BuildProgramArguments(line.c_str(), UserAddress, &arguments));
    REQUIRE(arguments.argument_count == 1);
    REQUIRE(ArgumentAt(arguments, 0) == line);
}

TEST_CASE("program arguments reject oversized lines and argument counts")
{
    FeatherOS::User::ProgramArguments arguments;
    const std::string long_line(FeatherOS::User::MaximumCommandLineLength, 'x');
    REQUIRE_FALSE(
        FeatherOS::Process::BuildProgramArguments(long_line.c_str(), UserAddress, &arguments));
    const auto words = [](uint64_t count)
    {
        std::string text = "a";
        for (uint64_t index = 1; index < count; ++index)
        {
            text += " a";
        }
        return text;
    };
    REQUIRE(FeatherOS::User::MaximumArgumentCount == 128);
    REQUIRE_FALSE(
        FeatherOS::Process::BuildProgramArguments(words(129).c_str(), UserAddress, &arguments));
    REQUIRE(FeatherOS::Process::BuildProgramArguments(words(128).c_str(), UserAddress, &arguments));
    REQUIRE(arguments.argument_count == FeatherOS::User::MaximumArgumentCount);
}

TEST_CASE("program arguments take a 16 KiB line of 128 long arguments")
{
    REQUIRE(FeatherOS::User::MaximumCommandLineLength == 16384);
    // 128 words of 127 characters with 127 separators: 16383 characters, the most that fit.
    std::string line;
    for (uint64_t index = 0; index < FeatherOS::User::MaximumArgumentCount; ++index)
    {
        line += (index == 0 ? "" : " ") + std::string(127, static_cast<char>('a' + index % 26));
    }
    REQUIRE(line.size() == FeatherOS::User::MaximumCommandLineLength - 1);
    FeatherOS::User::ProgramArguments arguments;
    REQUIRE(FeatherOS::Process::BuildProgramArguments(line.c_str(), UserAddress, &arguments));
    REQUIRE(arguments.argument_count == 128);
    REQUIRE(ArgumentAt(arguments, 127) == std::string(127, static_cast<char>('a' + 127 % 26)));
    REQUIRE_FALSE(
        FeatherOS::Process::BuildProgramArguments((line + "x").c_str(), UserAddress, &arguments));
}

TEST_CASE("program arguments group quoted words and drop the quotes")
{
    FeatherOS::User::ProgramArguments arguments;
    REQUIRE(FeatherOS::Process::BuildProgramArguments("cat \"my notes.txt\" a\"b c\"d \"\"",
                                                      UserAddress, &arguments));
    REQUIRE(arguments.argument_count == 4);
    REQUIRE(ArgumentAt(arguments, 1) == "my notes.txt");
    REQUIRE(ArgumentAt(arguments, 2) == "ab cd");
    REQUIRE(ArgumentAt(arguments, 3).empty());
    REQUIRE_FALSE(
        FeatherOS::Process::BuildProgramArguments("cat \"unterminated", UserAddress, &arguments));
}

TEST_CASE("spawn environments are copied when every entry is NAME=value")
{
    FeatherOS::User::ProgramArguments arguments{};
    const char environment[] = "HOME=/home\0PATH=/system\0EMPTY=\0";
    REQUIRE(FeatherOS::Process::CopyEnvironment(environment, sizeof(environment), &arguments));
    REQUIRE(arguments.environment_count == 3);
    REQUIRE(std::memcmp(arguments.environment, environment, sizeof(environment)) == 0);

    REQUIRE(FeatherOS::Process::CopyEnvironment(nullptr, 0, &arguments));
    REQUIRE(arguments.environment_count == 0);
    REQUIRE(arguments.environment[0] == '\0');
    const char empty[] = "";
    REQUIRE(FeatherOS::Process::CopyEnvironment(empty, sizeof(empty), &arguments));
    REQUIRE(arguments.environment_count == 0);
}

TEST_CASE("spawn environments reject malformed or oversized blocks")
{
    FeatherOS::User::ProgramArguments arguments{};
    const char no_separator[] = "HOME\0";
    REQUIRE_FALSE(
        FeatherOS::Process::CopyEnvironment(no_separator, sizeof(no_separator), &arguments));
    const char empty_name[] = "=value\0";
    REQUIRE_FALSE(FeatherOS::Process::CopyEnvironment(empty_name, sizeof(empty_name), &arguments));
    // Without the empty string that ends the block, the entry runs past the given size.
    const char unterminated[] = {'A', '=', '1', '\0'};
    REQUIRE_FALSE(
        FeatherOS::Process::CopyEnvironment(unterminated, sizeof(unterminated), &arguments));

    std::string many;
    for (uint64_t index = 0; index <= FeatherOS::User::MaximumEnvironmentVariables; ++index)
    {
        many += "V" + std::to_string(index) + "=1";
        many.push_back('\0');
    }
    many.push_back('\0');
    REQUIRE_FALSE(FeatherOS::Process::CopyEnvironment(many.data(), many.size(), &arguments));

    std::string large = "BIG=" + std::string(FeatherOS::User::MaximumEnvironmentSize, 'x');
    large.push_back('\0');
    large.push_back('\0');
    REQUIRE_FALSE(FeatherOS::Process::CopyEnvironment(large.data(), large.size(), &arguments));
}

TEST_CASE("spawn environments take the full block of the most variables")
{
    constexpr uint64_t Variables = FeatherOS::User::MaximumEnvironmentVariables;
    constexpr uint64_t Bytes = FeatherOS::User::MaximumEnvironmentSize;
    const auto block = [](uint64_t count, uint64_t bytes) {
        std::string text;
        const uint64_t each = (bytes - 1) / count;
        for (uint64_t index = 0; index < count; ++index)
        {
            const uint64_t length = index + 1 < count ? each : bytes - 1 - text.size();
            std::string entry = "V" + std::to_string(index) + "=";
            entry.resize(length - 1, 'x');
            text += entry;
            text.push_back('\0');
        }
        text.push_back('\0');
        return text;
    };
    auto arguments = std::make_unique<FeatherOS::User::ProgramArguments>();
    const std::string full = block(Variables, Bytes);
    REQUIRE(full.size() == Bytes);
    REQUIRE(FeatherOS::Process::CopyEnvironment(full.data(), full.size(), arguments.get()));
    REQUIRE(arguments->environment_count == Variables);
    REQUIRE(std::memcmp(arguments->environment, full.data(), Bytes) == 0);

    const std::string one_byte_over = block(Variables, Bytes + 1);
    REQUIRE_FALSE(FeatherOS::Process::CopyEnvironment(one_byte_over.data(), one_byte_over.size(),
                                                      arguments.get()));
    const std::string one_too_many = block(Variables + 1, Bytes);
    REQUIRE_FALSE(FeatherOS::Process::CopyEnvironment(one_too_many.data(), one_too_many.size(),
                                                      arguments.get()));
}
