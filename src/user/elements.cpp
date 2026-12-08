#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/gallery.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

constexpr char Usage[] = "usage: elements [--still] [--log] [--bench] [--size WxH] [--delay MS]\n";
constexpr char Help[] =
    "usage: elements [--still] [--log] [--bench] [--size WxH] [--delay MS]\n"
    "Shows the toolkit's UI Elements in a window of the compositor: the prototype's twelve\n"
    "sections and a thirteenth with a table, an icon grid and a text area. --still holds\n"
    "animations (the caret, the switch, the indeterminate bar) at their end, whatever the\n"
    "desktop says, so that the window can be compared with `guirender elements`. --log prints\n"
    "one line per action as 'elements: <what>' ('activated Primary', 'entered Search files',\n"
    "'toggled Wi-Fi on', 'selected Week', 'changed Slider 42', 'menu opened', 'chose Rename',\n"
    "'dialog opened', 'dialog chose Replace', 'dialog cancelled', 'alert opened', 'toast shown',\n"
    "'edited Sample text', ...) and one for each control that takes the keyboard focus ('focus\n"
    "Button Show dialog'). --size gives the window's size, --delay the milliseconds before the\n"
    "program connects. A right press on the page, Shift+F10 and the Menu key open a menu. --bench\n"
    "prints the time of every frame ('frame N us A px') for 2.5 s at rest and while the page\n"
    "scrolls 30 notches down and back, then ends. The window closing ends the program.\n";

constexpr int ConnectTimeoutMs = 2000;

struct Options
{
    bool still = false;
    bool log = false;
    bool bench = false;
    uint32_t delay_ms = 0;
    UI::Size size = UI::GalleryWindowSize;
};

bool ParseSize(const char* text, UI::Size* size)
{
    char* end = nullptr;
    const long width = strtol(text, &end, 10);
    if (end == text || *end != 'x')
    {
        return false;
    }
    const char* rest = end + 1;
    const long height = strtol(rest, &end, 10);
    if (end == rest || *end != '\0' || width < 1 || height < 1 || width > 8192 || height > 8192)
    {
        return false;
    }
    *size = {static_cast<int32_t>(width), static_cast<int32_t>(height)};
    return true;
}

bool ParseOptions(int argc, char** argv, Options* options)
{
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--still") == 0)
        {
            options->still = true;
        }
        else if (strcmp(argv[i], "--log") == 0)
        {
            options->log = true;
        }
        else if (strcmp(argv[i], "--bench") == 0)
        {
            options->bench = true;
        }
        else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc &&
                 ParseSize(argv[i + 1], &options->size))
        {
            ++i;
        }
        else if (strcmp(argv[i], "--delay") == 0 && i + 1 < argc)
        {
            char* end = nullptr;
            const unsigned long delay = strtoul(argv[i + 1], &end, 10);
            if (end == argv[i + 1] || *end != '\0' || delay > 60000)
            {
                return false;
            }
            options->delay_ms = static_cast<uint32_t>(delay);
            ++i;
        }
        else
        {
            return false;
        }
    }
    return true;
}

int BenchPhase = 0;

int64_t MicrosecondsNow()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}

// Measurement: the frames of an idle window, then of the page scrolled 30 notches down and back.
void StartBench(UI::Application& application, UI::Window& window, UI::ScrollView* page)
{
    static int step = 0;
    window.AddTimer(2500,
                    [&application, &window, page]()
                    {
                        BenchPhase = 1;
                        window.AddRepeating(80,
                                            [&application, page]()
                                            {
                                                const int notch = step < 30 ? 48 : -48;
                                                page->ScrollBy(0, notch);
                                                if (++step == 60)
                                                {
                                                    BenchPhase = 2;
                                                    printf("elements: bench done\n");
                                                    fflush(stdout);
                                                    application.Quit();
                                                }
                                            });
                    });
}

} // namespace

int main(int argc, char** argv)
{
    const int64_t started = MicrosecondsNow();
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    Options options;
    if (!ParseOptions(argc, argv, &options))
    {
        fputs(Usage, stderr);
        return 1;
    }
    if (options.delay_ms != 0)
    {
        const timespec delay{static_cast<time_t>(options.delay_ms / 1000),
                             static_cast<long>(options.delay_ms % 1000) * 1000000};
        nanosleep(&delay, nullptr);
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "elements: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("elements"))
    {
        fprintf(stderr, "elements: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(options.still);
    UI::Window* window = application.OpenWindow("UI Elements", options.size);
    if (window == nullptr)
    {
        fprintf(stderr, "elements: cannot open a window\n");
        return 1;
    }
    UI::GalleryOptions gallery;
    if (options.log)
    {
        gallery.log = [](const std::string& line)
        {
            printf("elements: %s\n", line.c_str());
            fflush(stdout);
        };
    }
    UI::ScrollView* page = nullptr;
    gallery.page_scroll = &page;
    UI::BuildGallery(*window, gallery);
    if (options.log || options.bench)
    {
        bool first = true;
        const bool bench = options.bench;
        application.GetHost()->SetFrameObserver(
            [&first, bench, started](int64_t micros, int64_t area)
            {
                if (first)
                {
                    first = false;
                    printf("elements: first frame %lld ms\n",
                           static_cast<long long>((MicrosecondsNow() - started) / 1000));
                }
                if (bench)
                {
                    printf("elements: frame %lld us %lld px phase %d\n",
                           static_cast<long long>(micros), static_cast<long long>(area),
                           BenchPhase);
                }
                fflush(stdout);
            });
    }
    if (options.bench && page != nullptr)
    {
        StartBench(application, *window, page);
    }
    return application.Run();
}
