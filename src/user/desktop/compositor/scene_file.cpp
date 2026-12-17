#include "user/desktop/compositor/scene_file.h"

#include "user/desktop/wire/messages.h"
#include "user/ui/card.h"

#include <stddef.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

constexpr int64_t CoordinateLimit = 100000;
constexpr int64_t SizeLimit = 16384;
constexpr size_t TitleLimit = 127;

struct ZoneEntry
{
    const char* name;
    Wm::Zone zone;
};

constexpr ZoneEntry Zones[] = {
    {"none", Wm::Zone::None},     {"max", Wm::Zone::Max},        {"left", Wm::Zone::Left},
    {"right", Wm::Zone::Right},   {"tl", Wm::Zone::TopLeft},     {"tr", Wm::Zone::TopRight},
    {"bl", Wm::Zone::BottomLeft}, {"br", Wm::Zone::BottomRight},
};

struct PartEntry
{
    const char* name;
    Wm::Part part;
};

constexpr PartEntry Parts[] = {
    {"none", Wm::Part::None},    {"content", Wm::Part::Content}, {"title", Wm::Part::Title},
    {"close", Wm::Part::Close},  {"min", Wm::Part::Minimize},    {"max", Wm::Part::Maximize},
    {"menu", Wm::Part::Menu},    {"n", Wm::Part::North},         {"s", Wm::Part::South},
    {"e", Wm::Part::East},       {"w", Wm::Part::West},          {"ne", Wm::Part::NorthEast},
    {"nw", Wm::Part::NorthWest}, {"se", Wm::Part::SouthEast},    {"sw", Wm::Part::SouthWest},
};

bool ParseNumber(const std::string& text, int64_t low, int64_t high, int32_t* value)
{
    if (text.empty() || text.size() > 12)
    {
        return false;
    }
    size_t index = 0;
    bool negative = false;
    if (text[0] == '-' || text[0] == '+')
    {
        negative = text[0] == '-';
        index = 1;
    }
    if (index >= text.size())
    {
        return false;
    }
    int64_t result = 0;
    for (; index < text.size(); ++index)
    {
        if (text[index] < '0' || text[index] > '9')
        {
            return false;
        }
        result = result * 10 + (text[index] - '0');
    }
    result = negative ? -result : result;
    if (result < low || result > high)
    {
        return false;
    }
    *value = static_cast<int32_t>(result);
    return true;
}

std::vector<std::string> Split(const std::string& text, char separator)
{
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;)
    {
        const size_t end = text.find(separator, start);
        if (end == std::string::npos)
        {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, end - start));
        start = end + 1;
    }
}

int HexValue(char letter)
{
    if (letter >= '0' && letter <= '9')
    {
        return letter - '0';
    }
    if (letter >= 'a' && letter <= 'f')
    {
        return letter - 'a' + 10;
    }
    if (letter >= 'A' && letter <= 'F')
    {
        return letter - 'A' + 10;
    }
    return -1;
}

char TargetLetter(Wm::OverviewKind kind)
{
    switch (kind)
    {
    case Wm::OverviewKind::Space:
        return 's';
    case Wm::OverviewKind::Add:
        return 'a';
    case Wm::OverviewKind::Window:
        return 'w';
    case Wm::OverviewKind::Close:
        return 'x';
    case Wm::OverviewKind::Remove:
        return 'r';
    case Wm::OverviewKind::None:
        break;
    }
    return '-';
}

std::string FormatTarget(const Wm::OverviewTarget& target)
{
    const char letter = TargetLetter(target.kind);
    return target.kind == Wm::OverviewKind::Add
               ? std::string(1, letter)
               : std::string(1, letter) + std::to_string(target.id);
}

bool ParseTarget(const std::string& text, bool allow_close, Wm::OverviewTarget* target)
{
    if (text == "a")
    {
        *target = {Wm::OverviewKind::Add, 0};
        return true;
    }
    int32_t number = 0;
    if (text.size() < 2 || !ParseNumber(text.substr(1), 1, INT32_MAX, &number) || text[1] == '+' ||
        text[1] == '-')
    {
        return false;
    }
    Wm::OverviewKind kind = Wm::OverviewKind::None;
    switch (text[0])
    {
    case 's':
        kind = Wm::OverviewKind::Space;
        if (number > 9)
        {
            return false;
        }
        break;
    case 'w':
        kind = Wm::OverviewKind::Window;
        break;
    case 'x':
        kind = allow_close ? Wm::OverviewKind::Close : Wm::OverviewKind::None;
        break;
    case 'r':
        kind = allow_close && number <= 9 ? Wm::OverviewKind::Remove : Wm::OverviewKind::None;
        break;
    default:
        break;
    }
    if (kind == Wm::OverviewKind::None)
    {
        return false;
    }
    *target = {kind, static_cast<uint32_t>(number)};
    return true;
}

bool Unescape(const std::string& text, std::string* out)
{
    std::string result;
    for (size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] != '\\')
        {
            result += text[index];
            continue;
        }
        if (index + 1 < text.size() && text[index + 1] == '\\')
        {
            result += '\\';
            ++index;
        }
        else if (index + 3 < text.size() && text[index + 1] == 'x' &&
                 HexValue(text[index + 2]) >= 0 && HexValue(text[index + 3]) >= 0)
        {
            result += static_cast<char>(HexValue(text[index + 2]) * 16 + HexValue(text[index + 3]));
            index += 3;
        }
        else
        {
            return false;
        }
    }
    *out = std::move(result);
    return true;
}

std::string Escape(const std::string& text, bool escape_space)
{
    static const char Digits[] = "0123456789abcdef";
    std::string result;
    for (const char letter : text)
    {
        const auto byte = static_cast<unsigned char>(letter);
        if (letter == '\\' || byte < 0x20 || byte == 0x7F || (escape_space && letter == ' '))
        {
            result += "\\x";
            result += Digits[byte >> 4];
            result += Digits[byte & 15];
        }
        else
        {
            result += letter;
        }
    }
    return result;
}

bool ParseFlags(const std::string& text, SceneWindow* window)
{
    if (text == "-")
    {
        return true;
    }
    for (const std::string& flag : Split(text, ','))
    {
        const size_t equals = flag.find('=');
        const std::string key = flag.substr(0, equals);
        const std::string value = equals == std::string::npos ? "" : flag.substr(equals + 1);
        if (key == "focused" && equals == std::string::npos)
        {
            window->focused = true;
        }
        else if (key == "minimized" && equals == std::string::npos)
        {
            window->minimized = true;
        }
        else if (key == "hover" && ParsePart(value, &window->hovered))
        {
        }
        else if (key == "press" && ParsePart(value, &window->pressed))
        {
        }
        else if (key == "argb" && equals == std::string::npos)
        {
            window->argb = true;
        }
        else if (key == "fill" && value.size() == 6)
        {
            uint32_t color = 0;
            for (const char letter : value)
            {
                if (HexValue(letter) < 0)
                {
                    return false;
                }
                color = color << 4 | static_cast<uint32_t>(HexValue(letter));
            }
            window->has_fill = true;
            window->fill = color;
        }
        else if (key == "buffer" && equals != std::string::npos)
        {
            const std::vector<std::string> size = Split(value, 'x');
            int32_t width = 0;
            int32_t height = 0;
            if (size.size() != 2 || !ParseNumber(size[0], 0, SizeLimit, &width) ||
                !ParseNumber(size[1], 0, SizeLimit, &height))
            {
                return false;
            }
            window->has_buffer = true;
            window->buffer = {width, height};
        }
        else
        {
            return false;
        }
    }
    return true;
}

// One `frame` line, after the key.
bool ParseWindow(const std::string& rest, SceneWindow* window)
{
    // N RECT ZONE WS FLAGS, then APP and, after one more space, the title.
    std::string fields[6];
    size_t position = 0;
    for (size_t index = 0; index < 5; ++index)
    {
        const size_t end = rest.find(' ', position);
        if (end == std::string::npos)
        {
            return false;
        }
        fields[index] = rest.substr(position, end - position);
        position = end + 1;
    }
    std::string title_text;
    const size_t app_end = rest.find(' ', position);
    if (app_end == std::string::npos)
    {
        fields[5] = rest.substr(position);
    }
    else
    {
        fields[5] = rest.substr(position, app_end - position);
        title_text = rest.substr(app_end + 1);
    }

    int32_t number = 0;
    if (!ParseNumber(fields[0], 1, INT32_MAX, &number))
    {
        return false;
    }
    window->id = static_cast<uint32_t>(number);
    const std::vector<std::string> rectangle = Split(fields[1], ',');
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    if (rectangle.size() != 4 ||
        !ParseNumber(rectangle[0], -CoordinateLimit, CoordinateLimit, &x) ||
        !ParseNumber(rectangle[1], -CoordinateLimit, CoordinateLimit, &y) ||
        !ParseNumber(rectangle[2], 0, SizeLimit, &width) ||
        !ParseNumber(rectangle[3], 0, SizeLimit, &height))
    {
        return false;
    }
    window->frame = {x, y, width, height};
    int32_t workspace = 0;
    std::string app;
    if (!ParseZone(fields[2], &window->zone) || !ParseNumber(fields[3], 1, 9, &workspace) ||
        !ParseFlags(fields[4], window) || (fields[5] != "-" && !Unescape(fields[5], &app)) ||
        !Unescape(title_text, &window->title) || window->title.size() > TitleLimit)
    {
        return false;
    }
    window->workspace = static_cast<uint32_t>(workspace);
    window->app = app;
    return true;
}

} // namespace

namespace
{

const char* const LayerKinds[] = {"",        "desktop", "dock",  "bar",
                                  "popover", "notice",  "modal", "lock"};

bool ParseRectangle(const std::string& text, Wm::Rectangle* rectangle)
{
    const std::vector<std::string> fields = Split(text, ',');
    return fields.size() == 4 &&
           ParseNumber(fields[0], -CoordinateLimit, CoordinateLimit, &rectangle->x) &&
           ParseNumber(fields[1], -CoordinateLimit, CoordinateLimit, &rectangle->y) &&
           ParseNumber(fields[2], 0, SizeLimit, &rectangle->width) &&
           ParseNumber(fields[3], 0, SizeLimit, &rectangle->height);
}

std::string FormatRectangle(const Wm::Rectangle& rectangle)
{
    return std::to_string(rectangle.x) + "," + std::to_string(rectangle.y) + "," +
           std::to_string(rectangle.width) + "," + std::to_string(rectangle.height);
}

bool ParseLayer(const std::string& rest, SceneLayer* layer)
{
    const std::vector<std::string> fields = Split(rest, ' ');
    int32_t number = 0;
    if (fields.size() != 5 || !ParseNumber(fields[0], 1, INT32_MAX, &number) ||
        !ParseRectangle(fields[2], &layer->buffer) || !ParseRectangle(fields[3], &layer->box))
    {
        return false;
    }
    layer->id = static_cast<uint32_t>(number);
    layer->kind = 0;
    for (uint32_t kind = Wire::LayerDesktop; kind <= Wire::LayerLock; ++kind)
    {
        if (fields[1] == LayerKinds[kind])
        {
            layer->kind = kind;
        }
    }
    if (layer->kind == 0)
    {
        return false;
    }
    if (fields[4] == "-")
    {
        return true;
    }
    for (const std::string& flag : Split(fields[4], ','))
    {
        int32_t value = 0;
        if (flag == "dismissable")
        {
            layer->flags |= Wire::LayerDismissable;
        }
        else if (flag == "noinput")
        {
            layer->flags |= Wire::LayerNoInput;
        }
        else if (flag == "hides")
        {
            layer->flags |= Wire::LayerHidesInViews;
        }
        else if (flag.compare(0, 6, "scrim=") == 0 && flag.size() == 14)
        {
            uint32_t color = 0;
            for (size_t index = 6; index < flag.size(); ++index)
            {
                const int digit = HexValue(flag[index]);
                if (digit < 0)
                {
                    return false;
                }
                color = color << 4 | static_cast<uint32_t>(digit);
            }
            layer->flags |= Wire::LayerScrim;
            layer->scrim = color;
        }
        else if (flag.compare(0, 9, "keyboard=") == 0 && ParseNumber(flag.substr(9), 0, 2, &value))
        {
            layer->keyboard = static_cast<uint32_t>(value);
        }
        else if (flag.compare(0, 10, "exclusive=") == 0 &&
                 ParseNumber(flag.substr(10), 0, Wire::MaxLayerExclusive, &value))
        {
            layer->exclusive = static_cast<uint32_t>(value);
        }
        else
        {
            return false;
        }
    }
    return true;
}

std::string FormatLayer(const SceneLayer& layer)
{
    std::string flags;
    const auto add = [&flags](const std::string& flag)
    { flags += (flags.empty() ? "" : ",") + flag; };
    if ((layer.flags & Wire::LayerDismissable) != 0)
    {
        add("dismissable");
    }
    if ((layer.flags & Wire::LayerNoInput) != 0)
    {
        add("noinput");
    }
    if ((layer.flags & Wire::LayerHidesInViews) != 0)
    {
        add("hides");
    }
    if ((layer.flags & Wire::LayerScrim) != 0)
    {
        static const char Digits[] = "0123456789abcdef";
        std::string color = "scrim=";
        for (int shift = 28; shift >= 0; shift -= 4)
        {
            color += Digits[(layer.scrim >> shift) & 15U];
        }
        add(color);
    }
    if (layer.keyboard != 0)
    {
        add("keyboard=" + std::to_string(layer.keyboard));
    }
    if (layer.exclusive != 0)
    {
        add("exclusive=" + std::to_string(layer.exclusive));
    }
    return "layer " + std::to_string(layer.id) + " " + LayerKinds[layer.kind] + " " +
           FormatRectangle(layer.buffer) + " " + FormatRectangle(layer.box) + " " +
           (flags.empty() ? "-" : flags) + "\n";
}

} // namespace

const char* PointerNameOf(UI::PointerId pointer)
{
    switch (pointer)
    {
    case UI::PointerId::Link:
        return "pointer";
    case UI::PointerId::Text:
        return "text";
    case UI::PointerId::Working:
        return "progress";
    case UI::PointerId::Busy:
        return "wait";
    case UI::PointerId::Move:
        return "grab";
    case UI::PointerId::Moving:
        return "grabbing";
    case UI::PointerId::ResizeVertical:
        return "ns";
    case UI::PointerId::ResizeHorizontal:
        return "ew";
    case UI::PointerId::ResizeNwse:
        return "nwse";
    case UI::PointerId::ResizeNesw:
        return "nesw";
    case UI::PointerId::NotAllowed:
        return "no";
    case UI::PointerId::Precise:
        return "cross";
    case UI::PointerId::Arrow:
        break;
    }
    return "";
}

const char* ZoneName(Wm::Zone zone)
{
    for (const ZoneEntry& entry : Zones)
    {
        if (entry.zone == zone)
        {
            return entry.name;
        }
    }
    return "none";
}

bool ParseZone(const std::string& text, Wm::Zone* zone)
{
    for (const ZoneEntry& entry : Zones)
    {
        if (text == entry.name)
        {
            *zone = entry.zone;
            return true;
        }
    }
    return false;
}

const char* PartName(Wm::Part part)
{
    for (const PartEntry& entry : Parts)
    {
        if (entry.part == part)
        {
            return entry.name;
        }
    }
    return "none";
}

bool ParsePart(const std::string& text, Wm::Part* part)
{
    for (const PartEntry& entry : Parts)
    {
        if (text == entry.name)
        {
            *part = entry.part;
            return true;
        }
    }
    return false;
}

std::string EscapeTitle(const std::string& text)
{
    return Escape(text, false);
}

std::string EscapeApp(const std::string& text)
{
    if (text.empty())
    {
        return "-";
    }
    return text == "-" ? "\\x2d" : Escape(text, true);
}

bool ParseSceneFile(const std::string& text, SceneFile* file, std::string* error)
{
    auto fail = [error](size_t line, const char* message)
    {
        if (error != nullptr)
        {
            *error = "line " + std::to_string(line) + ": " + message;
        }
        return false;
    };
    if (text.size() > SceneFile::MaximumTextBytes)
    {
        return fail(0, "the text is too long");
    }
    SceneFile result;
    size_t line_number = 0;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        start = end + 1;
        ++line_number;
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        const size_t space = line.find(' ');
        const std::string key = line.substr(0, space);
        const std::string rest = space == std::string::npos ? "" : line.substr(space + 1);
        if (key == "frame")
        {
            SceneWindow window;
            if (result.windows.size() >= SceneFile::MaximumWindows)
            {
                return fail(line_number, "too many windows");
            }
            if (!ParseWindow(rest, &window))
            {
                return fail(line_number, "not a window line");
            }
            for (const SceneWindow& other : result.windows)
            {
                if (other.id == window.id)
                {
                    return fail(line_number, "a window number used twice");
                }
            }
            result.windows.push_back(std::move(window));
        }
        else if (key == "menu")
        {
            const std::vector<std::string> fields = Split(rest, ' ');
            const std::vector<std::string> place =
                fields.size() == 6 ? Split(fields[1], ',') : std::vector<std::string>();
            int32_t window = 0;
            int32_t workspaces = 0;
            SceneMenu menu;
            if (fields.size() != 6 || place.size() != 2 || result.has_menu ||
                !ParseNumber(fields[0], 1, INT32_MAX, &window) ||
                !ParseNumber(place[0], -CoordinateLimit, CoordinateLimit, &menu.x) ||
                !ParseNumber(place[1], -CoordinateLimit, CoordinateLimit, &menu.y) ||
                !ParseNumber(fields[2], -1, 1000, &menu.selected) ||
                !ParseNumber(fields[3], 0, 100000, &menu.scroll) ||
                !ParseNumber(fields[4], 1, 9, &workspaces) ||
                (fields[5] != "-" && fields[5] != "forcequit"))
            {
                return fail(line_number, "not a menu");
            }
            menu.window = static_cast<uint32_t>(window);
            menu.workspaces = static_cast<uint32_t>(workspaces);
            menu.force_quit = fields[5] == "forcequit";
            result.has_menu = true;
            result.menu = menu;
        }
        else if (key == "switcher")
        {
            const std::vector<std::string> fields = Split(rest, ' ');
            const std::vector<std::string> numbers =
                fields.size() == 3 ? Split(fields[2], ',') : std::vector<std::string>();
            SceneSwitcher switcher;
            if (fields.size() != 3 || result.has_switcher || numbers.empty() ||
                numbers.size() > SceneFile::MaximumWindows ||
                !ParseNumber(fields[0], 0, 1000, &switcher.selected) ||
                !ParseNumber(fields[1], 0, 100000, &switcher.scroll) ||
                static_cast<size_t>(switcher.selected) >= numbers.size())
            {
                return fail(line_number, "not a switcher");
            }
            for (const std::string& number : numbers)
            {
                int32_t window = 0;
                if (!ParseNumber(number, 1, INT32_MAX, &window) ||
                    std::find(switcher.windows.begin(), switcher.windows.end(),
                              static_cast<uint32_t>(window)) != switcher.windows.end())
                {
                    return fail(line_number, "not a switcher");
                }
                switcher.windows.push_back(static_cast<uint32_t>(window));
            }
            result.has_switcher = true;
            result.switcher = std::move(switcher);
        }
        else if (key == "overview")
        {
            const std::vector<std::string> fields = Split(rest, ' ');
            SceneOverview overview;
            int32_t workspaces = 0;
            if (fields.size() < 4 || fields.size() > 7 || result.has_overview ||
                !ParseNumber(fields[0], 0, 100000, &overview.scroll) ||
                !ParseNumber(fields[1], 0, 100000, &overview.strip_scroll) ||
                !ParseNumber(fields[2], 1, 9, &workspaces))
            {
                return fail(line_number, "not an overview");
            }
            bool has_hover = false;
            bool has_focus = false;
            bool has_drag = false;
            for (size_t extra = 4; extra < fields.size(); ++extra)
            {
                const std::string& field = fields[extra];
                bool good = false;
                if (field.compare(0, 6, "hover=") == 0 && !has_hover)
                {
                    has_hover = true;
                    good = ParseTarget(field.substr(6), true, &overview.hover);
                }
                else if (field.compare(0, 6, "focus=") == 0 && !has_focus)
                {
                    has_focus = true;
                    good = ParseTarget(field.substr(6), false, &overview.focus);
                }
                else if (field.compare(0, 5, "drag=") == 0 && !has_drag)
                {
                    has_drag = true;
                    const std::vector<std::string> drag = Split(field.substr(5), ',');
                    int32_t window = 0;
                    good =
                        drag.size() == 3 && ParseNumber(drag[0], 1, INT32_MAX, &window) &&
                        ParseNumber(drag[1], -CoordinateLimit, CoordinateLimit, &overview.drag_x) &&
                        ParseNumber(drag[2], -CoordinateLimit, CoordinateLimit, &overview.drag_y);
                    overview.drag_window = static_cast<uint32_t>(window);
                }
                if (!good)
                {
                    return fail(line_number, "not an overview");
                }
            }
            overview.workspaces = static_cast<uint32_t>(workspaces);
            const std::vector<std::string> numbers =
                fields[3] == "-" ? std::vector<std::string>() : Split(fields[3], ',');
            if ((fields[3] != "-" && numbers.empty()) || numbers.size() > SceneFile::MaximumWindows)
            {
                return fail(line_number, "not an overview");
            }
            for (const std::string& number : numbers)
            {
                int32_t window = 0;
                if (!ParseNumber(number, 1, INT32_MAX, &window) ||
                    std::find(overview.windows.begin(), overview.windows.end(),
                              static_cast<uint32_t>(window)) != overview.windows.end())
                {
                    return fail(line_number, "not an overview");
                }
                overview.windows.push_back(static_cast<uint32_t>(window));
            }
            result.has_overview = true;
            result.overview = std::move(overview);
        }
        else if (key == "preview")
        {
            const std::vector<std::string> fields = Split(rest, ',');
            Wm::Rectangle zone{0, 0, 0, 0};
            if (fields.size() != 4 || result.has_preview ||
                !ParseNumber(fields[0], -CoordinateLimit, CoordinateLimit, &zone.x) ||
                !ParseNumber(fields[1], -CoordinateLimit, CoordinateLimit, &zone.y) ||
                !ParseNumber(fields[2], 0, SizeLimit, &zone.width) ||
                !ParseNumber(fields[3], 0, SizeLimit, &zone.height))
            {
                return fail(line_number, "not a preview");
            }
            result.has_preview = true;
            result.preview = zone;
        }
        else if (key == "layer")
        {
            SceneLayer layer;
            if (result.layers.size() >= SceneFile::MaximumLayers)
            {
                return fail(line_number, "too many layers");
            }
            if (!ParseLayer(rest, &layer))
            {
                return fail(line_number, "not a layer line");
            }
            for (const SceneLayer& other : result.layers)
            {
                if (other.id == layer.id)
                {
                    return fail(line_number, "a layer number used twice");
                }
            }
            result.layers.push_back(layer);
        }
        else if (key == "theme")
        {
            const std::vector<std::string> names = Split(rest, ' ');
            if (names.empty() || names.size() > 2 ||
                !UI::ParseThemeId(names[0].c_str(), &result.theme) ||
                (names.size() == 2 && !UI::ParseAccentId(names[1].c_str(), &result.accent)))
            {
                return fail(line_number, "not a theme");
            }
            result.has_theme = true;
        }
        else if (key == "buttons" && (rest == "left" || rest == "right"))
        {
            result.buttons = rest == "left" ? Wm::ButtonLayout::Left : Wm::ButtonLayout::Right;
        }
        else if (key == "reserve")
        {
            const std::vector<std::string> sides = Split(rest, ',');
            Wm::Reserved reserved;
            if (sides.size() != 4 || !ParseNumber(sides[0], 0, SizeLimit, &reserved.top) ||
                !ParseNumber(sides[1], 0, SizeLimit, &reserved.right) ||
                !ParseNumber(sides[2], 0, SizeLimit, &reserved.bottom) ||
                !ParseNumber(sides[3], 0, SizeLimit, &reserved.left))
            {
                return fail(line_number, "not four reserved sides");
            }
            result.reserve = reserved;
        }
        else if (key == "workspace")
        {
            int32_t workspace = 0;
            if (!ParseNumber(rest, 1, 9, &workspace))
            {
                return fail(line_number, "not a workspace");
            }
            result.workspace = static_cast<uint32_t>(workspace);
        }
        else if (key == "pointer")
        {
            const std::vector<std::string> fields = Split(rest, ',');
            if ((fields.size() != 2 && fields.size() != 3) ||
                !ParseNumber(fields[0], -CoordinateLimit, CoordinateLimit, &result.pointer_x) ||
                !ParseNumber(fields[1], -CoordinateLimit, CoordinateLimit, &result.pointer_y))
            {
                return fail(line_number, "not a pointer");
            }
            result.pointer_name = fields.size() == 3 ? fields[2] : "";
            result.has_pointer = true;
        }
        else
        {
            return fail(line_number, "an unknown line");
        }
    }
    if (result.has_menu)
    {
        bool found = false;
        for (const SceneWindow& window : result.windows)
        {
            found = found || window.id == result.menu.window;
        }
        if (!found)
        {
            return fail(0, "a menu of a window that is not listed");
        }
    }
    if (result.has_switcher)
    {
        for (const uint32_t listed : result.switcher.windows)
        {
            const bool found =
                std::any_of(result.windows.begin(), result.windows.end(),
                            [listed](const SceneWindow& window) { return window.id == listed; });
            if (!found)
            {
                return fail(0, "a switcher of a window that is not listed");
            }
        }
    }
    if (result.has_overview)
    {
        if (result.has_menu || result.has_switcher)
        {
            return fail(0, "an overview with a menu or a switcher");
        }
        for (const uint32_t listed : result.overview.windows)
        {
            const bool found =
                std::any_of(result.windows.begin(), result.windows.end(),
                            [listed](const SceneWindow& window) { return window.id == listed; });
            if (!found)
            {
                return fail(0, "an overview of a window that is not listed");
            }
        }
        const SceneOverview& overview = result.overview;
        const auto in_grid = [&overview](const Wm::OverviewTarget& target)
        {
            switch (target.kind)
            {
            case Wm::OverviewKind::Window:
            case Wm::OverviewKind::Close:
                return std::find(overview.windows.begin(), overview.windows.end(), target.id) !=
                       overview.windows.end();
            case Wm::OverviewKind::Space:
                return target.id <= overview.workspaces;
            case Wm::OverviewKind::Remove:
                return overview.workspaces > 1 && target.id <= overview.workspaces;
            case Wm::OverviewKind::Add:
                return overview.workspaces < 9;
            case Wm::OverviewKind::None:
                break;
            }
            return true;
        };
        if (!in_grid(overview.hover) || !in_grid(overview.focus) ||
            (overview.drag_window != 0 &&
             !in_grid({Wm::OverviewKind::Window, overview.drag_window})))
        {
            return fail(0, "an overview mark on something it does not list");
        }
    }
    *file = std::move(result);
    return true;
}

std::string FormatSceneFile(const SceneFile& file)
{
    std::string text;
    if (file.has_theme)
    {
        text += std::string("theme ") + UI::ThemeIdName(file.theme);
        if (file.accent != UI::AccentId::Default)
        {
            text += std::string(" ") + UI::AccentIdName(file.accent);
        }
        text += '\n';
    }
    text += file.buttons == Wm::ButtonLayout::Left ? "buttons left\n" : "buttons right\n";
    text += "reserve " + std::to_string(file.reserve.top) + "," +
            std::to_string(file.reserve.right) + "," + std::to_string(file.reserve.bottom) + "," +
            std::to_string(file.reserve.left) + "\n";
    text += "workspace " + std::to_string(file.workspace) + "\n";
    if (file.has_pointer)
    {
        text += "pointer " + std::to_string(file.pointer_x) + "," + std::to_string(file.pointer_y);
        if (!file.pointer_name.empty())
        {
            text += "," + file.pointer_name;
        }
        text += '\n';
    }
    for (const SceneWindow& window : file.windows)
    {
        std::string flags;
        auto flag = [&flags](const std::string& item)
        { flags += flags.empty() ? item : "," + item; };
        if (window.focused)
        {
            flag("focused");
        }
        if (window.minimized)
        {
            flag("minimized");
        }
        if (window.hovered != Wm::Part::None)
        {
            flag(std::string("hover=") + PartName(window.hovered));
        }
        if (window.pressed != Wm::Part::None)
        {
            flag(std::string("press=") + PartName(window.pressed));
        }
        if (window.has_fill)
        {
            static const char Digits[] = "0123456789abcdef";
            std::string color;
            for (int shift = 20; shift >= 0; shift -= 4)
            {
                color += Digits[(window.fill >> shift) & 15];
            }
            flag("fill=" + color);
        }
        if (window.has_buffer)
        {
            flag("buffer=" + std::to_string(window.buffer.width) + "x" +
                 std::to_string(window.buffer.height));
        }
        if (window.argb)
        {
            flag("argb");
        }
        text += "frame " + std::to_string(window.id) + " " + std::to_string(window.frame.x) + "," +
                std::to_string(window.frame.y) + "," + std::to_string(window.frame.width) + "," +
                std::to_string(window.frame.height) + " " + ZoneName(window.zone) + " " +
                std::to_string(window.workspace) + " " + (flags.empty() ? "-" : flags) + " " +
                EscapeApp(window.app) + " " + EscapeTitle(window.title) + "\n";
    }
    if (file.has_menu)
    {
        text += "menu " + std::to_string(file.menu.window) + " " + std::to_string(file.menu.x) +
                "," + std::to_string(file.menu.y) + " " + std::to_string(file.menu.selected) + " " +
                std::to_string(file.menu.scroll) + " " + std::to_string(file.menu.workspaces) +
                " " + (file.menu.force_quit ? "forcequit" : "-") + "\n";
    }
    if (file.has_switcher)
    {
        text += "switcher " + std::to_string(file.switcher.selected) + " " +
                std::to_string(file.switcher.scroll) + " ";
        for (size_t index = 0; index < file.switcher.windows.size(); ++index)
        {
            text += (index == 0 ? "" : ",") + std::to_string(file.switcher.windows[index]);
        }
        text += '\n';
    }
    if (file.has_overview)
    {
        text += "overview " + std::to_string(file.overview.scroll) + " " +
                std::to_string(file.overview.strip_scroll) + " " +
                std::to_string(file.overview.workspaces) + " ";
        if (file.overview.windows.empty())
        {
            text += '-';
        }
        for (size_t index = 0; index < file.overview.windows.size(); ++index)
        {
            text += (index == 0 ? "" : ",") + std::to_string(file.overview.windows[index]);
        }
        if (file.overview.hover.kind != Wm::OverviewKind::None)
        {
            text += " hover=" + FormatTarget(file.overview.hover);
        }
        if (file.overview.focus.kind != Wm::OverviewKind::None)
        {
            text += " focus=" + FormatTarget(file.overview.focus);
        }
        if (file.overview.drag_window != 0)
        {
            text += " drag=" + std::to_string(file.overview.drag_window) + "," +
                    std::to_string(file.overview.drag_x) + "," +
                    std::to_string(file.overview.drag_y);
        }
        text += '\n';
    }
    if (file.has_preview)
    {
        text += "preview " + std::to_string(file.preview.x) + "," + std::to_string(file.preview.y) +
                "," + std::to_string(file.preview.width) + "," +
                std::to_string(file.preview.height) + "\n";
    }
    for (const SceneLayer& layer : file.layers)
    {
        text += FormatLayer(layer);
    }
    return text;
}

} // namespace FeatherOS::Desktop
