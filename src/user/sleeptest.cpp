#include "command_line.h"

#include <algorithm>
#include <pthread.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

constexpr char Help[] =
    "usage: sleeptest [--quick]\n"
    "Measures how late waits end on CLOCK_MONOTONIC: nanosleep, poll and a condition variable\n"
    "wait of 1, 3, 7, 10 and 20 ms, each back to back and (as <kind>_random) after a busy\n"
    "delay of 0 to 10 ms, so that the wait starts at any phase of the timer tick. One line per\n"
    "kind and wait: 'sleeptest: <kind> <ms> ms n <N> late_us median <m> p95 <p> max <x> early\n"
    "<e>', early being the waits that ended before their time. --quick makes 10 rounds of each\n"
    "instead of 100. Exits with 1 if any wait was early.";

namespace
{

enum class Kind : uint8_t
{
    Nanosleep,
    Poll,
    Condition,
};

constexpr int64_t Waits[] = {1, 3, 7, 10, 20};
constexpr size_t FullRounds = 100;
constexpr size_t QuickRounds = 10;
constexpr int64_t MaximumDelayMicroseconds = 10000;

int64_t NowNanoseconds()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
}

timespec TimespecOf(int64_t nanoseconds)
{
    return {static_cast<time_t>(nanoseconds / 1000000000),
            static_cast<long>(nanoseconds % 1000000000)};
}

uint64_t NextRandom(uint64_t* state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

void BusyWait(int64_t microseconds)
{
    const int64_t end = NowNanoseconds() + microseconds * 1000;
    while (NowNanoseconds() < end)
    {
    }
}

struct Waiter
{
    pthread_mutex_t mutex;
    pthread_cond_t condition;
};

bool Prepare(Waiter* waiter)
{
    pthread_condattr_t attributes;
    return pthread_mutex_init(&waiter->mutex, nullptr) == 0 &&
           pthread_condattr_init(&attributes) == 0 &&
           pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) == 0 &&
           pthread_cond_init(&waiter->condition, &attributes) == 0;
}

// Nobody signals the condition, so the wait ends at its deadline.
void WaitOnce(Kind kind, Waiter* waiter, int64_t milliseconds, int64_t deadline)
{
    if (kind == Kind::Nanosleep)
    {
        const timespec duration = TimespecOf(milliseconds * 1000000);
        nanosleep(&duration, nullptr);
    }
    else if (kind == Kind::Poll)
    {
        poll(nullptr, 0, static_cast<int>(milliseconds));
    }
    else
    {
        const timespec until = TimespecOf(deadline);
        pthread_mutex_lock(&waiter->mutex);
        pthread_cond_timedwait(&waiter->condition, &waiter->mutex, &until);
        pthread_mutex_unlock(&waiter->mutex);
    }
}

uint64_t Rank(const int64_t* sorted, size_t count, uint64_t percent)
{
    const size_t rank = (count * percent + 99) / 100;
    return static_cast<uint64_t>(sorted[rank == 0 ? 0 : rank - 1]);
}

size_t Measure(Kind kind, Waiter* waiter, int64_t milliseconds, size_t rounds, bool random,
               uint64_t* state, int64_t* late)
{
    size_t early = 0;
    for (size_t round = 0; round < rounds; ++round)
    {
        if (random)
        {
            BusyWait(static_cast<int64_t>(NextRandom(state) % (MaximumDelayMicroseconds + 1)));
        }
        const int64_t deadline = NowNanoseconds() + milliseconds * 1000000;
        WaitOnce(kind, waiter, milliseconds, deadline);
        const int64_t difference = NowNanoseconds() - deadline;
        if (difference < 0)
        {
            ++early;
        }
        late[round] = difference < 0 ? 0 : difference / 1000;
    }
    return early;
}

const char* NameOf(Kind kind)
{
    return kind == Kind::Nanosleep ? "nanosleep" : kind == Kind::Poll ? "poll" : "cond";
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    const bool quick = argc == 2 && strcmp(argv[1], "--quick") == 0;
    if (argc != 1 && !quick)
    {
        puts("usage: sleeptest [--quick]");
        return 1;
    }
    Waiter waiter{};
    if (!Prepare(&waiter))
    {
        puts("sleeptest: cannot set up the condition variable");
        return 1;
    }
    const size_t rounds = quick ? QuickRounds : FullRounds;
    int64_t late[FullRounds];
    uint64_t state = 0x9E3779B97F4A7C15ULL;
    size_t total_early = 0;
    for (const Kind kind : {Kind::Nanosleep, Kind::Poll, Kind::Condition})
    {
        for (const int64_t milliseconds : Waits)
        {
            for (const bool random : {false, true})
            {
                const size_t early =
                    Measure(kind, &waiter, milliseconds, rounds, random, &state, late);
                std::sort(late, late + rounds);
                printf("sleeptest: %s%s %lld ms n %zu late_us median %llu p95 %llu max %llu "
                       "early %zu\n",
                       NameOf(kind), random ? "_random" : "", static_cast<long long>(milliseconds),
                       rounds, static_cast<unsigned long long>(Rank(late, rounds, 50)),
                       static_cast<unsigned long long>(Rank(late, rounds, 95)),
                       static_cast<unsigned long long>(late[rounds - 1]), early);
                fflush(stdout);
                total_early += early;
            }
        }
    }
    puts("sleeptest: done");
    return total_early == 0 ? 0 : 1;
}
