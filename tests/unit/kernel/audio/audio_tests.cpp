#include <catch2/catch_test_macros.hpp>

#include "kernel/audio/engine.h"
#include "kernel/audio/mixer.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

using namespace FeatherOS::Audio;

namespace
{

std::vector<uint8_t> Frames(int16_t left, int16_t right, uint32_t frames)
{
    std::vector<uint8_t> bytes;
    for (uint32_t frame = 0; frame < frames; ++frame)
    {
        for (int16_t value : {left, right})
        {
            const auto raw = static_cast<uint16_t>(value);
            bytes.push_back(static_cast<uint8_t>(raw));
            bytes.push_back(static_cast<uint8_t>(raw >> 8));
        }
    }
    return bytes;
}

std::vector<int16_t> Mix(Mixer& mixer)
{
    std::vector<int16_t> out(PeriodSamples);
    mixer.MixPeriod(out.data());
    return out;
}

class FakeBackend final : public Backend
{
public:
    bool Start() override
    {
        ++starts;
        started = true;
        return start_result;
    }
    void Stop() override
    {
        ++stops;
        started = false;
        pending = 0;
    }
    bool Submit(const int16_t* samples) override
    {
        periods.emplace_back(samples, samples + PeriodSamples);
        ++pending;
        return true;
    }
    uint32_t Reclaim() override
    {
        const uint32_t done = finish < pending ? finish : pending;
        pending -= done;
        finish = 0;
        return done;
    }

    std::vector<std::vector<int16_t>> periods;
    uint32_t pending = 0;
    uint32_t finish = 0;
    int starts = 0;
    int stops = 0;
    bool started = false;
    bool start_result = true;
};

} // namespace

TEST_CASE("audio mixer: one stream passes through at full volume", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t stream = mixer->Open();
    REQUIRE(stream >= 0);
    const auto data = Frames(1000, -1000, PeriodFrames);
    REQUIRE(mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size())) == PeriodBytes);
    const auto out = Mix(*mixer);
    CHECK(out[0] == 1000);
    CHECK(out[1] == -1000);
    CHECK(out[PeriodSamples - 1] == -1000);
    CHECK(mixer->Queued(stream) == 0);
}

TEST_CASE("audio mixer: stream and master volume scale linearly, mute silences", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t stream = mixer->Open();
    const auto data = Frames(10000, -10000, PeriodFrames);
    REQUIRE(mixer->SetStreamVolume(stream, 50));
    mixer->Write(stream, data.data(), PeriodBytes);
    CHECK(Mix(*mixer)[0] == 5000);
    mixer->SetMaster(50);
    mixer->Write(stream, data.data(), PeriodBytes);
    CHECK(Mix(*mixer)[1] == -2500);
    mixer->SetMuted(true);
    mixer->Write(stream, data.data(), PeriodBytes);
    CHECK(Mix(*mixer)[0] == 0);
    CHECK_FALSE(mixer->SetStreamVolume(stream, MaxVolume + 1));
    mixer->SetMaster(1000);
    CHECK(mixer->Master() == MaxVolume);
}

TEST_CASE("audio mixer: the sum saturates instead of wrapping", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t first = mixer->Open();
    const int32_t second = mixer->Open();
    const auto data = Frames(30000, -30000, PeriodFrames);
    mixer->Write(first, data.data(), PeriodBytes);
    mixer->Write(second, data.data(), PeriodBytes);
    const auto out = Mix(*mixer);
    CHECK(out[0] == INT16_MAX);
    CHECK(out[1] == INT16_MIN);
}

TEST_CASE("audio mixer: only whole frames, the ring bounds and all slots", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    int32_t streams[MaxStreams];
    for (int32_t& stream : streams)
    {
        stream = mixer->Open();
        REQUIRE(stream >= 0);
    }
    CHECK(mixer->Open() == -1);
    const auto data = Frames(1, 2, StreamRingBytes / FrameBytes + 10);
    CHECK(mixer->Write(streams[0], data.data(), 7) == 4);
    CHECK(mixer->Write(streams[0], data.data(), static_cast<uint32_t>(data.size())) ==
          StreamRingBytes - 4);
    CHECK(mixer->Free(streams[0]) == 0);
    CHECK(mixer->Write(streams[0], data.data(), 4) == 0);
    CHECK(mixer->Write(-1, data.data(), 4) == 0);
    CHECK(mixer->Write(static_cast<int32_t>(MaxStreams), data.data(), 4) == 0);
    mixer->Close(streams[3]);
    CHECK(mixer->Write(streams[3], data.data(), 4) == 0);
    CHECK(mixer->Open() == streams[3]);
}

TEST_CASE("audio mixer: the ring wraps and keeps sample order", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t stream = mixer->Open();
    for (int round = 0; round < 20; ++round)
    {
        const auto value = static_cast<int16_t>(round * 100 + 1);
        const auto data = Frames(value, static_cast<int16_t>(-value), PeriodFrames);
        REQUIRE(mixer->Write(stream, data.data(), PeriodBytes) == PeriodBytes);
        const auto out = Mix(*mixer);
        CHECK(out[0] == value);
        CHECK(out[PeriodSamples - 1] == -value);
    }
}

TEST_CASE("audio mixer: underruns count once per gap, not after a drain", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t stream = mixer->Open();
    Mix(*mixer);
    CHECK(mixer->Underruns(stream) == 0);
    const auto data = Frames(5, 5, PeriodFrames / 2);
    mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size()));
    Mix(*mixer);
    Mix(*mixer);
    CHECK(mixer->Underruns(stream) == 1);
    mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size()));
    mixer->BeginDrain(stream);
    Mix(*mixer);
    CHECK(mixer->Underruns(stream) == 1);
    CHECK(mixer->TotalUnderruns() == 1);
}

TEST_CASE("audio engine: starts on data, keeps four periods, stops when played out", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    FakeBackend backend;
    Engine engine(*mixer, backend);
    engine.Pump();
    CHECK(backend.starts == 0);
    const int32_t stream = mixer->Open();
    const auto data = Frames(7, 7, PeriodFrames * 6);
    REQUIRE(mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size())) ==
            6 * PeriodBytes);
    mixer->BeginDrain(stream);
    engine.Pump();
    CHECK(backend.starts == 1);
    CHECK(engine.InFlight() == PeriodCount);
    CHECK(backend.periods.size() == PeriodCount);
    engine.Pump();
    CHECK(backend.periods.size() == PeriodCount);
    backend.finish = 3;
    engine.Pump();
    CHECK(backend.periods.size() == 6);
    CHECK(engine.InFlight() == 3);
    backend.finish = 3;
    engine.Pump();
    CHECK_FALSE(engine.Running());
    CHECK(backend.stops == 1);
    CHECK(backend.periods[5][0] == 7);
    CHECK(mixer->Underruns(stream) == 0);
}

TEST_CASE("audio engine: a failed start stops, shutdown stops for good", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    FakeBackend backend;
    backend.start_result = false;
    Engine engine(*mixer, backend);
    const int32_t stream = mixer->Open();
    const auto data = Frames(1, 1, PeriodFrames * 2);
    mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size()));
    engine.Pump();
    CHECK_FALSE(engine.Running());
    CHECK(backend.stops == 1);
    CHECK(engine.InFlight() == 0);
    backend.start_result = true;
    mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size()));
    engine.Pump();
    REQUIRE(engine.Running());
    engine.Shutdown();
    CHECK(backend.stops == 2);
    CHECK_FALSE(backend.started);
    mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size()));
    engine.Pump();
    CHECK(backend.starts == 2);
}

TEST_CASE("audio mixer: writers and the mixing task run concurrently",
          "[audio][concurrency]")
{
    auto mixer = std::make_unique<Mixer>();
    constexpr uint32_t Writers = 4;
    constexpr uint32_t BytesEach = 64 * PeriodBytes;
    std::atomic<uint32_t> finished = 0;
    std::vector<std::thread> threads;
    for (uint32_t writer = 0; writer < Writers; ++writer)
    {
        threads.emplace_back(
            [&mixer, &finished]
            {
                const int32_t stream = mixer->Open();
                const auto data = Frames(1, 1, PeriodFrames);
                uint32_t sent = 0;
                while (sent < BytesEach)
                {
                    sent += mixer->Write(stream, data.data(), PeriodBytes);
                    std::this_thread::yield();
                }
                mixer->BeginDrain(stream);
                while (mixer->Queued(stream) != 0)
                {
                    std::this_thread::yield();
                }
                mixer->Close(stream);
                ++finished;
            });
    }
    std::vector<int16_t> out(PeriodSamples);
    while (finished.load() < Writers)
    {
        mixer->MixPeriod(out.data());
        CHECK(out[0] >= 0);
        CHECK(out[0] <= static_cast<int16_t>(Writers));
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    CHECK_FALSE(mixer->HasQueued());
}

TEST_CASE("audio mixer: a closing stream plays out, then frees its slot", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t stream = mixer->Open();
    const auto data = Frames(9, 9, PeriodFrames + PeriodFrames / 2);
    mixer->Write(stream, data.data(), static_cast<uint32_t>(data.size()));
    mixer->CloseWhenDrained(stream);
    CHECK(mixer->Write(stream, data.data(), FrameBytes) == 0);
    CHECK(mixer->Free(stream) == 0);
    CHECK(Mix(*mixer)[0] == 9);
    CHECK(mixer->Queued(stream) == PeriodBytes / 2);
    const auto tail = Mix(*mixer);
    CHECK(tail[0] == 9);
    CHECK(tail[PeriodSamples - 1] == 0);
    CHECK(mixer->Queued(stream) == 0);
    CHECK(mixer->Underruns(stream) == 0);
    CHECK(mixer->Open() == stream);
    const int32_t empty = mixer->Open();
    mixer->CloseWhenDrained(empty);
    CHECK(mixer->Open() == empty);
}

TEST_CASE("audio engine: waits for whole periods while the device has enough", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    FakeBackend backend;
    Engine engine(*mixer, backend);
    const int32_t stream = mixer->Open();
    const auto data = Frames(3, 3, PeriodFrames * 3);
    mixer->Write(stream, data.data(), 2 * PeriodBytes + 1024);
    engine.Pump();
    CHECK(backend.periods.size() == 2);
    mixer->Write(stream, data.data(), PeriodBytes - 1024);
    engine.Pump();
    CHECK(backend.periods.size() == 3);
    backend.finish = 2;
    mixer->Write(stream, data.data(), 1024);
    engine.Pump();
    CHECK(backend.periods.size() == 3);
    CHECK(mixer->Underruns(stream) == 0);
    backend.finish = 1;
    engine.Pump();
    CHECK(backend.periods.size() == 4);
    CHECK(mixer->Underruns(stream) == 1);
}

TEST_CASE("audio mixer: one write that crosses the ring's end keeps its frames", "[audio]")
{
    auto mixer = std::make_unique<Mixer>();
    const int32_t stream = mixer->Open();
    const auto filler = Frames(1, 1, PeriodFrames * 5);
    REQUIRE(mixer->Write(stream, filler.data(), 5 * PeriodBytes) == 5 * PeriodBytes);
    for (int period = 0; period < 5; ++period)
    {
        Mix(*mixer);
    }
    std::vector<uint8_t> ramp;
    for (uint32_t frame = 0; frame < PeriodFrames * 5; ++frame)
    {
        const auto more = Frames(static_cast<int16_t>(frame), static_cast<int16_t>(-frame), 1);
        ramp.insert(ramp.end(), more.begin(), more.end());
    }
    REQUIRE(mixer->Write(stream, ramp.data(), 5 * PeriodBytes) == 5 * PeriodBytes);
    for (uint32_t period = 0; period < 5; ++period)
    {
        const auto out = Mix(*mixer);
        CHECK(out[0] == static_cast<int16_t>(period * PeriodFrames));
        CHECK(out[PeriodSamples - 1] == -static_cast<int16_t>(period * PeriodFrames + PeriodFrames - 1));
    }
}
