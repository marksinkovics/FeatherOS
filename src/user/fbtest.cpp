#include "command_line.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/framebuffer.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace
{

#if defined(__x86_64__)
constexpr uintptr_t KernelAddress = 0xFFFF800000000000;
#elif defined(__aarch64__)
constexpr uintptr_t KernelAddress = 0xFFFF000000000000;
#endif

constexpr int ReportDescriptor = 3;
constexpr uint32_t ScreenWidth = 1024;
constexpr uint32_t ScreenHeight = 768;
constexpr uint32_t KeepSquare = 64;
constexpr int32_t KeepX = 200;
constexpr int32_t KeepY = 300;
constexpr uint32_t KeepColor = 0xFF0000;
constexpr uint32_t PresentColor = 0x336699;
constexpr uint32_t EarlyColor = 0x00FF00;
constexpr unsigned HandoverPauseMicroseconds = 200000;
constexpr char Help[] =
    "usage: fbtest [--raw | --keep | --present | --resize WxH [MS] | --handover [--exit-early | "
    "--no-keep]]\n"
    "Checks /dev/fb0 on the console it runs on: acquiring and releasing, the\n"
    "errors, reading events, and release on close, exit, kill and in the\n"
    "background. The screen is blank while it runs.\n"
    "--raw   acquires with FB_ACQUIRE_RAW_KEYS and prints each key event until Q,\n"
    "        then says whether SIGINT arrived.\n"
    "--keep  acquires with FB_ACQUIRE_KEEP_SCREEN and presents a square, one step\n"
    "        for each line read from the input.\n"
    "--present acquires the screen and presents all of it every 20 ms from four threads, until "
    "killed,\n"
    "        which a panic screen test uses to see that nothing else draws after it.\n"
    "--resize WxH [MS] waits MS milliseconds, then acquires, changes the display's size, checks "
    "the Resized event, the mode list\n"
    "        and that a non-owner is refused, releases and reports the console's window size\n"
    "        and the SIGWINCH count.\n"
    "--handover acquires with raw keys and keep-screen, prints each event, presents a square\n"
    "        at the first FB_EVENT_HIDDEN (the boot splash must ignore it), and at\n"
    "        FB_EVENT_SHOWN reads a line, presents another square, reads a line, prints the\n"
    "        key events that queued and releases. --exit-early exits at FB_EVENT_HIDDEN;\n"
    "        --no-keep acquires without FB_ACQUIRE_KEEP_SCREEN.";

[[noreturn]] void Fail(const char* name)
{
    printf("fbtest: failed %s (errno %d)\n", name, errno);
    exit(1);
}

void Check(bool passed, const char* name)
{
    if (!passed)
    {
        Fail(name);
    }
}

void CheckFails(int result, int error, const char* name)
{
    const int saved = errno;
    if (result != -1 || saved != error)
    {
        errno = saved;
        Fail(name);
    }
}

int Present(int descriptor, const uint32_t* pixels, uint32_t stride, int32_t x, int32_t y,
            uint32_t width, uint32_t height, uint32_t flags = 0)
{
    const fb_present request = {pixels, stride, x, y, width, height, flags};
    return ioctl(descriptor, FB_PRESENT, &request);
}

int OpenFramebuffer(int flags = 0)
{
    return open("/dev/fb0", O_RDWR | flags);
}

void Pause()
{
    usleep(100000);
}

void OnSignal(int) {}

// The child reports one character on its descriptor 3.
void Report(char result)
{
    write(ReportDescriptor, &result, 1);
}

int RunChild(const char* mode)
{
    if (strcmp(mode, "pty") == 0)
    {
        const int descriptor = OpenFramebuffer();
        const int result = descriptor < 0 ? 0 : ioctl(descriptor, FB_ACQUIRE, 0UL);
        if (result != -1 || errno != ENOTTY)
        {
            printf("fbtest pty: failed (errno %d)\n", errno);
            return 1;
        }
        puts("fbtest pty: ok");
        return 0;
    }
    if (strcmp(mode, "ignore") == 0)
    {
        signal(SIGTTOU, SIG_IGN);
    }
    if (strcmp(mode, "eintr") == 0)
    {
        struct sigaction action = {};
        action.sa_handler = OnSignal;
        sigaction(SIGUSR1, &action, nullptr);
    }
    const int descriptor = OpenFramebuffer(strcmp(mode, "nonblockopen") == 0 ? O_NONBLOCK : 0);
    if (descriptor < 0)
    {
        Report('x');
        return 1;
    }
    const int result = ioctl(descriptor, FB_ACQUIRE, 0UL);
    if (strcmp(mode, "enotty") == 0)
    {
        Report(result == -1 && errno == ENOTTY ? 'n' : 'x');
    }
    else if (strcmp(mode, "busy") == 0)
    {
        Report(result == -1 && errno == EBUSY ? 'b' : 'x');
    }
    else if (strcmp(mode, "hold") == 0)
    {
        Report(result == 0 ? 'h' : 'x');
        for (;;)
        {
            sleep(1);
        }
    }
    else if (strcmp(mode, "eintr") == 0)
    {
        fb_event event;
        const bool drained = result == 0 && read(descriptor, &event, sizeof(event)) == 8;
        Report(drained ? 'r' : 'x');
        const ssize_t blocked = read(descriptor, &event, sizeof(event));
        Report(blocked == -1 && errno == EINTR ? 'i' : 'x');
    }
    else if (strcmp(mode, "nonblockopen") == 0)
    {
        fb_event event = {};
        const bool first = result == 0 && read(descriptor, &event, sizeof(event)) == 8 &&
                           event.kind == FB_EVENT_SHOWN && event.code == 0;
        const bool second = read(descriptor, &event, sizeof(event)) == -1 && errno == EAGAIN;
        Report(first && second ? 'o' : 'x');
    }
    else if (strcmp(mode, "exit") == 0 || strcmp(mode, "ignore") == 0 || strcmp(mode, "stop") == 0)
    {
        Report(result == 0 ? 'a' : 'x');
    }
    return 0;
}

struct Child
{
    pid_t pid = 0;
    int report = -1;
};

bool Start(const char* mode, short flags, Child* child)
{
    int ends[2];
    if (pipe(ends) != 0)
    {
        return false;
    }
    fcntl(ends[0], F_SETFD, FD_CLOEXEC);
    fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], ReportDescriptor);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, flags);
    posix_spawnattr_setpgroup(&attributes, 0);
    char program[] = "fbtest";
    char name[16];
    strncpy(name, mode, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    char* arguments[] = {program, name, nullptr};
    const int error = posix_spawn(&child->pid, "fbtest", &actions, &attributes, arguments, environ);
    close(ends[1]);
    if (error != 0)
    {
        close(ends[0]);
        return false;
    }
    child->report = ends[0];
    return true;
}

char ReadReport(const Child& child)
{
    char result = 0;
    return read(child.report, &result, 1) == 1 ? result : '\0';
}

bool Reap(Child* child)
{
    int status = 0;
    const bool reaped = waitpid(child->pid, &status, 0) == child->pid;
    close(child->report);
    child->report = -1;
    return reaped;
}

void CheckOpenAndInfo(int descriptor)
{
    Check(descriptor >= 0, "opening /dev/fb0");
    Check((fcntl(descriptor, F_GETFD) & FD_CLOEXEC) != 0, "close-on-exec on /dev/fb0");
    fb_info info = {1, 1, 1, 1};
    Check(ioctl(descriptor, FB_GET_INFO, &info) == 0, "FB_GET_INFO");
    Check(info.width == ScreenWidth && info.height == ScreenHeight, "the screen size");
    Check(info.console == 1 && info.dropped_events == 0, "the console number");
    CheckFails(ioctl(descriptor, FB_GET_INFO, reinterpret_cast<void*>(8)), EFAULT,
               "FB_GET_INFO with a bad pointer");
    CheckFails(ioctl(descriptor, 0x4699UL), EINVAL, "an unknown request");
}

void CheckBeforeAcquire(int descriptor)
{
    static uint32_t pixel = 0;
    CheckFails(Present(descriptor, &pixel, 1, 0, 0, 1, 1), EINVAL, "a present before acquiring");
    CheckFails(ioctl(descriptor, FB_RELEASE), EINVAL, "a release before acquiring");
    CheckFails(ioctl(descriptor, FB_ACQUIRE, 4UL), EINVAL, "FB_ACQUIRE with an unknown flag");
    CheckFails(ioctl(descriptor, FB_ACQUIRE, FB_ACQUIRE_KEEP_SCREEN | 8UL), EINVAL,
               "FB_ACQUIRE with a known and an unknown flag");
    CheckFails(ioctl(descriptor, FB_RELEASE), EINVAL, "a release after a refused acquire");
    char byte;
    CheckFails(read(descriptor, &byte, 1) < 0 ? -1 : 0, EINVAL, "a read");
    pollfd entry = {descriptor, POLLIN, 0};
    Check(poll(&entry, 1, 0) == 1 && (entry.revents & POLLERR) != 0, "poll before acquiring");
    CheckFails(write(descriptor, &byte, 1) < 0 ? -1 : 0, EINVAL, "a write");
    CheckFails(lseek(descriptor, 0, SEEK_SET) < 0 ? -1 : 0, ESPIPE, "a seek");
    CheckFails(ioctl(STDIN_FILENO, FB_ACQUIRE, 0UL), ENOTTY, "FB_ACQUIRE on the console");
    CheckFails(ioctl(STDIN_FILENO, FB_GET_INFO, nullptr), ENOTTY, "FB_GET_INFO on the console");
    const int file = open("/dev/null", O_RDWR);
    CheckFails(ioctl(file, FB_ACQUIRE, 0UL), ENOTTY, "FB_ACQUIRE on /dev/null");
    close(file);
    CheckFails(ioctl(99, FB_ACQUIRE, 0UL), EBADF, "FB_ACQUIRE on a closed descriptor");
}

void CheckNoTerminal()
{
    Child child;
    Check(Start("enotty", POSIX_SPAWN_SETSID, &child), "starting a session leader");
    Check(ReadReport(child) == 'n', "FB_ACQUIRE without a controlling terminal");
    Check(Reap(&child), "reaping the session leader");
}

void CheckAcquireAndBusy(int descriptor)
{
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0, "FB_ACQUIRE");
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0, "FB_ACQUIRE again");
    const int second = OpenFramebuffer();
    Check(second >= 0, "a second open");
    CheckFails(ioctl(second, FB_ACQUIRE, 0UL), EBUSY, "FB_ACQUIRE from a second open file");
    close(second);
    Child child;
    Check(Start("busy", POSIX_SPAWN_BACKGROUND, &child), "starting a second owner");
    Check(ReadReport(child) == 'b', "FB_ACQUIRE from another process");
    Check(Reap(&child), "reaping the second owner");
}

void CheckEvents(int descriptor)
{
    pollfd entry = {descriptor, POLLIN, 0};
    Check(poll(&entry, 1, 0) == 1 && (entry.revents & POLLIN) != 0, "poll with the state event");
    fb_event event = {};
    Check(read(descriptor, &event, sizeof(event)) == 8, "reading the state event");
    Check(event.kind == FB_EVENT_SHOWN && event.code == 0 && event.modifiers == 0,
          "the first event");
    entry = {descriptor, POLLIN, 0};
    Check(poll(&entry, 1, 30) == 0, "poll with no events");

    fb_event pair[2];
    CheckFails(read(descriptor, pair, 4) < 0 ? -1 : 0, EINVAL, "a read of 4 bytes");
    Check(read(descriptor, pair, 0) == 0, "a read of 0 bytes");
    const int flags = fcntl(descriptor, F_GETFL);
    Check(fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) == 0, "setting O_NONBLOCK");
    CheckFails(read(descriptor, pair, sizeof(pair)) < 0 ? -1 : 0, EAGAIN, "a non-blocking read");
    Check(fcntl(descriptor, F_SETFL, flags) == 0, "clearing O_NONBLOCK");
    const int second = OpenFramebuffer(O_NONBLOCK);
    Check(second >= 0 && (fcntl(second, F_GETFL) & O_NONBLOCK) != 0, "O_NONBLOCK from open");
    close(second);
    fb_info info = {1, 1, 1, 1};
    Check(ioctl(descriptor, FB_GET_INFO, &info) == 0 && info.dropped_events == 0,
          "dropped events after acquiring");
}

void CheckPresentErrors(int descriptor)
{
    static uint32_t small[100 * 100];
    CheckFails(Present(descriptor, reinterpret_cast<const uint32_t*>(8), 16, 0, 0, 16, 16), EFAULT,
               "pixels at address 8");
    CheckFails(
        Present(descriptor, reinterpret_cast<const uint32_t*>(KernelAddress), 16, 0, 0, 16, 16),
        EFAULT, "pixels in kernel memory");
    CheckFails(
        Present(descriptor, reinterpret_cast<const uint32_t*>(UINTPTR_MAX - 8), 16, 0, 0, 16, 16),
        EFAULT, "pixels that wrap");
    CheckFails(Present(descriptor, small, 10, 0, 0, 20, 5), EINVAL, "a stride below the width");
    CheckFails(Present(descriptor, small, 100, 0, 0, 10, 10, 1), EINVAL, "present flags");
    CheckFails(Present(descriptor, small, 20000, 0, 0, 20000, 1), EINVAL, "a width of 20000");
    Check(Present(descriptor, nullptr, 0, 0, 0, 0, 0) == 0, "an empty rectangle");
    Check(Present(descriptor, small, 100, -5000, 0, 100, 100) == 0,
          "a rectangle left of the screen");
    Check(Present(descriptor, small, 100, 0, 0, 100, 100) == 0, "a small rectangle");
    Check(Present(descriptor, small, 100, -50, -50, 100, 100) == 0, "a rectangle on the corner");
    Check(Present(descriptor, small, 100, 1000, 760, 100, 100) == 0, "a rectangle past the edge");

    auto* screen = static_cast<uint32_t*>(
        malloc(static_cast<size_t>(ScreenWidth) * ScreenHeight * sizeof(uint32_t)));
    Check(screen != nullptr, "allocating a screen");
    for (uint32_t index = 0; index < ScreenWidth * ScreenHeight; ++index)
    {
        screen[index] = 0x00112233 + index;
    }
    Check(Present(descriptor, screen, ScreenWidth, 0, 0, ScreenWidth, ScreenHeight) == 0,
          "a full-screen present");
    free(screen);
}

void CheckReleaseOnClose(int descriptor)
{
    static uint32_t pixels[64];
    const int duplicate = dup(descriptor);
    Check(duplicate >= 0, "dup");
    close(descriptor);
    Check(Present(duplicate, pixels, 8, 0, 0, 8, 8) == 0, "a present on the duplicate");
    const int second = OpenFramebuffer();
    CheckFails(ioctl(second, FB_ACQUIRE, 0UL), EBUSY, "FB_ACQUIRE while a duplicate lives");
    close(duplicate);
    Check(ioctl(second, FB_ACQUIRE, 0UL) == 0, "FB_ACQUIRE after the last close");
    Check(ioctl(second, FB_RELEASE) == 0, "FB_RELEASE");
    CheckFails(ioctl(second, FB_RELEASE), EINVAL, "a second FB_RELEASE");
    CheckFails(Present(second, pixels, 8, 0, 0, 8, 8), EINVAL, "a present after releasing");
    close(second);
}

void* BlockedReader(void* argument)
{
    const int descriptor = *static_cast<int*>(argument);
    fb_event event;
    const ssize_t result = read(descriptor, &event, sizeof(event));
    return reinterpret_cast<void*>(result == -1 ? static_cast<intptr_t>(errno) : 0);
}

void CheckReleaseWakesReader()
{
    int descriptor = OpenFramebuffer();
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0, "FB_ACQUIRE for a blocked reader");
    fb_event event;
    Check(read(descriptor, &event, sizeof(event)) == 8, "draining the state event");
    pthread_t thread;
    Check(pthread_create(&thread, nullptr, BlockedReader, &descriptor) == 0,
          "starting a reader thread");
    Pause();
    Check(ioctl(descriptor, FB_RELEASE) == 0, "FB_RELEASE under a blocked reader");
    void* result = nullptr;
    Check(pthread_join(thread, &result) == 0, "joining the reader thread");
    Check(reinterpret_cast<intptr_t>(result) == EINVAL, "a blocked read failing after the release");
    close(descriptor);
}

void CheckEventChildren()
{
    Child child;
    Check(Start("eintr", POSIX_SPAWN_BACKGROUND, &child), "starting the reader child");
    Check(ReadReport(child) == 'r', "the reader child draining its events");
    Pause();
    Check(kill(child.pid, SIGUSR1) == 0, "signalling the reader child");
    Check(ReadReport(child) == 'i', "a blocked read failing with EINTR");
    Check(Reap(&child), "reaping the reader child");

    Check(Start("nonblockopen", POSIX_SPAWN_BACKGROUND, &child), "starting the non-blocking child");
    Check(ReadReport(child) == 'o', "a non-blocking open reading its first event and EAGAIN");
    Check(Reap(&child), "reaping the non-blocking child");
}

void CheckReleaseAfterChild(const char* mode, short flags, char reported, const char* name,
                            bool kill_it)
{
    const int descriptor = OpenFramebuffer();
    Check(descriptor >= 0, name);
    Child child;
    Check(Start(mode, flags, &child), name);
    Check(ReadReport(child) == reported, name);
    if (kill_it)
    {
        CheckFails(ioctl(descriptor, FB_ACQUIRE, 0UL), EBUSY, name);
        Check(kill(child.pid, SIGKILL) == 0, name);
    }
    Check(Reap(&child), name);
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0, name);
    Check(ioctl(descriptor, FB_RELEASE) == 0, name);
    close(descriptor);
}

void CheckBackground()
{
    const int descriptor = OpenFramebuffer();
    Child child;
    Check(Start("stop", POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND, &child),
          "starting a background child");
    int status = 0;
    Check(waitpid(child.pid, &status, WUNTRACED) == child.pid && WIFSTOPPED(status) &&
              WSTOPSIG(status) == SIGTTOU,
          "SIGTTOU stopping a background FB_ACQUIRE");
    Check(kill(child.pid, SIGKILL) == 0, "killing the stopped child");
    Check(Reap(&child), "reaping the stopped child");
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0, "FB_ACQUIRE after the stopped child");
    Check(ioctl(descriptor, FB_RELEASE) == 0, "FB_RELEASE after the stopped child");

    Check(Start("ignore", POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND, &child),
          "starting a background child that ignores SIGTTOU");
    Check(ReadReport(child) == 'a', "FB_ACQUIRE with SIGTTOU ignored");
    Check(Reap(&child), "reaping the child that ignored SIGTTOU");
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0,
          "FB_ACQUIRE after the child that ignored SIGTTOU");
    Check(ioctl(descriptor, FB_RELEASE) == 0, "FB_RELEASE at the end");
    close(descriptor);
}

volatile sig_atomic_t interrupted = 0;

void OnInterrupt(int)
{
    interrupted = 1;
}

const char* KindName(uint8_t kind)
{
    switch (kind)
    {
    case FB_EVENT_RELEASE:
        return "release";
    case FB_EVENT_PRESS:
        return "press";
    case FB_EVENT_REPEAT:
        return "repeat";
    case FB_EVENT_SHOWN:
        return "shown";
    default:
        return "hidden";
    }
}

int RunRaw()
{
    struct sigaction action = {};
    action.sa_handler = OnInterrupt;
    sigaction(SIGINT, &action, nullptr);
    const int descriptor = OpenFramebuffer();
    if (descriptor < 0 || ioctl(descriptor, FB_ACQUIRE, FB_ACQUIRE_RAW_KEYS) != 0)
    {
        printf("fbtest: raw acquire failed (errno %d)\n", errno);
        return 1;
    }
    puts("fbtest: raw ready");
    for (bool done = false; !done;)
    {
        fb_event event;
        if (read(descriptor, &event, sizeof(event)) != static_cast<ssize_t>(sizeof(event)))
        {
            if (errno == EINTR)
            {
                continue;
            }
            printf("fbtest: raw read failed (errno %d)\n", errno);
            return 1;
        }
        printf("fbtest: event %s %u %u\n", KindName(event.kind), event.code, event.modifiers);
        done = event.kind == FB_EVENT_PRESS && event.code == KEY_Q;
    }
    puts(interrupted != 0 ? "fbtest: signal ran" : "fbtest: no signal");
    ioctl(descriptor, FB_RELEASE);
    close(descriptor);
    puts("fbtest: raw done");
    return 0;
}

void WaitForLine()
{
    char line[16];
    fgets(line, sizeof(line), stdin);
}

// Without the echo, the newline that triggers each step does not move the text the screen keeps.
struct EchoOff
{
    termios saved = {};
    bool changed = false;

    EchoOff()
    {
        if (tcgetattr(STDIN_FILENO, &saved) == 0)
        {
            termios quiet = saved;
            quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
            changed = tcsetattr(STDIN_FILENO, TCSANOW, &quiet) == 0;
        }
    }

    ~EchoOff()
    {
        if (changed)
        {
            tcsetattr(STDIN_FILENO, TCSANOW, &saved);
        }
    }
};

int RunKeep()
{
    const int descriptor = OpenFramebuffer();
    if (descriptor < 0)
    {
        printf("fbtest: open failed (errno %d)\n", errno);
        return 1;
    }
    const EchoOff echo_off;
    // The terminal redraws its cursor when the input line it reads ends.
    fputs("\x1b[?25l", stdout);
    puts("fbtest: keep ready");
    WaitForLine();
    if (ioctl(descriptor, FB_ACQUIRE, FB_ACQUIRE_KEEP_SCREEN) != 0)
    {
        printf("fbtest: keep acquire failed (errno %d)\n", errno);
        return 1;
    }
    puts("fbtest: acquired");
    WaitForLine();
    static uint32_t square[KeepSquare * KeepSquare];
    for (uint32_t& pixel : square)
    {
        pixel = KeepColor;
    }
    if (Present(descriptor, square, KeepSquare, KeepX, KeepY, KeepSquare, KeepSquare) != 0)
    {
        printf("fbtest: present failed (errno %d)\n", errno);
        return 1;
    }
    puts("fbtest: presented");
    WaitForLine();
    ioctl(descriptor, FB_RELEASE);
    close(descriptor);
    fputs("\x1b[?25h", stdout);
    puts("fbtest: keep done");
    return 0;
}

volatile sig_atomic_t window_changes = 0;

void OnWindowChange(int)
{
    window_changes = window_changes + 1;
}

bool WaitForResized(int descriptor)
{
    for (int attempt = 0; attempt < 50; ++attempt)
    {
        pollfd waiting = {descriptor, POLLIN, 0};
        if (poll(&waiting, 1, 100) <= 0)
        {
            continue;
        }
        fb_event events[8];
        const ssize_t length = read(descriptor, events, sizeof(events));
        for (ssize_t index = 0; index < length / static_cast<ssize_t>(sizeof(fb_event)); ++index)
        {
            if (events[index].kind == FB_EVENT_RESIZED)
            {
                return true;
            }
        }
    }
    return false;
}

int RunResize(const char* size, unsigned long delay_milliseconds)
{
    char* end = nullptr;
    const unsigned long parsed_width = strtoul(size, &end, 10);
    if (end == size || *end != 'x')
    {
        puts("fbtest: resize wants WIDTHxHEIGHT");
        return 1;
    }
    const char* second = end + 1;
    const unsigned long parsed_height = strtoul(second, &end, 10);
    if (end == second || *end != '\0' || parsed_width > 16384 || parsed_height > 16384)
    {
        puts("fbtest: resize wants WIDTHxHEIGHT");
        return 1;
    }
    // A delayed resize runs as a background job; owning the display counts as a terminal change.
    signal(SIGTTOU, SIG_IGN);
    usleep(static_cast<unsigned>(delay_milliseconds * 1000));
    const auto width = static_cast<uint32_t>(parsed_width);
    const auto height = static_cast<uint32_t>(parsed_height);
    struct sigaction action = {};
    action.sa_handler = OnWindowChange;
    sigaction(SIGWINCH, &action, nullptr);
    const int descriptor = OpenFramebuffer();
    Check(descriptor >= 0, "resize open");
    fb_modes modes = {};
    Check(ioctl(descriptor, FB_GET_MODES, &modes) == 0, "get modes");
    printf("fbtest: modes %u changeable %u first %ux%u\n", modes.count, modes.changeable,
           modes.modes[0].width, modes.modes[0].height);
    Check(modes.count >= 1, "mode list has the current size");
    if (modes.changeable == 0)
    {
        puts("fbtest: resize unavailable");
        close(descriptor);
        return 2;
    }
    const int other = OpenFramebuffer();
    Check(other >= 0, "second open");
    const fb_mode wanted = {width, height};
    CheckFails(ioctl(other, FB_SET_MODE, &wanted), EINVAL, "set mode without owning");
    close(other);
    Check(ioctl(descriptor, FB_ACQUIRE, 0UL) == 0, "resize acquire");
    const fb_mode refused = {8, 8};
    CheckFails(ioctl(descriptor, FB_SET_MODE, &refused), EINVAL, "set mode refuses 8x8");
    Check(ioctl(descriptor, FB_SET_MODE, &wanted) == 0, "set mode");
    Check(WaitForResized(descriptor), "resized event");
    fb_info info = {};
    Check(ioctl(descriptor, FB_GET_INFO, &info) == 0, "info after resize");
    Check(info.width == width && info.height == height, "info is the new size");
    static uint32_t row[16384];
    for (uint32_t index = 0; index < width; ++index)
    {
        row[index] = index * 0x010101 / 4;
    }
    for (uint32_t y = 0; y < height; ++y)
    {
        Check(Present(descriptor, row, width, 0, static_cast<int32_t>(y), width, 1) == 0,
              "present after resize");
    }
    Check(ioctl(descriptor, FB_RELEASE) == 0, "resize release");
    close(descriptor);
    usleep(300000);
    winsize window = {};
    Check(tcgetwinsize(STDIN_FILENO, &window) == 0, "window size");
    printf("fbtest: window %ux%u winch %d\n", window.ws_col, window.ws_row,
           static_cast<int>(window_changes));
    printf("fbtest: resized %ux%u\n", width, height);
    return 0;
}

constexpr int PresentThreads = 4;
constexpr unsigned PresentPauseMicroseconds = 20000;
int present_descriptor = -1;
uint32_t present_width = 0;
uint32_t present_height = 0;
uint32_t present_screen[ScreenWidth * ScreenHeight];

// Several threads that sleep between presents, so that CPUs are idle when a panic stops them and
// one that keeps ticking afterwards would run a thread again and draw over the panic screen.
void* PresentForever(void*)
{
    for (;;)
    {
        if (Present(present_descriptor, present_screen, ScreenWidth, 0, 0, present_width,
                    present_height) != 0)
        {
            printf("fbtest: present failed (errno %d)\n", errno);
            exit(1);
        }
        usleep(PresentPauseMicroseconds);
    }
}

int RunPresent()
{
    present_descriptor = OpenFramebuffer();
    fb_info info = {};
    if (present_descriptor < 0 || ioctl(present_descriptor, FB_GET_INFO, &info) != 0 ||
        ioctl(present_descriptor, FB_ACQUIRE, 0UL) != 0)
    {
        printf("fbtest: present acquire failed (errno %d)\n", errno);
        return 1;
    }
    for (uint32_t& pixel : present_screen)
    {
        pixel = PresentColor;
    }
    present_width = info.width < ScreenWidth ? info.width : ScreenWidth;
    present_height = info.height < ScreenHeight ? info.height : ScreenHeight;
    puts("fbtest: presenting");
    for (int index = 1; index < PresentThreads; ++index)
    {
        pthread_t thread;
        if (pthread_create(&thread, nullptr, PresentForever, nullptr) != 0)
        {
            puts("fbtest: no thread");
            return 1;
        }
    }
    PresentForever(nullptr);
    return 0;
}

// Reads one line from the input and says how long it was, without the newline; -1 at the end.
int ReadLineLength()
{
    char line[64];
    if (fgets(line, sizeof(line), stdin) == nullptr)
    {
        return -1;
    }
    size_t length = strlen(line);
    if (length > 0 && line[length - 1] == '\n')
    {
        --length;
    }
    return static_cast<int>(length);
}

int PresentSquare(int descriptor, uint32_t color)
{
    static uint32_t square[KeepSquare * KeepSquare];
    for (uint32_t& pixel : square)
    {
        pixel = color;
    }
    return Present(descriptor, square, KeepSquare, KeepX, KeepY, KeepSquare, KeepSquare);
}

// The handover of docs/design/M38.md 1.7 and T12, on the console it runs on.
int RunHandover(bool exit_early, bool keep_screen)
{
    struct sigaction action = {};
    action.sa_handler = OnInterrupt;
    sigaction(SIGINT, &action, nullptr);
    const int descriptor = OpenFramebuffer();
    fb_info info = {};
    const bool informed = descriptor >= 0 && ioctl(descriptor, FB_GET_INFO, &info) == 0;
    // The splash must see the stage change from FB_GET_INFO before the acquire.
    usleep(HandoverPauseMicroseconds);
    const unsigned long flags = FB_ACQUIRE_RAW_KEYS | (keep_screen ? FB_ACQUIRE_KEEP_SCREEN : 0UL);
    if (!informed || ioctl(descriptor, FB_ACQUIRE, flags) != 0)
    {
        printf("fbtest: handover acquire failed (errno %d)\n", errno);
        return 1;
    }
    puts("fbtest: handover acquired");
    const EchoOff echo_off;
    fputs("\x1b[?25l", stdout);
    bool shown = false;
    bool presented_early = false;
    while (!shown)
    {
        fb_event event;
        if (read(descriptor, &event, sizeof(event)) != static_cast<ssize_t>(sizeof(event)))
        {
            if (errno == EINTR)
            {
                continue;
            }
            printf("fbtest: handover read failed (errno %d)\n", errno);
            return 1;
        }
        printf("fbtest: event %s %u %u\n", KindName(event.kind), event.code, event.modifiers);
        shown = event.kind == FB_EVENT_SHOWN;
        if (event.kind == FB_EVENT_HIDDEN && !presented_early)
        {
            if (exit_early)
            {
                puts("fbtest: exiting early");
                return 0;
            }
            presented_early = true;
            printf("fbtest: early present %d\n", PresentSquare(descriptor, EarlyColor));
        }
    }
    puts(interrupted != 0 ? "fbtest: signal ran" : "fbtest: no signal");
    printf("fbtest: line %d bytes\n", ReadLineLength());
    if (PresentSquare(descriptor, KeepColor) != 0)
    {
        printf("fbtest: present failed (errno %d)\n", errno);
        return 1;
    }
    puts("fbtest: presented");
    ReadLineLength();
    for (;;)
    {
        pollfd waiting = {descriptor, POLLIN, 0};
        fb_event event;
        if (poll(&waiting, 1, 0) != 1 || (waiting.revents & POLLIN) == 0 ||
            read(descriptor, &event, sizeof(event)) != static_cast<ssize_t>(sizeof(event)))
        {
            break;
        }
        printf("fbtest: event %s %u %u\n", KindName(event.kind), event.code, event.modifiers);
    }
    ioctl(descriptor, FB_RELEASE);
    close(descriptor);
    fputs("\x1b[?25h", stdout);
    puts("fbtest: handover done");
    // Exiting would restart the service, which acquires again at once.
    for (;;)
    {
        sleep(60);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--raw") == 0)
    {
        return RunRaw();
    }
    if (argc == 2 && strcmp(argv[1], "--keep") == 0)
    {
        return RunKeep();
    }
    if (argc == 2 && strcmp(argv[1], "--present") == 0)
    {
        return RunPresent();
    }
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "--resize") == 0)
    {
        return RunResize(argv[2], argc == 4 ? strtoul(argv[3], nullptr, 10) : 0);
    }
    if (argc >= 2 && strcmp(argv[1], "--handover") == 0)
    {
        const bool early = argc == 3 && strcmp(argv[2], "--exit-early") == 0;
        const bool blank = argc == 3 && strcmp(argv[2], "--no-keep") == 0;
        if (argc == 2 || early || blank)
        {
            return RunHandover(early, !blank);
        }
    }
    if (argc == 2)
    {
        return RunChild(argv[1]);
    }
    if (argc != 1)
    {
        puts("usage: fbtest [--raw | --keep | --present | --resize WxH [MS] | --handover "
             "[--exit-early "
             "| --no-keep]]");
        return 1;
    }
    const int descriptor = OpenFramebuffer();
    CheckOpenAndInfo(descriptor);
    CheckBeforeAcquire(descriptor);
    CheckNoTerminal();
    CheckAcquireAndBusy(descriptor);
    CheckEvents(descriptor);
    CheckPresentErrors(descriptor);
    CheckReleaseOnClose(descriptor);
    CheckReleaseWakesReader();
    CheckEventChildren();
    CheckReleaseAfterChild("hold", POSIX_SPAWN_BACKGROUND, 'h', "release when a child is killed",
                           true);
    CheckReleaseAfterChild("exit", POSIX_SPAWN_BACKGROUND, 'a', "release when a child exits",
                           false);
    CheckBackground();
    puts("fbtest: ok");
    return 0;
}
