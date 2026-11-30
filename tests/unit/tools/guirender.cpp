// Host renderer for the desktop's artwork: the same code the programs run, writing files the
// checks in tools/gui/ compare against the design. Subcommands:
//
//   guirender pointer --name N --size S --accent RRGGBB [--frame F] --system DIR --out FILE
//   guirender card --size WxH --page N --theme ID --accent ID --system DIR --out FILE
//   guirender desktop --size WxH [--theme ID] [--accent ID] [--pointer X,Y[,NAME]]
//                     [--window X,Y,W,H,RRGGBB | --pattern X,Y,W,H,TITLE[,argb] |
//                      --image X,Y,FILE]...
//                     --system DIR --out FILE
//   guirender boot-frames --outlines FVOL --samples FILE --line TEXT x5 --system DIR --out FILE
//   guirender boot --size WxH --sample N --bar PX --stage N --file FFBP --out FILE
//   guirender elements --size WxH [--theme ID] [--accent ID] [--find ROLE:LABEL]
//                      [--keys CODE,...] [--hover ROLE:LABEL] [--context X,Y]
//                      [--advance MS] [--popup-out FILE]
//                      --system DIR --out FILE
//
// DIR is a folder laid out like /system (gui/outlines.fvo and fonts/ inside).
//
// A pointer is written as a PAM image (RGB_ALPHA) holding premultiplied colour. A card and a
// desktop are the binary PPM that QEMU's screendump writes for the same screen. The desktop is
// the compositor's picture: the same Stage draws it, with the wallpaper, the windows listed
// (flat colours, or the test pattern of a title that wintest draws, bottom to top) and the
// pointer's hotspot at X,Y in the shape NAME (default
// "default"; no --pointer, no pointer). boot-frames writes the boot splash's frame file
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
#include "boot_frames.h"
#include "user/boot_picture/frame_file.h"
#include "user/boot_picture/painter.h"
#include "user/desktop/client/test_pattern.h"
#include "user/desktop/compositor/stage.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/card.h"
#include "user/ui/fonts.h"
#include "user/ui/gallery.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/tooltip.h"
#include "user/ui/window.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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
    // RRGGBB for a pointer, an accent id for a card.
    std::string accent_text;
    uint32_t size = 0;
    uint32_t height = 0;
    uint32_t frame = 0;
    uint32_t page = 1;
    uint32_t sample = 0;
    uint32_t bar = 0;
    uint32_t stage = 0;
    std::string file;
    std::string pointer;
    std::string outlines;
    std::string samples;
    std::vector<std::string> lines;
    std::string find;
    std::string keys;
    std::string hover;
    std::string context;
    std::string popup_out;
    uint32_t advance = 0;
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

Options ParseOptions(int argc, char** argv)
{
    Options options;
    for (int i = 2; i < argc; i += 2)
    {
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
        else if (std::strcmp(key, "--window") == 0)
        {
            options.windows.push_back({false, value});
        }
        else if (std::strcmp(key, "--pattern") == 0)
        {
            options.windows.push_back({true, value});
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
            const FeatherOS::Desktop::NodeId node =
                stage.GetScene().Add(FeatherOS::Desktop::Layer::Normal);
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
        const FeatherOS::Desktop::NodeId node =
            stage.GetScene().Add(FeatherOS::Desktop::Layer::Normal);
        stage.GetScene().SetSource(node, &sources.back());
        stage.GetScene().SetPosition(node, x, y);
    }

    if (!options.pointer.empty())
    {
        const std::vector<std::string> parts = SplitCommas(options.pointer);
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

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        Fail("usage: guirender pointer|card|desktop|boot|boot-frames|elements --size S --system DIR "
             "--out FILE ...");
    }
    const Options options = ParseOptions(argc, argv);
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
    Fail("unknown subcommand");
}
