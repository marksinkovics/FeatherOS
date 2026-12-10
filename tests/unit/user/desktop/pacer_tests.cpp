#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/pacer.h"

using FeatherOS::Desktop::Pacer;

TEST_CASE("Pacer follows real time from zero", "[pacer]")
{
    Pacer pacer;
    CHECK_FALSE(pacer.Held());
    CHECK(pacer.Now(100) == 100);
    CHECK(pacer.Now(250) == 250);
    CHECK(pacer.Value() == 250);
}

TEST_CASE("Pacer never goes back in Follow mode", "[pacer]")
{
    Pacer pacer;
    CHECK(pacer.Now(500) == 500);
    CHECK(pacer.Now(300) == 500);
    CHECK(pacer.Now(499) == 500);
    CHECK(pacer.Now(501) == 501);
}

TEST_CASE("Pacer hold ignores real time and Set moves it forward", "[pacer]")
{
    Pacer pacer;
    pacer.Now(1000);
    pacer.Hold(1200);
    CHECK(pacer.Held());
    CHECK(pacer.Now(1200) == 1200);
    CHECK(pacer.Now(9999) == 1200);
    CHECK(pacer.Now(0) == 1200);
    pacer.Set(1500);
    CHECK(pacer.Now(50) == 1500);
    CHECK(pacer.Value() == 1500);
}

TEST_CASE("Pacer Set never moves back and is ignored when not held", "[pacer]")
{
    Pacer pacer;
    pacer.Now(400);
    pacer.Set(900);
    CHECK(pacer.Now(400) == 400);
    pacer.Hold(400);
    pacer.Set(300);
    CHECK(pacer.Now(0) == 400);
    pacer.Set(400);
    CHECK(pacer.Now(0) == 400);
    pacer.Set(800);
    pacer.Set(700);
    CHECK(pacer.Now(0) == 800);
}

TEST_CASE("Pacer Hold twice keeps the first hold", "[pacer]")
{
    Pacer pacer;
    pacer.Hold(100);
    pacer.Set(700);
    pacer.Hold(5000);
    CHECK(pacer.Held());
    CHECK(pacer.Now(5000) == 700);
}

TEST_CASE("Pacer release continues from the held value at real rate", "[pacer]")
{
    Pacer pacer;
    pacer.Hold(0);
    pacer.Set(9000);
    pacer.Release(2000);
    CHECK_FALSE(pacer.Held());
    CHECK(pacer.Now(2000) == 9000);
    CHECK(pacer.Now(2100) == 9100);
    CHECK(pacer.Now(2600) == 9600);
}

TEST_CASE("Pacer Release without a hold changes nothing", "[pacer]")
{
    Pacer pacer;
    pacer.Now(300);
    pacer.Release(10);
    CHECK(pacer.Now(310) == 310);
}

TEST_CASE("Pacer stays monotonic across hold and release with real time going back", "[pacer]")
{
    Pacer pacer;
    int64_t seen = pacer.Now(1000);
    const int64_t reals[] = {900, 1100, 800};
    for (const int64_t real : reals)
    {
        const int64_t now = pacer.Now(real);
        CHECK(now >= seen);
        seen = now;
    }
    pacer.Hold(700);
    CHECK(pacer.Now(700) >= seen);
    seen = pacer.Now(700);
    pacer.Set(5000);
    CHECK(pacer.Now(0) == 5000);
    seen = 5000;
    pacer.Release(100);
    for (const int64_t real : {50, 100, 40, 200, 150, 300})
    {
        const int64_t now = pacer.Now(real);
        CHECK(now >= seen);
        seen = now;
    }
    CHECK(seen == 5200);
    pacer.Hold(300);
    pacer.Release(10);
    CHECK(pacer.Now(10) == 5200);
    CHECK(pacer.Now(20) == 5210);
}

TEST_CASE("Pacer RealOf maps ui time to real time", "[pacer]")
{
    Pacer pacer;
    CHECK(pacer.RealOf(500, 100) == 500);
    CHECK(pacer.RealOf(50, 100) == 100);
    pacer.Hold(100);
    pacer.Set(9000);
    CHECK(pacer.RealOf(9500, 100) == Pacer::Never);
    pacer.Release(2000);
    CHECK(pacer.RealOf(9500, 2000) == 2500);
    CHECK(pacer.RealOf(9000, 2100) == 2100);
}
