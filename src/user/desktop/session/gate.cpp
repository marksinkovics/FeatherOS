#include "user/desktop/session/gate.h"

#include "user/desktop/session/session_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr int MaxGateDescriptor = 1023;

int64_t NowMilliseconds()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

// "<descriptor>:<process>"
bool ParseValue(const char* text, int* descriptor, long* process)
{
    if (text[0] == '\0' || strlen(text) > 24)
    {
        return false;
    }
    long values[2] = {0, 0};
    int field = 0;
    bool digits = false;
    for (const char* at = text;; ++at)
    {
        if (*at >= '0' && *at <= '9')
        {
            values[field] = values[field] * 10 + (*at - '0');
            digits = true;
        }
        else if ((*at == ':' && field == 0) || *at == '\0')
        {
            if (!digits)
            {
                return false;
            }
            if (*at == '\0')
            {
                break;
            }
            field = 1;
            digits = false;
        }
        else
        {
            return false;
        }
    }
    if (field != 1 || values[0] < 3 || values[0] > MaxGateDescriptor || values[1] < 1)
    {
        return false;
    }
    *descriptor = static_cast<int>(values[0]);
    *process = values[1];
    return true;
}

GateLaunch g_launched;

// The program's own children must not inherit what the desktop handed it, whether or not the
// program takes the documents; only descriptors below the gate, and no more than a launch can
// carry.
void KeepFromChildren(int gate)
{
    const int end = gate < FirstDocumentDescriptor + static_cast<int>(MaxDocuments)
                        ? gate
                        : FirstDocumentDescriptor + static_cast<int>(MaxDocuments);
    for (int descriptor = FirstDocumentDescriptor; descriptor < end; ++descriptor)
    {
        const int flags = fcntl(descriptor, F_GETFD);
        if (flags >= 0)
        {
            fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC);
        }
    }
}

void CloseDocuments(size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        close(FirstDocumentDescriptor + static_cast<int>(index));
    }
}

void AppendRecord(std::string* out, const std::string& text)
{
    out->push_back(static_cast<char>(text.size() & 0xFF));
    out->push_back(static_cast<char>(text.size() >> 8));
    *out += text;
}

bool ReadRecord(const char* bytes, size_t size, size_t* at, size_t limit, std::string* text)
{
    if (size - *at < 2)
    {
        return false;
    }
    const size_t length = static_cast<unsigned char>(bytes[*at]) |
                          static_cast<size_t>(static_cast<unsigned char>(bytes[*at + 1])) << 8;
    *at += 2;
    if (length > limit || size - *at < length)
    {
        return false;
    }
    text->assign(bytes + *at, length);
    *at += length;
    return true;
}

} // namespace

std::string EncodeGatePayload(const GateLaunch& launch)
{
    if (launch.note.empty() && launch.documents.empty())
    {
        return std::string();
    }
    std::string out;
    out.push_back(static_cast<char>(launch.documents.size()));
    AppendRecord(&out, launch.note);
    for (const std::string& name : launch.documents)
    {
        AppendRecord(&out, name);
    }
    return out;
}

bool ParseGatePayload(const char* bytes, size_t size, GateLaunch* launch)
{
    GateLaunch parsed;
    if (size != 0)
    {
        const size_t count = static_cast<unsigned char>(bytes[0]);
        size_t at = 1;
        if (count > MaxDocuments || !ReadRecord(bytes, size, &at, MaxNoteBytes, &parsed.note))
        {
            return false;
        }
        for (size_t index = 0; index < count; ++index)
        {
            std::string name;
            if (!ReadRecord(bytes, size, &at, MaxDocumentNameBytes, &name) ||
                (!name.empty() && !ValidDocumentName(name)))
            {
                return false;
            }
            parsed.documents.push_back(std::move(name));
        }
        if (at != size)
        {
            return false;
        }
    }
    *launch = std::move(parsed);
    return true;
}

const GateLaunch& LaunchedWith()
{
    return g_launched;
}

void SetLaunchedWith(GateLaunch launch)
{
    g_launched = std::move(launch);
}

GateResult PassGate(int timeout_ms)
{
    const char* value = getenv(GateVariable);
    if (value == nullptr)
    {
        return GateResult::None;
    }
    char copy[32];
    const size_t length = strlen(value);
    if (length >= sizeof(copy))
    {
        unsetenv(GateVariable);
        return GateResult::Invalid;
    }
    memcpy(copy, value, length + 1);
    unsetenv(GateVariable);
    int descriptor = -1;
    long desktop = 0;
    struct stat details = {};
    if (!ParseValue(copy, &descriptor, &desktop))
    {
        return GateResult::Invalid;
    }
    KeepFromChildren(descriptor);
    if (desktop != static_cast<long>(getppid()))
    {
        return GateResult::Stale;
    }
    const int flags = fcntl(descriptor, F_GETFL);
    if (flags < 0 || (flags & O_ACCMODE) != O_RDONLY || fstat(descriptor, &details) != 0 ||
        !S_ISFIFO(details.st_mode))
    {
        return GateResult::Invalid;
    }
    const int64_t deadline = NowMilliseconds() + timeout_ms;
    GateResult result = GateResult::TimedOut;
    std::string payload;
    for (;;)
    {
        const int64_t left = deadline - NowMilliseconds();
        if (left <= 0)
        {
            break;
        }
        pollfd waiting = {descriptor, POLLIN, 0};
        const int ready = poll(&waiting, 1, static_cast<int>(left));
        if (ready < 0 && errno == EINTR)
        {
            continue;
        }
        if (ready <= 0)
        {
            break;
        }
        char chunk[128];
        const ssize_t count =
            (waiting.revents & POLLIN) != 0 ? read(descriptor, chunk, sizeof(chunk)) : 0;
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            result = GateResult::Passed;
            break;
        }
        if (payload.size() <= MaxGatePayloadBytes)
        {
            payload.append(chunk, static_cast<size_t>(count));
        }
    }
    close(descriptor);
    if (result == GateResult::Passed)
    {
        GateLaunch launch;
        const bool parsed = ParseGatePayload(payload.data(), payload.size(), &launch);
        if (!parsed ||
            launch.documents.size() != static_cast<size_t>(descriptor - FirstDocumentDescriptor))
        {
            if (parsed && FirstDocumentDescriptor + launch.documents.size() <=
                              static_cast<size_t>(descriptor))
            {
                CloseDocuments(launch.documents.size());
            }
            launch = GateLaunch();
        }
        SetLaunchedWith(std::move(launch));
    }
    return result;
}

std::string GateValue(int descriptor, long desktop)
{
    return std::to_string(descriptor) + ":" + std::to_string(desktop);
}

bool EnvironmentFits(const std::vector<std::string>& variables)
{
    size_t used = 0;
    size_t count = 0;
    for (const std::string& variable : variables)
    {
        if (++count > MaxEnvironmentVariables || used + variable.size() + 2 > MaxEnvironmentBytes)
        {
            return false;
        }
        used += variable.size() + 1;
    }
    return true;
}

bool FitEnvironment(std::vector<std::string>* variables, size_t* dropped)
{
    *dropped = 0;
    while (!EnvironmentFits(*variables) && variables->size() > 1)
    {
        variables->pop_back();
        ++*dropped;
    }
    return EnvironmentFits(*variables);
}

} // namespace FeatherOS::Desktop::Session
