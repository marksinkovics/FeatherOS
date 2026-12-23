#include <catch2/catch_test_macros.hpp>

#include "libc/rwlock_state.h"

using namespace FeatherOS::LibC;

TEST_CASE("readers share the lock and a writer excludes them")
{
    int readers = 0;
    int writer = 0;
    CHECK(TryAcquireRead(readers, writer));
    CHECK(TryAcquireRead(readers, writer));
    CHECK(readers == 2);
    CHECK_FALSE(TryAcquireWrite(readers, writer));
    bool wake = true;
    CHECK(Release(readers, writer, wake));
    CHECK_FALSE(wake);
    CHECK(Release(readers, writer, wake));
    CHECK(wake);
    CHECK(TryAcquireWrite(readers, writer));
    CHECK(writer == 1);
    CHECK_FALSE(TryAcquireRead(readers, writer));
    CHECK_FALSE(TryAcquireWrite(readers, writer));
    wake = false;
    CHECK(Release(readers, writer, wake));
    CHECK(wake);
    CHECK(writer == 0);
}

TEST_CASE("releasing a free lock fails and changes nothing")
{
    int readers = 0;
    int writer = 0;
    bool wake = false;
    CHECK_FALSE(Release(readers, writer, wake));
    CHECK_FALSE(wake);
    CHECK(readers == 0);
    CHECK(writer == 0);
}
