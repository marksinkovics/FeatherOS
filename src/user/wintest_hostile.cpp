#include "user/wintest_hostile.h"

#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/popup.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/client/test_pattern.h"
#include "user/desktop/client/window.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/surface.h"
#include "user/proc_values.h"

#include <featheros/framebuffer.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::Wintest
{

const char HostileHelp[] =
    "Robustness modes: clients that misbehave on purpose, each printing 'hostile <mode>: ...' "
    "lines\n"
    "with what it did and what the compositor answered (its Error code and text).\n"
    "  --crash [kill]       sets a window up, then dies while drawing into a second buffer, with "
    "a\n"
    "                       commit half sent: by a store through a null pointer, or with 'kill' "
    "by\n"
    "                       SIGKILL. --quiet prints nothing.\n"
    "  --churn n            starts n of 'wintest --crash kill --quiet' four at a time and prints\n"
    "                       MemFree and Shared before and after.\n"
    "  --lie-size           buffers whose memory object is smaller than the buffer, or unsized; "
    "one\n"
    "                       that is exactly big enough; ftruncate and munmap after the server "
    "mapped.\n"
    "  --lie-opaque [part|outside]  an ARGB window of transparent pixels claiming opaque areas it\n"
    "                       lacks: far past every edge (default), its top-left quarter\n"
    "                       (part) or from its middle outwards (outside). Waits for its gate "
    "file.\n"
    "  --bad-message [all|kind]  one protocol violation per connection; 'all' sends every kind "
    "and\n"
    "                       'list' prints their names.\n"
    "  --flood [ms [small|unseen|maps]]  requests as fast as the socket takes them for ms "
    "(default\n"
    "                       4000, 0 for ever), reading the answers; 'small' damages one pixel\n"
    "                       where it would damage the window, 'unseen' commits nothing, 'maps'\n"
    "                       makes and destroys a 32 MiB buffer in a loop;\n"
    "                       --signal-fd n writes a byte to n once the socket has been full;\n"
    "                       SIGTERM ends it.\n"
    "  --no-read [fill]     a window whose client never reads (waits for its gate file), or with\n"
    "                       'fill' sends commits that make the server answer until it cuts it "
    "off.\n"
    "  --hang               a window whose client reads but never answers Ping, until\n"
    "                       its gate file; then it answers.\n"
    "  --hang-popup         a window with a popup open whose client then stops reading and\n"
    "                       answering Ping, until its gate file; then it reads and says whether\n"
    "                       the compositor ended the popup meanwhile.\n"
    "  --many n [--offset k] [--size WxH]  n windows (96x64 unless sized) from n connections at\n"
    "                       once, all kept until the gate file; titles 'many k+1' on. One process\n"
    "                       has at most 8 connections.\n"
    "  --under-flood n [small|unseen|maps|none]  a window asks for n frames alone, then n with a "
    "--flood "
    "client running,\n"
    "                       and prints the times between its commit and the Frame ('none': "
    "alone).\n"
    "  --role-many [--offset k]  started by compositor --start-role shell: waits for its gate\n"
    "                       file, then opens three windows (and keeps them) like --many 3.\n"
    "  --stack [n|cover]    n (default 7) clients with five 1x1 windows each, all asking for\n"
    "                       frames and never reading, or with 'cover' one client with eight\n"
    "                       windows of 800x600 (started after the others, to be above them),\n"
    "                       until the gate file.\n"
    "  --hold-screen        owns the console's screen until its gate file, so that a compositor\n"
    "                       started meanwhile finds it taken.\n"
    "The modes that hold a window up (--lie-opaque, --no-read, --hang, --hang-popup, --many, "
    "--stack, "
    "--hold-screen) run "
    "in the\n"
    "background and go on when the file /tmp/hostile-<mode>.go exists. --tag t makes the mode's "
    "name\n"
    "<mode>-t in its lines and its gate file, for several processes of one mode.\n";

namespace
{

namespace D = FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;
namespace Wire = FeatherOS::Desktop::Wire;

using Bytes = std::vector<uint8_t>;

constexpr int ConnectMs = 5000;
constexpr int ReplyMs = 5000;
constexpr uint32_t SilentSeconds = 7;

char Mode[48] = "";
bool Quiet = false;

// One write, so that a line from this process is never cut by one from another.
void Say(const char* format, ...) __attribute__((format(printf, 1, 2)));
void Say(const char* format, ...)
{
    if (Quiet)
    {
        return;
    }
    char line[400];
    int length = snprintf(line, sizeof(line) - 1, "hostile %s: ", Mode);
    va_list arguments;
    va_start(arguments, format);
    length +=
        vsnprintf(line + length, sizeof(line) - 1 - static_cast<size_t>(length), format, arguments);
    va_end(arguments);
    if (length > static_cast<int>(sizeof(line)) - 2)
    {
        length = static_cast<int>(sizeof(line)) - 2;
    }
    line[length++] = '\n';
    [[maybe_unused]] const ssize_t written = write(1, line, static_cast<size_t>(length));
}

int64_t NowMicroseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}

int64_t NowMilliseconds()
{
    return NowMicroseconds() / 1000;
}

// The modes that hold a window up for the harness to look at run in the background, where they
// cannot read the terminal: the harness says "go on" by creating a file, which is removed here.
bool GateOpen()
{
    char path[64];
    snprintf(path, sizeof(path), "/tmp/hostile-%s.go", Mode);
    if (access(path, F_OK) != 0)
    {
        return false;
    }
    // The shell that created the file may still have it open, and the kernel refuses to remove an
    // open file (EBUSY): a file left behind would open the next gate at once.
    for (int attempt = 0; attempt < 100 && unlink(path) != 0 && errno == EBUSY; ++attempt)
    {
        usleep(10 * 1000);
    }
    return true;
}

volatile sig_atomic_t Stopped = 0;

void OnTerminate(int)
{
    Stopped = 1;
}

struct Tally
{
    uint32_t welcome = 0;
    uint32_t output = 0;
    uint32_t theme = 0;
    uint32_t configure = 0;
    uint32_t close = 0;
    uint32_t release = 0;
    uint32_t frame = 0;
    uint32_t enter = 0;
    uint32_t leave = 0;
    uint32_t motion = 0;
    uint32_t button = 0;
    uint32_t scroll = 0;
    uint32_t key = 0;
    uint32_t ping = 0;
    uint32_t last_ping = 0;
    uint32_t configure_serial = 0;
    bool error = false;
    uint32_t error_code = 0;
    char error_text[Wire::ErrorTextLength + 1] = {};
};

// The socket of a client that talks the protocol by hand.
class Link
{
public:
    Link() : m_decoder(Wire::Direction::Events) {}
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    bool Connect()
    {
        return m_peer.Connect(nullptr, ConnectMs);
    }
    int Fd() const
    {
        return m_peer.Descriptor();
    }
    bool Closed() const
    {
        return m_closed;
    }

    bool Write(const uint8_t* bytes, size_t length, int limit_ms = ReplyMs)
    {
        const int64_t until = NowMilliseconds() + limit_ms;
        while (length > 0)
        {
            const ssize_t sent = send(Fd(), bytes, length, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (sent > 0)
            {
                bytes += sent;
                length -= static_cast<size_t>(sent);
                continue;
            }
            if (sent < 0 && errno == EINTR)
            {
                continue;
            }
            if (sent < 0 && errno != EAGAIN)
            {
                // The server may have said why before it closed: read that first.
                Pump(0);
                m_closed = true;
                return false;
            }
            pollfd wait = {Fd(), POLLOUT | POLLIN, 0};
            poll(&wait, 1, 50);
            if ((wait.revents & POLLIN) != 0)
            {
                Pump(0);
            }
            if (NowMilliseconds() > until)
            {
                return false;
            }
        }
        return true;
    }

    // The descriptors travel with the first byte of one sendmsg.
    bool WriteWithFds(const uint8_t* bytes, size_t length, const int* fds, size_t count)
    {
        alignas(cmsghdr) char control[CMSG_SPACE(16 * sizeof(int))] = {};
        iovec vector = {const_cast<uint8_t*>(bytes), length};
        msghdr message = {};
        message.msg_iov = &vector;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = CMSG_SPACE(count * sizeof(int));
        cmsghdr* rights = CMSG_FIRSTHDR(&message);
        rights->cmsg_level = SOL_SOCKET;
        rights->cmsg_type = SCM_RIGHTS;
        rights->cmsg_len = CMSG_LEN(count * sizeof(int));
        memcpy(CMSG_DATA(rights), fds, count * sizeof(int));
        const int64_t until = NowMilliseconds() + ReplyMs;
        for (;;)
        {
            const ssize_t sent = sendmsg(Fd(), &message, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (sent >= 0)
            {
                return static_cast<size_t>(sent) == length ||
                       Write(bytes + sent, length - static_cast<size_t>(sent));
            }
            if (errno == EINTR)
            {
                continue;
            }
            if (errno != EAGAIN || NowMilliseconds() > until)
            {
                return false;
            }
            pollfd wait = {Fd(), POLLOUT | POLLIN, 0};
            poll(&wait, 1, 50);
            if ((wait.revents & POLLIN) != 0)
            {
                Pump(0);
            }
        }
    }

    template <typename Body> bool Request(uint32_t object, const Body& body)
    {
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::Encode(object, body, message, sizeof(message));
        return size != 0 && Write(message, size);
    }
    bool Bare(Wire::Opcode opcode, uint32_t object)
    {
        uint8_t message[Wire::HeaderSize];
        const size_t size = Wire::EncodeBare(opcode, object, message, sizeof(message));
        return size != 0 && Write(message, size);
    }

    // Reads what the server sent, waiting up to timeout_ms for the first of it. False once the
    // connection is over.
    bool Pump(int timeout_ms)
    {
        if (m_closed)
        {
            return false;
        }
        pollfd wait = {Fd(), POLLIN, 0};
        if (poll(&wait, 1, timeout_ms) <= 0)
        {
            return true;
        }
        for (int rounds = 0; rounds < 64; ++rounds)
        {
            uint8_t bytes[2048];
            const ssize_t count = recv(Fd(), bytes, sizeof(bytes), MSG_DONTWAIT);
            if (count > 0)
            {
                Absorb(bytes, static_cast<size_t>(count));
                continue;
            }
            if (count < 0 && (errno == EAGAIN || errno == EINTR))
            {
                return true;
            }
            m_closed = true;
            return false;
        }
        return true;
    }

    template <typename Done> bool Until(Done done, int limit_ms)
    {
        const int64_t until = NowMilliseconds() + limit_ms;
        while (!done())
        {
            const int64_t left = until - NowMilliseconds();
            if (left <= 0)
            {
                return false;
            }
            if (!Pump(static_cast<int>(std::min<int64_t>(left, 100))) && !done())
            {
                return false;
            }
        }
        return true;
    }

    bool Greet(const char* app_id)
    {
        Wire::Hello hello = {};
        hello.magic = Wire::Magic;
        hello.version = Wire::Version;
        Wire::CopyString(hello.app_id, Wire::AppIdLength, app_id);
        return Request(0, hello) &&
               Until([this] { return tally.welcome > 0 || tally.error || m_closed; }, ReplyMs) &&
               tally.welcome > 0;
    }

    Tally tally;

private:
    void Absorb(const uint8_t* bytes, size_t length)
    {
        size_t offset = 0;
        while (offset < length)
        {
            const size_t taken = m_decoder.Feed(bytes + offset, length - offset);
            offset += taken;
            for (;;)
            {
                Wire::Message message;
                const Wire::DecodeStatus status = m_decoder.Next(&message);
                if (status == Wire::DecodeStatus::Need)
                {
                    break;
                }
                if (status == Wire::DecodeStatus::Bad)
                {
                    m_closed = true;
                    return;
                }
                Note(message);
            }
            if (taken == 0)
            {
                return;
            }
        }
    }

    void Note(const Wire::Message& message)
    {
        switch (message.opcode)
        {
        case Wire::Opcode::Welcome:
            ++tally.welcome;
            break;
        case Wire::Opcode::Output:
            ++tally.output;
            break;
        case Wire::Opcode::Theme:
            ++tally.theme;
            break;
        case Wire::Opcode::Configure:
            ++tally.configure;
            tally.configure_serial = message.body.configure.serial;
            break;
        case Wire::Opcode::Close:
            ++tally.close;
            break;
        case Wire::Opcode::Release:
            ++tally.release;
            break;
        case Wire::Opcode::Frame:
            ++tally.frame;
            break;
        case Wire::Opcode::PointerEnter:
            ++tally.enter;
            break;
        case Wire::Opcode::PointerLeave:
            ++tally.leave;
            break;
        case Wire::Opcode::PointerMotion:
            ++tally.motion;
            break;
        case Wire::Opcode::PointerButton:
            ++tally.button;
            break;
        case Wire::Opcode::PointerScroll:
            ++tally.scroll;
            break;
        case Wire::Opcode::Key:
            ++tally.key;
            break;
        case Wire::Opcode::Ping:
            ++tally.ping;
            tally.last_ping = message.body.ping.serial;
            break;
        case Wire::Opcode::Error:
            tally.error = true;
            tally.error_code = message.body.error.code;
            memcpy(tally.error_text, message.body.error.text, Wire::ErrorTextLength);
            tally.error_text[Wire::ErrorTextLength] = '\0';
            break;
        default:
            break;
        }
    }

    D::SocketPeer m_peer;
    Wire::Decoder m_decoder;
    bool m_closed = false;
};

constexpr uint64_t PageBytes = 4096;

uint64_t RoundUp(uint64_t bytes)
{
    return (bytes + PageBytes - 1) / PageBytes * PageBytes;
}

// A memory object of the client, sized once, mapped if asked.
class Memory
{
public:
    Memory() = default;
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
    ~Memory()
    {
        Reset();
    }

    bool Make(uint64_t bytes, bool map = true)
    {
        Reset();
        m_fd = memfd_create("hostile", MFD_CLOEXEC);
        if (m_fd < 0)
        {
            return false;
        }
        m_bytes = RoundUp(bytes);
        if (ftruncate(m_fd, static_cast<off_t>(m_bytes)) != 0)
        {
            return false;
        }
        if (!map)
        {
            return true;
        }
        void* memory = mmap(nullptr, static_cast<size_t>(m_bytes), PROT_READ | PROT_WRITE,
                            MAP_SHARED, m_fd, 0);
        if (memory == MAP_FAILED)
        {
            return false;
        }
        m_pixels = static_cast<uint32_t*>(memory);
        return true;
    }

    // An object nobody sized: it has no memory.
    bool MakeUnsized()
    {
        Reset();
        m_fd = memfd_create("hostile", MFD_CLOEXEC);
        return m_fd >= 0;
    }

    void Unmap()
    {
        if (m_pixels != nullptr)
        {
            munmap(m_pixels, static_cast<size_t>(m_bytes));
            m_pixels = nullptr;
        }
    }
    void CloseDescriptor()
    {
        if (m_fd >= 0)
        {
            close(m_fd);
            m_fd = -1;
        }
    }
    void Reset()
    {
        Unmap();
        CloseDescriptor();
        m_bytes = 0;
    }

    int Fd() const
    {
        return m_fd;
    }
    uint32_t* Pixels() const
    {
        return m_pixels;
    }
    uint64_t Bytes() const
    {
        return m_bytes;
    }

private:
    int m_fd = -1;
    uint32_t* m_pixels = nullptr;
    uint64_t m_bytes = 0;
};

bool SendBuffer(Link* link, uint32_t number, uint32_t width, uint32_t height, uint32_t format,
                int fd)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size =
        Wire::Encode(number, Wire::CreateBuffer{width, height, format}, message, sizeof(message));
    return size != 0 && link->WriteWithFds(message, size, &fd, 1);
}

// A window as the library would make it: surface, one buffer holding the test pattern, attached
// and committed, with a frame asked for.
bool ShowWindow(Link* link, uint32_t surface, uint32_t buffer, uint32_t width, uint32_t height,
                uint32_t format, const char* title, Memory* memory)
{
    if (!link->Request(surface, Wire::CreateSurface{Wire::RoleWindow}))
    {
        return false;
    }
    Wire::SetTitle name = {};
    Wire::CopyString(name.title, Wire::TitleLength, title);
    if (!link->Request(surface, name) || !memory->Make(uint64_t{width} * height * 4))
    {
        return false;
    }
    G::Surface view = G::Surface::View(
        memory->Pixels(), static_cast<int32_t>(width), static_cast<int32_t>(height),
        format == Wire::FormatXrgb ? G::PixelFormat::Xrgb : G::PixelFormat::PremultipliedArgb);
    D::DrawTestPattern(&view, D::TestPatternSeed(title));
    return SendBuffer(link, buffer, width, height, format, memory->Fd()) &&
           link->Request(surface, Wire::Attach{buffer}) &&
           link->Request(surface, Wire::Damage{0, 0, static_cast<int32_t>(width),
                                               static_cast<int32_t>(height)}) &&
           link->Bare(Wire::Opcode::RequestFrame, surface) &&
           link->Request(surface, Wire::Commit{1});
}

bool Presented(Link* link)
{
    return link->Until([link] { return link->tally.frame > 0 || link->tally.error; }, 10000) &&
           link->tally.frame > 0;
}

// Header and body as given, with the size field as the caller wants it, whatever the body is.
Bytes Raw(uint16_t opcode, uint16_t size, uint32_t object, const void* body = nullptr,
          size_t body_size = 0)
{
    Bytes out(Wire::HeaderSize + body_size);
    memcpy(out.data(), &opcode, 2);
    memcpy(out.data() + 2, &size, 2);
    memcpy(out.data() + 4, &object, 4);
    if (body_size != 0)
    {
        memcpy(out.data() + Wire::HeaderSize, body, body_size);
    }
    return out;
}

Bytes Whole(uint16_t opcode, uint32_t object, const void* body, size_t body_size)
{
    return Raw(opcode, static_cast<uint16_t>(Wire::HeaderSize + body_size), object, body,
               body_size);
}

// What the server said when it ended the connection.
struct Verdict
{
    bool closed = false;
    bool error = false;
    uint32_t code = 0;
    char text[Wire::ErrorTextLength + 1] = {};
};

Verdict Settle(Link* link, int limit_ms)
{
    link->Until([link] { return link->Closed(); }, limit_ms);
    Verdict verdict;
    verdict.closed = link->Closed();
    verdict.error = link->tally.error;
    verdict.code = link->tally.error_code;
    memcpy(verdict.text, link->tally.error_text, sizeof(verdict.text));
    return verdict;
}

// Crash, churn

int RunCrash(bool by_kill)
{
    Link link;
    if (!link.Connect() || !link.Greet("hostile-crash"))
    {
        Say("cannot connect");
        return 1;
    }
    Memory first;
    Memory second;
    if (!ShowWindow(&link, 1, 1, 320, 200, Wire::FormatXrgb, "crash", &first))
    {
        Say("cannot show a window");
        return 1;
    }
    if (!Quiet && !Presented(&link))
    {
        Say("the window was not presented");
        return 1;
    }
    constexpr uint32_t Width = 320;
    constexpr uint32_t Height = 200;
    if (!second.Make(uint64_t{Width} * Height * 4) ||
        !SendBuffer(&link, 2, Width, Height, Wire::FormatXrgb, second.Fd()) ||
        !link.Request(1, Wire::Attach{2}) || !link.Request(1, Wire::Damage{0, 0, Width, Height}))
    {
        Say("cannot make the second buffer");
        return 1;
    }
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(1, Wire::Commit{1}, message, sizeof(message));
    link.Write(message, size > 6 ? 6 : size);
    Say("window up, dying in the middle of drawing by %s",
        by_kill ? "SIGKILL" : "a store through a null pointer");
    const size_t pixels = size_t{Width} * Height;
    volatile uint32_t* nowhere = nullptr;
    for (size_t index = 0; index < pixels; ++index)
    {
        second.Pixels()[index] = 0xFFFF00FFU;
        if (index == pixels / 2)
        {
            if (by_kill)
            {
                kill(getpid(), SIGKILL);
            }
            else
            {
                *nowhere = 1;
            }
        }
    }
    return 1;
}

int RunChurn(unsigned long count)
{
    constexpr unsigned long AtOnce = 4;
    const uint64_t free_before = User::FreeKilobytes();
    const uint64_t shared_before = User::SharedKilobytes();
    unsigned long killed = 0;
    unsigned long other = 0;
    char program[] = "wintest";
    char crash[] = "--crash";
    char kill_flag[] = "kill";
    char quiet[] = "--quiet";
    char* arguments[] = {program, crash, kill_flag, quiet, nullptr};
    for (unsigned long started = 0; started < count;)
    {
        pid_t children[AtOnce];
        unsigned long batch = 0;
        for (; batch < AtOnce && started < count; ++batch, ++started)
        {
            if (posix_spawnp(&children[batch], "wintest", nullptr, nullptr, arguments, environ) !=
                0)
            {
                Say("cannot start a client");
                return 1;
            }
        }
        for (unsigned long index = 0; index < batch; ++index)
        {
            int status = 0;
            waitpid(children[index], &status, 0);
            if (WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
            {
                ++killed;
            }
            else
            {
                ++other;
            }
        }
    }
    // The compositor drops a dead client when it reads its end of file, a moment after the
    // process has gone: wait for the object pages to be given back, within a limit.
    const int64_t until = NowMilliseconds() + 20000;
    while (User::SharedKilobytes() != shared_before && NowMilliseconds() < until)
    {
        usleep(50 * 1000);
    }
    Say("%lu clients killed mid-draw, %lu ended otherwise; MemFree before %llu after %llu KiB; "
        "Shared before %llu after %llu KiB",
        killed, other, static_cast<unsigned long long>(free_before),
        static_cast<unsigned long long>(User::FreeKilobytes()),
        static_cast<unsigned long long>(shared_before),
        static_cast<unsigned long long>(User::SharedKilobytes()));
    return killed == count ? 0 : 1;
}

// Lying about the memory

struct Outcome
{
    unsigned checked = 0;
    unsigned failed = 0;

    void Report(const char* name, bool good, const char* what)
    {
        ++checked;
        failed += good ? 0 : 1;
        Say("%s: %s: %s", name, good ? "ok" : "FAIL", what);
    }
};

// A buffer of width x height whose memory is what the caller made, sent on its own connection: the
// compositor must answer with Error `code` (or `alternative`) and close, or (code 0) take it and
// show the window.
void LieCase(Outcome* outcome, const char* name, uint32_t width, uint32_t height, uint32_t code,
             uint32_t alternative, void (*prepare)(Memory*))
{
    Link link;
    Memory memory;
    char what[160];
    if (!link.Connect() || !link.Greet("hostile-lie-size"))
    {
        outcome->Report(name, false, "cannot connect");
        return;
    }
    prepare(&memory);
    if (!link.Request(1, Wire::CreateSurface{Wire::RoleWindow}) ||
        !SendBuffer(&link, 1, width, height, Wire::FormatXrgb, memory.Fd()) ||
        !link.Request(1, Wire::Attach{1}) || !link.Bare(Wire::Opcode::RequestFrame, 1) ||
        !link.Request(1, Wire::Commit{1}))
    {
        // The server may have cut the connection while the rest was still being written.
        if (code == 0)
        {
            outcome->Report(name, false, "the requests could not be sent");
            return;
        }
    }
    if (code == 0)
    {
        const bool shown = Presented(&link);
        snprintf(what, sizeof(what), "%ux%u from a memory object of exactly its size %s", width,
                 height, shown ? "was shown" : "was not shown");
        outcome->Report(name, shown, what);
        return;
    }
    const Verdict verdict = Settle(&link, ReplyMs);
    snprintf(what, sizeof(what), "%ux%u: error %u \"%s\" (expected %u), closed %s", width, height,
             verdict.code, verdict.text, code, verdict.closed ? "yes" : "no");
    outcome->Report(name,
                    verdict.error && (verdict.code == code || verdict.code == alternative) &&
                        verdict.closed,
                    what);
}

void LieAfterMap(Outcome* outcome)
{
    Link link;
    Memory memory;
    char what[200];
    constexpr uint32_t Side = 64;
    if (!link.Connect() || !link.Greet("hostile-lie-size") ||
        !ShowWindow(&link, 1, 1, Side, Side, Wire::FormatXrgb, "lie", &memory) || !Presented(&link))
    {
        outcome->Report("after-map", false, "the window did not come up");
        return;
    }
    // The object was sized once; the server maps it by that size and would fault if it shrank.
    errno = 0;
    const int shrink = ftruncate(memory.Fd(), 0);
    const int shrink_errno = errno;
    errno = 0;
    const int half = ftruncate(memory.Fd(), static_cast<off_t>(PageBytes));
    const int half_errno = errno;
    errno = 0;
    const int grow = ftruncate(memory.Fd(), static_cast<off_t>(memory.Bytes() + PageBytes));
    const int grow_errno = errno;
    snprintf(what, sizeof(what),
             "ftruncate to 0 gives %d (errno %d), to one page %d (%d), larger %d (%d)", shrink,
             shrink_errno, half, half_errno, grow, grow_errno);
    outcome->Report("after-map-resize", shrink != 0 && half != 0 && grow != 0, what);

    // The client lets go of everything; the server's mapping keeps the object and the pixels.
    memory.Unmap();
    memory.CloseDescriptor();
    const uint32_t frames = link.tally.frame;
    const bool again = link.Bare(Wire::Opcode::RequestFrame, 1) &&
                       link.Request(1, Wire::Damage{0, 0, Side, Side}) &&
                       link.Request(1, Wire::Commit{1}) &&
                       link.Until([&link, frames] { return link.tally.frame > frames; }, ReplyMs);
    outcome->Report("after-map-release", again && !link.tally.error,
                    "the window drew again after the client unmapped and closed its object");
}

int RunLieSize()
{
    Outcome outcome;
    constexpr auto BadObjectMemory = static_cast<uint32_t>(Wire::ErrorCode::BadDescriptor);
    constexpr auto NoMemory = static_cast<uint32_t>(Wire::ErrorCode::NoMemory);
    LieCase(&outcome, "smaller", 64, 64, BadObjectMemory, 0,
            [](Memory* memory) { memory->Make(PageBytes); });
    LieCase(&outcome, "unsized", 16, 16, BadObjectMemory, 0,
            [](Memory* memory) { memory->MakeUnsized(); });
    LieCase(&outcome, "one-row-short", 33, 32, BadObjectMemory, 0,
            [](Memory* memory) { memory->Make(32 * 32 * 4); });
    // 64 MiB named, one page given: the kernel may refuse for either reason.
    LieCase(&outcome, "huge-claim", 4096, 4096, BadObjectMemory, NoMemory,
            [](Memory* memory) { memory->Make(PageBytes); });
    LieCase(&outcome, "exact", 32, 32, 0, 0, [](Memory* memory) { memory->Make(32 * 32 * 4); });
    // The largest buffer the server allows, backed for real: 64 MiB, the whole of a client's
    // budget.
    LieCase(&outcome, "largest", 4096, 4096, 0, 0,
            [](Memory* memory) { memory->Make(uint64_t{4096} * 4096 * 4, false); });
    LieAfterMap(&outcome);
    Say("%u checks, %u failed", outcome.checked, outcome.failed);
    return outcome.failed == 0 ? 0 : 1;
}

// Lying about opacity

int RunLieOpaque(const char* variant)
{
    constexpr uint32_t Width = 200;
    constexpr uint32_t Height = 120;
    Link link;
    Memory memory;
    if (!link.Connect() || !link.Greet("hostile-lie-opaque") ||
        !link.Request(1, Wire::CreateSurface{Wire::RoleWindow}) ||
        !memory.Make(uint64_t{Width} * Height * 4))
    {
        Say("cannot connect");
        return 1;
    }
    // Transparent black: where the compositor believes the claim it paints black, and nothing of
    // the client's own can show through.
    memset(memory.Pixels(), 0, static_cast<size_t>(Width) * Height * 4);
    Wire::SetOpaque claim = {-1000000000, -1000000000, INT32_MAX, INT32_MAX};
    const char* clipped = "the whole window";
    if (strcmp(variant, "part") == 0)
    {
        claim = Wire::SetOpaque{0, 0, Width / 2, Height / 2};
        clipped = "its top-left quarter";
    }
    else if (strcmp(variant, "outside") == 0)
    {
        // Its right and bottom edges overflow 32 bits.
        claim = Wire::SetOpaque{Width / 2, Height / 2, INT32_MAX, INT32_MAX};
        clipped = "its bottom-right quarter";
    }
    if (!SendBuffer(&link, 1, Width, Height, Wire::FormatPremultipliedArgb, memory.Fd()) ||
        !link.Request(1, Wire::Attach{1}) || !link.Request(1, claim) ||
        !link.Request(1, Wire::Damage{0, 0, Width, Height}) ||
        !link.Bare(Wire::Opcode::RequestFrame, 1) || !link.Request(1, Wire::Commit{1}) ||
        !Presented(&link))
    {
        Say("the window was not presented");
        return 1;
    }
    Say("%s: presented %ux%u transparent, claiming opaque %d %d %d %d, which counts for %s",
        variant, Width, Height, claim.x, claim.y, claim.width, claim.height, clipped);
    while (!GateOpen())
    {
        usleep(50 * 1000);
    }
    link.Pump(0);
    Say("%s: leaving, error %s", variant, link.tally.error ? "yes" : "none");
    return link.tally.error ? 1 : 0;
}

// Bad messages

struct Kind
{
    const char* name;
    uint32_t code;
    // Sends the violation on a connection that has said Hello (or not, for needs_hello false).
    bool (*run)(Link*);
    bool needs_hello;
};

constexpr uint32_t Bad = static_cast<uint32_t>(Wire::ErrorCode::BadMessage);
constexpr uint32_t BadObject = static_cast<uint32_t>(Wire::ErrorCode::BadObject);
constexpr uint32_t BadDescriptor = static_cast<uint32_t>(Wire::ErrorCode::BadDescriptor);
constexpr uint32_t Limit = static_cast<uint32_t>(Wire::ErrorCode::LimitExceeded);
constexpr uint32_t BadVersion = static_cast<uint32_t>(Wire::ErrorCode::BadVersion);

bool SendOne(Link* link, const Bytes& bytes)
{
    return link->Write(bytes.data(), bytes.size());
}

bool NewSurface(Link* link, uint32_t number)
{
    return link->Request(number, Wire::CreateSurface{Wire::RoleWindow});
}

template <typename Body> Bytes Make(uint32_t object, const Body& body)
{
    return Whole(static_cast<uint16_t>(Body::Op), object, &body, sizeof(Body));
}

bool SendWithFds(Link* link, const Bytes& bytes, const int* fds, size_t count)
{
    return link->WriteWithFds(bytes.data(), bytes.size(), fds, count);
}

bool WithMemory(Link* link, size_t count, uint32_t format = Wire::FormatXrgb)
{
    Memory memory;
    if (!memory.Make(PageBytes, false))
    {
        return false;
    }
    int fds[16];
    for (size_t index = 0; index < count; ++index)
    {
        fds[index] = memory.Fd();
    }
    return SendWithFds(link, Make(1, Wire::CreateBuffer{1, 1, format}), fds, count);
}

bool WithDescriptor(Link* link, int fd)
{
    return SendWithFds(link, Make(1, Wire::CreateBuffer{1, 1, Wire::FormatXrgb}), &fd, 1);
}

const Kind Kinds[] = {
    {"no-hello", Bad, [](Link* l) { return NewSurface(l, 1); }, false},
    {"bad-magic", Bad,
     [](Link* l)
     {
         Wire::Hello hello = {};
         hello.magic = 0x12345678;
         hello.version = Wire::Version;
         return l->Request(0, hello);
     },
     false},
    {"bad-version", BadVersion,
     [](Link* l)
     {
         Wire::Hello hello = {};
         hello.magic = Wire::Magic;
         hello.version = Wire::Version + 1;
         return l->Request(0, hello);
     },
     false},
    {"second-hello", Bad,
     [](Link* l)
     {
         Wire::Hello hello = {};
         hello.magic = Wire::Magic;
         hello.version = Wire::Version;
         return l->Request(0, hello);
     },
     true},
    {"size-header-only", Bad, [](Link* l)
     { return SendOne(l, Raw(static_cast<uint16_t>(Wire::Opcode::CreateSurface), 8, 1)); }, true},
    {"size-too-long", Bad,
     [](Link* l)
     {
         const uint32_t body[2] = {1, 0};
         return SendOne(l, Raw(static_cast<uint16_t>(Wire::Opcode::CreateSurface), 16, 1, body, 8));
     },
     true},
    {"size-odd", Bad,
     [](Link* l)
     {
         const uint8_t body[2] = {1, 0};
         return SendOne(l, Raw(static_cast<uint16_t>(Wire::Opcode::CreateSurface), 10, 1, body, 2));
     },
     true},
    {"size-huge", Bad, [](Link* l)
     { return SendOne(l, Raw(static_cast<uint16_t>(Wire::Opcode::Damage), 2000, 1)); }, true},
    {"size-zero", Bad, [](Link* l)
     { return SendOne(l, Raw(static_cast<uint16_t>(Wire::Opcode::Damage), 0, 1)); }, true},
    {"opcode-unknown", Bad, [](Link* l) { return SendOne(l, Raw(999, 8, 0)); }, true},
    {"opcode-event", Bad, [](Link* l)
     { return SendOne(l, Raw(static_cast<uint16_t>(Wire::Opcode::Frame), 12, 1, "\0\0\0", 4)); },
     true},
    {"string-overlong-utf8", Bad,
     [](Link* l)
     {
         char title[Wire::TitleLength] = {};
         title[0] = static_cast<char>(0xC0);
         title[1] = static_cast<char>(0x80);
         return SendOne(
             l, Whole(static_cast<uint16_t>(Wire::Opcode::SetTitle), 1, title, sizeof(title)));
     },
     true},
    {"string-unterminated", Bad,
     [](Link* l)
     {
         char title[Wire::TitleLength];
         memset(title, 'a', sizeof(title));
         return SendOne(
             l, Whole(static_cast<uint16_t>(Wire::Opcode::SetTitle), 1, title, sizeof(title)));
     },
     true},
    {"string-after-zero", Bad,
     [](Link* l)
     {
         char title[Wire::TitleLength] = {};
         title[0] = 'a';
         title[5] = 'b';
         return SendOne(
             l, Whole(static_cast<uint16_t>(Wire::Opcode::SetTitle), 1, title, sizeof(title)));
     },
     true},
    {"object-zero", Bad,
     [](Link* l) { return SendOne(l, Make(0, Wire::CreateSurface{Wire::RoleWindow})); }, true},
    {"surface-unknown", BadObject, [](Link* l) { return l->Request(7, Wire::Attach{0}); }, true},
    {"surface-in-use", BadObject, [](Link* l) { return NewSurface(l, 1) && NewSurface(l, 1); },
     true},
    {"buffer-unknown", BadObject,
     [](Link* l) { return NewSurface(l, 1) && l->Request(1, Wire::Attach{9}); }, true},
    {"buffer-in-use", BadObject, [](Link* l) { return WithMemory(l, 1) && WithMemory(l, 1); },
     true},
    {"buffer-on-two-surfaces", BadObject,
     [](Link* l)
     {
         return NewSurface(l, 1) && NewSurface(l, 2) && WithMemory(l, 1) &&
                l->Request(1, Wire::Attach{1}) && l->Request(2, Wire::Attach{1});
     },
     true},
    {"buffer-without-descriptor", BadDescriptor,
     [](Link* l) { return l->Request(1, Wire::CreateBuffer{1, 1, Wire::FormatXrgb}); }, true},
    {"descriptor-on-damage", BadDescriptor,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const int fd = memory.Fd();
         return NewSurface(l, 1) && SendWithFds(l, Make(1, Wire::Damage{0, 0, 1, 1}), &fd, 1);
     },
     true},
    {"descriptor-on-hello", BadDescriptor,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const int fd = memory.Fd();
         Wire::Hello hello = {};
         hello.magic = Wire::Magic;
         hello.version = Wire::Version;
         return SendWithFds(l, Make(0, hello), &fd, 1);
     },
     false},
    {"descriptors-three", BadDescriptor, [](Link* l) { return WithMemory(l, 3); }, true},
    {"descriptors-eight", BadDescriptor, [](Link* l) { return WithMemory(l, 8); }, true},
    {"descriptor-after-half-a-message", BadDescriptor,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const Bytes whole = Make(1, Wire::CreateBuffer{1, 1, Wire::FormatXrgb});
         const int fd = memory.Fd();
         return l->Write(whole.data(), 4) &&
                l->WriteWithFds(whole.data() + 4, whole.size() - 4, &fd, 1);
     },
     true},
    {"descriptor-a-file", BadDescriptor,
     [](Link* l)
     {
         const int file = open("/proc/meminfo", O_RDONLY);
         const bool sent = file >= 0 && WithDescriptor(l, file);
         if (file >= 0)
         {
             close(file);
         }
         return sent;
     },
     true},
    {"descriptor-null-device", BadDescriptor,
     [](Link* l)
     {
         const int file = open("/dev/null", O_RDWR);
         const bool sent = file >= 0 && WithDescriptor(l, file);
         if (file >= 0)
         {
             close(file);
         }
         return sent;
     },
     true},
    {"descriptor-a-pipe", BadDescriptor,
     [](Link* l)
     {
         int ends[2];
         if (pipe(ends) != 0)
         {
             return false;
         }
         const bool sent = WithDescriptor(l, ends[0]);
         close(ends[0]);
         close(ends[1]);
         return sent;
     },
     true},
    {"descriptor-the-terminal", BadDescriptor,
     [](Link* l) { return WithDescriptor(l, isatty(0) ? 0 : 1); }, true},
    // A local socket cannot be sent over a local socket (EINVAL); an IP socket can.
    {"descriptor-a-tcp-socket", BadDescriptor,
     [](Link* l)
     {
         const int tcp = socket(AF_INET, SOCK_STREAM, 0);
         const bool sent = tcp >= 0 && WithDescriptor(l, tcp);
         if (tcp >= 0)
         {
             close(tcp);
         }
         return sent;
     },
     true},
    {"buffer-format", Bad, [](Link* l) { return WithMemory(l, 1, 9); }, true},
    {"buffer-width-zero", Limit,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const int fd = memory.Fd();
         return SendWithFds(l, Make(1, Wire::CreateBuffer{0, 5, Wire::FormatXrgb}), &fd, 1);
     },
     true},
    {"buffer-side-too-long", Limit,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const int fd = memory.Fd();
         return SendWithFds(l, Make(1, Wire::CreateBuffer{4097, 1, Wire::FormatXrgb}), &fd, 1);
     },
     true},
    {"buffer-size-overflows-32-bits", Limit,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const int fd = memory.Fd();
         return SendWithFds(
             l, Make(1, Wire::CreateBuffer{UINT32_MAX, UINT32_MAX, Wire::FormatXrgb}), &fd, 1);
     },
     true},
    {"role", Bad, [](Link* l) { return l->Request(1, Wire::CreateSurface{9}); }, true},
    {"pointer-shape", Bad,
     [](Link* l) { return NewSurface(l, 1) && l->Request(1, Wire::SetPointer{99}); }, true},
    {"serial-never-sent", Bad,
     [](Link* l) { return NewSurface(l, 1) && l->Request(1, Wire::Commit{99}); }, true},
    {"pong-never-asked", Bad, [](Link* l) { return l->Request(0, Wire::Pong{99}); }, true},
    {"ninth-surface", Limit,
     [](Link* l)
     {
         for (uint32_t number = 1; number <= Wire::MaxSurfacesPerClient + 1; ++number)
         {
             if (!NewSurface(l, number))
             {
                 return false;
             }
         }
         return true;
     },
     true},
    {"seventeenth-buffer", Limit,
     [](Link* l)
     {
         Memory memory;
         memory.Make(PageBytes, false);
         const int fd = memory.Fd();
         for (uint32_t number = 1; number <= Wire::MaxBuffersPerClient + 1; ++number)
         {
             if (!SendWithFds(l, Make(number, Wire::CreateBuffer{1, 1, Wire::FormatXrgb}), &fd, 1))
             {
                 return false;
             }
         }
         return true;
     },
     true},
    {"mapped-bytes", Limit,
     [](Link* l)
     {
         // One 16 MiB object passed five times: the server counts each mapping.
         Memory memory;
         if (!memory.Make(uint64_t{16} * 1024 * 1024, false))
         {
             return false;
         }
         const int fd = memory.Fd();
         for (uint32_t number = 1; number <= 5; ++number)
         {
             if (!SendWithFds(l, Make(number, Wire::CreateBuffer{2048, 2048, Wire::FormatXrgb}),
                              &fd, 1))
             {
                 return false;
             }
         }
         return true;
     },
     true},
    {"silent", Bad, [](Link*) { return true; }, false},
};
constexpr size_t KindCount = sizeof(Kinds) / sizeof(Kinds[0]);

bool RunKind(const Kind& kind, Outcome* outcome)
{
    Link link;
    char what[200];
    if (!link.Connect() || (kind.needs_hello && !link.Greet("hostile-bad-message")))
    {
        outcome->Report(kind.name, false, "cannot connect");
        return false;
    }
    kind.run(&link);
    // The server may have closed the connection before the last request was written.
    const bool silent = strcmp(kind.name, "silent") == 0;
    const Verdict verdict = Settle(&link, silent ? 10000 : ReplyMs);
    snprintf(what, sizeof(what), "error %u \"%s\", expected %u, connection %s", verdict.code,
             verdict.text, kind.code, verdict.closed ? "closed" : "still open");
    const bool good = verdict.error && verdict.code == kind.code && verdict.closed;
    outcome->Report(kind.name, good, what);
    return good;
}

int RunBadMessage(const char* which)
{
    Outcome outcome;
    if (strcmp(which, "list") == 0)
    {
        for (const Kind& kind : Kinds)
        {
            printf("%s\n", kind.name);
        }
        return 0;
    }
    bool found = false;
    for (const Kind& kind : Kinds)
    {
        if (strcmp(which, "all") == 0 || strcmp(which, kind.name) == 0)
        {
            found = true;
            RunKind(kind, &outcome);
        }
    }
    if (!found)
    {
        Say("no such kind: %s", which);
        return 2;
    }
    Say("%u kinds, %u failed", outcome.checked, outcome.failed);
    return outcome.failed == 0 ? 0 : 1;
}

// Flood

struct FloodState
{
    uint32_t round = 0;
    uint32_t current = 1;
    uint64_t requests = 0;
    // Requests with no effect on the picture (nothing is committed), or commits that damage one
    // pixel instead of the window.
    bool unseen = false;
    bool small = false;
};

template <typename Body> void Append(Bytes* out, uint32_t object, const Body& body)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(object, body, message, sizeof(message));
    out->insert(out->end(), message, message + size);
}

void AppendBare(Bytes* out, Wire::Opcode opcode, uint32_t object)
{
    uint8_t message[Wire::HeaderSize];
    const size_t size = Wire::EncodeBare(opcode, object, message, sizeof(message));
    out->insert(out->end(), message, message + size);
}

constexpr int32_t FloodWidth = 400;
constexpr int32_t FloodHeight = 300;

// One round of requests that are all valid: damage, a frame asked for, a buffer swapped in, a
// title, a shape, now and then the window unmapped and mapped again.
void FloodRound(Bytes* out, FloodState* state)
{
    const uint32_t round = ++state->round;
    const uint32_t other = state->current == 1 ? 2 : 1;
    const auto side = static_cast<int32_t>(round % 90);
    if (state->unseen)
    {
        Wire::SetTitle title = {};
        char text[32];
        snprintf(text, sizeof(text), "flood %u", round);
        Wire::CopyString(title.title, Wire::TitleLength, text);
        Append(out, 1, title);
        Append(out, 1,
               Wire::Damage{static_cast<int32_t>(round % 300), static_cast<int32_t>(round % 200),
                            50 + side, 40 + side});
        Append(out, 1, Wire::Attach{state->current});
        Append(out, 1, Wire::SetOpaque{1, 1, 100, 100});
        Append(out, 1, Wire::SetPointer{1 + round % Wire::PointerShapeCount});
        Append(out, 1, Wire::SetSizeLimits{0, 0, 4096, 4096});
        state->requests += 6;
        return;
    }
    const int32_t width = state->small ? 1 : 50 + side;
    const int32_t height = state->small ? 1 : 40 + side;
    Append(out, 1,
           Wire::Damage{static_cast<int32_t>(round % 300), static_cast<int32_t>(round % 200), width,
                        height});
    AppendBare(out, Wire::Opcode::RequestFrame, 1);
    Append(out, 1, Wire::Attach{other});
    Append(out, 1, Wire::Commit{1});
    state->current = other;
    Append(out, 1,
           state->small ? Wire::Damage{static_cast<int32_t>(round % 400), 0, 1, 1}
                        : Wire::Damage{0, 0, FloodWidth, FloodHeight});
    Append(out, 1, Wire::Commit{1});
    state->requests += 6;
    if (round % 4 == 0)
    {
        Wire::SetTitle title = {};
        char text[32];
        snprintf(text, sizeof(text), "flood %u", round);
        Wire::CopyString(title.title, Wire::TitleLength, text);
        Append(out, 1, title);
        ++state->requests;
    }
    if (round % 5 == 0)
    {
        Append(out, 1, Wire::SetPointer{1 + round % Wire::PointerShapeCount});
        ++state->requests;
    }
    if (round % 8 == 0)
    {
        Append(out, 1, Wire::SetOpaque{1, 1, 100, 100});
        Append(out, 1, Wire::SetSizeLimits{0, 0, 4096, 4096});
        state->requests += 2;
    }
    if (round % 16 == 0)
    {
        Append(out, 1, Wire::Attach{0});
        Append(out, 1, Wire::Commit{1});
        Append(out, 1, Wire::Attach{state->current});
        Append(out, 1, Wire::Commit{1});
        state->requests += 4;
    }
}

struct FloodResult
{
    uint64_t requests = 0;
    uint64_t bytes = 0;
    int64_t milliseconds = 0;
    bool cut_off = false;
    int error = 0;
};

// Sends until `duration_ms` is over (0: for ever) or the server ends the connection, as fast as
// the socket takes it. With `read` the answers are read and dropped.
FloodResult Flood(Link* link, int64_t duration_ms, bool read, int signal_fd, uint64_t byte_limit,
                  const char* flavour = nullptr)
{
    FloodResult result;
    FloodState state;
    state.unseen = flavour != nullptr && strcmp(flavour, "unseen") == 0;
    state.small = flavour != nullptr && strcmp(flavour, "small") == 0;
    Bytes batch;
    size_t at = 0;
    unsigned sends = 0;
    // The flood has begun once the socket has been full, or, when the compositor keeps up with
    // requests that cost it nothing, once more bytes went in than any socket holds.
    constexpr uint64_t BeganBytes = 1024 * 1024;
    const auto announce = [&signal_fd]
    {
        if (signal_fd >= 0)
        {
            const char byte = 1;
            [[maybe_unused]] const ssize_t written = write(signal_fd, &byte, 1);
            close(signal_fd);
            signal_fd = -1;
        }
    };
    const int64_t started = NowMilliseconds();
    for (;;)
    {
        const int64_t now = NowMilliseconds();
        if ((duration_ms > 0 && now - started >= duration_ms) ||
            (byte_limit != 0 && result.bytes >= byte_limit) || Stopped != 0)
        {
            break;
        }
        if (at == batch.size())
        {
            batch.clear();
            at = 0;
            while (batch.size() < 4096)
            {
                FloodRound(&batch, &state);
            }
        }
        const ssize_t sent =
            send(link->Fd(), batch.data() + at, batch.size() - at, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent > 0)
        {
            at += static_cast<size_t>(sent);
            result.bytes += static_cast<uint64_t>(sent);
            if (result.bytes >= BeganBytes)
            {
                announce();
            }
            if (read && ++sends % 8 == 0)
            {
                link->Pump(0);
            }
            continue;
        }
        if (sent < 0 && errno == EINTR)
        {
            continue;
        }
        if (sent < 0 && errno != EAGAIN)
        {
            result.cut_off = true;
            result.error = errno;
            break;
        }
        // The socket is full: the compositor is reading as fast as it will.
        announce();
        pollfd wait = {link->Fd(), static_cast<short>(POLLOUT | (read ? POLLIN : 0)), 0};
        poll(&wait, 1, 50);
        if ((wait.revents & (POLLERR | POLLHUP)) != 0)
        {
            result.cut_off = true;
            break;
        }
        if (read && (wait.revents & POLLIN) != 0 && !link->Pump(0))
        {
            result.cut_off = true;
            break;
        }
    }
    result.requests = state.requests;
    result.milliseconds = NowMilliseconds() - started;
    return result;
}

bool FloodSetup(Link* link)
{
    Memory first;
    Memory second;
    // The objects stay mapped by the server; the client's own copies are not needed.
    if (!link->Connect() || !link->Greet("hostile-flood") ||
        !link->Request(1, Wire::CreateSurface{Wire::RoleWindow}) ||
        !first.Make(uint64_t{FloodWidth} * FloodHeight * 4) ||
        !second.Make(uint64_t{FloodWidth} * FloodHeight * 4))
    {
        return false;
    }
    G::Surface view = G::Surface::View(first.Pixels(), FloodWidth, FloodHeight);
    D::DrawTestPattern(&view, D::TestPatternSeed("flood"));
    G::Surface other = G::Surface::View(second.Pixels(), FloodWidth, FloodHeight);
    D::DrawTestPattern(&other, D::TestPatternSeed("flood"));
    return SendBuffer(link, 1, FloodWidth, FloodHeight, Wire::FormatXrgb, first.Fd()) &&
           SendBuffer(link, 2, FloodWidth, FloodHeight, Wire::FormatXrgb, second.Fd()) &&
           link->Request(1, Wire::Attach{1}) && link->Request(1, Wire::Commit{1});
}

// CreateBuffer of one 32 MiB object and DestroyBuffer of it, over and over: every pair is a mapping
// and an unmapping of 8192 pages by the compositor.
FloodResult FloodMaps(Link* link, int64_t duration_ms, int signal_fd)
{
    constexpr uint32_t Width = 4096;
    constexpr uint32_t Height = 2048;
    constexpr uint32_t Number = 3;
    FloodResult result;
    Memory object;
    if (!object.Make(uint64_t{Width} * Height * 4, false))
    {
        result.cut_off = true;
        return result;
    }
    const int64_t started = NowMilliseconds();
    while (Stopped == 0 && (duration_ms == 0 || NowMilliseconds() - started < duration_ms))
    {
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::Encode(
            Number, Wire::CreateBuffer{Width, Height, Wire::FormatXrgb}, message, sizeof(message));
        const int fd = object.Fd();
        if (!link->WriteWithFds(message, size, &fd, 1) ||
            !link->Bare(Wire::Opcode::DestroyBuffer, Number))
        {
            result.cut_off = true;
            break;
        }
        result.requests += 2;
        result.bytes += size + Wire::HeaderSize;
        link->Pump(0);
        if (signal_fd >= 0 && result.requests >= 64)
        {
            const char byte = 1;
            [[maybe_unused]] const ssize_t written = write(signal_fd, &byte, 1);
            close(signal_fd);
            signal_fd = -1;
        }
    }
    result.milliseconds = NowMilliseconds() - started;
    return result;
}

int RunFlood(int64_t duration_ms, int signal_fd, const char* flavour)
{
    struct sigaction action = {};
    action.sa_handler = OnTerminate;
    sigaction(SIGTERM, &action, nullptr);
    Link link;
    if (!FloodSetup(&link))
    {
        Say("cannot set the window up");
        return 1;
    }
    const bool maps = flavour != nullptr && strcmp(flavour, "maps") == 0;
    const FloodResult result = maps ? FloodMaps(&link, duration_ms, signal_fd)
                                    : Flood(&link, duration_ms, true, signal_fd, 0, flavour);
    link.Pump(0);
    Say("%llu requests, %llu bytes in %lld ms (%llu requests a second); the server %s; answers "
        "heard: frame %u release %u configure %u ping %u; error %u \"%s\"",
        static_cast<unsigned long long>(result.requests),
        static_cast<unsigned long long>(result.bytes), static_cast<long long>(result.milliseconds),
        static_cast<unsigned long long>(
            result.requests * 1000 /
            static_cast<uint64_t>(std::max<int64_t>(result.milliseconds, 1))),
        result.cut_off ? "cut the connection" : "kept it", link.tally.frame, link.tally.release,
        link.tally.configure, link.tally.ping, link.tally.error_code, link.tally.error_text);
    return 0;
}

int RunNoReadFill()
{
    Link link;
    if (!FloodSetup(&link))
    {
        Say("cannot set the window up");
        return 1;
    }
    constexpr uint64_t Limit = uint64_t{32} * 1024 * 1024;
    const FloodResult result = Flood(&link, 60000, false, -1, Limit);
    // What the server queued before it gave up is still there to read.
    link.Pump(100);
    Say("fill: sent %llu requests (%llu bytes) in %lld ms without reading; the server %s (error "
        "%d); "
        "read afterwards: release %u configure %u frame %u error %u",
        static_cast<unsigned long long>(result.requests),
        static_cast<unsigned long long>(result.bytes), static_cast<long long>(result.milliseconds),
        result.cut_off ? "cut the connection" : "kept it", result.error, link.tally.release,
        link.tally.configure, link.tally.frame, link.tally.error_code);
    return result.cut_off ? 0 : 1;
}

// A window of the client library, counting what it is told.
class Counting final : public D::Listener
{
public:
    void OnFrame(D::Window*, uint32_t) override
    {
        ++frames;
        frame_at = NowMicroseconds();
    }
    void OnPointerEnter(D::Window*, int32_t, int32_t) override
    {
        ++enters;
    }
    void OnPointerMotion(D::Window*, int32_t, int32_t, uint32_t) override
    {
        ++motions;
    }
    void OnPointerButton(D::Window*, uint32_t, bool, uint32_t, uint32_t) override
    {
        ++buttons;
    }
    void OnKey(D::Window*, uint32_t, uint32_t, uint32_t, uint32_t) override
    {
        ++keys;
    }
    void OnKeyEnter(D::Window*, uint32_t) override
    {
        ++key_enters;
    }
    void OnPopupDone(D::Window*) override
    {
        ++popup_dones;
    }
    void OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text) override
    {
        disconnected = true;
        why = reason;
        error_code = code;
        snprintf(error_text, sizeof(error_text), "%s", text);
    }

    uint32_t frames = 0;
    int64_t frame_at = 0;
    uint32_t enters = 0;
    uint32_t motions = 0;
    uint32_t buttons = 0;
    uint32_t keys = 0;
    uint32_t key_enters = 0;
    uint32_t popup_dones = 0;
    bool disconnected = false;
    D::DisconnectReason why = D::DisconnectReason::None;
    uint32_t error_code = 0;
    char error_text[Wire::ErrorTextLength + 1] = {};
};

// A connection and a window of the library, drawn once and presented.
struct LibraryWindow
{
    D::SocketPeer peer;
    D::Connection connection{&peer};
    Counting counts;
    D::Window window;

    bool Open(const char* title, uint32_t width, uint32_t height, bool argb = false)
    {
        connection.SetListener(&counts);
        if (!peer.Connect(nullptr, ConnectMs) || !connection.Open("hostile"))
        {
            return false;
        }
        if (!window.Create(&connection, width, height,
                           argb ? G::PixelFormat::PremultipliedArgb : G::PixelFormat::Xrgb))
        {
            return false;
        }
        window.SetTitle(title);
        const int64_t until = NowMilliseconds() + ReplyMs;
        while (!window.Configured() && NowMilliseconds() < until)
        {
            if (connection.Dispatch(100) < 0)
            {
                return false;
            }
        }
        return window.Configured();
    }

    // Draws the pattern once and waits for the Frame that follows it.
    bool Draw(const char* title)
    {
        G::Region stale;
        G::Surface* surface = window.BeginDraw(&stale);
        if (surface == nullptr)
        {
            return false;
        }
        D::DrawTestPattern(surface, D::TestPatternSeed(title));
        const uint32_t before = counts.frames;
        window.RequestFrame();
        window.EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
        const int64_t until = NowMilliseconds() + 10000;
        while (counts.frames == before && NowMilliseconds() < until)
        {
            if (connection.Dispatch(100) < 0)
            {
                return false;
            }
        }
        return counts.frames > before;
    }
};

int RunNoRead()
{
    LibraryWindow client;
    if (!client.Open("noread", 248, 168) || !client.Draw("noread"))
    {
        Say("cannot show the window");
        return 1;
    }
    Say("window up; not reading, not answering Ping");
    // Nothing is read from here on, so the window is a client that stopped.
    const int64_t stopped_at = NowMilliseconds();
    bool announced = false;
    while (!GateOpen())
    {
        if (!announced &&
            NowMilliseconds() - stopped_at >= static_cast<int64_t>(SilentSeconds) * 1000)
        {
            announced = true;
            Say("%u s without reading", SilentSeconds);
        }
        usleep(50 * 1000);
    }
    while (client.connection.Dispatch(0) > 0)
    {
    }
    Say("read now: enter %u motion %u button %u key %u; connection %s", client.counts.enters,
        client.counts.motions, client.counts.buttons, client.counts.keys,
        client.counts.disconnected ? "ended" : "alive");
    return client.counts.disconnected ? 1 : 0;
}

// Hang

int RunHang()
{
    Link link;
    Memory memory;
    if (!link.Connect() || !link.Greet("hostile-hang") ||
        !ShowWindow(&link, 1, 1, 256, 176, Wire::FormatXrgb, "hang", &memory) || !Presented(&link))
    {
        Say("cannot show the window");
        return 1;
    }
    Say("window up; reading, never answering Ping");
    int64_t ping_at = 0;
    bool announced = false;
    uint32_t motion_at_announce = 0;
    uint32_t enter_at_announce = 0;
    for (;;)
    {
        link.Pump(100);
        if (link.Closed())
        {
            Say("the connection ended: error %u \"%s\"", link.tally.error_code,
                link.tally.error_text);
            return 1;
        }
        if (ping_at == 0 && link.tally.ping > 0)
        {
            ping_at = NowMilliseconds();
            Say("ping %u seen, not answering", link.tally.last_ping);
        }
        if (!announced && ping_at != 0 &&
            NowMilliseconds() - ping_at >= static_cast<int64_t>(SilentSeconds) * 1000)
        {
            announced = true;
            motion_at_announce = link.tally.motion;
            enter_at_announce = link.tally.enter;
            Say("%u s without an answer", SilentSeconds);
        }
        if (announced && GateOpen())
        {
            break;
        }
    }
    link.Pump(0);
    Say("heard while silent: enter %u motion %u", link.tally.enter - enter_at_announce,
        link.tally.motion - motion_at_announce);
    const uint32_t motion_before = link.tally.motion;
    if (!link.Request(0, Wire::Pong{link.tally.last_ping}))
    {
        Say("the connection ended before the answer: error %u \"%s\"", link.tally.error_code,
            link.tally.error_text);
        return 1;
    }
    Say("answered");
    const bool moved =
        link.Until([&link, motion_before] { return link.tally.motion > motion_before; }, 10000);
    Say("motion after the answer: %s", moved ? "yes" : "no");
    return moved ? 0 : 1;
}

// Hang popup

int RunHangPopup()
{
    LibraryWindow client;
    if (!client.Open("hangpopup", 256, 176) || !client.Draw("hangpopup"))
    {
        Say("cannot show the window");
        return 1;
    }
    Say("window up; waiting for the focus");
    while (client.counts.key_enters == 0)
    {
        if (client.connection.Dispatch(100) < 0)
        {
            Say("the connection ended");
            return 1;
        }
    }
    D::Popup popup;
    const D::PopupPlacement placement = {G::Rectangle{150, 100, 1, 1}, D::PopupSide::Below,
                                         D::PopupMargin{0, 0, 0, 0}};
    G::Region stale;
    G::Surface* surface = nullptr;
    if (popup.Open(client.window, placement, 80, 50, D::PopupKind::Popup))
    {
        surface = popup.Surface()->BeginDraw(&stale);
    }
    if (surface == nullptr)
    {
        Say("cannot open the popup");
        return 1;
    }
    D::DrawTestPattern(surface, D::TestPatternSeed("hangpopup popup"));
    popup.Surface()->EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
    // From here on nothing is read, so no Ping is answered.
    Say("popup open; not reading, not answering Ping");
    const int64_t stopped_at = NowMilliseconds();
    constexpr uint32_t Silent = SilentSeconds + 2;
    bool announced = false;
    while (!GateOpen())
    {
        if (!announced && NowMilliseconds() - stopped_at >= static_cast<int64_t>(Silent) * 1000)
        {
            announced = true;
            Say("%u s without an answer", Silent);
        }
        usleep(50 * 1000);
    }
    while (client.connection.Dispatch(0) > 0)
    {
    }
    Say("heard: popup done %u; connection %s", client.counts.popup_dones,
        client.counts.disconnected ? "ended" : "alive");
    return client.counts.popup_dones == 1 && !client.counts.disconnected ? 0 : 1;
}

// Many

int RunMany(unsigned long count, unsigned long offset, uint32_t width, uint32_t height)
{
    std::vector<LibraryWindow*> clients;
    unsigned refused = 0;
    uint32_t refused_code = 0;
    char refused_text[Wire::ErrorTextLength + 1] = {};
    for (unsigned long index = 0; index < count; ++index)
    {
        auto* client = new LibraryWindow;
        D::DisconnectReason reason = D::DisconnectReason::None;
        char title[32];
        snprintf(title, sizeof(title), "many %lu", index + 1 + offset);
        if (client->Open(title, width, height))
        {
            clients.push_back(client);
            continue;
        }
        reason = client->connection.Reason();
        ++refused;
        refused_code = client->connection.ErrorCode();
        snprintf(refused_text, sizeof(refused_text), "%s", client->connection.ErrorText());
        Say("client %lu refused: reason %d, error %u \"%s\"", index + 1 + offset,
            static_cast<int>(reason), refused_code, refused_text);
        delete client;
    }
    unsigned presented = 0;
    for (size_t index = 0; index < clients.size(); ++index)
    {
        char title[32];
        snprintf(title, sizeof(title), "many %zu", index + 1 + offset);
        // Each asks for its own frame in turn: a window is up when its Frame arrived.
        presented += clients[index]->Draw(title) ? 1 : 0;
    }
    Say("%zu accepted, %u refused (error %u \"%s\"), %u presented", clients.size(), refused,
        refused_code, refused_text, presented);
    // Held until the harness has looked, answering Ping meanwhile.
    while (!GateOpen())
    {
        for (LibraryWindow* client : clients)
        {
            client->connection.Dispatch(0);
        }
        usleep(50 * 1000);
    }
    for (LibraryWindow* client : clients)
    {
        while (client->connection.Dispatch(0) > 0)
        {
        }
    }
    unsigned alive = 0;
    for (LibraryWindow* client : clients)
    {
        alive += client->counts.disconnected ? 0 : 1;
        delete client;
    }
    Say("%u of %zu still connected when released", alive, clients.size());
    return presented == clients.size() ? 0 : 1;
}

// A window that times its own frames, alone and then while another client floods.

struct Latency
{
    std::vector<int64_t> microseconds;

    void Report(const char* name) const
    {
        std::vector<int64_t> sorted = microseconds;
        std::sort(sorted.begin(), sorted.end());
        if (sorted.empty())
        {
            Say("%s: no frames", name);
            return;
        }
        const auto at = [&sorted](size_t percent)
        {
            return static_cast<long long>(
                sorted[std::min(sorted.size() - 1, sorted.size() * percent / 100)]);
        };
        Say("%s: frames %zu median %lld us p95 %lld us max %lld us", name, sorted.size(), at(50),
            at(95), static_cast<long long>(sorted.back()));
    }
};

bool Measure(LibraryWindow* client, unsigned long frames, Latency* latency)
{
    for (unsigned long index = 0; index < frames; ++index)
    {
        G::Region stale;
        G::Surface* surface = nullptr;
        const int64_t until = NowMilliseconds() + 10000;
        while ((surface = client->window.BeginDraw(&stale)) == nullptr)
        {
            if (client->connection.Dispatch(20) < 0 || NowMilliseconds() > until)
            {
                return false;
            }
        }
        D::DrawTestPattern(surface, D::TestPatternSeed("probe") + static_cast<uint32_t>(index));
        const uint32_t before = client->counts.frames;
        client->window.RequestFrame();
        const int64_t sent = NowMicroseconds();
        client->window.EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
        while (client->counts.frames == before)
        {
            if (client->connection.Dispatch(100) < 0 || NowMilliseconds() > until + 20000)
            {
                return false;
            }
        }
        latency->microseconds.push_back(client->counts.frame_at - sent);
    }
    return true;
}

int RunUnderFlood(unsigned long frames, const char* flavour)
{
    LibraryWindow client;
    if (!client.Open("probe", 240, 160))
    {
        Say("cannot show the window");
        return 1;
    }
    Latency alone;
    Latency flooded;
    Latency after;
    if (!Measure(&client, frames, &alone))
    {
        Say("the window stopped answering while alone");
        return 1;
    }
    alone.Report("alone");
    if (flavour != nullptr && strcmp(flavour, "none") == 0)
    {
        return 0;
    }

    int signal[2];
    if (pipe(signal) != 0)
    {
        Say("cannot make a pipe");
        return 1;
    }
    char program[] = "wintest";
    char flood[] = "--flood";
    char forever[] = "0";
    char signal_flag[] = "--signal-fd";
    char descriptor[16];
    snprintf(descriptor, sizeof(descriptor), "%d", signal[1]);
    char kind[16] = {};
    char* arguments[] = {program, flood, forever, signal_flag, descriptor, nullptr, nullptr};
    if (flavour != nullptr)
    {
        snprintf(kind, sizeof(kind), "%s", flavour);
        arguments[3] = kind;
        arguments[4] = signal_flag;
        arguments[5] = descriptor;
    }
    pid_t child = 0;
    if (posix_spawnp(&child, "wintest", nullptr, nullptr, arguments, environ) != 0)
    {
        Say("cannot start the flooding client");
        return 1;
    }
    close(signal[1]);
    // Wait, still answering the compositor, until the flooder's socket has been full.
    bool flooding = false;
    const int64_t until = NowMilliseconds() + 20000;
    while (!flooding && NowMilliseconds() < until)
    {
        client.connection.Dispatch(20);
        pollfd wait = {signal[0], POLLIN, 0};
        flooding = poll(&wait, 1, 0) > 0 && (wait.revents & (POLLIN | POLLHUP)) != 0;
    }
    close(signal[0]);
    bool measured = flooding && Measure(&client, frames, &flooded);
    // The flooder ends and says what it sent.
    kill(child, SIGTERM);
    int status = 0;
    const int64_t gave_up = NowMilliseconds() + 5000;
    while (waitpid(child, &status, WNOHANG) == 0)
    {
        if (NowMilliseconds() > gave_up)
        {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            break;
        }
        usleep(20 * 1000);
    }
    if (!flooding)
    {
        Say("the flooding client never filled its socket");
        return 1;
    }
    flooded.Report("flooded");
    if (!measured)
    {
        Say("the window stopped answering while another client flooded");
        return 1;
    }
    if (!Measure(&client, frames / 4 + 1, &after))
    {
        Say("the window stopped answering after the flood");
        return 1;
    }
    after.Report("after");
    return 0;
}

// Many windows that owe a frame: the compositor's cost of finding which are covered must not grow
// with them for another client's frames. One process has at most 8 connections, so a stack is
// made by several processes, `tiny` clients of five windows each, then one with the covers.
int RunStack(unsigned tiny, bool cover)
{
    constexpr uint32_t Covers = 8;
    constexpr uint32_t PerClient = 5;
    std::vector<Link*> links;
    Memory memory;
    unsigned windows = 0;
    for (unsigned index = 0; index < tiny; ++index)
    {
        auto* link = new Link;
        links.push_back(link);
        if (!link->Connect() || !link->Greet("hostile-stack"))
        {
            Say("client %u cannot connect", index);
            return 1;
        }
        for (uint32_t surface = 1; surface <= PerClient; ++surface)
        {
            if (!ShowWindow(link, surface, surface, 1, 1, Wire::FormatXrgb, "stack", &memory))
            {
                Say("client %u cannot show window %u", index, surface);
                return 1;
            }
            ++windows;
        }
    }
    if (cover)
    {
        // The server places windows in a cycle of eight positions: eight covers, one on each, are
        // above every tiny window wherever it is.
        auto* big = new Link;
        links.push_back(big);
        if (!big->Connect() || !big->Greet("hostile-stack"))
        {
            Say("the covering client cannot connect");
            return 1;
        }
        for (uint32_t surface = 1; surface <= Covers; ++surface)
        {
            if (!ShowWindow(big, surface, surface, 800, 600, Wire::FormatXrgb, "stack-cover",
                            &memory))
            {
                Say("cannot show cover %u", surface);
                return 1;
            }
            ++windows;
        }
        if (!Presented(big))
        {
            Say("the covers were not presented");
            return 1;
        }
    }
    Say("%u windows up on %zu connections", windows, links.size());
    // Silent from here on: nothing is read and no Ping is answered.
    while (!GateOpen())
    {
        usleep(50 * 1000);
    }
    for (Link* link : links)
    {
        delete link;
    }
    Say("leaving");
    return 0;
}

// A program that owns the console's screen, so that a compositor started now must say so.
int RunHoldScreen()
{
    // Run in the background, FB_ACQUIRE would stop the program with SIGTTOU unless it is ignored.
    signal(SIGTTOU, SIG_IGN);
    const int screen = open("/dev/fb0", O_RDWR | O_NONBLOCK);
    if (screen < 0 || ioctl(screen, FB_ACQUIRE, 0UL) != 0)
    {
        Say("cannot take the screen: %s", strerror(errno));
        return 1;
    }
    Say("holding the screen");
    while (!GateOpen())
    {
        usleep(50 * 1000);
    }
    close(screen);
    Say("released the screen");
    return 0;
}

// Clipboard

class ClipboardListener final : public D::Listener
{
public:
    void OnKeyEnter(D::Window*, uint32_t) override
    {
        focused = true;
    }
    void OnKeyLeave(D::Window*) override
    {
        focused = false;
    }
    void OnClipboardData(const Wire::ClipboardSet& chunk) override
    {
        if (chunk.serial != asked)
        {
            return;
        }
        if (assembly.Add(chunk, NowMilliseconds()) == Wire::ClipboardAssembly::Result::Complete)
        {
            kind = assembly.Kind();
            text = assembly.Take();
            complete = true;
        }
    }
    void OnDisconnected(D::DisconnectReason, uint32_t, const char*) override
    {
        disconnected = true;
    }

    bool focused = false;
    bool disconnected = false;
    bool complete = false;
    uint32_t asked = 0;
    Wire::ClipboardAssembly assembly;
    Wire::ClipboardKind kind = Wire::ClipboardKind::Text;
    std::string text;
};

struct ClipboardClient
{
    D::SocketPeer peer;
    D::Connection connection{&peer};
    ClipboardListener listener;
    D::Window window;
    uint32_t serial = 0;

    bool Open()
    {
        connection.SetListener(&listener);
        if (!peer.Connect(nullptr, ConnectMs) || !connection.Open("hostile") ||
            !window.Create(&connection, 160, 100, G::PixelFormat::Xrgb))
        {
            return false;
        }
        window.SetTitle("clip");
        const int64_t until = NowMilliseconds() + ReplyMs;
        while ((!window.Configured() || !listener.focused) && NowMilliseconds() < until)
        {
            if (connection.Dispatch(100) < 0)
            {
                return false;
            }
            G::Region stale;
            G::Surface* surface = window.Configured() ? window.BeginDraw(&stale) : nullptr;
            if (surface != nullptr)
            {
                D::DrawTestPattern(surface, D::TestPatternSeed("clip"));
                window.EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
            }
        }
        return window.Configured() && listener.focused;
    }

    bool Set(std::string_view text, uint32_t serial_override = 0, uint32_t kind_bits = 0)
    {
        ++serial;
        const uint32_t use = serial_override != 0 ? serial_override : serial;
        size_t offset = 0;
        do
        {
            Wire::ClipboardSet chunk = {};
            const size_t take = std::min<size_t>(Wire::ClipboardChunkLength, text.size() - offset);
            chunk.serial = use;
            chunk.flags = (offset == 0 ? Wire::ClipboardFirst : 0U) |
                          (offset + take == text.size() ? Wire::ClipboardLast : 0U) | kind_bits;
            chunk.length = static_cast<uint32_t>(take);
            memcpy(chunk.text, text.data() + offset, take);
            if (!connection.ClipboardSet(chunk) || !connection.Flush(ReplyMs))
            {
                return false;
            }
            offset += take;
        } while (offset < text.size());
        return true;
    }

    bool SendChunk(uint32_t flags, std::string_view text)
    {
        Wire::ClipboardSet chunk = {};
        chunk.serial = serial;
        chunk.flags = flags;
        chunk.length = static_cast<uint32_t>(text.size());
        memcpy(chunk.text, text.data(), text.size());
        return connection.ClipboardSet(chunk) && connection.Flush(ReplyMs);
    }

    // The text the compositor holds, or nothing when no answer came in a second.
    bool Get(std::string* text, Wire::ClipboardKind* kind = nullptr)
    {
        ++serial;
        listener.asked = serial;
        listener.complete = false;
        listener.assembly.Reset();
        if (!connection.ClipboardGet(serial))
        {
            return false;
        }
        const int64_t until = NowMilliseconds() + ReplyMs;
        while (!listener.complete && !listener.disconnected && NowMilliseconds() < until)
        {
            if (connection.Dispatch(100) < 0)
            {
                return false;
            }
        }
        *text = listener.text;
        if (kind != nullptr)
        {
            *kind = listener.kind;
        }
        return listener.complete;
    }
};

int RunClipboard()
{
    ClipboardClient client;
    if (!client.Open())
    {
        Say("cannot show the window or get the keyboard");
        return 1;
    }
    Say("window up with the keyboard");
    int bad = 0;
    const auto expect = [&](const char* what, const std::string& wanted,
                            Wire::ClipboardKind wanted_kind = Wire::ClipboardKind::Text)
    {
        std::string got;
        Wire::ClipboardKind kind = Wire::ClipboardKind::Text;
        const bool answered = client.Get(&got, &kind);
        const bool same = answered && got == wanted && kind == wanted_kind;
        Say("%s: %s (%zu bytes)", what, same ? "ok" : "BAD", answered ? got.size() : 0);
        bad += same ? 0 : 1;
    };
    const std::string small = "feather clipboard \xC3\xA9";
    client.Set(small);
    expect("roundtrip", small);
    const std::string big(Wire::MaxClipboardBytes, 'x');
    client.Set(big);
    expect("64 KiB", big);
    client.Set(std::string_view("a\xFF"));
    expect("invalid UTF-8 ignored", big);
    client.Set(std::string_view("a\0b", 3));
    expect("NUL ignored", big);
    client.Set(std::string(Wire::MaxClipboardBytes + 1, 'y'));
    expect("64 KiB + 1 ignored", big);
    client.Set(small, 7);
    client.Set("late");
    expect("wrong serial ignored", "late");
    constexpr uint32_t FilesBits = static_cast<uint32_t>(Wire::ClipboardKind::Files)
                                   << Wire::ClipboardKindShift;
    const std::string list = "7:8 /tmp/a\n";
    client.Set(list, 0, FilesBits);
    expect("a file list roundtrip", list, Wire::ClipboardKind::Files);
    client.Set("not a list\n", 0, FilesBits);
    expect("a bad file list ignored", list, Wire::ClipboardKind::Files);
    client.Set(std::string_view("7:8 /tmp/b\0\n", 12), 0, FilesBits);
    expect("a file list with a NUL ignored", list, Wire::ClipboardKind::Files);
    ++client.serial;
    client.SendChunk(Wire::ClipboardFirst | FilesBits, "7:8 /tmp/");
    client.SendChunk(Wire::ClipboardLast, "c\n");
    expect("a kind change in a set ignored", list, Wire::ClipboardKind::Files);
    client.Set("plain");
    expect("text replaces a file list", "plain");
    client.Set(small, 0, 1U << Wire::ClipboardKindShift);
    const int64_t until = NowMilliseconds() + ReplyMs;
    while (!client.listener.disconnected && NowMilliseconds() < until)
    {
        client.connection.Dispatch(100);
    }
    Say("kind 1 ends the connection: %s", client.listener.disconnected ? "ok" : "BAD");
    bad += client.listener.disconnected ? 0 : 1;
    Say("%s", bad == 0 ? "done" : "FAILED");
    return bad == 0 ? 0 : 1;
}

} // namespace

bool IsHostileMode(const char* flag)
{
    static const char* const Flags[] = {
        "--crash", "--churn",       "--lie-size",   "--lie-opaque", "--bad-message",
        "--flood", "--no-read",     "--hang",       "--many",       "--under-flood",
        "--stack", "--hold-screen", "--hang-popup", "--role-many",  "--clipboard"};
    for (const char* known : Flags)
    {
        if (strcmp(flag, known) == 0)
        {
            return true;
        }
    }
    return false;
}

int RunHostile(int argc, char** argv)
{
    const char* mode = argv[1] + 2;
    const char* tag = nullptr;
    unsigned long long offset = 0;
    snprintf(Mode, sizeof(Mode), "%s", mode);
    const char* argument = argc > 2 ? argv[2] : nullptr;
    unsigned long long number = 0;
    int signal_fd = -1;
    uint32_t many_width = 96;
    uint32_t many_height = 64;
    for (int index = 2; index < argc; ++index)
    {
        if (strcmp(argv[index], "--quiet") == 0)
        {
            Quiet = true;
        }
        else if (strcmp(argv[index], "--tag") == 0 && index + 1 < argc)
        {
            tag = argv[++index];
        }
        else if (strcmp(argv[index], "--offset") == 0 && index + 1 < argc)
        {
            User::ParseUnsigned(argv[++index], &offset);
        }
        else if (strcmp(argv[index], "--size") == 0 && index + 1 < argc)
        {
            char* end = nullptr;
            const unsigned long width = strtoul(argv[++index], &end, 10);
            const unsigned long height = *end == 'x' ? strtoul(end + 1, &end, 10) : 0;
            if (width == 0 || height == 0 || *end != '\0' || width > 4096 || height > 4096)
            {
                return 2;
            }
            many_width = static_cast<uint32_t>(width);
            many_height = static_cast<uint32_t>(height);
        }
        else if (strcmp(argv[index], "--signal-fd") == 0 && index + 1 < argc)
        {
            unsigned long long value = 0;
            if (User::ParseUnsigned(argv[++index], &value))
            {
                signal_fd = static_cast<int>(value);
            }
        }
    }
    if (tag != nullptr)
    {
        // Several processes of one mode each have a gate file and a name of their own.
        snprintf(Mode, sizeof(Mode), "%s-%s", mode, tag);
    }
    if (argument != nullptr && argument[0] == '-')
    {
        argument = nullptr;
    }
    const char* flavour = argc > 3 && argv[3] != nullptr && argv[3][0] != '-' ? argv[3] : nullptr;
    const auto count = [&](unsigned long long fallback)
    {
        if (argument == nullptr)
        {
            return fallback;
        }
        return User::ParseUnsigned(argument, &number) ? number : fallback;
    };
    if (strcmp(mode, "crash") == 0)
    {
        return RunCrash(argument != nullptr && strcmp(argument, "kill") == 0);
    }
    if (strcmp(mode, "churn") == 0)
    {
        return RunChurn(static_cast<unsigned long>(count(100)));
    }
    if (strcmp(mode, "lie-size") == 0)
    {
        return RunLieSize();
    }
    if (strcmp(mode, "lie-opaque") == 0)
    {
        return RunLieOpaque(argument != nullptr ? argument : "all");
    }
    if (strcmp(mode, "bad-message") == 0)
    {
        return RunBadMessage(argument != nullptr ? argument : "all");
    }
    if (strcmp(mode, "flood") == 0)
    {
        return RunFlood(static_cast<int64_t>(count(4000)), signal_fd, flavour);
    }
    if (strcmp(mode, "no-read") == 0)
    {
        return argument != nullptr && strcmp(argument, "fill") == 0 ? RunNoReadFill() : RunNoRead();
    }
    if (strcmp(mode, "hang") == 0)
    {
        return RunHang();
    }
    if (strcmp(mode, "hang-popup") == 0)
    {
        return RunHangPopup();
    }
    if (strcmp(mode, "many") == 0)
    {
        return RunMany(static_cast<unsigned long>(count(33)), static_cast<unsigned long>(offset),
                       many_width, many_height);
    }
    if (strcmp(mode, "under-flood") == 0)
    {
        return RunUnderFlood(static_cast<unsigned long>(count(60)), flavour);
    }
    if (strcmp(mode, "role-many") == 0)
    {
        // Started by `compositor --start-role shell`: holds a role and no connection until its
        // gate file, then opens a window for each kept place and keeps them like --many.
        while (!GateOpen())
        {
            usleep(50 * 1000);
        }
        return RunMany(Wire::ClientsKeptForRoles, static_cast<unsigned long>(offset), many_width,
                       many_height);
    }
    if (strcmp(mode, "stack") == 0)
    {
        const bool cover_only = argument != nullptr && strcmp(argument, "cover") == 0;
        return RunStack(cover_only ? 0 : static_cast<unsigned>(count(7)), cover_only);
    }
    if (strcmp(mode, "hold-screen") == 0)
    {
        return RunHoldScreen();
    }
    if (strcmp(mode, "clipboard") == 0)
    {
        return RunClipboard();
    }
    return 2;
}

} // namespace FeatherOS::Wintest
