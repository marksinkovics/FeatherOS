#include "command_line.h"
#include "init_control.h"
#include "init_query.h"

#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace FeatherOS::User::Init;

constexpr char Usage[] = "usage: service list|start|stop|restart|enable|disable|on|off [NAME]";
constexpr char Help[] =
    "usage: service list|start|stop|restart|enable|disable|on|off [NAME]\n"
    "Asks init (the abstract socket feather-init) about its services. list shows each\n"
    "service's state, process and whether it starts at boot; the other commands need\n"
    "uid 0 (sudo service ...) and name one service: its program, or its terminal for a\n"
    "console or login. Stop sends SIGTERM and SIGKILL after 2 s and the service is not\n"
    "restarted; restart stops it and starts it again. enable and disable edit\n"
    "/etc/init.disabled and apply from the next boot, and only to built-in services.\n"
    "on enables and then starts, off disables and then stops, each in one command.\n"
    "Services the session stands on (consoles, logins, restart=keep) are never changed.";

namespace
{

struct Command
{
    const char* word;
    uint16_t opcode;
};

constexpr Command Commands[] = {
    {"list", OpList},     {"start", OpStart},     {"stop", OpStop}, {"restart", OpRestart},
    {"enable", OpEnable}, {"disable", OpDisable}, {"on", OpEnable}, {"off", OpDisable},
};

constexpr int ExitTimeout = 3;
constexpr uint64_t ConnectRetryMilliseconds = 50;

uint64_t NowMilliseconds()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

uint64_t Remaining(uint64_t deadline)
{
    const uint64_t now = NowMilliseconds();
    return now >= deadline ? 0 : deadline - now;
}

// Local sockets have no SO_RCVTIMEO, so every wait is a poll against one deadline. A connect to a
// full backlog would otherwise wait for ever; non-blocking, it answers EAGAIN.
int Connect(uint64_t deadline)
{
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, ControlName, sizeof(ControlName) - 1);
    const auto size =
        static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + sizeof(ControlName) - 1);
    for (;;)
    {
        const int connection = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (connection < 0)
        {
            return -1;
        }
        if (connect(connection, reinterpret_cast<sockaddr*>(&address), size) == 0)
        {
            return connection;
        }
        const int reason = errno;
        close(connection);
        if (reason != EAGAIN || Remaining(deadline) == 0)
        {
            errno = reason;
            return -1;
        }
        usleep(ConnectRetryMilliseconds * 1000);
    }
}

bool Send(int connection, const uint8_t* request, uint64_t request_size, uint64_t deadline)
{
    uint64_t sent = 0;
    while (sent < request_size)
    {
        const ssize_t count = send(connection, request + sent, request_size - sent, MSG_NOSIGNAL);
        if (count > 0)
        {
            sent += static_cast<uint64_t>(count);
            continue;
        }
        if (count == 0)
        {
            errno = EPIPE;
            return false;
        }
        if (errno != EAGAIN && errno != EINTR)
        {
            return false;
        }
        const uint64_t left = Remaining(deadline);
        if (left == 0)
        {
            errno = ETIMEDOUT;
            return false;
        }
        pollfd entry = {connection, POLLOUT, 0};
        poll(&entry, 1, static_cast<int>(left));
    }
    return true;
}

int64_t ReadSome(void* context, uint8_t* buffer, uint64_t capacity)
{
    const ssize_t count = recv(*static_cast<int*>(context), buffer, capacity, 0);
    if (count >= 0)
    {
        return count;
    }
    return errno == EAGAIN || errno == EINTR ? -1 : -2;
}

void WaitReadable(void* context, uint64_t milliseconds)
{
    pollfd entry = {*static_cast<int*>(context), POLLIN, 0};
    poll(&entry, 1, static_cast<int>(milliseconds));
}

uint64_t Now(void*)
{
    return NowMilliseconds();
}

const char* StateText(State state)
{
    switch (state)
    {
    case State::Running:
        return "running";
    case State::Stopped:
        return "stopped";
    case State::Finished:
        return "finished";
    case State::Failed:
        return "failed";
    case State::Disabled:
        return "disabled";
    }
    return "unknown";
}

const char* StatusText(uint32_t status)
{
    switch (static_cast<Status>(status))
    {
    case Status::Done:
        return nullptr;
    case Status::Unknown:
        return "no such service";
    case Status::Core:
        return "the system stands on it and it is not changed";
    case Status::NotPermitted:
        return "not permitted (it needs uid 0, and enable and disable only apply to built-in "
               "services)";
    case Status::Already:
        return "nothing to do (already so)";
    case Status::Failed:
        return "failed (it did not start, or /etc/init.disabled could not be written)";
    }
    return "unknown answer";
}

int PrintList(const uint8_t* reply, uint64_t size)
{
    const uint32_t count = ReplyObject(reply);
    for (uint32_t index = 0; index < count; ++index)
    {
        Entry entry{};
        if (!DecodeEntry(reply, size, index, &entry))
        {
            return 1;
        }
        char process[24] = "-";
        if (entry.process != 0)
        {
            snprintf(process, sizeof(process), "%llu",
                     static_cast<unsigned long long>(entry.process));
        }
        printf("%-12s %-8s %-6s %s%s\n", entry.name, StateText(entry.state), process,
               (entry.flags & FlagEnabledAtBoot) != 0 ? "at boot" : "not at boot",
               (entry.flags & FlagCore) != 0 ? ", needed by the system" : "");
    }
    return 0;
}

enum class Reach : uint8_t
{
    Answered,
    Unreachable,
    TimedOut,
    Closed,
    Malformed,
};

Reach Exchange(uint16_t opcode, const char* name, uint64_t deadline, uint8_t* reply,
               uint64_t* reply_size, int* error)
{
    uint8_t request[RequestSize];
    const uint64_t request_size = BuildRequest(opcode, name, request);
    int connection = Connect(deadline);
    if (connection < 0 && errno != EAGAIN)
    {
        *error = errno;
        return Reach::Unreachable;
    }
    Receive result = Receive::TimedOut;
    if (connection >= 0 && Send(connection, request, request_size, deadline))
    {
        ClientIo io{&connection, ReadSome, WaitReadable, Now};
        result = ReceiveReply(io, reply, reply_size, Remaining(deadline));
    }
    else if (connection >= 0 && errno != ETIMEDOUT)
    {
        result = Receive::Closed;
    }
    if (connection >= 0)
    {
        close(connection);
    }
    switch (result)
    {
    case Receive::Answered:
        return Reach::Answered;
    case Receive::TimedOut:
        return Reach::TimedOut;
    case Receive::Malformed:
        return Reach::Malformed;
    default:
        return Reach::Closed;
    }
}

int ReportUnanswered(Reach reach, int error)
{
    if (reach == Reach::Unreachable)
    {
        fprintf(stderr, "service: cannot reach init: %s\n", strerror(error));
        return 1;
    }
    if (reach == Reach::TimedOut)
    {
        fprintf(stderr, "service: init did not answer within %llu s\n",
                static_cast<unsigned long long>(ClientTimeoutSeconds));
        return ExitTimeout;
    }
    fprintf(stderr, "service: %s\n",
            reach == Reach::Malformed ? "init sent an answer that is not one"
                                      : "init closed the connection without a whole answer");
    return 1;
}

// One request per connection; both of an on or off share one deadline.
int OnOff(const char* name, bool on, uint64_t deadline)
{
    const uint16_t opcodes[2] = {on ? OpEnable : OpDisable, on ? OpStart : OpStop};
    Status status[2] = {Status::Done, Status::Done};
    for (int step = 0; step < 2; ++step)
    {
        uint8_t reply[ReplyCapacity];
        uint64_t reply_size = 0;
        int error = 0;
        const Reach reach = Exchange(opcodes[step], name, deadline, reply, &reply_size, &error);
        if (reach != Reach::Answered)
        {
            return ReportUnanswered(reach, error);
        }
        status[step] = static_cast<Status>(ReplyObject(reply));
        if (OnOffExit(status[0], Status::Done) != 0)
        {
            break;
        }
    }
    const int code = OnOffExit(status[0], status[1]);
    if (code != 0)
    {
        const bool first = OnOffExit(status[0], Status::Done) != 0;
        const char* problem = StatusText(static_cast<uint32_t>(status[first ? 0 : 1]));
        if (first)
        {
            fprintf(stderr, "service: %s: %s\n", name, problem);
        }
        else
        {
            fprintf(stderr, "service: %s: %s now, but %s\n", name, on ? "at start" : "not at start",
                    problem);
        }
    }
    return code;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    const Command* command = nullptr;
    for (const Command& candidate : Commands)
    {
        if (argc > 1 && strcmp(argv[1], candidate.word) == 0)
        {
            command = &candidate;
        }
    }
    const bool list = command != nullptr && command->opcode == OpList;
    if (command == nullptr || argc != (list ? 2 : 3) || (!list && strlen(argv[2]) >= NameSize))
    {
        fprintf(stderr, "%s\n", Usage);
        return 2;
    }
    const uint64_t deadline = NowMilliseconds() + ClientTimeoutMilliseconds;
    if (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0)
    {
        return OnOff(argv[2], argv[1][1] == 'n', deadline);
    }
    uint8_t reply[ReplyCapacity];
    uint64_t reply_size = 0;
    int error = 0;
    const Reach reach =
        Exchange(command->opcode, list ? "" : argv[2], deadline, reply, &reply_size, &error);
    if (reach != Reach::Answered)
    {
        return ReportUnanswered(reach, error);
    }
    if (list)
    {
        return PrintList(reply, reply_size);
    }
    const char* problem = StatusText(ReplyObject(reply));
    if (problem != nullptr)
    {
        fprintf(stderr, "service: %s: %s\n", argv[2], problem);
        return 1;
    }
    return 0;
}
