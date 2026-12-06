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
