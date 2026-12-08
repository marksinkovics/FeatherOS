#include "user/wintest_session.h"

#include "user/command_line.h"
#include "user/process_table.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/session/session_client.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <sys/un.h>
#include <time.h>

#include <string>
#include <vector>

namespace FeatherOS::Wintest
{

namespace
{

namespace D = FeatherOS::Desktop;
namespace Wire = FeatherOS::Desktop::Wire;
namespace S = FeatherOS::Desktop::Session;

constexpr int MaxDescriptor = 256;
constexpr int ConnectMs = 5000;
constexpr int ReplyMs = 5000;

const char* KindOf(int descriptor)
{
    struct stat details = {};
    if (fstat(descriptor, &details) != 0)
    {
        return "unknown";
    }
    struct stat null_device = {};
    if (S_ISCHR(details.st_mode) && stat("/dev/null", &null_device) == 0 &&
        details.st_rdev == null_device.st_rdev)
    {
        return "null";
    }
    if (S_ISFIFO(details.st_mode))
    {
        return "pipe";
    }
    if (S_ISSOCK(details.st_mode))
    {
        return "socket";
    }
    if (S_ISCHR(details.st_mode))
    {
        return "char";
    }
    if (S_ISREG(details.st_mode))
    {
        return "file";
    }
    return S_ISDIR(details.st_mode) ? "dir" : "other";
}

// Into a string, so that no descriptor of this program's own is open while they are counted.
void Report(std::string* out, const char* phase)
{
    char line[160];
    for (int descriptor = 0; descriptor < MaxDescriptor; ++descriptor)
    {
        if (fcntl(descriptor, F_GETFD) >= 0)
        {
            snprintf(line, sizeof(line), "%s fd %d %s\n", phase, descriptor, KindOf(descriptor));
            *out += line;
        }
    }
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry)
    {
        if (strncmp(*entry, "FEATHER_", 8) == 0)
        {
            snprintf(line, sizeof(line), "%s env %s\n", phase, *entry);
            *out += line;
        }
    }
}

// Says Hello, sends a ShellAttach and prints what the compositor answers: the Error NotPermitted
// for a connection of a process with no role, the first ShellState ("served") for the shell's.
void Append(std::string* out, const char* format, ...) __attribute__((format(printf, 2, 3)));
void Append(std::string* out, const char* format, ...)
{
    char line[200];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    *out += line;
}

void TryAttach(std::string* out, const char* label)
{
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectMs))
    {
        Append(out, "%s attach cannot connect %s\n", label, strerror(errno));
        return;
    }
    uint8_t message[Wire::MaxMessageSize];
    Wire::Hello hello = {};
    hello.magic = Wire::Magic;
    hello.version = Wire::Version;
    Wire::CopyString(hello.app_id, Wire::AppIdLength, "shell");
    size_t size = Wire::Encode(0, hello, message, sizeof(message));
    size_t sent = 0;
    uint8_t attach[Wire::MaxMessageSize];
    const size_t attach_size = Wire::Encode(0, Wire::ShellAttach{0}, attach, sizeof(attach));
    std::vector<uint8_t> bytes(message, message + size);
    bytes.insert(bytes.end(), attach, attach + attach_size);
    while (sent < bytes.size())
    {
        size_t count = 0;
        const D::Peer::Io result = peer.Write(bytes.data() + sent, bytes.size() - sent, &count);
        if (result == D::Peer::Io::Done)
        {
            sent += count;
        }
        else if (result != D::Peer::Io::WouldBlock)
        {
            break;
        }
        else
        {
            peer.Wait(D::Peer::Writable, 100);
        }
    }
    Wire::Decoder decoder(Wire::Direction::Events);
    const int64_t until = peer.NowMilliseconds() + ReplyMs;
    while (peer.NowMilliseconds() < until)
    {
        uint8_t buffer[2048];
        size_t count = 0;
        const D::Peer::Io result = peer.Read(buffer, sizeof(buffer), &count);
        if (result == D::Peer::Io::Done)
        {
            size_t offset = 0;
            while (offset < count)
            {
                offset += decoder.Feed(buffer + offset, count - offset);
                Wire::Message event;
                while (decoder.Next(&event) == Wire::DecodeStatus::Ready)
                {
                    if (event.opcode == Wire::Opcode::Error)
                    {
                        Append(out, "%s attach error %u %s\n", label, event.body.error.code,
                               event.body.error.text);
                        return;
                    }
                    if (event.opcode == Wire::Opcode::ShellState)
                    {
                        Append(out, "%s attach served\n", label);
                        return;
                    }
                }
            }
        }
        else if (result == D::Peer::Io::WouldBlock)
        {
            peer.Wait(D::Peer::Readable, 100);
        }
        else
        {
            break;
        }
    }
    Append(out, "%s attach no answer\n", label);
}

bool WriteFile(const char* path, const std::string& text)
{
    FILE* file = fopen(path, "w");
    if (file == nullptr)
    {
        printf("wintest: %s: %s\n", path, strerror(errno));
        return false;
    }
    const bool ok = fwrite(text.data(), 1, text.size(), file) == text.size();
    return fclose(file) == 0 && ok;
}

int RunDescriptors(const char* path)
{
    std::string text;
    Report(&text, "before");
    const D::Session::GateResult gate = D::Session::PassGate();
    Append(&text, "gate %d\n", static_cast<int>(gate));
    Report(&text, "after");
    TryAttach(&text, "app");
    return WriteFile(path, text) ? 0 : 1;
}

int64_t NowMs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

bool WaitForFile(const char* path, int timeout_ms)
{
    const int64_t until = NowMs() + timeout_ms;
    while (NowMs() < until)
    {
        if (access(path, F_OK) == 0)
        {
            return true;
        }
        usleep(50000);
    }
    return false;
}

void AppendAnswer(std::string* out, const char* what, S::AskError error, const S::Answer& answer)
{
    if (error != S::AskError::None)
    {
        Append(out, "script %s: no answer %d\n", what, static_cast<int>(error));
        return;
    }
    Append(out, "script %s: %s %s\n", what, S::LaunchStatusText(answer.status),
           answer.process != 0 ? "with a process" : "without");
}

// What `launch ID` prints, as it ran as a child of this program: the asker is then that child,
// which holds no role.
void RunLaunchProgram(std::string* out, const char* id, const char* path)
{
    const std::string output = std::string(path) + ".launch";
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, output.c_str(), O_WRONLY | O_CREAT | O_TRUNC,
                                     0644);
    char program[] = "/system/launch";
    std::string name = id;
    char* arguments[] = {program, name.data(), nullptr};
    pid_t child = 0;
    const int error = posix_spawn(&child, program, &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (error != 0)
    {
        Append(out, "script exec %s: cannot start: %s\n", id, strerror(error));
        return;
    }
    int status = 0;
    waitpid(child, &status, 0);
    char text[160] = {};
    FILE* file = fopen(output.c_str(), "r");
    if (file != nullptr)
    {
        const size_t count = fread(text, 1, sizeof(text) - 1, file);
        text[count] = 0;
        fclose(file);
    }
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == ' '))
    {
        text[--length] = 0;
    }
    // The process number is not stable; the words are.
    char* last = strrchr(text, ' ');
    if (last != nullptr && last[1] >= '0' && last[1] <= '9')
    {
        *last = 0;
    }
    Append(out, "script exec %s: exit %d %s\n", id, WIFEXITED(status) ? WEXITSTATUS(status) : -1,
           text);
}

// SIGSTOP to the compositor, which is this program's sibling: `desktop` must find that it does not
// answer, end it and start another. Once: the shell that is started with the new compositor finds
// the mark and goes on; the first waits to be ended with the compositor it stopped.
void StopCompositor(std::string* out, const char* path)
{
    const std::string mark = std::string(path != nullptr ? path : "/tmp/script") + ".stopped";
    if (access(mark.c_str(), F_OK) == 0)
    {
        Append(out, "script stop compositor: already done\n");
        return;
    }
    FeatherOS::User::ProcessInfo table[FeatherOS::User::MaximumListedProcesses];
    const size_t count =
        FeatherOS::User::ReadProcessTable(table, FeatherOS::User::MaximumListedProcesses);
    for (size_t index = 0; index < count; ++index)
    {
        if (strcmp(table[index].name, "compositor") == 0 &&
            table[index].parent == static_cast<unsigned long long>(getppid()))
        {
            WriteFile(mark.c_str(), "stopped\n");
            kill(static_cast<pid_t>(table[index].pid), SIGSTOP);
            Append(out, "script stop compositor: stopped\n");
            if (path != nullptr)
            {
                WriteFile(path, *out);
            }
            sleep(60);
            return;
        }
    }
    Append(out, "script stop compositor: not found\n");
}

// The shell's own errands, after it has been attached: a list of items for a test.
//   ID        ask `desktop` to start the app, as the shell does
//   exec:ID   start /system/launch ID as a child, which is a program asking and not the shell
//   +MS       wait
//   file:PATH wait for the file to exist (30 s)
//   stop:compositor  stop the compositor, once (waits to be ended with it)
//   end:KIND  ask for the end of the session (logout, restart, shutdown)
// Returns false after an end, which the caller then waits out.
bool RunScript(const char* script, const char* path, std::string* text)
{
    std::string rest = script;
    bool ended = false;
    while (!rest.empty())
    {
        const size_t comma = rest.find(',');
        const std::string item = rest.substr(0, comma);
        rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
        S::Answer answer;
        if (item[0] == '+')
        {
            unsigned long long milliseconds = 0;
            if (FeatherOS::User::ParseUnsigned(item.c_str() + 1, &milliseconds))
            {
                usleep(static_cast<unsigned>(milliseconds) * 1000);
            }
        }
        else if (item.compare(0, 5, "file:") == 0)
        {
            Append(text, "script wait %s: %s\n", item.c_str() + 5,
                   WaitForFile(item.c_str() + 5, 30000) ? "found" : "timed out");
        }
        else if (item.compare(0, 5, "exec:") == 0)
        {
            RunLaunchProgram(text, item.c_str() + 5, path != nullptr ? path : "/tmp/script");
        }
        else if (item == "stop:compositor")
        {
            StopCompositor(text, path);
        }
        else if (item.compare(0, 4, "end:") == 0)
        {
            const char* kind = item.c_str() + 4;
            const uint32_t number = strcmp(kind, "logout") == 0    ? D::Session::EndLogOut
                                    : strcmp(kind, "restart") == 0 ? D::Session::EndRestart
                                                                   : D::Session::EndShutDown;
            AppendAnswer(text, item.c_str(), S::AskEndSession(number, &answer), answer);
            ended = true;
        }
        else
        {
            AppendAnswer(text, ("launch " + item).c_str(),
                         S::AskLaunch(item.c_str(), false, &answer), answer);
        }
        if (path != nullptr)
        {
            WriteFile(path, *text);
        }
    }
    return !ended;
}

int RunStartShell(int argc, char** argv)
{
    const char* path = argc > 2 ? argv[2] : nullptr;
    const char* script = argc > 4 && strcmp(argv[3], "--script") == 0 ? argv[4] : nullptr;
    std::string text;
    Report(&text, "program before");
    D::Session::PassGate();
    Report(&text, "program after");
    // The file's name is in the label, so that a harness can tell the lines of several apart.
    const std::string label =
        std::string("wintest start-shell ") + (path != nullptr ? path : "") + ":";
    TryAttach(&text, label.c_str());
    fputs(text.c_str(), stdout);
    fflush(stdout);
    if (path != nullptr)
    {
        WriteFile(path, text);
    }
    if (script != nullptr && !RunScript(script, path, &text))
    {
        // Ended by its own request: `desktop` has nothing left to wait for.
        return 0;
    }
    // The shell stays until `desktop` ends it; one that exited would be started again.
    for (;;)
    {
        sleep(1);
    }
}

// Starts a request and never finishes it, as a hostile program would: `desktop` closes the
// connection after its 2 s, and what is written is how long that took.
int RunHold(const char* path)
{
    D::Session::PassGate();
    const int descriptor = S::ConnectSession(5000);
    std::string text;
    if (descriptor < 0)
    {
        Append(&text, "hold: cannot connect %s\n", strerror(errno));
        return WriteFile(path, text) ? 1 : 2;
    }
    S::Launch request = {};
    strcpy(request.app_id, "hold");
    uint8_t frame[D::Session::MaxFrameSize];
    const size_t size = S::EncodeSession(request, frame, sizeof(frame));
    const int64_t start = NowMs();
    send(descriptor, frame, size / 2, MSG_NOSIGNAL);
    bool closed = false;
    while (NowMs() - start < 8000)
    {
        pollfd entry = {descriptor, POLLIN, 0};
        if (poll(&entry, 1, 200) > 0)
        {
            uint8_t buffer[64];
            const ssize_t count = recv(descriptor, buffer, sizeof(buffer), MSG_DONTWAIT);
            if (count <= 0 && !(count < 0 && errno == EAGAIN))
            {
                closed = true;
                break;
            }
        }
    }
    const int64_t took = NowMs() - start;
    Append(&text, "hold: %s after %s\n", closed ? "closed" : "not closed",
           took >= 1900 && took <= 4500 ? "about 2 s" : (took < 1900 ? "too soon" : "too late"));
    close(descriptor);
    return WriteFile(path, text) ? 0 : 1;
}

void Flood(std::string* text, std::vector<int>* held)
{
    sockaddr_un address = {};
    const char* name = getenv("FEATHER_SESSION");
    name = name != nullptr && name[0] != '\0' ? name : S::DefaultSessionName;
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, strlen(name));
    const auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + strlen(name));
    int connected = 0;
    int blocked = 0;
    for (int index = 0; index < 20; ++index)
    {
        const int descriptor = socket(AF_UNIX, SOCK_STREAM, 0);
        if (descriptor < 0)
        {
            break;
        }
        fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK);
        if (connect(descriptor, reinterpret_cast<sockaddr*>(&address), size) == 0)
        {
            held->push_back(descriptor);
            ++connected;
        }
        else
        {
            ++blocked;
            close(descriptor);
        }
        usleep(20000);
    }
    usleep(600000);
    int refused = 0;
    for (const int descriptor : *held)
    {
        uint8_t buffer[16];
        if (recv(descriptor, buffer, sizeof(buffer), MSG_DONTWAIT) == 0)
        {
            ++refused;
        }
    }
    Append(text, "probe flood: %s\n",
           connected + blocked == 20 && refused + blocked >= 5 && refused + blocked <= 20
               ? "refused enough"
               : "refused too few");
}

// What a program that is not the shell gets from `feather-session`.
int RunProbe(const char* path)
{
    D::Session::PassGate();
    std::string text;
    S::Answer answer;
    AppendAnswer(&text, "end", S::AskEndSession(D::Session::EndLogOut, &answer), answer);
    AppendAnswer(&text, "unknown", S::AskLaunch("no-such-app", false, &answer), answer);
    {
        // A launch that claims a document and sends none is closed without an answer.
        const int descriptor = S::ConnectSession(5000);
        S::Launch request = {};
        strcpy(request.app_id, "probe");
        request.documents = 1;
        const S::AskError error = descriptor < 0
                                      ? S::AskError::NoConnection
                                      : S::AskOn(descriptor, D::Session::SessionOp::Launch,
                                                 &request, sizeof(request), 5000, &answer);
        AppendAnswer(&text, "documents missing", error, answer);
        if (descriptor >= 0)
        {
            close(descriptor);
        }
    }
    {
        const int document = open("/dev/null", O_RDONLY);
        S::LaunchWith with;
        with.documents.push_back({"/dev/null", document});
        AppendAnswer(&text, "document sent", S::AskLaunchWith("no-such-app", false, with, &answer),
                     answer);
        close(document);
    }
    {
        const int descriptor = S::ConnectSession(5000);
        const uint8_t garbage[40] = {0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE};
        const int64_t start = NowMs();
        bool closed = false;
        bool answered = false;
        if (descriptor >= 0)
        {
            send(descriptor, garbage, sizeof(garbage), MSG_NOSIGNAL);
            while (NowMs() - start < 1500 && !closed)
            {
                pollfd entry = {descriptor, POLLIN, 0};
                if (poll(&entry, 1, 100) > 0)
                {
                    uint8_t buffer[16];
                    const ssize_t count = recv(descriptor, buffer, sizeof(buffer), MSG_DONTWAIT);
                    answered = count > 0;
                    closed = count <= 0 && !(count < 0 && errno == EAGAIN);
                }
            }
            close(descriptor);
        }
        Append(&text, "probe garbage: %s\n",
               closed && !answered ? "closed, no answer" : "kept or answered");
    }
    std::vector<int> held;
    Flood(&text, &held);
    WriteFile(path, text);
    // The shell waits for this file before it asks for a launch of its own: the 2 connections
    // kept for it are what it uses while this program holds the others.
    const std::string ready = std::string(path) + ".ready";
    WriteFile(ready.c_str(), "ready\n");
    sleep(6);
    for (const int descriptor : held)
    {
        close(descriptor);
    }
    return 0;
}

// Holds two descriptors that are not close-on-exec, one of them at 3 where `desktop` puts its
// channel and a gate, and starts the program with them: what `desktop` starts must not see them.
int RunParentDescriptors(int argc, char** argv)
{
    const int first = open("/dev/null", O_RDONLY);
    const int second = first >= 0 ? dup2(first, 9) : -1;
    if (first < 0 || second < 0 || argc < 3)
    {
        fputs("usage: wintest --parent-fds PROGRAM [ARGS...]\n", stderr);
        return 2;
    }
    std::string path = argv[2];
    if (path.find('/') == std::string::npos)
    {
        path = "/system/" + path;
    }
    std::vector<char*> arguments;
    for (int index = 2; index < argc; ++index)
    {
        arguments.push_back(argv[index]);
    }
    // A forced run keeps Ctrl+C; the shell splits a command into at most 16 words, which the
    // cases that start several programs have used up.
    static char userFlag[] = "--user";
    static char userName[] = "root";
    if (strcmp(argv[2], "desktop") == 0)
    {
        arguments.insert(arguments.begin() + 1, {userFlag, userName});
    }
    arguments.push_back(nullptr);
    // A group of its own that takes the console, so that Ctrl+C is for the program and not for
    // this one, which waits.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    pid_t child = 0;
    const int error =
        posix_spawn(&child, path.c_str(), nullptr, &attributes, arguments.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
    {
        printf("wintest parent-fds: %s: %s\n", path.c_str(), strerror(error));
        return 1;
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

} // namespace

const char SessionHelp[] =
    "Session modes (design M42 1.2), started by `desktop` and not by hand:\n"
    "  --descriptors FILE   writes the descriptors (number and kind) and the FEATHER_ variables "
    "it\n"
    "                       holds before and after the gate, then what the compositor answers to "
    "a\n"
    "                       ShellAttach: a program started as an app has none of 3 but the gate's\n"
    "                       pipe, 0 to 2 on /dev/null, and gets NotPermitted (8).\n"
    "  --fds FILE           writes the descriptors it holds (number and kind), for a program that\n"
    "                       was not started through a gate.\n"
    "  --start-shell [FILE] passes the gate, sends a ShellAttach and prints 'wintest start-shell:\n"
    "                       attach error N text' (BadMessage, 1, when it holds the Shell role), "
    "then\n"
    "                       waits to be ended. --script ITEMS (after FILE) runs its errands\n"
    "                       with `desktop` first: ID (launch), exec:ID (the launch program),\n"
    "                       +MS, file:PATH (wait for it), end:logout; the answers go to FILE.\n"
    "  --session-hold FILE  sends half a request to feather-session and waits to be closed.\n"
    "  --session-probe FILE asks feather-session what a program that is not the shell may,\n"
    "                       floods it with connections, then holds them 6 s.\n";

bool IsSessionMode(const char* flag)
{
    return strcmp(flag, "--descriptors") == 0 || strcmp(flag, "--fds") == 0 ||
           strcmp(flag, "--start-shell") == 0 || strcmp(flag, "--parent-fds") == 0 ||
           strcmp(flag, "--session-hold") == 0 || strcmp(flag, "--session-probe") == 0;
}

int RunSession(int argc, char** argv)
{
    const char* argument = argc > 2 ? argv[2] : nullptr;
    if (strcmp(argv[1], "--descriptors") == 0)
    {
        if (argument == nullptr)
        {
            fputs("usage: wintest --descriptors FILE\n", stderr);
            return 1;
        }
        return RunDescriptors(argument);
    }
    if (strcmp(argv[1], "--parent-fds") == 0)
    {
        return RunParentDescriptors(argc, argv);
    }
    if (strcmp(argv[1], "--fds") == 0)
    {
        if (argument == nullptr)
        {
            fputs("usage: wintest --fds FILE\n", stderr);
            return 1;
        }
        std::string text;
        Report(&text, "now");
        return WriteFile(argument, text) ? 0 : 1;
    }
    if (strcmp(argv[1], "--session-hold") == 0 || strcmp(argv[1], "--session-probe") == 0)
    {
        if (argument == nullptr)
        {
            fprintf(stderr, "usage: wintest %s FILE\n", argv[1]);
            return 1;
        }
        return strcmp(argv[1], "--session-hold") == 0 ? RunHold(argument) : RunProbe(argument);
    }
    return RunStartShell(argc, argv);
}

} // namespace FeatherOS::Wintest
