#include <catch2/catch_test_macros.hpp>

#include "user/boot_picture/painter.h"
#include "user/desktop/compositor/veil.h"
#include "user/desktop/scene/scene.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

using FeatherOS::Desktop::Layer;
using FeatherOS::Desktop::NodeId;
using FeatherOS::Desktop::Scene;
using FeatherOS::Desktop::Veil;
using FeatherOS::Graphics::Surface;

namespace
{

namespace BootPicture = FeatherOS::BootPicture;

constexpr int32_t Width = 480;
constexpr int32_t Height = 360;
int Loads = 0;

bool LoadReal(std::vector<uint8_t>* bytes)
{
    ++Loads;
    std::ifstream file(FEATHEROS_BOOT_FILE, std::ios::binary);
    bytes->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return file.good() || file.eof();
}

bool LoadBad(std::vector<uint8_t>* bytes)
{
    bytes->assign(100, 7);
    return true;
}

bool LoadNothing(std::vector<uint8_t>*)
{
    return false;
}

class Target final : public BootPicture::Target
{
public:
    explicit Target(Surface& surface) : m_surface(surface)
    {
    }
    void PutRow(int32_t x, int32_t y, const uint32_t* colors, uint32_t count) override
    {
        std::memcpy(m_surface.Pixels() + static_cast<size_t>(y) * m_surface.Width() + x, colors,
                    count * sizeof(uint32_t));
    }
    void Flush(int32_t, int32_t, uint32_t, uint32_t) override
    {
    }

private:
    Surface& m_surface;
};

Surface Splash()
{
    std::vector<uint8_t> bytes;
    LoadReal(&bytes);
    BootPicture::FileView view;
    REQUIRE(BootPicture::FileView::Parse(bytes.data(), bytes.size(), &view) ==
            BootPicture::FileStatus::Ok);
    Surface surface(Width, Height);
    surface.Fill(BootPicture::BackgroundColor);
    BootPicture::Painter painter(view, Width, Height);
    Target target(surface);
    painter.PaintAll(BootPicture::FinalState(painter.GetLayout()), target);
    return surface;
}

// A scene under the veil that differs from the splash everywhere.
struct World
{
    Scene scene;
    Surface below{Width, Height};
    Surface screen{Width, Height};
    Veil veil{&scene};

    World()
    {
        for (int32_t y = 0; y < Height; ++y)
        {
            for (int32_t x = 0; x < Width; ++x)
            {
                below.Pixels()[y * Width + x] =
                    static_cast<uint32_t>((x * 3 & 255) << 16 | (y * 5 & 255) << 8 | 0xC0);
            }
        }
        scene.SetOutput(Width, Height);
        const NodeId node = scene.Add(Layer::Background);
        scene.SetSource(node, &below);
        scene.SetVisible(node, true);
    }

    void Paint()
    {
        scene.Paint(&screen);
    }

    // Covering at time `now`, with its first frame presented.
    void Cover(int64_t now)
    {
        veil.ScreenHidden(Width, Height);
        veil.ScreenShown(now);
        Paint();
        veil.Presented();
    }
};

bool Same(const Surface& a, const Surface& b)
{
    return std::memcmp(a.Pixels(), b.Pixels(), sizeof(uint32_t) * Width * Height) == 0;
}

size_t Outside(const Surface& screen, const Surface& first, const Surface& second)
{
    size_t outside = 0;
    for (size_t i = 0; i < static_cast<size_t>(Width) * Height; ++i)
    {
        for (int shift = 0; shift < 24; shift += 8)
        {
            const uint32_t value = screen.Pixels()[i] >> shift & 255;
            const uint32_t a = first.Pixels()[i] >> shift & 255;
            const uint32_t b = second.Pixels()[i] >> shift & 255;
            outside += value < std::min(a, b) || value > std::max(a, b);
        }
    }
    return outside;
}

} // namespace

TEST_CASE("veil: only a first Hidden event with a good file raises it", "[veil]")
{
    World shown_first;
    shown_first.veil.Arm(&LoadReal, Veil::NoHold);
    Loads = 0;
    shown_first.veil.ScreenShown(10);
    shown_first.veil.ScreenHidden(Width, Height);
    CHECK_FALSE(shown_first.veil.Up());
    CHECK(Loads == 0);

    for (const Veil::Loader load : {&LoadBad, &LoadNothing})
    {
        World bad;
        bad.veil.Arm(load, Veil::NoHold);
        bad.veil.ScreenHidden(Width, Height);
        bad.veil.ScreenShown(10);
        CHECK_FALSE(bad.veil.Up());
        CHECK(bad.veil.Deadline() == -1);
    }

    World unarmed;
    unarmed.veil.ScreenHidden(Width, Height);
    CHECK_FALSE(unarmed.veil.Up());

    World good;
    good.veil.Arm(&LoadReal, Veil::NoHold);
    good.veil.ScreenHidden(Width, Height);
    CHECK(good.veil.Up());
    CHECK(good.veil.Opacity() == 255);
}

TEST_CASE("veil: it lifts when ready or after 3 s, only past its first frame", "[veil]")
{
    World world;
    world.veil.Arm(&LoadReal, Veil::NoHold);
    world.veil.ScreenHidden(Width, Height);
    world.veil.Advance(true, 100);
    CHECK_FALSE(world.veil.Lifting());
    world.veil.ScreenShown(1000);
    world.veil.Advance(true, 1000);
    CHECK_FALSE(world.veil.Lifting());
    CHECK(world.veil.Deadline() == -1);
    world.veil.Presented();
    CHECK(world.veil.Deadline() == 1000 + Veil::TimeoutMs);
    world.veil.Advance(false, 1000 + Veil::TimeoutMs - 1);
    CHECK_FALSE(world.veil.Lifting());
    world.veil.Advance(false, 1000 + Veil::TimeoutMs);
    CHECK(world.veil.Lifting());
    CHECK(world.veil.Deadline() == -1);

    World ready;
    ready.veil.Arm(&LoadReal, Veil::NoHold);
    ready.Cover(1000);
    ready.veil.Advance(true, 1001);
    CHECK(ready.veil.Lifting());
    CHECK(ready.veil.Opacity() == 255);
    uint8_t last = 255;
    int changes = 0;
    for (int64_t t = 1001; t < 1001 + 240; ++t)
    {
        ready.veil.Advance(false, t);
        REQUIRE(ready.veil.Up());
        CHECK(ready.veil.Opacity() <= last);
        changes += ready.veil.Opacity() != last;
        last = ready.veil.Opacity();
    }
    CHECK(changes == Veil::Steps - 1);
    ready.veil.Advance(false, 1001 + 240);
    CHECK_FALSE(ready.veil.Up());
    CHECK_FALSE(ready.veil.Lifting());
    // The picture's memory went with it, and it does not come back.
    CHECK(ready.veil.Differences(ready.screen) == 0);
    ready.veil.ScreenHidden(Width, Height);
    CHECK_FALSE(ready.veil.Up());
}

TEST_CASE("veil: a held veil never lifts", "[veil]")
{
    World world;
    world.veil.Arm(&LoadReal, 128);
    world.Cover(1000);
    world.veil.Advance(true, 100000);
    CHECK_FALSE(world.veil.Lifting());
    CHECK(world.veil.Opacity() == 128);
    CHECK(world.veil.Deadline() == -1);
}

TEST_CASE("veil: the splash at 255, the scene at 0, between the two in between", "[veil][scene]")
{
    const Surface splash = Splash();
    World world;
    world.veil.Arm(&LoadReal, Veil::NoHold);
    world.Cover(1000);
    CHECK(Same(world.screen, splash));
    CHECK(world.veil.Differences(world.screen) == 0);
    world.veil.Advance(true, 1000);
    for (int64_t t = 1000; t < 1000 + 240; t += Veil::StepMs)
    {
        world.veil.Advance(true, t);
        // Painting the damage alone gives each step's whole picture.
        world.Paint();
        CHECK(Outside(world.screen, splash, world.below) == 0);
    }
    CHECK_FALSE(Same(world.screen, splash));
    CHECK_FALSE(Same(world.screen, world.below));
    world.veil.Advance(true, 1000 + 240);
    world.Paint();
    CHECK(Same(world.screen, world.below));
}
