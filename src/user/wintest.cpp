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
    "               [--die-on-click [--mid-frame]] [--popup] [--stop-file path]\n"
    "       wintest --crash|--churn|--lie-size|--lie-opaque|--bad-message|--flood|\n"
    "               --no-read|--hang|--many|--under-flood [argument] (--help)\n";
constexpr char Help[] =
    "usage: wintest [--title text] [--size WxH] [--argb] [--frames n]\n"
    "               [--die-on-click [--mid-frame]] [--popup] [--stop-file path]\n"
    "Opens one window on the compositor and draws the test pattern of its title and size, the\n"
    "one guirender desktop --pattern draws, and prints each event it gets as\n"
    "'wintest <title>: <event>', in the window's own coordinates; 'presented' is the first Frame.\n"
    "--frames n draws the pattern n times, each when the compositor has shown the last, prints\n"
    "'done' and exits. --die-on-click ends the program with SIGKILL at the first button press in\n"
    "its window; --mid-frame first leaves a new buffer attached and a commit half sent.\n"
    "--popup opens a 160x100 popup (margins of 8, at the pointer, the test pattern of '<title>\n"
    "popup') at each right press in the window, destroying the one open, and prints 'popup\n"
    "open X Y' (the pointer) and, when the compositor ends it, 'popup done'.\n"
    "--stop-file ends it, with 'stopping', once the file exists.\n";

constexpr int ConnectTimeoutMs = 5000;
constexpr int DieFlushTimeoutMs = 1000;
constexpr int StopPollMs = 100;
constexpr uint32_t RightButton = 273; // BTN_RIGHT
constexpr uint32_t PopupWidth = 160;
constexpr uint32_t PopupHeight = 100;
constexpr int32_t PopupMargin = 8;

struct Options
{
    const char* title = "wintest";
    uint32_t width = 320;
    uint32_t height = 200;
    bool argb = false;
    unsigned long frames = 0;
    bool die_on_click = false;
    bool mid_frame = false;
    bool popup = false;
    const char* stop_file = nullptr;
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
        else
        {
            return false;
        }
    }
    return options->die_on_click || !options->mid_frame;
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
    bool m_presented = false;
    bool m_redraw = false;
    bool m_done = false;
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
    D::DrawTestPattern(surface, D::TestPatternSeed(m_options.title));
    // The first frame is asked for so that 'presented' can be printed; with --frames every one is.
    if (m_drawn == 0 || m_options.frames != 0)
    {
        m_window.RequestFrame();
    }
    m_window.EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
    ++m_drawn;
    return true;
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
    while (!m_done && m_connection->Dispatch(m_options.stop_file != nullptr ? StopPollMs : -1) >= 0)
    {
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
    // The size the compositor asks for (0x0 leaves the choice to the client), and the answer that
    // says it has been acted on, whether or not the size was taken.
    if (width != 0 && height != 0 && window->Resize(width, height))
    {
        m_redraw = true;
    }
    window->Acknowledge(serial);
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

void Client::OnFrame(D::Window*, uint32_t)
{
    if (!m_presented)
    {
        m_presented = true;
        Say("presented");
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
        return 0;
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
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        printf("wintest: cannot connect: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    Client client(options, &connection);
    return client.Run();
}
