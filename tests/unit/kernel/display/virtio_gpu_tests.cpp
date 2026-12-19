#include <catch2/catch_test_macros.hpp>

#include "kernel/display/presenter.h"
#include "kernel/display/virtio_gpu.h"
#include "kernel/display/virtio_gpu_protocol.h"
#include "kernel/support/physical_memory.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Display;
namespace Protocol = FeatherOS::Display::VirtioGpuProtocol;
using FeatherOS::Testing::PhysicalMemory;

uint32_t Read32(const uint8_t* bytes, uint32_t offset)
{
    uint32_t value = 0;
    for (uint32_t byte = 0; byte < 4; ++byte)
    {
        value |= static_cast<uint32_t>(bytes[offset + byte]) << (8 * byte);
    }
    return value;
}

uint64_t Read64(const uint8_t* bytes, uint32_t offset)
{
    return Read32(bytes, offset) | (static_cast<uint64_t>(Read32(bytes, offset + 4)) << 32);
}

void Write32(uint8_t* bytes, uint32_t offset, uint32_t value)
{
    for (uint32_t byte = 0; byte < 4; ++byte)
    {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (8 * byte));
    }
}

class Frames final : public FrameSource
{
public:
    explicit Frames(PhysicalMemory& memory) : memory_(memory)
    {
    }

    bool Allocate(uint64_t bytes, FeatherOS::Memory::Dma::Buffer* buffer) override
    {
        if (fail_allocation)
        {
            return false;
        }
        *buffer = memory_.Allocate(bytes);
        live_[buffer->physical] = bytes;
        return true;
    }

    void Free(const FeatherOS::Memory::Dma::Buffer& buffer) override
    {
        REQUIRE(live_.erase(buffer.physical) == 1);
    }

    size_t Live() const
    {
        return live_.size();
    }

    bool fail_allocation = false;

private:
    PhysicalMemory& memory_;
    std::map<uint64_t, uint64_t> live_;
};

// What QEMU's device does with the 2D commands: it copies transferred rectangles from the
// guest's backing into the host's image of the resource, and a flush shows that image.
class FakeDevice final : public CommandChannel
{
public:
    explicit FakeDevice(PhysicalMemory& memory) : memory_(memory)
    {
    }

    struct Resource
    {
        uint32_t width = 0;
        uint32_t height = 0;
        uint64_t backing = 0;
        uint32_t backing_bytes = 0;
        std::vector<uint8_t> host;
    };

    bool Execute(const uint8_t* request, uint32_t request_bytes, uint8_t* response,
                 uint32_t response_bytes) override
    {
        REQUIRE(request_bytes >= Protocol::HeaderBytes);
        REQUIRE(request_bytes <= Protocol::MaximumRequestBytes);
        if (timeout_after != 0 && ++commands >= timeout_after)
        {
            healthy_ = false;
            return false;
        }
        const uint32_t command = Read32(request, 0);
        log.push_back(command);
        std::memset(response, 0, response_bytes);
        uint32_t result = Protocol::ResponseOkNoData;
        if (fail_command == command)
        {
            Write32(response, 0, 0x1203);
            return true;
        }
        switch (command)
        {
        case Protocol::CommandGetDisplayInfo:
            result = Protocol::ResponseOkDisplayInfo;
            Write32(response, Protocol::HeaderBytes + 8, preferred_width);
            Write32(response, Protocol::HeaderBytes + 12, preferred_height);
            Write32(response, Protocol::HeaderBytes + 16, 1);
            break;
        case Protocol::CommandResourceCreate2d:
        {
            REQUIRE(request_bytes == Protocol::HeaderBytes + 16);
            Resource& resource = resources[Read32(request, 24)];
            REQUIRE(Read32(request, 28) == Protocol::FormatB8G8R8X8);
            resource.width = Read32(request, 32);
            resource.height = Read32(request, 36);
            resource.host.assign(static_cast<size_t>(resource.width) * resource.height * 4, 0);
            break;
        }
        case Protocol::CommandResourceAttachBacking:
        {
            REQUIRE(request_bytes == Protocol::HeaderBytes + 24);
            Resource& resource = resources.at(Read32(request, 24));
            REQUIRE(Read32(request, 28) == 1);
            resource.backing = Read64(request, 32);
            resource.backing_bytes = Read32(request, 40);
            break;
        }
        case Protocol::CommandSetScanout:
            scanout_resource = Read32(request, 44);
            scanout_width = Read32(request, 32);
            scanout_height = Read32(request, 36);
            REQUIRE(resources.count(scanout_resource) == 1);
            break;
        case Protocol::CommandTransferToHost2d:
        {
            Resource& resource = resources.at(Read32(request, 48));
            const uint32_t x = Read32(request, 24);
            const uint32_t y = Read32(request, 28);
            const uint32_t width = Read32(request, 32);
            const uint32_t height = Read32(request, 36);
            const uint64_t offset = Read64(request, 40);
            REQUIRE(x + width <= resource.width);
            REQUIRE(y + height <= resource.height);
            REQUIRE(offset == (static_cast<uint64_t>(y) * resource.width + x) * 4);
            const volatile uint8_t* backing =
                memory_.Translate(resource.backing, resource.backing_bytes);
            for (uint32_t row = y; row < y + height; ++row)
            {
                for (uint32_t byte = x * 4; byte < (x + width) * 4; ++byte)
                {
                    const size_t index = static_cast<size_t>(row) * resource.width * 4 + byte;
                    resource.host[index] = backing[index];
                }
            }
            transfers.push_back({x, y, width, height});
            break;
        }
        case Protocol::CommandResourceFlush:
        {
            const Resource& resource = resources.at(Read32(request, 40));
            flushes.push_back({Read32(request, 24), Read32(request, 28), Read32(request, 32),
                               Read32(request, 36)});
            if (Read32(request, 40) == scanout_resource)
            {
                shown = resource.host;
            }
            break;
        }
        case Protocol::CommandResourceUnref:
            REQUIRE(resources.erase(Read32(request, 24)) == 1);
            break;
        default:
            result = 0x1200;
            break;
        }
        Write32(response, 0, result);
        return true;
    }

    bool Healthy() const override
    {
        return healthy_;
    }

    uint32_t ScanoutCount() const override
    {
        return 1;
    }

    std::map<uint32_t, Resource> resources;
    std::vector<uint32_t> log;
    std::vector<Rect> transfers;
    std::vector<Rect> flushes;
    std::vector<uint8_t> shown;
    uint32_t scanout_resource = 0;
    uint32_t scanout_width = 0;
    uint32_t scanout_height = 0;
    uint32_t preferred_width = 1280;
    uint32_t preferred_height = 800;
    uint32_t fail_command = 0;
    // The nth command and every one after it never get an answer; 0 for none.
    uint32_t timeout_after = 0;
    uint32_t commands = 0;

private:
    PhysicalMemory& memory_;
    bool healthy_ = true;
};

struct Rig
{
    PhysicalMemory memory;
    Frames frames{memory};
    FakeDevice device{memory};
    VirtioGpu gpu{device, frames};
};

bool Same(const Rect& a, const Rect& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

} // namespace

TEST_CASE("The requests are little-endian with the spec's layout", "[display][virtio-gpu]")
{
    uint8_t out[Protocol::MaximumRequestBytes];
    CHECK(Protocol::EncodeCreate2d(out, 7, 1920, 1080) == 40);
    CHECK(Read32(out, 0) == 0x0101);
    CHECK(Read32(out, 4) == 0);
    CHECK(Read32(out, 24) == 7);
    CHECK(Read32(out, 28) == 2);
    CHECK(Read32(out, 32) == 1920);
    CHECK(Read32(out, 36) == 1080);

    CHECK(Protocol::EncodeAttachBacking(out, 7, 0x1'2345'6000ULL, 8294400) == 48);
    CHECK(Read32(out, 0) == 0x0106);
    CHECK(Read32(out, 28) == 1);
    CHECK(Read64(out, 32) == 0x1'2345'6000ULL);
    CHECK(Read32(out, 40) == 8294400);
    CHECK(Read32(out, 44) == 0);

    CHECK(Protocol::EncodeSetScanout(out, 0, 7, {0, 0, 1920, 1080}) == 48);
    CHECK(Read32(out, 0) == 0x0103);
    CHECK(Read32(out, 32) == 1920);
    CHECK(Read32(out, 40) == 0);
    CHECK(Read32(out, 44) == 7);

    CHECK(Protocol::EncodeTransfer(out, 7, {3, 4, 5, 6}, 0x1122334455667788ULL) == 56);
    CHECK(Read32(out, 0) == 0x0105);
    CHECK(Read32(out, 24) == 3);
    CHECK(Read32(out, 36) == 6);
    CHECK(Read64(out, 40) == 0x1122334455667788ULL);
    CHECK(Read32(out, 48) == 7);

    CHECK(Protocol::EncodeFlush(out, 7, {3, 4, 5, 6}) == 48);
    CHECK(Read32(out, 0) == 0x0104);
    CHECK(Read32(out, 40) == 7);

    CHECK(Protocol::EncodeUnref(out, 7) == 32);
    CHECK(Read32(out, 0) == 0x0102);
    CHECK(Protocol::EncodeGetDisplayInfo(out) == 24);
    CHECK(Read32(out, 0) == 0x0100);
}

TEST_CASE("Display info gives the enabled scanout's size", "[display][virtio-gpu]")
{
    uint8_t response[Protocol::DisplayInfoBytes] = {};
    Size size{};
    CHECK_FALSE(Protocol::ParseDisplayInfo(response, 0, &size));
    Write32(response, 0, Protocol::ResponseOkDisplayInfo);
    CHECK_FALSE(Protocol::ParseDisplayInfo(response, 0, &size));
    Write32(response, 24 + 8, 1024);
    Write32(response, 24 + 12, 768);
    CHECK_FALSE(Protocol::ParseDisplayInfo(response, 0, &size));
    Write32(response, 24 + 16, 1);
    REQUIRE(Protocol::ParseDisplayInfo(response, 0, &size));
    CHECK(size.width == 1024);
    CHECK(size.height == 768);
    CHECK_FALSE(Protocol::ParseDisplayInfo(response, 16, &size));
}

TEST_CASE("The mode list leads with the device's size and has no repeats", "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Size size{};
    REQUIRE(rig.gpu.ModeAt(0, &size));
    CHECK(size.width == 1280);
    CHECK(size.height == 800);
    for (uint32_t first = 0; first < rig.gpu.ModeCount(); ++first)
    {
        Size a{};
        REQUIRE(rig.gpu.ModeAt(first, &a));
        for (uint32_t second = first + 1; second < rig.gpu.ModeCount(); ++second)
        {
            Size b{};
            REQUIRE(rig.gpu.ModeAt(second, &b));
            CHECK((a.width != b.width || a.height != b.height));
        }
    }
    CHECK_FALSE(rig.gpu.ModeAt(rig.gpu.ModeCount(), &size));

    Rig same;
    same.device.preferred_width = 1920;
    same.device.preferred_height = 1080;
    REQUIRE(same.gpu.Probe());
    CHECK(same.gpu.ModeCount() == 7);
}

TEST_CASE("A mode creates a resource, attaches its backing and sets the scanout in order",
          "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Screen screen{};
    REQUIRE(rig.gpu.SetMode({640, 480}, &screen) == Refusal::None);
    CHECK(screen.width == 640);
    CHECK(screen.height == 480);
    CHECK(screen.pitch == 2560);
    CHECK(screen.format.bytes_per_pixel == 4);
    CHECK(screen.format.red_shift == 16);
    CHECK(rig.device.log == std::vector<uint32_t>{
                                Protocol::CommandGetDisplayInfo, Protocol::CommandResourceCreate2d,
                                Protocol::CommandResourceAttachBacking,
                                Protocol::CommandSetScanout});
    CHECK(rig.device.scanout_width == 640);
    CHECK(rig.device.scanout_height == 480);
    for (uint32_t index = 0; index < 2560 * 480; index += 997)
    {
        CHECK(screen.pixels[index] == 0);
    }
    CHECK(rig.gpu.CanChangeMode());
}

TEST_CASE("A damaged rectangle becomes one transfer and one flush", "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Screen screen{};
    REQUIRE(rig.gpu.SetMode({64, 32}, &screen) == Refusal::None);
    for (uint32_t y = 0; y < 32; ++y)
    {
        for (uint32_t x = 0; x < 64; ++x)
        {
            screen.pixels[y * screen.pitch + x * 4] = static_cast<uint8_t>(x + 1);
            screen.pixels[y * screen.pitch + x * 4 + 2] = static_cast<uint8_t>(y + 1);
        }
    }
    Presenter presenter;
    presenter.Attach(&rig.gpu);
    presenter.Submit({10, 5, 20, 7}, 0);
    REQUIRE(rig.device.transfers.size() == 1);
    REQUIRE(rig.device.flushes.size() == 1);
    CHECK(Same(rig.device.transfers[0], {10, 5, 20, 7}));
    CHECK(Same(rig.device.flushes[0], {10, 5, 20, 7}));
    const auto& shown = rig.device.shown;
    REQUIRE(shown.size() == 64 * 32 * 4);
    // Inside the rectangle the host has the guest's pixels; outside it never saw them.
    CHECK(shown[(5 * 64 + 10) * 4] == 11);
    CHECK(shown[(11 * 64 + 29) * 4 + 2] == 12);
    CHECK(shown[(4 * 64 + 10) * 4] == 0);
    CHECK(shown[(5 * 64 + 30) * 4] == 0);
}

TEST_CASE("A rectangle past the screen is clipped and one outside it is dropped",
          "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Screen screen{};
    REQUIRE(rig.gpu.SetMode({64, 32}, &screen) == Refusal::None);
    rig.gpu.Present({60, 30, 100, 100});
    REQUIRE(rig.device.flushes.size() == 1);
    CHECK(Same(rig.device.flushes[0], {60, 30, 4, 2}));
    rig.gpu.Present({64, 0, 5, 5});
    rig.gpu.Present({0, 32, 5, 5});
    rig.gpu.Present({0, 0, 0, 5});
    CHECK(rig.device.flushes.size() == 1);
}

TEST_CASE("Present before any mode does nothing", "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    rig.gpu.Present({0, 0, 10, 10});
    CHECK(rig.device.transfers.empty());
}

TEST_CASE("A second mode replaces the first and frees its frames", "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Screen first{};
    Screen second{};
    REQUIRE(rig.gpu.SetMode({640, 480}, &first) == Refusal::None);
    REQUIRE(rig.frames.Live() == 1);
    REQUIRE(rig.gpu.SetMode({1024, 768}, &second) == Refusal::None);
    CHECK(second.width == 1024);
    CHECK(rig.frames.Live() == 1);
    REQUIRE(rig.device.resources.size() == 1);
    CHECK(rig.device.resources.count(rig.device.scanout_resource) == 1);
    CHECK(rig.device.resources.begin()->second.width == 1024);
    CHECK(rig.device.log.back() == Protocol::CommandResourceUnref);
    rig.gpu.Present({0, 0, 1024, 768});
    CHECK(Same(rig.device.flushes.back(), {0, 0, 1024, 768}));
    REQUIRE(rig.gpu.SetMode({640, 480}, &first) == Refusal::None);
    CHECK(rig.device.resources.size() == 1);
    CHECK(rig.frames.Live() == 1);
}

TEST_CASE("A refused mode leaves the old screen shown", "[display][virtio-gpu]")
{
    for (const uint32_t failing :
         {Protocol::CommandResourceCreate2d, Protocol::CommandResourceAttachBacking,
          Protocol::CommandSetScanout})
    {
        Rig rig;
        REQUIRE(rig.gpu.Probe());
        Screen screen{};
        REQUIRE(rig.gpu.SetMode({640, 480}, &screen) == Refusal::None);
        const uint32_t before = rig.device.scanout_resource;
        rig.device.fail_command = failing;
        Screen next = screen;
        CHECK(rig.gpu.SetMode({800, 600}, &next) == Refusal::Device);
        CHECK(next.width == 640);
        CHECK(rig.device.scanout_resource == before);
        CHECK(rig.device.resources.size() == 1);
        CHECK(rig.frames.Live() == 1);
        rig.device.fail_command = 0;
        rig.gpu.Present({0, 0, 8, 8});
        CHECK(rig.device.flushes.size() == 1);
    }
}

TEST_CASE("A size the device cannot hold is refused before anything is allocated",
          "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Screen screen{};
    CHECK(rig.gpu.BackBufferBytes({1920, 1080}) == 1920ULL * 1080 * 4);
    CHECK(rig.gpu.BackBufferBytes({8, 600}) == 0);
    CHECK(rig.gpu.BackBufferBytes({16384, 16384}) == 0);
    CHECK(rig.gpu.BackBufferBytes({10000, 10000}) == 0);
    CHECK(rig.gpu.SetMode({16384, 16384}, &screen) == Refusal::Size);
    CHECK(rig.frames.Live() == 0);
    rig.frames.fail_allocation = true;
    CHECK(rig.gpu.SetMode({640, 480}, &screen) == Refusal::NoMemory);
}

TEST_CASE("A device that stops answering keeps the frames it may still read", "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    rig.device.timeout_after = 3;
    Screen screen{};
    CHECK(rig.gpu.SetMode({640, 480}, &screen) == Refusal::Device);
    CHECK(rig.frames.Live() == 1);
    CHECK(rig.gpu.BackBufferBytes({640, 480}) == 0);
    CHECK(rig.gpu.SetMode({640, 480}, &screen) == Refusal::Device);
}

TEST_CASE("Probe fails when the display info does not come", "[display][virtio-gpu]")
{
    Rig rig;
    rig.device.timeout_after = 1;
    CHECK_FALSE(rig.gpu.Probe());
}

namespace
{

TEST_CASE("The largest mode sizes the back buffer and one backing serves every mode",
          "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    CHECK(rig.gpu.MaxBackBufferBytes() == 1920ULL * 1080 * 4);
    Screen small{};
    Screen large{};
    REQUIRE(rig.gpu.SetMode({640, 480}, &small) == Refusal::None);
    REQUIRE(rig.gpu.SetMode({1920, 1080}, &large) == Refusal::None);
    CHECK(small.pixels == large.pixels);
    CHECK(rig.frames.Live() == 1);
    Screen too_large{};
    CHECK(rig.gpu.SetMode({2560, 1440}, &too_large) == Refusal::Size);
}

TEST_CASE("A new window size from the host is reported once", "[display][virtio-gpu]")
{
    Rig rig;
    REQUIRE(rig.gpu.Probe());
    Screen screen{};
    REQUIRE(rig.gpu.SetMode({1280, 800}, &screen) == Refusal::None);
    Size size{};
    CHECK_FALSE(rig.gpu.PollPreferredMode(&size));
    rig.device.preferred_width = 1000;
    rig.device.preferred_height = 700;
    REQUIRE(rig.gpu.PollPreferredMode(&size));
    CHECK(size.width == 1000);
    CHECK(size.height == 700);
    CHECK_FALSE(rig.gpu.PollPreferredMode(&size));
    rig.device.preferred_width = 4000;
    rig.device.preferred_height = 3000;
    CHECK_FALSE(rig.gpu.PollPreferredMode(&size));
    rig.device.timeout_after = 1;
    rig.device.preferred_width = 900;
    CHECK_FALSE(rig.gpu.PollPreferredMode(&size));
}

} // namespace
