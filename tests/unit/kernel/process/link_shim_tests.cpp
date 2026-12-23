#include <catch2/catch_test_macros.hpp>

#include "user/link_shim.h"

#include <string>
#include <vector>

using FeatherOS::User::LinkerArguments;
using Strings = std::vector<std::string>;

TEST_CASE("ldshim drops the gcc driver's options and splits -Wl")
{
    const Strings out = LinkerArguments(
        {"-nostdlib", "--ld-path=/opt/dev/ld.lld", "-T", "/opt/lib/linker.ld", "-m64", "-o", "x",
         "-Wl,--mmap-output-file", "-Wl,-z,text", "-Wl,/opt/lib/crt0.o", "main.o", "-lfoo"});
    CHECK(out == Strings{"-T", "/opt/lib/linker.ld", "-o", "x", "--mmap-output-file", "-z", "text",
                         "/opt/lib/crt0.o", "main.o", "-lfoo"});
}

TEST_CASE("ldshim passes -Xlinker values and skips empty -Wl fields")
{
    CHECK(LinkerArguments({"-Xlinker", "--gc-sections", "-Wl,,-e,_start,", "-pie", "-Xlinker"}) ==
          Strings{"--gc-sections", "-e", "_start", "-Xlinker"});
}
