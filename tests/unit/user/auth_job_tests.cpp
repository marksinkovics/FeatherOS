#include <catch2/catch_test_macros.hpp>

#include "user/auth/held_file.h"
#include "user/auth/job.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace
{

using namespace FeatherOS::User::Auth;

bool Blocked(int signal)
{
    sigset_t mask;
    sigprocmask(SIG_BLOCK, nullptr, &mask);
    return sigismember(&mask, signal) == 1;
}

struct Reply
{
    pid_t result;
    int error;
    int status;
};

std::vector<Reply> replies;
std::string calls_made;
int options_seen = 0;

const JobCalls Fake = {
    [](pid_t, int* status, int options) -> pid_t
    {
        const Reply reply = replies.at(0);
        replies.erase(replies.begin());
        options_seen = options;
        calls_made += "wait ";
        errno = reply.error;
        *status = reply.status;
        return reply.result;
    },
    [] { calls_made += "stop "; },
    [](pid_t child) { calls_made += "resume " + std::to_string(child) + " "; },
};

} // namespace

TEST_CASE("a held account file blocks the terminal's stop signals", "[auth][job]")
{
    char path[] = "/tmp/featheros-held-XXXXXX";
    const int made = mkstemp(path);
    REQUIRE(made >= 0);
    close(made);
    REQUIRE_FALSE(Blocked(SIGTSTP));
    {
        const HeldFile held(path, O_RDWR, 0);
        REQUIRE(held.Descriptor() >= 0);
        CHECK(Blocked(SIGTSTP));
        CHECK(Blocked(SIGTTIN));
        CHECK(Blocked(SIGTTOU));
        CHECK_FALSE(Blocked(SIGINT));
        uint32_t wrong = 7;
        CHECK(CountGuess(held.Descriptor(), &wrong));
        CHECK(wrong == 0);
    }
    CHECK_FALSE(Blocked(SIGTSTP));
    CHECK_FALSE(Blocked(SIGTTIN));
    CHECK_FALSE(Blocked(SIGTTOU));
    {
        const HeldFile again(path, O_RDWR, 0);
        uint32_t wrong = 0;
        CHECK(CountGuess(again.Descriptor(), &wrong));
        CHECK(wrong == 1);
    }
    unlink(path);
}

TEST_CASE("a count rewritten shorter leaves nothing of the longer one", "[auth][job]")
{
    char path[] = "/tmp/featheros-count-XXXXXX";
    const int made = mkstemp(path);
    REQUIRE(made >= 0);
    REQUIRE(WriteCount(made, 12345));
    REQUIRE(WriteCount(made, 3));
    char text[32] = {};
    const ssize_t length = pread(made, text, sizeof(text), 0);
    close(made);
    unlink(path);
    CHECK(length == 11);
    CHECK(std::string(text, static_cast<size_t>(length)) == "0000000003\n");
}

TEST_CASE("waiting for a command follows its stops", "[auth][job]")
{
    const int stopped = (SIGTSTP << 8) | 0x7F;
    replies = {{-1, EINTR, 0}, {42, 0, stopped}, {42, 0, 3 << 8}};
    calls_made.clear();
    int status = 0;
    REQUIRE(WaitForCommand(42, Fake, &status));
    CHECK(options_seen == WUNTRACED);
    CHECK(calls_made == "wait wait stop resume 42 wait ");
    CHECK(WEXITSTATUS(status) == 3);
    CHECK(EndAs(status) == 3);

    replies = {{-1, ECHILD, 0}};
    CHECK_FALSE(WaitForCommand(42, Fake, &status));
}

TEST_CASE("the job's signals are caught, never ignored", "[auth][job]")
{
    const int caught[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU};
    struct sigaction before[5];
    for (int index = 0; index < 5; ++index)
    {
        sigaction(caught[index], nullptr, &before[index]);
    }
    CatchJobSignals();
    for (int index = 0; index < 5; ++index)
    {
        struct sigaction now;
        sigaction(caught[index], nullptr, &now);
        sigaction(caught[index], &before[index], nullptr);
        INFO(caught[index]);
        CHECK(now.sa_handler != SIG_IGN);
        CHECK(now.sa_handler != SIG_DFL);
    }
}
