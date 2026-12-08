#include "user/wintest_layer.h"

#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/layer.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/client/test_pattern.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Wintest
{

namespace
{

namespace D = FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;
namespace Wire = FeatherOS::Desktop::Wire;

constexpr int ConnectTimeoutMs = 5000;
constexpr int StopPollMs = 100;
constexpr size_t MaxSpecs = 8;

struct Spec
{
    std::string name;
    Wire::SetLayer placement = {};
    uint32_t width = 0;
    uint32_t height = 0;
    // The buffer is transparent, so that the picture is the windows' alone.
    bool clear = false;
    // The layer asks for the keyboard at its Nth press, 0 for never (it needs keyboard=1).
    uint32_t focus_press = 0;
};

struct Update
{
    std::string name;
    std::string text;
};

struct LayerRequest
{
    std::string text;
    uint32_t default_kind;
};

struct Options
{
    std::vector<LayerRequest> layers;
    std::vector<Update> updates;
    std::vector<std::string> destroys;
    const char* stop_file = nullptr;
    // A press on this layer ends the program.
    std::string stop_on_press;
};

const char* const LayerNames[] = {"",        "desktop", "dock",  "bar",
                                  "popover", "notice",  "modal", "lock"};

bool ParseNumbers(const char* text, int32_t* values, size_t count, char separator)
{
    for (size_t index = 0; index < count; ++index)
    {
        char* end = nullptr;
        const long value = strtol(text, &end, 10);
        if (end == text || (index + 1 < count && *end != separator) ||
            (index + 1 == count && *end != '\0'))
        {
            return false;
        }
        values[index] = static_cast<int32_t>(value);
        text = end + 1;
    }
    return true;
}

bool ApplyKey(Spec* spec, const std::string& key, const std::string& value)
{
    Wire::SetLayer& placement = spec->placement;
    if (key == "layer")
    {
        for (uint32_t index = 1; index <= Wire::LayerLock; ++index)
        {
            if (value == LayerNames[index])
            {
                placement.layer = index;
                return true;
            }
        }
        return false;
    }
    if (key == "edges")
    {
        placement.edges = 0;
        for (const char letter : value)
        {
            const char* const found = strchr("ltrb", letter);
            if (found == nullptr || letter == '\0')
            {
                return false;
            }
            placement.edges |= 1U << static_cast<uint32_t>(found - "ltrb");
        }
        return true;
    }
    if (key == "margin")
    {
        return ParseNumbers(value.c_str(), placement.margin, 4, '/');
    }
    if (key == "inset")
    {
        return ParseNumbers(value.c_str(), placement.inset, 4, '/');
    }
    if (key == "size")
    {
        int32_t size[2] = {};
        if (!ParseNumbers(value.c_str(), size, 2, 'x') || size[0] < 0 || size[1] < 0)
        {
            return false;
        }
        spec->width = static_cast<uint32_t>(size[0]);
        spec->height = static_cast<uint32_t>(size[1]);
        return true;
    }
    unsigned long long number = 0;
    if (key == "exclusive" || key == "keyboard" || key == "focus")
    {
        if (!FeatherOS::User::ParseUnsigned(value.c_str(), &number) || number > 1000)
        {
            return false;
        }
        uint32_t& target = key == "exclusive"  ? placement.exclusive
                           : key == "keyboard" ? placement.keyboard
                                               : spec->focus_press;
        target = static_cast<uint32_t>(number);
        return true;
    }
    if (key == "draw")
    {
        if (value != "clear" && value != "pattern")
        {
            return false;
        }
        spec->clear = value == "clear";
        return true;
    }
    if (key == "scrim")
    {
        char* end = nullptr;
        placement.scrim = static_cast<uint32_t>(strtoul(value.c_str(), &end, 16));
        return end != value.c_str() && *end == '\0';
    }
    if (key == "flags")
    {
        placement.flags = 0;
        size_t start = 0;
        while (start <= value.size())
        {
            const size_t end = value.find('+', start);
            const std::string flag = value.substr(start, end - start);
            if (flag == "dismissable")
            {
                placement.flags |= Wire::LayerDismissable;
            }
            else if (flag == "noinput")
            {
                placement.flags |= Wire::LayerNoInput;
            }
            else if (flag == "scrim")
            {
                placement.flags |= Wire::LayerScrim;
            }
            else if (flag == "hides")
            {
                placement.flags |= Wire::LayerHidesInViews;
            }
            else if (!flag.empty())
            {
                return false;
            }
            if (end == std::string::npos)
            {
                break;
            }
            start = end + 1;
        }
        return true;
    }
    return false;
}

// "key=value,key=value": the keys of --layer.
bool ApplyKeys(Spec* spec, const std::string& text)
{
    size_t start = 0;
    while (start < text.size())
    {
        size_t end = text.find(',', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string pair = text.substr(start, end - start);
        const size_t equals = pair.find('=');
        if (equals == std::string::npos ||
            !ApplyKey(spec, pair.substr(0, equals), pair.substr(equals + 1)))
        {
            return false;
        }
        start = end + 1;
    }
    return true;
}

bool SplitName(const std::string& text, std::string* name, std::string* rest)
{
    const size_t colon = text.find(':');
    if (colon == std::string::npos || colon == 0)
    {
        return false;
    }
    *name = text.substr(0, colon);
    *rest = text.substr(colon + 1);
    return true;
}

class Shell final : public D::Listener
{
public:
    Shell(const Options& options, D::Connection* connection)
        : m_options(options), m_connection(connection)
    {
    }

    bool Setup();
    int Run();

    void OnConfigure(D::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnFrame(D::Window* window, uint32_t time_ms) override;
    void OnPointerEnter(D::Window* window, int32_t x, int32_t y) override;
    void OnPointerLeave(D::Window* window) override;
    void OnPointerMotion(D::Window* window, int32_t x, int32_t y, uint32_t time_ms) override;
    void OnPointerButton(D::Window* window, uint32_t button, bool pressed, uint32_t time_ms,
                         uint32_t modifiers) override;
    void OnKeyEnter(D::Window* window, uint32_t modifiers) override;
    void OnKeyLeave(D::Window* window) override;
    void OnKey(D::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
               uint32_t time_ms) override;
    void OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text) override;

private:
    struct Entry
    {
        Spec spec;
        uint32_t presses = 0;
        D::LayerSurface layer;
        bool presented = false;
        bool redraw = false;
        bool gone = false;
    };

    Entry* Find(const std::string& name);
    Entry* Of(const D::Window* window);
    bool Draw(Entry* entry);
    void Say(const Entry* entry, const char* format, ...) __attribute__((format(printf, 3, 4)));
    void FollowUps();

    Options m_options;
    D::Connection* m_connection;
    std::vector<std::unique_ptr<Entry>> m_entries;
    bool m_followed = false;
    bool m_done = false;
    // Ends without destroying its layers, as a shell that was killed does.
    bool m_died = false;
};

void Shell::Say(const Entry* entry, const char* format, ...)
{
    printf("wintest layer %s: ", entry != nullptr ? entry->spec.name.c_str() : "-");
    va_list arguments;
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    putchar('\n');
    fflush(stdout);
}

Shell::Entry* Shell::Find(const std::string& name)
{
    for (const auto& entry : m_entries)
    {
        if (entry->spec.name == name)
        {
            return entry.get();
        }
    }
    return nullptr;
}

Shell::Entry* Shell::Of(const D::Window* window)
{
    for (const auto& entry : m_entries)
    {
        if (entry->layer.Surface() == window)
        {
            return entry.get();
        }
    }
    return nullptr;
}

bool Shell::Draw(Entry* entry)
{
    D::Window* window = entry->layer.Surface();
    if (window == nullptr)
    {
        return false;
    }
    G::Region stale;
    G::Surface* surface = window->BeginDraw(&stale);
    if (surface == nullptr)
    {
        return false;
    }
    if (entry->spec.clear)
    {
        surface->FillRectangle(0, 0, surface->Width(), surface->Height(), 0);
    }
    else
    {
        D::DrawTestPattern(surface, D::TestPatternSeed(entry->spec.name.c_str()));
    }
    window->RequestFrame();
    return window->EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
}

bool Shell::Setup()
{
    for (const LayerRequest& request : m_options.layers)
    {
        const std::string& text = request.text;
        if (m_entries.size() >= MaxSpecs)
        {
            return false;
        }
        auto entry = std::make_unique<Entry>();
        std::string rest;
        // A name that is a kind's gives the kind, so that a command line stays short.
        entry->spec.placement.layer = request.default_kind;
        for (uint32_t kind = Wire::LayerDesktop; kind <= Wire::LayerLock; ++kind)
        {
            if (text.compare(0, strlen(LayerNames[kind]) + 1,
                             std::string(LayerNames[kind]) + ":") == 0)
            {
                entry->spec.placement.layer = kind;
            }
        }
        if (!SplitName(text, &entry->spec.name, &rest) || !ApplyKeys(&entry->spec, rest))
        {
            printf("wintest: bad --layer %s\n", text.c_str());
            return false;
        }
        Spec& spec = entry->spec;
        const Wire::SetLayer& placement = spec.placement;
        // A zero side of the size is what the output leaves between the margins, where the
        // placement names both edges of the axis.
        const bool across = (placement.edges & (Wire::EdgeLeft | Wire::EdgeRight)) ==
                            (Wire::EdgeLeft | Wire::EdgeRight);
        const bool down = (placement.edges & (Wire::EdgeTop | Wire::EdgeBottom)) ==
                          (Wire::EdgeTop | Wire::EdgeBottom);
        const int64_t wide = int64_t{m_connection->OutputWidth()} - placement.margin[0] -
                             placement.margin[2] + placement.inset[0] + placement.inset[2];
        const int64_t high = int64_t{m_connection->OutputHeight()} - placement.margin[1] -
                             placement.margin[3] + placement.inset[1] + placement.inset[3];
        if (spec.width == 0 && across && wide > 0)
        {
            spec.width = static_cast<uint32_t>(wide);
        }
        if (spec.height == 0 && down && high > 0)
        {
            spec.height = static_cast<uint32_t>(high);
        }
        if (!entry->layer.Open(m_connection, spec.width, spec.height, spec.placement))
        {
            printf("wintest: cannot open layer %s\n", spec.name.c_str());
            return false;
        }
        m_entries.push_back(std::move(entry));
    }
    for (const auto& entry : m_entries)
    {
        if (!Draw(entry.get()))
        {
            printf("wintest: cannot draw layer %s\n", entry->spec.name.c_str());
            return false;
        }
    }
    return true;
}

// Once every layer has been presented: the updates (a SetLayer and a commit with no buffer), then
// the layers to destroy.
void Shell::FollowUps()
{
    for (const auto& entry : m_entries)
    {
        if (!entry->presented)
        {
            return;
        }
    }
    if (m_followed)
    {
        return;
    }
    m_followed = true;
    for (const Update& update : m_options.updates)
    {
        Entry* entry = Find(update.name);
        if (entry == nullptr)
        {
            continue;
        }
        Spec changed = entry->spec;
        if (!ApplyKeys(&changed, update.text) || !entry->layer.Place(changed.placement, true))
        {
            Say(entry, "update refused");
            continue;
        }
        entry->spec = changed;
        Say(entry, "updated");
    }
    for (const std::string& name : m_options.destroys)
    {
        Entry* entry = Find(name);
        if (entry != nullptr)
        {
            entry->layer.Destroy();
            entry->gone = true;
            Say(entry, "destroyed");
        }
    }
}

int Shell::Run()
{
    m_connection->SetListener(this);
    if (!m_connection->Open("wintest-layer"))
    {
        printf("wintest: cannot open the connection\n");
        return 1;
    }
    if (!Setup())
    {
        return 1;
    }
    while (!m_done)
    {
        if (m_connection->Dispatch(m_options.stop_file != nullptr ? StopPollMs : -1) < 0)
        {
            break;
        }
        for (const auto& entry : m_entries)
        {
            if (entry->redraw && !entry->gone && Draw(entry.get()))
            {
                entry->redraw = false;
            }
        }
        if (m_options.stop_file != nullptr && access(m_options.stop_file, F_OK) == 0)
        {
            unlink(m_options.stop_file);
            Say(nullptr, "stopping");
            m_done = true;
        }
    }
    if (m_died)
    {
        // The compositor must see the connection end with the layers still mapped (the grace of
        // 1.3), not a shell that took them down.
        _exit(0);
    }
    m_connection->Flush(1000);
    return 0;
}

void Shell::OnConfigure(D::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                        uint32_t state)
{
    Entry* entry = Of(window);
    Say(entry, "configure %u %ux%u state %u", serial, width, height, state);
    if (entry == nullptr)
    {
        return;
    }
    // A zero side is the program's own.
    const uint32_t wanted_width = width != 0 ? width : window->Width();
    const uint32_t wanted_height = height != 0 ? height : window->Height();
    if ((wanted_width != window->Width() || wanted_height != window->Height()) &&
        window->Resize(wanted_width, wanted_height))
    {
        Say(entry, "resize %ux%u", wanted_width, wanted_height);
        entry->redraw = true;
    }
    window->Acknowledge(serial);
}

void Shell::OnFrame(D::Window* window, uint32_t)
{
    Entry* entry = Of(window);
    if (entry != nullptr && !entry->presented)
    {
        entry->presented = true;
        Say(entry, "presented");
        FollowUps();
    }
}

void Shell::OnPointerEnter(D::Window* window, int32_t x, int32_t y)
{
    Say(Of(window), "pointer enter %d %d", x, y);
}

void Shell::OnPointerLeave(D::Window* window)
{
    Say(Of(window), "pointer leave");
}

void Shell::OnPointerMotion(D::Window* window, int32_t x, int32_t y, uint32_t)
{
    Say(Of(window), "pointer motion %d %d", x, y);
}

void Shell::OnKeyEnter(D::Window* window, uint32_t)
{
    Say(Of(window), "key enter");
}

void Shell::OnKeyLeave(D::Window* window)
{
    Say(Of(window), "key leave");
}

void Shell::OnKey(D::Window* window, uint32_t code, uint32_t kind, uint32_t, uint32_t)
{
    static const char* const Kinds[] = {"release", "press", "repeat"};
    Say(Of(window), "key %u %s", code, kind < 3 ? Kinds[kind] : "?");
}

void Shell::OnPointerButton(D::Window* window, uint32_t button, bool pressed, uint32_t, uint32_t)
{
    Entry* entry = Of(window);
    Say(entry, "pointer button %u %s", button, pressed ? "press" : "release");
    if (pressed && entry != nullptr && ++entry->presses == entry->spec.focus_press)
    {
        entry->layer.Surface()->SetShellFocus(true);
        Say(entry, "asked for the keyboard");
    }
    if (pressed && entry != nullptr && entry->spec.name == m_options.stop_on_press)
    {
        Say(entry, "stopping");
        m_done = true;
        m_died = true;
    }
}

void Shell::OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text)
{
    if (reason == D::DisconnectReason::ServerError)
    {
        Say(nullptr, "error %u: %s", code, text);
    }
    else
    {
        Say(nullptr, "disconnected");
    }
    m_done = true;
}

} // namespace

const char LayerHelp[] =
    "Layer mode (design M42 1.3), for a process that holds the Shell role:\n"
    "  --layer NAME:KEY=VALUE,... opens a layer surface (repeat it, up to 8) and draws the test\n"
    "                       pattern of NAME. Keys: "
    "layer=desktop|dock|bar|popover|notice|modal|lock (a\n"
    "                       NAME that is one of these is the default, else bar),\n"
    "                       edges=letters of l t r b, margin=L/T/R/B, inset=L/T/R/B, size=WxH (a "
    "0\n"
    "                       side spans the output on an axis with both edges), exclusive=N,\n"
    "                       keyboard=0|1|2, flags=dismissable+noinput+scrim+hides, "
    "scrim=AARRGGBB,\n"
    "                       draw=clear|pattern (clear is transparent), focus=N (with keyboard=1: "
    "asks\n"
    "                       for the keyboard at the Nth press on the layer).\n"
    "  --lock-layer NAME:KEY=VALUE,... the same with layer=lock as the default: the lock's\n"
    "                       layer, which only the process granted the Lock role may have (M43 "
    "1.2).\n"
    "  --update NAME:KEY=VALUE,...  once every layer is presented, a new SetLayer and a commit\n"
    "                       with no buffer; --destroy NAME then destroys the layer.\n"
    "  --stop-file PATH     ends once the file exists; --stop-on-press NAME ends at the first "
    "press\n"
    "                       on that layer, with 'stopping', without destroying its layers.\n"
    "It prints 'wintest layer NAME: EVENT' for configure, resize, presented, pointer and key\n"
    "events, updated and destroyed.\n";

bool IsLayerMode(const char* flag)
{
    return strcmp(flag, "--layer") == 0 || strcmp(flag, "--lock-layer") == 0;
}

int RunLayer(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--layer") == 0 && i + 1 < argc)
        {
            options.layers.push_back({argv[++i], Wire::LayerBar});
        }
        else if (strcmp(argv[i], "--lock-layer") == 0 && i + 1 < argc)
        {
            options.layers.push_back({argv[++i], Wire::LayerLock});
        }
        else if (strcmp(argv[i], "--update") == 0 && i + 1 < argc)
        {
            Update update;
            if (!SplitName(argv[++i], &update.name, &update.text))
            {
                fputs("usage: wintest --layer NAME:KEY=VALUE,... [--update NAME:KEY=VALUE,...]\n",
                      stderr);
                return 1;
            }
            options.updates.push_back(update);
        }
        else if (strcmp(argv[i], "--destroy") == 0 && i + 1 < argc)
        {
            options.destroys.push_back(argv[++i]);
        }
        else if (strcmp(argv[i], "--stop-file") == 0 && i + 1 < argc)
        {
            options.stop_file = argv[++i];
        }
        else if (strcmp(argv[i], "--stop-on-press") == 0 && i + 1 < argc)
        {
            options.stop_on_press = argv[++i];
        }
        else
        {
            fputs("usage: wintest --layer NAME:KEY=VALUE,... [--update NAME:KEY=VALUE,...]\n",
                  stderr);
            return 1;
        }
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        printf("wintest: cannot connect: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    Shell shell(options, &connection);
    return shell.Run();
}

} // namespace FeatherOS::Wintest
