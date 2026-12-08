#include <catch2/catch_test_macros.hpp>

#include "user/auth/backoff.h"

#include <cstdint>

using FeatherOS::User::Auth::Backoff;

TEST_CASE("two guesses are free, then the wait doubles from 1 s to 30 s", "[auth]")
{
    Backoff backoff;
    uint64_t now = 5000;
    REQUIRE(backoff.WaitUntil(now) == now);
    for (const uint64_t wait : {0, 0, 1000, 2000, 4000, 8000, 16000, 30000, 30000})
    {
        backoff.Wrong(now);
        REQUIRE(backoff.WaitUntil(now) == now + wait);
        if (wait > 0)
        {
            REQUIRE(backoff.WaitUntil(now + wait - 1) == now + wait);
        }
        now += wait;
        REQUIRE(backoff.WaitUntil(now) == now);
    }
    for (int guess = 0; guess < 100000; ++guess)
    {
        backoff.Wrong(now);
    }
    REQUIRE(backoff.WaitUntil(now) == now + 30000);
}

TEST_CASE("a right guess forgets the wrong ones", "[auth]")
{
    Backoff backoff;
    for (int guess = 0; guess < 5; ++guess)
    {
        backoff.Wrong(100);
    }
    backoff.Right();
    REQUIRE(backoff.WaitUntil(100) == 100);
    backoff.Wrong(100);
    backoff.Wrong(100);
    REQUIRE(backoff.WaitUntil(100) == 100);
    backoff.Wrong(100);
    REQUIRE(backoff.WaitUntil(100) == 1100);
}

TEST_CASE("a wait at the end of time does not wrap", "[auth]")
{
    Backoff backoff;
    for (int guess = 0; guess < 4; ++guess)
    {
        backoff.Wrong(UINT64_MAX - 10);
    }
    REQUIRE(backoff.WaitUntil(UINT64_MAX - 10) == UINT64_MAX);
    REQUIRE(backoff.WaitUntil(0) == UINT64_MAX);
}
