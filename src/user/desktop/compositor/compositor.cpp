#include "user/ui/scale.h"
#include "user/command_line.h"
#include "user/boot_picture/frame_file.h"
#include "user/desktop/compositor/clock.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/frame_stats.h"
#include "user/desktop/compositor/log_budget.h"
#include "user/desktop/compositor/mode_control.h"
#include "user/desktop/compositor/output.h"
#include "user/desktop/compositor/round.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/compositor/seat.h"
#include "user/keymap/keymap.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/compositor/start_role.h"
#include "user/desktop/compositor/transport.h"
#include "user/desktop/compositor/veil.h"
#include "user/desktop/session/control.h"
#include "user/auth/elevate.h"
#include "user/desktop/session/control_reader.h"
#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/registry.h"
#include "user/proc_values.h"
#include "user/syscall.h"
#include "user/ui/card.h"

#include <featheros/framebuffer.h>
#include <featheros/input.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Desktop::DeskLog;
using FeatherOS::Desktop::KeyKind;
using FeatherOS::Desktop::Output;
using FeatherOS::Desktop::Seat;
using FeatherOS::Desktop::Server;
using FeatherOS::Desktop::SocketTransport;
using FeatherOS::Desktop::Stage;
using FeatherOS::Desktop::SurfaceId;
using FeatherOS::Graphics::Event;
using FeatherOS::Graphics::EventKind;
using FeatherOS::Graphics::Status;

// The pointer before a SetLook says otherwise.
constexpr int32_t DefaultPointerSize = 24;
constexpr char BootPicturePath[] = "/system/gui/boot.ffbp";

constexpr char Usage[] =
    "usage: compositor [--dev] [--theme id] [--buttons left|right] [--reserve t,r,b,l] "
    "[--workspaces n] [--log] [--stats] [--reduce-motion] [--hold-animations ms] "
    "[--ctrl-alt-super] [--scale 1000|1250|1500|2000] [--start \"program args\"] "
    "[--session-fd n] [--start-role shell|assistive|tester \"program args\"] [--boot-veil] "
    "[--hold-veil n]\n";
constexpr char Help[] =
    "usage: compositor [--dev] [--theme id] [--buttons left|right] [--reserve t,r,b,l]\n"
    "                  [--workspaces n] [--log] [--stats] [--reduce-motion]\n"
    "                  [--hold-animations ms] [--ctrl-alt-super] [--scale 1000|1250|1500|2000]\n"
    "                  [--start \"program args\"]\n"
    "                  [--session-fd n] [--start-role shell|assistive|tester \"program args\"]\n"
    "Takes the screen of the console it runs on and shows the desktop's wallpaper, the pointer\n"
    "and the windows of the programs that connect to the abstract socket FEATHER_DISPLAY (default\n"
    "feather-desktop). --dev ends it with Ctrl+Alt+Backspace; SIGTERM always does. --theme takes\n"
    "one of dusk, airy, ink, paper, ember, terra, hcd, hcl (default dusk). Windows get a title "
    "bar\n"
    "with the buttons on the left (--buttons, default left); --reserve keeps the work area clear\n"
    "of that many pixels on each side (default 0,0,0,0; it refuses a value that leaves less\n"
    "than 200x100); --workspaces sets their number (1 to 9, default 4). Super+W asks the\n"
    "focused window to close, Super+M minimizes it and Super+F5 opens its menu, which has Force\n"
    "Quit while the client has not answered for 5 s: it ends the connection and the process that\n"
    "made it.\n"
    "--session-fd n is the control channel of `desktop` (design M42 1.2): it grants and revokes\n"
    "roles by process, ends the clients and the compositor, and hears Ready; the compositor ends\n"
    "when it closes, and waits up to 10 s for its name. --start-role runs a program that holds\n"
    "that role from its start (for tests without `desktop`); tester, in test builds only, is\n"
    "Assistive and Tester together, for `uitest`.\n"
    "--boot-veil, when the screen is first Hidden (the boot splash is up), shows the splash's\n"
    "last picture over everything and fades it out in 240 ms once the screen under it is whole,\n"
    "or after 3 s. --hold-veil (with --dev only) keeps it at that opacity, 0 to 255.\n"
    "Windows fade in (120 ms) and out (80 ms), an outline flies to the dock position and back\n"
    "when one is minimized or restored (140 ms), the snap preview's edges move (80 ms) and the\n"
    "pointer is the busy one for 500 ms after a window maps; with --log 'compositor: transitions\n"
    "started S ended by the budget B' is printed when it ends.\n"
    "--reduce-motion starts no transition and tells clients to move less. --hold-animations (with\n"
    "--dev only) stops every transition that many milliseconds after its start and logs\n"
    "'compositor: held NAME' once the frame is drawn; Ctrl+Alt+End ends what is held. Two frames "
    "in\n"
    "a row whose painting and present took 20 ms or more end every running transition, which\n"
    "--stats counts.\n"
    "--keymap us|gb|hu is the layout clients type with until the shell sets one (default us).\n"
    "--scale draws the desktop (title bars, menus, shadows, the pointer) at 1000, 1250, 1500 or "
    "2000 "
    "thousandths\n"
    "of its design size; it is fixed for the run, and buffers and the protocol stay in screen\n"
    "pixels. --set-mode WxH (with --dev only) makes Ctrl+Alt+PageDown ask the display for that\n"
    "mode and Ctrl+Alt+PageUp for the size the run started at; --log prints 'compositor: resized\n"
    "WxH' when the screen has changed size. --ctrl-alt-super makes Control and Alt together count "
    "as Super. --start runs a "
    "program once\n"
    "the compositor is ready; repeat it for several. --log prints 'compositor: ready WxH' once\n"
    "the screen is taken, 'compositor: window N mapped X Y W H' (its content rectangle) and\n"
    "'compositor: window N unmapped' as windows come and go, 'compositor: window N close "
    "requested'\n"
    "when the user asked it to close, 'compositor: popup N mapped X Y W H'\n"
    "as a popup or tooltip opens or is placed anew, 'compositor: process P exited with C' or\n"
    "'ended by signal S' when a program --start made ends, the windows as scene lines "
    "(docs/development.md,\n"
    "'Window management') and 'compositor: idle after F frames' whenever it has drawn and gone\n"
    "quiet, and 'compositor: resources ...' after clients came or went or buffers were made or\n"
    "freed. No client can make it print fast: the window and popup lines have a burst of 256 and\n"
    "then ten a second, and what is over is dropped ('compositor: N log lines dropped' says how\n"
    "many came before the next); the scene, idle and resources lines have a budget of their own\n"
    "and wait for it.\n"
    "--stats times the frames of a stretch the keys F9 (start) and F10 (end) mark, and neither\n"
    "key reaches a client or a desk shortcut. F10 prints 'compositor: stats <activity> frames F "
    "slipped S skipped K\n"
    "inputs I stored N' and one 'compositor: stats <name> n N median M p95 P max X' line each for\n"
    "frame_us (poll return to present done), paint_us, present_us, late_us (how late that poll\n"
    "returned after the frame was due, whatever ended it), timeout_us (the same, only for frames\n"
    "whose poll ran out its timeout), input_us (the oldest pointer report since the last frame,\n"
    "by its tick, to present done) and pixels (painted); <activity> is the one with most frames. "
    "Then\n"
    "'stats activity <name> frames F' with frame_us and input_us of its frames, for none, drag,\n"
    "resize, transition, switcher and overview (an open panel outranks a grab, a grab a running\n"
    "transition), 'stats resize answers A n N median M p95 P max X' (microseconds from the\n"
    "policy's wish for a size to the frame that shows the client's answer) and 'stats budget\n"
    "ended B' (the transitions the budget ended in the stretch); after a stretch with captures, "
    "'stats\n"
    "capture n N median M p95 P max X' (microseconds to draw and answer one). A slipped frame is "
    "done more than 20 ms\n"
    "after it was due. skipped counts the 20 ms ticks between the due times of two frames in a\n"
    "row beyond the first, idle time included. Nothing is printed and no scene, idle or resources\n"
    "line comes while the stretch runs; only the first 4096 frames of a stretch are timed.";

// The uid of a --start program, which stand in for a person's apps: under D13 the compositor is uid
// 0, and Force Quit never ends a uid 0 peer or one with Service (security S7-1).
constexpr uint32_t StartedUser = 1000;
constexpr uint32_t SessionFileMask = 022;

bool LoadBootPicture(std::vector<uint8_t>* bytes)
{
    const int descriptor = open(BootPicturePath, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return false;
    }
    bytes->resize(FeatherOS::BootPicture::MaximumFileSize + 1);
    size_t total = 0;
    ssize_t got = 0;
    while (total < bytes->size() &&
           (got = read(descriptor, bytes->data() + total, bytes->size() - total)) > 0)
    {
        total += static_cast<size_t>(got);
    }
    close(descriptor);
    bytes->resize(total);
    return got == 0;
}

// Pages only for a program whose app entry names it, as `desktop` does for an app.
uint64_t PagesOfApp(const char* command)
{
    const size_t length = strcspn(command, " ");
    if (length == 0 || length > 64)
    {
        return 0;
    }
    const std::string id(command, length);
    const std::string path = "/system/apps/" + id + ".app";
    const int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return 0;
    }
    char text[4096];
    const ssize_t got = read(descriptor, text, sizeof(text));
    close(descriptor);
    FeatherOS::Desktop::Session::AppEntry entry;
    std::string error;
    if (got <= 0 || !FeatherOS::Desktop::Session::ParseAppEntry(
                        id, std::string_view(text, static_cast<size_t>(got)), &entry, &error))
    {
        return 0;
    }
    return FeatherOS::Desktop::Session::AppRights(entry) & FeatherOS::User::RightPages;
}

uint64_t StartAsPerson(const char* command)
{
    // A rival compositor is no client, and the reserved name it tries for needs Service (D11): it
    // must fail on the name being taken, as the smoke test expects, not on its rights.
    if (strncmp(command, "compositor", 10) == 0 && (command[10] == '\0' || command[10] == ' '))
    {
        return FeatherOS::User::Spawn(command);
    }
    FeatherOS::User::ProcessCredentials own = {};
    if (FeatherOS::User::IsSyscallError(FeatherOS::User::ReadCredentials(&own)))
    {
        return UINT64_MAX;
    }
    FeatherOS::User::SpawnRequest request = {};
    request.flags = FeatherOS::User::SpawnSetIdentity | FeatherOS::User::SpawnSetRights;
    request.user = StartedUser;
    request.group = StartedUser;
    request.file_mask = SessionFileMask;
    request.rights = own.rights & (FeatherOS::User::Auth::SessionRights | PagesOfApp(command));
    return FeatherOS::User::SpawnWith(command, &request);
}

// The screen, the pointer, the wake pipe, the listener and the control channel, before the
// clients.
constexpr size_t FixedPolled = 5;
constexpr size_t MouseBatch = 64;
constexpr size_t MouseLimit = 2048;
constexpr uint32_t ControlAlt = FB_MOD_CONTROL | FB_MOD_ALT;
constexpr size_t StatsCapacity = 4096;
constexpr long MaxHoldMilliseconds = 60000;

volatile sig_atomic_t Terminated = 0;
int WakeWriter = -1;

void OnTerminate(int)
{
    const int saved = errno;
    Terminated = 1;
    const char byte = 1;
    [[maybe_unused]] const ssize_t written = write(WakeWriter, &byte, 1);
    errno = saved;
}

struct Options
{
    bool dev = false;
    bool log = false;
    bool ctrl_alt_super = false;
    bool stats = false;
    bool reduce_motion = false;
    int32_t scale = 1000;
    uint8_t keymap = 0;
    bool boot_veil = false;
    int32_t hold_veil = FeatherOS::Desktop::Veil::NoHold;
    int64_t hold_animations = 0;
    int32_t mode_width = 0;
    int32_t mode_height = 0;
    FeatherOS::UI::ThemeId theme = FeatherOS::UI::ThemeId::Dusk;
    FeatherOS::Desktop::Wm::ButtonLayout buttons = FeatherOS::Desktop::Wm::ButtonLayout::Left;
    FeatherOS::Desktop::Wm::Reserved reserve;
    uint32_t workspaces = 4;
    std::vector<std::string> starts;
    int session_fd = -1;
    struct RoleStart
    {
        FeatherOS::Desktop::StartRole role;
        std::string command;
    };
    std::vector<RoleStart> role_starts;
};

// "t,r,b,l", each 0 to 4096.
bool ParseScale(const char* text, int32_t* scale)
{
    for (const int32_t known : FeatherOS::UI::InterfaceScales)
    {
        if (std::to_string(known) == text)
        {
            *scale = known;
            return true;
        }
    }
    return false;
}

bool ParseReserve(const char* text, FeatherOS::Desktop::Wm::Reserved* reserve)
{
    int32_t values[4] = {};
    for (int32_t& value : values)
    {
        char* end = nullptr;
        const long parsed = strtol(text, &end, 10);
        if (end == text || parsed < 0 || parsed > 4096)
        {
            return false;
        }
        value = static_cast<int32_t>(parsed);
        text = end;
        if (&value != &values[3])
        {
            if (*text != ',')
            {
                return false;
            }
            ++text;
        }
    }
    if (*text != '\0')
    {
        return false;
    }
    *reserve = {values[0], values[1], values[2], values[3]};
    return true;
}

bool ParseOptions(int argc, char** argv, Options* options)
{
    for (int i = 1; i < argc; ++i)
    {
        const char* key = argv[i];
        if (strcmp(key, "--dev") == 0)
        {
            options->dev = true;
        }
        else if (strcmp(key, "--log") == 0)
        {
            options->log = true;
        }
        else if (strcmp(key, "--stats") == 0)
        {
            options->stats = true;
        }
        else if (strcmp(key, "--reduce-motion") == 0)
        {
            options->reduce_motion = true;
        }
        else if (strcmp(key, "--hold-animations") == 0)
        {
            char* end = nullptr;
            const long parsed = i + 1 < argc ? strtol(argv[i + 1], &end, 10) : 0;
            if (i + 1 >= argc || end == argv[i + 1] || *end != '\0' || parsed < 1 ||
                parsed > MaxHoldMilliseconds)
            {
                return false;
            }
            options->hold_animations = parsed;
            ++i;
        }
        else if (strcmp(key, "--scale") == 0)
        {
            if (i + 1 >= argc || !ParseScale(argv[i + 1], &options->scale))
            {
                return false;
            }
            ++i;
        }
        else if (strcmp(key, "--set-mode") == 0)
        {
            char* end = nullptr;
            const long width = i + 1 < argc ? strtol(argv[i + 1], &end, 10) : 0;
            char* rest = nullptr;
            const long height = (end != nullptr && *end == 'x') ? strtol(end + 1, &rest, 10) : 0;
            if (i + 1 >= argc || width < 1 || height < 1 || rest == nullptr || *rest != '\0')
            {
                return false;
            }
            options->mode_width = static_cast<int32_t>(width);
            options->mode_height = static_cast<int32_t>(height);
            ++i;
        }
        else if (strcmp(key, "--ctrl-alt-super") == 0)
        {
            options->ctrl_alt_super = true;
        }
        else if (strcmp(key, "--start") == 0)
        {
            if (i + 1 >= argc || argv[i + 1][0] == '\0')
            {
                return false;
            }
            options->starts.emplace_back(argv[i + 1]);
            ++i;
        }
        else if (strcmp(key, "--boot-veil") == 0)
        {
            options->boot_veil = true;
        }
        else if (strcmp(key, "--hold-veil") == 0)
        {
            unsigned long long opacity = 0;
            if (i + 1 >= argc || !FeatherOS::User::ParseUnsigned(argv[i + 1], &opacity) ||
                opacity > 255)
            {
                return false;
            }
            options->hold_veil = static_cast<int32_t>(opacity);
            ++i;
        }
        else if (strcmp(key, "--session-fd") == 0)
        {
            unsigned long long descriptor = 0;
            if (i + 1 >= argc || !FeatherOS::User::ParseUnsigned(argv[i + 1], &descriptor) ||
                descriptor < 3 || descriptor > 1023)
            {
                return false;
            }
            options->session_fd = static_cast<int>(descriptor);
            ++i;
        }
        else if (strcmp(key, "--start-role") == 0)
        {
            if (i + 2 >= argc || argv[i + 2][0] == '\0')
            {
                return false;
            }
            FeatherOS::Desktop::StartRole role = {};
            if (!FeatherOS::Desktop::ParseStartRole(argv[i + 1], &role))
            {
                return false;
            }
            options->role_starts.push_back({role, argv[i + 2]});
            i += 2;
        }
        else if (strcmp(key, "--buttons") == 0)
        {
            if (i + 1 >= argc ||
                (strcmp(argv[i + 1], "left") != 0 && strcmp(argv[i + 1], "right") != 0))
            {
                return false;
            }
            options->buttons = strcmp(argv[i + 1], "left") == 0
                                   ? FeatherOS::Desktop::Wm::ButtonLayout::Left
                                   : FeatherOS::Desktop::Wm::ButtonLayout::Right;
            ++i;
        }
        else if (strcmp(key, "--reserve") == 0)
        {
            if (i + 1 >= argc || !ParseReserve(argv[i + 1], &options->reserve))
            {
                return false;
            }
            ++i;
        }
        else if (strcmp(key, "--workspaces") == 0)
        {
            char* end = nullptr;
            const long parsed = i + 1 < argc ? strtol(argv[i + 1], &end, 10) : 0;
            if (i + 1 >= argc || end == argv[i + 1] || *end != '\0' || parsed < 1 || parsed > 9)
            {
                return false;
            }
            options->workspaces = static_cast<uint32_t>(parsed);
            ++i;
        }
        else if (strcmp(key, "--keymap") == 0)
        {
            if (i + 1 >= argc ||
                !FeatherOS::Keymap::FindLayout(argv[i + 1], strlen(argv[i + 1]), &options->keymap))
            {
                return false;
            }
            ++i;
        }
        else if (strcmp(key, "--theme") == 0)
        {
            if (i + 1 >= argc || !FeatherOS::UI::ParseThemeId(argv[i + 1], &options->theme))
            {
                return false;
            }
            ++i;
        }
        else
        {
            return false;
        }
    }
    // A hold is for tests, which run with --dev.
    return options->dev || (options->hold_animations == 0 &&
                            options->hold_veil == FeatherOS::Desktop::Veil::NoHold);
}

int64_t NowMilliseconds()
{
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return 0;
    }
    return FeatherOS::Desktop::MillisecondsOf(now.tv_sec, now.tv_nsec);
}

// The desk's clock is compositor time, which the round keeps in the server.
const FeatherOS::Desktop::Server* UiSource = nullptr;

int64_t UiMilliseconds()
{
    return UiSource != nullptr ? UiSource->UiNow() : NowMilliseconds();
}

int64_t NowMicroseconds()
{
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return 0;
    }
    return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}

uint32_t Clamp32(int64_t value)
{
    return value < 0 ? 0 : value > UINT32_MAX - 1 ? UINT32_MAX - 1 : static_cast<uint32_t>(value);
}

// In the unit of /dev/fb0's event times. Both come from the kernel's tick count, so the two
// streams sort against each other (M39 design 3.1).
uint32_t MouseTime(const input_event& record)
{
    const int64_t milliseconds = record.tv_sec * 1000 + record.tv_usec / 1000;
    return static_cast<uint32_t>(milliseconds);
}

struct Resources
{
    size_t objects;
    size_t descriptors;
    uint64_t shared_kilobytes;
};

// What a client that leaves must give back: its mappings in /proc/self/maps, the compositor's
// open descriptors and the memory objects' pages in /proc/meminfo.
Resources MeasureResources()
{
    Resources resources = {0, 0, FeatherOS::User::SharedKilobytes()};
    std::string maps;
    const int file = open("/proc/self/maps", O_RDONLY);
    if (file >= 0)
    {
        char chunk[1024];
        ssize_t count = 0;
        while ((count = read(file, chunk, sizeof(chunk))) > 0)
        {
            maps.append(chunk, static_cast<size_t>(count));
        }
        close(file);
    }
    for (size_t at = maps.find(" object "); at != std::string::npos;
         at = maps.find(" object ", at + 1))
    {
        ++resources.objects;
    }
    const long limit = sysconf(_SC_OPEN_MAX);
    for (long descriptor = 0; descriptor < limit; ++descriptor)
    {
        if (fcntl(static_cast<int>(descriptor), F_GETFD) >= 0)
        {
            ++resources.descriptors;
        }
    }
    return resources;
}

class OutputModes final : public FeatherOS::Desktop::ModeControl
{
public:
    explicit OutputModes(Output* output) : m_output(output) {}

    size_t Modes(FeatherOS::Desktop::Wire::ModeEntry* out, size_t capacity) override
    {
        FeatherOS::Graphics::Modes modes = {};
        if (m_output->ListModes(&modes) != Status::Ok)
        {
            return 0;
        }
        size_t count = 0;
        for (uint32_t index = 0; index < modes.count && count < capacity; ++index)
        {
            out[count++] = {static_cast<uint32_t>(modes.modes[index].width),
                            static_cast<uint32_t>(modes.modes[index].height)};
        }
        return count;
    }

    bool Changeable() override
    {
        FeatherOS::Graphics::Modes modes = {};
        return m_output->ListModes(&modes) == Status::Ok && modes.changeable;
    }

    FeatherOS::Desktop::Wire::ModeEntry Current() override
    {
        return {static_cast<uint32_t>(m_output->Width()),
                static_cast<uint32_t>(m_output->Height())};
    }

    bool Apply(uint32_t width, uint32_t height) override
    {
        return m_output->SetMode(static_cast<int32_t>(width), static_cast<int32_t>(height)) ==
               Status::Ok;
    }

private:
    Output* m_output;
};

class Compositor final : private DeskLog, private FeatherOS::Desktop::RoundHost
{
public:
    explicit Compositor(const Options& options)
        : m_options(options), m_server(&m_transport, &m_stage.GetScene()),
          m_desk(&m_server, &m_stage.GetScene()), m_seat(&m_desk, options.ctrl_alt_super),
          m_round(this, &m_stage, &m_server, &m_desk, &m_shell_link, &m_seat, options.scale)
    {
        m_server.SetParentLookup(&FeatherOS::Desktop::ParentOfProcess);
        m_server.SetCurtain(&m_stage.GetCurtain());
        m_server.SetModeControl(&m_modes);
        m_transport.BindServer(&m_server);
        m_transport.SetAcceptHook(&m_accept_hook);
        m_transport.SetLog(options.log);
        m_desk.SetLog(this);
    }
    void AdoptControl(int descriptor)
    {
        m_control = descriptor;
        m_server.SetSessionChannel(true);
    }
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;
    ~Compositor();

    int Run();

private:
    void WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                      uint32_t height) override;
    void WindowUnmapped(SurfaceId surface) override;
    void WindowCloseRequested(SurfaceId surface) override;
    void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                     uint32_t height) override;

    int64_t Time() override;
    FeatherOS::Graphics::Surface* Target() override;
    bool Present(const FeatherOS::Graphics::Region& changed) override;
    bool MayPresent() override;
    bool ApplyNextInput() override;
    void ReadClient(FeatherOS::Desktop::ClientId client, int64_t now) override;
    void ReportRoles() override;
    void ShortcutsIgnored(uint64_t count) override;
    void VeilGone() override;
    void VeilFirstFrame(const FeatherOS::Desktop::Veil& veil,
                        const FeatherOS::Graphics::Surface& screen) override;
    void Composing() override;
    void Composed() override;
    void FrameShown(const FeatherOS::Graphics::Region& changed) override;
    void CaptureStarts() override;
    void CaptureEnded() override;
    void BudgetEnded(uint64_t ends, int64_t now) override;
    void Held(const std::vector<std::string>& names) override;
    void PresentFailed() override;

    // A grant that arrives while connections are being taken is in before the Server is asked.
    class DrainBeforeAccept final : public SocketTransport::AcceptHook
    {
    public:
        explicit DrainBeforeAccept(Compositor* owner) : m_owner(owner) {}
        void BeforeAccept(int64_t) override
        {
            m_owner->DrainControl();
        }

    private:
        Compositor* m_owner;
    };

    bool Start();
    bool Listen();
    void DrainControl();
    void ReadHungUpClients(int64_t now, const std::vector<SocketTransport::Entry>& clients,
                           const std::vector<pollfd>& polled);
    bool SendControl(FeatherOS::Desktop::Session::ControlOp op, const void* body, size_t size);
    void StartClients();
    void ReapClients();
    void FinishClients();
    void CloseMouse();
    bool DrainOutput();
    void DrainMouse();
    int32_t Timeout(int64_t now_us) const;
    void ApplyOutputEvent(const Event& event);
    void ApplyMouse(const input_event& record);
    void ReplayAbsolute(uint32_t time_ms);
    void StatsKey(const Event& event);
    void StatsFrame(int64_t start_us, int64_t painted_us, int64_t presented_us, int64_t due_ms,
                    const FeatherOS::Graphics::Region& changed);
    void PrintStats() const;
    bool SpendWindowLine(int64_t now);
    void ReportIdle(int64_t now);
    void ReportResources(int64_t now);
    void PrintResources();

    // The order is the order of construction: the server works on the stage's scene and through
    // the transport, the desk over the server and the scene, and the seat calls into the desk.
    Options m_options;
    int32_t m_start_width = 0;
    int32_t m_start_height = 0;
    Stage m_stage;
    SocketTransport m_transport;
    Server m_server;
    FeatherOS::Desktop::Desk m_desk;
    FeatherOS::Desktop::ShellLink m_shell_link{&m_server, &m_desk};
    Seat m_seat;
    Output m_output;
    OutputModes m_modes{&m_output};
    FeatherOS::Desktop::Round m_round;
    int m_mouse = -1;
    int m_control = -1;
    DrainBeforeAccept m_accept_hook{this};
    FeatherOS::Desktop::Session::ControlReader m_control_reader;
    int m_wake_reader = -1;
    int m_wake_writer = -1;
    uint64_t m_frames_reported = 0;
    size_t m_clients_reported = 0;
    uint64_t m_gone_reported = 0;
    size_t m_buffers_reported = 0;
    // Two budgets, so that windows coming and going cannot use up the lines that report idle and
    // resources, nor the other way round.
    FeatherOS::Desktop::LogBudget m_window_lines;
    FeatherOS::Desktop::LogBudget m_report_lines;
    // When a report that found the budget spent can try again, -1 for none.
    int64_t m_log_retry = -1;
    std::string m_scene_reported;
    std::vector<uint64_t> m_children;
    // The children of --start-role, whose grant ends with them: a process id is reused.
    std::vector<uint64_t> m_role_children;
    bool m_quit = false;
    // The tablet's last position while the screen was not shown (see ReplayAbsolute).
    int32_t m_away_x = 0;
    int32_t m_away_y = 0;
    bool m_has_away_x = false;
    bool m_has_away_y = false;
    // Set only with --stats, so a run without it reads no clock the loop did not read before.
    std::unique_ptr<FeatherOS::Desktop::FrameStats> m_stats;
    bool m_measuring = false;
    uint64_t m_budget_base = 0;
    int64_t m_woke_us = 0;
    bool m_timed_out = false;
    bool m_has_input = false;
    bool m_moved = false;
    uint32_t m_input_ms = 0;
    std::vector<Event> m_output_events;
    std::vector<input_event> m_mouse_records;
    size_t m_next_output = 0;
    size_t m_next_mouse = 0;
    // The mouse records of the report that woke a blank screen are dropped up to its SYN_REPORT.
    bool m_drop_report = false;
    // The frame being measured.
    int64_t m_start_us = 0;
    int64_t m_painted_us = 0;
    int64_t m_capture_us = 0;
    int64_t m_due_ms = FeatherOS::Desktop::NoDeadline;
};

Compositor::~Compositor()
{
    // The name and the screen go first, so a compositor started right after this one ends finds
    // both free; waiting for the clients comes last.
    m_transport.CloseListener();
    // The server's own destructor would report to an observer that is already half gone.
    m_desk.SetLog(nullptr);
    m_server.Shutdown();
    m_output.Close();
    CloseMouse();
    FinishClients();
    if (m_control >= 0)
    {
        close(m_control);
    }
    if (m_wake_reader >= 0)
    {
        close(m_wake_reader);
    }
    if (m_wake_writer >= 0)
    {
        close(m_wake_writer);
    }
    WakeWriter = -1;
}

void Compositor::CloseMouse()
{
    if (m_mouse >= 0)
    {
        close(m_mouse);
        m_mouse = -1;
    }
}

// Under `desktop` the name may still be held by the compositor it replaces, which is on its way
// out (M42 1.2); a lone compositor refuses at once, as it always did.
bool Compositor::Listen()
{
    const char* name = getenv("FEATHER_DISPLAY");
    if (name == nullptr || name[0] == '\0')
    {
        name = FeatherOS::Desktop::Wire::DefaultDisplayName;
    }
    constexpr int RetryMilliseconds = 100;
    constexpr int RetryLimitMilliseconds = 10000;
    for (int waited = 0;; waited += RetryMilliseconds)
    {
        const SocketTransport::ListenResult listened = m_transport.Listen(name);
        if (listened == SocketTransport::ListenResult::Ok)
        {
            return true;
        }
        if (listened != SocketTransport::ListenResult::InUse)
        {
            printf("compositor: listen: %s\n", strerror(m_transport.Error()));
            return false;
        }
        if (m_control < 0 || waited >= RetryLimitMilliseconds || Terminated != 0)
        {
            puts("compositor: another compositor is running");
            return false;
        }
        usleep(RetryMilliseconds * 1000);
    }
}

bool Compositor::SendControl(FeatherOS::Desktop::Session::ControlOp op, const void* body,
                             size_t size)
{
    if (m_control < 0)
    {
        return false;
    }
    uint8_t frame[FeatherOS::Desktop::Session::MaxFrameSize];
    const size_t length =
        FeatherOS::Desktop::Session::EncodeControl(op, body, size, frame, sizeof(frame));
    return length != 0 && send(m_control, frame, length, MSG_NOSIGNAL | MSG_DONTWAIT) ==
                              static_cast<ssize_t>(length);
}

// Read in every round, after poll and before anything that accepts or reads a client: a grant
// reaches the table before the connection of the process it names is looked at (I2). All of what
// is waiting is read, not a part of it.
void Compositor::DrainControl()
{
    namespace S = FeatherOS::Desktop::Session;
    if (m_control < 0)
    {
        return;
    }
    class Source final : public S::ControlSource
    {
    public:
        explicit Source(int descriptor) : m_descriptor(descriptor) {}
        int64_t Read(uint8_t* buffer, size_t capacity) override
        {
            for (;;)
            {
                const ssize_t count = recv(m_descriptor, buffer, capacity, MSG_DONTWAIT);
                if (count > 0)
                {
                    return count;
                }
                if (count < 0 && errno == EINTR)
                {
                    continue;
                }
                if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                {
                    return 0;
                }
                return -1;
            }
        }

    private:
        int m_descriptor;
    };
    class Sink final : public S::ControlSink
    {
    public:
        Sink(Compositor* compositor, Server* server) : m_compositor(compositor), m_server(server) {}
        void OnGrant(const S::Grant& grant) override
        {
            const bool granted = m_server->GrantRole(grant, NowMilliseconds());
            if (m_compositor->m_options.log)
            {
                printf("compositor: grant process %llu roles %u app %s flags %u%s\n",
                       static_cast<unsigned long long>(
                           S::ProcessOf(grant.process_low, grant.process_high)),
                       grant.roles, grant.app_id, grant.flags, granted ? "" : " refused");
                fflush(stdout);
            }
        }
        void OnRevoke(uint64_t process) override
        {
            m_server->RevokeRole(process);
            if (m_compositor->m_options.log)
            {
                printf("compositor: revoke process %llu\n",
                       static_cast<unsigned long long>(process));
                fflush(stdout);
            }
        }
        void OnAppEnded(uint64_t process, uint32_t status) override
        {
            m_compositor->m_shell_link.AppEnded(process, status);
            if (m_compositor->m_options.log)
            {
                printf("compositor: app ended process %llu status %u\n",
                       static_cast<unsigned long long>(process), status);
                fflush(stdout);
            }
        }
        void OnDeliver(const S::Deliver& deliver) override
        {
            m_server->Deliver(deliver, NowMilliseconds());
        }
        void OnEndCancelled(uint64_t process) override
        {
            m_compositor->m_server.EndCancelled(process);
            m_compositor->m_shell_link.QuitRefused(process);
        }
        void OnEndClients() override
        {
            m_server->EndClients();
        }
        void OnQuit() override
        {
            m_compositor->m_quit = true;
        }
        void OnSetSession(const S::SetSession& session) override
        {
            const bool set = m_server->SetSession(session);
            if (m_compositor->m_options.log)
            {
                printf("compositor: session phase %u number %u look %u flags %u%s\n", session.phase,
                       session.session, session.look, session.flags, set ? "" : " refused");
                fflush(stdout);
            }
        }
        void OnPing(uint32_t serial) override
        {
            S::Pong pong = {};
            pong.serial = serial;
            m_compositor->SendControl(S::ControlOp::Pong, &pong, sizeof(pong));
            if (m_compositor->m_options.log)
            {
                printf("compositor: ping %u\n", serial);
                fflush(stdout);
            }
        }

    private:
        Compositor* m_compositor;
        Server* m_server;
    };
    Source source(m_control);
    Sink sink(this, &m_server);
    const S::DrainResult result = m_control_reader.Drain(source, sink);
    if (result != S::DrainResult::Idle)
    {
        puts(result == S::DrainResult::Lost ? "compositor: desktop went away"
                                            : "compositor: a bad message from desktop");
        m_quit = true;
    }
}

bool Compositor::Start()
{
    int pipes[2];
    if (pipe2(pipes, O_NONBLOCK | O_CLOEXEC) != 0)
    {
        printf("compositor: pipe: %s\n", strerror(errno));
        return false;
    }
    m_wake_reader = pipes[0];
    m_wake_writer = pipes[1];
    WakeWriter = m_wake_writer;
    struct sigaction action = {};
    action.sa_handler = OnTerminate;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);

    // The name comes before the screen: a second compositor must fail without taking it.
    if (!Listen())
    {
        return false;
    }

    const Status opened = m_output.Open();
    if (opened != Status::Ok)
    {
        const int error = m_output.Error();
        if (opened == Status::AcquireFailed && error == EBUSY)
        {
            puts("compositor: another program has this console's screen");
        }
        else
        {
            printf("compositor: %s: %s\n", opened == Status::OpenFailed ? "/dev/fb0" : "FB_ACQUIRE",
                   strerror(error));
        }
        return false;
    }
    if (!FeatherOS::Desktop::Wm::ReservedFits({m_output.Width(), m_output.Height()},
                                              m_options.reserve))
    {
        printf("compositor: --reserve leaves no work area on a %dx%d screen (at least %dx%d must "
               "stay)\n",
               m_output.Width(), m_output.Height(), FeatherOS::Desktop::Wm::MinimumAreaWidth,
               FeatherOS::Desktop::Wm::MinimumAreaHeight);
        return false;
    }
    // Opened after the screen, so a failure here leaves nothing to undo but the pointer.
    m_mouse = open("/dev/mouse", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (m_mouse < 0)
    {
        printf("compositor: /dev/mouse: %s; no pointer\n", strerror(errno));
    }
    m_stage.SetOutput(m_output.Width(), m_output.Height());
    if (m_options.boot_veil)
    {
        m_round.BootVeil().Arm(&LoadBootPicture, m_options.hold_veil);
    }
    m_stage.SetTheme(m_options.theme, FeatherOS::UI::AccentId::Default);
    m_seat.SetOutput(m_output.Width(), m_output.Height());
    m_desk.SetScale(m_options.scale);
    m_server.SetScale(static_cast<uint32_t>(m_options.scale));
    m_stage.GetCursor().SetSize(FeatherOS::Desktop::Wm::Px(DefaultPointerSize, m_options.scale));
    m_desk.SetTheme(m_options.theme, FeatherOS::UI::AccentId::Default);
    m_desk.SetLayout(m_options.buttons);
    m_desk.SetReserved(m_options.reserve);
    m_desk.SetWorkspaceCount(m_options.workspaces);
    m_desk.SetMotion(m_options.reduce_motion, m_options.hold_animations);
    m_desk.SetTransitions(FeatherOS::Desktop::Desk::AllTransitions);
    UiSource = &m_server;
    m_desk.SetClock(&UiMilliseconds);
    m_desk.SetOutput(m_output.Width(), m_output.Height());
    m_server.SetOutput(m_output.Width(), m_output.Height());
    m_server.SetTheme(
        static_cast<uint32_t>(m_options.theme),
        static_cast<uint32_t>(FeatherOS::UI::AccentId::Default),
        (m_options.reduce_motion ? FeatherOS::Desktop::Wire::ThemeFlagReduceMotion : 0) |
            (static_cast<uint32_t>(m_options.keymap)
             << FeatherOS::Desktop::Wire::ThemeFlagLayoutShift));
    return true;
}

void Compositor::StartClients()
{
    for (const Options::RoleStart& start : m_options.role_starts)
    {
        const uint64_t child = FeatherOS::User::Spawn(start.command.c_str());
        if (FeatherOS::User::IsSyscallError(child))
        {
            printf("compositor: cannot start \"%s\"\n", start.command.c_str());
            continue;
        }
        const FeatherOS::Desktop::Session::Grant grant =
            FeatherOS::Desktop::StartGrant(child, start.role);
        if (!m_server.GrantRole(grant))
        {
            // Left running it would connect without the role it was started for.
            printf("compositor: cannot grant role to \"%s\"\n", start.command.c_str());
            kill(static_cast<pid_t>(child), SIGKILL);
            int status = 0;
            waitpid(static_cast<pid_t>(child), &status, 0);
            continue;
        }
        m_children.push_back(child);
        m_role_children.push_back(child);
    }
    for (const std::string& command : m_options.starts)
    {
        const uint64_t child = StartAsPerson(command.c_str());
        if (FeatherOS::User::IsSyscallError(child))
        {
            printf("compositor: cannot start \"%s\"\n", command.c_str());
            continue;
        }
        m_children.push_back(child);
    }
}

void Compositor::ReapClients()
{
    for (size_t index = m_children.size(); index > 0; --index)
    {
        int status = 0;
        const pid_t reaped = waitpid(static_cast<pid_t>(m_children[index - 1]), &status, WNOHANG);
        if (reaped != 0)
        {
            const uint64_t child = m_children[index - 1];
            const auto holder = std::find(m_role_children.begin(), m_role_children.end(), child);
            if (holder != m_role_children.end())
            {
                m_server.RevokeRole(child);
                m_role_children.erase(holder);
                if (m_options.log)
                {
                    printf("compositor: revoked process %llu roles now %u\n",
                           static_cast<unsigned long long>(child), m_server.RolesOfProcess(child));
                    fflush(stdout);
                }
            }
            if (m_options.log && reaped > 0)
            {
                // The programs --start made only, so a test can see a Force Quit's process go.
                if (WIFSIGNALED(status))
                {
                    printf("compositor: process %lld ended by signal %d\n",
                           static_cast<long long>(reaped), WTERMSIG(status));
                }
                else
                {
                    printf("compositor: process %lld exited with %d\n",
                           static_cast<long long>(reaped), WEXITSTATUS(status));
                }
                fflush(stdout);
            }
            m_children.erase(m_children.begin() + static_cast<std::ptrdiff_t>(index - 1));
        }
    }
}

// Their sockets are closed by now: the ones still running get a moment to leave, then are killed.
void Compositor::FinishClients()
{
    constexpr int GraceMilliseconds = 1000;
    constexpr int StepMilliseconds = 20;
    for (int waited = 0; !m_children.empty() && waited < GraceMilliseconds;
         waited += StepMilliseconds)
    {
        ReapClients();
        if (!m_children.empty())
        {
            usleep(StepMilliseconds * 1000);
        }
    }
    for (const uint64_t child : m_children)
    {
        kill(static_cast<pid_t>(child), SIGKILL);
        int status = 0;
        waitpid(static_cast<pid_t>(child), &status, 0);
    }
    m_children.clear();
}

void Compositor::WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                              uint32_t height)
{
    if (!m_options.log)
    {
        return;
    }
    if (!SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: window %u mapped %d %d %u %u\n", surface, x, y, width, height);
    fflush(stdout);
}

void Compositor::WindowUnmapped(SurfaceId surface)
{
    if (!m_options.log)
    {
        return;
    }
    if (!SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: window %u unmapped\n", surface);
    fflush(stdout);
}

void Compositor::WindowCloseRequested(SurfaceId surface)
{
    if (!m_options.log || !SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: window %u close requested\n", surface);
    fflush(stdout);
}

void Compositor::PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                             uint32_t height)
{
    if (!m_options.log)
    {
        return;
    }
    if (!SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: popup %u mapped %d %d %u %u\n", surface, x, y, width, height);
    fflush(stdout);
}

bool Compositor::DrainOutput()
{
    m_output_events.clear();
    for (;;)
    {
        Event event = {};
        const Output::Read result = m_output.Next(&event);
        if (result == Output::Read::Failed)
        {
            printf("compositor: /dev/fb0: read: %s\n", strerror(m_output.Error()));
            return false;
        }
        if (result == Output::Read::Empty)
        {
            break;
        }
        m_output_events.push_back(event);
    }
    return true;
}

void Compositor::DrainMouse()
{
    m_mouse_records.clear();
    while (m_mouse >= 0 && m_mouse_records.size() < MouseLimit)
    {
        input_event batch[MouseBatch];
        const ssize_t bytes = read(m_mouse, batch, sizeof(batch));
        if (bytes < 0 && (errno == EAGAIN || errno == EINTR))
        {
            break;
        }
        if (bytes <= 0 || bytes % static_cast<ssize_t>(sizeof(input_event)) != 0)
        {
            printf("compositor: /dev/mouse: %s; no pointer\n",
                   bytes < 0 ? strerror(errno) : "unexpected end");
            CloseMouse();
            break;
        }
        const auto count = static_cast<size_t>(bytes) / sizeof(input_event);
        m_mouse_records.insert(m_mouse_records.end(), batch, batch + count);
    }
}

void Compositor::ApplyOutputEvent(const Event& event)
{
    switch (event.kind)
    {
    case EventKind::Shown:
        m_round.BootVeil().ScreenShown(m_server.UiNow());
        m_output.SetShown(true);
        m_desk.Shown();
        m_seat.Shown();
        ReplayAbsolute(event.time_ms);
        m_round.Clock().Suspend(false);
        // What was damaged meanwhile stays damaged; the screen has to come back whole.
        m_stage.SetOutput(m_output.Width(), m_output.Height());
        break;
    case EventKind::Resized:
        // The kernel blanked the screen: everything is damaged and drawn again at the new size. The
        // work area, the snapped windows and the floating ones follow through the desk, which keeps
        // every window reachable.
        m_output.Resized();
        if (m_options.log)
        {
            printf("compositor: resized %dx%d\n", m_output.Width(), m_output.Height());
            fflush(stdout);
        }
        m_stage.SetOutput(m_output.Width(), m_output.Height());
        m_seat.SetOutput(m_output.Width(), m_output.Height());
        m_desk.SetOutput(m_output.Width(), m_output.Height());
        m_server.SetOutput(m_output.Width(), m_output.Height());
        break;
    case EventKind::Hidden:
        m_round.BootVeil().ScreenHidden(m_output.Width(), m_output.Height());
        m_output.SetShown(false);
        m_seat.Hidden(event.time_ms);
        m_desk.Hidden();
        m_server.EndPopups(0);
        m_round.Clock().Suspend(true);
        break;
    case EventKind::Press:
    case EventKind::Repeat:
    case EventKind::Release:
        if (m_stats && (event.code == KEY_F9 || event.code == KEY_F10))
        {
            StatsKey(event);
            break;
        }
        if (m_options.dev && event.kind == EventKind::Press && event.code == KEY_BACKSPACE &&
            (event.modifiers & ControlAlt) == ControlAlt)
        {
            // Under `desktop` the session ends, not the compositor alone. Not while the screen is
            // closed: the keys there are the lock's.
            if (!m_server.Closed())
            {
                if (m_control >= 0)
                {
                    SendControl(FeatherOS::Desktop::Session::ControlOp::ExitAsked, nullptr, 0);
                }
                else
                {
                    m_quit = true;
                }
            }
            break;
        }
        if (m_options.dev && m_options.mode_width != 0 && event.kind == EventKind::Press &&
            (event.code == KEY_PAGEDOWN || event.code == KEY_PAGEUP) &&
            (event.modifiers & ControlAlt) == ControlAlt)
        {
            if (event.code == KEY_PAGEDOWN)
            {
                m_output.SetMode(m_options.mode_width, m_options.mode_height);
            }
            else
            {
                m_output.SetMode(m_start_width, m_start_height);
            }
            break;
        }
        if (m_options.hold_animations != 0 && event.code == KEY_END &&
            (event.modifiers & ControlAlt) == ControlAlt)
        {
            // Only the press acts; the whole key stays from the clients and the desk.
            if (event.kind == EventKind::Press)
            {
                m_desk.EndAnimations();
            }
            break;
        }
        m_seat.KeyEvent(event.code, static_cast<KeyKind>(event.kind), event.modifiers,
                        event.time_ms);
        break;
    case EventKind::Unknown:
        break;
    }
}

// A tablet reports only the axes that changed, so an axis it moved on while the screen was away
// would stay wrong until it moves on that axis again. The pointer takes the tablet's place at
// once.
void Compositor::ReplayAbsolute(uint32_t time_ms)
{
    if (!m_has_away_x && !m_has_away_y)
    {
        return;
    }
    if (m_has_away_x)
    {
        m_seat.MouseRecord(EV_ABS, ABS_X, m_away_x, time_ms);
    }
    if (m_has_away_y)
    {
        m_seat.MouseRecord(EV_ABS, ABS_Y, m_away_y, time_ms);
    }
    m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time_ms);
    m_has_away_x = false;
    m_has_away_y = false;
}

void Compositor::ApplyMouse(const input_event& record)
{
    // A hidden console's pointer does not move.
    if (!m_output.Shown())
    {
        if (record.type == EV_ABS && record.code == ABS_X)
        {
            m_away_x = record.value;
            m_has_away_x = true;
        }
        else if (record.type == EV_ABS && record.code == ABS_Y)
        {
            m_away_y = record.value;
            m_has_away_y = true;
        }
        return;
    }
    if (record.type == EV_SYN && record.code == SYN_DROPPED)
    {
        m_seat.LostInput(MouseTime(record));
        return;
    }
    if (m_measuring && record.type == EV_ABS)
    {
        m_moved = true;
    }
    else if (m_measuring && m_moved && record.type == EV_SYN && record.code == SYN_REPORT)
    {
        m_moved = false;
        m_stats->CountInput();
        if (!m_has_input)
        {
            m_has_input = true;
            m_input_ms = MouseTime(record);
        }
    }
    m_seat.MouseRecord(record.type, record.code, record.value, MouseTime(record));
}

// Both lists are in time order, so merging them gives the order things happened in. A key before
// a click at the same tick goes first, so the click sees its modifiers.
bool Compositor::ApplyNextInput()
{
    const bool has_output = m_next_output < m_output_events.size();
    const bool has_mouse = m_next_mouse < m_mouse_records.size();
    if (m_quit || (!has_output && !has_mouse))
    {
        return false;
    }
    const bool output_first =
        has_output &&
        (!has_mouse || !FeatherOS::Desktop::TimeBefore(MouseTime(m_mouse_records[m_next_mouse]),
                                                       m_output_events[m_next_output].time_ms));
    const bool wakes = m_round.Blanked();
    if (output_first)
    {
        const Event& event = m_output_events[m_next_output++];
        if (!wakes)
        {
            ApplyOutputEvent(event);
        }
    }
    else
    {
        const input_event& record = m_mouse_records[m_next_mouse++];
        m_drop_report =
            (m_drop_report || wakes) && !(record.type == EV_SYN && record.code == SYN_REPORT);
        if (!wakes && !m_drop_report)
        {
            ApplyMouse(record);
        }
    }
    return true;
}

void Compositor::ShortcutsIgnored(uint64_t count)
{
    if (m_options.log && SpendWindowLine(NowMilliseconds()))
    {
        printf("compositor: shortcut registrations ignored %llu\n",
               static_cast<unsigned long long>(count));
        fflush(stdout);
    }
}

void Compositor::VeilGone()
{
    if (m_options.log)
    {
        puts("compositor: veil gone");
        fflush(stdout);
    }
}

void Compositor::StatsKey(const Event& event)
{
    if (event.kind != EventKind::Press)
    {
        return;
    }
    if (event.code == KEY_F9)
    {
        m_stats->Reset();
        m_budget_base = m_desk.BudgetEnds();
        m_desk.RecordResizeAnswers(true);
        m_has_input = false;
        m_moved = false;
        m_measuring = true;
        return;
    }
    if (m_measuring)
    {
        m_measuring = false;
        m_desk.RecordResizeAnswers(false);
        PrintStats();
    }
}

void Compositor::StatsFrame(int64_t start_us, int64_t painted_us, int64_t presented_us,
                            int64_t due_ms, const FeatherOS::Graphics::Region& changed)
{
    uint64_t pixels = 0;
    for (size_t index = 0; index < changed.RectangleCount(); ++index)
    {
        const FeatherOS::Graphics::Rectangle rectangle = changed.RectangleAt(index);
        pixels += static_cast<uint64_t>(rectangle.width) * static_cast<uint64_t>(rectangle.height);
    }
    FeatherOS::Desktop::FrameSample sample = {};
    sample.frame_us = Clamp32(presented_us - m_woke_us);
    sample.paint_us = Clamp32(painted_us - start_us);
    sample.present_us = Clamp32(presented_us - painted_us);
    sample.pixels = pixels > UINT32_MAX - 1 ? UINT32_MAX - 1 : static_cast<uint32_t>(pixels);
    const bool has_due = due_ms != FeatherOS::Desktop::NoDeadline;
    sample.late_us = has_due ? Clamp32(m_woke_us - due_ms * 1000) : 0;
    sample.timeout_us = FeatherOS::Desktop::NoTimeout;
    if (has_due)
    {
        m_stats->CountDue(due_ms);
        if (m_timed_out)
        {
            sample.timeout_us = sample.late_us;
        }
    }
    sample.activity = m_desk.CurrentActivity();
    sample.slipped = has_due && presented_us - due_ms * 1000 > FeatherOS::Desktop::FrameGrid * 1000;
    sample.input_us = FeatherOS::Desktop::NoInput;
    if (m_has_input)
    {
        // Event times are milliseconds modulo 2^32, so the age is taken in that arithmetic.
        const auto now_ms = static_cast<uint32_t>(presented_us / 1000);
        sample.input_us =
            Clamp32(static_cast<int64_t>(now_ms - m_input_ms) * 1000 + presented_us % 1000);
        m_has_input = false;
    }
    m_stats->Record(sample);
}

void Compositor::PrintStats() const
{
    using FeatherOS::Desktop::Activity;
    using FeatherOS::Desktop::Metric;
    printf("compositor: stats %s frames %llu slipped %llu skipped %llu inputs %llu stored %zu\n",
           FeatherOS::Desktop::ActivityName(m_stats->Busiest()),
           static_cast<unsigned long long>(m_stats->Frames()),
           static_cast<unsigned long long>(m_stats->Slipped()),
           static_cast<unsigned long long>(m_stats->Skipped()),
           static_cast<unsigned long long>(m_stats->Inputs()), m_stats->Stored());
    const struct
    {
        const char* name;
        Metric metric;
    } lines[] = {{"frame_us", Metric::Frame},     {"paint_us", Metric::Paint},
                 {"present_us", Metric::Present}, {"late_us", Metric::Late},
                 {"timeout_us", Metric::Timeout}, {"input_us", Metric::Input},
                 {"pixels", Metric::Pixels}};
    for (const auto& line : lines)
    {
        const FeatherOS::Desktop::Summary summary = m_stats->Summarize(line.metric);
        printf("compositor: stats %s n %zu median %u p95 %u max %u\n", line.name, summary.count,
               summary.median, summary.p95, summary.max);
    }
    const Activity activities[] = {Activity::None,       Activity::Drag,     Activity::Resize,
                                   Activity::Transition, Activity::Switcher, Activity::Overview};
    for (const Activity activity : activities)
    {
        printf("compositor: stats activity %s frames %llu\n",
               FeatherOS::Desktop::ActivityName(activity),
               static_cast<unsigned long long>(m_stats->FramesOf(activity)));
        for (const auto& line : {lines[0], lines[5]})
        {
            const FeatherOS::Desktop::Summary summary = m_stats->Summarize(line.metric, activity);
            printf("compositor: stats activity %s %s n %zu median %u p95 %u max %u\n",
                   FeatherOS::Desktop::ActivityName(activity), line.name, summary.count,
                   summary.median, summary.p95, summary.max);
        }
    }
    const FeatherOS::Desktop::Summary resizes = m_stats->SummarizeResizes();
    printf("compositor: stats resize answers %llu n %zu median %u p95 %u max %u\n",
           static_cast<unsigned long long>(m_stats->Resizes()), resizes.count, resizes.median,
           resizes.p95, resizes.max);
    // Only when one ran: the line has the form of a frame metric's.
    if (m_stats->Captures() != 0)
    {
        const FeatherOS::Desktop::Summary captures = m_stats->SummarizeCaptures();
        printf("compositor: stats capture n %zu median %u p95 %u max %u\n", captures.count,
               captures.median, captures.p95, captures.max);
    }
    printf("compositor: stats budget ended %llu\n",
           static_cast<unsigned long long>(m_desk.BudgetEnds() - m_budget_base));
    fflush(stdout);
}

int64_t Compositor::Time()
{
    return NowMilliseconds();
}

FeatherOS::Graphics::Surface* Compositor::Target()
{
    return m_output.Screen();
}

bool Compositor::Present(const FeatherOS::Graphics::Region& changed)
{
    return m_output.Present(changed) == Status::Ok;
}

bool Compositor::MayPresent()
{
    return !m_quit && m_output.Shown();
}

void Compositor::VeilFirstFrame(const FeatherOS::Desktop::Veil& veil,
                                const FeatherOS::Graphics::Surface& screen)
{
    if (m_options.log)
    {
        printf("compositor: veil first frame differs in %zu pixels\n", veil.Differences(screen));
        fflush(stdout);
    }
}

void Compositor::Composing()
{
    m_start_us = 0;
    m_due_ms = FeatherOS::Desktop::NoDeadline;
    if (m_measuring)
    {
        m_start_us = NowMicroseconds();
        m_due_ms = m_round.Clock().DueAt(m_start_us / 1000);
    }
}

void Compositor::Composed()
{
    m_painted_us = m_measuring ? NowMicroseconds() : 0;
}

void Compositor::FrameShown(const FeatherOS::Graphics::Region& changed)
{
    if (!m_measuring)
    {
        return;
    }
    const int64_t presented_us = NowMicroseconds();
    StatsFrame(m_start_us, m_painted_us, presented_us, m_due_ms, changed);
    for (size_t index = 0; index < m_desk.ResizeAnswerCount(); ++index)
    {
        m_stats->RecordResize(Clamp32(presented_us - m_desk.ResizeAnswerAt(index) * 1000));
    }
    m_desk.ClearResizeAnswers();
}

void Compositor::CaptureStarts()
{
    m_capture_us = m_measuring ? NowMicroseconds() : 0;
}

void Compositor::CaptureEnded()
{
    if (m_measuring && m_capture_us != 0)
    {
        m_stats->RecordCapture(Clamp32(NowMicroseconds() - m_capture_us));
    }
}

void Compositor::BudgetEnded(uint64_t ends, int64_t now)
{
    if (m_options.log && SpendWindowLine(now))
    {
        printf("compositor: budget ended the transitions (%llu so far)\n",
               static_cast<unsigned long long>(ends));
        fflush(stdout);
    }
}

void Compositor::Held(const std::vector<std::string>& names)
{
    for (const std::string& name : names)
    {
        printf("compositor: held %s\n", name.c_str());
    }
    if (!names.empty())
    {
        fflush(stdout);
    }
}

void Compositor::PresentFailed()
{
    printf("compositor: FB_PRESENT: %s\n", strerror(m_output.Error()));
}

// A window line that finds the budget spent is lost, and the next one that is printed says how
// many were.
bool Compositor::SpendWindowLine(int64_t now)
{
    if (!m_window_lines.Take(now))
    {
        m_window_lines.CountDropped();
        return false;
    }
    const uint64_t dropped = m_window_lines.TakeDropped();
    if (dropped != 0)
    {
        printf("compositor: %llu log lines dropped\n", static_cast<unsigned long long>(dropped));
    }
    return true;
}

// The scene file's text and its size are what the report is charged for; the pointer's line is
// printed with the rest but does not make the scene new (a moving pointer would otherwise print
// it again at every frame).
void Compositor::ReportIdle(int64_t now)
{
    if (!m_options.log || m_measuring || m_round.Frames() == m_frames_reported ||
        !m_output.Shown() || m_output.Behind() || m_stage.Pending() || m_desk.ResizeWaiting() ||
        m_desk.AnimationsPending() || m_desk.ThumbnailsPending() ||
        m_round.Clock().DueAt(now) != FeatherOS::Desktop::NoDeadline)
    {
        return;
    }
    FeatherOS::Desktop::SceneFile file;
    m_desk.Describe(&file);
    const std::string key = FeatherOS::Desktop::FormatSceneFile(file);
    const bool print_scene = key != m_scene_reported;
    if (m_seat.PointerSeen())
    {
        file.has_pointer = true;
        file.pointer_x = m_seat.X();
        file.pointer_y = m_seat.Y();
        file.pointer_name = FeatherOS::Desktop::PointerNameOf(m_desk.Pointer());
    }
    const std::string text =
        print_scene ? FeatherOS::Desktop::FormatSceneFile(file) : std::string();
    constexpr size_t UnitBytes = 8192;
    // The idle line is part of it.
    const auto lines = static_cast<int64_t>((text.size() + 64 + UnitBytes - 1) / UnitBytes);
    if (!m_report_lines.Take(now, lines))
    {
        m_log_retry = m_report_lines.NextAt(now, lines);
        return;
    }
    m_frames_reported = m_round.Frames();
    if (print_scene)
    {
        m_scene_reported = key;
        fputs(text.c_str(), stdout);
    }
    printf("compositor: idle after %llu frames\n",
           static_cast<unsigned long long>(m_round.Frames()));
    fflush(stdout);
}

// After the idle line, so the last client's frame is on the screen and its process has had the
// frame's time to finish exiting.
void Compositor::ReportResources(int64_t now)
{
    if (!m_options.log || m_measuring ||
        (m_server.ClientCount() == m_clients_reported &&
         m_server.ClientsGone() == m_gone_reported &&
         m_server.TotalBuffers() == m_buffers_reported) ||
        m_stage.Pending())
    {
        return;
    }
    if (!m_report_lines.Take(now))
    {
        m_log_retry = m_report_lines.NextAt(now);
        return;
    }
    PrintResources();
}

void Compositor::PrintResources()
{
    m_clients_reported = m_server.ClientCount();
    m_gone_reported = m_server.ClientsGone();
    m_buffers_reported = m_server.TotalBuffers();
    const Resources resources = MeasureResources();
    printf("compositor: resources clients %zu objects %zu fds %zu shared %llu gone %llu\n",
           m_clients_reported, resources.objects, resources.descriptors,
           static_cast<unsigned long long>(resources.shared_kilobytes),
           static_cast<unsigned long long>(m_gone_reported));
    fflush(stdout);
}

int32_t Compositor::Timeout(int64_t now_us) const
{
    const int64_t now = now_us / 1000;
    int32_t timeout = m_round.Timeout(now_us);
    // Only the frame's wait is rounded down (it may spin for the last millisecond); the others
    // round up, so that nothing else spins.
    const auto earlier = [&timeout, now](int64_t deadline)
    {
        if (deadline < 0)
        {
            return;
        }
        const int64_t wait = deadline > now ? deadline - now : 0;
        const auto limited = static_cast<int32_t>(wait > INT32_MAX ? INT32_MAX : wait);
        if (timeout < 0 || limited < timeout)
        {
            timeout = limited;
        }
    };
    earlier(m_transport.ResumeAt(now));
    earlier(m_log_retry);
    return timeout;
}

// A client that hung up is read before connections are taken: it may have been holding a place
// that a new connection needs, and a connection of the shell must not be refused for one that is
// already gone.
void Compositor::ReadHungUpClients(int64_t now, const std::vector<SocketTransport::Entry>& clients,
                                   const std::vector<pollfd>& polled)
{
    for (size_t index = 0; index < clients.size(); ++index)
    {
        if ((polled[FixedPolled + index].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0)
        {
            m_round.ReadClient(clients[index].id, now);
        }
    }
}

void Compositor::ReadClient(FeatherOS::Desktop::ClientId client, int64_t now)
{
    m_transport.ReadClient(client, now);
}

void Compositor::ReportRoles()
{
    // The screen closed when the key came; `desktop` is asked only now, after the input.
    if (m_server.TakeLockAsked())
    {
        SendControl(FeatherOS::Desktop::Session::ControlOp::LockAsked, nullptr, 0);
    }
    FeatherOS::Desktop::Session::DropGrant drop;
    while (m_server.TakeDropGrant(&drop))
    {
        SendControl(FeatherOS::Desktop::Session::ControlOp::DropGrant, &drop, sizeof(drop));
    }
    std::vector<uint64_t> refusals;
    m_server.TakeQuitRefusals(&refusals);
    for (const uint64_t process : refusals)
    {
        FeatherOS::Desktop::Session::QuitRefusal refusal = {};
        refusal.process_low = static_cast<uint32_t>(process);
        refusal.process_high = static_cast<uint32_t>(process >> 32);
        SendControl(FeatherOS::Desktop::Session::ControlOp::QuitRefused, &refusal, sizeof(refusal));
    }
    std::vector<uint64_t> processes;
    m_server.TakeUngreetedRoleHolders(&processes);
    std::vector<uint64_t> stuck;
    m_server.TakeStuckRoleHolders(&stuck);
    processes.insert(processes.end(), stuck.begin(), stuck.end());
    for (const uint64_t process : processes)
    {
        FeatherOS::Desktop::Session::Stuck stuck = {};
        stuck.process_low = static_cast<uint32_t>(process);
        stuck.process_high = static_cast<uint32_t>(process >> 32);
        SendControl(FeatherOS::Desktop::Session::ControlOp::Stuck, &stuck, sizeof(stuck));
    }
}

int Compositor::Run()
{
    if (!Start())
    {
        return 1;
    }
    m_start_width = m_output.Width();
    m_start_height = m_output.Height();
    if (m_options.log)
    {
        printf("compositor: ready %dx%d\n", m_output.Width(), m_output.Height());
        fflush(stdout);
        PrintResources();
    }
    if (m_options.stats)
    {
        m_stats = std::make_unique<FeatherOS::Desktop::FrameStats>(StatsCapacity);
    }
    StartClients();
    if (m_control >= 0)
    {
        FeatherOS::Desktop::Session::Ready ready = {};
        ready.width = static_cast<uint32_t>(m_output.Width());
        ready.height = static_cast<uint32_t>(m_output.Height());
        if (!SendControl(FeatherOS::Desktop::Session::ControlOp::Ready, &ready, sizeof(ready)))
        {
            puts("compositor: cannot tell desktop it is ready");
            return 1;
        }
    }
    std::vector<SocketTransport::Entry> clients;
    std::vector<pollfd> descriptors;
    std::vector<FeatherOS::Desktop::ClientId> readable;
    while (!m_quit && !m_round.Failed() && Terminated == 0)
    {
        const int64_t now_us = NowMicroseconds();
        const int64_t now = now_us / 1000;
        if (!m_children.empty())
        {
            ReapClients();
        }
        m_log_retry = -1;
        int32_t timeout = Timeout(now_us);
        if (timeout != 0)
        {
            ReportIdle(now);
            ReportResources(now);
            timeout = Timeout(now_us);
        }
        // POLLOUT only for a client with something queued, or poll would return at once for every
        // writable socket.
        m_transport.Clients(&clients);
        descriptors.clear();
        descriptors.push_back({m_output.Descriptor(), POLLIN, 0});
        descriptors.push_back({m_mouse, POLLIN, 0});
        descriptors.push_back({m_wake_reader, POLLIN, 0});
        descriptors.push_back({m_transport.ListenerDescriptor(now), POLLIN, 0});
        descriptors.push_back({m_control, POLLIN, 0});
        for (const SocketTransport::Entry& client : clients)
        {
            const short wanted = m_server.QueuedBytes(client.id) > 0 ? POLLIN | POLLOUT : POLLIN;
            descriptors.push_back({client.descriptor, wanted, 0});
        }
        const int ready = poll(descriptors.data(), descriptors.size(), timeout);
        if (ready < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            printf("compositor: poll: %s\n", strerror(errno));
            return 1;
        }
        if (m_stats)
        {
            m_woke_us = NowMicroseconds();
            m_timed_out = ready == 0;
        }
        constexpr int lost = POLLERR | POLLHUP | POLLNVAL;
        if ((descriptors[0].revents & lost) != 0)
        {
            puts("compositor: the screen was taken away");
            return 1;
        }
        if ((descriptors[1].revents & lost) != 0)
        {
            puts("compositor: /dev/mouse went away; no pointer");
            CloseMouse();
        }
        if ((descriptors[2].revents & POLLIN) != 0)
        {
            break;
        }
        DrainControl();
        if (m_quit)
        {
            break;
        }
        const int64_t woke = NowMilliseconds();
        m_round.Tick(woke);
        if (descriptors[3].revents != 0)
        {
            ReadHungUpClients(woke, clients, descriptors);
            m_transport.AcceptPending(woke);
        }
        if (!DrainOutput())
        {
            return 1;
        }
        const bool read_events = !m_output_events.empty();
        DrainMouse();
        m_next_output = 0;
        m_next_mouse = 0;
        m_round.ApplyInput();
        // Events that did not fit were the newest, so this comes after the ones that did.
        if (read_events && m_output.LostEvents())
        {
            m_seat.LostInput(m_output_events.back().time_ms);
            m_round.Settle();
        }
        // Each ready client in turn. A hang-up or an error is read too: the read finds the end and
        // the transport reports the client gone.
        readable.clear();
        for (size_t index = 0; index < clients.size(); ++index)
        {
            if ((descriptors[FixedPolled + index].revents & ~POLLOUT) != 0)
            {
                readable.push_back(clients[index].id);
            }
        }
        m_round.Finish(readable, woke);
    }
    if (m_options.log)
    {
        printf("compositor: transitions started %llu ended by the budget %llu\n",
               static_cast<unsigned long long>(m_desk.Started()),
               static_cast<unsigned long long>(m_desk.BudgetEnds()));
        fflush(stdout);
    }
    return m_round.Failed() ? 1 : 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    Options options;
    if (!ParseOptions(argc, argv, &options))
    {
        fputs(Usage, stderr);
        return 1;
    }
    Compositor compositor(options);
    if (options.session_fd >= 0)
    {
        // First thing, so that nothing the compositor starts can hold the channel's end, and above
        // the numbers a program's own descriptors tend to take.
        const int moved = fcntl(options.session_fd, F_DUPFD_CLOEXEC, 16);
        if (moved < 0)
        {
            printf("compositor: --session-fd %d: %s\n", options.session_fd, strerror(errno));
            return 1;
        }
        close(options.session_fd);
        const int flags = fcntl(moved, F_GETFL);
        if (flags < 0 || fcntl(moved, F_SETFL, flags | O_NONBLOCK) != 0)
        {
            close(moved);
            return 1;
        }
        compositor.AdoptControl(moved);
    }
    return compositor.Run();
}
