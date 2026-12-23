#include <catch2/catch_test_macros.hpp>

#include "user/swiftc_plan.h"

#include <algorithm>
#include <string>
#include <vector>

using FeatherOS::User::FrontendArguments;
using FeatherOS::User::LinkArguments;
using FeatherOS::User::ParseSwiftcArguments;
using FeatherOS::User::SwiftcPlan;

namespace
{

bool Has(const std::vector<std::string>& list, const std::string& item)
{
    return std::find(list.begin(), list.end(), item) != list.end();
}

} // namespace

TEST_CASE("swiftc names the output and module after the first file")
{
    SwiftcPlan plan;
    std::string error;
    REQUIRE(ParseSwiftcArguments({"hello.swift"}, &plan, &error));
    CHECK(plan.output == "hello");
    CHECK(plan.moduleName == "hello");
    CHECK(plan.optimisation == "-Onone");
    CHECK_FALSE(plan.embedded);
}

TEST_CASE("swiftc takes several files, -o and -O")
{
    SwiftcPlan plan;
    std::string error;
    REQUIRE(ParseSwiftcArguments(
        {"a.swift", "b.swift", "-O", "-o", "my-prog", "-Ifoo", "-Xcc", "-DX", "-D", "Y"}, &plan,
        &error));
    CHECK(plan.sources.size() == 2);
    CHECK(plan.output == "my-prog");
    CHECK(plan.moduleName == "my_prog");
    CHECK(plan.optimisation == "-O");
    CHECK(plan.includes == std::vector<std::string>{"foo"});
    CHECK(plan.clangArguments == std::vector<std::string>{"-DX", "-DY"});
}

TEST_CASE("swiftc rejects what it does not know")
{
    SwiftcPlan plan;
    std::string error;
    CHECK_FALSE(ParseSwiftcArguments({"a.swift", "-frobnicate"}, &plan, &error));
    CHECK(error == "-frobnicate: unknown option");
    SwiftcPlan none;
    CHECK_FALSE(ParseSwiftcArguments({"-O"}, &none, &error));
    CHECK(error == "no input files");
    SwiftcPlan missing;
    CHECK_FALSE(ParseSwiftcArguments({"a.swift", "-o"}, &missing, &error));
    SwiftcPlan text;
    CHECK_FALSE(ParseSwiftcArguments({"a.txt"}, &text, &error));
}

TEST_CASE("swiftc compile-only output defaults to an object")
{
    SwiftcPlan plan;
    std::string error;
    REQUIRE(ParseSwiftcArguments({"-c", "hello.swift"}, &plan, &error));
    CHECK(plan.output == "hello.o");
    CHECK(plan.moduleName == "hello");
}

TEST_CASE("the frontend run compiles all sources as one module")
{
    SwiftcPlan plan;
    std::string error;
    REQUIRE(ParseSwiftcArguments({"a.swift", "b.swift", "-O"}, &plan, &error));
    plan.parseAsLibrary = true;
    const auto arguments = FrontendArguments(plan, "x86_64-unknown-none-elf", "a.o");
    CHECK(arguments[0] == "-frontend");
    CHECK(Has(arguments, "a.swift"));
    CHECK(Has(arguments, "b.swift"));
    CHECK(Has(arguments, "-wmo"));
    CHECK(Has(arguments, "-parse-as-library"));
    CHECK(Has(arguments, "/opt/lib/swift/full"));
    CHECK_FALSE(Has(arguments, "Embedded"));
    CHECK(Has(arguments, "-O"));
}

TEST_CASE("embedded mode switches the module path and the link inputs")
{
    SwiftcPlan plan;
    std::string error;
    REQUIRE(ParseSwiftcArguments({"-embedded", "a.swift"}, &plan, &error));
    const auto compile = FrontendArguments(plan, "aarch64-none-none-elf", "a.o");
    CHECK(Has(compile, "Embedded"));
    CHECK(Has(compile, "/opt/lib/swift/embedded"));
    CHECK_FALSE(Has(compile, "/opt/lib/swift/full"));
    const auto link = LinkArguments(plan, "a.o");
    CHECK(Has(link, "/opt/lib/libswiftUnicodeDataTables.a"));
    CHECK_FALSE(Has(link, "/opt/lib/swift-full/Swift.o"));
}

TEST_CASE("the full link groups the Swift archives with the C libraries")
{
    SwiftcPlan plan;
    std::string error;
    REQUIRE(ParseSwiftcArguments({"a.swift", "-o", "prog"}, &plan, &error));
    const auto link = LinkArguments(plan, "prog.o");
    CHECK(Has(link, "--start-group"));
    CHECK(Has(link, "--end-group"));
    CHECK(Has(link, "/opt/lib/swift-full/Swift.o"));
    const auto output = std::find(link.begin(), link.end(), "-o");
    REQUIRE(output != link.end());
    CHECK(*(output + 1) == "prog");
}
