#include <catch2/catch_test_macros.hpp>

#include "user/editor/background_command.h"

#include <unistd.h>

using namespace FeatherOS::Editor;

namespace
{

uint64_t Pump(BackgroundCommand& command, uint64_t now = 0, uint64_t step = 10)
{
    for (int i = 0; i < 1000 && command.Running(); ++i)
    {
        command.Tick(now);
        now += step;
        usleep(2000);
    }
    return now;
}

} // namespace

TEST_CASE("background command: output and exit status", "[editor][background]")
{
    BackgroundCommand command;
    REQUIRE(command.Start({"sh", "-c", "echo hello; echo oops >&2; exit 3"}, "/", 0, 60000));
    CHECK(command.Running());
    Pump(command);
    CHECK(command.GetState() == BackgroundCommand::State::Done);
    CHECK(command.ExitStatus() == 3);
    CHECK(command.Output().find("hello\n") != std::string::npos);
    CHECK(command.Output().find("oops\n") != std::string::npos);
}

TEST_CASE("background command: a restart drops the earlier run", "[editor][background]")
{
    BackgroundCommand command;
    REQUIRE(command.Start({"sh", "-c", "sleep 30"}, "/", 0, 60000));
    const uint64_t first = command.Generation();
    REQUIRE(command.Start({"sh", "-c", "echo second"}, "/", 0, 60000));
    CHECK(command.Generation() == first + 1);
    Pump(command);
    CHECK(command.Output() == "second\n");
    CHECK(command.ExitStatus() == 0);
}

TEST_CASE("background command: cancel, a missing program and the timeout", "[editor][background]")
{
    BackgroundCommand command;
    REQUIRE(command.Start({"sh", "-c", "sleep 30"}, "/", 0, 60000));
    command.Cancel();
    CHECK(command.GetState() == BackgroundCommand::State::Idle);
    CHECK_FALSE(command.Tick(1));

    CHECK_FALSE(command.Start({"/no/such/program"}, "/", 0, 1000));
    CHECK(command.GetState() == BackgroundCommand::State::Failed);
    CHECK_FALSE(command.Error().empty());

    REQUIRE(command.Start({"sh", "-c", "sleep 30"}, "/", 0, 50));
    CHECK_FALSE(command.Tick(10));
    CHECK(command.Tick(100));
    CHECK(command.GetState() == BackgroundCommand::State::Failed);
    CHECK(command.Error() == "timed out");
}
