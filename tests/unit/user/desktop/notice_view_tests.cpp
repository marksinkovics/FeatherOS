#include <catch2/catch_test_macros.hpp>

#include "../ui/render_support.h"

#include "user/desktop/shell/popover.h"
#include "user/desktop/shell/toast_layer.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/art.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeySpace = 57;

Wire::Notify Make(uint32_t id, const std::string& text, uint32_t glyph = 0)
{
    Wire::Notify notify = {};
    notify.id = id;
    notify.glyph = glyph;
    memcpy(notify.text, text.data(), std::min<size_t>(text.size(), Wire::NoticeTextLength));
    return notify;
}

// Layer windows over off-screen hosts; a closed one waits in `dead` so that a window that ends
// itself is not destroyed under its own handler.
struct Surfaces
{
    struct Layer
    {
        std::unique_ptr<UI::OffscreenHost> host;
        std::unique_ptr<UI::Window> window;
        Wire::SetLayer placement = {};
        UI::Size size{0, 0};
    };

    std::vector<std::unique_ptr<Layer>> live;
    std::vector<std::unique_ptr<Layer>> dead;
    int opened = 0;
    int closed = 0;
    int resized = 0;
    int32_t scale = 1000;

    UI::Window* Open(const Wire::SetLayer& placement, UI::Size size)
    {
        auto layer = std::make_unique<Layer>();
        layer->host = std::make_unique<UI::OffscreenHost>(size);
        layer->host->SetScale(scale);
        layer->window = std::make_unique<UI::Window>(*layer->host);
        layer->window->SetTextSource(&UI::KeyToCodePoint);
        layer->placement = placement;
        layer->size = size;
        UI::Window* window = layer->window.get();
        live.push_back(std::move(layer));
        ++opened;
        return window;
    }

    bool Resize(UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
    {
        for (auto& layer : live)
        {
            if (layer->window.get() == window)
            {
                layer->host->Resize(size);
                layer->placement = placement;
                layer->size = size;
                ++resized;
                return true;
            }
        }
        return false;
    }

    void Close(UI::Window* window)
    {
        for (auto it = live.begin(); it != live.end(); ++it)
        {
            if ((*it)->window.get() == window)
            {
                dead.push_back(std::move(*it));
                live.erase(it);
                ++closed;
                return;
            }
        }
    }

    UI::OffscreenHost& HostOf(UI::Window* window)
    {
        for (auto& layer : live)
        {
            if (layer->window.get() == window)
            {
                return *layer->host;
            }
        }
        FAIL("no such layer");
        return *live.front()->host;
    }
};

struct ToastRig
{
    Surfaces surfaces;
    std::vector<uint64_t> dismissed;
    std::vector<uint64_t> pressed;
    std::unique_ptr<ToastLayer> layer;

    ToastRig()
    {
        UITest::UseSystemFonts();
        ToastLayer::Hooks hooks;
        hooks.open = [this](const Wire::SetLayer& placement, UI::Size size)
        { return surfaces.Open(placement, size); };
        hooks.resize = [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
        { return surfaces.Resize(window, placement, size); };
        hooks.close = [this](UI::Window* window) { surfaces.Close(window); };
        hooks.dismiss = [this](uint64_t serial) { dismissed.push_back(serial); };
        hooks.press = [this](uint64_t serial) { pressed.push_back(serial); };
        layer = std::make_unique<ToastLayer>(hooks);
    }

    uint64_t clock = 0;

    void Run(UI::Window* window, uint64_t ms)
    {
        UI::OffscreenHost& host = surfaces.HostOf(window);
        UITest::Driver driver(host, *window);
        driver.now = clock;
        host.SetNow(clock);
        driver.Settle();
        for (uint64_t done = 0; done < ms; done += 16)
        {
            driver.Advance(16);
            driver.Frame();
        }
        clock = driver.now;
    }
};

struct PopoverRig
{
    Surfaces surfaces;
    std::vector<uint64_t> removed;
    int cleared = 0;
    std::vector<bool> dnd;
    int ended = 0;
    std::unique_ptr<NoticePopover> popover;

    PopoverRig()
    {
        UITest::UseSystemFonts();
        NoticePopover::Hooks hooks;
        hooks.open = [this](const Wire::SetLayer& placement, UI::Size size)
        { return surfaces.Open(placement, size); };
        hooks.resize = [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
        { return surfaces.Resize(window, placement, size); };
        hooks.close = [this](UI::Window* window) { surfaces.Close(window); };
        hooks.remove = [this](uint64_t serial) { removed.push_back(serial); };
        hooks.clear = [this] { ++cleared; };
        hooks.dnd = [this](bool on) { dnd.push_back(on); };
        hooks.closed = [this] { ++ended; };
        popover = std::make_unique<NoticePopover>(hooks);
    }

    UITest::Driver Drive()
    {
        UI::Window* window = popover->Surface();
        return UITest::Driver(surfaces.HostOf(window), *window);
    }
};

} // namespace

TEST_CASE("notice text helpers", "[toasts]")
{
    UITest::UseSystemFonts();
    CHECK(NoticeGlyph(0) == UI::GlyphId::Bell);
    CHECK(NoticeGlyph(Wire::GlyphCount + 1) == UI::GlyphId::Bell);
    CHECK(NoticeGlyph(1) == static_cast<UI::GlyphId>(0));
    CHECK(NoticeGlyph(Wire::GlyphCount) == static_cast<UI::GlyphId>(Wire::GlyphCount - 1));

    CHECK(ClampLines("short", 200, 2) == "short");
    const std::string longer(300, 'w');
    const std::string cut = ClampLines(longer, 120, 2);
    CHECK(cut.size() < longer.size());
    CHECK(cut.substr(cut.size() - 3) == "...");
    CHECK(ClampLines(longer, 120, 0) == longer);
    // Never half of a multi-byte character before the dots.
    std::string accents;
    for (int index = 0; index < 120; ++index)
    {
        accents += "\xC3\xA9";
    }
    const std::string accent_cut = ClampLines(accents, 100, 1);
    REQUIRE(accent_cut.size() > 3);
    const std::string kept = accent_cut.substr(0, accent_cut.size() - 3);
    CHECK(kept.size() % 2 == 0);
}

TEST_CASE("toast layer: opens on the first toast, one view each, closes when empty", "[toasts]")
{
    ToastRig rig;
    NoticeModel model;
    model.SetSeconds(5);
    CHECK(rig.layer->Surface() == nullptr);
    rig.layer->Sync(model);
    CHECK(rig.surfaces.opened == 0);

    REQUIRE(model.Post(2, Make(1, "One\nfirst body"), 0));
    rig.layer->Sync(model);
    REQUIRE(rig.layer->Surface() != nullptr);
    CHECK(rig.surfaces.opened == 1);
    CHECK(rig.layer->Count() == 1);
    CHECK(rig.layer->SerialAt(0) == model.Toasts()[0].serial);

    const Wire::SetLayer& placement = rig.layer->Placement();
    CHECK(placement.layer == Wire::LayerNotice);
    CHECK(placement.edges == (Wire::EdgeTop | Wire::EdgeRight));
    CHECK(placement.margin[2] == UI::ToastView::EdgeMargin);
    CHECK(placement.inset[1] == UI::ToastView::EdgeMargin);
    CHECK(placement.inset[2] == UI::ToastView::EdgeMargin);
    CHECK(placement.flags == 0);
    const UI::Size one = rig.layer->BufferSize();
    CHECK(one.width > UI::ToastView::Width);

    REQUIRE(model.Post(2, Make(2, "Two\nsecond body"), 10));
    rig.layer->Sync(model);
    CHECK(rig.surfaces.opened == 1);
    CHECK(rig.layer->Count() == 2);
    CHECK(rig.layer->BufferSize().height > one.height);
    CHECK(rig.surfaces.resized == 1);

    // Sync is idempotent.
    rig.layer->Sync(model);
    CHECK(rig.layer->Count() == 2);
    CHECK(rig.surfaces.resized == 1);

    model.DismissToast(0);
    rig.layer->Sync(model);
    rig.Run(rig.layer->Surface(), 600);
    CHECK(rig.layer->Count() == 1);
    CHECK(rig.layer->BufferSize().height == one.height);

    model.Clear();
    rig.layer->Sync(model);
    UI::Window* window = rig.layer->Surface();
    if (window != nullptr)
    {
        rig.Run(window, 600);
    }
    CHECK(rig.layer->Count() == 0);
    CHECK(rig.layer->Surface() == nullptr);
    CHECK(rig.surfaces.closed == 1);
    CHECK(rig.surfaces.live.empty());
}

TEST_CASE("toast layer: at most four toasts show, the rest wait", "[toasts]")
{
    ToastRig rig;
    NoticeModel model;
    model.SetSeconds(0);
    for (uint32_t id = 1; id <= 6; ++id)
    {
        REQUIRE(model.Post(2, Make(id, "T" + std::to_string(id) + "\nbody"), id * 10));
    }
    rig.layer->Sync(model);
    CHECK(model.Toasts().size() == MaxToasts);
    CHECK(rig.layer->Count() == MaxToasts);
    CHECK(rig.surfaces.opened == 1);
    for (size_t index = 0; index < MaxToasts; ++index)
    {
        CHECK(rig.layer->SerialAt(index) == model.Toasts()[index].serial);
    }
}

TEST_CASE("toast layer: a long body is clamped to two lines", "[toasts]")
{
    ToastRig rig;
    NoticeModel model;
    model.SetSeconds(5);
    REQUIRE(model.Post(2, Make(1, "Title\n" + std::string(400, 'x')), 0));
    rig.layer->Sync(model);
    REQUIRE(rig.layer->At(0) != nullptr);
    const std::string& body = rig.layer->At(0)->Body();
    CHECK(body.size() < 400);
    CHECK(body.substr(body.size() - 3) == "...");
}

TEST_CASE("toast layer: the close button and the body call the hooks", "[toasts]")
{
    ToastRig rig;
    NoticeModel model;
    model.SetSeconds(0);
    REQUIRE(model.Post(2, Make(1, "Title\nbody"), 0));
    rig.layer->Sync(model);
    UI::Window* window = rig.layer->Surface();
    REQUIRE(window != nullptr);
    UITest::Driver driver(rig.surfaces.HostOf(window), *window);
    driver.Settle();
    driver.Run(600, 16);
    const UI::Rectangle box = rig.layer->At(0)->Box();
    REQUIRE(box.width > 0);

    driver.Enter(box.x + 20, box.y + 6);
    driver.Move(box.x + 21, box.y + 6);
    driver.Press(box.x + 21, box.y + 6);
    driver.Release(box.x + 21, box.y + 6);
    CHECK(rig.pressed == std::vector<uint64_t>{model.Toasts()[0].serial});
    CHECK(rig.dismissed.empty());

    const int32_t close_x = box.x + box.width - 14;
    driver.Move(close_x, box.y + 14);
    driver.Press(close_x, box.y + 14);
    driver.Release(close_x, box.y + 14);
    CHECK(rig.dismissed == std::vector<uint64_t>{model.Toasts()[0].serial});
}

TEST_CASE("notice popover: opens at the bell and lists the notices newest first", "[popover]")
{
    PopoverRig rig;
    NoticeModel model;
    REQUIRE(rig.popover->Open(model, 0, 1024, 1000));
    CHECK(rig.popover->IsOpen());
    CHECK(rig.surfaces.opened == 1);
    const Wire::SetLayer& placement = rig.popover->Placement();
    CHECK(placement.layer == Wire::LayerPopover);
    CHECK((placement.flags & Wire::LayerDismissable) != 0);
    CHECK(placement.margin[2] == 24);
    const UI::Size empty = rig.popover->BufferSize();

    model.Post(2, Make(1, "One\nbody"), 0);
    model.Post(2, Make(2, "Two\nbody"), 5);
    rig.popover->Refresh(model, 60000);
    CHECK(rig.popover->BufferSize().height > empty.height);
    CHECK(rig.surfaces.opened == 1);

    // Open twice is no second layer.
    CHECK(rig.popover->Open(model, 0, 1024, 1000));
    CHECK(rig.surfaces.opened == 1);

    // Never closer than 6 px to the output's edge.
    PopoverRig edge;
    REQUIRE(edge.popover->Open(model, 0, 1024, 1024));
    CHECK(edge.popover->Placement().margin[2] == 6);
}

TEST_CASE("notice popover: Clear All, Do Not Disturb and Remove call the hooks", "[popover]")
{
    PopoverRig rig;
    NoticeModel model;
    model.Post(2, Make(1, "One\nbody"), 0);
    model.Post(2, Make(2, "Two\nbody"), 5);
    REQUIRE(rig.popover->Open(model, 100, 1024, 1000));
    UITest::Driver driver = rig.Drive();
    driver.Settle();

    // The focus starts on the switch.
    driver.Tap(KeySpace);
    CHECK(rig.dnd == std::vector<bool>{true});

    driver.Tap(KeyTab);
    driver.Tap(KeyEnter);
    REQUIRE(rig.removed.size() == 1);
    CHECK(rig.removed[0] == model.Notices()[0].serial);

    driver.Tap(KeyTab, UI::Mask(UI::Modifier::Shift));
    driver.Tap(KeyTab, UI::Mask(UI::Modifier::Shift));
    driver.Tap(KeyEnter);
    CHECK(rig.cleared == 1);
}

TEST_CASE("notice popover: removing a row from its own button rebuilds the list", "[popover]")
{
    PopoverRig rig;
    NoticeModel model;
    model.Post(2, Make(1, "One\nbody"), 0);
    model.Post(2, Make(2, "Two\nbody"), 5);
    NoticePopover::Hooks hooks;
    hooks.open = [&rig](const Wire::SetLayer& placement, UI::Size size)
    { return rig.surfaces.Open(placement, size); };
    hooks.resize = [&rig](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
    { return rig.surfaces.Resize(window, placement, size); };
    hooks.close = [&rig](UI::Window* window) { rig.surfaces.Close(window); };
    NoticePopover* popover = nullptr;
    hooks.remove = [&](uint64_t serial)
    {
        model.Remove(serial);
        popover->Refresh(model, 0);
    };
    hooks.clear = [&]
    {
        model.Clear();
        popover->Refresh(model, 0);
    };
    NoticePopover own(hooks);
    popover = &own;
    REQUIRE(own.Open(model, 0, 1024, 1000));
    const int32_t two = own.BufferSize().height;
    UITest::Driver driver(rig.surfaces.HostOf(own.Surface()), *own.Surface());
    driver.Settle();
    driver.Tap(KeyTab);
    driver.Tap(KeyEnter);
    CHECK(model.Notices().size() == 1);
    CHECK(own.BufferSize().height < two);
    driver.Settle();
    driver.Tap(KeyEscape);
    CHECK_FALSE(own.IsOpen());
}

TEST_CASE("notice popover: Escape and the compositor end it", "[popover]")
{
    {
        PopoverRig rig;
        NoticeModel model;
        REQUIRE(rig.popover->Open(model, 0, 1024, 1000));
        UITest::Driver driver = rig.Drive();
        driver.Settle();
        driver.Tap(KeyEscape);
        CHECK_FALSE(rig.popover->IsOpen());
        CHECK(rig.ended == 1);
        CHECK(rig.surfaces.closed == 1);
    }
    {
        PopoverRig rig;
        NoticeModel model;
        REQUIRE(rig.popover->Open(model, 0, 1024, 1000));
        UITest::Driver driver = rig.Drive();
        UI::HostEvent event;
        event.kind = UI::HostEventKind::LayerDone;
        driver.Send(event);
        CHECK_FALSE(rig.popover->IsOpen());
        CHECK(rig.ended == 1);
        rig.popover->Close();
        CHECK(rig.ended == 1);
        CHECK(rig.surfaces.closed == 1);
    }
}

TEST_CASE("notice sheets in dusk and the light high-contrast theme", "[toasts][popover]")
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
    UITest::UseSystemFonts();

    auto make_model = [](bool full)
    {
        auto model = std::make_shared<NoticeModel>();
        model->SetSeconds(0);
        if (full)
        {
            model->Post(2, Make(1, "Download finished\nThe file is in your Downloads folder.", 5),
                        0);
            model->Post(3, Make(2, "Backup failed\nThe backup could not be finished because the disk is full and "
                                    "nothing at all was written to it, not even the index.",
                             0),
                        10);
            model->PostOwn("Moved to Workspace 2", 20);
        }
        return model;
    };

    struct Layer
    {
        std::string name;
        bool popover;
        bool full;
    };
    const std::vector<Layer> layers = {
        {"toasts", false, true}, {"popover empty", true, false}, {"popover rows", true, true}};

    std::vector<UITest::SheetCell> sheet;
    for (const Layer& layer : layers)
    {
        // The size the layer asks for, from a run on its own.
        const std::shared_ptr<NoticeModel> sizing = make_model(layer.full);
        UI::Size size{0, 0};
        if (layer.popover)
        {
            PopoverRig rig;
            REQUIRE(rig.popover->Open(*sizing, 120000, 1024, 1000));
            size = rig.popover->BufferSize();
        }
        else
        {
            ToastRig rig;
            rig.layer->Sync(*sizing);
            size = rig.layer->BufferSize();
        }
        REQUIRE(size.width > 0);
        sheet.push_back(
            {layer.name,
             size,
             [layer, make_model](UITest::Driver& driver)
             {
                 const std::shared_ptr<NoticeModel> model = make_model(layer.full);
                 // The layer lives as long as the picture is taken, which is inside this call.
                 static std::unique_ptr<NoticePopover> popover;
                 static std::unique_ptr<ToastLayer> toasts;
                 UI::Window* window = &driver.window;
                 if (layer.popover)
                 {
                     NoticePopover::Hooks hooks;
                     hooks.open = [window](const Wire::SetLayer&, UI::Size) { return window; };
                     popover = std::make_unique<NoticePopover>(hooks);
                     popover->Open(*model, 120000, 1024, 1000);
                 }
                 else
                 {
                     ToastLayer::Hooks hooks;
                     hooks.open = [window](const Wire::SetLayer&, UI::Size) { return window; };
                     toasts = std::make_unique<ToastLayer>(hooks);
                     driver.window.GetRoot().SetReduceMotion(true);
                     toasts->Sync(*model);
                 }
                 driver.window.GetRoot().Layout();
             }});
    }

    static const uint32_t NoticeSheetPins[] = {0xff7e0752, 0x0ac9945d};
    const UI::ThemeId themes[] = {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight};
    for (size_t index = 0; index < 2; ++index)
    {
        const UI::Theme& theme = UI::BaseTheme(themes[index]);
        const FeatherOS::Graphics::Surface picture = UITest::RenderSheet(theme, sheet, 3);
        INFO("theme " << theme.name);
        const char* dump = std::getenv("FEATHEROS_UI_DUMP");
        if (dump != nullptr && dump[0] != '\0')
        {
            UITest::WritePng(std::filesystem::path(dump) /
                                 ("notices-" + std::to_string(index) + ".png"),
                             picture);
        }
        CHECK(picture.Checksum() == NoticeSheetPins[index]);
    }
}

TEST_CASE("notice popover at 200%: twice the width, and a long list is cut at twice the height",
          "[popover][scale]")
{
    NoticeModel model;
    for (uint32_t id = 1; id <= 12; ++id)
    {
        model.Post(2, Make(id, "One\nbody"), 0);
    }
    PopoverRig one;
    REQUIRE(one.popover->Open(model, 0, 1024, 1000));
    PopoverRig two;
    two.surfaces.scale = 2000;
    two.popover->SetScale(2000);
    REQUIRE(two.popover->Open(model, 0, 2048, 2000));
    CHECK(two.popover->Placement().margin[1] == 2 * one.popover->Placement().margin[1]);
    CHECK(two.popover->Placement().margin[2] == 2 * one.popover->Placement().margin[2]);
    // The shadow's inset is rounded up to a whole design pixel, so a few pixels may differ.
    CHECK(std::abs(two.popover->BufferSize().width - 2 * one.popover->BufferSize().width) <= 4);
    CHECK(std::abs(two.popover->BufferSize().height - 2 * one.popover->BufferSize().height) <= 8);
}

TEST_CASE("toast layer at 200%: its margins and box are twice as large", "[toasts][scale]")
{
    NoticeModel model;
    model.Post(2, Make(1, "One\nbody"), 0);
    ToastRig one;
    one.layer->Sync(model);
    ToastRig two;
    two.surfaces.scale = 2000;
    two.layer->SetScale(2000);
    two.layer->Sync(model);
    REQUIRE(one.layer->Surface() != nullptr);
    REQUIRE(two.layer->Surface() != nullptr);
    CHECK(two.layer->Placement().margin[1] == 72);
    CHECK(two.layer->Placement().margin[2] == 2 * one.layer->Placement().margin[2]);
    CHECK(std::abs(two.layer->BufferSize().width - 2 * one.layer->BufferSize().width) <= 4);
    CHECK(std::abs(two.layer->BufferSize().height - 2 * one.layer->BufferSize().height) <= 8);
}

TEST_CASE("a toast with an action at 200%: the box, its button and the layer are twice as large",
          "[toasts][scale]")
{
    NoticeModel model;
    model.SetSeconds(0);
    REQUIRE(model.PostSticky("Calc quit unexpectedly",
                             FeatherOS::Desktop::Shell::NoticeAction::Reopen, "calc", 0));
    ToastRig one;
    one.layer->Sync(model);
    ToastRig two;
    two.surfaces.scale = 2000;
    two.layer->SetScale(2000);
    two.layer->Sync(model);
    CHECK(std::abs(two.layer->BufferSize().height - 2 * one.layer->BufferSize().height) <= 8);

    const auto arranged = [](int32_t scale)
    {
        auto view = std::make_unique<UI::ToastView>(UI::GlyphId::Bell, "Title", "Body");
        view->SetDetachedScale(scale);
        view->SetAction("Reopen", {});
        view->Arrange({0, 0,
                       UI::ScalePx(UI::ToastView::Width, scale) +
                           2 * UI::ScalePx(UI::ToastView::EdgeMargin, scale),
                       0});
        return view;
    };
    const auto small = arranged(1000);
    const auto large = arranged(2000);
    const auto near = [](int32_t twice, int32_t once) { return std::abs(twice - 2 * once) <= 3; };
    CHECK(near(large->Box().height, small->Box().height));
    const auto button = small->ActionButton()->Bounds();
    const auto doubled = large->ActionButton()->Bounds();
    CHECK(near(doubled.x - large->Box().x, button.x - small->Box().x));
    CHECK(near(doubled.y - large->Box().y, button.y - small->Box().y));
    CHECK(near(doubled.height, button.height));
}
