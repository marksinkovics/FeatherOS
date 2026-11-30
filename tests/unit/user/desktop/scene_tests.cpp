#include <catch2/catch_test_macros.hpp>

#include "user/desktop/scene/scene.h"
#include "user/graphics/blend.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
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
        assigned = owning; // an owning copy replaces the view; the memory is neither freed nor written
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
    // The owner's memory is freed when the view takes its place (ASan finds a leak or a double free).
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
        static const int32_t Sizes[][2] = {{8, 6},  {8, 6},  {20, 14}, {20, 14},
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
    const auto channel = [&](int shift) {
        return (alpha == 0 ? 0 : ((noise >> shift) & 0xFFU) % (alpha + 1)) << shift;
    };
    return alpha << 24 | channel(16) | channel(8) | channel(0);
}

void Rig::Randomize(Surface& surface, const Rectangle& part)
{
    const int64_t bottom = std::min<int64_t>(static_cast<int64_t>(part.y) + part.height,
                                             surface.Height());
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
    Spec* spec = m_model.nodes.empty()
                     ? nullptr
                     : &m_model.nodes[static_cast<size_t>(
                           Below(static_cast<int>(m_model.nodes.size())))];
    const auto place = [&](const Spec& node) {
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
        fresh.layer = static_cast<Layer>(Below(3));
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
                        static_cast<size_t>(source->Width()) * static_cast<size_t>(source->Height()) *
                            sizeof(uint32_t));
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
    CHECK(outside_output == [&] {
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
                const auto build = [&](uint32_t value) {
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
            const NodeId id = scene.Add(static_cast<Layer>(below(3)));
            ids.push_back(id);
            scene.SetSource(id, below(8) == 0 ? nullptr : item.normal.get());
            scene.SetPosition(id, static_cast<int32_t>(below(40)) - 10,
                              static_cast<int32_t>(below(30)) - 8);
            static const uint8_t Opacities[] = {0, 128, 255, 255, 255};
            scene.SetOpacity(id, Opacities[below(5)]);
            Region claim;
            for (uint32_t part = below(3); part > 0; --part)
            {
                claim.Add(Rectangle{static_cast<int32_t>(below(16)) - 3,
                                    static_cast<int32_t>(below(12)) - 2,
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
