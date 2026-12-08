#include <catch2/catch_test_macros.hpp>

#include "kernel/display/ramfb.h"
#include "kernel/firmware/fw_cfg.h"
#include "kernel/firmware/fake_fw_cfg.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/support/physical_memory.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Display;
using namespace FeatherOS::Firmware;
using FeatherOS::Memory::PageSize;
using FeatherOS::Testing::FakeFwCfg;
using FeatherOS::Testing::PhysicalMemory;

// Frames that start out full of garbage, as a previous owner leaves them.
class CountingFrames final : public FrameSource
{
public:
    explicit CountingFrames(PhysicalMemory& memory) : memory_(memory)
    {
    }

    bool Allocate(uint64_t bytes, FeatherOS::Memory::Dma::Buffer* buffer) override
    {
        ++requests;
        if (requests == fail_request)
        {
            return false;
        }
        *buffer = memory_.Allocate(bytes);
        const uint64_t rounded = (bytes + PageSize - 1) / PageSize * PageSize;
        for (uint64_t index = 0; index < rounded; ++index)
        {
            buffer->address[index] = 0xA5;
        }
        live_[buffer->physical] = bytes;
        order.push_back(buffer->physical);
        return true;
    }

    void Free(const FeatherOS::Memory::Dma::Buffer& buffer) override
    {
        REQUIRE(live_.erase(buffer.physical) == 1);
        ++frees;
    }

    size_t Live() const
    {
        return live_.size();
    }

    bool IsLive(uint64_t physical) const
    {
        return live_.count(physical) != 0;
    }

    // The nth request fails, counting from 1; 0 for none.
    uint32_t fail_request = 0;
    uint32_t requests = 0;
    uint32_t frees = 0;
    // The physical addresses handed out, in order.
    std::vector<uint64_t> order;

private:
    PhysicalMemory& memory_;
    std::map<uint64_t, uint64_t> live_;
};

struct Rig
{
    PhysicalMemory memory;
    FakeFwCfg device{memory};
    FwCfg fw_cfg{device};
    CountingFrames frames{memory};
    FwCfgFile file = {};

    explicit Rig(bool probe = true)
    {
        device.files.push_back({"etc/ramfb", 0x25, std::vector<uint8_t>(28, 0)});
        if (probe)
        {
            REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
            REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        }
        else
        {
            file = {28, 0x25};
        }
    }
};

Screen Marker()
{
    return {reinterpret_cast<uint8_t*>(0x1234), 1, 2, 3, {4, 5, 6, 7, 8, 9, 10}};
}

bool SameScreen(const Screen& a, const Screen& b)
{
    return a.pixels == b.pixels && a.width == b.width && a.height == b.height &&
           a.pitch == b.pitch && a.format.bytes_per_pixel == b.format.bytes_per_pixel &&
           a.format.red_size == b.format.red_size && a.format.red_shift == b.format.red_shift &&
           a.format.green_size == b.format.green_size &&
           a.format.green_shift == b.format.green_shift &&
           a.format.blue_size == b.format.blue_size && a.format.blue_shift == b.format.blue_shift;
}

std::vector<uint8_t> ExpectedConfig(uint64_t address, uint32_t width, uint32_t height,
                                    uint32_t stride)
{
    std::vector<uint8_t> bytes;
    auto put = [&bytes](uint64_t value, int width_bytes)
    {
        for (int shift = (width_bytes - 1) * 8; shift >= 0; shift -= 8)
        {
            bytes.push_back(static_cast<uint8_t>(value >> shift));
        }
    };
    put(address, 8);
    put(0x34325258, 4);
    put(0, 4);
    put(width, 4);
    put(height, 4);
    put(stride, 4);
    return bytes;
}

} // namespace

TEST_CASE("T4 ramfb: 1920x1080 writes the pinned 28 bytes", "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    REQUIRE(ramfb.SetMode({1920, 1080}, &screen) == Refusal::None);

    REQUIRE(rig.device.dma.size() == 1);
    REQUIRE(rig.frames.order.size() == 2);
    const uint64_t pixels = rig.frames.order[0];
    const auto& payload = rig.device.dma[0].payload;
    const uint8_t pinned[28] = {
        static_cast<uint8_t>(pixels >> 56), static_cast<uint8_t>(pixels >> 48),
        static_cast<uint8_t>(pixels >> 40), static_cast<uint8_t>(pixels >> 32),
        static_cast<uint8_t>(pixels >> 24), static_cast<uint8_t>(pixels >> 16),
        static_cast<uint8_t>(pixels >> 8),  static_cast<uint8_t>(pixels),
        0x34, 0x32, 0x52, 0x58,  // XR24 as the big-endian number
        0x00, 0x00, 0x00, 0x00,  // flags
        0x00, 0x00, 0x07, 0x80,  // 1920
        0x00, 0x00, 0x04, 0x38,  // 1080
        0x00, 0x00, 0x1E, 0x00,  // 7680
    };
    REQUIRE(payload.size() == 28);
    for (int index = 0; index < 28; ++index)
    {
        INFO("byte " << index);
        CHECK(payload[index] == pinned[index]);
    }
    CHECK(payload == ExpectedConfig(pixels, 1920, 1080, 7680));
}

TEST_CASE("T4 ramfb: 1366x768 writes the pinned 28 bytes", "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    REQUIRE(ramfb.SetMode({1366, 768}, &screen) == Refusal::None);

    REQUIRE(rig.device.dma.size() == 1);
    const uint64_t pixels = rig.frames.order[0];
    const auto& payload = rig.device.dma[0].payload;
    // Width 0x556, height 0x300, stride 5464 = 0x1558.
    const uint8_t tail[12] = {0x00, 0x00, 0x05, 0x56, 0x00, 0x00, 0x03, 0x00,
                              0x00, 0x00, 0x15, 0x58};
    REQUIRE(payload.size() == 28);
    for (int index = 0; index < 12; ++index)
    {
        INFO("byte " << 16 + index);
        CHECK(payload[16 + index] == tail[index]);
    }
    CHECK(payload == ExpectedConfig(pixels, 1366, 768, 5464));
}

TEST_CASE("T4 ramfb: the screen it describes is XRGB8888 on its own frames", "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    REQUIRE(ramfb.SetMode({1366, 768}, &screen) == Refusal::None);

    CHECK(screen.width == 1366);
    CHECK(screen.height == 768);
    CHECK(screen.pitch == 5464);
    CHECK(screen.format.bytes_per_pixel == 4);
    CHECK(screen.format.red_size == 8);
    CHECK(screen.format.red_shift == 16);
    CHECK(screen.format.green_size == 8);
    CHECK(screen.format.green_shift == 8);
    CHECK(screen.format.blue_size == 8);
    CHECK(screen.format.blue_shift == 0);
    const uint64_t pixels = rig.frames.order[0];
    CHECK(screen.pixels == rig.memory.Translate(pixels, 5464ULL * 768));
    CHECK(rig.frames.IsLive(pixels));
    CHECK(std::string(ramfb.Name()) == "ramfb");
}

TEST_CASE("T4 ramfb: the screen's frames are zero when the device is told", "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    // The rounded-up run: the stores are by 8 bytes over whole pages.
    const uint64_t rounded = (1366ULL * 4 * 768 + PageSize - 1) / PageSize * PageSize;
    uint64_t checked = 0;
    rig.device.on_dma = [&](const FakeFwCfg::DmaRecord& record)
    {
        uint64_t address = 0;
        for (int index = 0; index < 8; ++index)
        {
            address = (address << 8) | record.payload[index];
        }
        const volatile uint8_t* frames = rig.memory.Translate(address, rounded);
        REQUIRE(frames != nullptr);
        for (uint64_t index = 0; index < rounded; ++index)
        {
            if (frames[index] != 0)
            {
                FAIL("byte " << index << " of the screen is not zero at the DMA write");
            }
        }
        checked = rounded;
    };
    Screen screen = Marker();
    REQUIRE(ramfb.SetMode({1366, 768}, &screen) == Refusal::None);
    CHECK(checked == rounded);
}

TEST_CASE("T4 ramfb: the limits of QEMU are exact", "[ramfb]")
{
    struct Row
    {
        uint32_t width;
        uint32_t height;
        bool accepted;
    };
    const Row rows[] = {
        {15, 600, false},    {16, 600, true},    {17, 600, true},
        {15999, 16, true},   {16000, 16, true},  {16001, 16, false},
        {800, 15, false},    {800, 16, true},    {16, 11999, true},
        {16, 12000, true},   {16, 12001, false}, {0, 0, false},
        {0xFFFFFFFF, 16, false}, {16, 0xFFFFFFFF, false}, {0x40000001, 16, false},
    };
    for (const Row& row : rows)
    {
        INFO(row.width << "x" << row.height);
        Rig rig;
        Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
        Screen screen = Marker();
        const uint64_t expected = static_cast<uint64_t>(row.width) * 4 * row.height;
        CHECK(ramfb.BackBufferBytes({row.width, row.height}) == (row.accepted ? expected : 0));
        const Refusal refusal = ramfb.SetMode({row.width, row.height}, &screen);
        if (row.accepted)
        {
            CHECK(refusal == Refusal::None);
            CHECK(rig.device.dma.size() == 1);
        }
        else
        {
            CHECK(refusal == Refusal::Size);
            CHECK(rig.frames.requests == 0);
            CHECK(rig.device.dma.empty());
            CHECK(SameScreen(screen, Marker()));
        }
    }
}

TEST_CASE("T4 ramfb: the largest mode passes the limits and fails only for memory", "[ramfb]")
{
    Rig rig;
    rig.frames.fail_request = 1;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    CHECK(ramfb.BackBufferBytes({16000, 12000}) == 768'000'000ULL);
    CHECK(ramfb.SetMode({16000, 12000}, &screen) == Refusal::NoMemory);
    CHECK(rig.frames.requests == 1);
}

TEST_CASE("T4 ramfb: a file that is not 28 bytes is refused before anything is allocated",
          "[ramfb]")
{
    for (const uint32_t size : {0U, 27U, 29U, 32U})
    {
        INFO("size " << size);
        Rig rig;
        rig.file.size = size;
        Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
        Screen screen = Marker();
        CHECK(ramfb.BackBufferBytes({1920, 1080}) == 0);
        CHECK(ramfb.SetMode({1920, 1080}, &screen) == Refusal::Device);
        CHECK(rig.frames.requests == 0);
        CHECK(rig.device.dma.empty());
    }
    Rig rig;
    CHECK(rig.file.size == 28);
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    CHECK(ramfb.BackBufferBytes({1920, 1080}) == 1920ULL * 1080 * 4);
}

TEST_CASE("T4 ramfb: the mode is set once", "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    REQUIRE(ramfb.SetMode({800, 600}, &screen) == Refusal::None);
    const Screen first = screen;

    CHECK(ramfb.BackBufferBytes({800, 600}) == 0);
    CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::Device);
    CHECK(ramfb.SetMode({800, 600}, &screen) == Refusal::Device);
    CHECK(SameScreen(screen, first));
    CHECK(rig.device.dma.size() == 1);
    CHECK(rig.frames.requests == 2);
}

TEST_CASE("T5 ramfb: a size refusal allocates nothing", "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    CHECK(ramfb.SetMode({16384, 16384}, &screen) == Refusal::Size);
    CHECK(rig.frames.requests == 0);
    CHECK(rig.frames.Live() == 0);
    // Nothing was spent: a good size still works.
    CHECK(ramfb.SetMode({640, 480}, &screen) == Refusal::None);
}

TEST_CASE("T5 ramfb: no frames for the screen or no page for staging gives every buffer back",
          "[ramfb]")
{
    SECTION("the screen's frames")
    {
        Rig rig;
        rig.frames.fail_request = 1;
        Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
        Screen screen = Marker();
        CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::NoMemory);
        CHECK(rig.frames.Live() == 0);
        CHECK(rig.device.dma.empty());
        CHECK(SameScreen(screen, Marker()));
        // Nothing is locked: the same call works once memory is back.
        rig.frames.fail_request = 0;
        CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::None);
    }

    SECTION("the staging page")
    {
        Rig rig;
        rig.frames.fail_request = 2;
        Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
        Screen screen = Marker();
        CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::NoMemory);
        CHECK(rig.frames.requests == 2);
        CHECK(rig.frames.frees == 1);
        CHECK(rig.frames.Live() == 0);
        CHECK(rig.device.dma.empty());
        CHECK(SameScreen(screen, Marker()));
    }
}

TEST_CASE("T5 ramfb: an error from the device gives every buffer back", "[ramfb]")
{
    Rig rig;
    rig.device.dma_mode = FakeFwCfg::DmaMode::Error;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::Device);
    CHECK(rig.device.dma.size() == 1);
    CHECK(rig.frames.requests == 2);
    CHECK(rig.frames.frees == 2);
    CHECK(rig.frames.Live() == 0);
    CHECK(SameScreen(screen, Marker()));
}

TEST_CASE("T5 ramfb: a write fw_cfg refuses gives every buffer back", "[ramfb]")
{
    SECTION("a file below the first selector")
    {
        Rig rig;
        rig.file.selector = 0x10;
        Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
        Screen screen = Marker();
        CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::Device);
        CHECK(rig.device.dma.empty());
        CHECK(rig.frames.Live() == 0);
        CHECK(rig.frames.frees == 2);
    }

    SECTION("a device that was never probed")
    {
        Rig rig(false);
        Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
        Screen screen = Marker();
        CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::Device);
        CHECK(rig.device.dma.empty());
        CHECK(rig.frames.Live() == 0);
    }
}

TEST_CASE("T5 ramfb: after a timeout neither the staging page nor the screen's frames are freed",
          "[ramfb]")
{
    Rig rig;
    rig.device.dma_mode = FakeFwCfg::DmaMode::Hang;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::Device);

    REQUIRE(rig.frames.order.size() == 2);
    CHECK(rig.frames.frees == 0);
    CHECK(rig.frames.Live() == 2);
    CHECK(rig.frames.IsLive(rig.frames.order[0]));
    CHECK(rig.frames.IsLive(rig.frames.order[1]));
    CHECK(SameScreen(screen, Marker()));

    // The device may still read both: the mode cannot be set again, and nothing is allocated.
    rig.device.dma_mode = FakeFwCfg::DmaMode::Complete;
    CHECK(ramfb.BackBufferBytes({1024, 768}) == 0);
    CHECK(ramfb.SetMode({1024, 768}, &screen) == Refusal::Device);
    CHECK(rig.frames.requests == 2);
    CHECK(rig.device.dma.size() == 1);
}

TEST_CASE("T5 ramfb: after success the staging page is returned and the screen's frames are not",
          "[ramfb]")
{
    Rig rig;
    Ramfb ramfb(rig.fw_cfg, rig.file, rig.frames);
    Screen screen = Marker();
    REQUIRE(ramfb.SetMode({1024, 768}, &screen) == Refusal::None);

    REQUIRE(rig.frames.order.size() == 2);
    CHECK(rig.frames.requests == 2);
    CHECK(rig.frames.frees == 1);
    CHECK(rig.frames.Live() == 1);
    CHECK(rig.frames.IsLive(rig.frames.order[0]));
    CHECK_FALSE(rig.frames.IsLive(rig.frames.order[1]));
}
