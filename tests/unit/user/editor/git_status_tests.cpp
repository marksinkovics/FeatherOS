#include <catch2/catch_test_macros.hpp>

#include "user/editor/git_status.h"

using namespace FeatherOS::Editor;

TEST_CASE("git status: porcelain lines become chips", "[editor][git]")
{
    const auto changes = ParseGitStatus(
        " M src/a.c\nM  b.c\nA  new.c\n D gone.c\nD  gone2.c\n?? loose.txt\nR  old.c -> moved.c\n"
        "UU both.c\n!! ignored.o\n\"sp ace.c\" garbage\n?? \"q\\\"uote\"\n");
    REQUIRE(changes.size() == 9);
    CHECK(changes[0].chip == 'M');
    CHECK_FALSE(changes[0].staged);
    CHECK(changes[0].path == "src/a.c");
    CHECK(changes[1].chip == 'M');
    CHECK(changes[1].staged);
    CHECK(changes[2].chip == 'A');
    CHECK(changes[3].chip == 'D');
    CHECK(changes[4].chip == 'D');
    CHECK(changes[5].chip == '?');
    CHECK(changes[5].path == "loose.txt");
    CHECK(changes[6].path == "moved.c");
    CHECK(changes[7].chip == 'U');
    CHECK(changes[8].path == "q\"uote");
}

TEST_CASE("git status: empty and short output", "[editor][git]")
{
    CHECK(ParseGitStatus("").empty());
    CHECK(ParseGitStatus("\n\nM\n").empty());
    CHECK(GitStatusCommand().front() == "git");
}
