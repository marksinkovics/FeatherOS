#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/popup.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/client/test_pattern.h"
#include "user/desktop/client/window.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"
#include "user/wintest_hostile.h"
#include "user/wintest_layer.h"
#include "user/wintest_session.h"
#include "user/wintest_shell.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace
{

namespace D = FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;
namespace Wire = FeatherOS::Desktop::Wire;

constexpr char Usage[] =
    "usage: wintest [--title text] [--size WxH] [--argb] [--frames n]\n"
    "               [--die-on-click [--mid-frame]] [--die-on-enter] [--die-on-resize] [--popup]\n"
    "               [--stop-file path] [--key-color]\n"
    "               [--slow-resize ms | --ignore-resize] [--self-resize WxH] [--pointer n]\n"
    "               [--fullscreen] [--delay ms]\n"
    "       wintest --crash|--churn|--lie-size|--lie-opaque|--bad-message|--flood|\n"
    "               --no-read|--hang|--many|--under-flood|--clipboard [argument] (--help)\n"
    "       wintest --descriptors FILE | --start-shell [FILE]\n"
    "       wintest --layer NAME:KEY=VALUE,... [--layer ...] [--update ...] [--destroy NAME]\n"
    "       wintest --app|--menu|--menu-flood|--notify ID [--title T] [--no-window] "
    "[--ignore-quit] [--hang] [--count N]\n"
    "       wintest --shell-hostile [--target ID] [--bystander ID] [--no-role]\n"
    "               [--menus APP,FLOODER] [--notices ID] [--keys]\n";
constexpr char Help[] =
    "usage: wintest [--title text] [--size WxH] [--argb] [--frames n]\n"
    "               [--die-on-click [--mid-frame]] [--popup] [--stop-file path]\n"
    "Opens one window on the compositor and draws the test pattern of its title and size, the\n"
    "one guirender desktop --pattern draws, and prints each event it gets as\n"
    "'wintest <title>: <event>', in the window's own coordinates; 'presented' is the first Frame.\n"
    "--frames n draws the pattern n times, each when the compositor has shown the last, prints\n"
    "'done' and exits. --die-on-click ends the program with SIGKILL at the first button press in\n"
    "its window; --mid-frame first leaves a new buffer attached and a commit half sent.\n"
    "--die-on-enter does the same when the pointer first enters its window; --die-on-resize when\n"
    "the compositor first asks for a size, so that the request is never answered.\n"
    "--popup opens a 160x100 popup (margins of 8, at the pointer, the test pattern of '<title>\n"
    "popup') at each right press in the window, destroying the one open, and prints 'popup\n"
    "open X Y' (the pointer) and, when the compositor ends it, 'popup done'.\n"
    "--stop-file ends it, with 'stopping', once the file exists.\n"
    "--key-color fills the window green and, at its first key press or button press, red: the\n"
    "pixels show whether input reached it. A Super key press does not count: it reaches the\n"
    "focused window before the shortcut it starts is known.\n"
    "--slow-resize ms takes that long to draw a size the compositor asks for: it prints 'resize "
    "WxH'\n"
    "when it has drawn it, and acknowledges a newer Configure only then. --ignore-resize\n"
    "acknowledges every Configure and keeps its own size, printing 'ignored WxH'. --self-resize "
    "WxH\n"
    "resizes itself to that size when its window is first presented and prints 'self-resize "
    "WxH'.\n"
    "--pointer n asks for the pointer shape n (1 Arrow, 2 Link, 3 Text, ... 13 Precise, 14 None) "
    "over "
    "the window.\n"
    "--fullscreen asks for the whole screen once the first frame is drawn.\n"
    "--delay ms waits that long before it connects, so that several windows started together map "
    "in a fixed order.\n";

constexpr int ConnectTimeoutMs = 5000;
constexpr int DieFlushTimeoutMs = 1000;
constexpr int StopPollMs = 100;
constexpr uint32_t RightButton = 273; // BTN_RIGHT
constexpr uint32_t PopupWidth = 160;
constexpr uint32_t PopupHeight = 100;
constexpr int32_t PopupMargin = 8;
constexpr uint32_t KeyColorIdle = 0xFF22AA22;
constexpr uint32_t KeyColorHit = 0xFFCC2222;

struct Options
{
    const char* title = "wintest";
    uint32_t width = 320;
    uint32_t height = 200;
    bool argb = false;
    unsigned long frames = 0;
    bool die_on_click = false;
    bool die_on_enter = false;
    bool die_on_resize = false;
    bool mid_frame = false;
    bool popup = false;
    const char* stop_file = nullptr;
    unsigned long slow_resize_ms = 0;
    unsigned long delay_ms = 0;
    bool ignore_resize = false;
    bool self_resize = false;
    uint32_t self_width = 0;
    uint32_t self_height = 0;
    uint32_t pointer = 0;
    bool fullscreen = false;
    bool key_color = false;
};

bool ParseSize(const char* text, uint32_t* width, uint32_t* height)
{
    char* end = nullptr;
    const unsigned long first = strtoul(text, &end, 10);
    if (end == text || *end != 'x')
    {
        return false;
    }
    const char* second_text = end + 1;
    const unsigned long second = strtoul(second_text, &end, 10);
    if (end == second_text || *end != '\0' || first == 0 || second == 0 ||
        first > Wire::MaxBufferSide || second > Wire::MaxBufferSide)
    {
        return false;
    }
    *width = static_cast<uint32_t>(first);
    *height = static_cast<uint32_t>(second);
    return true;
}

bool ParseOptions(int argc, char** argv, Options* options)
{
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--title") == 0 && i + 1 < argc)
        {
            options->title = argv[++i];
        }
        else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc)
        {
            if (!ParseSize(argv[++i], &options->width, &options->height))
            {
                return false;
            }
        }
        else if (strcmp(argv[i], "--argb") == 0)
        {
            options->argb = true;
        }
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
        {
            unsigned long long frames = 0;
            if (!FeatherOS::User::ParseUnsigned(argv[++i], &frames) || frames == 0 ||
                frames > 1000000)
            {
                return false;
            }
            options->frames = static_cast<unsigned long>(frames);
        }
        else if (strcmp(argv[i], "--die-on-click") == 0)
        {
            options->die_on_click = true;
        }
        else if (strcmp(argv[i], "--die-on-enter") == 0)
        {
            options->die_on_enter = true;
        }
        else if (strcmp(argv[i], "--die-on-resize") == 0)
        {
            options->die_on_resize = true;
        }
        else if (strcmp(argv[i], "--mid-frame") == 0)
        {
            options->mid_frame = true;
        }
        else if (strcmp(argv[i], "--popup") == 0)
        {
            options->popup = true;
        }
        else if (strcmp(argv[i], "--stop-file") == 0 && i + 1 < argc)
        {
            options->stop_file = argv[++i];
        }
        else if (strcmp(argv[i], "--delay") == 0 && i + 1 < argc)
        {
            unsigned long long milliseconds = 0;
            if (!FeatherOS::User::ParseUnsigned(argv[++i], &milliseconds) || milliseconds > 60000)
            {
                return false;
            }
            options->delay_ms = static_cast<unsigned long>(milliseconds);
        }
        else if (strcmp(argv[i], "--slow-resize") == 0 && i + 1 < argc)
        {
            unsigned long long milliseconds = 0;
            if (!FeatherOS::User::ParseUnsigned(argv[++i], &milliseconds) || milliseconds == 0 ||
                milliseconds > 60000)
            {
                return false;
            }
            options->slow_resize_ms = static_cast<unsigned long>(milliseconds);
        }
        else if (strcmp(argv[i], "--ignore-resize") == 0)
        {
            options->ignore_resize = true;
        }
        else if (strcmp(argv[i], "--self-resize") == 0 && i + 1 < argc)
        {
            if (!ParseSize(argv[++i], &options->self_width, &options->self_height))
            {
                return false;
            }
            options->self_resize = true;
        }
        else if (strcmp(argv[i], "--key-color") == 0)
        {
            options->key_color = true;
        }
        else if (strcmp(argv[i], "--fullscreen") == 0)
        {
            options->fullscreen = true;
        }
        else if (strcmp(argv[i], "--pointer") == 0 && i + 1 < argc)
        {
            unsigned long long shape = 0;
            if (!FeatherOS::User::ParseUnsigned(argv[++i], &shape) ||
                !Wire::ValidPointerShape(static_cast<uint32_t>(shape)))
            {
                return false;
            }
            options->pointer = static_cast<uint32_t>(shape);
        }
        else
        {
            return false;
        }
    }
    return (options->die_on_click || !options->mid_frame) &&
           !(options->slow_resize_ms != 0 && options->ignore_resize);
}

const char* ReasonName(D::DisconnectReason reason)
{
    switch (reason)
    {
    case D::DisconnectReason::None:
        return "none";
    case D::DisconnectReason::Closed:
        return "closed";
    case D::DisconnectReason::PeerClosed:
        return "the compositor went away";
    case D::DisconnectReason::IoError:
        return "i/o error";
    case D::DisconnectReason::BadMessage:
        return "bad message";
    case D::DisconnectReason::ServerError:
        return "server error";
    case D::DisconnectReason::OutputFull:
        return "output full";
    case D::DisconnectReason::Timeout:
        return "timeout";
    }
    return "?";
}

const char* KindName(uint32_t kind)
{
    return kind == Wire::KeyRelease ? "release" : (kind == Wire::KeyPress ? "press" : "repeat");
}

class Client final : public D::Listener
{
public:
    Client(const Options& options, D::Connection* connection)
        : m_options(options), m_connection(connection)
    {
    }

    int Run();

    void OnOutput(uint32_t width, uint32_t height, uint32_t scale) override;
    void OnConfigure(D::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnCloseRequest(D::Window* window) override;
    void OnQuitRequested() override;
    void OnPopupDone(D::Window* popup) override;
    void OnFrame(D::Window* window, uint32_t time_ms) override;
    void OnPointerEnter(D::Window* window, int32_t x, int32_t y) override;
    void OnPointerLeave(D::Window* window) override;
    void OnPointerMotion(D::Window* window, int32_t x, int32_t y, uint32_t time_ms) override;
    void OnPointerButton(D::Window* window, uint32_t button, bool pressed, uint32_t time_ms,
                         uint32_t modifiers) override;
    void OnPointerScroll(D::Window* window, int32_t horizontal, int32_t vertical,
                         uint32_t time_ms) override;
    void OnKeyEnter(D::Window* window, uint32_t modifiers) override;
    void OnKeyLeave(D::Window* window) override;
    void OnKey(D::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
               uint32_t time_ms) override;
    void OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text) override;

private:
    bool Draw();
    void OpenPopup();
    [[noreturn]] void Die();
    void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));

    Options m_options;
    D::Connection* m_connection;
    D::Window m_window;
    D::Popup m_popup;
    // A size the compositor asked for and --slow-resize has not drawn yet: its serial is the newest
    // Configure's, which is acknowledged only with the drawing.
    void ApplyResize(uint32_t serial, uint32_t width, uint32_t height);
    int64_t m_resized_at = -1;
    bool m_slow_pending = false;
    int64_t m_slow_due = 0;
    uint32_t m_slow_serial = 0;
    uint32_t m_slow_width = 0;
    uint32_t m_slow_height = 0;
    bool m_presented = false;
    bool m_redraw = false;
    bool m_done = false;
    bool m_input_seen = false;
    void NoteInput();
    unsigned long m_drawn = 0;
    int32_t m_x = 0;
    int32_t m_y = 0;
};

void Client::Say(const char* format, ...)
{
    printf("wintest %s: ", m_options.title);
    va_list arguments;
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    putchar('\n');
    fflush(stdout);
}

bool Client::Draw()
{
    G::Region stale;
    G::Surface* surface = m_window.BeginDraw(&stale);
    if (surface == nullptr)
    {
        return false;
    }
    if (m_options.key_color)
    {
        surface->Fill(m_input_seen ? KeyColorHit : KeyColorIdle);
    }
    else
    {
        D::DrawTestPattern(surface, D::TestPatternSeed(m_options.title));
    }
    // The first frame is asked for so that 'presented' can be printed; with --frames every one is.
    if (m_drawn == 0 || m_options.frames != 0)
    {
        m_window.RequestFrame();
    }
    const int32_t width = surface->Width();
    const int32_t height = surface->Height();
    m_window.EndDraw(G::Region(G::Rectangle{0, 0, width, height}));
    ++m_drawn;
    if (m_resized_at >= 0)
    {
        // What the compositor's patience (Wm::ResizePatience) is chosen against.
        Say("drew %dx%d in %lld ms", width, height,
            static_cast<long long>(m_connection->NowMilliseconds() - m_resized_at));
        m_resized_at = -1;
    }
    return true;
}

void Client::NoteInput()
{
    if (m_options.key_color && !m_input_seen)
    {
        m_input_seen = true;
        m_redraw = true;
    }
}

void Client::OpenPopup()
{
    m_popup.Destroy();
    const D::PopupPlacement placement = {
        G::Rectangle{m_x, m_y, 0, 0}, D::PopupSide::Corner,
        D::PopupMargin{PopupMargin, PopupMargin, PopupMargin, PopupMargin}};
    if (!m_popup.Open(m_window, placement, PopupWidth, PopupHeight, D::PopupKind::Popup))
    {
        Say("popup cannot open");
        return;
    }
    G::Region stale;
    G::Surface* surface = m_popup.Surface()->BeginDraw(&stale);
    if (surface == nullptr)
    {
        Say("popup cannot draw");
        return;
    }
    char title[128];
    snprintf(title, sizeof(title), "%s popup", m_options.title);
    D::DrawTestPattern(surface, D::TestPatternSeed(title));
    m_popup.Surface()->EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
    Say("popup open %d %d", m_x, m_y);
}

int Client::Run()
{
    m_connection->SetListener(this);
    if (!m_connection->Open("wintest"))
    {
        printf("wintest: cannot open the connection\n");
        return 1;
    }
    if (!m_window.Create(m_connection, m_options.width, m_options.height,
                         m_options.argb ? G::PixelFormat::PremultipliedArgb : G::PixelFormat::Xrgb))
    {
        printf("wintest: cannot create the window\n");
        return 1;
    }
    m_window.SetTitle(m_options.title);
    if (m_options.pointer != 0)
    {
        m_window.SetPointer(static_cast<Wire::PointerShape>(m_options.pointer));
    }
    while (!m_window.Configured())
    {
        if (m_connection->Dispatch(1000) < 0)
        {
            return 1;
        }
    }
    if (!Draw())
    {
        printf("wintest: cannot show the window\n");
        return 1;
    }
    if (m_options.fullscreen)
    {
        m_window.SetFullscreen(true);
    }
    for (;;)
    {
        int timeout = m_options.stop_file != nullptr ? StopPollMs : -1;
        if (m_slow_pending)
        {
            const int64_t left = m_slow_due - m_connection->NowMilliseconds();
            const int wait = left <= 0 ? 0 : static_cast<int>(left);
            timeout = timeout < 0 ? wait : (wait < timeout ? wait : timeout);
        }
        if (m_done || m_connection->Dispatch(timeout) < 0)
        {
            break;
        }
        if (m_slow_pending && m_connection->NowMilliseconds() >= m_slow_due)
        {
            m_slow_pending = false;
            ApplyResize(m_slow_serial, m_slow_width, m_slow_height);
        }
        if (m_options.stop_file != nullptr && access(m_options.stop_file, F_OK) == 0)
        {
            // The shell that created the file may still have it open, and the kernel refuses to
            // remove an open file (EBUSY): a file left behind would stop the next one at once.
            for (int attempt = 0;
                 attempt < 100 && unlink(m_options.stop_file) != 0 && errno == EBUSY; ++attempt)
            {
                usleep(10 * 1000);
            }
            Say("stopping");
            m_done = true;
        }
        if (m_redraw && Draw())
        {
            m_redraw = false;
        }
    }
    m_connection->Flush(DieFlushTimeoutMs);
    return m_connection->Reason() == D::DisconnectReason::None || m_done ? 0 : 1;
}

void Client::OnOutput(uint32_t width, uint32_t height, uint32_t)
{
    Say("output %ux%u", width, height);
}

void Client::OnConfigure(D::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                         uint32_t state)
{
    Say("configure %u %ux%u state %u", serial, width, height, state);
    if (m_options.die_on_resize && width != 0 && height != 0)
    {
        Die();
    }
    // The size the compositor asks for (0x0 leaves the choice to the client), and the answer that
    // says it has been acted on, whether or not the size was taken.
    if (m_options.ignore_resize)
    {
        if (width != 0 && height != 0)
        {
            Say("ignored %ux%u", width, height);
        }
        window->Acknowledge(serial);
        return;
    }
    if (m_options.slow_resize_ms != 0)
    {
        const bool sized = width != 0 && height != 0;
        if (!m_slow_pending && !sized)
        {
            window->Acknowledge(serial);
            return;
        }
        // One at a time: a newer size replaces the one that waits, and the delay is not
        // restarted, so a stream of requests is drawn at the pace of the delay.
        if (!m_slow_pending)
        {
            m_slow_pending = true;
            m_slow_due =
                m_connection->NowMilliseconds() + static_cast<int64_t>(m_options.slow_resize_ms);
        }
        m_slow_serial = serial;
        if (sized)
        {
            m_slow_width = width;
            m_slow_height = height;
        }
        return;
    }
    ApplyResize(serial, width, height);
}

void Client::ApplyResize(uint32_t serial, uint32_t width, uint32_t height)
{
    if (width != 0 && height != 0 && m_window.Resize(width, height))
    {
        Say("resize %ux%u", width, height);
        m_resized_at = m_connection->NowMilliseconds();
        m_redraw = true;
    }
    m_window.Acknowledge(serial);
}

void Client::OnPopupDone(D::Window* popup)
{
    if (popup == m_popup.Surface())
    {
        Say("popup done");
        m_popup.Destroy();
    }
}

void Client::OnCloseRequest(D::Window*)
{
    Say("close");
    m_done = true;
}

void Client::OnQuitRequested()
{
    Say("quit requested");
    m_done = true;
}

void Client::OnFrame(D::Window*, uint32_t)
{
    if (!m_presented)
    {
        m_presented = true;
        Say("presented");
        if (m_options.self_resize && m_window.Resize(m_options.self_width, m_options.self_height))
        {
            Say("self-resize %ux%u", m_options.self_width, m_options.self_height);
            m_redraw = true;
        }
    }
    if (m_options.frames != 0)
    {
        if (m_drawn >= m_options.frames)
        {
            Say("done");
            m_done = true;
        }
        else
        {
            m_redraw = true;
        }
    }
}

void Client::OnPointerEnter(D::Window* window, int32_t x, int32_t y)
{
    if (window != &m_window)
    {
        Say("popup pointer enter %d %d", x, y);
        return;
    }
    m_x = x;
    m_y = y;
    Say("pointer enter %d %d", x, y);
    if (m_options.die_on_enter)
    {
        Die();
    }
}

void Client::OnPointerLeave(D::Window* window)
{
    if (window != &m_window)
    {
        Say("popup pointer leave");
        return;
    }
    Say("pointer leave");
}

void Client::OnPointerMotion(D::Window* window, int32_t x, int32_t y, uint32_t)
{
    if (window != &m_window)
    {
        Say("popup pointer motion %d %d", x, y);
        return;
    }
    m_x = x;
    m_y = y;
    Say("pointer motion %d %d", x, y);
}

void Client::OnPointerButton(D::Window* window, uint32_t button, bool pressed, uint32_t, uint32_t)
{
    if (window != &m_window)
    {
        Say("popup pointer button %u %s", button, pressed ? "press" : "release");
        return;
    }
    Say("pointer button %u %s at %d %d", button, pressed ? "press" : "release", m_x, m_y);
    if (pressed)
    {
        NoteInput();
    }
    if (pressed && m_options.die_on_click)
    {
        Die();
    }
    if (pressed && m_options.popup && button == RightButton)
    {
        OpenPopup();
    }
}

void Client::OnPointerScroll(D::Window*, int32_t horizontal, int32_t vertical, uint32_t)
{
    Say("pointer scroll %d %d", horizontal, vertical);
}

void Client::OnKeyEnter(D::Window*, uint32_t)
{
    Say("key enter");
}

void Client::OnKeyLeave(D::Window*)
{
    Say("key leave");
}

void Client::OnKey(D::Window*, uint32_t code, uint32_t kind, uint32_t, uint32_t)
{
    Say("key %u %s", code, KindName(kind));
    constexpr uint32_t KeyLeftMeta = 125;
    constexpr uint32_t KeyRightMeta = 126;
    if (kind == Wire::KeyPress && code != KeyLeftMeta && code != KeyRightMeta)
    {
        NoteInput();
    }
}

void Client::OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text)
{
    if (reason == D::DisconnectReason::ServerError)
    {
        Say("error %u: %s", code, text);
    }
    else
    {
        Say("disconnected: %s", ReasonName(reason));
    }
    m_done = true;
}

[[noreturn]] void Client::Die()
{
    if (m_options.mid_frame)
    {
        // A second buffer attached and a commit that stops after two bytes: the compositor holds
        // a pending state and half a message when the connection ends.
        G::Region stale;
        G::Surface* surface = m_window.BeginDraw(&stale);
        if (surface != nullptr)
        {
            D::DrawTestPattern(surface, D::TestPatternSeed(m_options.title));
            uint8_t message[Wire::MaxMessageSize];
            size_t size = Wire::Encode(m_window.Number(), Wire::Attach{m_window.DrawingBuffer()},
                                       message, sizeof(message));
            m_connection->SendRaw(message, size);
            size = Wire::Encode(m_window.Number(), Wire::Commit{m_window.ConfigureSerial()},
                                message, sizeof(message));
            m_connection->SendRaw(message, size > 2 ? 2 : size);
            m_connection->Flush(DieFlushTimeoutMs);
        }
    }
    Say("dying");
    kill(getpid(), SIGKILL);
    for (;;)
    {
        pause();
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        fputs(FeatherOS::Wintest::HostileHelp, stdout);
        fputs(FeatherOS::Wintest::SessionHelp, stdout);
        fputs(FeatherOS::Wintest::LayerHelp, stdout);
        fputs(FeatherOS::Wintest::ShellHelp, stdout);
        return 0;
    }
    if (argc > 1 && FeatherOS::Wintest::IsSessionMode(argv[1]))
    {
        return FeatherOS::Wintest::RunSession(argc, argv);
    }
    if (argc > 1 && FeatherOS::Wintest::IsShellMode(argv[1]))
    {
        return FeatherOS::Wintest::RunShellMode(argc, argv);
    }
    if (argc > 1 && FeatherOS::Wintest::IsLayerMode(argv[1]))
    {
        return FeatherOS::Wintest::RunLayer(argc, argv);
    }
    if (argc > 1 && FeatherOS::Wintest::IsHostileMode(argv[1]))
    {
        return FeatherOS::Wintest::RunHostile(argc, argv);
    }
    Options options;
    if (!ParseOptions(argc, argv, &options))
    {
        fputs(Usage, stderr);
        return 1;
    }
    if (options.delay_ms != 0)
    {
        usleep(static_cast<unsigned int>(options.delay_ms) * 1000);
    }
    D::SocketPeer peer;
    // Connect passes the gate, so a program started by `desktop` is granted before its Hello.
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        printf("wintest: cannot connect: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    Client client(options, &connection);
    return client.Run();
}
