#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/curtain.h"
#include "user/desktop/scene/scene.h"
#include "user/graphics/blend.h"
#include "user/graphics/canvas.h"
#include "user/graphics/corner_mask.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Graphics;

namespace
{

constexpr uint32_t Mask24 = 0x00FFFFFFU;

Surface MakeSurface(int32_t width, int32_t height, PixelFormat format, uint32_t color)
{
    Surface surface(width, height, format);
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            surface.Pixels()[y * width + x] = color;
        }
    }
    return surface;
}

uint32_t Pixel(const Surface& surface, int32_t x, int32_t y)
{
    return surface.PixelAt(x, y) & Mask24;
}

// The compositing rule of Canvas::DrawSurfaceFaded, written out per pixel.
uint32_t Compose(uint32_t destination, uint32_t source, PixelFormat format, uint32_t opacity)
{
    if (format == PixelFormat::Xrgb)
    {
        return opacity == 255 ? source : MixPixel(destination, source, opacity);
    }
    const uint32_t scaled = opacity == 255 ? source : ScalePixel(source, opacity);
    const uint32_t alpha = scaled >> 24;
    if (alpha == 0)
    {
        return destination;
    }
    return alpha == 255 ? scaled : OverXrgb(destination, scaled);
}

struct Spec
{
    NodeId id = 0;
    Layer layer = Layer::Normal;
    const Surface* source = nullptr;
    int32_t x = 0;
    int32_t y = 0;
    uint8_t opacity = 255;
    Region opaque;
};

// A scene's expected picture, worked out pixel by pixel from the nodes alone.
class Model
{
public:
    std::vector<Spec> nodes; // bottom to top

    Spec* Find(NodeId id)
    {
        for (Spec& spec : nodes)
        {
            if (spec.id == id)
            {
                return &spec;
            }
        }
        return nullptr;
    }

    bool Covers(const Spec& spec, int32_t x, int32_t y) const
    {
        if (spec.source == nullptr || spec.opacity == 0)
        {
            return false;
        }
        const int64_t dx = static_cast<int64_t>(x) - spec.x;
        const int64_t dy = static_cast<int64_t>(y) - spec.y;
        return dx >= 0 && dy >= 0 && dx < spec.source->Width() && dy < spec.source->Height();
    }

    uint32_t Expected(int32_t x, int32_t y) const
    {
        size_t first = 0;
        for (size_t index = nodes.size(); index > 0; --index)
        {
            const Spec& spec = nodes[index - 1];
            if (!Covers(spec, x, y) || spec.opacity != 255)
            {
                continue;
            }
            const bool claimed = spec.source->Format() == PixelFormat::Xrgb ||
                                 spec.opaque.Contains(x - spec.x, y - spec.y);
            if (claimed)
            {
                first = index - 1;
                break;
            }
        }
        uint32_t color = 0;
        for (size_t index = first; index < nodes.size(); ++index)
        {
            const Spec& spec = nodes[index];
            if (Covers(spec, x, y))
            {
                color = Compose(color, spec.source->PixelAt(x - spec.x, y - spec.y),
                                spec.source->Format(), spec.opacity) &
                        Mask24;
            }
        }
        return color;
    }
};

bool SamePicture(const Surface& first, const Surface& second, int32_t width, int32_t height)
{
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            if (Pixel(first, x, y) != Pixel(second, x, y))
            {
                return false;
            }
        }
    }
    return true;
}

Scene FullRepaint(const Scene& scene, Surface* target, int32_t width, int32_t height)
{
    Scene copy = scene;
    copy.SetOutput(width, height);
    copy.Paint(target);
    return copy;
}

} // namespace

TEST_CASE("scene.paint: an XRGB node is copied, the rest of the output is black", "[scene]")
{
    Scene scene;
    scene.SetOutput(8, 6);
    const Surface source = MakeSurface(3, 2, PixelFormat::Xrgb, 0xFF123456);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    scene.SetPosition(node, 2, 1);
    Surface target = MakeSurface(8, 6, PixelFormat::Xrgb, 0xFFFFFFFF);

    const Region painted = scene.Paint(&target);
    CHECK(painted == Region(Rectangle{0, 0, 8, 6}));
    CHECK(scene.Damaged().Empty());
    for (int32_t y = 0; y < 6; ++y)
    {
        for (int32_t x = 0; x < 8; ++x)
        {
            const bool inside = x >= 2 && x < 5 && y >= 1 && y < 3;
            CHECK(Pixel(target, x, y) == (inside ? 0x123456U : 0U));
        }
    }
    // The stray top byte is copied as it is.
    CHECK(target.PixelAt(2, 1) == 0xFF123456U);
}

TEST_CASE("scene.paint: an ARGB node claimed opaque is blended over black, not over what is below",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(4, 4);
    const Surface below = MakeSurface(4, 4, PixelFormat::Xrgb, 0xFF0000);
    const Surface glass = MakeSurface(4, 4, PixelFormat::PremultipliedArgb, 0x80400000);
    const NodeId lower = scene.Add(Layer::Normal);
    const NodeId upper = scene.Add(Layer::Normal);
    scene.SetSource(lower, &below);
    Surface target(4, 4);
    scene.Paint(&target);
    CHECK(Pixel(target, 1, 1) == 0xFF0000U);

    scene.SetSource(upper, &glass);
    scene.SetOpaque(upper, Region(Rectangle{0, 0, 2, 4}));
    scene.Paint(&target);
    // Claimed: over black. Not claimed: over the red below.
    CHECK(Pixel(target, 1, 1) == OverXrgb(0, 0x80400000U));
    CHECK(Pixel(target, 3, 1) == (OverXrgb(0xFF0000, 0x80400000U) & Mask24));
    CHECK(Pixel(target, 1, 1) != Pixel(target, 3, 1));

    Surface fresh = MakeSurface(4, 4, PixelFormat::Xrgb, 0xFFA5A5A5);
    FullRepaint(scene, &fresh, 4, 4);
    CHECK(SamePicture(target, fresh, 4, 4));
    CHECK(scene.Covered(lower) == false);

    scene.SetOpaque(upper, Region(Rectangle{0, 0, 4, 4}));
    CHECK(scene.Covered(lower));
    scene.Paint(&target);
    CHECK(Pixel(target, 3, 1) == OverXrgb(0, 0x80400000U));

    // Below full opacity the claim means nothing.
    scene.SetOpacity(upper, 200);
    CHECK_FALSE(scene.Covered(lower));
    scene.Paint(&target);
    FullRepaint(scene, &fresh, 4, 4);
    CHECK(SamePicture(target, fresh, 4, 4));
}

TEST_CASE("scene.damage: a moved node damages its old and its new area, overlapping or not",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(16, 8);
    const Surface source = MakeSurface(6, 6, PixelFormat::Xrgb, 0x00FF00);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    Surface target(16, 8);
    scene.Paint(&target);

    scene.SetPosition(node, 2, 0);
    Region expected(Rectangle{0, 0, 6, 6});
    expected.Add(Rectangle{2, 0, 6, 6});
    CHECK(scene.Damaged() == expected);
    const Region painted = scene.Paint(&target);
    CHECK(painted == expected);
    CHECK(Pixel(target, 1, 3) == 0U);
    CHECK(Pixel(target, 2, 3) == 0x00FF00U);
    CHECK(Pixel(target, 7, 5) == 0x00FF00U);
    CHECK(Pixel(target, 8, 5) == 0U);

    scene.SetPosition(node, 2, 0);
    CHECK(scene.Damaged().Empty());
}

TEST_CASE("scene.source: the same size keeps the damage, another size or null damages the areas",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(32, 32);
    const Surface small = MakeSurface(4, 4, PixelFormat::Xrgb, 1);
    const Surface same = MakeSurface(4, 4, PixelFormat::Xrgb, 2);
    const Surface big = MakeSurface(10, 6, PixelFormat::Xrgb, 3);
    const Surface argb = MakeSurface(4, 4, PixelFormat::PremultipliedArgb, 0xFF000004);
    const NodeId node = scene.Add(Layer::Normal);
    Surface target(32, 32);
    scene.Paint(&target);
    scene.SetPosition(node, 5, 5);
    CHECK(scene.Damaged().Empty());

    scene.SetSource(node, &small);
    CHECK(scene.Damaged() == Region(Rectangle{5, 5, 4, 4}));
    scene.Paint(&target);

    scene.SetSource(node, &same);
    CHECK(scene.Damaged().Empty());
    scene.Damage(node, Rectangle{1, 1, 2, 2});
    CHECK(scene.Damaged() == Region(Rectangle{6, 6, 2, 2}));
    scene.Paint(&target);

    scene.SetSource(node, &argb);
    CHECK(scene.Damaged() == Region(Rectangle{5, 5, 4, 4}));
    scene.Paint(&target);

    scene.SetSource(node, &big);
    Region both(Rectangle{5, 5, 4, 4});
    both.Add(Rectangle{5, 5, 10, 6});
    CHECK(scene.Damaged() == both);
    scene.Paint(&target);

    scene.SetSource(node, nullptr);
    CHECK(scene.Damaged() == Region(Rectangle{5, 5, 10, 6}));
    scene.Paint(&target);
    scene.Damage(node, Rectangle{0, 0, 4, 4});
    CHECK(scene.Damaged().Empty());

    const Surface invalid(0, 0);
    scene.SetSource(node, &small);
    scene.Paint(&target);
    scene.SetSource(node, &invalid);
    CHECK(scene.Damaged() == Region(Rectangle{5, 5, 4, 4}));
    CHECK(scene.NodeAt(6, 6) == 0);
}

TEST_CASE("scene.layers: stacking, raise within a layer, hit testing", "[scene]")
{
    Scene scene;
    scene.SetOutput(20, 20);
    const Surface square = MakeSurface(10, 10, PixelFormat::Xrgb, 0x111111);
    const NodeId overlay = scene.Add(Layer::Overlay);
    const NodeId first = scene.Add(Layer::Normal);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId second = scene.Add(Layer::Normal);
    for (const NodeId node : {overlay, first, background, second})
    {
        scene.SetSource(node, &square);
    }
    scene.SetPosition(overlay, 8, 8);
    scene.SetPosition(first, 0, 0);
    scene.SetPosition(second, 4, 4);

    CHECK(scene.NodeAt(1, 1) == first);
    CHECK(scene.NodeAt(5, 5) == second);
    CHECK(scene.NodeAt(9, 9) == overlay);
    CHECK(scene.NodeAt(13, 5) == second);
    CHECK(scene.NodeAt(14, 14) == overlay);
    CHECK(scene.NodeAt(17, 17) == overlay);
    CHECK(scene.NodeAt(18, 18) == 0);
    CHECK(scene.NodeAt(18, 2) == 0);
    CHECK(scene.NodeAt(-1, 0) == 0);

    scene.Raise(first);
    CHECK(scene.NodeAt(5, 5) == first);
    CHECK(scene.NodeAt(9, 9) == overlay);
    scene.Raise(overlay);
    scene.Raise(background);
    CHECK(scene.NodeAt(5, 5) == first);
    scene.SetSource(first, nullptr);
    CHECK(scene.NodeAt(5, 5) == second);
    scene.Remove(second);
    CHECK(scene.NodeAt(5, 5) == 0);
    scene.Remove(second);
    scene.Remove(0);
    scene.Raise(second);
    CHECK(scene.Covered(second));
}

TEST_CASE("scene.input: a node with input off is drawn but never hit, and the point goes through",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(20, 20);
    const Surface below = MakeSurface(10, 10, PixelFormat::Xrgb, 0x112233);
    const Surface tip = MakeSurface(6, 6, PixelFormat::Xrgb, 0x445566);
    const NodeId window = scene.Add(Layer::Normal);
    const NodeId tooltip = scene.Add(Layer::Overlay);
    const NodeId popup = scene.Add(Layer::Overlay);
    scene.SetSource(window, &below);
    scene.SetSource(tooltip, &tip);
    scene.SetSource(popup, &tip);
    scene.SetPosition(tooltip, 2, 2);
    scene.SetPosition(popup, 12, 12);
    Surface target(20, 20);
    scene.Paint(&target);

    CHECK(scene.NodeAt(3, 3) == tooltip);
    scene.SetInput(tooltip, false);
    // Changing it is no change of the picture: no damage, and the pixels are still the tooltip's.
    CHECK(scene.Damaged().Empty());
    CHECK(scene.NodeAt(3, 3) == window);
    CHECK(scene.NodeAt(13, 13) == popup);
    CHECK(Pixel(target, 3, 3) == 0x445566);
    CHECK_FALSE(scene.Covered(tooltip));
    scene.SetPosition(tooltip, 14, 14);
    CHECK(scene.NodeAt(15, 15) == popup);
    scene.SetPosition(tooltip, 2, 2);
    // Painting is the same as for a node that takes input.
    scene.Paint(&target);
    Surface full(20, 20);
    FullRepaint(scene, &full, 20, 20);
    CHECK(SamePicture(target, full, 20, 20));
    CHECK(Pixel(full, 3, 3) == 0x445566);

    // Input stays off through a raise and on again when asked; it is on for a new node.
    scene.Raise(tooltip);
    CHECK(scene.NodeAt(3, 3) == window);
    scene.SetInput(tooltip, true);
    CHECK(scene.NodeAt(3, 3) == tooltip);
    CHECK(scene.NodeAt(13, 13) == popup);
    // A node the scene does not have, and 0, change nothing.
    scene.SetInput(0, false);
    scene.SetInput(9999, false);
    scene.Remove(popup);
    scene.SetInput(popup, false);
    CHECK(scene.NodeAt(3, 3) == tooltip);
    const NodeId later = scene.Add(Layer::Overlay);
    scene.SetSource(later, &tip);
    CHECK(scene.NodeAt(1, 1) == later);
}

TEST_CASE("scene.covered: hidden, off the output, transparent and under an opaque node", "[scene]")
{
    Scene scene;
    scene.SetOutput(10, 10);
    const Surface square = MakeSurface(10, 10, PixelFormat::Xrgb, 0x222222);
    const Surface part = MakeSurface(4, 4, PixelFormat::Xrgb, 0x333333);
    const NodeId low = scene.Add(Layer::Normal);
    const NodeId high = scene.Add(Layer::Normal);
    CHECK(scene.Covered(low));
    scene.SetSource(low, &part);
    scene.SetPosition(low, 3, 3);
    CHECK_FALSE(scene.Covered(low));
    scene.SetSource(high, &square);
    CHECK(scene.Covered(low));
    CHECK_FALSE(scene.Covered(high));
    scene.SetOpacity(high, 254);
    CHECK_FALSE(scene.Covered(low));
    scene.SetOpacity(high, 0);
    CHECK(scene.Covered(high));
    scene.SetOpacity(high, 255);
    scene.SetPosition(high, 7, 0);
    CHECK_FALSE(scene.Covered(low));
    scene.SetSource(high, nullptr);
    scene.SetPosition(low, 10, 0);
    CHECK(scene.Covered(low));
    scene.SetPosition(low, 1000000, -1000000);
    CHECK(scene.Covered(low));
    scene.SetPosition(low, 0, 0);
    CHECK_FALSE(scene.Covered(low));
    scene.SetOutput(0, 0);
    CHECK(scene.Covered(low));
    CHECK(scene.Covered(12345));
}

TEST_CASE("scene.limits: huge client values clamp and never overflow", "[scene]")
{
    constexpr int32_t Low = std::numeric_limits<int32_t>::min();
    constexpr int32_t High = std::numeric_limits<int32_t>::max();
    Scene scene;
    scene.SetOutput(High, Low);
    CHECK(scene.Damaged().Empty());
    scene.SetOutput(High, High);
    CHECK(scene.Damaged() == Region(Rectangle{0, 0, 16384, 16384}));
    scene.SetOutput(40, 30);

    const Surface plain = MakeSurface(100, 80, PixelFormat::Xrgb, 0x445566);
    const Surface glass = MakeSurface(100, 80, PixelFormat::PremultipliedArgb, 0xFF778899);
    const NodeId first = scene.Add(Layer::Normal);
    const NodeId second = scene.Add(Layer::Overlay);
    scene.SetSource(first, &plain);
    scene.SetSource(second, &glass);
    Surface target(40, 30);
    scene.Paint(&target);

    scene.Damage(first, Rectangle{High - 5, Low, High, High});
    scene.Damage(first, Rectangle{Low, Low, High, High});
    CHECK(scene.Damaged().Empty());
    scene.Damage(first, Rectangle{-5, -5, High, High});
    CHECK(scene.Damaged() == Region(Rectangle{0, 0, 40, 30}));
    scene.Paint(&target);
    scene.Damage(second, Rectangle{Low, 5, 3, Low});
    scene.Damage(second, Rectangle{-5, High, 20, 20});
    CHECK(scene.Damaged().Empty());

    scene.SetOpaque(second, Region(Rectangle{Low, Low, High, High}));
    scene.SetOpaque(second, Region(Rectangle{High - 1, High - 1, High, High}));
    scene.SetOpaque(second, Region(Rectangle{Low, 0, 5, 5}));
    scene.SetOpaque(second, Region());
    scene.Paint(&target);

    scene.SetPosition(first, Low, High);
    scene.SetPosition(second, High, Low);
    scene.Paint(&target);
    CHECK(scene.NodeAt(-16384, 16384) == first);
    CHECK(scene.NodeAt(-16384 + 99, 16384 + 79) == first);
    CHECK(scene.NodeAt(-16384 + 100, 16384) == 0);
    CHECK(scene.NodeAt(16384, -16384) == second);
    CHECK(scene.NodeAt(High, Low) == 0);
    CHECK(scene.NodeAt(Low, High) == 0);
    CHECK(scene.Covered(first));
    CHECK(scene.Covered(second));
    scene.SetPosition(first, High, High);
    scene.SetPosition(first, Low, Low);
    scene.Raise(first);
    scene.Remove(first);
    scene.Remove(second);
    scene.Paint(&target);
}

TEST_CASE("scene.large node: bigger than the output, and a target smaller than the output",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(20, 20);
    Surface large(1500, 900);
    for (int32_t y = 0; y < 900; ++y)
    {
        for (int32_t x = 0; x < 1500; ++x)
        {
            large.Pixels()[y * 1500 + x] = static_cast<uint32_t>(x * 3 + y * 5) & Mask24;
        }
    }
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &large);
    scene.SetPosition(node, -700, -300);
    Surface target(12, 16);
    const Region painted = scene.Paint(&target);
    CHECK(painted == Region(Rectangle{0, 0, 12, 16}));
    CHECK(scene.Damaged().Empty());
    CHECK(Pixel(target, 11, 15) == Pixel(large, 711, 315));
    CHECK(scene.NodeAt(0, 0) == node);

    Surface other(0, 0);
    scene.SetPosition(node, -701, -300);
    CHECK(scene.Paint(&other).Empty());
    CHECK_FALSE(scene.Damaged().Empty());
    Surface argb(20, 20, PixelFormat::PremultipliedArgb);
    CHECK(scene.Paint(&argb).Empty());
    CHECK(scene.Paint(nullptr).Empty());
    CHECK_FALSE(scene.Damaged().Empty());
}

TEST_CASE("scene.output: growing and shrinking repaint the whole new output", "[scene]")
{
    Scene scene;
    scene.SetOutput(6, 6);
    const Surface source = MakeSurface(10, 4, PixelFormat::Xrgb, 0x0A0B0C);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    Surface target(12, 12);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 3) == 0x0A0B0CU);
    CHECK(Pixel(target, 5, 5) == 0U);

    target.Fill(0x00FFFFFF);
    scene.SetOutput(12, 8);
    CHECK(scene.Damaged() == Region(Rectangle{0, 0, 12, 8}));
    scene.Paint(&target);
    CHECK(Pixel(target, 9, 3) == 0x0A0B0CU);
    CHECK(Pixel(target, 11, 3) == 0U);
    CHECK(Pixel(target, 5, 7) == 0U);
    CHECK(Pixel(target, 5, 8) == 0xFFFFFFU);

    scene.SetOutput(3, 2);
    CHECK(scene.Damaged() == Region(Rectangle{0, 0, 3, 2}));
    scene.Damage(node, Rectangle{0, 0, 10, 4});
    CHECK(scene.Damaged() == Region(Rectangle{0, 0, 3, 2}));
}

TEST_CASE("scene.ids: never zero, never reused while a node lives", "[scene]")
{
    Scene scene;
    std::vector<NodeId> ids;
    for (int index = 0; index < 50; ++index)
    {
        const NodeId id = scene.Add(Layer::Normal);
        CHECK(id != 0);
        CHECK(std::find(ids.begin(), ids.end(), id) == ids.end());
        ids.push_back(id);
        if (index % 3 == 0)
        {
            scene.Remove(ids[static_cast<size_t>(index / 2)]);
        }
    }
}

TEST_CASE("surface.view: a surface over memory it does not own", "[scene][graphics]")
{
    std::vector<uint32_t> memory(6 * 4, 0x00ABCDEF);
    {
        Surface view = Surface::View(memory.data(), 6, 4);
        CHECK(view.Valid());
        CHECK(view.Width() == 6);
        CHECK(view.Height() == 4);
        CHECK(view.Format() == PixelFormat::Xrgb);
        CHECK(view.Pixels() == memory.data());
        view.FillRectangle(1, 1, 2, 2, 0x00112233);
        CHECK(memory[1 * 6 + 1] == 0x00112233U);

        Surface copy(view);
        CHECK(copy.Valid());
        CHECK(copy.Pixels() != memory.data());
        copy.Fill(0x00010203);
        CHECK(memory[1 * 6 + 1] == 0x00112233U);
        CHECK(view.PixelAt(1, 1) == 0x00112233U);

        Surface moved(std::move(view));
        CHECK(moved.Pixels() == memory.data());
        CHECK_FALSE(view.Valid()); // NOLINT(bugprone-use-after-move)
        Surface assigned(2, 2);
        assigned = std::move(moved);
        CHECK(assigned.Pixels() == memory.data());
        CHECK_FALSE(moved.Valid()); // NOLINT(bugprone-use-after-move)

        Surface owning(3, 3);
        Surface other_copy(1, 1);
        other_copy = assigned;
        CHECK(other_copy.Pixels() != memory.data());
        CHECK(other_copy.Width() == 6);
        assigned =
            owning; // an owning copy replaces the view; the memory is neither freed nor written
        CHECK(assigned.Pixels() != memory.data());
        CHECK(assigned.Width() == 3);
    }
    for (const uint32_t pixel : memory)
    {
        CHECK((pixel == 0x00ABCDEFU || pixel == 0x00112233U));
    }
    CHECK(memory[0] == 0x00ABCDEFU);
    CHECK(memory[1 * 6 + 1] == 0x00112233U);
}

TEST_CASE("surface.view: assigning over a view, and an owner moved into a view's place",
          "[scene][graphics]")
{
    std::vector<uint32_t> memory(4 * 4, 7);
    Surface view = Surface::View(memory.data(), 4, 4, PixelFormat::PremultipliedArgb);
    CHECK(view.Format() == PixelFormat::PremultipliedArgb);
    view = Surface(5, 5);
    CHECK(view.Valid());
    CHECK(view.Width() == 5);
    CHECK(view.Pixels() != memory.data());
    view.Fill(9);
    for (const uint32_t pixel : memory)
    {
        CHECK(pixel == 7U);
    }
    // The owner's memory is freed when the view takes its place (ASan finds a leak or a double
    // free).
    Surface other = Surface::View(memory.data(), 4, 4);
    Surface owner(8, 8);
    owner = std::move(other);
    CHECK(owner.Pixels() == memory.data());
    owner = Surface(2, 2);
    CHECK(owner.Pixels() != memory.data());
    CHECK(memory[0] == 7U);
}

TEST_CASE("surface.view: invalid arguments give an invalid surface", "[scene][graphics]")
{
    std::vector<uint32_t> memory(16, 0);
    CHECK_FALSE(Surface::View(nullptr, 4, 4).Valid());
    CHECK_FALSE(Surface::View(memory.data(), 0, 4).Valid());
    CHECK_FALSE(Surface::View(memory.data(), 4, -1).Valid());
    CHECK_FALSE(Surface::View(memory.data(), 16385, 1).Valid());
    CHECK_FALSE(Surface::View(memory.data(), 1, 16385).Valid());
    Surface invalid = Surface::View(nullptr, 4, 4);
    Surface copy(invalid);
    CHECK_FALSE(copy.Valid());
    CHECK(memory[0] == 0U);
}

namespace
{

constexpr int32_t TargetWidth = 40;
constexpr int32_t TargetHeight = 30;
constexpr int32_t ExtremeLow = std::numeric_limits<int32_t>::min();
constexpr int32_t ExtremeHigh = std::numeric_limits<int32_t>::max();

int32_t ClampPosition(int32_t value)
{
    return std::clamp(value, -Region::Limit, Region::Limit);
}

// Random scene changes, the same ones applied to a Scene and to the model that says what its
// picture must be.
class Rig
{
public:
    explicit Rig(uint32_t seed) : m_random(seed), m_target(TargetWidth, TargetHeight)
    {
        static const int32_t Sizes[][2] = {{8, 6},   {8, 6},  {20, 14}, {20, 14},
                                           {40, 30}, {5, 28}, {33, 3},  {33, 3}};
        for (const auto& size : Sizes)
        {
            for (const PixelFormat format : {PixelFormat::Xrgb, PixelFormat::PremultipliedArgb})
            {
                m_pool.push_back(std::make_unique<Surface>(size[0], size[1], format));
                Randomize(*m_pool.back(), {0, 0, size[0], size[1]});
            }
        }
        SetOutput(TargetWidth, TargetHeight);
        m_target.Fill(0xFFC0FFEE);
        m_scene.Paint(&m_target);
    }

    void Step();
    void PaintAndCheck();

    Scene& GetScene()
    {
        return m_scene;
    }

private:
    int Below(int limit)
    {
        return static_cast<int>(m_random() % static_cast<uint32_t>(limit));
    }

    int32_t Coordinate(int32_t span)
    {
        const int kind = Below(40);
        if (kind == 0)
        {
            return ExtremeHigh - Below(3);
        }
        if (kind == 1)
        {
            return ExtremeLow + Below(3);
        }
        return Below(2 * span + 1) - span / 2;
    }

    Rectangle RandomRectangle(int32_t span)
    {
        const int32_t x = Coordinate(span);
        const int32_t y = Coordinate(span);
        const int32_t width = Coordinate(span);
        return {x, y, width, Coordinate(span)};
    }

    Region RandomRegion(int32_t span)
    {
        Region region;
        const int count = Below(4);
        for (int index = 0; index < count; ++index)
        {
            region.Add(RandomRectangle(span));
        }
        return region;
    }

    uint32_t RandomPixel(PixelFormat format);
    void Randomize(Surface& surface, const Rectangle& part);
    void SetOutput(int32_t width, int32_t height);
    void DamageUsers(const Surface* surface, const Rectangle& part, NodeId except);
    Surface* PickSource()
    {
        return m_pool[static_cast<size_t>(Below(static_cast<int>(m_pool.size())))].get();
    }

    std::mt19937 m_random;
    std::vector<std::unique_ptr<Surface>> m_pool;
    Scene m_scene;
    Model m_model;
    Surface m_target;
    int32_t m_output_width = 0;
    int32_t m_output_height = 0;
};

uint32_t Rig::RandomPixel(PixelFormat format)
{
    const uint32_t noise = m_random();
    if (format == PixelFormat::Xrgb)
    {
        return noise;
    }
    const uint32_t kind = m_random() % 8;
    if (kind == 7)
    {
        return noise; // colours above the alpha: ugly but harmless, and the same everywhere
    }
    const uint32_t alpha = kind < 3 ? 255 : (kind == 3 ? 0 : (noise >> 24));
    const auto channel = [&](int shift)
    { return (alpha == 0 ? 0 : ((noise >> shift) & 0xFFU) % (alpha + 1)) << shift; };
    return alpha << 24 | channel(16) | channel(8) | channel(0);
}

void Rig::Randomize(Surface& surface, const Rectangle& part)
{
    const int64_t bottom =
        std::min<int64_t>(static_cast<int64_t>(part.y) + part.height, surface.Height());
    const int64_t right =
        std::min<int64_t>(static_cast<int64_t>(part.x) + part.width, surface.Width());
    for (int64_t y = std::max(part.y, 0); y < bottom; ++y)
    {
        for (int64_t x = std::max(part.x, 0); x < right; ++x)
        {
            surface.Pixels()[y * surface.Width() + x] = RandomPixel(surface.Format());
        }
    }
}

void Rig::SetOutput(int32_t width, int32_t height)
{
    m_scene.SetOutput(width, height);
    m_output_width = width;
    m_output_height = height;
}

void Rig::DamageUsers(const Surface* surface, const Rectangle& part, NodeId except)
{
    for (const Spec& spec : m_model.nodes)
    {
        if (spec.source == surface && spec.id != except)
        {
            m_scene.Damage(spec.id, part);
        }
    }
}

void Rig::Step()
{
    const int action = Below(100);
    Spec* spec =
        m_model.nodes.empty()
            ? nullptr
            : &m_model.nodes[static_cast<size_t>(Below(static_cast<int>(m_model.nodes.size())))];
    const auto place = [&](const Spec& node)
    {
        size_t position = m_model.nodes.size();
        while (position > 0 && m_model.nodes[position - 1].layer > node.layer)
        {
            --position;
        }
        m_model.nodes.insert(m_model.nodes.begin() + static_cast<std::ptrdiff_t>(position), node);
    };
    if (action < 8 || spec == nullptr)
    {
        if (m_model.nodes.size() >= 9)
        {
            return;
        }
        Spec fresh;
        fresh.layer = static_cast<Layer>(Below(5));
        fresh.id = m_scene.Add(fresh.layer);
        place(fresh);
    }
    else if (action < 12)
    {
        m_scene.Remove(spec->id);
        m_model.nodes.erase(m_model.nodes.begin() + (spec - m_model.nodes.data()));
    }
    else if (action < 30)
    {
        if (Below(10) == 0)
        {
            m_scene.SetSource(spec->id, nullptr);
            spec->source = nullptr;
            return;
        }
        Surface* source = PickSource();
        const bool same_shape = spec->source != nullptr && source != spec->source &&
                                source->Width() == spec->source->Width() &&
                                source->Height() == spec->source->Height() &&
                                source->Format() == spec->source->Format();
        if (same_shape)
        {
            // The scene trusts that a source of the same size and format holds the same picture
            // unless Damage says otherwise; the users of the new source learn of the copy.
            std::memcpy(source->Pixels(), spec->source->Pixels(),
                        static_cast<size_t>(source->Width()) *
                            static_cast<size_t>(source->Height()) * sizeof(uint32_t));
            DamageUsers(source, {0, 0, source->Width(), source->Height()}, spec->id);
        }
        m_scene.SetSource(spec->id, source);
        spec->source = source;
    }
    else if (action < 42)
    {
        const int32_t x = Coordinate(30);
        const int32_t y = Coordinate(24);
        m_scene.SetPosition(spec->id, x, y);
        spec->x = ClampPosition(x);
        spec->y = ClampPosition(y);
    }
    else if (action < 52)
    {
        const Region region = RandomRegion(30);
        m_scene.SetOpaque(spec->id, region);
        spec->opaque = region;
    }
    else if (action < 62)
    {
        static const uint8_t Opacities[] = {0, 1, 100, 254, 255, 255, 255, 255};
        spec->opacity = Opacities[Below(8)];
        m_scene.SetOpacity(spec->id, spec->opacity);
    }
    else if (action < 70)
    {
        m_scene.Raise(spec->id);
        const Spec raised = *spec;
        m_model.nodes.erase(m_model.nodes.begin() + (spec - m_model.nodes.data()));
        place(raised);
    }
    else if (action < 92)
    {
        if (spec->source == nullptr)
        {
            return;
        }
        const Rectangle part = RandomRectangle(24);
        Surface* surface = nullptr;
        for (const auto& entry : m_pool)
        {
            if (entry.get() == spec->source)
            {
                surface = entry.get();
            }
        }
        Randomize(*surface, part);
        DamageUsers(surface, part, 0);
    }
    else if (action < 94)
    {
        const int32_t width = Below(6) == 0 ? Below(80) : TargetWidth - Below(8);
        const int32_t height = Below(6) == 0 ? Below(60) : TargetHeight - Below(8);
        SetOutput(width, height);
    }
}

void Rig::PaintAndCheck()
{
    const int32_t width = std::min(m_output_width, TargetWidth);
    const int32_t height = std::min(m_output_height, TargetHeight);
    Region expected = m_scene.Damaged();
    expected.Intersect(Rectangle{0, 0, width, height});
    const Region outside_output = m_scene.Damaged();
    CHECK(outside_output ==
          [&]
          {
              Region inside = outside_output;
              inside.Intersect(Rectangle{0, 0, m_output_width, m_output_height});
              return inside;
          }());

    const Surface before(m_target);
    const Region painted = m_scene.Paint(&m_target);
    REQUIRE(painted == expected);
    REQUIRE(m_scene.Damaged().Empty());
    for (int32_t y = 0; y < TargetHeight; ++y)
    {
        for (int32_t x = 0; x < TargetWidth; ++x)
        {
            if (!painted.Contains(x, y))
            {
                REQUIRE(m_target.PixelAt(x, y) == before.PixelAt(x, y));
            }
        }
    }

    Surface fresh = MakeSurface(TargetWidth, TargetHeight, PixelFormat::Xrgb, 0xFF123123);
    FullRepaint(m_scene, &fresh, m_output_width, m_output_height);
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            const uint32_t reference = m_model.Expected(x, y);
            REQUIRE(Pixel(fresh, x, y) == reference);
            REQUIRE(Pixel(m_target, x, y) == reference);
        }
    }
}

} // namespace

TEST_CASE("scene.random: 20000 changes, the incremental picture equals a full repaint (I1)",
          "[scene]")
{
    int changes = 0;
    for (uint32_t seed = 1; changes < 20000; ++seed)
    {
        Rig rig(seed);
        for (int step = 0; step < 400 && changes < 20000; ++step, ++changes)
        {
            rig.Step();
            if (step % 3 == 2)
            {
                rig.PaintAndCheck();
            }
        }
        rig.PaintAndCheck();
    }
}

TEST_CASE("scene.covered: agrees with what a full paint draws", "[scene]")
{
    std::mt19937 random(77);
    const auto below = [&](uint32_t limit) { return random() % limit; };
    for (int round = 0; round < 300; ++round)
    {
        struct Item
        {
            PixelFormat format;
            int32_t width;
            int32_t height;
            std::unique_ptr<Surface> normal;
            std::unique_ptr<Surface> inverse;
        };
        std::vector<Item> items;
        const int count = 2 + static_cast<int>(below(5));
        for (int index = 0; index < count; ++index)
        {
            Item item{below(2) == 0 ? PixelFormat::Xrgb : PixelFormat::PremultipliedArgb,
                      static_cast<int32_t>(2 + below(14)), static_cast<int32_t>(2 + below(10)),
                      nullptr, nullptr};
            item.normal = std::make_unique<Surface>(item.width, item.height, item.format);
            item.inverse = std::make_unique<Surface>(item.width, item.height, item.format);
            for (int32_t at = 0; at < item.width * item.height; ++at)
            {
                // Each channel 0 or full, alpha full: the inverse differs wherever it is drawn.
                const uint32_t bits = random() & 7U;
                const auto build = [&](uint32_t value)
                {
                    return 0xFF000000U | ((value & 4U) ? 0xFF0000U : 0U) |
                           ((value & 2U) ? 0x00FF00U : 0U) | ((value & 1U) ? 0x0000FFU : 0U);
                };
                item.normal->Pixels()[at] = build(bits);
                item.inverse->Pixels()[at] = build(~bits);
            }
        }
        Scene scene;
        scene.SetOutput(24, 16);
        std::vector<NodeId> ids;
        for (const Item& item : items)
        {
            const NodeId id = scene.Add(static_cast<Layer>(below(5)));
            ids.push_back(id);
            scene.SetSource(id, below(8) == 0 ? nullptr : item.normal.get());
            scene.SetPosition(id, static_cast<int32_t>(below(40)) - 10,
                              static_cast<int32_t>(below(30)) - 8);
            static const uint8_t Opacities[] = {0, 128, 255, 255, 255};
            scene.SetOpacity(id, Opacities[below(5)]);
            Region claim;
            for (uint32_t part = below(3); part > 0; --part)
            {
                claim.Add(Rectangle{
                    static_cast<int32_t>(below(16)) - 3, static_cast<int32_t>(below(12)) - 2,
                    static_cast<int32_t>(below(16)), static_cast<int32_t>(below(12))});
            }
            scene.SetOpaque(id, claim);
        }
        Surface base(24, 16);
        FullRepaint(scene, &base, 24, 16);
        const uint64_t passes = scene.VisibilityPasses();
        const std::vector<NodeId> visible = scene.VisibleNodes();
        CHECK(scene.VisibilityPasses() - passes == 1);
        CHECK(std::is_sorted(visible.begin(), visible.end()));
        for (size_t index = 0; index < ids.size(); ++index)
        {
            CHECK(std::binary_search(visible.begin(), visible.end(), ids[index]) ==
                  !scene.Covered(ids[index]));
        }
        for (size_t index = 0; index < ids.size(); ++index)
        {
            Scene changed = scene;
            changed.SetSource(ids[index], items[index].inverse.get());
            Surface picture(24, 16);
            FullRepaint(changed, &picture, 24, 16);
            const bool differs = !SamePicture(base, picture, 24, 16);
            INFO("round " << round << " node " << index);
            CHECK(scene.Covered(ids[index]) == !differs);
        }
    }
}

TEST_CASE("scene.damage: single pixels all over a node never keep more than the cap, and paint",
          "[scene][robust]")
{
    Scene scene;
    scene.SetOutput(400, 300);
    const NodeId node = scene.Add(Layer::Normal);
    Surface source = MakeSurface(400, 300, PixelFormat::Xrgb, 0x00336699U);
    scene.SetSource(node, &source);
    Surface target(400, 300, PixelFormat::Xrgb);
    scene.Paint(&target);

    std::mt19937 random(5);
    size_t most = 0;
    for (int round = 0; round < 20000; ++round)
    {
        const auto x = static_cast<int32_t>(random() % 400);
        const auto y = static_cast<int32_t>(random() % 300);
        scene.Damage(node, Rectangle{x, y, 1, 1});
        most = std::max(most, scene.Damaged().RectangleCount());
        REQUIRE(scene.Damaged().Contains(x, y));
    }
    CHECK(most <= Scene::MaxDamageRectangles + 1);
    const Region painted = scene.Paint(&target);
    CHECK(painted.Bounds().width > 300);
    CHECK(scene.Damaged().Empty());
}

// ---- layers, painters, shapes, windows, rounded corners, snapshots (M40 A1a) ------------------

namespace
{

// Fills whatever clip it is given; keeps what it was asked for.
class FillPainter : public NodePainter
{
public:
    explicit FillPainter(Color color) : m_color(color) {}

    void Paint(Canvas& canvas) const override
    {
        const Rectangle clip = canvas.Clip();
        clips.push_back(clip);
        origins.emplace_back(canvas.OriginX(), canvas.OriginY());
        canvas.FillRectangle({static_cast<int32_t>(clip.x - canvas.OriginX()),
                              static_cast<int32_t>(clip.y - canvas.OriginY()), clip.width,
                              clip.height},
                             m_color);
    }

    mutable std::vector<Rectangle> clips;
    mutable std::vector<std::pair<int64_t, int64_t>> origins;

private:
    Color m_color;
};

bool Inside(const Rectangle& part, const Region& region)
{
    Region rest(part);
    rest.Subtract(region);
    return rest.Empty();
}

Region Translated(Region region, int32_t dx, int32_t dy)
{
    region.Translate(dx, dy);
    return region;
}

// A frame's shape: the rectangle less a hole, as a window's decoration has.
Region HollowFrame(int32_t width, int32_t height, int32_t border)
{
    Region shape(Rectangle{0, 0, width, height});
    shape.Subtract(Rectangle{border, border, width - 2 * border, height - 2 * border});
    return shape;
}

uint32_t Distinct(int32_t x, int32_t y)
{
    return 0xFF000000U | static_cast<uint32_t>((x * 37 + 11) & 0xFF) << 16 |
           static_cast<uint32_t>((y * 53 + 7) & 0xFF) << 8 | static_cast<uint32_t>((x ^ y) & 0xFF);
}

Surface DistinctSurface(int32_t width, int32_t height)
{
    Surface surface(width, height, PixelFormat::Xrgb);
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            surface.Pixels()[y * width + x] = Distinct(x, y);
        }
    }
    return surface;
}

void CheckFullRepaint(const Scene& scene, const Surface& target, int32_t width, int32_t height)
{
    Surface fresh = MakeSurface(target.Width(), target.Height(), PixelFormat::Xrgb, 0xFF123123);
    FullRepaint(scene, &fresh, width, height);
    CHECK(SamePicture(target, fresh, std::min(width, target.Width()),
                      std::min(height, target.Height())));
}

} // namespace

TEST_CASE("scene.layers: five layers stack in order, Effect is never hit, Raise stays in its layer",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(10, 10);
    const Surface red = MakeSurface(10, 10, PixelFormat::Xrgb, 0xFF0000);
    const Surface green = MakeSurface(10, 10, PixelFormat::Xrgb, 0x00FF00);
    const Surface blue = MakeSurface(10, 10, PixelFormat::Xrgb, 0x0000FF);
    const Surface grey = MakeSurface(10, 10, PixelFormat::Xrgb, 0x808080);
    const Surface white = MakeSurface(10, 10, PixelFormat::Xrgb, 0xFFFFFF);
    const NodeId top = scene.Add(Layer::Top);
    const NodeId normal = scene.Add(Layer::Normal);
    const NodeId effect = scene.Add(Layer::Effect);
    const NodeId overlay = scene.Add(Layer::Overlay);
    const NodeId background = scene.Add(Layer::Background);
    scene.SetSource(top, &white);
    scene.SetSource(normal, &red);
    scene.SetSource(effect, &green);
    scene.SetSource(overlay, &blue);
    scene.SetSource(background, &grey);
    Surface target(10, 10);

    scene.Paint(&target);
    CHECK(Pixel(target, 5, 5) == 0xFFFFFFU);
    CHECK(scene.NodeAt(5, 5) == top);
    scene.SetVisible(top, false);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 5) == 0x0000FFU);
    CHECK(scene.NodeAt(5, 5) == overlay);
    scene.Remove(overlay);
    scene.Paint(&target);
    // Effect is drawn above Normal but never hit.
    CHECK(Pixel(target, 5, 5) == 0x00FF00U);
    CHECK(scene.NodeAt(5, 5) == normal);
    scene.Raise(normal);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 5) == 0x00FF00U);
    scene.Raise(effect);
    scene.SetVisible(top, true);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 5) == 0xFFFFFFU);
    scene.Remove(top);
    scene.Remove(normal);
    CHECK(scene.NodeAt(5, 5) == 0);
    CHECK(Pixel(target, 5, 5) == 0xFFFFFFU);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 5) == 0x00FF00U);
}

TEST_CASE("scene.painter: called once per visible rectangle, with the node's origin and a clip",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(20, 10);
    const Surface ground = MakeSurface(20, 10, PixelFormat::Xrgb, 0x202020);
    const FillPainter painter(Rgb(255, 0, 0));
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetPainter(node, &painter, 8, 5);
    scene.SetPosition(node, 3, 2);
    Surface target(20, 10);
    scene.Paint(&target);

    REQUIRE(painter.clips.size() == 1);
    CHECK(painter.clips[0].x == 3);
    CHECK(painter.clips[0].y == 2);
    CHECK(painter.clips[0].width == 8);
    CHECK(painter.clips[0].height == 5);
    CHECK(painter.origins[0] == std::make_pair<int64_t, int64_t>(3, 2));
    CHECK(Pixel(target, 3, 2) == 0xFF0000U);
    CHECK(Pixel(target, 10, 6) == 0xFF0000U);
    CHECK(Pixel(target, 11, 6) == 0x202020U);
    CHECK(Pixel(target, 2, 2) == 0x202020U);

    painter.clips.clear();
    scene.Damage(node, Rectangle{1, 1, 2, 2});
    scene.Paint(&target);
    REQUIRE(painter.clips.size() == 1);
    CHECK(painter.clips[0].x == 4);
    CHECK(painter.clips[0].y == 3);
    CHECK(painter.clips[0].width == 2);
    CHECK(painter.clips[0].height == 2);

    // Damage outside the node asks for nothing.
    painter.clips.clear();
    scene.Damage(node, Rectangle{20, 20, 3, 3});
    scene.Paint(&target);
    CHECK(painter.clips.empty());

    // The same painter and size keep the damage; another size damages old and new.
    scene.SetPainter(node, &painter, 8, 5);
    CHECK(scene.Damaged().Empty());
    scene.SetPainter(node, &painter, 4, 3);
    CHECK(scene.Damaged() == Region(Rectangle{3, 2, 8, 5}));
    scene.Paint(&target);
    CHECK(Pixel(target, 10, 6) == 0x202020U);
    scene.SetPainter(node, nullptr, 4, 3);
    CHECK(scene.Damaged() == Region(Rectangle{3, 2, 4, 3}));
    scene.Paint(&target);
    CHECK(scene.NodeAt(4, 3) == 0);
    CHECK(Pixel(target, 4, 3) == 0x202020U);
}

TEST_CASE("scene.painter: opaque only by its claim, which hides what is below it", "[scene]")
{
    Scene scene;
    scene.SetOutput(12, 6);
    const Surface under = MakeSurface(4, 3, PixelFormat::Xrgb, 0x00FF00);
    const FillPainter glass(WithAlpha(Rgb(255, 0, 0), 128));
    const NodeId lower = scene.Add(Layer::Normal);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(lower, &under);
    scene.SetPosition(lower, 4, 3);
    scene.SetPainter(node, &glass, 12, 6);
    Surface target(12, 6);
    scene.Paint(&target);
    CHECK_FALSE(scene.Covered(lower));
    const uint32_t over_green = MixPixel(0x00FF00, 0xFF0000, 128);
    const uint32_t over_black = MixPixel(0, 0xFF0000, 128);
    CHECK(Pixel(target, 5, 4) == over_green);
    CHECK(Pixel(target, 0, 0) == over_black);

    scene.SetOpaque(node, Region(Rectangle{0, 0, 6, 6}));
    CHECK_FALSE(scene.Covered(lower));
    scene.SetOpaque(node, Region(Rectangle{0, 0, 12, 6}));
    CHECK(scene.Covered(lower));
    scene.Paint(&target);
    // What the claim hides is not drawn, and what the painter blends goes over black.
    CHECK(Pixel(target, 5, 4) == over_black);
    CHECK(scene.NodeAt(5, 4) == node);
    CheckFullRepaint(scene, target, 12, 6);

    // A painter ignores the node's opacity, so it keeps its claim and is never fully transparent.
    scene.SetOpacity(node, 0);
    CHECK(scene.Covered(lower));
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 4) == over_black);
    CHECK(scene.NodeAt(5, 4) == node);
}

TEST_CASE("scene.painter: a source and a painter replace each other, the painter cannot widen its "
          "clip",
          "[scene]")
{
    class Rogue : public NodePainter
    {
    public:
        void Paint(Canvas& canvas) const override
        {
            for (int count = 0; count < 40; ++count)
            {
                canvas.Restore();
            }
            canvas.Translate(-5, -5);
            canvas.FillRectangle({-1000, -1000, 4000, 4000}, Rgb(1, 2, 3));
        }
    };
    const Rogue rogue;
    const Surface source = MakeSurface(4, 4, PixelFormat::Xrgb, 0x778899);
    Scene scene;
    scene.SetOutput(16, 16);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetPosition(node, 6, 6);
    Surface target = MakeSurface(16, 16, PixelFormat::Xrgb, 0xFFABCDEF);
    scene.SetPainter(node, &rogue, 4, 4);
    scene.Paint(&target);
    for (int32_t y = 0; y < 16; ++y)
    {
        for (int32_t x = 0; x < 16; ++x)
        {
            const bool inside = x >= 6 && x < 10 && y >= 6 && y < 10;
            CHECK(Pixel(target, x, y) == (inside ? 0x010203U : 0U));
        }
    }

    scene.SetSource(node, &source);
    CHECK(scene.Damaged() == Region(Rectangle{6, 6, 4, 4}));
    scene.Paint(&target);
    CHECK(Pixel(target, 7, 7) == 0x778899U);
    scene.SetPainter(node, &rogue, 4, 4);
    scene.Paint(&target);
    CHECK(Pixel(target, 7, 7) == 0x010203U);
    scene.SetSource(node, nullptr);
    scene.Paint(&target);
    CHECK(Pixel(target, 7, 7) == 0U);
    CHECK(scene.NodeAt(7, 7) == 0);
}

TEST_CASE("scene.shape: a moved hollow frame damages its old and new shape only (I3)", "[scene]")
{
    Scene scene;
    scene.SetOutput(40, 30);
    const Surface ground = MakeSurface(40, 30, PixelFormat::Xrgb, 0x303030);
    const Surface inner = MakeSurface(14, 8, PixelFormat::Xrgb, 0x40A0E0);
    const FillPainter frame(Rgb(200, 200, 0));
    const NodeId background = scene.Add(Layer::Background);
    const NodeId outline = scene.Add(Layer::Normal);
    const NodeId content = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    const Region shape = HollowFrame(20, 12, 3);
    scene.SetPainter(outline, &frame, 20, 12);
    scene.SetShape(outline, &shape);
    scene.SetPosition(outline, 5, 4);
    scene.SetSource(content, &inner);
    scene.SetPosition(content, 8, 7);
    Surface target(40, 30);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 4) == 0xC8C800U);
    CHECK(Pixel(target, 9, 8) == 0x40A0E0U);
    CHECK(Pixel(target, 6, 5) == 0xC8C800U);
    // The hole of a frame without content shows what is below.
    scene.SetVisible(content, false);
    scene.Paint(&target);
    CHECK(Pixel(target, 12, 9) == 0x303030U);
    scene.SetVisible(content, true);
    scene.Paint(&target);

    scene.SetPosition(outline, 6, 4);
    Region expected = Translated(shape, 5, 4);
    expected.Add(Translated(shape, 6, 4));
    CHECK(scene.Damaged() == expected);
    CHECK(scene.Damaged() != Region(Rectangle{5, 4, 21, 12}));
    scene.Paint(&target);
    CheckFullRepaint(scene, target, 40, 30);

    // Changing the shape damages what changed in it, and none of what is drawn alike in both.
    const Region wider = HollowFrame(20, 12, 5);
    scene.SetShape(outline, &wider);
    Region changed = Translated(wider, 6, 4);
    changed.Subtract(Translated(shape, 6, 4));
    CHECK(scene.Damaged() == changed);
    scene.Paint(&target);
    CheckFullRepaint(scene, target, 40, 30);

    // No shape restores the rectangle; the rectangle's hole is painted again.
    scene.SetVisible(content, false);
    scene.Paint(&target);
    CHECK(Pixel(target, 12, 9) == 0x303030U);
    scene.SetShape(outline, nullptr);
    CHECK(scene.Damaged() == Region(Rectangle{6 + 5, 4 + 5, 10, 2}));
    scene.Paint(&target);
    CHECK(Pixel(target, 12, 9) == 0xC8C800U);
    CheckFullRepaint(scene, target, 40, 30);
}

TEST_CASE("scene.shape: bounds painting, opacity, hit tests and the opaque claim", "[scene]")
{
    Scene scene;
    scene.SetOutput(30, 20);
    const Surface ground = MakeSurface(30, 20, PixelFormat::Xrgb, 0x101010);
    const Surface ring = MakeSurface(30, 20, PixelFormat::Xrgb, 0xAA5500);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetSource(node, &ring);
    Region shape = HollowFrame(30, 20, 4);
    shape.Add(Rectangle{-10, -10, 12, 12});
    shape.Add(Rectangle{25, 15, 40, 40});
    scene.SetShape(node, &shape);
    Surface target(30, 20);
    scene.Paint(&target);
    CHECK(Pixel(target, 0, 0) == 0xAA5500U);
    CHECK(Pixel(target, 3, 10) == 0xAA5500U);
    CHECK(Pixel(target, 4, 10) == 0x101010U);
    CHECK(Pixel(target, 29, 19) == 0xAA5500U);
    CHECK(scene.NodeAt(3, 10) == node);
    CHECK(scene.NodeAt(4, 10) == 0);
    CHECK(scene.NodeAt(-1, -1) == 0);
    CHECK(scene.NodeAt(29, 19) == node);
    CHECK(scene.NodeAt(30, 19) == 0);
    // The XRGB node is opaque, but only where it is drawn.
    CHECK_FALSE(scene.Covered(background));
    scene.SetShape(node, nullptr);
    CHECK(scene.Covered(background));
    scene.SetShape(node, &shape);

    // A shape of nothing hides the node, and damages what it showed.
    const Region nothing;
    scene.Paint(&target);
    scene.SetShape(node, &nothing);
    Region drawn = shape;
    drawn.Intersect(Rectangle{0, 0, 30, 20});
    CHECK(scene.Damaged() == drawn);
    scene.Paint(&target);
    CHECK(Pixel(target, 0, 0) == 0x101010U);
    CHECK(scene.NodeAt(0, 0) == 0);
    CHECK(scene.Covered(node));
}

TEST_CASE("scene.shape: more rectangles than the limit become the bounds", "[scene]")
{
    Scene scene;
    scene.SetOutput(1200, 4);
    const Surface ring = MakeSurface(1200, 4, PixelFormat::Xrgb, 0xAA5500);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &ring);
    Region comb;
    for (int32_t index = 0; index < static_cast<int32_t>(Scene::MaximumShapeRectangles); ++index)
    {
        comb.Add(Rectangle{index * 2, 0, 1, 4});
    }
    REQUIRE(comb.RectangleCount() == Scene::MaximumShapeRectangles);
    Surface target(1200, 4);
    scene.Paint(&target);
    scene.SetShape(node, &comb);
    scene.Paint(&target);
    CHECK(scene.NodeAt(2, 1) == node);
    CHECK(scene.NodeAt(1, 1) == 0);

    comb.Add(Rectangle{1000, 0, 1, 4});
    REQUIRE(comb.RectangleCount() == Scene::MaximumShapeRectangles + 1);
    scene.SetShape(node, &comb);
    scene.Paint(&target);
    CHECK(scene.NodeAt(1, 1) == node);
    CHECK(scene.NodeAt(1000, 3) == node);
    CHECK(scene.NodeAt(1001, 3) == 0);
}

TEST_CASE("scene.window: a window of the source from an offset, and what it does not cover",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(30, 20);
    const Surface ground = MakeSurface(30, 20, PixelFormat::Xrgb, 0x101010);
    const Surface source = DistinctSurface(6, 6);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetSource(node, &source);
    scene.SetPosition(node, 5, 5);
    Surface target(30, 20);
    scene.Paint(&target);

    scene.SetSourceOffset(node, 2, 1, 3, 4);
    CHECK(scene.Damaged() == Region(Rectangle{5, 5, 6, 6}));
    scene.Paint(&target);
    for (int32_t y = 0; y < 8; ++y)
    {
        for (int32_t x = 0; x < 8; ++x)
        {
            const bool inside = x < 3 && y < 4;
            CHECK(Pixel(target, 5 + x, 5 + y) ==
                  (inside ? Pixel(source, 2 + x, 1 + y) : 0x101010U));
        }
    }
    CHECK(scene.NodeAt(7, 8) == node);
    CHECK(scene.NodeAt(8, 8) == 0);
    CHECK(scene.NodeAt(7, 9) == 0);
    scene.SetSourceOffset(node, 2, 1, 3, 4);
    CHECK(scene.Damaged().Empty());

    // A window larger than the source and starting before it: the source is drawn where it is.
    scene.SetSourceOffset(node, -2, -1, 10, 8);
    Region both(Rectangle{5, 5, 3, 4});
    both.Add(Rectangle{7, 6, 6, 6});
    CHECK(scene.Damaged() == both);
    scene.Paint(&target);
    CHECK(Pixel(target, 5, 5) == 0x101010U);
    CHECK(Pixel(target, 7, 6) == Pixel(source, 0, 0));
    CHECK(Pixel(target, 12, 11) == Pixel(source, 5, 5));
    CHECK(Pixel(target, 13, 11) == 0x101010U);
    CHECK(scene.NodeAt(6, 5) == 0);
    CHECK(scene.NodeAt(7, 6) == node);
    CHECK(scene.NodeAt(12, 11) == node);
    CHECK(scene.NodeAt(12, 12) == 0);
    CheckFullRepaint(scene, target, 30, 20);

    // The window stays when the source is replaced by one of another size.
    const Surface other = DistinctSurface(3, 3);
    scene.SetSource(node, &other);
    scene.Paint(&target);
    CHECK(Pixel(target, 7, 6) == Pixel(other, 0, 0));
    CHECK(Pixel(target, 9, 8) == Pixel(other, 2, 2));
    CHECK(Pixel(target, 10, 8) == 0x101010U);
    // Damage is in the window's coordinates.
    scene.Damage(node, Rectangle{2, 1, 1, 1});
    CHECK(scene.Damaged() == Region(Rectangle{7, 6, 1, 1}));

    // An empty window draws nothing.
    scene.Paint(&target);
    scene.SetSourceOffset(node, 0, 0, 0, 5);
    scene.Paint(&target);
    CHECK(Pixel(target, 7, 6) == 0x101010U);
    CHECK(scene.NodeAt(7, 6) == 0);
}

TEST_CASE("scene.window: its opaque area is what the window and the source cover", "[scene]")
{
    Scene scene;
    scene.SetOutput(30, 20);
    const Surface ground = MakeSurface(30, 20, PixelFormat::Xrgb, 0x101010);
    const Surface small = MakeSurface(4, 4, PixelFormat::Xrgb, 0x808080);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetSource(node, &small);
    scene.SetPosition(node, 2, 2);
    scene.SetSourceOffset(node, -3, 0, 10, 4);
    Surface target(30, 20);
    scene.Paint(&target);
    // The window is 10 wide, the source covers x 3 to 6 of it. The rest is not opaque.
    CHECK(Pixel(target, 5 + 0, 2) == 0x808080U);
    CHECK(Pixel(target, 2 + 9, 2) == 0x101010U);
    CHECK_FALSE(scene.Covered(background));
    CheckFullRepaint(scene, target, 30, 20);
}

TEST_CASE("scene.radius: the bottom corners blend the saved pixels back with the inverse coverage",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(24, 24);
    const Surface ground = MakeSurface(20, 20, PixelFormat::Xrgb, 0x0000C0);
    const Surface sheet = MakeSurface(20, 20, PixelFormat::Xrgb, 0xFFE0A0);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetPosition(background, 2, 2);
    scene.SetSource(node, &sheet);
    scene.SetPosition(node, 2, 2);
    Surface target(24, 24);
    scene.Paint(&target);
    CHECK(scene.Covered(background));
    scene.SetBottomRadius(node, 6);
    CHECK_FALSE(scene.Covered(background));
    CHECK(scene.Damaged() ==
          []
          {
              Region squares(Rectangle{2, 16, 6, 6});
              squares.Add(Rectangle{16, 16, 6, 6});
              return squares;
          }());
    scene.Paint(&target);

    uint8_t row[6];
    for (int32_t corner_row = 0; corner_row < 6; ++corner_row)
    {
        ComputeCornerRow(6, corner_row, row);
        for (int32_t column = 0; column < 6; ++column)
        {
            const int32_t y = 2 + 20 - 1 - corner_row;
            const uint32_t expected = MixPixel(0x0000C0, 0xFFE0A0, row[column]);
            CHECK(Pixel(target, 2 + column, y) == expected);
            CHECK(Pixel(target, 2 + 19 - column, y) == expected);
        }
    }
    CHECK(Pixel(target, 2, 2) == 0xFFE0A0U);
    CHECK(Pixel(target, 21, 2) == 0xFFE0A0U);
    CHECK(Pixel(target, 2, 21) == 0x0000C0U);
    CheckFullRepaint(scene, target, 24, 24);

    scene.SetBottomRadius(node, 0);
    CHECK(scene.Covered(background));
}

TEST_CASE(
    "scene.radius: the corner squares leave the opaque claim, and nothing hides what is below",
    "[scene]")
{
    Scene scene;
    scene.SetOutput(24, 24);
    const Surface ground = MakeSurface(20, 20, PixelFormat::Xrgb, 0x0000C0);
    const Surface glass = MakeSurface(20, 20, PixelFormat::PremultipliedArgb, 0xFFE0A0A0);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetPosition(background, 2, 2);
    scene.SetSource(node, &glass);
    scene.SetPosition(node, 2, 2);
    scene.SetOpaque(node, Region(Rectangle{0, 0, 20, 20}));
    scene.SetBottomRadius(node, 6);
    Surface target(24, 24);
    scene.Paint(&target);
    CHECK_FALSE(scene.Covered(background));
    // The corner pixel whose coverage is 0 shows the background, which was drawn below it.
    CHECK(Pixel(target, 2, 21) == 0x0000C0U);
    CHECK(Pixel(target, 21, 21) == 0x0000C0U);
    CheckFullRepaint(scene, target, 24, 24);
    // Further in, the claim holds and the background is not drawn at all.
    CHECK(Pixel(target, 12, 12) == 0xE0A0A0U);

    // The squares come back into a claimed painter's area as well: a painter takes no radius.
    const FillPainter painter(Rgb(9, 9, 9));
    scene.SetPainter(node, &painter, 20, 20);
    scene.SetOpaque(node, Region(Rectangle{0, 0, 20, 20}));
    scene.Paint(&target);
    CHECK(Pixel(target, 2, 21) == 0x090909U);
    CHECK(scene.Covered(background));
}

TEST_CASE("scene.radius: clamped to 0 to 16, half the width and the height", "[scene]")
{
    Scene scene;
    scene.SetOutput(60, 60);
    const Surface ground = MakeSurface(60, 60, PixelFormat::Xrgb, 0);
    const Surface tall = MakeSurface(10, 30, PixelFormat::Xrgb, 0xFFFFFF);
    const Surface flat = MakeSurface(40, 4, PixelFormat::Xrgb, 0xFFFFFF);
    const Surface wide = MakeSurface(50, 50, PixelFormat::Xrgb, 0xFFFFFF);
    const NodeId background = scene.Add(Layer::Background);
    const NodeId first = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    scene.SetSource(first, &tall);
    Surface target(60, 60);
    // The bottom row of the node is row 0 of the corner's coverage.
    const auto corner_pixel = [&](int32_t effective, int32_t, int32_t row, int32_t column)
    {
        std::vector<uint8_t> line(static_cast<size_t>(effective));
        ComputeCornerRow(effective, row, line.data());
        return MixPixel(0, 0xFFFFFF, line[static_cast<size_t>(column)]);
    };

    scene.SetBottomRadius(first, 1000);
    scene.Paint(&target);
    // 10 wide: half the width, 5.
    CHECK(Pixel(target, 0, 29) == corner_pixel(5, 30, 0, 0));
    CHECK(Pixel(target, 1, 28) == corner_pixel(5, 30, 1, 1));
    CHECK(Pixel(target, 0, 24) == 0xFFFFFFU);

    scene.SetSource(first, &flat);
    scene.Paint(&target);
    // 4 high: the whole height, 4, within half the width.
    CHECK(Pixel(target, 0, 3) == corner_pixel(4, 4, 0, 0));
    CHECK(Pixel(target, 3, 0) == 0xFFFFFFU);
    CHECK(Pixel(target, 36, 3) == corner_pixel(4, 4, 0, 3));

    scene.SetSource(first, &wide);
    scene.Paint(&target);
    // 16 at most.
    CHECK(Pixel(target, 0, 49) == corner_pixel(16, 50, 0, 0));
    CHECK(Pixel(target, 0, 33) == 0xFFFFFFU);
    CHECK(Pixel(target, 0, 34) == corner_pixel(16, 50, 15, 0));

    scene.SetBottomRadius(first, -5);
    scene.Paint(&target);
    CHECK(Pixel(target, 0, 49) == 0xFFFFFFU);
    scene.SetBottomRadius(first, std::numeric_limits<int32_t>::min());
    scene.SetBottomRadius(first, std::numeric_limits<int32_t>::max());
    scene.Paint(&target);
    CHECK(Pixel(target, 0, 49) == corner_pixel(16, 50, 0, 0));
}

TEST_CASE("scene.radius: a hit test misses the pixels the corner does not cover", "[scene]")
{
    Scene scene;
    scene.SetOutput(30, 30);
    const Surface sheet = MakeSurface(20, 20, PixelFormat::Xrgb, 0xFFFFFF);
    const Surface behind = MakeSurface(30, 30, PixelFormat::Xrgb, 0x123456);
    const NodeId below = scene.Add(Layer::Normal);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(below, &behind);
    scene.SetSource(node, &sheet);
    scene.SetPosition(node, 4, 3);
    scene.SetBottomRadius(node, 8);
    int uncovered = 0;
    uint8_t row[8];
    for (int32_t corner_row = 0; corner_row < 8; ++corner_row)
    {
        ComputeCornerRow(8, corner_row, row);
        for (int32_t column = 0; column < 8; ++column)
        {
            const int32_t y = 3 + 19 - corner_row;
            const NodeId expected = row[column] == 0 ? below : node;
            uncovered += row[column] == 0 ? 2 : 0;
            CHECK(scene.NodeAt(4 + column, y) == expected);
            CHECK(scene.NodeAt(4 + 19 - column, y) == expected);
        }
    }
    CHECK(uncovered > 0);
    CHECK(scene.NodeAt(4, 3) == node);
    CHECK(scene.NodeAt(4, 3 + 11) == node);
}

TEST_CASE("scene.visible: a node that is not visible is not drawn, not hit and keeps its state",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(10, 10);
    const Surface ground = MakeSurface(10, 10, PixelFormat::Xrgb, 0x111111);
    const Surface sheet = MakeSurface(6, 6, PixelFormat::Xrgb, 0x999999);
    const FillPainter painter(Rgb(1, 2, 3));
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    const NodeId painted = scene.Add(Layer::Overlay);
    scene.SetSource(background, &ground);
    scene.SetSource(node, &sheet);
    scene.SetPosition(node, 2, 2);
    scene.SetPainter(painted, &painter, 2, 2);
    Surface target(10, 10);
    scene.Paint(&target);

    scene.SetVisible(node, false);
    CHECK(scene.Damaged() == Region(Rectangle{2, 2, 6, 6}));
    scene.Paint(&target);
    CHECK(Pixel(target, 4, 4) == 0x111111U);
    CHECK(scene.NodeAt(4, 4) == 0);
    CHECK(scene.Covered(node));
    scene.SetVisible(node, false);
    CHECK(scene.Damaged().Empty());
    scene.SetPosition(node, 3, 3);
    scene.SetVisible(node, true);
    scene.Paint(&target);
    CHECK(Pixel(target, 4, 4) == 0x999999U);
    CHECK(scene.NodeAt(4, 4) == node);

    scene.SetVisible(painted, false);
    scene.Paint(&target);
    CHECK(Pixel(target, 0, 0) == 0x111111U);
    CHECK(scene.NodeAt(0, 0) == 0);
}

TEST_CASE("scene.limits: the new calls clamp, never overflow and ignore unknown nodes", "[scene]")
{
    constexpr int32_t Low = std::numeric_limits<int32_t>::min();
    constexpr int32_t High = std::numeric_limits<int32_t>::max();
    Scene scene;
    scene.SetOutput(16, 16);
    const Surface ground = MakeSurface(16, 16, PixelFormat::Xrgb, 0x222222);
    const Surface sheet = MakeSurface(8, 8, PixelFormat::Xrgb, 0xEEEEEE);
    const FillPainter painter(Rgb(5, 6, 7));
    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    const NodeId painted = scene.Add(Layer::Top);
    scene.SetSource(background, &ground);
    scene.SetSource(node, &sheet);
    Surface target(16, 16);
    scene.Paint(&target);

    for (const NodeId unknown : {NodeId{0}, NodeId{99}, node + 100})
    {
        scene.SetPainter(unknown, &painter, 4, 4);
        scene.SetShape(unknown, nullptr);
        scene.SetSourceOffset(unknown, 1, 2, 3, 4);
        scene.SetBottomRadius(unknown, 4);
        scene.SetVisible(unknown, false);
    }
    CHECK(scene.Damaged().Empty());

    scene.SetPainter(painted, &painter, High, Low);
    scene.SetPainter(painted, &painter, Low, High);
    scene.SetPainter(painted, &painter, High, High);
    scene.SetPosition(painted, High, Low);
    scene.SetPosition(painted, Low, Low);
    scene.SetPosition(painted, -Region::Limit / 2, -Region::Limit / 2);
    const Region extreme(Rectangle{100, 100, High, High});
    scene.SetShape(painted, &extreme);
    scene.SetOpaque(painted, extreme);
    scene.SetSourceOffset(node, Low, Low, Low, Low);
    scene.SetSourceOffset(node, High, High, High, High);
    scene.SetSourceOffset(node, Low, High, 0, High);
    scene.SetSourceOffset(node, -4, -4, High, High);
    scene.SetBottomRadius(node, High);
    scene.Damage(painted, Rectangle{Low, Low, High, High});
    scene.Damage(node, Rectangle{High, High, High, High});
    scene.Paint(&target);
    CHECK(scene.NodeAt(High, High) == 0);
    CHECK(scene.NodeAt(Low, Low) == 0);
    CHECK(scene.NodeAt(High, Low) == 0);
    CHECK(scene.NodeAt(0, 0) == painted);
    CHECK(scene.NodeAt(Region::Limit / 2 - 1, Region::Limit / 2 - 1) == painted);
    CHECK(scene.NodeAt(Region::Limit / 2, 0) == 0);
    CHECK(scene.NodeAt(-Region::Limit / 2 + 99, 0) == 0);
    CHECK(scene.NodeAt(-Region::Limit / 2 + 100, -Region::Limit / 2 + 100) == painted);
    CHECK(Pixel(target, 5, 5) == 0x050607U);

    scene.SetPainter(painted, &painter, 0, 0);
    scene.SetPainter(painted, &painter, 5, -5);
    scene.Paint(&target);
    CHECK(scene.NodeAt(0, 0) == 0);
    CHECK(scene.NodeAt(4, 4) == node);
    CHECK(Pixel(target, 5, 5) == 0xEEEEEEU);
    scene.SetSourceOffset(node, -4, -4, 0, 0);
    CHECK(scene.NodeAt(4, 4) == 0);
}

TEST_CASE("scene.snapshot: named nodes, bottom to top, over transparency, in a surface of its own",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(20, 12);
    const Surface ground = MakeSurface(20, 12, PixelFormat::Xrgb, 0x303030);
    auto lower_pixels = std::make_unique<Surface>(MakeSurface(8, 6, PixelFormat::Xrgb, 0x204060));
    const Surface glass = MakeSurface(6, 4, PixelFormat::PremultipliedArgb, 0x80800000);
    const FillPainter painter(Rgb(0, 255, 0));
    const NodeId background = scene.Add(Layer::Background);
    const NodeId lower = scene.Add(Layer::Normal);
    const NodeId upper = scene.Add(Layer::Overlay);
    const NodeId stripe = scene.Add(Layer::Top);
    scene.SetSource(background, &ground);
    scene.SetSource(lower, lower_pixels.get());
    scene.SetPosition(lower, 4, 3);
    scene.SetSource(upper, &glass);
    scene.SetPosition(upper, 6, 4);
    scene.SetPainter(stripe, &painter, 10, 1);
    scene.SetPosition(stripe, 0, 5);
    Surface target(20, 12);
    scene.Paint(&target);
    const Region damage_before = scene.Damaged();

    Surface snapshot(10, 8, PixelFormat::PremultipliedArgb);
    snapshot.Fill(0xFFFFFFFF);
    const NodeId list[] = {upper, lower, 777, stripe};
    REQUIRE(scene.Snapshot(list, 4, 3, 2, &snapshot));
    CHECK(scene.Damaged() == damage_before);
    // (3, 2) in the scene is the snapshot's origin.
    const auto at = [&](int32_t x, int32_t y) { return snapshot.PixelAt(x - 3, y - 2); };
    CHECK(at(3, 2) == 0U);
    CHECK(at(4, 3) == 0xFF204060U);
    CHECK(at(11, 8) == 0xFF204060U);
    CHECK(at(12, 8) == 0U);
    // The glass over the lower node, and the stripe over all of them.
    CHECK(at(7, 4) == OverArgb(0xFF204060U, 0x80800000U));
    CHECK(at(7, 5) == 0xFF00FF00U);
    CHECK(at(3, 5) == 0xFF00FF00U);
    CHECK(at(13, 5) == 0U);
    // The background is not named.
    CHECK(at(3, 3) == 0U);

    // The snapshot owns its pixels: nothing it holds refers to a source or a painter any more.
    const uint32_t checksum = snapshot.Checksum();
    scene.Remove(lower);
    lower_pixels->Fill(0xFFFFFFFF);
    lower_pixels.reset();
    CHECK(snapshot.Checksum() == checksum);
    Surface again(10, 8, PixelFormat::PremultipliedArgb);
    const NodeId names[] = {lower, upper};
    REQUIRE(scene.Snapshot(names, 2, 3, 2, &again));
    CHECK(again.PixelAt(7 - 3, 4 - 2) == 0x80800000U);
    CHECK(again.PixelAt(4 - 3, 3 - 2) == 0U);

    // Invisible nodes are left out.
    scene.SetVisible(upper, false);
    REQUIRE(scene.Snapshot(names, 2, 3, 2, &again));
    CHECK(again.PixelAt(7 - 3, 4 - 2) == 0U);
}

TEST_CASE("scene.snapshot: refusals leave the surface alone", "[scene]")
{
    Scene scene;
    const FillPainter painter(Rgb(0, 255, 0));
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetPainter(node, &painter, 4, 4);
    const NodeId list[] = {node};
    Surface snapshot = MakeSurface(4, 4, PixelFormat::PremultipliedArgb, 0xCAFEF00D);
    // No output yet: nothing fits.
    CHECK_FALSE(scene.Snapshot(list, 1, 0, 0, &snapshot));
    CHECK(Pixel(snapshot, 1, 1) == 0xFEF00DU);

    scene.SetOutput(8, 8);
    CHECK_FALSE(scene.Snapshot(list, 1, 0, 0, nullptr));
    Surface plain = MakeSurface(4, 4, PixelFormat::Xrgb, 0x123456);
    CHECK_FALSE(scene.Snapshot(list, 1, 0, 0, &plain));
    CHECK(plain.PixelAt(0, 0) == 0x123456U);
    Surface invalid(0, 0, PixelFormat::PremultipliedArgb);
    CHECK_FALSE(scene.Snapshot(list, 1, 0, 0, &invalid));
    Surface bigger = MakeSurface(9, 8, PixelFormat::PremultipliedArgb, 0xCAFEF00D);
    CHECK_FALSE(scene.Snapshot(list, 1, 0, 0, &bigger));
    CHECK(bigger.PixelAt(8, 7) == 0xCAFEF00DU);
    CHECK_FALSE(scene.Snapshot(nullptr, 1, 0, 0, &snapshot));
    const std::vector<NodeId> many(Scene::MaximumSnapshotNodes + 1, node);
    CHECK_FALSE(scene.Snapshot(many.data(), many.size(), 0, 0, &snapshot));
    CHECK(Pixel(snapshot, 1, 1) == 0xFEF00DU);

    // Exactly the output's pixels, in another shape, and a list of the most names, are fine; so is
    // an empty list, which clears.
    Surface exact = MakeSurface(16, 4, PixelFormat::PremultipliedArgb, 0xCAFEF00D);
    CHECK(scene.Snapshot(many.data(), Scene::MaximumSnapshotNodes, 0, 0, &exact));
    CHECK(exact.PixelAt(0, 0) == 0xFF00FF00U);
    CHECK(exact.PixelAt(8, 0) == 0U);
    CHECK(scene.Snapshot(nullptr, 0, 0, 0, &exact));
    CHECK(exact.PixelAt(0, 0) == 0U);
    // The origin may be anywhere.
    for (const int32_t x : {std::numeric_limits<int32_t>::min(), -100000, 100000,
                            std::numeric_limits<int32_t>::max()})
    {
        CHECK(scene.Snapshot(list, 1, x, x, &exact));
        CHECK(exact.PixelAt(0, 0) == 0U);
    }
}

TEST_CASE("scene.reentrancy: a painter that changes the scene while painting changes nothing",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(16, 8);
    const Surface ground = MakeSurface(16, 8, PixelFormat::Xrgb, 0x444444);
    const Surface other = MakeSurface(4, 4, PixelFormat::Xrgb, 0x555555);

    class Meddler : public NodePainter
    {
    public:
        Meddler(Scene& scene, NodeId self, const Surface& other)
            : m_scene(scene), m_self(self), m_other(other)
        {
        }

        void Paint(Canvas& canvas) const override
        {
            ++calls;
            canvas.FillRectangle({0, 0, 100, 100}, Rgb(10, 20, 30));
            added = m_scene.Add(Layer::Top);
            m_scene.SetSource(m_self, &m_other);
            m_scene.SetPainter(m_self, nullptr, 0, 0);
            m_scene.SetPosition(m_self, 9, 9);
            m_scene.SetOpacity(m_self, 3);
            m_scene.SetOpaque(m_self, Region(Rectangle{0, 0, 100, 100}));
            m_scene.SetShape(m_self, nullptr);
            m_scene.SetSourceOffset(m_self, 1, 1, 1, 1);
            m_scene.SetBottomRadius(m_self, 5);
            m_scene.SetVisible(m_self, false);
            m_scene.Raise(m_self);
            m_scene.Damage(m_self, Rectangle{0, 0, 100, 100});
            m_scene.SetOutput(1, 1);
            Surface inner(16, 8);
            painted = m_scene.Paint(&inner);
            Surface snapshot(2, 2, PixelFormat::PremultipliedArgb);
            snapshotted = m_scene.Snapshot(&m_self, 1, 0, 0, &snapshot);
            m_scene.Remove(m_self);
            // Reads are fine.
            hit = m_scene.NodeAt(2, 2);
        }

        Scene& m_scene;
        NodeId m_self;
        const Surface& m_other;
        mutable NodeId added = 1;
        mutable NodeId hit = 0;
        mutable Region painted = Region(Rectangle{0, 0, 1, 1});
        mutable bool snapshotted = true;
        mutable int calls = 0;
    };

    const NodeId background = scene.Add(Layer::Background);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(background, &ground);
    const Meddler meddler(scene, node, other);
    scene.SetPainter(node, &meddler, 6, 4);
    scene.SetPosition(node, 2, 2);
    Surface target(16, 8);
    scene.Paint(&target);
    CHECK(meddler.calls == 1);
    CHECK(meddler.added == 0);
    CHECK(meddler.painted.Empty());
    CHECK_FALSE(meddler.snapshotted);
    CHECK(meddler.hit == node);
    CHECK(scene.Damaged().Empty());
    CHECK(Pixel(target, 2, 2) == 0x0A141EU);
    CHECK(Pixel(target, 8, 2) == 0x444444U);
    // The scene still has its two nodes, and its output.
    CHECK(scene.NodeAt(2, 2) == node);
    scene.SetPosition(node, 3, 2);
    CHECK(scene.Damaged() == Region(Rectangle{2, 2, 7, 4}));

    // Snapshot reaches the painter as well, and is refused inside it too.
    Surface snapshot(16, 8, PixelFormat::PremultipliedArgb);
    CHECK(scene.Snapshot(&node, 1, 0, 0, &snapshot));
    CHECK(meddler.calls == 2);
    CHECK_FALSE(meddler.snapshotted);
    CHECK(snapshot.PixelAt(3, 2) == 0xFF0A141EU);
    CHECK(scene.NodeAt(3, 2) == node);
}

namespace
{

uint32_t Hash(uint32_t seed, int32_t x, int32_t y)
{
    uint32_t value = seed * 0x9E3779B1U ^ (static_cast<uint32_t>(x) + 0x7F4A7C15U) * 0x85EBCA6BU ^
                     (static_cast<uint32_t>(y) + 0x165667B1U) * 0xC2B2AE35U;
    value ^= value >> 15;
    value *= 0x2C1B3C6DU;
    value ^= value >> 12;
    return value;
}

// A pure function of the node's own coordinates, opaque wherever its claim is.
class PatternPainter : public NodePainter
{
public:
    PatternPainter(uint32_t seed, bool binary) : m_seed(seed), m_binary(binary) {}

    Color ColorAt(int32_t x, int32_t y) const
    {
        const uint32_t value = Hash(m_seed, x, y);
        const uint32_t kind = value & 7U;
        uint32_t alpha = 0;
        if (m_binary)
        {
            alpha = kind < 5 ? 255 : 0;
        }
        else
        {
            alpha = kind < 3 ? 255 : (kind == 3 ? 0 : 1 + ((value >> 8) % 254));
        }
        if (claim.Contains(x, y))
        {
            alpha = 255;
        }
        return alpha << 24 | ((value >> 8) & 0xFFFFFFU);
    }

    void Paint(Canvas& canvas) const override
    {
        const Rectangle clip = canvas.Clip();
        target_clips.push_back(clip);
        const auto left = static_cast<int32_t>(clip.x - canvas.OriginX());
        const auto top = static_cast<int32_t>(clip.y - canvas.OriginY());
        for (int32_t y = top; y < top + clip.height; ++y)
        {
            for (int32_t x = left; x < left + clip.width; ++x)
            {
                canvas.FillRectangle({x, y, 1, 1}, ColorAt(x, y));
            }
        }
    }

    Region claim;
    mutable std::vector<Rectangle> target_clips;

private:
    uint32_t m_seed;
    bool m_binary;
};

struct Spec2
{
    NodeId id = 0;
    Layer layer = Layer::Normal;
    const Surface* source = nullptr;
    std::shared_ptr<PatternPainter> painter;
    int32_t painter_width = 0;
    int32_t painter_height = 0;
    int32_t x = 0;
    int32_t y = 0;
    uint8_t opacity = 255;
    Region opaque;
    bool visible = true;
    bool shaped = false;
    Region shape;
    bool windowed = false;
    int32_t window_x = 0;
    int32_t window_y = 0;
    int32_t window_width = 0;
    int32_t window_height = 0;
    int32_t radius = 0;
};

bool HasContent(const Spec2& spec)
{
    return spec.source != nullptr || spec.painter != nullptr;
}

int32_t NodeWidth(const Spec2& spec)
{
    if (spec.painter != nullptr)
    {
        return spec.painter_width;
    }
    if (spec.source == nullptr)
    {
        return 0;
    }
    return spec.windowed ? spec.window_width : spec.source->Width();
}

int32_t NodeHeight(const Spec2& spec)
{
    if (spec.painter != nullptr)
    {
        return spec.painter_height;
    }
    if (spec.source == nullptr)
    {
        return 0;
    }
    return spec.windowed ? spec.window_height : spec.source->Height();
}

int32_t EffectiveRadius(const Spec2& spec)
{
    if (spec.painter != nullptr || spec.source == nullptr)
    {
        return 0;
    }
    return std::max(0, std::min({spec.radius, NodeWidth(spec) / 2, NodeHeight(spec)}));
}

bool InSquare(const Spec2& spec, int64_t px, int64_t py)
{
    const int32_t radius = EffectiveRadius(spec);
    const int64_t width = NodeWidth(spec);
    const int64_t height = NodeHeight(spec);
    return radius > 0 && py >= height - radius && py < height && px >= 0 && px < width &&
           (px < radius || px >= width - radius);
}

uint32_t CoverageOf(const Spec2& spec, int64_t px, int64_t py)
{
    if (!InSquare(spec, px, py))
    {
        return 255;
    }
    const int32_t radius = EffectiveRadius(spec);
    uint8_t line[16];
    ComputeCornerRow(radius, static_cast<int32_t>(NodeHeight(spec) - 1 - py), line);
    const int64_t column = px < radius ? px : radius - 1 - (px - (NodeWidth(spec) - radius));
    return line[column];
}

bool Draws(const Spec2& spec, int64_t px, int64_t py)
{
    if (!HasContent(spec) || px < 0 || py < 0 || px >= NodeWidth(spec) || py >= NodeHeight(spec))
    {
        return false;
    }
    if (spec.painter == nullptr && spec.windowed)
    {
        const int64_t sx = px + spec.window_x;
        const int64_t sy = py + spec.window_y;
        if (sx < 0 || sy < 0 || sx >= spec.source->Width() || sy >= spec.source->Height())
        {
            return false;
        }
    }
    return !spec.shaped || spec.shape.Contains(static_cast<int32_t>(px), static_cast<int32_t>(py));
}

uint32_t PixelOf(const Spec2& spec, int32_t px, int32_t py)
{
    if (spec.painter != nullptr)
    {
        return spec.painter->ColorAt(px, py);
    }
    return spec.source->PixelAt(px + (spec.windowed ? spec.window_x : 0),
                                py + (spec.windowed ? spec.window_y : 0));
}

Region ModelFootprint(const Spec2& spec)
{
    if (!HasContent(spec))
    {
        return Region();
    }
    Rectangle content{0, 0, NodeWidth(spec), NodeHeight(spec)};
    Region area(content);
    if (spec.painter == nullptr && spec.windowed)
    {
        area.Intersect(
            Rectangle{-spec.window_x, -spec.window_y, spec.source->Width(), spec.source->Height()});
    }
    if (spec.shaped)
    {
        area.Intersect(spec.shape);
    }
    area.Translate(spec.x, spec.y);
    return area;
}

uint32_t ComposeStraight(uint32_t destination, uint32_t color)
{
    const uint32_t alpha = color >> 24;
    if (alpha == 0)
    {
        return destination;
    }
    return alpha == 255 ? (color & Mask24) : (MixPixel(destination, color, alpha) & Mask24);
}

bool DrawsVisibly(const Spec2& spec, int64_t px, int64_t py)
{
    return spec.visible && Draws(spec, px, py) && (spec.painter != nullptr || spec.opacity != 0);
}

class Model2
{
public:
    std::vector<Spec2> nodes; // bottom to top

    Spec2* Find(NodeId id)
    {
        for (Spec2& spec : nodes)
        {
            if (spec.id == id)
            {
                return &spec;
            }
        }
        return nullptr;
    }

    void Place(Spec2 spec)
    {
        size_t position = nodes.size();
        while (position > 0 && nodes[position - 1].layer > spec.layer)
        {
            --position;
        }
        nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(position), std::move(spec));
    }

    uint32_t Expected(int32_t x, int32_t y) const
    {
        size_t first = 0;
        for (size_t index = nodes.size(); index > 0; --index)
        {
            const Spec2& spec = nodes[index - 1];
            const int64_t px = static_cast<int64_t>(x) - spec.x;
            const int64_t py = static_cast<int64_t>(y) - spec.y;
            if (!DrawsVisibly(spec, px, py) || (spec.painter == nullptr && spec.opacity != 255))
            {
                continue;
            }
            const bool claimed =
                (spec.source != nullptr && spec.source->Format() == PixelFormat::Xrgb) ||
                spec.opaque.Contains(static_cast<int32_t>(px), static_cast<int32_t>(py));
            if (claimed && !InSquare(spec, px, py))
            {
                first = index - 1;
                break;
            }
        }
        uint32_t color = 0;
        for (size_t index = first; index < nodes.size(); ++index)
        {
            const Spec2& spec = nodes[index];
            const int64_t px = static_cast<int64_t>(x) - spec.x;
            const int64_t py = static_cast<int64_t>(y) - spec.y;
            if (!DrawsVisibly(spec, px, py))
            {
                continue;
            }
            const auto cx = static_cast<int32_t>(px);
            const auto cy = static_cast<int32_t>(py);
            const uint32_t drawn =
                spec.painter != nullptr
                    ? ComposeStraight(color, PixelOf(spec, cx, cy))
                    : (Compose(color, PixelOf(spec, cx, cy), spec.source->Format(), spec.opacity) &
                       Mask24);
            const uint32_t coverage = CoverageOf(spec, px, py);
            color = coverage == 255
                        ? drawn
                        : (coverage == 0 ? color : (MixPixel(color, drawn, coverage) & Mask24));
        }
        return color;
    }

    NodeId NodeAt(int32_t x, int32_t y) const
    {
        for (size_t index = nodes.size(); index > 0; --index)
        {
            const Spec2& spec = nodes[index - 1];
            if (spec.layer == Layer::Background)
            {
                break;
            }
            const int64_t px = static_cast<int64_t>(x) - spec.x;
            const int64_t py = static_cast<int64_t>(y) - spec.y;
            if (spec.layer != Layer::Effect && spec.visible && Draws(spec, px, py) &&
                CoverageOf(spec, px, py) != 0)
            {
                return spec.id;
            }
        }
        return 0;
    }
};

enum class Mode
{
    Full,    // every pixel, partial alpha, every feature
    Exact,   // alpha 0 or 255 only and no radius: a snapshot over the ground equals Paint
    Corners, // as Exact, with radii: equal but for a rounding in the corners
};

int32_t Saturate(int64_t value)
{
    return static_cast<int32_t>(std::clamp<int64_t>(value, ExtremeLow, ExtremeHigh));
}

// Random changes to a Scene and to the model that says what its picture, hit tests and damage must
// be, with every feature in the mix.
class FeatureRig
{
public:
    FeatureRig(uint32_t seed, Mode mode)
        : m_random(seed), m_mode(mode), m_target(TargetWidth, TargetHeight)
    {
        static const int32_t Sizes[][2] = {{8, 6},  {8, 6},  {20, 14}, {20, 14}, {40, 30},
                                           {5, 28}, {33, 3}, {3, 33},  {1, 1}};
        for (const auto& size : Sizes)
        {
            for (const PixelFormat format : {PixelFormat::Xrgb, PixelFormat::PremultipliedArgb})
            {
                m_pool.push_back(std::make_unique<Surface>(size[0], size[1], format));
                Randomize(*m_pool.back(), {0, 0, size[0], size[1]});
            }
        }
        SetOutput(TargetWidth, TargetHeight);
        if (mode != Mode::Full)
        {
            m_ground = std::make_unique<Surface>(TargetWidth, TargetHeight);
            Randomize(*m_ground, {0, 0, TargetWidth, TargetHeight});
            Spec2 ground;
            ground.layer = Layer::Background;
            ground.id = m_scene.Add(Layer::Background);
            ground.source = m_ground.get();
            m_scene.SetSource(ground.id, m_ground.get());
            m_model.Place(ground);
        }
        m_target.Fill(0xFFC0FFEE);
        m_scene.Paint(&m_target);
    }

    void Step();
    void PaintAndCheck();

private:
    int Below(int limit)
    {
        return static_cast<int>(m_random() % static_cast<uint32_t>(limit));
    }

    int32_t Coordinate(int32_t span)
    {
        const int kind = Below(40);
        if (kind == 0)
        {
            return ExtremeHigh - Below(3);
        }
        if (kind == 1)
        {
            return ExtremeLow + Below(3);
        }
        return Below(2 * span + 1) - span / 2;
    }

    int32_t Size(int32_t span)
    {
        const int kind = Below(40);
        if (kind == 0)
        {
            return ExtremeHigh - Below(3);
        }
        if (kind == 1)
        {
            return ExtremeLow + Below(3);
        }
        return Below(span + 1);
    }

    Rectangle RandomRectangle(int32_t span)
    {
        const int32_t x = Coordinate(span);
        const int32_t y = Coordinate(span);
        const int32_t width = Coordinate(span);
        return {x, y, width, Coordinate(span)};
    }

    Region RandomRegion(int32_t span)
    {
        Region region;
        const int count = Below(4);
        for (int index = 0; index < count; ++index)
        {
            region.Add(RandomRectangle(span));
        }
        return region;
    }

    bool Binary() const
    {
        return m_mode != Mode::Full;
    }

    uint32_t RandomPixel(PixelFormat format)
    {
        const uint32_t noise = m_random();
        if (format == PixelFormat::Xrgb)
        {
            return noise;
        }
        const uint32_t kind = m_random() % 8;
        if (kind == 7 && !Binary())
        {
            return noise;
        }
        const uint32_t alpha =
            Binary() ? (kind < 5 ? 255 : 0) : (kind < 3 ? 255 : (kind == 3 ? 0 : (noise >> 24)));
        const auto channel = [&](int shift)
        { return (alpha == 0 ? 0 : ((noise >> shift) & 0xFFU) % (alpha + 1)) << shift; };
        return alpha << 24 | channel(16) | channel(8) | channel(0);
    }

    void Randomize(Surface& surface, const Rectangle& part)
    {
        const int64_t bottom =
            std::min<int64_t>(static_cast<int64_t>(part.y) + part.height, surface.Height());
        const int64_t right =
            std::min<int64_t>(static_cast<int64_t>(part.x) + part.width, surface.Width());
        for (int64_t y = std::max(part.y, 0); y < bottom; ++y)
        {
            for (int64_t x = std::max(part.x, 0); x < right; ++x)
            {
                surface.Pixels()[y * surface.Width() + x] = RandomPixel(surface.Format());
            }
        }
    }

    void SetOutput(int32_t width, int32_t height)
    {
        m_scene.SetOutput(width, height);
        m_output_width = width;
        m_output_height = height;
    }

    Surface* PickSource()
    {
        return m_pool[static_cast<size_t>(Below(static_cast<int>(m_pool.size())))].get();
    }

    // Damage in the users' node coordinates for a part in the source's.
    void DamageUsers(const Surface* surface, const Rectangle& part, NodeId except)
    {
        for (const Spec2& spec : m_model.nodes)
        {
            if (spec.source == surface && spec.id != except)
            {
                const int64_t dx = spec.windowed ? spec.window_x : 0;
                const int64_t dy = spec.windowed ? spec.window_y : 0;
                m_scene.Damage(spec.id, {Saturate(part.x - dx), Saturate(part.y - dy), part.width,
                                         part.height});
            }
        }
    }

    // Applies `change` to the scene and the model, and checks that it damaged only the old and new
    // footprint of the node (I3).
    template <typename Change> void Changing(Spec2* spec, Change change)
    {
        const Region before_damage = m_scene.Damaged();
        Region allowed = ModelFootprint(*spec);
        change(*spec);
        allowed.Add(ModelFootprint(*spec));
        allowed.Intersect(Rectangle{0, 0, m_output_width, m_output_height});
        Region added = m_scene.Damaged();
        added.Subtract(before_damage);
        added.Subtract(allowed);
        REQUIRE(added.Empty());
    }

    void SetPainter(Spec2* spec);
    void SetSource(Spec2* spec);
    void CheckSnapshot();
    void CheckSnapshotAgainstPaint();

    std::mt19937 m_random;
    Mode m_mode;
    std::vector<std::unique_ptr<Surface>> m_pool;
    std::unique_ptr<Surface> m_ground;
    Scene m_scene;
    Model2 m_model;
    Surface m_target;
    int32_t m_output_width = 0;
    int32_t m_output_height = 0;
    uint32_t m_painters = 0;
};

void FeatureRig::SetPainter(Spec2* spec)
{
    if (Below(6) == 0)
    {
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetPainter(node.id, nullptr, 5, 5);
                     node.painter.reset();
                     node.source = nullptr;
                     node.painter_width = 0;
                     node.painter_height = 0;
                 });
        return;
    }
    const int32_t width = Below(5) == 0 ? Size(60) : 4 + Below(30);
    const int32_t height = Below(5) == 0 ? Size(60) : 4 + Below(24);
    auto painter = std::make_shared<PatternPainter>(++m_painters, Binary());
    painter->claim = spec->opaque;
    Changing(spec,
             [&](Spec2& node)
             {
                 m_scene.SetPainter(node.id, painter.get(), width, height);
                 node.source = nullptr;
                 node.painter = painter;
                 node.painter_width = static_cast<int32_t>(std::clamp(width, 0, Region::Limit));
                 node.painter_height = static_cast<int32_t>(std::clamp(height, 0, Region::Limit));
             });
}

void FeatureRig::SetSource(Spec2* spec)
{
    if (Below(10) == 0)
    {
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetSource(node.id, nullptr);
                     node.source = nullptr;
                     node.painter.reset();
                     node.painter_width = 0;
                     node.painter_height = 0;
                 });
        return;
    }
    Surface* source = PickSource();
    const bool same_shape = spec->source != nullptr && source != spec->source &&
                            source->Width() == spec->source->Width() &&
                            source->Height() == spec->source->Height() &&
                            source->Format() == spec->source->Format();
    if (same_shape)
    {
        // The scene trusts that a source of the same size and format holds the same picture unless
        // Damage says otherwise; the users of the new source learn of the copy.
        std::memcpy(source->Pixels(), spec->source->Pixels(),
                    static_cast<size_t>(source->Width()) * static_cast<size_t>(source->Height()) *
                        sizeof(uint32_t));
        DamageUsers(source, {0, 0, source->Width(), source->Height()}, spec->id);
    }
    Changing(spec,
             [&](Spec2& node)
             {
                 m_scene.SetSource(node.id, source);
                 node.source = source;
                 node.painter.reset();
                 node.painter_width = 0;
                 node.painter_height = 0;
             });
    if (Binary() && source->Format() == PixelFormat::PremultipliedArgb && !spec->opaque.Empty())
    {
        // A claim over an ARGB source would lie, and a snapshot would not match Paint.
        m_scene.SetOpaque(spec->id, Region());
        spec->opaque = Region();
    }
}

void FeatureRig::Step()
{
    const size_t first = m_mode == Mode::Full ? 0 : 1;
    const size_t count = m_model.nodes.size() - first;
    Spec2* spec = count == 0
                      ? nullptr
                      : &m_model.nodes[first + static_cast<size_t>(Below(static_cast<int>(count)))];
    const int action = Below(100);
    if (action < 6 || spec == nullptr)
    {
        if (m_model.nodes.size() >= 10)
        {
            return;
        }
        Spec2 fresh;
        fresh.layer = static_cast<Layer>(m_mode == Mode::Full ? Below(5) : 1 + Below(4));
        fresh.id = m_scene.Add(fresh.layer);
        m_model.Place(fresh);
    }
    else if (action < 9)
    {
        m_scene.Remove(spec->id);
        m_model.nodes.erase(m_model.nodes.begin() + (spec - m_model.nodes.data()));
    }
    else if (action < 19)
    {
        SetSource(spec);
    }
    else if (action < 25)
    {
        SetPainter(spec);
    }
    else if (action < 35)
    {
        const int32_t x = Coordinate(30);
        const int32_t y = Coordinate(24);
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetPosition(node.id, x, y);
                     node.x = ClampPosition(x);
                     node.y = ClampPosition(y);
                 });
    }
    else if (action < 42)
    {
        Region region = RandomRegion(30);
        const bool lies =
            spec->painter == nullptr &&
            (spec->source == nullptr || spec->source->Format() == PixelFormat::PremultipliedArgb);
        if (Binary() && lies)
        {
            region = Region();
        }
        m_scene.SetOpaque(spec->id, region);
        spec->opaque = region;
        if (spec->painter != nullptr)
        {
            spec->painter->claim = region;
        }
    }
    else if (action < 47)
    {
        static const uint8_t Opacities[] = {0, 1, 100, 254, 255, 255, 255, 255};
        static const uint8_t BinaryOpacities[] = {0, 255, 255};
        spec->opacity = Binary() ? BinaryOpacities[Below(3)] : Opacities[Below(8)];
        m_scene.SetOpacity(spec->id, spec->opacity);
    }
    else if (action < 52)
    {
        m_scene.Raise(spec->id);
        const Spec2 raised = *spec;
        m_model.nodes.erase(m_model.nodes.begin() + (spec - m_model.nodes.data()));
        m_model.Place(raised);
    }
    else if (action < 60)
    {
        if (spec->source == nullptr)
        {
            return;
        }
        const Rectangle part = RandomRectangle(24);
        Surface* surface = nullptr;
        for (const auto& entry : m_pool)
        {
            if (entry.get() == spec->source)
            {
                surface = entry.get();
            }
        }
        if (surface == nullptr)
        {
            return;
        }
        Randomize(*surface, part);
        DamageUsers(surface, part, 0);
    }
    else if (action < 68)
    {
        const int kind = Below(10);
        Region region;
        const Region* shape = nullptr;
        if (kind >= 2)
        {
            region = kind == 2 ? Region() : RandomRegion(30);
            if (kind == 3)
            {
                for (int32_t index = 0; index < 300; ++index)
                {
                    region.Add(Rectangle{index * 2, Below(3), 1, 4});
                }
            }
            shape = &region;
        }
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetShape(node.id, shape);
                     node.shaped = shape != nullptr;
                     node.shape = shape == nullptr ? Region() : *shape;
                     if (node.shape.RectangleCount() > Scene::MaximumShapeRectangles)
                     {
                         node.shape = Region(node.shape.Bounds());
                     }
                 });
    }
    else if (action < 75)
    {
        const int32_t x = Coordinate(10);
        const int32_t y = Coordinate(10);
        const int32_t width = Below(4) == 0 ? Size(40) : Below(30);
        const int32_t height = Below(4) == 0 ? Size(40) : Below(24);
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetSourceOffset(node.id, x, y, width, height);
                     node.windowed = true;
                     node.window_x = ClampPosition(x);
                     node.window_y = ClampPosition(y);
                     node.window_width = static_cast<int32_t>(std::clamp(width, 0, Region::Limit));
                     node.window_height =
                         static_cast<int32_t>(std::clamp(height, 0, Region::Limit));
                 });
    }
    else if (action < 82)
    {
        if (m_mode == Mode::Exact)
        {
            return;
        }
        const int32_t radius = Below(8) == 0 ? Coordinate(5) : Below(22) - 2;
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetBottomRadius(node.id, radius);
                     node.radius = std::clamp(radius, 0, Scene::MaximumRadius);
                 });
    }
    else if (action < 87)
    {
        const bool visible = Below(3) != 0;
        Changing(spec,
                 [&](Spec2& node)
                 {
                     m_scene.SetVisible(node.id, visible);
                     node.visible = visible;
                 });
    }
    else if (action < 89)
    {
        const int32_t width = Below(6) == 0 ? Below(80) : TargetWidth - Below(8);
        const int32_t height = Below(6) == 0 ? Below(60) : TargetHeight - Below(8);
        SetOutput(width, height);
    }
    else if (action < 95 && m_mode == Mode::Full)
    {
        CheckSnapshot();
    }
}

void FeatureRig::CheckSnapshot()
{
    const int32_t width = 1 + Below(45);
    const int32_t height = 1 + Below(35);
    const int32_t x = Coordinate(20);
    const int32_t y = Coordinate(20);
    std::vector<NodeId> names;
    const int count = Below(7);
    for (int index = 0; index < count; ++index)
    {
        const int pick = Below(8);
        if (pick == 0)
        {
            names.push_back(pick == 0 && Below(2) == 0 ? 0 : 777777);
        }
        else if (!m_model.nodes.empty())
        {
            names.push_back(
                m_model.nodes[static_cast<size_t>(Below(static_cast<int>(m_model.nodes.size())))]
                    .id);
        }
    }
    Surface snapshot(width, height, PixelFormat::PremultipliedArgb);
    snapshot.Fill(0xFFFFFFFF);
    const Region damage = m_scene.Damaged();
    const bool fits = static_cast<int64_t>(width) * height <=
                      static_cast<int64_t>(m_output_width) * m_output_height;
    REQUIRE(m_scene.Snapshot(names.data(), names.size(), x, y, &snapshot) == fits);
    REQUIRE(m_scene.Damaged() == damage);
    if (!fits)
    {
        REQUIRE(snapshot.PixelAt(0, 0) == 0xFFFFFFFFU);
        return;
    }
    const int32_t origin_x = ClampPosition(x);
    const int32_t origin_y = ClampPosition(y);
    for (int32_t row = 0; row < height; ++row)
    {
        for (int32_t column = 0; column < width; ++column)
        {
            const int64_t px = static_cast<int64_t>(origin_x) + column;
            const int64_t py = static_cast<int64_t>(origin_y) + row;
            if (px >= Region::Limit || py >= Region::Limit)
            {
                continue;
            }
            const Spec2* top = nullptr;
            for (const Spec2& spec : m_model.nodes)
            {
                const bool named = std::find(names.begin(), names.end(), spec.id) != names.end();
                const int64_t nx = px - spec.x;
                const int64_t ny = py - spec.y;
                if (named && DrawsVisibly(spec, nx, ny) && CoverageOf(spec, nx, ny) != 0)
                {
                    top = &spec;
                }
            }
            const uint32_t pixel = snapshot.PixelAt(column, row);
            if (top == nullptr)
            {
                REQUIRE(pixel == 0U);
                continue;
            }
            const auto nx = static_cast<int32_t>(px - top->x);
            const auto ny = static_cast<int32_t>(py - top->y);
            const uint32_t color = PixelOf(*top, nx, ny);
            const bool solid =
                CoverageOf(*top, nx, ny) == 255 &&
                (top->painter != nullptr
                     ? (color >> 24) == 255
                     : (top->opacity == 255 &&
                        (top->source->Format() == PixelFormat::Xrgb || (color >> 24) == 255)));
            if (solid)
            {
                REQUIRE(pixel == (0xFF000000U | (color & Mask24)));
            }
        }
    }
}

void FeatureRig::CheckSnapshotAgainstPaint()
{
    const int32_t width = std::min(m_output_width, TargetWidth);
    const int32_t height = std::min(m_output_height, TargetHeight);
    if (width == 0 || height == 0)
    {
        return;
    }
    std::vector<NodeId> names;
    for (size_t index = 1; index < m_model.nodes.size(); ++index)
    {
        names.push_back(m_model.nodes[index].id);
    }
    std::shuffle(names.begin(), names.end(), m_random);
    Surface snapshot(width, height, PixelFormat::PremultipliedArgb);
    REQUIRE(m_scene.Snapshot(names.data(), names.size(), 0, 0, &snapshot));
    Surface painted = MakeSurface(TargetWidth, TargetHeight, PixelFormat::Xrgb, 0xFF123123);
    FullRepaint(m_scene, &painted, m_output_width, m_output_height);
    const int tolerance = m_mode == Mode::Exact ? 0 : 6;
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            const uint32_t ground = Pixel(*m_ground, x, y);
            const uint32_t shot = snapshot.PixelAt(x, y);
            const uint32_t alpha = shot >> 24;
            const uint32_t over = alpha == 255
                                      ? (shot & Mask24)
                                      : (alpha == 0 ? ground : (OverXrgb(ground, shot) & Mask24));
            const uint32_t reference = Pixel(painted, x, y);
            for (int shift = 16; shift >= 0; shift -= 8)
            {
                const int difference = static_cast<int>((over >> shift) & 0xFFU) -
                                       static_cast<int>((reference >> shift) & 0xFFU);
                REQUIRE(std::abs(difference) <= tolerance);
            }
        }
    }
}

void FeatureRig::PaintAndCheck()
{
    const int32_t width = std::min(m_output_width, TargetWidth);
    const int32_t height = std::min(m_output_height, TargetHeight);
    Region expected = m_scene.Damaged();
    expected.Intersect(Rectangle{0, 0, width, height});
    Region inside_output = m_scene.Damaged();
    inside_output.Intersect(Rectangle{0, 0, m_output_width, m_output_height});
    REQUIRE(m_scene.Damaged() == inside_output);

    // Hit tests agree with the model whatever the damage.
    for (int probe = 0; probe < 8; ++probe)
    {
        const int32_t x = Below(3) == 0 ? Coordinate(40) : Below(TargetWidth + 4) - 2;
        const int32_t y = Below(3) == 0 ? Coordinate(40) : Below(TargetHeight + 4) - 2;
        REQUIRE(m_scene.NodeAt(x, y) == m_model.NodeAt(x, y));
    }

    for (const Spec2& spec : m_model.nodes)
    {
        if (spec.painter != nullptr)
        {
            spec.painter->target_clips.clear();
        }
    }
    const Surface before(m_target);
    const Region painted = m_scene.Paint(&m_target);
    REQUIRE(painted == expected);
    REQUIRE(m_scene.Damaged().Empty());
    for (int32_t y = 0; y < TargetHeight; ++y)
    {
        for (int32_t x = 0; x < TargetWidth; ++x)
        {
            if (!painted.Contains(x, y))
            {
                REQUIRE(m_target.PixelAt(x, y) == before.PixelAt(x, y));
            }
        }
    }
    // A painter is asked only for rectangles inside its shape and the damage (I2).
    for (const Spec2& spec : m_model.nodes)
    {
        if (spec.painter == nullptr)
        {
            continue;
        }
        const Region shape = ModelFootprint(spec);
        for (const Rectangle& clip : spec.painter->target_clips)
        {
            REQUIRE(spec.visible);
            REQUIRE(Inside(clip, shape));
            REQUIRE(Inside(clip, painted));
        }
    }

    Surface fresh = MakeSurface(TargetWidth, TargetHeight, PixelFormat::Xrgb, 0xFF123123);
    FullRepaint(m_scene, &fresh, m_output_width, m_output_height);
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            const uint32_t reference = m_model.Expected(x, y);
            REQUIRE(Pixel(fresh, x, y) == reference);
            REQUIRE(Pixel(m_target, x, y) == reference);
        }
    }
    if (m_mode != Mode::Full)
    {
        CheckSnapshotAgainstPaint();
    }
}

void RunFeatureRig(Mode mode, int total)
{
    int changes = 0;
    for (uint32_t seed = 1; changes < total; ++seed)
    {
        FeatureRig rig(seed * 7919 + static_cast<uint32_t>(mode), mode);
        for (int step = 0; step < 400 && changes < total; ++step, ++changes)
        {
            rig.Step();
            if (step % 4 == 3)
            {
                rig.PaintAndCheck();
            }
        }
        rig.PaintAndCheck();
    }
}

} // namespace

TEST_CASE("scene.random: 20000 changes with layers, painters, shapes, windows, radii, snapshots "
          "(T1, I1 to I3)",
          "[scene]")
{
    RunFeatureRig(Mode::Full, 20000);
}

TEST_CASE("scene.random: a snapshot over the ground equals Paint of the same nodes", "[scene]")
{
    RunFeatureRig(Mode::Exact, 4000);
}

TEST_CASE("scene.random: the same with rounded corners, within a rounding", "[scene]")
{
    RunFeatureRig(Mode::Corners, 4000);
}

TEST_CASE("scene.visible nodes: kept between changes, fresh after each kind of change", "[scene]")
{
    Scene scene;
    scene.SetOutput(100, 100);
    Surface below = MakeSurface(100, 100, PixelFormat::Xrgb, 0xFF0000);
    Surface above = MakeSurface(40, 40, PixelFormat::Xrgb, 0x00FF00);
    NodeId lower = scene.Add(Layer::Normal);
    NodeId upper = scene.Add(Layer::Normal);
    scene.SetSource(lower, &below);
    scene.SetSource(upper, &above);
    scene.SetPosition(upper, 10, 10);

    const auto fresh = [&scene](const std::vector<NodeId>& nodes)
    {
        std::vector<NodeId> visible;
        for (const NodeId node : nodes)
        {
            if (!scene.Covered(node))
            {
                visible.push_back(node);
            }
        }
        std::sort(visible.begin(), visible.end());
        return visible;
    };

    const uint64_t passes = scene.VisibilityPasses();
    std::vector<NodeId> nodes{lower, upper};
    const std::vector<NodeId> first = scene.VisibleNodes();
    const uint64_t asked = scene.VisibilityPasses();
    CHECK(asked > passes);
    CHECK(first == fresh(nodes));
    // Asked again with nothing changed, it costs no pass, and Paint and Damage change nothing.
    Surface target(100, 100);
    scene.Paint(&target);
    scene.Damage(lower, Rectangle{0, 0, 5, 5});
    const uint64_t before = scene.VisibilityPasses();
    const std::vector<NodeId> kept = scene.VisibleNodes();
    CHECK(scene.VisibilityPasses() == before);
    CHECK(kept == fresh(nodes));

    const std::vector<std::function<void()>> changes = {
        [&] { scene.SetOpaque(upper, Region(Rectangle{0, 0, 40, 40})); },
        [&] { scene.SetPosition(upper, 90, 90); },
        [&] { scene.SetPosition(upper, 0, 0); },
        [&] { scene.SetOpacity(upper, 0); },
        [&] { scene.SetOpacity(upper, 255); },
        [&] { scene.SetVisible(upper, false); },
        [&] { scene.SetVisible(upper, true); },
        [&] { scene.Raise(lower); },
        [&] { scene.SetSource(upper, nullptr); },
        [&] { scene.SetSource(upper, &above); },
        [&]
        {
            const Region hole(Rectangle{0, 0, 10, 10});
            scene.SetShape(lower, &hole);
        },
        [&] { scene.SetShape(lower, nullptr); },
        [&] { scene.SetSourceOffset(lower, 0, 0, 20, 20); },
        [&] { scene.SetBottomRadius(upper, 4); },
        [&] { nodes.push_back(scene.Add(Layer::Normal)); },
        [&] { scene.SetOutput(30, 30); },
        [&] { scene.Remove(upper); nodes.erase(nodes.begin() + 1); },
    };
    for (const auto& change : changes)
    {
        change();
        const std::vector<NodeId> answer = scene.VisibleNodes();
        CHECK(answer == fresh(nodes));
    }
}

namespace
{

// The mean of the source pixels a destination pixel covers, worked out from the definition: the
// window's range for the pixel, cut to the source; nothing where the cut is empty.
void ReferenceScaled(const Surface& source, const Rectangle& window, const Rectangle& to,
                     Surface* out)
{
    const auto range = [](int64_t index, int64_t count, int64_t size, int64_t* first,
                          int64_t* last)
    {
        if (count >= size)
        {
            *first = (2 * index + 1) * size / (2 * count);
            *last = *first + 1;
            return;
        }
        *first = index * size / count;
        *last = (index + 1) * size / count;
    };
    for (int32_t dy = 0; dy < to.height; ++dy)
    {
        for (int32_t dx = 0; dx < to.width; ++dx)
        {
            const int32_t x = to.x + dx;
            const int32_t y = to.y + dy;
            if (x < 0 || y < 0 || x >= out->Width() || y >= out->Height())
            {
                continue;
            }
            int64_t left = 0;
            int64_t right = 0;
            int64_t top = 0;
            int64_t bottom = 0;
            range(dx, to.width, window.width, &left, &right);
            range(dy, to.height, window.height, &top, &bottom);
            left = std::max<int64_t>(left + window.x, 0);
            right = std::min<int64_t>(right + window.x, source.Width());
            top = std::max<int64_t>(top + window.y, 0);
            bottom = std::min<int64_t>(bottom + window.y, source.Height());
            if (left >= right || top >= bottom)
            {
                continue;
            }
            uint64_t sums[3] = {0, 0, 0};
            for (int64_t sy = top; sy < bottom; ++sy)
            {
                for (int64_t sx = left; sx < right; ++sx)
                {
                    const uint32_t pixel = source.PixelAt(static_cast<int32_t>(sx),
                                                          static_cast<int32_t>(sy));
                    for (int channel = 0; channel < 3; ++channel)
                    {
                        sums[channel] += (pixel >> (8 * channel)) & 0xFF;
                    }
                }
            }
            const auto count = static_cast<uint64_t>((right - left) * (bottom - top));
            uint32_t mean = 0;
            for (int channel = 0; channel < 3; ++channel)
            {
                mean |= static_cast<uint32_t>((sums[channel] + count / 2) / count)
                        << (8 * channel);
            }
            out->Pixels()[y * out->Width() + x] = mean;
        }
    }
}

Surface RandomSurface(std::mt19937& random, int32_t width, int32_t height,
                      PixelFormat format = PixelFormat::Xrgb)
{
    Surface surface(width, height, format);
    for (int32_t i = 0; i < width * height; ++i)
    {
        const auto pixel = static_cast<uint32_t>(random());
        if (format == PixelFormat::Xrgb)
        {
            surface.Pixels()[i] = pixel & Mask24;
            continue;
        }
        const uint32_t alpha = pixel >> 24;
        surface.Pixels()[i] = (alpha << 24) | ((((pixel >> 16) & 0xFF) * alpha / 255) << 16) |
                              ((((pixel >> 8) & 0xFF) * alpha / 255) << 8) |
                              ((pixel & 0xFF) * alpha / 255);
    }
    return surface;
}

std::vector<uint32_t> PixelsOf(const Surface& surface)
{
    return std::vector<uint32_t>(surface.Pixels(), surface.Pixels() + static_cast<size_t>(
                                                         surface.Width()) * surface.Height());
}

class ScaledProbe final : public NodePainter
{
public:
    ScaledProbe(const Scene& scene, NodeId node, Surface* out) : m_scene(scene), m_node(node), m_out(out) {}
    void Paint(Canvas&) const override
    {
        ++calls;
        result = m_scene.DrawScaled(m_node, {0, 0, 4, 4}, {0, 0, 4, 4}, m_out);
    }
    mutable int calls = 0;
    mutable bool result = true;

private:
    const Scene& m_scene;
    NodeId m_node;
    Surface* m_out;
};

} // namespace

TEST_CASE("scene.scaled: DrawScaled fills `to` with the node's window, as the definition says", "[scene]")
{
    std::mt19937 random(181);
    const Surface source = RandomSurface(random, 12, 8);
    Scene scene;
    scene.SetOutput(40, 40);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    struct Case
    {
        Rectangle window;
        Rectangle to;
    };
    const Case cases[] = {
        {{0, 0, 12, 8}, {0, 0, 6, 4}},    // the whole source, halved
        {{2, 1, 8, 6}, {1, 2, 4, 3}},     // a window inside it
        {{6, 4, 12, 8}, {0, 0, 6, 4}},    // reaching past the right and bottom edges
        {{-4, -4, 8, 8}, {2, 2, 4, 4}},   // left of and above it
        {{0, 0, 30, 30}, {0, 0, 10, 10}}, // far larger than the buffer
        {{3, 2, 2, 2}, {0, 0, 9, 9}},     // enlarged
        {{0, 0, 12, 8}, {-3, -3, 9, 9}},  // partly outside the target
    };
    for (const Case& test : cases)
    {
        scene.SetSourceOffset(node, test.window.x, test.window.y, test.window.width,
                              test.window.height);
        Surface out(20, 20);
        out.Fill(0x123456);
        Surface expected(20, 20);
        expected.Fill(0x123456);
        REQUIRE(scene.DrawScaled(node, test.to, {0, 0, 20, 20}, &out));
        ReferenceScaled(source, test.window, test.to, &expected);
        CHECK(PixelsOf(out) == PixelsOf(expected));
    }
    // With no window the whole source is the window.
    const NodeId plain = scene.Add(Layer::Normal);
    scene.SetSource(plain, &source);
    Surface out(8, 8);
    Surface expected(8, 8);
    REQUIRE(scene.DrawScaled(plain, {0, 0, 8, 8}, {0, 0, 8, 8}, &out));
    ReferenceScaled(source, {0, 0, 12, 8}, {0, 0, 8, 8}, &expected);
    CHECK(PixelsOf(out) == PixelsOf(expected));
}

TEST_CASE("scene.scaled: DrawScaled in pieces equals one pass, for every window, clip and format", "[scene]")
{
    std::mt19937 random(182);
    for (const PixelFormat format : {PixelFormat::Xrgb, PixelFormat::PremultipliedArgb})
    {
        for (int round = 0; round < 150; ++round)
        {
            const Surface source = RandomSurface(random, 1 + random() % 24, 1 + random() % 24, format);
            Scene scene;
            scene.SetOutput(8, 8);
            const NodeId node = scene.Add(Layer::Normal);
            scene.SetSource(node, &source);
            scene.SetSourceOffset(node, static_cast<int32_t>(random() % 20) - 10,
                                  static_cast<int32_t>(random() % 20) - 10, 1 + random() % 40,
                                  1 + random() % 40);
            scene.SetOpacity(node, static_cast<uint8_t>(random()));
            scene.SetVisible(node, random() % 2 == 0);
            const Rectangle to{static_cast<int32_t>(random() % 8), static_cast<int32_t>(random() % 8),
                               1 + static_cast<int32_t>(random() % 28),
                               1 + static_cast<int32_t>(random() % 28)};
            Surface whole(40, 40, format);
            whole.Fill(format == PixelFormat::Xrgb ? 0x405060 : 0xFF405060);
            Surface pieces(40, 40, format);
            pieces.Fill(format == PixelFormat::Xrgb ? 0x405060 : 0xFF405060);
            REQUIRE(scene.DrawScaled(node, to, {0, 0, 40, 40}, &whole));
            const int32_t step = 1 + static_cast<int32_t>(random() % 6);
            for (int32_t y = 0; y < 40; y += step)
            {
                for (int32_t x = 0; x < 40; x += 1 + step % 5)
                {
                    REQUIRE(scene.DrawScaled(node, to, {x, y, 1 + step % 5, step}, &pieces));
                }
            }
            REQUIRE(PixelsOf(whole) == PixelsOf(pieces));
        }
    }
}

TEST_CASE("scene.scaled: DrawScaled agrees with Canvas for a fully covered window", "[scene]")
{
    std::mt19937 random(183);
    const Surface source = RandomSurface(random, 30, 20);
    Scene scene;
    scene.SetOutput(8, 8);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    scene.SetSourceOffset(node, 5, 3, 20, 12);
    Surface copy(20, 12);
    Canvas(copy).DrawSurfacePart(source, 5, 3, 20, 12, 0, 0);
    Surface via_scene(7, 5);
    Surface via_canvas(7, 5);
    REQUIRE(scene.DrawScaled(node, {0, 0, 7, 5}, {0, 0, 7, 5}, &via_scene));
    Canvas(via_canvas).DrawSurfaceScaled(copy, {0, 0, 7, 5});
    CHECK(PixelsOf(via_scene) == PixelsOf(via_canvas));
}

TEST_CASE("scene.scaled: DrawScaled refuses what may not be read and leaves the target alone", "[scene]")
{
    std::mt19937 random(184);
    Surface source = RandomSurface(random, 10, 10);
    Scene scene;
    scene.SetOutput(20, 20);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    Surface out(8, 8);
    out.Fill(0x0A0B0C);
    const std::vector<uint32_t> before = PixelsOf(out);
    const Rectangle all{0, 0, 8, 8};

    CHECK(!scene.DrawScaled(0, all, all, &out));
    CHECK(!scene.DrawScaled(node + 100, all, all, &out));
    CHECK(!scene.DrawScaled(node, all, all, nullptr));
    Surface invalid(0, 0);
    CHECK(!scene.DrawScaled(node, all, all, &invalid));
    const NodeId empty = scene.Add(Layer::Normal);
    CHECK(!scene.DrawScaled(empty, all, all, &out));
    scene.SetSource(empty, &source);
    scene.SetSource(empty, nullptr);
    CHECK(!scene.DrawScaled(empty, all, all, &out));

    // A painter's node has no source to read.
    class Plain final : public NodePainter
    {
    public:
        void Paint(Canvas& canvas) const override
        {
            canvas.FillRectangle({0, 0, 4, 4}, 0xFF0000FF);
        }
    } plain;
    const NodeId painted = scene.Add(Layer::Normal);
    scene.SetPainter(painted, &plain, 4, 4);
    CHECK(!scene.DrawScaled(painted, all, all, &out));

    // A source that changed behind the scene's back is not read until SetSource names it again.
    Surface other = RandomSurface(random, 10, 10);
    const NodeId swapped = scene.Add(Layer::Normal);
    scene.SetSource(swapped, &other);
    CHECK(scene.DrawScaled(swapped, all, all, &out));
    other = RandomSurface(random, 7, 7);
    out.Fill(0x0A0B0C);
    CHECK(!scene.DrawScaled(swapped, all, all, &out));
    other = RandomSurface(random, 10, 10, PixelFormat::PremultipliedArgb);
    CHECK(!scene.DrawScaled(swapped, all, all, &out));
    scene.SetSource(swapped, &other);
    CHECK(scene.DrawScaled(swapped, all, all, &out));
    CHECK(PixelsOf(out) != before);

    out.Fill(0x0A0B0C);
    // Nothing is written outside the clip, and an empty clip writes nothing.
    CHECK(scene.DrawScaled(node, all, {2, 2, 3, 3}, &out));
    for (int32_t y = 0; y < 8; ++y)
    {
        for (int32_t x = 0; x < 8; ++x)
        {
            const bool inside = x >= 2 && x < 5 && y >= 2 && y < 5;
            CHECK((Pixel(out, x, y) == 0x0A0B0C) != inside);
        }
    }
    out.Fill(0x0A0B0C);
    CHECK(scene.DrawScaled(node, all, {3, 3, 0, 4}, &out));
    CHECK(PixelsOf(out) == before);
    CHECK(scene.DrawScaled(node, {0, 0, 0, 0}, all, &out));
    CHECK(PixelsOf(out) == before);
}

TEST_CASE("scene.scaled: DrawScaled does nothing from inside a painter", "[scene]")
{
    std::mt19937 random(185);
    const Surface source = RandomSurface(random, 10, 10);
    Scene scene;
    scene.SetOutput(16, 16);
    const NodeId content = scene.Add(Layer::Normal);
    scene.SetSource(content, &source);
    Surface out(4, 4);
    out.Fill(0x010203);
    const std::vector<uint32_t> before = PixelsOf(out);
    ScaledProbe probe(scene, content, &out);
    const NodeId painted = scene.Add(Layer::Effect);
    scene.SetPainter(painted, &probe, 4, 4);
    Surface target(16, 16);
    scene.Paint(&target);
    CHECK(probe.calls > 0);
    CHECK(!probe.result);
    CHECK(PixelsOf(out) == before);
    // Outside a painter the same call draws.
    CHECK(scene.DrawScaled(content, {0, 0, 4, 4}, {0, 0, 4, 4}, &out));
    CHECK(PixelsOf(out) != before);
}

TEST_CASE("scene.scaled: DrawScaled changes nothing in the scene", "[scene]")
{
    std::mt19937 random(186);
    const Surface source = RandomSurface(random, 10, 10);
    Scene scene;
    scene.SetOutput(16, 16);
    const NodeId node = scene.Add(Layer::Normal);
    scene.SetSource(node, &source);
    Surface target(16, 16);
    scene.Paint(&target);
    CHECK(scene.Damaged().Empty());
    const uint64_t passes = scene.VisibilityPasses();
    Surface out(4, 4);
    scene.DrawScaled(node, {0, 0, 4, 4}, {0, 0, 4, 4}, &out);
    CHECK(scene.Damaged().Empty());
    CHECK(scene.VisibilityPasses() == passes);
}

TEST_CASE("scene.layers: the shell's layers stack as the prototype's z-index does", "[scene]")
{
    // Added in an order that is not the stack's, each a different colour over the same point.
    const std::vector<std::pair<Layer, uint32_t>> bottom_to_top = {
        {Layer::Background, 0x010101}, {Layer::Desktop, 0x020202}, {Layer::Normal, 0x030303},
        {Layer::Effect, 0x040404},     {Layer::Dock, 0x050505},    {Layer::Flight, 0x060606},
        {Layer::Bar, 0x070707},        {Layer::Fullscreen, 0x0E0E0E}, {Layer::Overlay, 0x080808},
        {Layer::Notice, 0x090909},     {Layer::Top, 0x0A0A0A},     {Layer::Modal, 0x0B0B0B},
        {Layer::Lock, 0x0C0C0C},       {Layer::Veil, 0x0D0D0D}};
    std::vector<size_t> order = {7, 13, 2, 11, 0, 5, 9, 12, 1, 8, 3, 6, 4, 10};
    for (size_t rotation = 0; rotation < order.size(); ++rotation)
    {
        std::rotate(order.begin(), order.begin() + 1, order.end());
        Scene scene;
        scene.SetOutput(10, 10);
        std::vector<Surface> sources;
        sources.reserve(bottom_to_top.size());
        std::vector<NodeId> nodes(bottom_to_top.size());
        for (const size_t index : order)
        {
            sources.push_back(
                MakeSurface(10, 10, PixelFormat::Xrgb, bottom_to_top[index].second));
        }
        for (size_t at = 0; at < order.size(); ++at)
        {
            const size_t index = order[at];
            nodes[index] = scene.Add(bottom_to_top[index].first);
            scene.SetSource(nodes[index], &sources[at]);
        }
        Surface target(10, 10);
        scene.Paint(&target);
        CHECK(Pixel(target, 5, 5) == 0x0D0D0DU);
        // Taking the top away one at a time shows the next one down, and input skips the layers
        // that are only drawn: Background never takes it, nor Effect and Flight.
        for (size_t index = bottom_to_top.size(); index > 0; --index)
        {
            const Layer layer = bottom_to_top[index - 1].first;
            const bool takes = layer != Layer::Background && layer != Layer::Effect &&
                               layer != Layer::Flight && layer != Layer::Veil;
            if (takes)
            {
                CHECK(scene.NodeAt(5, 5) == nodes[index - 1]);
            }
            scene.Remove(nodes[index - 1]);
            scene.Paint(&target);
            if (index > 1)
            {
                CHECK(Pixel(target, 5, 5) == bottom_to_top[index - 2].second);
            }
        }
    }
}

TEST_CASE("scene.layers: the curtain in Lock hides every layer below it (T7, I3)", "[scene][curtain]")
{
    std::mt19937 random(431);
    const Layer below[] = {Layer::Background, Layer::Desktop, Layer::Normal,     Layer::Effect,
                           Layer::Dock,       Layer::Flight,  Layer::Bar,        Layer::Fullscreen,
                           Layer::Overlay,    Layer::Notice,  Layer::Top,        Layer::Modal};
    const Surface wallpaper = MakeSurface(48, 40, PixelFormat::Xrgb, 0x335577);
    for (const Curtain::Look look : {Curtain::Look::Dark, Curtain::Look::Wallpaper})
    {
        Surface alone_target(48, 40);
        {
            Scene alone;
            alone.SetOutput(48, 40);
            Curtain curtain(&alone);
            curtain.SetOutput(48, 40);
            curtain.SetWallpaper(&wallpaper);
            curtain.Show(look);
            alone.Paint(&alone_target);
        }
        for (int round = 0; round < 1000; ++round)
        {
            Scene scene;
            scene.SetOutput(48, 40);
            Curtain curtain(&scene);
            curtain.SetOutput(48, 40);
            curtain.SetWallpaper(&wallpaper);
            std::vector<Surface> sources;
            sources.reserve(12);
            const size_t count = 1 + random() % 12;
            for (size_t index = 0; index < count; ++index)
            {
                sources.push_back(RandomSurface(random, 1 + random() % 60, 1 + random() % 50));
                const NodeId node = scene.Add(below[random() % std::size(below)]);
                scene.SetSource(node, &sources.back());
                scene.SetPosition(node, int32_t(random() % 70) - 10, int32_t(random() % 60) - 10);
            }
            curtain.Show(look);
            Surface target(48, 40);
            scene.Paint(&target);
            REQUIRE(PixelsOf(target) == PixelsOf(alone_target));
            curtain.Hide();
            scene.Paint(&target);
            curtain.Show(look);
            scene.Paint(&target);
            REQUIRE(PixelsOf(target) == PixelsOf(alone_target));
        }
    }
}

TEST_CASE("scene.layers: input skips Background, Effect and Flight whatever is above or below",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(10, 10);
    const Surface square = MakeSurface(10, 10, PixelFormat::Xrgb, 0x111111);
    const NodeId icons = scene.Add(Layer::Desktop);
    const NodeId effect = scene.Add(Layer::Effect);
    const NodeId flight = scene.Add(Layer::Flight);
    scene.SetSource(icons, &square);
    scene.SetSource(effect, &square);
    scene.SetSource(flight, &square);
    CHECK(scene.NodeAt(5, 5) == icons);
    scene.Remove(icons);
    CHECK(scene.NodeAt(5, 5) == 0);
    const NodeId window = scene.Add(Layer::Normal);
    scene.SetSource(window, &square);
    CHECK(scene.NodeAt(5, 5) == window);
    // The desktop's icons are below a window, the dock above it.
    const NodeId again = scene.Add(Layer::Desktop);
    scene.SetSource(again, &square);
    CHECK(scene.NodeAt(5, 5) == window);
    const NodeId dock = scene.Add(Layer::Dock);
    scene.SetSource(dock, &square);
    CHECK(scene.NodeAt(5, 5) == dock);
}

TEST_CASE("scene.input rectangle: a node takes input only inside it, and is drawn all the same",
          "[scene]")
{
    Scene scene;
    scene.SetOutput(30, 30);
    const Surface below = MakeSurface(30, 30, PixelFormat::Xrgb, 0x112233);
    const Surface layer = MakeSurface(20, 20, PixelFormat::Xrgb, 0x445566);
    const NodeId window = scene.Add(Layer::Normal);
    const NodeId dock = scene.Add(Layer::Dock);
    scene.SetSource(window, &below);
    scene.SetSource(dock, &layer);
    scene.SetPosition(dock, 5, 5);
    Surface target(30, 30);
    scene.Paint(&target);

    // The box is the middle 10x10 of the 20x20 buffer (a shadow of 5 round it).
    scene.SetInputRect(dock, Rectangle{5, 5, 10, 10});
    CHECK(scene.Damaged().Empty());
    CHECK(scene.NodeAt(12, 12) == dock);
    CHECK(scene.NodeAt(10, 10) == dock);
    CHECK(scene.NodeAt(14, 14) == dock);
    CHECK(scene.NodeAt(19, 19) == dock);
    CHECK(scene.NodeAt(9, 9) == window);
    CHECK(scene.NodeAt(20, 20) == window);
    CHECK(scene.NodeAt(8, 20) == window);
    CHECK(scene.NodeAt(24, 24) == window);
    CHECK(Pixel(target, 6, 6) == 0x445566U);
    // It follows the node, is in node coordinates and survives a raise.
    scene.SetPosition(dock, 0, 0);
    CHECK(scene.NodeAt(7, 7) == dock);
    CHECK(scene.NodeAt(4, 4) == window);
    scene.Raise(dock);
    CHECK(scene.NodeAt(7, 7) == dock);
    CHECK(scene.NodeAt(16, 16) == window);
    // An empty rectangle takes nothing; clearing it gives the whole node back.
    scene.SetInputRect(dock, Rectangle{5, 5, 0, 0});
    CHECK(scene.NodeAt(7, 7) == window);
    scene.SetInputRect(dock, Rectangle{-5, -5, 10, 10});
    CHECK(scene.NodeAt(2, 2) == dock);
    CHECK(scene.NodeAt(6, 6) == window);
    scene.ClearInputRect(dock);
    CHECK(scene.NodeAt(16, 16) == dock);
    // A node the scene does not have, and 0, change nothing.
    scene.SetInputRect(0, Rectangle{0, 0, 1, 1});
    scene.SetInputRect(9999, Rectangle{0, 0, 1, 1});
    scene.ClearInputRect(9999);
    // Input off still wins inside the rectangle.
    scene.SetInputRect(dock, Rectangle{0, 0, 20, 20});
    scene.SetInput(dock, false);
    CHECK(scene.NodeAt(7, 7) == window);
    // The picture is the same with and without it.
    scene.Paint(&target);
    Surface full(30, 30);
    FullRepaint(scene, &full, 30, 30);
    CHECK(SamePicture(target, full, 30, 30));
}

TEST_CASE("scene.set layer: a moved node is where a node added there would be, in 1000 random "
          "scenes (T29)",
          "[scene][fullscreen]")
{
    const Layer layers[] = {Layer::Desktop, Layer::Normal, Layer::Dock,       Layer::Bar,
                            Layer::Fullscreen, Layer::Overlay, Layer::Notice, Layer::Modal};
    std::mt19937 random(2929);
    struct Spec
    {
        Layer layer;
        int32_t x;
        int32_t y;
        int32_t size;
        uint32_t color;
    };
    for (int round = 0; round < 1000; ++round)
    {
        const size_t count = 2 + random() % 6;
        std::vector<Spec> specs;
        for (size_t index = 0; index < count; ++index)
        {
            specs.push_back({layers[random() % std::size(layers)], static_cast<int32_t>(random() % 12),
                             static_cast<int32_t>(random() % 12),
                             static_cast<int32_t>(6 + random() % 12),
                             static_cast<uint32_t>(0x101010 * (index + 1))});
        }
        const size_t moved = random() % count;
        Layer to = layers[random() % std::size(layers)];
        if (to == specs[moved].layer)
        {
            // The same layer is a no-op that keeps the node's place, not a move to the top.
            to = to == Layer::Modal ? Layer::Desktop : Layer::Modal;
        }
        std::vector<Surface> sources;
        sources.reserve(count);
        for (const Spec& spec : specs)
        {
            sources.push_back(MakeSurface(spec.size, spec.size, PixelFormat::Xrgb, spec.color));
        }

        Scene moving;
        moving.SetOutput(24, 24);
        std::vector<NodeId> first(count);
        for (size_t index = 0; index < count; ++index)
        {
            first[index] = moving.Add(specs[index].layer);
            moving.SetSource(first[index], &sources[index]);
            moving.SetPosition(first[index], specs[index].x, specs[index].y);
        }
        Surface shown(24, 24);
        moving.Paint(&shown);
        moving.SetLayer(first[moved], to);

        Scene added;
        added.SetOutput(24, 24);
        std::vector<NodeId> second(count);
        for (size_t index = 0; index < count; ++index)
        {
            if (index == moved)
            {
                continue;
            }
            second[index] = added.Add(specs[index].layer);
            added.SetSource(second[index], &sources[index]);
            added.SetPosition(second[index], specs[index].x, specs[index].y);
        }
        second[moved] = added.Add(to);
        added.SetSource(second[moved], &sources[moved]);
        added.SetPosition(second[moved], specs[moved].x, specs[moved].y);

        // Painting only the damage the move left gives the picture of a scene built that way.
        moving.Paint(&shown);
        Surface expected(24, 24);
        added.Paint(&expected);
        INFO("round " << round);
        CHECK(SamePicture(shown, expected, 24, 24));
        for (int32_t y = 0; y < 24; y += 5)
        {
            for (int32_t x = 0; x < 24; x += 5)
            {
                const auto index_of = [](const std::vector<NodeId>& nodes, NodeId node)
                { return std::find(nodes.begin(), nodes.end(), node) - nodes.begin(); };
                const NodeId hit = moving.NodeAt(x, y);
                const NodeId want = added.NodeAt(x, y);
                const bool same = hit == 0 ? want == 0
                                           : want != 0 && index_of(first, hit) == index_of(second, want);
                CHECK(same);
            }
        }
    }
}

TEST_CASE("scene.set layer: Fullscreen sits above the bar and below popups, notices and Modal (I27)",
          "[scene][fullscreen]")
{
    Scene scene;
    scene.SetOutput(12, 12);
    const Surface bar_source = MakeSurface(12, 4, PixelFormat::Xrgb, 0x111111);
    const Surface game_source = MakeSurface(12, 12, PixelFormat::Xrgb, 0x222222);
    const Surface popup_source = MakeSurface(4, 4, PixelFormat::Xrgb, 0x333333);
    const NodeId bar = scene.Add(Layer::Bar);
    scene.SetSource(bar, &bar_source);
    const NodeId game = scene.Add(Layer::Normal);
    scene.SetSource(game, &game_source);
    const NodeId popup = scene.Add(Layer::Overlay);
    scene.SetSource(popup, &popup_source);
    Surface target(12, 12);
    scene.Paint(&target);
    CHECK(Pixel(target, 6, 2) == 0x111111U);
    CHECK(scene.NodeAt(6, 2) == bar);

    scene.SetLayer(game, Layer::Fullscreen);
    scene.Paint(&target);
    CHECK(Pixel(target, 6, 2) == 0x222222U);
    CHECK(scene.NodeAt(6, 2) == game);
    CHECK(Pixel(target, 1, 1) == 0x333333U);
    CHECK(scene.NodeAt(1, 1) == popup);

    // Back in Normal, the bar is over it again, and the repaint is the damage alone.
    scene.SetLayer(game, Layer::Normal);
    scene.Paint(&target);
    CHECK(Pixel(target, 6, 2) == 0x111111U);
    CHECK(Pixel(target, 6, 8) == 0x222222U);
    Surface full(12, 12);
    FullRepaint(scene, &full, 12, 12);
    CHECK(SamePicture(target, full, 12, 12));

    // The same layer, an unknown node and a call from nowhere change nothing.
    scene.SetLayer(game, Layer::Normal);
    scene.SetLayer(9999, Layer::Modal);
    CHECK(scene.Damaged().Empty());
}
