#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>
#include <string>

TEST_CASE("S3b-2: files.cpp has one walk-and-hold type and no path-keyed volume hold",
          "[security][files]")
{
    std::ifstream file(FEATHEROS_FILES_SOURCE);
    REQUIRE(file.good());
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    CHECK(source.find("Resolved") == std::string::npos);
    CHECK(source.find("VolumeHold(const char*") == std::string::npos);
    CHECK(source.find("class SCOPED_CAPABILITY Authorized") != std::string::npos);
}

TEST_CASE("S3c-2 8: Spawn takes the program's mode, owner and volume flag only from Program()",
          "[security][files][spawn]")
{
    std::ifstream file(FEATHEROS_PROCESS_SOURCE);
    REQUIRE(file.good());
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    const std::string start = "\nSpawnStatus Spawn(const char* command_line";
    const size_t begin = source.find(start);
    REQUIRE(begin != std::string::npos);
    const size_t end = source.find("\n}\n", begin);
    REQUIRE(end != std::string::npos);
    const std::string body = source.substr(begin, end - begin);
    CHECK(body.find("Program()") != std::string::npos);
    CHECK(body.find("VFS::") == std::string::npos);
    CHECK(body.find("StatPath") == std::string::npos);
    CHECK(body.find("Stat(") == std::string::npos);
    CHECK(body.find("StatOpen") == std::string::npos);
    CHECK(body.find("IsSetuid") == std::string::npos);
    CHECK(body.find("HonoursSetId") == std::string::npos);
}
