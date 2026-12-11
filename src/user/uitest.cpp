#include "user/command_line.h"
#include "user/desktop/client/access_reader.h"
#include "user/desktop/client/socket_peer.h"
#include "user/uitest/commands.h"
#include "user/uitest/guest_backend.h"
#include "user/uitest/run.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace T = FeatherOS::UITestCore;

constexpr int ConnectTimeoutMs = 2000;
constexpr int PollMs = 10;
constexpr int ExitUsage = 2;
constexpr int ExitRefused = 2;

bool LoadScript(const char* path, std::vector<T::ScriptStep>* steps)
{
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        fprintf(stderr, "uitest: cannot read %s: %s\n", path, strerror(errno));
        return false;
    }
    std::string text;
    char chunk[256];
    ssize_t got = 0;
    while (text.size() <= T::MaxScriptBytes && (got = read(descriptor, chunk, sizeof chunk)) > 0)
    {
        text.append(chunk, static_cast<size_t>(got));
    }
    const int saved = errno;
    close(descriptor);
    if (got < 0)
    {
        fprintf(stderr, "uitest: cannot read %s: %s\n", path, strerror(saved));
        return false;
    }
    std::string error;
    if (!T::ParseScript(text, steps, &error))
    {
        fprintf(stderr, "uitest: %s: %s\n", path, error.c_str());
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(T::Usage(), stdout);
        return 0;
    }
    std::vector<std::string> words;
    for (int at = 1; at < argc; ++at)
    {
        words.emplace_back(argv[at]);
    }
    std::vector<T::ScriptStep> steps;
    if (words.size() == 2 && words[0] == "--script")
    {
        if (!LoadScript(words[1].c_str(), &steps))
        {
            return ExitUsage;
        }
    }
    else
    {
        T::ScriptStep step;
        std::string error;
        if (!T::ParseCommand(words, &step.command, &error))
        {
            fprintf(stderr, "uitest: %s\n%s", error.c_str(), T::Usage());
            return ExitUsage;
        }
        steps.push_back(step);
    }

    const bool script = words.size() == 2 && words[0] == "--script";
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "uitest: cannot connect to the compositor: %s\n", strerror(errno));
        return ExitRefused;
    }
    D::WireLink link(&peer);
    link.SetWait([&peer] { peer.Wait(D::Peer::Readable, PollMs); });
    if (!link.Open("uitest"))
    {
        fprintf(stderr, "uitest: the compositor did not answer\n");
        return ExitRefused;
    }
    D::AccessReader reader(link);
    D::TesterClock clock(link);
    T::TesterTime time(clock);
    D::TesterCamera camera(link);
    D::TesterInput input(link);
    T::GuestBackend backend(reader, time, &camera, &input);
    reader.Attach();
    if (!backend.Start())
    {
        if (link.ErrorCode() == static_cast<uint32_t>(D::Wire::ErrorCode::NotPermitted))
        {
            fprintf(stderr,
                    "uitest: the compositor does not allow it: the program needs the Assistive and "
                    "Tester roles, and a test build\n");
        }
        else
        {
            fprintf(stderr, "uitest: %s\n", backend.TakeFailure().c_str());
        }
        return ExitRefused;
    }

    if (!script)
    {
        const T::Outcome outcome = T::Run(backend, steps.front().command);
        fputs(outcome.out.c_str(), stdout);
        fputs(outcome.err.c_str(), stderr);
        return outcome.code;
    }
    int worst = 0;
    for (size_t at = 0; at < steps.size(); ++at)
    {
        printf("uitest: [%zu] %s\n", at + 1, steps[at].line.c_str());
        fflush(stdout);
        const T::Outcome outcome = T::Run(backend, steps[at].command);
        fputs(outcome.out.c_str(), stdout);
        fputs(outcome.err.c_str(), stdout);
        printf("uitest: [%zu] exit %d\n", at + 1, outcome.code);
        fflush(stdout);
        worst = std::max(worst, outcome.code);
    }
    return worst;
}
