#include "user/command_line.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_client.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

using namespace FeatherOS::Desktop::Session;

namespace
{

constexpr char Usage[] = "usage: launch [--new] [--note TEXT] <app id>\n"
                         "       launch --end logout|restart|shutdown\n";
constexpr char Help[] =
    "usage: launch [--new] [--note TEXT] <app id>\n"
    "       launch --end logout|restart|shutdown\n"
    "Asks `desktop` (the abstract name feather-session, or FEATHER_SESSION) to start the\n"
    "app of /system/apps with that ID, as a program asking and not as the user: its\n"
    "window does not take the focus. An app that runs already is not started again unless\n"
    "--new is given, but for one that runs only once. --note hands the new app a note of\n"
    "255 bytes at most (a command, a folder, a pane): only a process with the Shell role\n"
    "may, so from any other process the answer is refused (5).\n"
    "Prints the answer and the process;\n"
    "the exit status is 0 for started and else the answer's number (1 unknown app,\n"
    "2 already running, 3 too many programs, 4 cannot start, 5 refused, 6 needs the\n"
    "screen), 7 when the answer did not come or 64 for a mistake in the\n"
    "arguments. --end asks for the end of the session,\n"
    "which only the shell may do.";
constexpr int NoAnswer = 7;
// Not an answer's number, which are 0 to 6.
constexpr int UsageError = 64;

int Report(const char* what, AskError error, const Answer& answer)
{
    if (error == AskError::NoConnection)
    {
        fprintf(stderr, "launch: cannot connect to the session: %s\n", strerror(errno));
        return NoAnswer;
    }
    if (error != AskError::None)
    {
        fprintf(stderr, "launch: no answer from the session%s\n",
                error == AskError::TimedOut ? " in time" : "");
        return NoAnswer;
    }
    if (answer.process != 0)
    {
        printf("launch: %s: %s %llu\n", what, LaunchStatusText(answer.status),
               static_cast<unsigned long long>(answer.process));
    }
    else
    {
        printf("launch: %s: %s\n", what, LaunchStatusText(answer.status));
    }
    return static_cast<int>(answer.status);
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    Answer answer;
    if (argc == 3 && strcmp(argv[1], "--end") == 0)
    {
        uint32_t kind = 0;
        kind = strcmp(argv[2], "logout") == 0 ? EndLogOut : kind;
        kind = strcmp(argv[2], "restart") == 0 ? EndRestart : kind;
        kind = strcmp(argv[2], "shutdown") == 0 ? EndShutDown : kind;
        if (kind == 0)
        {
            fputs(Usage, stderr);
            return UsageError;
        }
        return Report(argv[2], AskEndSession(kind, &answer), answer);
    }
    bool new_instance = false;
    LaunchWith with;
    const char* id = nullptr;
    for (int at = 1; at < argc; ++at)
    {
        if (strcmp(argv[at], "--new") == 0 && !new_instance)
        {
            new_instance = true;
        }
        else if (strcmp(argv[at], "--note") == 0 && !with.has_note && at + 1 < argc)
        {
            with.has_note = true;
            with.note = argv[++at];
        }
        else if (argv[at][0] != '-' && id == nullptr)
        {
            id = argv[at];
        }
        else
        {
            fputs(Usage, stderr);
            return UsageError;
        }
    }
    if (id == nullptr || with.note.size() > MaxNoteBytes)
    {
        fputs(Usage, stderr);
        return UsageError;
    }
    if (!ValidAppId(id) || strlen(id) >= SessionAppIdLength)
    {
        fprintf(stderr, "launch: %s is not an app ID\n", id);
        return UsageError;
    }
    return Report(id,
                  with.has_note ? AskLaunchWith(id, new_instance, with, &answer)
                                : AskLaunch(id, new_instance, &answer),
                  answer);
}
