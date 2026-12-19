#include <catch2/catch_test_macros.hpp>

#include <limine.h>

#include "kernel/display/display.h"
#include "kernel/display/ramfb.h"
#include "kernel/firmware/fake_fw_cfg.h"
#include "kernel/firmware/fw_cfg.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/support/physical_memory.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Display;
using FeatherOS::Memory::PageSize;
using FeatherOS::Testing::FakeFwCfg;
using FeatherOS::Testing::PhysicalMemory;

// Every call from Open, in order, so the back buffer can be seen to come before SetMode.
struct Log
{
    std::vector<std::string> events;

    size_t IndexOf(const std::string& event) const
    {
        for (size_t index = 0; index < events.size(); ++index)
        {
            if (events[index] == event)
            {
                return index;
            }
        }
        return events.size();
    }

    bool Has(const std::string& event) const
    {
        return IndexOf(event) != events.size();
    }
};

class CountingFrames final : public FrameSource
{
public:
    CountingFrames(PhysicalMemory& memory, Log& log) : memory_(memory), log_(log)
    {
    }

    bool Allocate(uint64_t bytes, FeatherOS::Memory::Dma::Buffer* buffer) override
    {
        ++requests;
        log_.events.push_back("allocate");
        if (requests == fail_request || (fail_from != 0 && requests >= fail_from))
        {
            return false;
        }
        *buffer = memory_.Allocate(bytes);
        live_[buffer->physical] = bytes;
        sizes.push_back(bytes);
        return true;
    }

    void Free(const FeatherOS::Memory::Dma::Buffer& buffer) override
    {
        log_.events.push_back("free");
        REQUIRE(live_.erase(buffer.physical) == 1);
    }

    size_t Live() const
    {
        return live_.size();
    }

    uint32_t fail_request = 0;
    // Every request from the nth on fails; 0 for none.
    uint32_t fail_from = 0;
    uint32_t requests = 0;
    std::vector<uint64_t> sizes;

private:
    PhysicalMemory& memory_;
    Log& log_;
    std::map<uint64_t, uint64_t> live_;
};

class FakeBackend final : public Backend
{
public:
    explicit FakeBackend(Log& log) : log_(log)
    {
    }

    const char* Name() const override
    {
        return "fake";
    }

    uint64_t BackBufferBytes(Size size) const override
    {
        log_.events.push_back("bytes");
        ++bytes_calls;
        if (refuse_size)
        {
            return 0;
        }
        return static_cast<uint64_t>(size.width) * size.height * 4;
    }

    uint64_t MaxBackBufferBytes() const override
    {
        return max_bytes;
    }

    Refusal SetMode(Size size, Screen* screen) override
    {
        log_.events.push_back("set_mode");
        ++set_mode_calls;
        requested = size;
        if (refusal != Refusal::None)
        {
            return refusal;
        }
        *screen = {reinterpret_cast<uint8_t*>(0x5000), size.width, size.height, size.width * 4,
                   PixelFormat{4, 8, 16, 8, 8, 8, 0}};
        return Refusal::None;
    }

    bool refuse_size = false;
    uint64_t max_bytes = 0;
    Refusal refusal = Refusal::None;
    mutable uint32_t bytes_calls = 0;
    uint32_t set_mode_calls = 0;
    Size requested = {0, 0};

private:
    Log& log_;
};

constexpr Size NoSize = {0, 0};

Screen Firmware(uint32_t width = 1024, uint32_t height = 768)
{
    return {reinterpret_cast<uint8_t*>(0x9000), width, height, width * 4,
            PixelFormat{4, 8, 16, 8, 8, 8, 0}};
}

struct Rig
{
    PhysicalMemory memory;
    Log log;
    CountingFrames frames{memory, log};
    FakeBackend backend{log};
};

uint64_t Pages(uint64_t bytes)
{
    return (bytes + PageSize - 1) / PageSize * PageSize;
}

limine_framebuffer MakeFramebuffer(uint8_t* pixels, uint64_t width, uint64_t height,
                                   uint64_t pitch, uint16_t bits_per_pixel)
{
    limine_framebuffer framebuffer{};
    framebuffer.address = pixels;
    framebuffer.width = width;
    framebuffer.height = height;
    framebuffer.pitch = pitch;
    framebuffer.bpp = bits_per_pixel;
    framebuffer.memory_model = LIMINE_FRAMEBUFFER_RGB;
    framebuffer.red_mask_size = bits_per_pixel == 16 ? 5 : 8;
    framebuffer.red_mask_shift = bits_per_pixel == 16 ? 11 : 16;
    framebuffer.green_mask_size = bits_per_pixel == 16 ? 6 : 8;
    framebuffer.green_mask_shift = bits_per_pixel == 16 ? 5 : 8;
    framebuffer.blue_mask_size = bits_per_pixel == 16 ? 5 : 8;
    framebuffer.blue_mask_shift = 0;
    return framebuffer;
}

} // namespace

TEST_CASE("T6 display: WantsBackend is true only for a wanted size the firmware lacks", "[display]")
{
    const Screen firmware = Firmware();
    CHECK_FALSE(WantsBackend(&firmware, NoSize));
    CHECK_FALSE(WantsBackend(&firmware, {0, 768}));
    CHECK_FALSE(WantsBackend(&firmware, {1024, 0}));
    CHECK_FALSE(WantsBackend(&firmware, {1024, 768}));
    CHECK(WantsBackend(&firmware, {1920, 1080}));
    CHECK(WantsBackend(&firmware, {1024, 769}));
    CHECK(WantsBackend(&firmware, {768, 1024}));
    CHECK_FALSE(WantsBackend(nullptr, NoSize));
    CHECK(WantsBackend(nullptr, {1024, 768}));
}

TEST_CASE("T6 display: no size wanted keeps the firmware's screen and never asks the backend",
          "[display]")
{
    Rig rig;
    const Screen firmware = Firmware();
    const Setup setup = Open(&firmware, NoSize, &rig.backend, rig.frames);

    CHECK(setup.outcome == Outcome::Firmware);
    CHECK(setup.refusal == Refusal::None);
    CHECK(setup.screen.pixels == firmware.pixels);
    CHECK(setup.screen.width == 1024);
    CHECK(setup.screen.height == 768);
    CHECK(setup.screen.pitch == 4096);
    REQUIRE(setup.back_buffer != nullptr);
    CHECK(setup.capacity == Pages(4096ULL * 768));
    CHECK(rig.frames.Live() == 1);
    CHECK(rig.backend.bytes_calls == 0);
    CHECK(rig.backend.set_mode_calls == 0);
    CHECK(rig.log.events == std::vector<std::string>{"allocate"});
}

TEST_CASE("T6 display: a wanted size equal to the firmware's never asks the backend", "[display]")
{
    Rig rig;
    const Screen firmware = Firmware(1366, 768);
    const Setup setup = Open(&firmware, {1366, 768}, &rig.backend, rig.frames);

    CHECK(setup.outcome == Outcome::Firmware);
    CHECK(setup.refusal == Refusal::None);
    CHECK(setup.screen.width == 1366);
    CHECK(setup.capacity == Pages(5464ULL * 768));
    CHECK(rig.frames.Live() == 1);
    CHECK(rig.backend.bytes_calls == 0);
    CHECK(rig.backend.set_mode_calls == 0);
}

TEST_CASE("T6 display: nothing wanted and no firmware screen leaves serial only", "[display]")
{
    Rig rig;
    const Setup setup = Open(nullptr, NoSize, &rig.backend, rig.frames);

    CHECK(setup.outcome == Outcome::None);
    CHECK(setup.back_buffer == nullptr);
    CHECK(rig.frames.requests == 0);
    CHECK(rig.log.events.empty());
}

TEST_CASE("T6 display: the backend's screen needs its back buffer before SetMode", "[display]")
{
    Rig rig;
    const Screen firmware = Firmware();
    const Setup setup = Open(&firmware, {1920, 1080}, &rig.backend, rig.frames);

    CHECK(setup.outcome == Outcome::Backend);
    CHECK(setup.refusal == Refusal::None);
    CHECK(setup.screen.width == 1920);
    CHECK(setup.screen.height == 1080);
    CHECK(setup.screen.pixels == reinterpret_cast<uint8_t*>(0x5000));
    REQUIRE(setup.back_buffer != nullptr);
    CHECK(setup.capacity == Pages(1920ULL * 1080 * 4));
    CHECK(rig.frames.Live() == 1);
    CHECK(rig.backend.requested.width == 1920);
    CHECK(rig.log.events == std::vector<std::string>{"bytes", "allocate", "set_mode"});
    CHECK(rig.log.IndexOf("allocate") < rig.log.IndexOf("set_mode"));
    CHECK(rig.frames.sizes == std::vector<uint64_t>{1920ULL * 1080 * 4});
}

TEST_CASE("T6 display: the back buffer is sized for the backend's largest mode", "[display]")
{
    Rig rig;
    rig.backend.max_bytes = 1920ULL * 1080 * 4;
    const Screen firmware = Firmware(800, 600);
    const Setup setup = Open(&firmware, {1024, 768}, &rig.backend, rig.frames);

    CHECK(setup.outcome == Outcome::Backend);
    CHECK(setup.screen.width == 1024);
    CHECK(setup.capacity == Pages(1920ULL * 1080 * 4));
}

TEST_CASE("T6 display: a size the backend would refuse falls back without a SetMode", "[display]")
{
    Rig rig;
    rig.backend.refuse_size = true;
    const Screen firmware = Firmware(800, 600);
    const Setup setup = Open(&firmware, {16384, 16384}, &rig.backend, rig.frames);

    CHECK(setup.outcome == Outcome::Fallback);
    CHECK(setup.refusal == Refusal::Size);
    CHECK(setup.screen.pixels == firmware.pixels);
    CHECK(setup.screen.width == 800);
    CHECK(setup.capacity == Pages(3200ULL * 600));
    CHECK(rig.backend.set_mode_calls == 0);
    CHECK(rig.frames.Live() == 1);
    CHECK(rig.frames.sizes == std::vector<uint64_t>{3200ULL * 600});
}

TEST_CASE("T6 display: a refused SetMode frees the back buffer and keeps the firmware's screen",
          "[display]")
{
    for (const Refusal refusal : {Refusal::Size, Refusal::NoMemory, Refusal::Device})
    {
        Rig rig;
        rig.backend.refusal = refusal;
        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1920, 1080}, &rig.backend, rig.frames);

        CHECK(setup.outcome == Outcome::Fallback);
        CHECK(setup.refusal == refusal);
        CHECK(setup.screen.pixels == firmware.pixels);
        CHECK(setup.screen.width == 1024);
        CHECK(setup.capacity == Pages(4096ULL * 768));
        CHECK(rig.frames.Live() == 1);
        CHECK(rig.frames.sizes == std::vector<uint64_t>{1920ULL * 1080 * 4, 4096ULL * 768});
        CHECK(rig.log.events == std::vector<std::string>{"bytes", "allocate", "set_mode", "free",
                                                         "allocate"});
    }
}

TEST_CASE("T6 display: every allocation failing in turn ends on the firmware's screen or serial",
          "[display]")
{
    SECTION("the back buffer for the backend")
    {
        Rig rig;
        rig.frames.fail_request = 1;
        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1920, 1080}, &rig.backend, rig.frames);

        CHECK(setup.outcome == Outcome::Fallback);
        CHECK(setup.refusal == Refusal::NoMemory);
        CHECK(setup.screen.pixels == firmware.pixels);
        CHECK(rig.backend.set_mode_calls == 0);
        CHECK(rig.frames.Live() == 1);
    }
    SECTION("the firmware's back buffer after a refusal")
    {
        Rig rig;
        rig.backend.refusal = Refusal::Device;
        rig.frames.fail_request = 2;
        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1920, 1080}, &rig.backend, rig.frames);

        CHECK(setup.outcome == Outcome::None);
        CHECK(setup.refusal == Refusal::NoMemory);
        CHECK(setup.back_buffer == nullptr);
        CHECK(rig.frames.Live() == 0);
    }
    SECTION("both back buffers")
    {
        Rig rig;
        rig.frames.fail_from = 1;
        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1920, 1080}, &rig.backend, rig.frames);

        CHECK(setup.outcome == Outcome::None);
        CHECK(setup.refusal == Refusal::NoMemory);
        CHECK(rig.backend.set_mode_calls == 0);
        CHECK(rig.frames.Live() == 0);
    }
    SECTION("the firmware's back buffer when nothing is wanted")
    {
        Rig rig;
        rig.frames.fail_request = 1;
        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, NoSize, &rig.backend, rig.frames);

        CHECK(setup.outcome == Outcome::None);
        CHECK(setup.refusal == Refusal::NoMemory);
        CHECK(rig.frames.Live() == 0);
    }
}

TEST_CASE("T6 display: no backend gives the firmware's screen and the device refusal", "[display]")
{
    Rig rig;
    const Screen firmware = Firmware();
    const Setup setup = Open(&firmware, {1920, 1080}, nullptr, rig.frames);

    CHECK(setup.outcome == Outcome::Fallback);
    CHECK(setup.refusal == Refusal::Device);
    CHECK(setup.screen.pixels == firmware.pixels);
    CHECK(setup.capacity == Pages(4096ULL * 768));
    CHECK(rig.frames.Live() == 1);
}

TEST_CASE("T6 display: without a firmware screen the backend's is the only one", "[display]")
{
    SECTION("the backend works")
    {
        Rig rig;
        const Setup setup = Open(nullptr, {1920, 1080}, &rig.backend, rig.frames);
        CHECK(setup.outcome == Outcome::Backend);
        CHECK(setup.screen.width == 1920);
        CHECK(rig.frames.Live() == 1);
        CHECK(rig.log.IndexOf("allocate") < rig.log.IndexOf("set_mode"));
    }
    SECTION("the backend refuses")
    {
        Rig rig;
        rig.backend.refusal = Refusal::Device;
        const Setup setup = Open(nullptr, {1920, 1080}, &rig.backend, rig.frames);
        CHECK(setup.outcome == Outcome::None);
        CHECK(setup.refusal == Refusal::Device);
        CHECK(setup.back_buffer == nullptr);
        CHECK(rig.frames.Live() == 0);
    }
    SECTION("there is no backend")
    {
        Rig rig;
        const Setup setup = Open(nullptr, {1920, 1080}, nullptr, rig.frames);
        CHECK(setup.outcome == Outcome::None);
        CHECK(setup.refusal == Refusal::Device);
        CHECK(rig.frames.requests == 0);
    }
}

TEST_CASE("T6 display: Open with the real ramfb and a fake device", "[display]")
{
    using namespace FeatherOS::Firmware;
    const auto make = [](PhysicalMemory& memory, FakeFwCfg& device)
    {
        device.files.push_back({"etc/ramfb", 0x25, std::vector<uint8_t>(28, 0)});
        (void)memory;
    };

    SECTION("a mode the device takes: the back buffer, then the screen, then the staging page")
    {
        PhysicalMemory memory;
        Log log;
        CountingFrames frames(memory, log);
        FakeFwCfg device(memory);
        make(memory, device);
        FwCfg fw_cfg(device);
        FwCfgFile file{};
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        Ramfb ramfb(fw_cfg, file, frames);

        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1366, 768}, &ramfb, frames);
        CHECK(setup.outcome == Outcome::Backend);
        CHECK(setup.screen.width == 1366);
        CHECK(setup.screen.pitch == 5464);
        CHECK(setup.capacity == Pages(5464ULL * 768));
        REQUIRE(frames.sizes.size() == 3);
        CHECK(frames.sizes[0] == 5464ULL * 768);
        CHECK(frames.sizes[1] == 5464ULL * 768);
        CHECK(frames.sizes[2] == PageSize);
        CHECK(frames.Live() == 2);
        REQUIRE(device.dma.size() == 1);
    }
    SECTION("a size QEMU would ignore reaches neither the allocator nor the device")
    {
        PhysicalMemory memory;
        Log log;
        CountingFrames frames(memory, log);
        FakeFwCfg device(memory);
        make(memory, device);
        FwCfg fw_cfg(device);
        FwCfgFile file{};
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        Ramfb ramfb(fw_cfg, file, frames);

        const Screen firmware = Firmware(800, 600);
        const Setup setup = Open(&firmware, {16384, 16384}, &ramfb, frames);
        CHECK(setup.outcome == Outcome::Fallback);
        CHECK(setup.refusal == Refusal::Size);
        CHECK(setup.screen.width == 800);
        CHECK(frames.Live() == 1);
        CHECK(device.dma.empty());
    }
    SECTION("a device error leaves only the firmware's back buffer")
    {
        PhysicalMemory memory;
        Log log;
        CountingFrames frames(memory, log);
        FakeFwCfg device(memory);
        make(memory, device);
        device.dma_mode = FakeFwCfg::DmaMode::Error;
        FwCfg fw_cfg(device);
        FwCfgFile file{};
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        Ramfb ramfb(fw_cfg, file, frames);

        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1920, 1080}, &ramfb, frames);
        CHECK(setup.outcome == Outcome::Fallback);
        CHECK(setup.refusal == Refusal::Device);
        CHECK(setup.screen.pixels == firmware.pixels);
        CHECK(frames.Live() == 1);
    }
    SECTION("a transfer that never completes keeps the device's frames, not the back buffer")
    {
        PhysicalMemory memory;
        Log log;
        CountingFrames frames(memory, log);
        FakeFwCfg device(memory);
        make(memory, device);
        device.dma_mode = FakeFwCfg::DmaMode::Hang;
        FwCfg fw_cfg(device);
        FwCfgFile file{};
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        Ramfb ramfb(fw_cfg, file, frames);

        const Screen firmware = Firmware();
        const Setup setup = Open(&firmware, {1920, 1080}, &ramfb, frames);
        CHECK(setup.outcome == Outcome::Fallback);
        CHECK(setup.refusal == Refusal::Device);
        CHECK(frames.Live() == 3);
    }
}

TEST_CASE("T7 display: FromBootloader accepts and refuses what RequiredBytes did", "[display]")
{
    std::vector<uint8_t> pixels(4096);
    const auto accepted = [](limine_framebuffer descriptor)
    {
        Screen screen{};
        return FromBootloader(&descriptor, &screen);
    };

    Screen screen{};
    limine_framebuffer good = MakeFramebuffer(pixels.data(), 16, 16, 64, 32);
    REQUIRE(FromBootloader(&good, &screen));
    CHECK(screen.pixels == pixels.data());
    CHECK(screen.width == 16);
    CHECK(screen.height == 16);
    CHECK(screen.pitch == 64);
    CHECK(screen.format.bytes_per_pixel == 4);
    CHECK(screen.format.red_size == 8);
    CHECK(screen.format.red_shift == 16);
    CHECK(screen.format.green_shift == 8);
    CHECK(screen.format.blue_shift == 0);

    limine_framebuffer sixteen = MakeFramebuffer(pixels.data(), 16, 16, 32, 16);
    REQUIRE(FromBootloader(&sixteen, &screen));
    CHECK(screen.format.bytes_per_pixel == 2);
    CHECK(screen.format.red_size == 5);
    CHECK(screen.format.green_size == 6);
    limine_framebuffer packed = MakeFramebuffer(pixels.data(), 16, 16, 48, 24);
    REQUIRE(FromBootloader(&packed, &screen));
    CHECK(screen.format.bytes_per_pixel == 3);

    CHECK_FALSE(FromBootloader(nullptr, &screen));
    CHECK_FALSE(FromBootloader(&good, nullptr));
    CHECK_FALSE(accepted(MakeFramebuffer(nullptr, 16, 16, 64, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 0, 16, 64, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16, 0, 64, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16, 16, 63, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16, 16, 64, 8)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16385, 16, 70000, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16, 16385, 64, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16, 16, 0x1'0000'0000ULL, 32)));
    CHECK_FALSE(accepted(MakeFramebuffer(pixels.data(), 16384, 16384, 262144, 32)));
    CHECK(accepted(MakeFramebuffer(pixels.data(), 16384, 16384, 65536, 32)));
    CHECK(accepted(MakeFramebuffer(pixels.data(), 16384, 16383, 65536, 32)));

    limine_framebuffer indexed = MakeFramebuffer(pixels.data(), 16, 16, 64, 32);
    indexed.memory_model = 0;
    CHECK_FALSE(accepted(indexed));
    for (int field = 0; field < 3; ++field)
    {
        limine_framebuffer zero = MakeFramebuffer(pixels.data(), 16, 16, 64, 32);
        limine_framebuffer wide = zero;
        limine_framebuffer overrun = zero;
        uint8_t* zero_size[] = {&zero.red_mask_size, &zero.green_mask_size, &zero.blue_mask_size};
        uint8_t* wide_size[] = {&wide.red_mask_size, &wide.green_mask_size, &wide.blue_mask_size};
        uint8_t* shift[] = {&overrun.red_mask_shift, &overrun.green_mask_shift,
                            &overrun.blue_mask_shift};
        *zero_size[field] = 0;
        *wide_size[field] = 9;
        *shift[field] = 25;
        CHECK_FALSE(accepted(zero));
        CHECK_FALSE(accepted(wide));
        CHECK_FALSE(accepted(overrun));
    }
}
