#include <catch2/catch_test_macros.hpp>

#include "kernel/splash/player.h"
#include "user/boot_picture/layout.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace Splash = FeatherOS::Splash;
namespace Picture = FeatherOS::BootPicture;
using Picture::Stage;
using Splash::End;
using Splash::Phase;
using Splash::Player;

namespace
{

// The prototype's numbers, spelled out here and not taken from the library. `boot()`'s `stages`
// give 12, 38, 64 and 88 percent, the fifth entry 100; `#bpbar i{transition:width 260ms linear}`;
// the animation is 2.1 s plus `.b-wm`'s delay 1.9 s and 0.4 s: 2300 ms, 116 samples of 20 ms
// (sample 115); design 1.5's stall is 15 s.
constexpr uint32_t Track = 220;
constexpr uint64_t HoldAt = 2300;
constexpr uint64_t Stall = 15000;
constexpr uint32_t TargetOf[4] = {26, 84, 141, 194};
constexpr uint32_t Full = 220;

Player Started(uint64_t at = 0, uint32_t track = Track)
{
    Player player;
    player.Prepare();
    REQUIRE(player.Start(track));
    const Splash::Tick tick = player.Advance(at);
    REQUIRE(tick.state.sample == 0);
    REQUIRE(tick.end == End::None);
    return player;
}

} // namespace

TEST_CASE("splash player: the bar moves linearly to its target in 260 ms", "[splash][player]")
{
    // (track * percent + 50) / 100 of 220 px: 26, 84, 141, 194, and the whole 220 when done.
    for (uint32_t stage = 0; stage < 4; ++stage)
    {
        CHECK(Picture::BarWidth(Track, 0, static_cast<Stage>(stage), false, 260) ==
              TargetOf[stage]);
        CHECK(Picture::BarWidth(Track, 0, static_cast<Stage>(stage), true, 260) == Full);
    }
    // Linear and not stepped: the start, the middle, one millisecond short, the end.
    CHECK(Picture::BarWidth(Track, 26, Stage::Desktop, false, 0) == 26);
    CHECK(Picture::BarWidth(Track, 26, Stage::Desktop, false, 130) == 110);
    CHECK(Picture::BarWidth(Track, 26, Stage::Desktop, false, 259) == 193);
    CHECK(Picture::BarWidth(Track, 26, Stage::Desktop, false, 260) == 194);
    CHECK(Picture::BarWidth(Track, 26, Stage::Desktop, false, 261) == 194);
    CHECK(Picture::BarWidth(Track, 0, Stage::Processors, false, 0) == 0);
    CHECK(Picture::BarWidth(Track, 0, Stage::Processors, false, 130) == 13);
    CHECK(Picture::BarWidth(Track, 0, Stage::Processors, false, 259) == 26);

    // A one-pixel track: to the nearest pixel, 64% and more round up to 1.
    CHECK(Picture::BarWidth(1, 0, Stage::Processors, false, 260) == 0);
    CHECK(Picture::BarWidth(1, 0, Stage::Disk, false, 260) == 0);
    CHECK(Picture::BarWidth(1, 0, Stage::Services, false, 260) == 1);
    CHECK(Picture::BarWidth(1, 0, Stage::Desktop, true, 0) == 0);
    CHECK(Picture::BarWidth(1, 0, Stage::Desktop, true, 129) == 0);
    CHECK(Picture::BarWidth(1, 0, Stage::Desktop, true, 130) == 1);
    CHECK(Picture::BarWidth(1, 0, Stage::Desktop, true, 260) == 1);
    CHECK(Picture::BarWidth(0, 0, Stage::Desktop, true, 100) == 0);

    // Never shrinking: a width above the target stays, and the width never falls with time.
    CHECK(Picture::BarWidth(Track, 200, Stage::Processors, false, 0) == 200);
    CHECK(Picture::BarWidth(Track, 200, Stage::Processors, false, 1000) == 200);
    for (uint32_t from = 0; from <= Full; from += 11)
    {
        for (uint32_t stage = 0; stage < 4; ++stage)
        {
            uint32_t last = 0;
            for (uint64_t since = 0; since < 400; ++since)
            {
                const uint32_t width =
                    Picture::BarWidth(Track, from, static_cast<Stage>(stage), false, since);
                CHECK(width >= last);
                CHECK(width >= from);
                CHECK(width <= std::max(from, TargetOf[stage]));
                last = width;
            }
        }
    }
    // No overflow at the extremes.
    CHECK(Picture::BarWidth(0xFFFFFFFFU, 0, Stage::Desktop, true, 259) <= 0xFFFFFFFFU);
    CHECK(Picture::BarWidth(0xFFFFFFFFU, 0, Stage::Desktop, true,
                            std::numeric_limits<uint64_t>::max()) == 0xFFFFFFFFU);
    CHECK(Picture::BarWidth(Track, 0, Stage::Desktop, true, std::numeric_limits<uint64_t>::max()) ==
          Full);
}

TEST_CASE("splash player: the next draw is four draw times away, in whole samples",
          "[splash][player]")
{
    // D11: at most a quarter of CPU 0's time; a sample is every second tick (20 ms).
    CHECK(Splash::NextDrawAt(1000, 0) == 1000);
    CHECK(Splash::NextDrawAt(1000, 1) == 1020);
    CHECK(Splash::NextDrawAt(1000, 2000) == 1020);
    CHECK(Splash::NextDrawAt(1000, 5000) == 1020);
    CHECK(Splash::NextDrawAt(1000, 5001) == 1040);
    CHECK(Splash::NextDrawAt(1000, 10000) == 1040);
    CHECK(Splash::NextDrawAt(1000, 100000) == 1400);
    CHECK(Splash::NextDrawAt(0, std::numeric_limits<uint64_t>::max()) >
          Splash::NextDrawAt(0, 100000));
    CHECK(Splash::NextDrawAt(std::numeric_limits<uint64_t>::max() - 1000000, 3000) ==
          std::numeric_limits<uint64_t>::max() - 1000000 + 20);
}

TEST_CASE("splash player: the transition table is whole", "[splash][player]")
{
    enum Setup
    {
        InOff,
        InPrepared,
        InFile,
        InPlaying,
        InHolding,
        Setups
    };
    enum Event
    {
        EvPrepare,
        EvStart,
        EvStage,
        EvText,
        EvOwner,
        EvGone,
        EvFailed,
        EvSwitched,
        EvAdvance,
        EvLate,
        EvEnded,
        Events
    };
    // The phase after each event in each starting phase (design 1.5): Prepare only from Off; Start
    // only from Prepared and the first Advance after it starts the clock; Playing turns to
    // Holding when 2300 ms have passed; Ended always leads to Off; the rest change no phase.
    constexpr Phase P = Phase::Prepared;
    constexpr Phase Pl = Phase::Playing;
    constexpr Phase H = Phase::Holding;
    constexpr Phase O = Phase::Off;
    constexpr Phase Expected[Setups][Events] = {
        {P, O, O, O, O, O, O, O, O, O, O},   {P, P, P, P, P, P, P, P, P, P, O},
        {P, P, P, P, P, P, P, P, Pl, Pl, O}, {Pl, Pl, Pl, Pl, Pl, Pl, Pl, Pl, Pl, H, O},
        {H, H, H, H, H, H, H, H, H, H, O},
    };
    constexpr uint64_t Now = 1000;
    const uint64_t Times[Setups] = {0, 0, 0, Now, Now + HoldAt};
    for (int setup = 0; setup < Setups; ++setup)
    {
        for (int event = 0; event < Events; ++event)
        {
            Player player;
            const uint64_t now = Times[setup];
            if (setup >= InPrepared)
            {
                player.Prepare();
            }
            if (setup >= InFile)
            {
                REQUIRE(player.Start(Track));
            }
            if (setup >= InPlaying)
            {
                player.Advance(Now);
            }
            if (setup == InHolding)
            {
                player.Advance(Now + HoldAt);
            }
            REQUIRE(player.GetPhase() == (setup == InOff                           ? Phase::Off
                                          : setup == InPrepared || setup == InFile ? Phase::Prepared
                                          : setup == InPlaying                     ? Phase::Playing
                                                               : Phase::Holding));
            bool started = false;
            switch (event)
            {
            case EvPrepare:
                player.Prepare();
                break;
            case EvStart:
                started = player.Start(Track);
                break;
            case EvStage:
                player.StageReached(Stage::Disk, now);
                break;
            case EvText:
                player.TextWanted(now);
                break;
            case EvOwner:
                player.OwnerArrived(now);
                break;
            case EvGone:
                player.OwnerGone(now);
                break;
            case EvFailed:
                player.Failed();
                break;
            case EvSwitched:
                player.Switched();
                break;
            case EvAdvance:
                player.Advance(now);
                break;
            case EvLate:
                player.Advance(now + 5000);
                break;
            default:
                player.Ended();
                break;
            }
            INFO("setup " << setup << " event " << event);
            CHECK(player.GetPhase() == Expected[setup][event]);
            // Start is accepted only by a Prepared player with no file yet.
            CHECK(started == (setup == InPrepared && event == EvStart));
            // Failed and Switched end a player that is on, at the next Advance, whatever phase.
            if (event == EvFailed || event == EvSwitched)
            {
                const Splash::Tick tick = player.Advance(now);
                CHECK(tick.end == (setup == InOff      ? End::None
                                   : event == EvFailed ? End::Failure
                                                       : End::Switch));
            }
        }
    }
}

TEST_CASE("splash player: every end from every phase, once", "[splash][player]")
{
    // Failure and Switch at once, from Prepared with and without a file, Playing and Holding.
    for (const End want : {End::Failure, End::Switch})
    {
        for (int phase = 0; phase < 4; ++phase)
        {
            Player player;
            player.Prepare();
            if (phase >= 1)
            {
                REQUIRE(player.Start(Track));
            }
            if (phase >= 2)
            {
                player.Advance(100);
            }
            if (phase >= 3)
            {
                player.Advance(100 + HoldAt);
            }
            want == End::Failure ? player.Failed() : player.Switched();
            INFO("phase " << phase);
            Splash::Tick tick = player.Advance(200 + HoldAt);
            CHECK(tick.end == want);
            // The same end again until it is carried out, and the first one wins.
            player.Switched();
            player.Failed();
            for (int again = 0; again < 3; ++again)
            {
                CHECK(player.Advance(200 + HoldAt).end == want);
            }
            CHECK(player.Pending() == want);
            player.Ended();
            CHECK(player.GetPhase() == Phase::Off);
            CHECK(player.Pending() == End::None);
            CHECK(player.Advance(300 + HoldAt).end == End::None);
            player.Ended();
            CHECK(player.GetPhase() == Phase::Off);
            player.Failed();
            CHECK(player.Advance(400 + HoldAt).end == End::None);
        }
    }
    // Failure wins over Switch when both are set before the next Advance.
    Player both = Started();
    both.Switched();
    both.Failed();
    CHECK(both.Advance(10).end == End::Failure);

    // Console, Owner and Stall only in Holding.
    for (const End want : {End::Console, End::Owner, End::Stall})
    {
        Player player = Started(100);
        if (want == End::Console)
        {
            player.TextWanted(100);
        }
        else if (want == End::Owner)
        {
            player.OwnerArrived(100);
        }
        for (uint64_t t = 100; t < 100 + HoldAt; t += 20)
        {
            CHECK(player.Advance(t).end == End::None);
            CHECK(player.GetPhase() == Phase::Playing);
        }
        const uint64_t at = want == End::Stall ? 100 + Stall : 100 + HoldAt;
        const Splash::Tick tick = player.Advance(at);
        CHECK(tick.end == want);
        CHECK(player.GetPhase() == Phase::Holding);
        CHECK(Splash::EndName(want) != nullptr);
    }
}

TEST_CASE("splash player: the animation's length is 2300 ms and the sample is 20 ms",
          "[splash][player]")
{
    Player player = Started(5000);
    CHECK(player.Advance(5000).state.sample == 0);
    CHECK(player.Advance(5019).state.sample == 0);
    CHECK(player.Advance(5020).state.sample == 1);
    CHECK(player.Advance(5000 + 2279).state.sample == 113);
    CHECK(player.Advance(5000 + 2280).state.sample == 114);
    CHECK(player.GetPhase() == Phase::Playing);
    CHECK(player.Advance(5000 + 2299).state.sample == 114);
    CHECK(player.GetPhase() == Phase::Playing);
    CHECK(player.Advance(5000 + 2300).state.sample == 115);
    CHECK(player.GetPhase() == Phase::Holding);
    CHECK(player.Advance(5000 + 99999).state.sample == 115);
}

TEST_CASE("splash player: time decides the sample, not the number of calls", "[splash][player]")
{
    // I8: the same instant gives the same state however often and in whatever company it is asked.
    Player once = Started(1000);
    Player often = Started(1000);
    Player sparse = Started(1000);
    uint32_t calls_sample = 0;
    for (int call = 0; call < 5000; ++call)
    {
        calls_sample = often.Advance(1500).state.sample;
        CHECK(calls_sample == 25);
    }
    CHECK(once.Advance(1500).state.sample == 25);
    // Ticks skipped: one call at 1999, one at 2300 + 1000, and the states are those of the time.
    CHECK(sparse.Advance(1999).state.sample == 49);
    CHECK(sparse.Advance(1999).state.sample == 49);
    CHECK(sparse.Advance(1000 + HoldAt + 1000).state.sample == 115);
    // Every sample passed through one at a time and with gaps ends in the same state.
    Player steady = Started(0);
    Player jumpy = Started(0);
    for (uint64_t t = 0; t <= 1234; t += 10)
    {
        steady.Advance(t);
    }
    CHECK(steady.Advance(1234).state == jumpy.Advance(1234).state);

    // A time before an earlier one counts as that one.
    Player back = Started(1000);
    CHECK(back.Advance(2000).state.sample == 50);
    CHECK(back.Advance(1500).state.sample == 50);
    CHECK(back.Advance(0).state.sample == 50);
    CHECK(back.Advance(2020).state.sample == 51);
    // Hours at once, and the largest times, with no overflow.
    Player hours = Started(1000);
    CHECK(hours.Advance(1000 + 5ULL * 3600 * 1000).state.sample == 115);
    Player edge = Started(std::numeric_limits<uint64_t>::max() - 100);
    CHECK(edge.Advance(std::numeric_limits<uint64_t>::max() - 80).state.sample == 1);
    CHECK(edge.Advance(std::numeric_limits<uint64_t>::max()).state.sample == 5);
    CHECK(edge.Advance(0).state.sample == 5);
    Player late = Started(0);
    late.StageReached(Stage::Disk, std::numeric_limits<uint64_t>::max());
    CHECK(late.Advance(5).state.sample == 115);
}

TEST_CASE("splash player: before the file, the first picture", "[splash][player]")
{
    Player player;
    player.Prepare();
    Splash::Tick tick = player.Advance(500);
    CHECK(tick.state.sample == 0);
    CHECK(tick.state.bar == 0);
    CHECK(tick.state.stage == Stage::Processors);
    CHECK(tick.end == End::None);
    CHECK(player.GetPhase() == Phase::Prepared);
    // No clock without a file: any time later is still sample 0.
    CHECK(player.Advance(500000).state.sample == 0);
    // Time 0 is the first Advance after Start.
    REQUIRE(player.Start(Track));
    CHECK(player.GetPhase() == Phase::Prepared);
    CHECK(player.Advance(700000).state.sample == 0);
    CHECK(player.GetPhase() == Phase::Playing);
    CHECK(player.Advance(700020).state.sample == 1);
    // Start twice, or after the clock, is refused.
    CHECK(!player.Start(Track));
}

TEST_CASE("splash player: events that arrive before Start take effect at time 0",
          "[splash][player]")
{
    Player player;
    player.Prepare();
    player.StageReached(Stage::Services, 5);
    player.TextWanted(7);
    player.OwnerArrived(9);
    player.StageReached(Stage::Disk, 11);
    REQUIRE(player.Start(Track));
    Splash::Tick tick = player.Advance(100);
    CHECK(tick.state.stage == Stage::Desktop);
    CHECK(tick.state.bar == 0);
    // The bar goes to 100% from 0 as time 0 begins.
    CHECK(player.Advance(100 + 130).state.bar == 110);
    CHECK(player.Advance(100 + 260).state.bar == Full);
    CHECK(player.Advance(100 + HoldAt - 1).end == End::None);
    // Both the owner and the text were wanted: the owner's end.
    CHECK(player.Advance(100 + HoldAt).end == End::Owner);

    // The stall counts from time 0, not from the early events.
    Player quiet;
    quiet.Prepare();
    quiet.StageReached(Stage::Disk, 1);
    REQUIRE(quiet.Start(Track));
    quiet.Advance(10000);
    CHECK(quiet.Advance(10000 + Stall - 1).end == End::None);
    CHECK(quiet.Advance(10000 + Stall).end == End::Stall);
}

TEST_CASE("splash player: the console or the owner ends it in Holding with the bar full",
          "[splash][player]")
{
    // Text at 100 ms: nothing before Holding, then the end at exactly 2300 ms.
    Player text = Started(0);
    text.TextWanted(100);
    CHECK(text.Advance(2299).end == End::None);
    CHECK(text.Advance(2299).state.sample == 114);
    CHECK(text.Advance(2300).end == End::Console);
    CHECK(text.Advance(2300).state.bar == Full);

    // Text at 2300 ms with the bar at 26: the bar takes 260 ms from there, and the end waits.
    Player late = Started(0);
    late.Advance(2300);
    late.TextWanted(2300);
    CHECK(late.Advance(2300).state.bar == 26);
    CHECK(late.Advance(2559).state.bar == 219);
    CHECK(late.Advance(2559).end == End::None);
    CHECK(late.Advance(2560).state.bar == Full);
    CHECK(late.Advance(2560).end == End::Console);

    // The bar goes to 100% as soon as either is known, with no end before Holding.
    Player early = Started(0);
    early.StageReached(Stage::Disk, 50);
    early.OwnerArrived(100);
    CHECK(early.Advance(100).state.stage == Stage::Desktop);
    CHECK(early.Advance(100 + 260).state.bar == Full);
    CHECK(early.Advance(2000).end == End::None);
    CHECK(early.Advance(2300).end == End::Owner);
}

TEST_CASE("splash player: an owner is ended for before the text, in either order",
          "[splash][player]")
{
    for (int order = 0; order < 2; ++order)
    {
        Player player = Started(0);
        if (order == 0)
        {
            player.OwnerArrived(10);
            player.TextWanted(20);
        }
        else
        {
            player.TextWanted(10);
            player.OwnerArrived(20);
        }
        INFO("order " << order);
        CHECK(player.Advance(HoldAt + 100).end == End::Owner);
    }
    // An owner that has gone leaves the picture as it was, and the text then decides.
    Player gone = Started(0);
    gone.OwnerArrived(10);
    gone.OwnerGone(500);
    gone.TextWanted(600);
    const Splash::Tick tick = gone.Advance(HoldAt + 100);
    CHECK(tick.end == End::Console);
    CHECK(tick.state.stage == Stage::Desktop);
    CHECK(tick.state.bar == Full);

    // An owner that went and no text: nothing ends it but the stall, 15 s after it went.
    Player only = Started(0);
    only.OwnerArrived(10);
    only.OwnerGone(4000);
    CHECK(only.Advance(HoldAt + 5000).end == End::None);
    CHECK(only.Advance(4000 + Stall - 1).end == End::None);
    CHECK(only.Advance(4000 + Stall).end == End::Stall);
    // Text set stays set after the owner has gone and come back.
    Player again = Started(0);
    again.TextWanted(1);
    again.OwnerArrived(2);
    again.OwnerGone(3);
    CHECK(again.Advance(HoldAt + 1).end == End::Console);
}

TEST_CASE("splash player: the stall is 15 s after the last new event", "[splash][player]")
{
    Player player = Started(1000);
    player.Advance(1000 + HoldAt);
    // A new stage restarts it; one that is not ahead does not.
    player.StageReached(Stage::Disk, 1000 + 10000);
    player.StageReached(Stage::Processors, 1000 + 14000);
    player.StageReached(Stage::Disk, 1000 + 14500);
    CHECK(player.Advance(1000 + 10000 + Stall - 1).end == End::None);
    CHECK(player.Advance(1000 + 10000 + Stall).end == End::Stall);

    // The first text or owner event restarts it, a repeat does not, and an owner leaving does.
    Player events = Started(0);
    events.OwnerArrived(5000);
    events.OwnerArrived(11000);
    events.OwnerGone(12000);
    events.OwnerGone(13000);
    CHECK(events.Advance(12000 + Stall - 1).end == End::None);
    CHECK(events.Advance(12000 + Stall).end == End::Stall);

    // A late event, many hours on, restarts nothing earlier than itself.
    Player hours = Started(0);
    CHECK(hours.Advance(20ULL * 3600 * 1000).end == End::Stall);
}

TEST_CASE("splash player: a stage change in mid-transition starts from the width it has",
          "[splash][player]")
{
    Player player = Started(0);
    CHECK(player.Advance(130).state.bar == 13);
    player.StageReached(Stage::Disk, 130);
    CHECK(player.Advance(130).state.bar == 13);
    CHECK(player.Advance(130 + 129).state.bar == 48);
    CHECK(player.Advance(130 + 130).state.bar == 49);
    CHECK(player.Advance(130 + 260).state.bar == 84);
    // And again before it has arrived: the bar never goes back.
    player.StageReached(Stage::Services, 130 + 300);
    CHECK(player.Advance(130 + 300).state.bar == 84);
    CHECK(player.Advance(130 + 300 + 260).state.bar == 141);
    // A one-pixel track holds the same rules.
    Player thin = Started(0, 1);
    thin.StageReached(Stage::Services, 0);
    CHECK(thin.Advance(0).state.bar == 0);
    CHECK(thin.Advance(260).state.bar == 1);
    // A zero-width track is full from the start and ends as soon as Holding allows.
    Player none = Started(0, 0);
    none.TextWanted(0);
    CHECK(none.Advance(HoldAt).end == End::Console);
}

TEST_CASE("splash player: stages only go forward", "[splash][player]")
{
    Player player = Started(0);
    player.StageReached(Stage::Services, 10);
    CHECK(player.Advance(10).state.stage == Stage::Services);
    player.StageReached(Stage::Disk, 20);
    player.StageReached(Stage::Services, 30);
    player.StageReached(Stage::Processors, 40);
    CHECK(player.Advance(50).state.stage == Stage::Services);
    player.StageReached(Stage::Desktop, 60);
    CHECK(player.Advance(60).state.stage == Stage::Desktop);
    player.StageReached(Stage::Services, 70);
    CHECK(player.Advance(70).state.stage == Stage::Desktop);
    // An owner sets the last stage.
    Player owner = Started(0);
    owner.OwnerArrived(10);
    CHECK(owner.Advance(10).state.stage == Stage::Desktop);
}

TEST_CASE("splash player: any run of events keeps its promises", "[splash][player][property]")
{
    // 3000 random runs of events and calls with times that jump, stand still and go back: the
    // sample is the function of time (I8), stage and bar never fall, the bar stays in the track,
    // an end holds, and Console, Owner and Stall come only in Holding (Console and Owner with the
    // bar full). Events carry the latest time seen, so only the calls to Advance move the clock.
    uint64_t state = 0x5EED5EEDULL;
    auto next = [&](uint32_t limit)
    {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<uint32_t>((state >> 33) % limit);
    };
    for (int run = 0; run < 3000; ++run)
    {
        Player player;
        player.Prepare();
        const uint32_t track = next(4) == 0 ? next(300) : Track;
        const bool with_file = next(8) != 0;
        if (with_file)
        {
            REQUIRE(player.Start(track));
        }
        uint64_t now = next(50000);
        bool clock = false;
        uint64_t start = 0;
        uint64_t seen = 0;
        uint32_t last_bar = 0;
        Stage last_stage = Stage::Processors;
        End ended = End::None;
        for (int step = 0; step < 40; ++step)
        {
            uint64_t t = now;
            switch (next(4))
            {
            case 1:
                t = now + next(30);
                break;
            case 2:
                t = now + next(3000);
                break;
            case 3:
                t = next(2) != 0 ? now - std::min<uint64_t>(now, next(500)) : now + 20000;
                break;
            default:
                break;
            }
            const uint64_t event_time = clock ? seen : t;
            switch (next(9))
            {
            case 0:
                player.StageReached(static_cast<Stage>(next(4)), event_time);
                break;
            case 1:
                player.TextWanted(event_time);
                break;
            case 2:
                player.OwnerArrived(event_time);
                break;
            case 3:
                player.OwnerGone(event_time);
                break;
            case 4:
                if (next(40) == 0)
                {
                    player.Failed();
                }
                break;
            default:
                break;
            }
            const Splash::Tick tick = player.Advance(t);
            if (with_file && !clock)
            {
                clock = true;
                start = t;
                seen = t;
            }
            else if (clock)
            {
                seen = std::max(seen, t);
            }
            now = std::max(now, t);
            const uint64_t elapsed = clock ? (seen - start) / 20 : 0;
            REQUIRE(tick.state.sample == std::min<uint64_t>(elapsed, 115));
            if (ended == End::None)
            {
                ended = tick.end;
            }
            REQUIRE(tick.end == ended);
            REQUIRE(static_cast<uint8_t>(tick.state.stage) >= static_cast<uint8_t>(last_stage));
            REQUIRE(tick.state.bar >= last_bar);
            REQUIRE(tick.state.bar <= (clock ? track : 0));
            last_bar = tick.state.bar;
            last_stage = tick.state.stage;
            if (tick.end == End::Console || tick.end == End::Owner || tick.end == End::Stall)
            {
                REQUIRE(player.GetPhase() == Phase::Holding);
            }
            if (tick.end == End::Console || tick.end == End::Owner)
            {
                REQUIRE(tick.state.bar == track);
            }
        }
    }
}

TEST_CASE("splash player: a shortened stall ends the hold sooner and only then", "[splash][player]")
{
    Player player;
    player.Prepare();
    player.SetStallMs(3000);
    REQUIRE(player.Start(Track));
    REQUIRE(player.Advance(0).end == End::None);
    player.StageReached(Stage::Disk, 500);
    CHECK(player.Advance(HoldAt).end == End::None);
    CHECK(player.Advance(500 + 3000 - 1).end == End::None);
    CHECK(player.Advance(500 + 3000).end == End::Stall);
}

TEST_CASE("splash player: a held owner end is not latched and the stall still comes",
          "[splash][player]")
{
    Player held = Started(0);
    held.HoldOwnerEnd(true);
    held.OwnerArrived(10);
    CHECK(held.Advance(HoldAt + 100).end == End::None);
    CHECK(held.Advance(HoldAt + 5000).end == End::None);
    held.OwnerGone(8000);
    CHECK(held.Advance(8000 + Stall - 1).end == End::None);
    CHECK(held.Advance(8000 + Stall).end == End::Stall);

    Player open = Started(0);
    open.HoldOwnerEnd(true);
    open.OwnerArrived(10);
    CHECK(open.Advance(HoldAt + 100).end == End::None);
    open.HoldOwnerEnd(false);
    CHECK(open.Advance(HoldAt + 200).end == End::Owner);

    Player free = Started(0);
    free.OwnerArrived(10);
    CHECK(free.Advance(HoldAt + 100).end == End::Owner);
}
