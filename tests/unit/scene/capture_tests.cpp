#include "scene/picture.h"
#include "scene/scene.h"
#include "scene/shell_fixture.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/client/window.h"
#include "user/desktop/session/control.h"
#include "user/desktop/shell/shell_app.h"
#include "user/desktop/wire/encoder.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/gallery.h"
#include "user/ui/layout.h"
#include "user/ui/tokens.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define FEATHEROS_ALLOCATION_HOOKS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define FEATHEROS_ALLOCATION_HOOKS 1
#endif
#endif

#ifdef FEATHEROS_ALLOCATION_HOOKS
#include <sanitizer/allocator_interface.h>
#endif

namespace
{

namespace UI = FeatherOS::UI;
namespace Graphics = FeatherOS::Graphics;
namespace Desktop = FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;
using FeatherOS::Testing::ExpectPicture;
using FeatherOS::Testing::NoHome;
using FeatherOS::Testing::Scene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;
constexpr uint32_t Canary = 0x5AC0FFEE;

W::Capture OfScreen()
{
    return {0, 0, W::CaptureScreen, 0, 0, 0, 0, 0, 0};
}

W::Capture OfRectangle(int32_t x, int32_t y, int32_t width, int32_t height)
{
    return {0, 0, W::CaptureRectangle, 0, x, y, width, height, 0};
}

W::Capture OfWindow(Desktop::SurfaceId surface, uint32_t flags = 0)
{
    return {0, 0, W::CaptureWindow, surface, 0, 0, 0, 0, flags};
}

Graphics::Surface Crop(const Graphics::Surface& picture, const UI::Rectangle& area)
{
    Graphics::Surface part(area.width, area.height, picture.Format());
    for (int32_t y = 0; y < area.height; ++y)
    {
        for (int32_t x = 0; x < area.width; ++x)
        {
            part.Pixels()[static_cast<size_t>(y) * static_cast<size_t>(area.width) +
                          static_cast<size_t>(x)] = picture.PixelAt(area.x + x, area.y + y);
        }
    }
    return part;
}

bool Same(const Graphics::Surface& left, const Graphics::Surface& right)
{
    return FeatherOS::Testing::ComparePictures(left, right).same;
}

bool AllOpaque(const Graphics::Surface& picture)
{
    for (int32_t y = 0; y < picture.Height(); ++y)
    {
        for (int32_t x = 0; x < picture.Width(); ++x)
        {
            if ((picture.PixelAt(x, y) >> 24) != 0xFF)
            {
                return false;
            }
        }
    }
    return true;
}

// A client of its own with one capture buffer, so that two can ask in one wake.
class Asker final : public Desktop::Listener
{
public:
    Asker(Scene& scene, const char* app_id, uint32_t width = Width, uint32_t height = Height)
        : m_scene(scene),
          m_connection(&scene.LaunchGuest(app_id, Desktop::Session::RoleTester))
    {
        m_connection.SetListener(this);
        REQUIRE(m_connection.Open(app_id));
        REQUIRE(m_connection.CreateCaptureBuffer(width, height, &m_buffer));
        std::fill_n(m_buffer.pixels, Pixels(), Canary);
    }

    ~Asker() override
    {
        m_connection.DestroyCaptureBuffer(&m_buffer);
    }

    void Ask(const W::Capture& what)
    {
        REQUIRE(m_connection.Capture(++m_serial, m_buffer.number, what));
    }

    void Turn()
    {
        m_scene.Service();
        m_connection.Dispatch(0);
    }

    template <typename Body> void Raw(uint32_t object, const Body& body)
    {
        uint8_t message[W::MaxMessageSize];
        const size_t size = W::Encode(object, body, message, sizeof(message));
        REQUIRE(size != 0);
        REQUIRE(m_connection.SendRaw(message, size));
    }

    void DestroyBuffer()
    {
        uint8_t message[W::MaxMessageSize];
        const size_t size = W::EncodeBare(W::Opcode::DestroyBuffer, m_buffer.number, message,
                                          sizeof(message));
        REQUIRE(size != 0);
        REQUIRE(m_connection.SendRaw(message, size));
    }

    void OnCaptured(const W::Captured& captured) override
    {
        answers.push_back(captured);
    }

    uint32_t Status() const
    {
        return answers.empty() ? 0 : answers.back().status;
    }

    size_t Pixels() const
    {
        return m_buffer.bytes / sizeof(uint32_t);
    }

    // Whether every pixel from `first` on still holds the canary.
    bool UntouchedFrom(size_t first) const
    {
        return std::all_of(m_buffer.pixels + first, m_buffer.pixels + Pixels(),
                           [](uint32_t pixel) { return pixel == Canary; });
    }

    Graphics::Surface Picture(int32_t width, int32_t height) const
    {
        const Graphics::Surface view = Graphics::Surface::View(
            m_buffer.pixels, width, height, Graphics::PixelFormat::PremultipliedArgb);
        return view;
    }

    // The fakes' memory is writable whatever was asked, so what was asked is checked.
    bool MappedWritable() const
    {
        return m_scene.MappedWritable(m_buffer.pixels);
    }

    Desktop::Connection& Connection()
    {
        return m_connection;
    }

    uint32_t Buffer() const
    {
        return m_buffer.number;
    }

    std::vector<W::Captured> answers;

private:
    Scene& m_scene;
    Desktop::Connection m_connection;
    Desktop::Connection::CaptureBuffer m_buffer;
    uint32_t m_serial = 0;
};

UI::Window* OpenGallery(Scene& scene, UI::Application** program = nullptr)
{
    UI::Application& application = scene.Launch("elements");
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("UI Elements", UI::GalleryWindowSize);
    REQUIRE(window != nullptr);
    UI::BuildGallery(*window, {});
    REQUIRE(scene.WaitIdle());
    if (program != nullptr)
    {
        *program = &application;
    }
    return window;
}

void OpenMenu(Scene& scene)
{
    for (int stop = 0;
         stop < 64 && !scene.Find("elements/Button:Open menu").Has(UI::State::Focused); ++stop)
    {
        scene.Key("Tab");
        REQUIRE(scene.WaitIdle());
    }
    scene.Key("Enter");
    REQUIRE(scene.WaitIdle());
    REQUIRE(scene.OpenPopups().size() == 1);
}

#ifdef FEATHEROS_ALLOCATION_HOOKS
bool Counting = false;
size_t Largest = 0;

void Allocated(const volatile void*, size_t size)
{
    if (Counting)
    {
        Largest = std::max(Largest, size);
    }
}

void Freed(const volatile void*)
{
}
#endif

} // namespace

TEST_CASE("capture: the pixels go to the asker's buffer alone", "[harness][capture]")
{
    Scene scene(Width, Height);
    OpenGallery(scene);
    Asker first(scene, "first");
    Asker asker(scene, "asker");
    Asker last(scene, "last");
    REQUIRE(scene.WaitIdle());
    asker.Ask(OfScreen());
    asker.Turn();
    REQUIRE(asker.Status() == W::CaptureDone);
    const W::Captured& answer = asker.answers.back();
    CHECK(answer.x == 0);
    CHECK(answer.y == 0);
    CHECK(answer.width == Width);
    CHECK(answer.height == Height);
    CHECK(answer.flags == W::CapturedOpaque);
    CHECK(first.answers.empty());
    CHECK(last.answers.empty());
    CHECK(first.UntouchedFrom(0));
    CHECK(last.UntouchedFrom(0));
    const Graphics::Surface picture = asker.Picture(Width, Height);
    CHECK(AllOpaque(picture));
    ExpectPicture(picture, scene.ComposeAfresh(), "capture_asker");
}

TEST_CASE("capture: the screen is what Compose draws, without the pointer",
          "[harness][picture][capture]")
{
    const auto theme = GENERATE(UI::ThemeId::Dusk, UI::ThemeId::Paper);
    const int32_t scale = GENERATE(1000, 2000);
    CAPTURE(static_cast<int>(theme), scale);
    const int32_t width = Width * scale / 1000;
    const int32_t height = Height * scale / 1000;
    Scene scene(width, height, scale, theme);
    UI::Window* window = OpenGallery(scene);
    OpenMenu(scene);
    const UI::Rectangle menu = scene.ScreenOf(scene.Find("elements/Menu"));
    scene.MovePointer(menu.x + menu.width + 20, menu.y + 20);
    REQUIRE(scene.WaitIdle());

    const auto compare = [&](const std::string& name)
    {
        const Scene::Shot shot = scene.Capture(OfScreen());
        REQUIRE(shot.answer.status == W::CaptureDone);
        const Graphics::Surface with_pointer = scene.Screen();
        const Graphics::Surface composed = scene.ComposeAfresh();
        // The pointer is on the screen and in neither picture.
        CHECK_FALSE(Same(with_pointer, composed));
        ExpectPicture(shot.picture, composed, name);
        CHECK(AllOpaque(shot.picture));

        const UI::Rectangle part{width / 5, height / 7, width / 2, height / 3};
        const Scene::Shot cut =
            scene.Capture(OfRectangle(part.x, part.y, part.width, part.height));
        REQUIRE(cut.answer.status == W::CaptureDone);
        CHECK(cut.answer.x == part.x);
        CHECK(cut.answer.y == part.y);
        ExpectPicture(cut.picture, Crop(composed, part), name + "_part");
        REQUIRE(scene.WaitIdle());
    };
    const std::string name =
        "capture_" + std::to_string(static_cast<int>(theme)) + "_" + std::to_string(scale);
    compare(name + "_menu");

    scene.Key("Escape");
    REQUIRE(scene.WaitIdle());
    window->ShowDialog("Replace notes.txt?", "A file with this name already exists.",
                       {{"Cancel", UI::ButtonKind::Default, [] {}}}, [] {});
    REQUIRE(scene.WaitIdle());
    compare(name + "_dialog");
}

TEST_CASE("capture: a rectangle is cut to the output", "[harness][capture]")
{
    Scene scene(Width, Height);
    const Scene::Shot over = scene.Capture(OfRectangle(Width - 10, -5, 50, 20));
    REQUIRE(over.answer.status == W::CaptureDone);
    CHECK(over.answer.x == Width - 10);
    CHECK(over.answer.y == 0);
    CHECK(over.answer.width == 10);
    CHECK(over.answer.height == 15);
    CHECK(scene.Capture(OfRectangle(Width, 0, 5, 5)).answer.status == W::CaptureEmpty);
    CHECK(scene.Capture(OfRectangle(-5, -5, 5, 5)).answer.status == W::CaptureEmpty);
}

TEST_CASE("capture: nothing is drawn while the screen is closed or hidden",
          "[harness][capture]")
{
    Scene scene(Width, Height);
    OpenGallery(scene);
    const Graphics::Surface open = scene.Capture(OfScreen()).picture;
    Asker first(scene, "first");
    Asker second(scene, "second");
    REQUIRE(scene.WaitIdle());
    const bool lock = GENERATE(true, false);
    CAPTURE(lock);
    first.Ask(OfScreen());
    second.Ask(OfScreen());
    first.Turn();
    second.Connection().Dispatch(0);
    REQUIRE(first.Status() == W::CaptureDone);
    REQUIRE(second.answers.empty());
    // Between the request and the run.
    if (lock)
    {
        scene.SetScreenClosed(true);
    }
    else
    {
        scene.SetOutputHidden(true);
    }
    second.Turn();
    CHECK(second.Status() == W::CaptureClosed);
    CHECK(second.UntouchedFrom(0));

    scene.SetScreenClosed(false);
    scene.SetOutputHidden(false);
    REQUIRE(scene.WaitIdle());
    const Scene::Shot again = scene.Capture(OfScreen());
    REQUIRE(again.answer.status == W::CaptureDone);
    ExpectPicture(again.picture, open, "capture_reopened");
}

TEST_CASE("capture: a window alone, whatever covers it", "[harness][capture]")
{
    const NoHome no_home;
    Scene scene(Width, Height);
    UI::Application& shell_program = scene.LaunchShell("shell");
    shell_program.SetStill(true);
    FeatherOS::Desktop::Shell::ShellOptions options;
    options.apps = "/nonexistent-apps";
    options.clock = "2026-11-30 09:41";
    FeatherOS::Desktop::Shell::ShellApp shell(shell_program, scene.ConnectionOf(shell_program),
                                              options);
    REQUIRE(shell.Start());
    REQUIRE(scene.WaitIdle());
    OpenGallery(scene);
    const Desktop::SurfaceId lower = scene.Windows().back().surface;
    UI::Application& other = scene.Launch("cover");
    other.SetStill(true);
    REQUIRE(other.OpenWindow("Cover", {500, 400}) != nullptr);
    REQUIRE(scene.WaitIdle());

    const Scene::Shot covered = scene.Capture(OfWindow(lower));
    REQUIRE(covered.answer.status == W::CaptureDone);
    CHECK(covered.answer.flags == 0);
    const UI::Rectangle box{covered.answer.x, covered.answer.y,
                            static_cast<int32_t>(covered.answer.width),
                            static_cast<int32_t>(covered.answer.height)};
    CHECK(box.width > UI::GalleryWindowSize.width);
    const Graphics::Surface screen = scene.Capture(OfScreen()).picture;
    CHECK_FALSE(Same(covered.picture,
                     Crop(screen, {box.x, box.y, std::min(box.width, Width - box.x),
                                   std::min(box.height, Height - box.y)})));

    scene.Kill(other);
    REQUIRE(scene.WaitIdle());
    // The same window under no cover; it has the focus now, so its frame and shadow differ.
    const Scene::Shot alone = scene.Capture(OfWindow(lower, W::CaptureNoShadow));
    REQUIRE(alone.answer.status == W::CaptureDone);
    UI::Application& again = scene.Launch("cover");
    again.SetStill(true);
    REQUIRE(again.OpenWindow("Cover", {500, 400}) != nullptr);
    REQUIRE(scene.WaitIdle());
    const Scene::Shot under = scene.Capture(OfWindow(lower, W::CaptureNoShadow));
    REQUIRE(under.answer.status == W::CaptureDone);
    CHECK(under.answer.width == alone.answer.width);
    CHECK(under.answer.width < covered.answer.width);
    // The content below the title bar does not depend on the focus.
    const UI::Rectangle content{1, 60, static_cast<int32_t>(alone.answer.width) - 2,
                                static_cast<int32_t>(alone.answer.height) - 80};
    ExpectPicture(Crop(under.picture, content), Crop(alone.picture, content), "capture_window");
}

TEST_CASE("capture: a window's picture holds no popup of its own", "[harness][capture]")
{
    Scene scene(Width, Height);
    OpenGallery(scene);
    const Desktop::SurfaceId surface = scene.Windows().back().surface;
    OpenMenu(scene);
    const Scene::Popup popup = scene.OpenPopups().back();
    const Scene::Shot open = scene.Capture(OfWindow(surface));
    REQUIRE(open.answer.status == W::CaptureDone);
    CHECK(scene.Capture(OfWindow(popup.surface)).answer.status == W::CaptureNoWindow);
    const Graphics::Surface screen = scene.Capture(OfScreen()).picture;
    scene.Key("Escape");
    REQUIRE(scene.WaitIdle());
    REQUIRE(scene.OpenPopups().empty());
    const Scene::Shot closed = scene.Capture(OfWindow(surface));
    REQUIRE(closed.answer.status == W::CaptureDone);

    const int32_t left = std::max(popup.x, open.answer.x);
    const int32_t top = std::max(popup.y, open.answer.y);
    const int32_t right = std::min(popup.x + popup.width,
                                   open.answer.x + static_cast<int32_t>(open.answer.width));
    const int32_t bottom = std::min(popup.y + popup.height,
                                    open.answer.y + static_cast<int32_t>(open.answer.height));
    REQUIRE(right > left);
    REQUIRE(bottom > top);
    const UI::Rectangle inside{left - open.answer.x, top - open.answer.y, right - left,
                               bottom - top};
    ExpectPicture(Crop(open.picture, inside), Crop(closed.picture, inside), "capture_popup");
    CHECK_FALSE(Same(Crop(open.picture, inside),
                     Crop(screen, {left, top, right - left, bottom - top})));
}

TEST_CASE("capture: only a window on the screen can be named", "[harness][capture]")
{
    Scene scene(Width, Height);
    OpenGallery(scene);
    const Desktop::SurfaceId surface = scene.Windows().back().surface;
    CHECK(scene.Capture(OfWindow(surface + 1000)).answer.status == W::CaptureNoWindow);

    scene.Key("Super+Up");
    REQUIRE(scene.WaitIdle());
    const Scene::Shot maximized = scene.Capture(OfWindow(surface, W::CaptureNoShadow));
    REQUIRE(maximized.answer.status == W::CaptureDone);
    CHECK(maximized.answer.flags == W::CapturedOpaque);
    CHECK(AllOpaque(maximized.picture));

    scene.Key("Ctrl+2");
    REQUIRE(scene.WaitIdle());
    CHECK(scene.Capture(OfWindow(surface)).answer.status == W::CaptureNoWindow);
    scene.Key("Ctrl+1");
    REQUIRE(scene.WaitIdle());
    CHECK(scene.Capture(OfWindow(surface)).answer.status == W::CaptureDone);

    scene.Key("Super+M");
    REQUIRE(scene.WaitIdle());
    CHECK(scene.Capture(OfWindow(surface)).answer.status == W::CaptureNoWindow);
}

TEST_CASE("capture: one run per wake, and nothing that grows with the pixels",
          "[harness][capture]")
{
    Scene scene(1920, 1080);
    OpenGallery(scene);
    Asker first(scene, "first", 1920, 1080);
    Asker second(scene, "second", 1920, 1080);
    REQUIRE(scene.WaitIdle());
    CHECK(scene.Timeout() != 0);
    int started = 0;
    scene.SetCaptureProbe(
        [&started](bool starting)
        {
            started += starting ? 1 : 0;
#ifdef FEATHEROS_ALLOCATION_HOOKS
            Counting = starting;
#endif
        });
#ifdef FEATHEROS_ALLOCATION_HOOKS
    static const int installed = __sanitizer_install_malloc_and_free_hooks(&Allocated, &Freed);
    REQUIRE(installed != 0);
    Largest = 0;
#endif
    first.Ask(OfScreen());
    second.Ask(OfScreen());
    first.Turn();
    second.Connection().Dispatch(0);
    CHECK(started == 1);
    CHECK(first.Status() == W::CaptureDone);
    CHECK(second.answers.empty());
    // The second must not wait for input that has nothing to do with it.
    CHECK(scene.Timeout() == 0);
    second.Turn();
    CHECK(started == 2);
    CHECK(second.Status() == W::CaptureDone);
    CHECK(scene.Timeout() != 0);
#ifdef FEATHEROS_ALLOCATION_HOOKS
    CHECK(Largest > 0);
    CHECK(Largest <= Desktop::Scene::MaximumSnapshotNodes * sizeof(Desktop::NodeId));
#endif
    scene.SetCaptureProbe({});
}

TEST_CASE("capture: no write past the picture, none to a buffer in use or gone",
          "[harness][capture]")
{
    Scene scene(Width, Height);
    Asker asker(scene, "asker", 200, 200);
    REQUIRE(scene.WaitIdle());

    asker.Ask(OfRectangle(0, 0, 100, 50));
    asker.Turn();
    REQUIRE(asker.Status() == W::CaptureDone);
    CHECK(asker.MappedWritable());
    CHECK_FALSE(asker.UntouchedFrom(0));
    CHECK(asker.UntouchedFrom(100 * 50));

    Asker small(scene, "small", 8, 8);
    small.Ask(OfRectangle(0, 0, 9, 8));
    small.Turn();
    CHECK(small.Status() == W::CaptureTooSmall);
    CHECK(small.answers.back().width == 9);
    CHECK(small.answers.back().height == 8);
    CHECK(small.UntouchedFrom(0));

    Asker destroyed(scene, "destroyed", 200, 200);
    destroyed.Ask(OfRectangle(0, 0, 100, 50));
    destroyed.DestroyBuffer();
    destroyed.Turn();
    CHECK(destroyed.Status() == W::CaptureGone);
    CHECK(destroyed.UntouchedFrom(0));

    Asker attached(scene, "attached", 200, 200);
    Desktop::Window window;
    REQUIRE(window.Create(&attached.Connection(), 200, 200));
    REQUIRE(scene.WaitIdle());
    attached.Ask(OfRectangle(0, 0, 100, 50));
    attached.Raw(window.Number(), W::Attach{attached.Buffer()});
    attached.Turn();
    CHECK(attached.Status() == W::CaptureGone);
    CHECK(attached.UntouchedFrom(0));
    window.Destroy();
}

TEST_CASE("capture: a protected field shows bullets and nothing of its text",
          "[harness][capture]")
{
    const auto picture = [](const char* text, bool protect)
    {
        Scene scene(Width, Height);
        UI::Application& application = scene.Launch("secrets");
        application.SetStill(true);
        UI::Window* window = application.OpenWindow("Secrets", {320, 120});
        REQUIRE(window != nullptr);
        auto field = std::make_unique<UI::TextField>(*window);
        field->SetLabel("Password");
        field->SetProtected(protect);
        REQUIRE(field->SetText(text));
        auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        content->Add(std::move(field));
        window->GetRoot().SetContent(std::move(content));
        REQUIRE(scene.WaitIdle());
        const Scene::Shot shot = scene.Capture(OfScreen());
        REQUIRE(shot.answer.status == W::CaptureDone);
        return shot.picture;
    };
    const Graphics::Surface secret = picture("secret", true);
    CHECK(Same(secret, picture("zzzzzz", true)));
    CHECK_FALSE(Same(secret, picture("secret", false)));
    CHECK_FALSE(Same(secret, picture("", true)));
}
