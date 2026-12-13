#include <catch2/catch_test_macros.hpp>

#include "user/init_query.h"

using namespace FeatherOS::User::Init;

TEST_CASE("service T5: on and off exit 0 only when both requests were Done or Already",
          "[service]")
{
    const Status all[] = {Status::Done,         Status::Unknown, Status::Core,
                          Status::NotPermitted, Status::Already, Status::Failed};
    int zero = 0;
    for (const Status first : all)
    {
        for (const Status second : all)
        {
            const bool fine = (first == Status::Done || first == Status::Already) &&
                              (second == Status::Done || second == Status::Already);
            CHECK(OnOffExit(first, second) == (fine ? 0 : 1));
            zero += OnOffExit(first, second) == 0 ? 1 : 0;
        }
    }
    CHECK(zero == 4);
    CHECK(OnOffExit(static_cast<Status>(99), Status::Done) == 1);
    CHECK(OnOffExit(Status::Done, static_cast<Status>(99)) == 1);
}
