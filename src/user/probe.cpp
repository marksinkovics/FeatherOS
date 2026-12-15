#include "auth/sha256.h"
#include "command_line.h"
#include "probe_protocol.h"
#include "tcp_client.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>

extern char** environ;

namespace
{

using namespace FeatherOS::User::Probe;

// In the initramfs, so it is never copied onto a disk (build.sh, tools/probe_config.py).
constexpr char DefaultSettingsPath[] = "/system/probe.conf";
// Short, so the probe connects soon after the DHCP lease when init starts it before the network.
constexpr uint32_t MaximumBackoffSeconds = 10;
// The server pings every 30 s; a link that dropped without a reset shows as silence.
constexpr int IdleMs = 95000;
constexpr int FrameMs = 30000;
// Output a command's children keep writing after it exited is read this long.
constexpr uint64_t DrainMs = 1000;

constexpr char Help[] =
    "usage: probe [-c file] [-a host:port -k secret] [-n count]\n"
    "Connects to a probe server (tools/probe_server.py) and runs the commands it sends with\n"
    "`shell -c`, sending back the exit status and up to 64 KiB of output. Every command and\n"
    "result carries an HMAC-SHA256 under the shared secret over a nonce the probe picks per\n"
    "connection; a command with a wrong one or a sequence number already used ends the\n"
    "connection. It reconnects forever, waiting up to 10 s between tries.\n"
    "  -c file    settings: address=<ipv4>:<port> and secret=<64 hex digits> (default\n"
    "             /system/probe.conf)\n"
    "  -a, -k     the address and the secret instead of a file\n"
    "  -n count   exit after count commands (tests)";

uint64_t NowMs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (static_cast<uint64_t>(now.tv_sec) * 1000) +
           (static_cast<uint64_t>(now.tv_nsec) / 1000000);
}

bool LoadSettings(const char* path, Settings* settings)
{
    const int file = open(path, O_RDONLY);
    if (file < 0)
    {
        printf("probe: %s: %s\n", path, strerror(errno));
        return false;
    }
    char text[512];
    const ssize_t length = read(file, text, sizeof(text));
    close(file);
    const bool parsed = length > 0 && static_cast<size_t>(length) < sizeof(text) &&
                        ParseSettings(text, static_cast<size_t>(length), settings);
    FeatherOS::User::Auth::SecureZero(text, sizeof(text));
    if (!parsed)
    {
        printf("probe: %s: needs address=<ipv4>:<port> and secret=<64 hex digits>\n", path);
    }
    return parsed;
}

int ConnectQuietly(const Settings& settings)
{
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(strtoul(settings.port, nullptr, 10)));
    if (inet_pton(AF_INET, settings.host, &address.sin_addr) != 1)
    {
        return -1;
    }
    const int connection = socket(AF_INET, SOCK_STREAM, 0);
    if (connection < 0)
    {
        return -1;
    }
    if (connect(connection, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
    {
        close(connection);
        return -1;
    }
    return connection;
}

bool ReceiveAll(int connection, uint8_t* data, size_t length, int first_wait_ms)
{
    size_t done = 0;
    int wait_ms = first_wait_ms;
    while (done < length)
    {
        pollfd descriptor{connection, POLLIN, 0};
        if (poll(&descriptor, 1, wait_ms) <= 0)
        {
            return false;
        }
        const ssize_t received = recv(connection, data + done, length - done, 0);
        if (received <= 0)
        {
            return false;
        }
        done += static_cast<size_t>(received);
        wait_ms = FrameMs;
    }
    return true;
}

bool SendFrame(int connection, const uint8_t* payload, size_t length)
{
    uint8_t header[4];
    WriteBig32(header, static_cast<uint32_t>(length));
    return FeatherOS::User::SendAll(connection, reinterpret_cast<const char*>(header), 4) &&
           FeatherOS::User::SendAll(connection, reinterpret_cast<const char*>(payload), length);
}

// Appends what fits; the rest is read and dropped.
void Keep(uint8_t* output, size_t capacity, size_t* length, const char* data, size_t count,
          bool* truncated)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (*length == capacity)
        {
            *truncated = true;
            return;
        }
        output[(*length)++] = static_cast<uint8_t>(data[index]);
    }
}

void KeepText(uint8_t* output, size_t capacity, size_t* length, const char* text)
{
    bool truncated = false;
    Keep(output, capacity, length, text, strlen(text), &truncated);
}

int32_t Run(const Command& command, uint8_t* output, size_t capacity, size_t* length)
{
    *length = 0;
    int pipe_ends[2];
    if (pipe(pipe_ends) != 0)
    {
        KeepText(output, capacity, length, "probe: no pipe\n");
        return -1;
    }
    char* arguments[] = {const_cast<char*>("shell"), const_cast<char*>("-c"),
                         const_cast<char*>(command.text), nullptr};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, pipe_ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipe_ends[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipe_ends[0]);
    posix_spawn_file_actions_addclose(&actions, pipe_ends[1]);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    pid_t child = -1;
    const int error = posix_spawnp(&child, "shell", &actions, &attributes, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    close(pipe_ends[1]);
    if (error != 0)
    {
        close(pipe_ends[0]);
        KeepText(output, capacity, length, "probe: cannot start shell\n");
        return -1;
    }
    const uint64_t deadline = NowMs() + (static_cast<uint64_t>(command.timeout_seconds) * 1000);
    uint64_t exited_at = 0;
    int status = 0;
    bool open_end = true;
    bool truncated = false;
    bool timed_out = false;
    while (open_end)
    {
        pollfd descriptor{pipe_ends[0], POLLIN, 0};
        if (poll(&descriptor, 1, 100) > 0)
        {
            char chunk[1024];
            const ssize_t count = read(pipe_ends[0], chunk, sizeof(chunk));
            if (count <= 0)
            {
                open_end = false;
            }
            else
            {
                Keep(output, capacity, length, chunk, static_cast<size_t>(count), &truncated);
            }
        }
        const uint64_t now = NowMs();
        if (exited_at == 0 && waitpid(child, &status, WNOHANG) == child)
        {
            exited_at = now;
        }
        if (exited_at != 0 && now - exited_at >= DrainMs)
        {
            break;
        }
        if (exited_at == 0 && now >= deadline)
        {
            kill(-child, SIGKILL);
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            timed_out = true;
            break;
        }
    }
    close(pipe_ends[0]);
    if (exited_at == 0 && !timed_out)
    {
        waitpid(child, &status, 0);
    }
    if (truncated)
    {
        *length = capacity - 64;
        KeepText(output, capacity, length, "\nprobe: output cut at 64 KiB\n");
    }
    if (timed_out)
    {
        KeepText(output, capacity, length, "\nprobe: timed out; killed\n");
        return 124;
    }
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

const char* VerdictName(Verdict verdict)
{
    switch (verdict)
    {
    case Verdict::BadMac:
        return "wrong mac";
    case Verdict::Replayed:
        return "sequence already used";
    default:
        return "malformed";
    }
}

// One connection, until it drops or misbehaves. buffer holds MaximumFrame bytes.
void Serve(int connection, const Settings& settings, uint8_t* buffer, uint64_t* handled,
           uint64_t limit)
{
    uint8_t nonce[NonceSize];
    arc4random_buf(nonce, sizeof(nonce));
    Session session(settings.secret, nonce);
    const size_t hello = session.Hello(buffer, MaximumFrame);
    if (!SendFrame(connection, buffer, hello))
    {
        return;
    }
    for (;;)
    {
        uint8_t header[4];
        if (!ReceiveAll(connection, header, sizeof(header), IdleMs))
        {
            return;
        }
        const uint32_t length = ReadBig32(header);
        if (length == 0 || length > CommandHeader + MaximumCommand + MacSize ||
            !ReceiveAll(connection, buffer, length, FrameMs))
        {
            printf("probe: dropped a connection: frame of %u bytes\n", length);
            return;
        }
        Command command{};
        const Verdict verdict = session.AcceptCommand(buffer, length, &command);
        if (verdict == Verdict::Ping)
        {
            continue;
        }
        if (verdict != Verdict::Accepted)
        {
            printf("probe: refused a command: %s\n", VerdictName(verdict));
            return;
        }
        // The command moves out of the buffer the output is written to.
        static char text[MaximumCommand + 1];
        memcpy(text, command.text, command.length + 1);
        command.text = text;
        size_t output_length = 0;
        const int32_t status = Run(command, buffer + ResultHeader, MaximumOutput, &output_length);
        const size_t sealed =
            session.SealResult(buffer, MaximumFrame, command.sequence, status, output_length);
        if (!SendFrame(connection, buffer, sealed))
        {
            return;
        }
        ++*handled;
        if (limit != 0 && *handled >= limit)
        {
            return;
        }
    }
}

} // namespace

using FeatherOS::User::HelpRequested;

int main(int argc, char** argv)
{
    if (HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    const char* path = DefaultSettingsPath;
    const char* address = nullptr;
    const char* secret = nullptr;
    uint64_t limit = 0;
    for (int index = 1; index < argc; ++index)
    {
        const bool has_value = index + 1 < argc;
        if (strcmp(argv[index], "-c") == 0 && has_value)
        {
            path = argv[++index];
        }
        else if (strcmp(argv[index], "-a") == 0 && has_value)
        {
            address = argv[++index];
        }
        else if (strcmp(argv[index], "-k") == 0 && has_value)
        {
            secret = argv[++index];
        }
        else if (strcmp(argv[index], "-n") == 0 && has_value)
        {
            limit = strtoull(argv[++index], nullptr, 10);
        }
        else
        {
            puts(Help);
            return 2;
        }
    }
    static Settings settings{};
    if (address != nullptr || secret != nullptr)
    {
        if (address == nullptr || secret == nullptr ||
            !ParseAddress(address, strlen(address), &settings) ||
            !ParseSecret(secret, settings.secret))
        {
            puts("probe: -a needs <ipv4>:<port> and -k 64 hex digits");
            return 2;
        }
    }
    else if (!LoadSettings(path, &settings))
    {
        if (path != DefaultSettingsPath)
        {
            return 1;
        }
        // init respawns a service that exits; an image without a stick's settings idles instead.
        for (;;)
        {
            pause();
        }
    }
    puts("probe: remote probe active");
    static uint8_t buffer[MaximumFrame];
    uint64_t handled = 0;
    uint32_t backoff = 1;
    bool reported = false;
    for (;;)
    {
        const int connection = ConnectQuietly(settings);
        if (connection < 0)
        {
            if (!reported)
            {
                printf("probe: cannot reach %s:%s; retrying\n", settings.host, settings.port);
                reported = true;
            }
            sleep(backoff);
            backoff = backoff * 2 > MaximumBackoffSeconds ? MaximumBackoffSeconds : backoff * 2;
            continue;
        }
        printf("probe: connected to %s:%s\n", settings.host, settings.port);
        reported = false;
        backoff = 1;
        Serve(connection, settings, buffer, &handled, limit);
        close(connection);
        if (limit != 0 && handled >= limit)
        {
            return 0;
        }
        printf("probe: connection ended; reconnecting\n");
        sleep(1);
    }
}
