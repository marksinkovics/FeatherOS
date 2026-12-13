// Host renderer for the desktop's artwork: the same code the programs run, writing files the
// checks in tools/gui/ compare against the design. Subcommands:
//
//   guirender pointer --name N --size S --accent RRGGBB [--frame F] --system DIR --out FILE
//   guirender card --size WxH --page N --theme ID --accent ID --system DIR --out FILE
//   guirender desktop --size WxH [--theme ID] [--accent ID] [--pointer X,Y[,NAME]] [--frame F]
//                     [--window X,Y,W,H,RRGGBB | --pattern X,Y,W,H,TITLE[,argb] |
//                      --image X,Y,FILE]...
//                     [--scene FILE [--patterns] [--content N,FILE]...] --system DIR --out FILE
//   guirender boot-frames --outlines FVOL --samples FILE --line TEXT x5 --system DIR --out FILE
//   guirender boot --size WxH --sample N --bar PX --stage N --file FFBP --out FILE
//   guirender elements --size WxH [--theme ID] [--accent ID] [--find ROLE:LABEL]
//                      [--keys CODE,...] [--hover ROLE:LABEL] [--context X,Y]
//                      [--advance MS] [--popup-out FILE]
//                      --system DIR --out FILE
//   guirender shell --size WxH [--theme ID] [--accent ID] [--app ID:NAME] [--workspaces N]
//                   [--workspace N] [--clock "YYYY-MM-DD HH:MM"]
//                   [--cpu PERCENT] [--net ADDRESS]
//                   [--also ID:NAME,... --pins ID,... --dock-out FILE] --system DIR --out FILE
//
// DIR is a folder laid out like /system (gui/outlines.fvo and fonts/ inside).
//
// A pointer is written as a PAM image (RGB_ALPHA) holding premultiplied colour. A card and a
// desktop are the binary PPM that QEMU's screendump writes for the same screen. The desktop is
// the compositor's picture: the same Stage draws it, with the wallpaper, the windows listed
// (flat colours, or the test pattern of a title that wintest draws, bottom to top) and the
// pointer's hotspot at X,Y in the shape NAME (default
// "default"; no --pointer, no pointer). --scene adds the windows of a scene file (the format of
// compositor/scene_file.h), decorated as the compositor decorates them, below those listed (which
// are then popups); its theme and pointer apply unless the options name their own. A window of the
// file has no pixels of its own
// unless its line says `fill=`; with --patterns it shows wintest's pattern of its title instead, at
// its buffer's size (argb when its line says so) from the content's top-left, cut to the content
// rectangle, and the frame fills what the buffer leaves bare. --content N,FILE gives the window
// of the file's frame N the pixels of a PPM or PAM instead, the same way.
// boot-frames writes the boot splash's frame file
// (src/user/boot_picture/frame_file.h) from the temporary outlines file and boot_samples.txt that
// tools/gui/boot.py makes; its --line texts are the wordmark and then the four stage lines. boot
// is the splash's picture (src/user/boot_picture/painter.h) at one sample, bar width in pixels and
// stage (0 to 3) on the background, from a frame file, as a binary PPM; the kernel draws the same
// picture with the same Painter.
// The elements subcommand is the first frame of the gallery
// (what `elements --still` draws, in a window of that size) as a PPM; --find prints the
// window-relative "X Y W H" of the first widget with the role (button, checkbox, switch,
// textfield, slider, image, table or list) and label. --keys then types those Linux key codes (a press and a release
// each), --hover rests the pointer on that widget for 500 ms and --context presses the right
// button at X,Y of the window, the way the programs' tests do, and --advance moves the clock to
// that many milliseconds (a toast leaves at 4500);
// --out is the window alone, and --popup-out writes the surface of the popup that is open then
// (a menu or a tooltip) as a PAM, which --image of the desktop subcommand places at the position
// the compositor logs. An --image is a PPM (a window) or a PAM (premultiplied, a popup).
// shell is the shell's bar (M42 1.7) at the width of --size, 28 rows high, as a PPM: the desktop's
// menus, or with --app those of a launched app of that name whose one window is focused on the
// current workspace. --dock-out also writes the dock's layer buffer as a PAM (--pins its pinned
// ids in order, default the --app and then the --also apps; --also adds apps that are registered
// and not running), over the Trash item, as the shell's dock draws it for that screen.
// notices is the shell's toasts (--out) and its notification list (--popup-out), each a PPM of its
// layer's buffer, over a built-in sample of three notices (M42 1.9).
#include "boot_frames.h"
#include "user/boot_picture/frame_file.h"
#include "user/boot_picture/painter.h"
#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/effects.h"
#include "user/desktop/compositor/frame_menu.h"
#include "user/desktop/compositor/overview_view.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/grid_view.h"
#include "user/desktop/client/test_pattern.h"
#include "user/desktop/shell/bar_view.h"
#include "user/desktop/shell/dock_view.h"
#include "user/desktop/shell/popover.h"
#include "user/desktop/shell/toast_layer.h"
#include "user/desktop/shell/status.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/compositor/switcher_view.h"
#include "user/desktop/greeter/model.h"
#include "user/desktop/greeter/view.h"
#include "user/desktop/placement.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/compositor/veil.h"
#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/wm/overview.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/card.h"
#include "user/ui/fonts.h"
#include "user/ui/gallery.h"
#include "user/ui/keymap.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/tooltip.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

namespace
{

struct PointerName
{
    const char* name;
    UI::PointerId id;
};

// The names of docs/design/gui/cursors/cursors.json.
constexpr PointerName PointerNames[] = {
    {"default", UI::PointerId::Arrow},
    {"pointer", UI::PointerId::Link},
    {"text", UI::PointerId::Text},
    {"progress", UI::PointerId::Working},
    {"wait", UI::PointerId::Busy},
    {"grab", UI::PointerId::Move},
    {"grabbing", UI::PointerId::Moving},
    {"ns", UI::PointerId::ResizeVertical},
    {"ew", UI::PointerId::ResizeHorizontal},
    {"nwse", UI::PointerId::ResizeNwse},
    {"nesw", UI::PointerId::ResizeNesw},
    {"no", UI::PointerId::NotAllowed},
    {"cross", UI::PointerId::Precise},
};

struct Options
{
    std::string name;
    std::string out;
    std::string system;
    std::string theme = "dusk";
    bool theme_set = false;
    // RRGGBB for a pointer, an accent id for a card.
    std::string accent_text;
    uint32_t size = 0;
    uint32_t height = 0;
    uint32_t frame = 0;
    uint32_t page = 1;
    uint32_t sample = 0;
    uint32_t bar = 0;
    uint32_t stage = 0;
    uint32_t alpha = 255;
    std::string file;
    std::string feed;
    uint32_t back = 0;
    std::string pointer;
    std::string scene;
    bool patterns = false;
    std::vector<std::pair<uint32_t, std::string>> contents;
    // The value of --window, or of --pattern with `pattern` set, in the order given.
    std::string outlines;
    std::string samples;
    std::vector<std::string> lines;
    std::string find;
    std::string keys;
    std::string hover;
    std::string context;
    std::string popup_out;
    uint32_t advance = 0;
    // The interface scale in thousandths, and the file the semantic tree with bounds goes to.
    uint32_t scale = 1000;
    std::string tree;
    std::string app;
    std::string also;
    std::string pins;
    std::string dock_out;
    uint32_t workspaces = 4;
    uint32_t workspace = 1;
    std::string clock = "2026-11-30 09:41";
    uint32_t cpu = 18;
    std::string net = "10.0.2.15"; // empty: the link is down
    // The value of --window, of --pattern with `pattern` set, or of --image with `image` set, in
    // the order given.
    struct Window
    {
        bool pattern;
        std::string text;
        bool image = false;
    };
    std::vector<Window> windows;
};

[[noreturn]] void Fail(const char* message)
{
    std::fprintf(stderr, "guirender: %s\n", message);
    std::exit(1);
}

bool ParseNumber(const char* text, int base, uint32_t& value)
{
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(text, &end, base);
    if (end == text || *end != '\0' || parsed > 0xFFFFFFFFUL)
    {
        return false;
    }
    value = static_cast<uint32_t>(parsed);
    return true;
}

// "S" or "WxH".
bool ParseSize(const std::string& text, Options& options)
{
    const std::size_t cross = text.find('x');
    if (cross == std::string::npos)
    {
        return ParseNumber(text.c_str(), 10, options.size);
    }
    return ParseNumber(text.substr(0, cross).c_str(), 10, options.size) &&
           ParseNumber(text.substr(cross + 1).c_str(), 10, options.height);
}

Options ParseOptions(int argc, char** argv, int first)
{
    Options options;
    for (int i = first; i < argc; i += 2)
    {
        if (std::strcmp(argv[i], "--patterns") == 0)
        {
            options.patterns = true;
            --i;
            continue;
        }
        if (i + 1 >= argc)
        {
            Fail("an option without a value");
        }
        const char* key = argv[i];
        const char* value = argv[i + 1];
        bool ok = true;
        if (std::strcmp(key, "--name") == 0)
        {
            options.name = value;
        }
        else if (std::strcmp(key, "--out") == 0)
        {
            options.out = value;
        }
        else if (std::strcmp(key, "--system") == 0)
        {
            options.system = value;
        }
        else if (std::strcmp(key, "--size") == 0)
        {
            ok = ParseSize(value, options);
        }
        else if (std::strcmp(key, "--accent") == 0)
        {
            options.accent_text = value;
        }
        else if (std::strcmp(key, "--theme") == 0)
        {
            options.theme = value;
            options.theme_set = true;
        }
        else if (std::strcmp(key, "--pointer") == 0)
        {
            options.pointer = value;
        }
        else if (std::strcmp(key, "--outlines") == 0)
        {
            options.outlines = value;
        }
        else if (std::strcmp(key, "--samples") == 0)
        {
            options.samples = value;
        }
        else if (std::strcmp(key, "--line") == 0)
        {
            options.lines.emplace_back(value);
        }
        else if (std::strcmp(key, "--sample") == 0)
        {
            ok = ParseNumber(value, 10, options.sample);
        }
        else if (std::strcmp(key, "--bar") == 0)
        {
            ok = ParseNumber(value, 10, options.bar);
        }
        else if (std::strcmp(key, "--stage") == 0)
        {
            ok = ParseNumber(value, 10, options.stage);
        }
        else if (std::strcmp(key, "--file") == 0)
        {
            options.file = value;
        }
        else if (std::strcmp(key, "--feed") == 0)
        {
            options.feed = value;
        }
        else if (std::strcmp(key, "--back") == 0)
        {
            ok = ParseNumber(value, 10, options.back);
        }
        else if (std::strcmp(key, "--find") == 0)
        {
            options.find = value;
        }
        else if (std::strcmp(key, "--keys") == 0)
        {
            options.keys = value;
        }
        else if (std::strcmp(key, "--hover") == 0)
        {
            options.hover = value;
        }
        else if (std::strcmp(key, "--context") == 0)
        {
            options.context = value;
        }
        else if (std::strcmp(key, "--popup-out") == 0)
        {
            options.popup_out = value;
        }
        else if (std::strcmp(key, "--advance") == 0)
        {
            ok = ParseNumber(value, 10, options.advance);
        }
        else if (std::strcmp(key, "--scale") == 0)
        {
            ok = ParseNumber(value, 10, options.scale) && options.scale >= 500 &&
                 options.scale <= 4000;
        }
        else if (std::strcmp(key, "--tree") == 0)
        {
            options.tree = value;
        }
        else if (std::strcmp(key, "--window") == 0)
        {
            options.windows.push_back({false, value});
        }
        else if (std::strcmp(key, "--pattern") == 0)
        {
            options.windows.push_back({true, value});
        }
        else if (std::strcmp(key, "--scene") == 0)
        {
            options.scene = value;
        }
        else if (std::strcmp(key, "--content") == 0)
        {
            const char* comma = std::strchr(value, ',');
            uint32_t number = 0;
            if (comma == nullptr || !ParseNumber(std::string(value, comma).c_str(), 10, number))
            {
                Fail("--content is not N,FILE");
            }
            options.contents.emplace_back(number, comma + 1);
        }
        else if (std::strcmp(key, "--image") == 0)
        {
            options.windows.push_back({false, value, true});
        }
        else if (std::strcmp(key, "--page") == 0)
        {
            ok = ParseNumber(value, 10, options.page);
        }
        else if (std::strcmp(key, "--frame") == 0)
        {
            ok = ParseNumber(value, 10, options.frame);
        }
        else if (std::strcmp(key, "--app") == 0)
        {
            options.app = value;
        }
        else if (std::strcmp(key, "--also") == 0)
        {
            options.also = value;
        }
        else if (std::strcmp(key, "--pins") == 0)
        {
            options.pins = value;
        }
        else if (std::strcmp(key, "--dock-out") == 0)
        {
            options.dock_out = value;
        }
        else if (std::strcmp(key, "--workspaces") == 0)
        {
            ok = ParseNumber(value, 10, options.workspaces);
        }
        else if (std::strcmp(key, "--workspace") == 0)
        {
            ok = ParseNumber(value, 10, options.workspace);
        }
        else if (std::strcmp(key, "--clock") == 0)
        {
            options.clock = value;
        }
        else if (std::strcmp(key, "--cpu") == 0)
        {
            ok = ParseNumber(value, 10, options.cpu);
        }
        else if (std::strcmp(key, "--net") == 0)
        {
            options.net = value;
        }
        else if (std::strcmp(key, "--alpha") == 0)
        {
            ok = ParseNumber(value, 10, options.alpha);
        }
        else
        {
            Fail("unknown option");
        }
        if (!ok)
        {
            Fail("a bad option value");
        }
    }
    return options;
}

void LoadSystemArt(const std::string& system)
{
    const std::string path = system + "/gui/outlines.fvo";
    if (UI::LoadArt(path.c_str()) != Graphics::OutlineStatus::Ok)
    {
        Fail("cannot load the outlines file");
    }
}

bool WritePam(const std::string& path, const Graphics::Surface& surface)
{
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
    {
        return false;
    }
    std::fprintf(file, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",
                 surface.Width(), surface.Height());
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            const uint32_t pixel = surface.PixelAt(x, y);
            const unsigned char bytes[4] = {
                static_cast<unsigned char>(pixel >> 16), static_cast<unsigned char>(pixel >> 8),
                static_cast<unsigned char>(pixel), static_cast<unsigned char>(pixel >> 24)};
            std::fwrite(bytes, 1, 4, file);
        }
    }
    return std::fclose(file) == 0;
}

int RenderPointer(const Options& options)
{
    uint32_t accent = 0xF0A840;
    if (!options.accent_text.empty() &&
        (!ParseNumber(options.accent_text.c_str(), 16, accent) || accent > 0xFFFFFF))
    {
        Fail("--accent is not RRGGBB");
    }
    const PointerName* found = nullptr;
    for (const PointerName& entry : PointerNames)
    {
        if (options.name == entry.name)
        {
            found = &entry;
        }
    }
    if (found == nullptr)
    {
        Fail("--name is not a pointer");
    }
    if (options.size == 0 || options.size > 256 || options.out.empty() ||
        options.system.empty())
    {
        Fail("--size (1 to 256), --system and --out are required");
    }
    LoadSystemArt(options.system);
    const int32_t size = static_cast<int32_t>(options.size);
    Graphics::Surface surface(size, size, Graphics::PixelFormat::PremultipliedArgb);
    surface.Fill(0);
    Graphics::Canvas canvas(surface);
    const UI::PointerPoint hotspot = UI::PointerHotspot(found->id, size);
    UI::DrawPointer(canvas, found->id, hotspot.x, hotspot.y, size, 0xFF000000U | accent,
                    options.frame);
    if (!WritePam(options.out, surface))
    {
        Fail("cannot write --out");
    }
    return 0;
}

bool WritePpm(const std::string& path, const Graphics::Surface& surface)
{
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
    {
        return false;
    }
    std::fprintf(file, "P6\n%d %d\n255\n", surface.Width(), surface.Height());
    std::vector<unsigned char> row(static_cast<std::size_t>(surface.Width()) * 3);
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            const uint32_t pixel = surface.PixelAt(x, y);
            unsigned char* out = &row[static_cast<std::size_t>(x) * 3];
            out[0] = static_cast<unsigned char>(pixel >> 16);
            out[1] = static_cast<unsigned char>(pixel >> 8);
            out[2] = static_cast<unsigned char>(pixel);
        }
        std::fwrite(row.data(), 1, row.size(), file);
    }
    return std::fclose(file) == 0;
}

int RenderCard(const Options& options)
{
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.page < 1 || options.page > UI::CardPageCount || options.out.empty() ||
        options.system.empty())
    {
        Fail("--size WxH, --page (1 to 4), --system and --out are required");
    }
    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetCardFontDirectory(fonts.c_str());
    const int32_t width = static_cast<int32_t>(options.size);
    const int32_t height = static_cast<int32_t>(options.height);
    Graphics::Surface surface(width, height);
    Graphics::Canvas canvas(surface);
    UI::DrawCard(canvas, width, height, options.page, theme, accent);
    if (!WritePpm(options.out, surface))
    {
        Fail("cannot write --out");
    }
    return 0;
}

// Splits "a,b,c" into its parts.
std::vector<std::string> SplitCommas(const std::string& text)
{
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (;;)
    {
        const std::size_t comma = text.find(',', start);
        if (comma == std::string::npos)
        {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, comma - start));
        start = comma + 1;
    }
}

bool ParseSigned(const std::string& text, int32_t& value)
{
    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (text.empty() || *end != '\0' || parsed < -100000 || parsed > 100000)
    {
        return false;
    }
    value = static_cast<int32_t>(parsed);
    return true;
}

// The thumbnails of the switcher's windows are drawn from windows of a scene of their own, as the
// compositor draws them from its windows' nodes.
struct SwitcherParts
{
    FeatherOS::Desktop::Scene scene;
    std::vector<std::unique_ptr<FeatherOS::Desktop::WindowDecoration>> decorations;
    FeatherOS::Desktop::Thumbnails thumbnails;
    FeatherOS::Desktop::Wm::Switcher model;
    FeatherOS::Desktop::SwitcherView view;
};

// The overview's thumbnails are made the same way.
struct OverviewParts
{
    FeatherOS::Desktop::Scene scene;
    std::vector<std::unique_ptr<FeatherOS::Desktop::WindowDecoration>> decorations;
    FeatherOS::Desktop::Thumbnails thumbnails;
    FeatherOS::Desktop::Wm::Overview model;
    FeatherOS::Desktop::OverviewView view;
};

// The decorated windows of a scene file, which the scene borrows until the picture is made.
struct SceneWindows
{
    std::vector<Graphics::Surface> sources;
    std::vector<std::unique_ptr<FeatherOS::Desktop::WindowDecoration>> decorations;
    std::unique_ptr<FeatherOS::Desktop::FrameMenu> menu;
    std::unique_ptr<SwitcherParts> switcher;
    std::unique_ptr<OverviewParts> overview;
    std::unique_ptr<FeatherOS::Desktop::SnapPreview> preview;
};

bool ReadImage(const std::string& path, Graphics::Surface& surface);

SceneWindows AddSceneWindows(FeatherOS::Desktop::Stage& stage,
                             const FeatherOS::Desktop::SceneFile& file, const UI::Theme& theme,
                             bool patterns,
                             const std::vector<std::pair<uint32_t, std::string>>& contents,
                             int32_t output_width, int32_t output_height, int32_t scale = 1000)
{
    namespace Desktop = FeatherOS::Desktop;
    SceneWindows result;
    // A window the switcher lists has a second buffer, for its thumbnail.
    result.sources.reserve(2 * file.windows.size());
    const FeatherOS::Desktop::Wm::FrameStyle style = Desktop::StyleOf(theme, file.buttons, scale);
    const auto look_of = [&](const Desktop::SceneWindow& window)
    {
        Desktop::FrameLook look;
        look.frame = {window.frame.width, window.frame.height};
        look.title = window.title;
        look.glyph = Desktop::GlyphForApp(window.app.c_str());
        look.theme = theme;
        look.style = style;
        look.focused = window.focused;
        look.zone = window.zone;
        look.hovered = window.hovered;
        look.pressed = window.pressed;
        return look;
    };
    // The buffer a window shows, from --content, a fill or the pattern of its title; null for none.
    const auto source_of = [&](const Desktop::SceneWindow& window, Desktop::FrameLook& look)
    {
        const Desktop::Wm::Rectangle content = Desktop::Wm::ContentRect(look.frame, style);
        const Graphics::Surface* source = nullptr;
        const std::string* image = nullptr;
        for (const auto& [number, path] : contents)
        {
            if (number == window.id)
            {
                image = &path;
            }
        }
        if (image != nullptr)
        {
            result.sources.emplace_back(1, 1);
            if (!ReadImage(*image, result.sources.back()))
            {
                Fail("--content is not a readable PPM or PAM");
            }
            look.buffer = {result.sources.back().Width(), result.sources.back().Height()};
            source = &result.sources.back();
        }
        else if (window.has_fill || patterns)
        {
            const FeatherOS::UI::Size size =
                window.has_buffer ? window.buffer
                                  : FeatherOS::UI::Size{content.width, content.height};
            result.sources.emplace_back(std::max(size.width, 1), std::max(size.height, 1),
                                        window.argb ? Graphics::PixelFormat::PremultipliedArgb
                                                    : Graphics::PixelFormat::Xrgb);
            if (window.has_fill)
            {
                result.sources.back().Fill(window.fill);
            }
            else
            {
                Desktop::DrawTestPattern(&result.sources.back(),
                                         Desktop::TestPatternSeed(window.title.c_str()));
            }
            look.buffer = size;
            source = size.width > 0 && size.height > 0 ? &result.sources.back() : nullptr;
        }
        return source;
    };
    for (const Desktop::SceneWindow& window : file.windows)
    {
        if (window.workspace != file.workspace || window.minimized)
        {
            continue;
        }
        Desktop::FrameLook look = look_of(window);
        const Graphics::Surface* source = source_of(window, look);
        Desktop::DecorationNodes nodes;
        nodes.shadow = stage.GetScene().Add(Desktop::Layer::Normal);
        nodes.frame = stage.GetScene().Add(Desktop::Layer::Normal);
        nodes.content = stage.GetScene().Add(Desktop::Layer::Normal);
        result.decorations.push_back(std::make_unique<Desktop::WindowDecoration>());
        result.decorations.back()->Apply(stage.GetScene(), nodes, window.frame.x, window.frame.y,
                                         look, source);
    }
    if (file.has_menu)
    {
        for (const Desktop::SceneWindow& window : file.windows)
        {
            if (window.id != file.menu.window)
            {
                continue;
            }
            Desktop::Wm::MenuContext context;
            context.zone = window.zone;
            context.workspace = window.workspace;
            context.workspace_count = file.menu.workspaces;
            context.unresponsive = file.menu.force_quit;
            Desktop::Wm::Menu menu;
            menu.SetScale(scale);
            menu.Open(window.id, context, false, {output_width, output_height});
            menu.Select(file.menu.selected);
            menu.SetScroll(file.menu.scroll);
            const Desktop::MenuLook look =
                Desktop::MakeMenuLook(menu, Desktop::MenuWidth(menu.Items(), scale), theme);
            result.menu = std::make_unique<Desktop::FrameMenu>();
            result.menu->Apply(stage.GetScene(), stage.GetScene().Add(Desktop::Layer::Top),
                               file.menu.x, file.menu.y, look);
        }
    }
    // The windows a panel lists, each decorated in a scene of the panel's own with its thumbnail
    // drawn from there, as the compositor draws them from its windows' nodes.
    struct Listed
    {
        uint32_t window = 0;
        bool minimized = false;
        std::string name;
        std::string app;
    };
    const auto thumbnail_windows =
        [&](const std::vector<uint32_t>& numbers, Desktop::Wm::Size box, Desktop::Scene& scene,
            std::vector<std::unique_ptr<Desktop::WindowDecoration>>& decorations,
            Desktop::Thumbnails& thumbnails)
    {
        std::vector<Desktop::ThumbnailSpec> specs;
        std::vector<Listed> listed;
        for (const uint32_t number : numbers)
        {
            for (const Desktop::SceneWindow& window : file.windows)
            {
                if (window.id != number)
                {
                    continue;
                }
                Desktop::FrameLook look = look_of(window);
                const Graphics::Surface* source = source_of(window, look);
                Desktop::DecorationNodes nodes;
                nodes.shadow = scene.Add(Desktop::Layer::Normal);
                nodes.frame = scene.Add(Desktop::Layer::Normal);
                nodes.content = scene.Add(Desktop::Layer::Normal);
                decorations.push_back(std::make_unique<Desktop::WindowDecoration>());
                decorations.back()->Apply(scene, nodes, 0, 0, look, source);
                Desktop::ThumbnailSpec spec;
                spec.window = window.id;
                spec.content = nodes.content;
                spec.look = look;
                spec.box = box;
                specs.push_back(std::move(spec));
                listed.push_back({window.id, window.minimized,
                                  window.title.empty() ? window.app : window.title, window.app});
            }
        }
        thumbnails.Set(specs);
        int64_t now = 0;
        for (int round = 0; round < 100000 && thumbnails.Pending(); ++round)
        {
            now += Desktop::ThumbnailInterval;
            thumbnails.Advance(scene, now);
        }
        return listed;
    };
    if (file.has_switcher)
    {
        result.switcher = std::make_unique<SwitcherParts>();
        SwitcherParts& parts = *result.switcher;
        std::vector<Desktop::SwitcherEntry> entries;
        for (const Listed& item : thumbnail_windows(
                 file.switcher.windows,
                 {Desktop::Wm::Px(Desktop::Wm::SwitcherThumbWidth, scale),
                  Desktop::Wm::Px(Desktop::Wm::SwitcherThumbHeight, scale)},
                 parts.scene,
                 parts.decorations, parts.thumbnails))
        {
            entries.push_back({item.window, item.minimized, item.name, item.app});
        }
        parts.model.SetScale(scale);
        parts.model.Open(file.switcher.windows, false, false);
        parts.model.Select(file.switcher.selected);
        parts.model.Place(Desktop::SwitcherSizes(entries, parts.thumbnails, scale),
                          {output_width, output_height});
        parts.model.SetScroll(file.switcher.scroll);
        const Desktop::SwitcherLook look =
            Desktop::MakeSwitcherLook(parts.model, entries, theme, &parts.thumbnails);
        const Desktop::Wm::Rectangle box = parts.model.Box();
        parts.view.Apply(stage.GetScene(), stage.GetScene().Add(Desktop::Layer::Top), box.x,
                         box.y, look);
    }
    if (file.has_overview)
    {
        result.overview = std::make_unique<OverviewParts>();
        OverviewParts& parts = *result.overview;
        Desktop::Wm::OverviewConfig config;
        config.output = {output_width, output_height};
        config.top = file.reserve.top;
        config.workspaces = file.overview.workspaces;
        config.current = file.workspace;
        config.add_label_width = Desktop::OverviewAddLabelWidth(scale);
        config.scale = scale;
        parts.model.Open();
        parts.model.SetWindows(file.overview.windows);
        parts.model.Configure(config);
        std::vector<Desktop::OverviewEntry> entries;
        for (const Listed& item : thumbnail_windows(file.overview.windows,
                                                    parts.model.ThumbnailBox(), parts.scene,
                                                    parts.decorations, parts.thumbnails))
        {
            entries.push_back({item.window, item.minimized, item.name, item.app});
        }
        parts.model.Place(
            Desktop::OverviewSizes(entries, parts.thumbnails, parts.model.ThumbnailBox(), scale));
        parts.model.SetScroll(file.overview.scroll);
        parts.model.SetStripScroll(file.overview.strip_scroll);
        parts.model.Place(
            Desktop::OverviewSizes(entries, parts.thumbnails, parts.model.ThumbnailBox(), scale));
        std::vector<std::vector<Desktop::OverviewSpaceWindow>> spaces(file.overview.workspaces);
        for (const Desktop::SceneWindow& window : file.windows)
        {
            if (!window.minimized && window.workspace >= 1 &&
                window.workspace <= file.overview.workspaces)
            {
                spaces[window.workspace - 1].push_back({window.frame, window.app});
            }
        }
        const Desktop::Wm::Rectangle panel = parts.model.Plan().panel;
        parts.model.SetHover(file.overview.hover);
        parts.model.SetFocus(file.overview.focus);
        if (file.overview.drag_window != 0)
        {
            parts.model.BeginDrag(file.overview.drag_window, file.overview.drag_x - panel.x,
                                  file.overview.drag_y - panel.y);
        }
        const Desktop::OverviewLook look =
            Desktop::MakeOverviewLook(parts.model, entries, spaces, theme, &parts.thumbnails);
        parts.view.Apply(stage.GetScene(), stage.GetScene().Add(Desktop::Layer::Top), panel.x,
                         panel.y, look);
    }
    if (file.has_preview)
    {
        result.preview = std::make_unique<Desktop::SnapPreview>();
        result.preview->Show(stage.GetScene(), stage.GetScene().Add(Desktop::Layer::Effect),
                             file.preview, theme, scale);
    }
    return result;
}

// A PPM (P6, a window) or a PAM (P7 RGB_ALPHA with premultiplied colour, a popup) as a surface.
bool ReadImage(const std::string& path, Graphics::Surface& surface)
{
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
    {
        return false;
    }
    std::vector<unsigned char> data;
    unsigned char chunk[4096];
    for (;;)
    {
        const std::size_t count = std::fread(chunk, 1, sizeof(chunk), file);
        if (count == 0)
        {
            break;
        }
        data.insert(data.end(), chunk, chunk + count);
    }
    std::fclose(file);
    const std::string text(data.begin(), data.end());
    int width = 0;
    int height = 0;
    std::size_t offset = 0;
    bool alpha = false;
    if (text.compare(0, 2, "P6") == 0)
    {
        int maximum = 0;
        int consumed = 0;
        if (std::sscanf(text.c_str() + 2, "%d %d %d%n", &width, &height, &maximum, &consumed) != 3 ||
            maximum != 255)
        {
            return false;
        }
        offset = 2 + static_cast<std::size_t>(consumed) + 1;
    }
    else if (text.compare(0, 2, "P7") == 0)
    {
        const std::size_t end = text.find("ENDHDR\n");
        if (end == std::string::npos ||
            std::sscanf(text.c_str(), "P7 WIDTH %d HEIGHT %d", &width, &height) != 2)
        {
            return false;
        }
        offset = end + 7;
        alpha = true;
    }
    else
    {
        return false;
    }
    const std::size_t bytes = alpha ? 4 : 3;
    if (width < 1 || height < 1 || width > 4096 || height > 4096 ||
        data.size() < offset + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * bytes)
    {
        return false;
    }
    surface = Graphics::Surface(width, height,
                                alpha ? Graphics::PixelFormat::PremultipliedArgb
                                      : Graphics::PixelFormat::Xrgb);
    uint32_t* pixels = surface.Pixels();
    for (int index = 0; index < width * height; ++index)
    {
        const unsigned char* in = &data[offset + static_cast<std::size_t>(index) * bytes];
        const uint32_t color = static_cast<uint32_t>(in[0]) << 16 | static_cast<uint32_t>(in[1]) << 8 |
                               in[2];
        pixels[index] = alpha ? static_cast<uint32_t>(in[3]) << 24 | color : color;
    }
    return true;
}

int RenderDesktop(const Options& options)
{
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    FeatherOS::Desktop::SceneFile scene;
    if (!options.scene.empty())
    {
        std::ifstream input(options.scene, std::ios::binary);
        std::ostringstream text;
        text << input.rdbuf();
        std::string error;
        if (!input || !FeatherOS::Desktop::ParseSceneFile(text.str(), &scene, &error))
        {
            std::fprintf(stderr, "guirender: --scene: %s\n",
                         input ? error.c_str() : "cannot read the file");
            std::exit(1);
        }
        if (scene.has_theme && !options.theme_set)
        {
            theme = scene.theme;
        }
        if (scene.has_theme && options.accent_text.empty())
        {
            accent = scene.accent;
        }
    }
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.out.empty() || options.system.empty())
    {
        Fail("--size WxH, --system and --out are required");
    }
    LoadSystemArt(options.system);
    const auto width = static_cast<int32_t>(options.size);
    const auto height = static_cast<int32_t>(options.height);

    FeatherOS::Desktop::Stage stage;
    stage.SetOutput(width, height);
    stage.SetTheme(theme, accent);

    std::vector<Graphics::Surface> sources;
    sources.reserve(options.windows.size());
    for (const Options::Window& window : options.windows)
    {
        if (window.image)
        {
            const std::size_t first = window.text.find(',');
            const std::size_t second =
                first == std::string::npos ? first : window.text.find(',', first + 1);
            int32_t x = 0;
            int32_t y = 0;
            if (second == std::string::npos || !ParseSigned(window.text.substr(0, first), x) ||
                !ParseSigned(window.text.substr(first + 1, second - first - 1), y))
            {
                Fail("--image is not X,Y,FILE");
            }
            sources.emplace_back(1, 1);
            if (!ReadImage(window.text.substr(second + 1), sources.back()))
            {
                Fail("--image is not a readable PPM or PAM");
            }
            const FeatherOS::Desktop::NodeId node = stage.GetScene().Add(
                options.scene.empty() ? FeatherOS::Desktop::Layer::Normal
                                      : FeatherOS::Desktop::Layer::Overlay);
            stage.GetScene().SetSource(node, &sources.back());
            stage.GetScene().SetPosition(node, x, y);
            continue;
        }
        const std::vector<std::string> parts = SplitCommas(window.text);
        int32_t x = 0;
        int32_t y = 0;
        int32_t w = 0;
        int32_t h = 0;
        uint32_t color = 0;
        const bool argb = window.pattern && parts.size() == 6 && parts[5] == "argb";
        const std::size_t wanted = window.pattern ? (argb ? 6 : 5) : 5;
        if (parts.size() != wanted || !ParseSigned(parts[0], x) || !ParseSigned(parts[1], y) ||
            !ParseSigned(parts[2], w) || !ParseSigned(parts[3], h) || w < 1 || h < 1 ||
            w > 4096 || h > 4096 ||
            (!window.pattern && (!ParseNumber(parts[4].c_str(), 16, color) || color > 0xFFFFFF)))
        {
            Fail("--window is not X,Y,W,H,RRGGBB or --pattern not X,Y,W,H,TITLE[,argb]");
        }
        sources.emplace_back(w, h,
                             argb ? Graphics::PixelFormat::PremultipliedArgb
                                  : Graphics::PixelFormat::Xrgb);
        if (window.pattern)
        {
            FeatherOS::Desktop::DrawTestPattern(
                &sources.back(), FeatherOS::Desktop::TestPatternSeed(parts[4].c_str()));
        }
        else
        {
            sources.back().Fill(color);
        }
        // With a scene file these are popups: above its windows.
        const FeatherOS::Desktop::NodeId node = stage.GetScene().Add(
            options.scene.empty() ? FeatherOS::Desktop::Layer::Normal
                                  : FeatherOS::Desktop::Layer::Overlay);
        stage.GetScene().SetSource(node, &sources.back());
        stage.GetScene().SetPosition(node, x, y);
    }

    SceneWindows scene_windows;
    if (!options.scene.empty())
    {
        const std::string fonts = options.system + "/fonts/";
        UI::SetFontDirectory(fonts.c_str());
        scene_windows = AddSceneWindows(stage, scene, UI::WithAccent(UI::BaseTheme(theme), accent),
                                        options.patterns, options.contents, width, height,
                                        static_cast<int32_t>(options.scale));
    }

    std::string pointer_text = options.pointer;
    if (pointer_text.empty() && scene.has_pointer)
    {
        pointer_text = std::to_string(scene.pointer_x) + "," + std::to_string(scene.pointer_y);
        if (!scene.pointer_name.empty())
        {
            pointer_text += "," + scene.pointer_name;
        }
    }
    if (!pointer_text.empty())
    {
        const std::vector<std::string> parts = SplitCommas(pointer_text);
        int32_t x = 0;
        int32_t y = 0;
        UI::PointerId shape = UI::PointerId::Arrow;
        if ((parts.size() != 2 && parts.size() != 3) || !ParseSigned(parts[0], x) ||
            !ParseSigned(parts[1], y))
        {
            Fail("--pointer is not X,Y[,NAME]");
        }
        if (parts.size() == 3)
        {
            const PointerName* found = nullptr;
            for (const PointerName& entry : PointerNames)
            {
                if (parts[2] == entry.name)
                {
                    found = &entry;
                }
            }
            if (found == nullptr)
            {
                Fail("--pointer's name is not a pointer");
            }
            shape = found->id;
        }
        FeatherOS::Desktop::Cursor& cursor = stage.GetCursor();
        cursor.SetShape(shape);
        cursor.SetSize(FeatherOS::Desktop::Wm::Px(24, static_cast<int32_t>(options.scale)));
        cursor.SetFrame(options.frame);
        cursor.SetPosition(x, y);
        cursor.SetVisible(true);
    }

    Graphics::Surface surface(width, height);
    stage.Compose(&surface);
    if (!WritePpm(options.out, surface))
    {
        Fail("cannot write --out");
    }
    return 0;
}

int RenderBootFrames(const Options& options)
{
    if (options.outlines.empty() || options.samples.empty() || options.system.empty() ||
        options.out.empty())
    {
        Fail("--outlines, --samples, --line (five), --system and --out are required");
    }
    FeatherOS::BootFrames::Options build;
    build.outlines = options.outlines;
    build.samples = options.samples;
    build.system = options.system;
    build.lines = options.lines;
    std::vector<uint8_t> file;
    const std::string error = FeatherOS::BootFrames::Build(build, &file);
    if (!error.empty())
    {
        std::fprintf(stderr, "guirender: %s\n", error.c_str());
        return 1;
    }
    std::FILE* out = std::fopen(options.out.c_str(), "wb");
    if (out == nullptr || std::fwrite(file.data(), 1, file.size(), out) != file.size() ||
        std::fclose(out) != 0)
    {
        Fail("cannot write --out");
    }
    return 0;
}

namespace BootPicture = FeatherOS::BootPicture;

// The painter over a surface. It hands the target only rows inside the screen, which is checked
// here, so a painter that wrote outside would fail the tool.
class SurfaceTarget : public BootPicture::Target
{
public:
    explicit SurfaceTarget(Graphics::Surface& surface) : m_surface(surface)
    {
    }

    void PutRow(int32_t x, int32_t y, const uint32_t* colors, uint32_t count) override
    {
        if (x < 0 || y < 0 || y >= m_surface.Height() ||
            count > BootPicture::Painter::RowCapacity ||
            static_cast<int64_t>(x) + count > m_surface.Width())
        {
            Fail("the painter wrote outside the screen");
        }
        std::memcpy(m_surface.Pixels() + static_cast<std::size_t>(y) * m_surface.Width() + x,
                    colors, count * sizeof(uint32_t));
    }

    void Flush(int32_t, int32_t, uint32_t, uint32_t) override
    {
    }

private:
    Graphics::Surface& m_surface;
};

int RenderBoot(const Options& options)
{
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.stage >= BootPicture::StageCount || options.file.empty() || options.out.empty())
    {
        Fail("--size WxH, --stage (0 to 3), --file and --out are required");
    }
    std::FILE* in = std::fopen(options.file.c_str(), "rb");
    if (in == nullptr)
    {
        Fail("cannot read --file");
    }
    std::vector<uint8_t> bytes;
    uint8_t chunk[4096];
    for (std::size_t got; (got = std::fread(chunk, 1, sizeof(chunk), in)) > 0;)
    {
        bytes.insert(bytes.end(), chunk, chunk + got);
    }
    std::fclose(in);
    BootPicture::FileView view;
    const BootPicture::FileStatus status =
        BootPicture::FileView::Parse(bytes.data(), bytes.size(), &view);
    if (status != BootPicture::FileStatus::Ok)
    {
        std::fprintf(stderr, "guirender: --file is not a frame file: %s\n",
                     BootPicture::FileStatusName(status));
        return 1;
    }
    Graphics::Surface surface(static_cast<int32_t>(options.size),
                              static_cast<int32_t>(options.height));
    surface.Fill(BootPicture::BackgroundColor);
    BootPicture::Painter painter(view, options.size, options.height);
    SurfaceTarget target(surface);
    painter.PaintAll(BootPicture::State{options.sample, options.bar,
                                        static_cast<BootPicture::Stage>(options.stage)},
                     target);
    if (!WritePpm(options.out, surface))
    {
        Fail("cannot write --out");
    }
    return 0;
}

bool RoleByName(const std::string& name, UI::Role* role)
{
    struct Named
    {
        const char* name;
        UI::Role role;
    };
    constexpr Named Names[] = {
        {"button", UI::Role::Button}, {"checkbox", UI::Role::CheckBox},
        {"switch", UI::Role::Switch}, {"textfield", UI::Role::TextField},
        {"slider", UI::Role::Slider}, {"image", UI::Role::Image},
        {"table", UI::Role::Table},   {"list", UI::Role::List},
    };
    for (const Named& named : Names)
    {
        if (name == named.name)
        {
            *role = named.role;
            return true;
        }
    }
    return false;
}

bool WriteTree(const std::string& path, const UI::Window& window)
{
    const std::string text = UI::DumpTree(window, true);
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
    {
        return false;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && written;
}

// A layout of design-pixel leaves, for scale_check.py: the containers' spacing, padding and
// minimum column width, and the leaves' sizes, all through Px.
class DesignLeaf : public UI::Widget
{
public:
    DesignLeaf(int32_t width, int32_t height) : m_width(width), m_height(height) {}

    UI::Size Measure(int32_t) override
    {
        return {Px(m_width), Px(m_height)};
    }

private:
    int32_t m_width;
    int32_t m_height;
};

int RenderLayout(const Options& options)
{
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.out.empty() || options.system.empty() || options.tree.empty())
    {
        Fail("--size WxH, --system, --tree and --out are required");
    }
    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetFontDirectory(fonts.c_str());
    UI::OffscreenHost host(
        {static_cast<int32_t>(options.size), static_cast<int32_t>(options.height)});
    UI::Window window(host);
    window.SetReduceMotion(true);
    window.GetRoot().SetScale(static_cast<int32_t>(options.scale));
    const auto fill = [](UI::Widget& widget, int32_t stretch, UI::Align align)
    {
        UI::LayoutParams params;
        params.stretch = stretch;
        params.align = align;
        widget.SetLayout(params);
    };
    auto outer = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    outer->SetSpacing(6);
    outer->SetPadding({5, 3, 7, 9});
    UI::Widget& content = window.GetRoot().SetContent(std::move(outer));
    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    row->SetSpacing(4);
    row->SetPadding({1, 2, 3, 4});
    UI::Widget& row_ref = content.Add(std::move(row));
    fill(row_ref, 0, UI::Align::Fill);
    fill(row_ref.Add(std::make_unique<DesignLeaf>(30, 12)), 1, UI::Align::Center);
    fill(row_ref.Add(std::make_unique<DesignLeaf>(17, 20)), 0, UI::Align::End);
    auto flow = std::make_unique<UI::Flow>();
    flow->SetSpacing(5, 8);
    flow->SetPadding({2, 2, 2, 2});
    UI::Widget& flow_ref = content.Add(std::move(flow));
    fill(flow_ref, 0, UI::Align::Fill);
    for (int32_t index = 0; index < 5; ++index)
    {
        flow_ref.Add(std::make_unique<DesignLeaf>(40 + index, 10));
    }
    auto grid = std::make_unique<UI::GridLayout>();
    grid->SetMinimumColumnWidth(60);
    grid->SetGaps(6, 10);
    grid->SetPadding({4, 0, 4, 0});
    UI::Widget& grid_ref = content.Add(std::move(grid));
    fill(grid_ref, 1, UI::Align::Fill);
    for (int32_t index = 0; index < 4; ++index)
    {
        grid_ref.Add(std::make_unique<DesignLeaf>(20, 14 + index));
    }
    for (int round = 0; round < 16; ++round)
    {
        window.Frame(0);
    }
    if (!WriteTree(options.tree, window) || !WritePpm(options.out, host.WindowPixels()))
    {
        Fail("cannot write --tree or --out");
    }
    return 0;
}

int RenderElements(const Options& options)
{
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.out.empty() || options.system.empty())
    {
        Fail("--size WxH, --system and --out are required");
    }
    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetFontDirectory(fonts.c_str());
    UI::OffscreenHost host(
        {static_cast<int32_t>(options.size), static_cast<int32_t>(options.height)});
    UI::Window window(host);
    window.SetTextSource(&UI::KeyToCodePoint);
    window.SetReduceMotion(true);
    window.GetRoot().SetScale(static_cast<int32_t>(options.scale));
    window.SetTheme(UI::WithAccent(UI::BaseTheme(theme), accent));
    UI::BuildGallery(window, {});
    // The frames the toolkit asks for until nothing is left to draw.
    const auto settle = [&window](uint64_t now)
    {
        for (int round = 0; round < 16; ++round)
        {
            window.Frame(now);
        }
    };
    settle(0);

    const auto locate = [&window](const std::string& spec, const char* what) -> UI::Widget*
    {
        const std::size_t colon = spec.find(':');
        UI::Role role = UI::Role::Generic;
        if (colon == std::string::npos || !RoleByName(spec.substr(0, colon), &role))
        {
            Fail(what);
        }
        UI::Widget* found = window.GetRoot().Content()->Find(role, spec.substr(colon + 1));
        if (found == nullptr)
        {
            Fail("no widget matches");
        }
        return found;
    };
    const auto where = [](const UI::Widget* widget)
    {
        Graphics::Rectangle area = widget->Bounds();
        for (const UI::Widget* parent = widget->Parent(); parent != nullptr;
             parent = parent->Parent())
        {
            area.x += parent->Bounds().x;
            area.y += parent->Bounds().y;
        }
        return area;
    };

    if (!options.find.empty())
    {
        const Graphics::Rectangle area =
            where(locate(options.find, "--find is not ROLE:LABEL with a known role"));
        std::printf("%d %d %d %d\n", area.x, area.y, area.width, area.height);
    }
    if (!options.keys.empty())
    {
        for (const std::string& part : SplitCommas(options.keys))
        {
            uint32_t code = 0;
            if (!ParseNumber(part.c_str(), 10, code) || code > 0xFFFF)
            {
                Fail("--keys is not a list of key codes");
            }
            for (const UI::KeyAction action : {UI::KeyAction::Press, UI::KeyAction::Release})
            {
                UI::HostEvent event;
                event.kind = UI::HostEventKind::Key;
                event.key = {static_cast<uint16_t>(code), action, 0};
                window.Dispatch(event, 0);
            }
            settle(0);
        }
    }
    if (!options.hover.empty())
    {
        const Graphics::Rectangle area =
            where(locate(options.hover, "--hover is not ROLE:LABEL with a known role"));
        UI::HostEvent event;
        event.kind = UI::HostEventKind::PointerEnter;
        event.position = {area.x + area.width / 2, area.y + area.height / 2};
        window.Dispatch(event, 0);
        host.SetNow(UI::TooltipView::DelayMs);
        window.Run(UI::TooltipView::DelayMs);
        settle(UI::TooltipView::DelayMs);
    }
    if (!options.context.empty())
    {
        const std::vector<std::string> parts = SplitCommas(options.context);
        int32_t x = 0;
        int32_t y = 0;
        if (parts.size() != 2 || !ParseSigned(parts[0], x) || !ParseSigned(parts[1], y))
        {
            Fail("--context is not X,Y");
        }
        UI::HostEvent event;
        event.kind = UI::HostEventKind::PointerButton;
        event.button = UI::Button::Right;
        event.pressed = true;
        event.position = {x, y};
        window.Dispatch(event, 0);
        settle(0);
    }
    if (options.advance > 0)
    {
        host.SetNow(options.advance);
        window.Run(options.advance);
        settle(options.advance);
    }
    if (!options.tree.empty() && !WriteTree(options.tree, window))
    {
        Fail("cannot write --tree");
    }
    if (!WritePpm(options.out, host.WindowPixels()))
    {
        Fail("cannot write --out");
    }
    if (!options.popup_out.empty())
    {
        const auto popups = host.Popups();
        if (popups.size() != 1 || !WritePam(options.popup_out, popups[0]->Pixels()))
        {
            Fail("--popup-out needs exactly one open popup and a writable file");
        }
    }
    return 0;
}

int RenderTerminal(const Options& options)
{
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.out.empty() || options.system.empty() || options.feed.empty())
    {
        Fail("--size WxH, --system, --feed and --out are required");
    }
    std::ifstream file(options.feed, std::ios::binary);
    if (!file)
    {
        Fail("cannot read --feed");
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetFontDirectory(fonts.c_str());
    // --size is design pixels, as the app's window is asked for.
    const int32_t scale = static_cast<int32_t>(options.scale);
    const UI::Size size{UI::ScalePx(static_cast<int32_t>(options.size), scale),
                        UI::ScalePx(static_cast<int32_t>(options.height), scale)};
    const UI::Size cells = FeatherOS::Apps::Terminal::GridView::CellsFor(size, scale);
    FeatherOS::Apps::Terminal::Emulator emulator(static_cast<uint32_t>(cells.height),
                                                 static_cast<uint32_t>(cells.width));
    emulator.Feed(bytes.data(), bytes.size());

    UI::OffscreenHost host(size);
    host.SetScale(scale);
    UI::Window window(host);
    window.SetTextSource(&UI::KeyToCodePoint);
    window.SetReduceMotion(true);
    window.SetTheme(UI::WithAccent(UI::BaseTheme(theme), accent));
    auto view = std::make_unique<FeatherOS::Apps::Terminal::GridView>(emulator);
    FeatherOS::Apps::Terminal::GridView* shown = view.get();
    window.GetRoot().SetContent(std::move(view));
    window.SetFocus(shown, UI::FocusSource::Keyboard);
    shown->Update();
    shown->ScrollBy(static_cast<int32_t>(options.back));
    for (int round = 0; round < 16; ++round)
    {
        window.Frame(0);
    }
    if (!WritePpm(options.out, host.WindowPixels()))
    {
        Fail("cannot write --out");
    }
    return 0;
}

int RenderApps(int argc, char** argv)
{
    if (argc < 3)
    {
        Fail("usage: guirender apps terminal --size WxH --system DIR --feed FILE --out FILE");
    }
    const Options options = ParseOptions(argc, argv, 3);
    if (std::strcmp(argv[2], "terminal") == 0)
    {
        return RenderTerminal(options);
    }
    Fail("unknown app");
}

class AppFiles final : public FeatherOS::Desktop::Session::FileSource
{
public:
    void Add(const std::string& id, const std::string& name)
    {
        m_files[id + ".app"] = "name=" + name + "\ncommand=/system/" + id + "\n";
    }

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        names->clear();
        for (const auto& file : m_files)
        {
            if (names->size() < limit)
            {
                names->push_back(file.first);
            }
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        const auto found = m_files.find(name);
        if (found == m_files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }

private:
    std::map<std::string, std::string> m_files;
};

int RenderShell(const Options& options)
{
    namespace Desktop = FeatherOS::Desktop;
    namespace Shell = FeatherOS::Desktop::Shell;
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    if (options.size == 0 || options.size > 4096 || options.out.empty() || options.system.empty())
    {
        Fail("--size WxH, --system and --out are required");
    }
    if (options.workspaces == 0 || options.workspace == 0 ||
        options.workspace > options.workspaces)
    {
        Fail("--workspace is not one of --workspaces");
    }
    int64_t clock = 0;
    if (!Shell::ParseClock(options.clock, &clock))
    {
        Fail("--clock is not YYYY-MM-DD HH:MM");
    }
    Desktop::ShellMirror mirror;
    mirror.has_state = true;
    mirror.state.output_width = options.size;
    mirror.state.workspace = options.workspace;
    mirror.state.workspace_count = options.workspaces;
    AppFiles source;
    std::vector<std::string> ids;
    const auto split = [](const std::string& list)
    {
        std::vector<std::string> parts;
        std::size_t start = 0;
        while (start < list.size())
        {
            const std::size_t comma = std::min(list.find(',', start), list.size());
            parts.push_back(list.substr(start, comma - start));
            start = comma + 1;
        }
        return parts;
    };
    const auto parse_app = [](const std::string& text, std::string* id, std::string* name)
    {
        const std::size_t colon = text.find(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 == text.size() ||
            colon >= sizeof(Desktop::Wire::ShellApp{}.app_id))
        {
            Fail("--app and --also are not ID:NAME");
        }
        *id = text.substr(0, colon);
        *name = text.substr(colon + 1);
    };
    for (const std::string& text : split(options.also))
    {
        std::string id;
        std::string name;
        parse_app(text, &id, &name);
        source.Add(id, name);
        ids.push_back(id);
    }
    if (!options.app.empty())
    {
        std::string id;
        std::string name;
        parse_app(options.app, &id, &name);
        Desktop::Wire::ShellApp app = {};
        app.flags = Desktop::Wire::ShellAppLaunched;
        app.windows = 1;
        std::memcpy(app.app_id, id.data(), id.size());
        mirror.apps[1] = app;
        Desktop::Wire::ShellWindow window = {};
        window.app = 1;
        window.workspace = options.workspace;
        window.flags = Desktop::Wire::ShellWindowFocused;
        mirror.windows[2] = window;
        mirror.state.focused_window = 2;
        mirror.state.focused_app = 1;
        source.Add(id, name);
        ids.insert(ids.begin(), id);
    }
    Desktop::Session::Registry registry;
    registry.Load(source);

    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetFontDirectory(fonts.c_str());
    Shell::BarModel model;
    model.Update(mirror, registry);
    model.SetClock(clock);
    model.SetCpu(static_cast<int>(options.cpu));
    model.SetNetworkUp(!options.net.empty());
    // --size is the output's width in device pixels.
    const int32_t scale = static_cast<int32_t>(options.scale);
    model.Arrange(static_cast<int32_t>(options.size), Shell::BarView::MeasureAt(scale), scale);
    auto view = std::make_unique<Shell::BarView>(model, Shell::BarView::Callbacks{});
    view->Rebuild();
    UI::OffscreenHost host(
        {static_cast<int32_t>(options.size), UI::ScalePx(Shell::BarHeight, scale)});
    host.SetScale(scale);
    UI::Window window(host);
    window.SetReduceMotion(true);
    window.SetTheme(UI::WithAccent(UI::BaseTheme(theme), accent));
    window.GetRoot().SetContent(std::move(view));
    for (int round = 0; round < 16; ++round)
    {
        window.Frame(0);
    }
    if (!WritePpm(options.out, host.WindowPixels()))
    {
        Fail("cannot write --out");
    }
    if (!options.dock_out.empty())
    {
        Shell::DockModel dock;
        dock.SetPinned(options.pins.empty() ? ids : split(options.pins));
        dock.SetTrash(true);
        dock.SetGeometry(Shell::DockSizeDefault,
                         Shell::DockAvailable(static_cast<int32_t>(options.size), scale), scale);
        dock.Update(mirror, registry, 0);
        auto dock_view = std::make_unique<Shell::DockView>(dock, Shell::DockView::Callbacks{});
        dock_view->Rebuild();
        UI::OffscreenHost dock_host(Shell::DockView::BufferSize(dock.Layout(), scale),
                                    Graphics::PixelFormat::PremultipliedArgb);
        dock_host.SetScale(scale);
        UI::Window dock_window(dock_host);
        dock_window.SetReduceMotion(true);
        dock_window.SetTheme(UI::WithAccent(UI::BaseTheme(theme), accent));
        dock_window.GetRoot().SetTransparent(true);
        dock_window.GetRoot().SetContent(std::move(dock_view));
        for (int round = 0; round < 16; ++round)
        {
            dock_window.Frame(0);
        }
        if (!WritePam(options.dock_out, dock_host.WindowPixels()))
        {
            Fail("cannot write --dock-out");
        }
    }
    return 0;
}

int RenderNotices(const Options& options)
{
    namespace Desktop = FeatherOS::Desktop;
    namespace Shell = FeatherOS::Desktop::Shell;
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    if (options.out.empty() || options.popup_out.empty() || options.system.empty())
    {
        Fail("--system, --out and --popup-out are required");
    }
    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetFontDirectory(fonts.c_str());

    Shell::NoticeModel model;
    model.SetSeconds(0);
    const auto notify = [&model](uint32_t app, uint32_t id, uint32_t glyph, const char* text,
                                 int64_t now)
    {
        Desktop::Wire::Notify wire = {};
        wire.id = id;
        wire.glyph = glyph;
        std::strncpy(wire.text, text, sizeof(wire.text) - 1);
        model.Post(app, wire, now);
    };
    notify(2, 1, 5, "Download finished\nThe file is in your Downloads folder.", 0);
    notify(3, 2, 0,
           "Backup failed\nThe backup could not be finished because the disk is full and nothing "
           "at all was written to it.",
           10);
    model.PostOwn("Moved to Workspace 2", 20);

    const int32_t scale = static_cast<int32_t>(options.scale);
    std::vector<std::unique_ptr<UI::OffscreenHost>> hosts;
    std::vector<std::unique_ptr<UI::Window>> windows;
    const auto open = [&](const Desktop::Wire::SetLayer&, UI::Size size) -> UI::Window*
    {
        hosts.push_back(std::make_unique<UI::OffscreenHost>(size));
        hosts.back()->SetScale(scale);
        windows.push_back(std::make_unique<UI::Window>(*hosts.back()));
        windows.back()->SetReduceMotion(true);
        windows.back()->SetTheme(UI::WithAccent(UI::BaseTheme(theme), accent));
        return windows.back().get();
    };
    const auto resize = [&](UI::Window* window, const Desktop::Wire::SetLayer&, UI::Size size)
    {
        for (size_t index = 0; index < windows.size(); ++index)
        {
            if (windows[index].get() == window)
            {
                hosts[index]->Resize(size);
                return true;
            }
        }
        return false;
    };
    Shell::ToastLayer::Hooks toast_hooks;
    toast_hooks.open = open;
    toast_hooks.resize = resize;
    Shell::ToastLayer toasts(toast_hooks);
    toasts.SetScale(scale);
    toasts.Sync(model);
    Shell::NoticePopover::Hooks popover_hooks;
    popover_hooks.open = open;
    Shell::NoticePopover popover(popover_hooks);
    popover.SetScale(scale);
    popover.Open(model, 120000, UI::ScalePx(1024, scale), UI::ScalePx(1000, scale));
    if (toasts.Surface() == nullptr || popover.Surface() == nullptr)
    {
        Fail("no layer");
    }
    for (size_t index = 0; index < windows.size(); ++index)
    {
        for (int round = 0; round < 16; ++round)
        {
            windows[index]->Frame(0);
        }
        if (!WritePpm(index == 0 ? options.out : options.popup_out, hosts[index]->WindowPixels()))
        {
            Fail("cannot write the picture");
        }
    }
    return 0;
}

} // namespace

std::string HandoverPicture;

bool LoadHandoverPicture(std::vector<uint8_t>* bytes)
{
    std::FILE* in = std::fopen(HandoverPicture.c_str(), "rb");
    if (in == nullptr)
    {
        return false;
    }
    uint8_t chunk[4096];
    for (std::size_t got; (got = std::fread(chunk, 1, sizeof(chunk), in)) > 0;)
    {
        bytes->insert(bytes->end(), chunk, chunk + got);
    }
    std::fclose(in);
    return true;
}

int RenderSession(const Options& options)
{
    namespace Desktop = FeatherOS::Desktop;
    namespace Greeter = FeatherOS::Desktop::Greeter;
    namespace Session = FeatherOS::Desktop::Session;
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    if (!UI::ParseThemeId(options.theme.c_str(), &theme))
    {
        Fail("--theme is not a theme id");
    }
    if (!options.accent_text.empty() && !UI::ParseAccentId(options.accent_text.c_str(), &accent))
    {
        Fail("--accent is not an accent id");
    }
    if (options.size == 0 || options.height == 0 || options.size > 4096 || options.height > 4096 ||
        options.out.empty() || options.system.empty())
    {
        Fail("--size WxH, --system and --out are required");
    }
    int64_t clock = 0;
    if (!Desktop::Shell::ParseClock(options.clock, &clock))
    {
        Fail("--clock is not YYYY-MM-DD HH:MM");
    }
    constexpr uint64_t Now = 100000;
    Greeter::Model model;
    Session::GreeterPerson person = {};
    person.uid = 1000;
    person.flags = Session::PersonAdministrator | Session::PersonHasPassword;
    if (options.name == "lock" || options.name == "lock-wait")
    {
        person.flags |= Session::PersonOfSession;
    }
    std::memcpy(person.name, "feather", 8);
    std::memcpy(person.full_name, "Feather User", 13);
    model.AddPerson(person);
    Session::GreeterShow show = {};
    show.mode = Session::GreeterModeLogin;
    show.flags = Session::ShowNoAnimations;
    if (options.name == "lock" || options.name == "lock-wait")
    {
        show.mode = Session::GreeterModeLock;
    }
    else if (options.name == "ending-shutdown")
    {
        show.mode = Session::GreeterModeEnding;
        show.kind = Desktop::Session::EndShutDown;
    }
    else if (options.name != "login" && options.name != "login-wrong" &&
             options.name != "handover")
    {
        Fail("--name is not login, login-wrong, lock, lock-wait, ending-shutdown or handover");
    }
    model.Show(show, Now);
    if (options.name == "login-wrong" || options.name == "lock-wait")
    {
        if (model.Press(4, Now) != Greeter::Submit::Send)
        {
            Fail("the model sends no attempt");
        }
        Session::GreeterVerdict verdict = {};
        verdict.serial = model.Serial();
        verdict.result = options.name == "lock-wait" ? Session::VerdictWait : Session::VerdictWrong;
        verdict.wait_ms = options.name == "lock-wait" ? 7000 : 0;
        model.Verdict(verdict, Now);
        model.Tick(Now + 5000);
        model.TakeClearField();
    }

    LoadSystemArt(options.system);
    const std::string fonts = options.system + "/fonts/";
    UI::SetFontDirectory(fonts.c_str());
    const auto width = static_cast<int32_t>(options.size);
    const auto height = static_cast<int32_t>(options.height);
    const UI::Theme chosen = UI::WithAccent(UI::BaseTheme(theme), accent);

    Desktop::Stage stage;
    stage.SetOutput(width, height);
    stage.SetTheme(theme, accent);
    stage.GetCurtain().Show(model.CurrentScreen() == Greeter::Screen::Ending
                                ? Desktop::Curtain::Look::Dark
                                : Desktop::Curtain::Look::Wallpaper);

    const int32_t scale = static_cast<int32_t>(options.scale);
    std::vector<std::unique_ptr<UI::OffscreenHost>> hosts;
    std::vector<std::unique_ptr<UI::Window>> windows;
    const auto layer = [&](const Greeter::LayerPlan& plan,
                           const std::function<std::unique_ptr<UI::Widget>(UI::Window&)>& make,
                           const std::function<UI::Widget*()>& focus)
    {
        hosts.push_back(std::make_unique<UI::OffscreenHost>(
            plan.size, Graphics::PixelFormat::PremultipliedArgb));
        hosts.back()->SetScale(scale);
        windows.push_back(std::make_unique<UI::Window>(*hosts.back()));
        UI::Window& window = *windows.back();
        window.SetReduceMotion(true);
        window.SetTheme(chosen);
        window.GetRoot().SetTransparent(true);
        window.GetRoot().SetContent(make(window));
        if (focus)
        {
            window.SetFocus(focus());
        }
        for (int round = 0; round < 16; ++round)
        {
            window.Frame(0);
        }
        const Desktop::Wire::SetLayer& placement = plan.placement;
        const Desktop::LayerPlace place = Desktop::PlaceLayer(
            {placement.edges,
             {placement.margin[0], placement.margin[1], placement.margin[2], placement.margin[3]},
             {placement.inset[0], placement.inset[1], placement.inset[2], placement.inset[3]}},
            plan.size.width, plan.size.height, width, height);
        const Desktop::NodeId node = stage.GetScene().Add(Desktop::Layer::Lock);
        stage.GetScene().SetSource(node, &hosts.back()->WindowPixels());
        stage.GetScene().SetPosition(node, place.x, place.y);
    };

    if (model.CurrentScreen() == Greeter::Screen::Ending)
    {
        Greeter::EndingView probe;
        probe.SetDetachedScale(scale);
        probe.SetText(model.EndingText());
        layer(Greeter::EndingPlan(width, probe.LineHeight(), scale),
              [&](UI::Window&)
              {
                  auto view = std::make_unique<Greeter::EndingView>();
                  view->SetText(model.EndingText());
                  return view;
              },
              nullptr);
    }
    else
    {
        Greeter::ClockView clock_probe;
        clock_probe.SetDetachedScale(scale);
        const int32_t clock_height = clock_probe.BoxHeight();
        UI::OffscreenHost probe_host({1, 1});
        probe_host.SetScale(scale);
        UI::Window probe_window(probe_host);
        Greeter::CardView probe(probe_window, model, Greeter::CardBoxWidth(width, scale), {});
        probe.SetDetachedScale(scale);
        probe.Sync(Now + 5000);
        const UI::Size card_size = probe.BufferSize();

        layer(Greeter::ClockPlan(width, height, clock_height, card_size, scale),
              [&](UI::Window&)
              {
                  auto view = std::make_unique<Greeter::ClockView>();
                  view->SetTexts(Desktop::Shell::ClockTime(clock),
                                 Desktop::Shell::ClockDate(clock));
                  return view;
              },
              nullptr);

        Greeter::CardView* card = nullptr;
        layer(Greeter::CardPlan(width, height, clock_height, card_size, 0, scale),
              [&](UI::Window& window)
              {
                  auto view = std::make_unique<Greeter::CardView>(
                      window, model, Greeter::CardBoxWidth(width, scale),
                      Greeter::CardView::Callbacks{});
                  card = view.get();
                  card->Sync(Now + 5000);
                  return view;
              },
              [&]() -> UI::Widget*
              {
                  return model.FieldEnabled() ? static_cast<UI::Widget*>(&card->Field())
                                              : static_cast<UI::Widget*>(&card->Button());
              });

        layer(Greeter::FootPlan(width, scale),
              [&](UI::Window&) { return std::make_unique<Greeter::FootView>(
                                     Greeter::FootView::Callbacks{}); },
              nullptr);
    }

    // The veil of the boot over the login screen (M43 1.8, T23), as the compositor holds it.
    Desktop::Veil veil(&stage.GetScene());
    if (options.name == "handover")
    {
        if (options.alpha > 255)
        {
            Fail("--alpha is 0 to 255");
        }
        HandoverPicture = options.system + "/gui/boot.ffbp";
        veil.Arm(&LoadHandoverPicture, static_cast<int32_t>(options.alpha));
        veil.ScreenHidden(width, height);
        if (!veil.Up())
        {
            Fail("no boot picture under --system");
        }
    }
    Graphics::Surface surface(width, height);
    stage.Compose(&surface);
    if (!WritePpm(options.out, surface))
    {
        Fail("cannot write --out");
    }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        Fail("usage: guirender pointer|card|desktop|boot|boot-frames|elements|layout|shell|notices|"
             "session|apps APP --size S "
             "--system DIR --out FILE ...");
    }
    if (std::strcmp(argv[1], "apps") == 0)
    {
        return RenderApps(argc, argv);
    }
    const Options options = ParseOptions(argc, argv, 2);
    if (std::strcmp(argv[1], "pointer") == 0)
    {
        return RenderPointer(options);
    }
    if (std::strcmp(argv[1], "card") == 0)
    {
        return RenderCard(options);
    }
    if (std::strcmp(argv[1], "desktop") == 0)
    {
        return RenderDesktop(options);
    }
    if (std::strcmp(argv[1], "boot") == 0)
    {
        return RenderBoot(options);
    }
    if (std::strcmp(argv[1], "boot-frames") == 0)
    {
        return RenderBootFrames(options);
    }
    if (std::strcmp(argv[1], "elements") == 0)
    {
        return RenderElements(options);
    }
    if (std::strcmp(argv[1], "layout") == 0)
    {
        return RenderLayout(options);
    }
    if (std::strcmp(argv[1], "shell") == 0)
    {
        return RenderShell(options);
    }
    if (std::strcmp(argv[1], "notices") == 0)
    {
        return RenderNotices(options);
    }
    if (std::strcmp(argv[1], "session") == 0)
    {
        return RenderSession(options);
    }
    Fail("unknown subcommand");
}
