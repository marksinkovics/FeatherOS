#include <catch2/catch_test_macros.hpp>

#include "user/editor/debug_session.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

using namespace FeatherOS::Editor;

namespace
{

// A program that runs from event to event; with `hold` set a resume blocks until Release or
// Interrupt, like a program that never stops by itself.
class FakeBackend : public DebugBackend
{
public:
    bool Launch(std::string* error) override
    {
        if (fail_launch)
        {
            *error = "no such program";
            return false;
        }
        return true;
    }
    bool SetBreakpoint(const std::string& file, size_t line, std::string* error) override
    {
        std::lock_guard<std::mutex> guard(lock);
        if (line == 999)
        {
            *error = "No line 999";
            return false;
        }
        set.push_back(file + ":" + std::to_string(line));
        return true;
    }
    void ClearBreakpoint(const std::string& file, size_t line) override
    {
        std::lock_guard<std::mutex> guard(lock);
        cleared.push_back(file + ":" + std::to_string(line));
    }
    DebugEvent Run() override { return Next(); }
    DebugEvent Continue() override { return Next(); }
    DebugEvent StepOver() override
    {
        ++line;
        return {DebugStop::Step, 0};
    }
    DebugEvent StepInto() override
    {
        line = 40;
        depth = 2;
        return {DebugStop::Step, 0};
    }
    DebugEvent Finish() override
    {
        depth = 1;
        line = 12;
        return {DebugStop::Step, 0};
    }
    DebugEvent RunTo(const std::string&, size_t at, std::string* error) override
    {
        if (at == 999)
        {
            *error = "No code at 999";
            return {DebugStop::Step, 0};
        }
        line = at;
        return {DebugStop::Step, 0};
    }
    std::vector<DebugFrame> Frames() override
    {
        std::vector<DebugFrame> frames;
        frames.push_back({"inner", "/p/a.cpp", line, 0x100});
        for (size_t level = 1; level < depth; ++level)
        {
            frames.push_back({"main", "/p/a.cpp", 12, 0x200});
        }
        return frames;
    }
    std::vector<DebugVariable> Variables(size_t frame) override
    {
        return {{frame == 0 ? "x" : "outer", "int", std::to_string(line), false}};
    }
    std::vector<DebugRegister> Registers() override { return {{"rip", 0x100}}; }
    DebugValue Evaluate(size_t frame, const std::string& expression) override
    {
        frames_evaluated.push_back(frame);
        if (expression == "bad")
        {
            return {expression, expression, "", "<No symbol>", false, false};
        }
        const std::string value = expression == "x" ? std::to_string(line) : "7";
        return {expression, expression, "int", value, true, expression == "obj"};
    }
    std::vector<DebugValue> Children(size_t, const std::string& expression, size_t first,
                                     size_t limit, size_t* total) override
    {
        *total = expression == "obj" ? 5 : 0;
        std::vector<DebugValue> rows;
        for (size_t index = first; index < std::min(*total, first + limit); ++index)
        {
            rows.push_back({"m" + std::to_string(index), expression + ".m" + std::to_string(index),
                            "int", std::to_string(index), true, false});
        }
        return rows;
    }
    bool Definition(size_t, const std::string& name, std::string* file, size_t* at) override
    {
        if (name != "helper")
        {
            return false;
        }
        *file = "/p/b.cpp";
        *at = 21;
        return true;
    }
    void Kill() override
    {
        std::lock_guard<std::mutex> guard(lock);
        ++kills;
    }
    void Interrupt() override
    {
        std::lock_guard<std::mutex> guard(lock);
        interrupted = true;
        wake.notify_all();
    }
    bool WriteInput(const std::string& text) override
    {
        std::lock_guard<std::mutex> guard(lock);
        input += text;
        return true;
    }
    std::string TakeOutput() override
    {
        std::lock_guard<std::mutex> guard(lock);
        std::string text = std::move(output);
        output.clear();
        return text;
    }
    std::string TakeMessages() override { return {}; }

    void Release()
    {
        std::lock_guard<std::mutex> guard(lock);
        released = true;
        wake.notify_all();
    }

    DebugEvent Next()
    {
        std::unique_lock<std::mutex> guard(lock);
        if (hold)
        {
            wake.wait(guard, [this] { return released || interrupted; });
            released = false;
            if (interrupted)
            {
                return {DebugStop::Signaled, 9};
            }
        }
        if (events.empty())
        {
            return {DebugStop::Exited, 0};
        }
        const DebugEvent event = events.front();
        events.pop_front();
        line = next_lines.empty() ? line : next_lines.front();
        if (!next_lines.empty())
        {
            next_lines.pop_front();
        }
        return event;
    }

    std::mutex lock;
    std::condition_variable wake;
    std::deque<DebugEvent> events;
    std::deque<size_t> next_lines;
    std::vector<std::string> set;
    std::vector<std::string> cleared;
    std::vector<size_t> frames_evaluated;
    std::string input;
    std::string output;
    size_t line = 5;
    size_t depth = 1;
    int kills = 0;
    bool hold = false;
    bool released = false;
    bool interrupted = false;
    bool fail_launch = false;
};

struct Fixture
{
    Fixture() : session([this] { return Make(); }) {}

    std::unique_ptr<DebugBackend> Make()
    {
        auto backend = std::make_unique<FakeBackend>();
        backend->events = script;
        backend->next_lines = lines;
        backend->hold = hold;
        backend->fail_launch = fail;
        current = backend.get();
        return backend;
    }

    template <typename Predicate> bool Wait(Predicate done)
    {
        for (int attempt = 0; attempt < 5000; ++attempt)
        {
            session.Tick();
            if (done())
            {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    bool Settle(DebugSession::State state)
    {
        return Wait([&] { return session.GetState() == state; });
    }

    std::deque<DebugEvent> script = {{DebugStop::Breakpoint, 0}, {DebugStop::Exited, 3}};
    std::deque<size_t> lines = {5, 5};
    bool hold = false;
    bool fail = false;
    FakeBackend* current = nullptr;
    DebugSession session;
};

} // namespace

TEST_CASE("a debug session stops at a breakpoint and shows the stop", "[debug-session]")
{
    Fixture f;
    f.session.SetBreakpoints({{"/p/a.cpp", 4}});
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.current->set == std::vector<std::string>{"/p/a.cpp:5"});
    CHECK(f.session.Summary() == "Stopped at breakpoint");
    CHECK(f.session.Frames().size() == 1);
    CHECK(f.session.CurrentFile() == "/p/a.cpp");
    CHECK(f.session.CurrentLine() == 4);
    REQUIRE(f.session.Variables().size() == 1);
    CHECK(f.session.Variables()[0].name == "x");
    CHECK(f.session.Registers()[0].name == "rip");
}

TEST_CASE("stepping moves the line and a continue ends with the exit status", "[debug-session]")
{
    Fixture f;
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.session.StepOver());
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.session.CurrentLine() == 5);
    REQUIRE(f.session.StepOver());
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.session.CurrentLine() == 6);
    REQUIRE(f.session.StepInto());
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.session.Frames().size() == 2);
    CHECK(f.session.CurrentLine() == 39);
    REQUIRE(f.session.Finish());
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.session.Frames().size() == 1);
    f.current->Release();
    f.current->output = "hello\n";
    REQUIRE(f.session.Continue());
    REQUIRE(f.Settle(DebugSession::State::Ended));
    CHECK(f.session.Exited());
    CHECK(f.session.ExitStatus() == 3);
    CHECK(f.session.Summary() == "Exited with status 3");
    CHECK(f.Wait([&] { return f.session.Output().find("hello") != std::string::npos; }));
    CHECK_FALSE(f.session.Continue());
}

TEST_CASE("commands are refused while the program runs", "[debug-session]")
{
    Fixture f;
    f.hold = true;
    f.script = {{DebugStop::Breakpoint, 0}};
    std::string error;
    REQUIRE(f.session.Start(&error));
    CHECK(f.session.GetState() == DebugSession::State::Running);
    CHECK_FALSE(f.session.Continue());
    CHECK_FALSE(f.session.StepOver());
    CHECK_FALSE(f.session.Start(&error));
    f.current->Release();
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
}

TEST_CASE("a breakpoint toggled while the program runs lands at its next stop", "[debug-session]")
{
    Fixture f;
    f.hold = true;
    f.script = {{DebugStop::Breakpoint, 0}, {DebugStop::Breakpoint, 0}};
    f.lines = {5, 9};
    std::string error;
    f.session.SetBreakpoints({{"/p/a.cpp", 4}});
    REQUIRE(f.session.Start(&error));
    f.session.SetBreakpoints({{"/p/a.cpp", 8}});
    f.current->Release();
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.Wait(
        [&]
        {
            std::lock_guard<std::mutex> guard(f.current->lock);
            return f.current->cleared.size() == 1 && f.current->set.size() == 2;
        }));
    CHECK(f.current->cleared[0] == "/p/a.cpp:5");
    CHECK(f.current->set[1] == "/p/a.cpp:9");
    f.session.SetBreakpoints({});
    REQUIRE(f.Wait(
        [&]
        {
            std::lock_guard<std::mutex> guard(f.current->lock);
            return f.current->cleared.size() == 2;
        }));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
}

TEST_CASE("stop ends a program that never stops by itself", "[debug-session]")
{
    Fixture f;
    f.hold = true;
    std::string error;
    REQUIRE(f.session.Start(&error));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
    CHECK(f.session.Summary() == "Stopped");
    CHECK_FALSE(f.session.Exited());
    CHECK_FALSE(f.session.Active());
}

TEST_CASE("stop while stopped kills the program", "[debug-session]")
{
    Fixture f;
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
    CHECK(f.current->kills == 1);
}

TEST_CASE("restart runs again with the breakpoints kept", "[debug-session]")
{
    Fixture f;
    f.session.SetBreakpoints({{"/p/a.cpp", 4}});
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    FakeBackend* first = f.current;
    REQUIRE(f.session.Restart(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.current != first);
    CHECK(f.current->set == std::vector<std::string>{"/p/a.cpp:5"});
    CHECK(f.session.Breakpoints().size() == 1);
}

TEST_CASE("selecting a frame shows its variables and line", "[debug-session]")
{
    Fixture f;
    f.script = {{DebugStop::Step, 0}};
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.session.StepInto());
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.session.Frames().size() == 2);
    f.session.SelectFrame(1);
    REQUIRE(f.Wait([&] { return f.session.SelectedFrame() == 1; }));
    CHECK(f.session.Variables()[0].name == "outer");
    CHECK(f.session.CurrentLine() == 11);
}

TEST_CASE("a breakpoint without code and a failed launch are reported", "[debug-session]")
{
    {
        Fixture f;
        f.session.SetBreakpoints({{"/p/a.cpp", 998}});
        std::string error;
        REQUIRE(f.session.Start(&error));
        REQUIRE(f.Settle(DebugSession::State::Stopped));
        CHECK(f.session.Output().find("not set") != std::string::npos);
        CHECK(f.session.Output().find("0 of 1 breakpoints set") != std::string::npos);
        CHECK(f.session.Problem().find("breakpoint a.cpp:999 not set") == 0);
        REQUIRE(f.session.Unverified().size() == 1);
        CHECK(f.session.Unverified()[0].line == 998);
        f.session.SetBreakpoints({{"/p/a.cpp", 4}});
        REQUIRE(f.Wait([&] { return f.session.Unverified().empty(); }));
        f.session.SetBreakpoints({});
        REQUIRE(f.Wait(
            [&]
            {
                std::lock_guard<std::mutex> guard(f.current->lock);
                return f.current->cleared.size() == 2;
            }));
    }
    Fixture g;
    g.fail = true;
    std::string error;
    REQUIRE(g.session.Start(&error));
    REQUIRE(g.Settle(DebugSession::State::Ended));
    CHECK(g.session.Output().find("no such program") != std::string::npos);
    CHECK(g.session.Problem() == "cannot start the program: no such program");
    CHECK_FALSE(g.session.Exited());
}

TEST_CASE("run to cursor and input", "[debug-session]")
{
    Fixture f;
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.session.SendInput("42\n"));
    CHECK(f.current->input == "42\n");
    REQUIRE(f.session.RunToCursor("/p/a.cpp", 19));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.session.CurrentLine() == 19);
}

TEST_CASE("watches are evaluated at each stop and survive a restart", "[debug-session]")
{
    Fixture f;
    f.script = {{DebugStop::Breakpoint, 0}, {DebugStop::Step, 0}};
    f.lines = {5, 6};
    f.session.SetWatches({"x", "bad"});
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    const uint64_t first_stop = f.session.StopSerial();
    REQUIRE(f.session.WatchValues().size() == 2);
    CHECK(f.session.WatchValues()[0].expression == "x");
    CHECK(f.session.WatchValues()[0].value == "5");
    CHECK_FALSE(f.session.WatchValues()[1].ok);
    REQUIRE(f.session.Continue());
    REQUIRE(f.Wait([&] { return f.session.GetState() == DebugSession::State::Stopped &&
                                f.session.StopSerial() != first_stop; }));
    CHECK(f.session.WatchValues()[0].value == "6");
    CHECK(f.session.WatchExpressions().size() == 2);
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
}

TEST_CASE("a watch added or removed while stopped is evaluated at once", "[debug-session]")
{
    Fixture f;
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    CHECK(f.session.WatchValues().empty());
    CHECK(f.session.AddWatch("x"));
    CHECK_FALSE(f.session.AddWatch("x"));
    CHECK_FALSE(f.session.AddWatch(""));
    REQUIRE(f.Wait([&] { return f.session.WatchValues().size() == 1; }));
    CHECK(f.session.WatchValues()[0].value == "5");
    f.session.RemoveWatch(0);
    REQUIRE(f.Wait([&] { return f.session.WatchValues().empty(); }));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
}

TEST_CASE("watches follow the selected frame", "[debug-session]")
{
    Fixture f;
    f.script = {{DebugStop::Step, 0}, {DebugStop::Exited, 0}};
    f.session.SetWatches({"x"});
    std::string error;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.session.StepInto());
    REQUIRE(f.Wait([&] { return f.session.GetState() == DebugSession::State::Stopped &&
                                f.session.Frames().size() == 2; }));
    f.session.SelectFrame(1);
    REQUIRE(f.Wait([&] { return f.session.SelectedFrame() == 1; }));
    std::lock_guard<std::mutex> guard(f.current->lock);
    CHECK(f.current->frames_evaluated.back() == 1);
}

TEST_CASE("the editor thread inspects, expands and finds definitions while stopped", "[debug-session]")
{
    Fixture f;
    std::string error;
    DebugValue value;
    std::vector<DebugValue> rows;
    size_t total = 0;
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.session.Inspect("x", &value));
    CHECK(value.value == "5");
    REQUIRE(f.session.Children("obj", 2, 2, &rows, &total));
    CHECK(total == 5);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].expression == "obj.m2");
    std::string file;
    size_t line = 0;
    CHECK(f.session.Definition("helper", &file, &line));
    CHECK(file == "/p/b.cpp");
    CHECK(line == 20);
    CHECK_FALSE(f.session.Definition("nothing", &file, &line));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
    CHECK_FALSE(f.session.Inspect("x", &value));
    CHECK_FALSE(f.session.Children("obj", 0, 2, &rows, &total));
    CHECK(f.session.Definition("helper", &file, &line));
}

TEST_CASE("nothing is inspected while the program runs", "[debug-session]")
{
    Fixture f;
    f.hold = true;
    std::string error;
    DebugValue value;
    REQUIRE(f.session.Start(&error));
    CHECK_FALSE(f.session.Inspect("x", &value));
    std::string file;
    size_t line = 0;
    CHECK_FALSE(f.session.Definition("helper", &file, &line));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
}

TEST_CASE("breakpoint changes made while running are pending until the next stop", "[debug-session]")
{
    Fixture f;
    f.hold = true;
    f.script = {{DebugStop::Breakpoint, 0}};
    f.lines = {5};
    std::string error;
    f.session.SetBreakpoints({{"/p/a.cpp", 4}});
    CHECK(f.session.Pending().empty());
    REQUIRE(f.session.Start(&error));
    REQUIRE(f.Wait([&] { return f.session.Pending().empty(); }));
    f.session.SetBreakpoints({{"/p/a.cpp", 8}});
    const std::vector<DebugLocation> pending = f.session.Pending();
    REQUIRE(pending.size() == 2);
    CHECK(pending[0] == DebugLocation{"/p/a.cpp", 8});
    CHECK(pending[1] == DebugLocation{"/p/a.cpp", 4});
    f.session.SetBreakpoints({{"/p/a.cpp", 4}});
    CHECK(f.session.Pending().empty());
    f.session.SetBreakpoints({{"/p/a.cpp", 8}});
    f.current->Release();
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.Wait([&] { return f.session.Pending().empty(); }));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
    CHECK(f.session.Pending().empty());
}

TEST_CASE("a breakpoint toggled on then off while running leaves no marker", "[debug-session]")
{
    Fixture f;
    f.hold = true;
    f.script = {{DebugStop::Breakpoint, 0}};
    std::string error;
    REQUIRE(f.session.Start(&error));
    f.session.SetBreakpoints({{"/p/a.cpp", 8}});
    f.session.SetBreakpoints({});
    CHECK(f.session.Pending().empty());
    f.current->Release();
    REQUIRE(f.Settle(DebugSession::State::Stopped));
    REQUIRE(f.Wait([&] { return f.session.Pending().empty(); }));
    f.session.Stop();
    REQUIRE(f.Settle(DebugSession::State::Ended));
}
