#include <catch2/catch_test_macros.hpp>

#include "user/apps/tasks/sampler.h"

#include <string>
#include <vector>

using namespace FeatherOS::TasksApp;

namespace
{

std::string Name(uint64_t user)
{
    return std::to_string(user);
}

class FakeHost final : public SamplerHost
{
public:
    bool Read(Sample* sample) override
    {
        ++reads;
        sample->time_milliseconds = reads * 1000;
        sample->system.uptime_milliseconds = reads * 1000;
        sample->system.cpus = 1;
        sample->memory = {1000, 500};
        return !fail;
    }

    void After(uint32_t delay_ms) override
    {
        delays.push_back(delay_ms);
    }

    void RequestFrame() override
    {
        ++requests;
    }

    uint64_t reads = 0;
    uint64_t requests = 0;
    std::vector<uint32_t> delays;
    bool fail = false;
};

struct Rig
{
    FakeHost host;
    Model model{Name};
    Sampler sampler{host, model};
};

} // namespace

TEST_CASE("tasks sampler T25: the timer reads nothing, only the frame does (I21)", "[tasks]")
{
    Rig rig;
    rig.sampler.Elapsed();
    rig.sampler.Elapsed();
    rig.sampler.Elapsed();
    CHECK(rig.host.reads == 0);
    CHECK(rig.sampler.Reads() == 0);
    CHECK(rig.model.Rows().empty());
    CHECK(rig.host.requests == 3);

    CHECK(rig.sampler.Frame(5000));
    CHECK(rig.host.reads == 1);
    rig.sampler.Elapsed();
    CHECK(rig.host.reads == 1);
}

TEST_CASE("tasks sampler T25: at most one read a second however many frames come", "[tasks]")
{
    Rig rig;
    CHECK(rig.sampler.Frame(0));
    for (uint64_t now = 16; now < 1000; now += 16)
    {
        CHECK_FALSE(rig.sampler.Frame(now));
    }
    CHECK(rig.host.reads == 1);
    CHECK(rig.sampler.Frame(1000));
    CHECK(rig.host.reads == 2);
    CHECK_FALSE(rig.sampler.Frame(1999));
    CHECK(rig.sampler.Frame(2005));
    CHECK(rig.host.reads == 3);
    CHECK(rig.model.TotalRing().Size() == 3);
}

TEST_CASE("tasks sampler T25: one timer is armed after a frame and none while its frame is out",
          "[tasks]")
{
    Rig rig;
    CHECK_FALSE(rig.sampler.Armed());
    rig.sampler.Frame(0);
    CHECK(rig.sampler.Armed());
    REQUIRE(rig.host.delays.size() == 1);
    CHECK(rig.host.delays[0] == 1000);

    // More frames before the timer fires arm nothing more.
    rig.sampler.Frame(300);
    rig.sampler.Frame(600);
    CHECK(rig.host.delays.size() == 1);

    rig.sampler.Elapsed();
    CHECK_FALSE(rig.sampler.Armed());
    CHECK(rig.host.requests == 1);
    // No frame comes (the window is hidden): nothing is armed, read or asked again.
    CHECK(rig.host.delays.size() == 1);
    CHECK(rig.host.reads == 1);

    rig.sampler.Frame(60000);
    CHECK(rig.host.reads == 2);
    CHECK(rig.host.delays.size() == 2);
    CHECK(rig.host.delays[1] == 1000);
}

TEST_CASE("tasks sampler: the timer is set for the next full second after a frame", "[tasks]")
{
    Rig rig;
    rig.sampler.Frame(100);
    CHECK(rig.host.delays[0] == 1000);
    rig.sampler.Elapsed();
    rig.sampler.Frame(1100);
    CHECK(rig.host.delays[1] == 1000);
    rig.sampler.Elapsed();
    // A frame that comes early (damage from elsewhere) does not read and keeps the wait short.
    rig.sampler.Frame(1400);
    CHECK(rig.host.reads == 2);
    CHECK(rig.host.delays[2] == 700);
}

TEST_CASE("tasks sampler: a clock that went backwards reads at once, a failed read is not repeated",
          "[tasks]")
{
    Rig rig;
    rig.sampler.Frame(5000);
    CHECK(rig.sampler.Frame(100));
    CHECK(rig.host.reads == 2);

    rig.host.fail = true;
    CHECK_FALSE(rig.sampler.Frame(1100));
    CHECK_FALSE(rig.sampler.Frame(1200));
    CHECK(rig.host.reads == 3);
    CHECK(rig.model.TotalRing().Size() == 2);
}
