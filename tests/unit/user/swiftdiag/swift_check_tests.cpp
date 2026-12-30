#include <catch2/catch_test_macros.hpp>

#include "user/swiftdiag/swift_check.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace FeatherOS::SwiftDiag;

namespace
{

struct FakeState
{
    int started = 0;
    int killed = 0;
    std::vector<std::vector<std::string>> argv;
    std::vector<std::string> chunks;
    int polls = 0;
    int finishAfter = 2;
    int status = 1;
    bool failStart = false;
};

class FakeProcess : public CheckProcess
{
public:
    explicit FakeProcess(FakeState* state) : m_state(state) {}
    bool Start(const std::vector<std::string>& argv, const std::string&,
               std::string* error) override
    {
        if (m_state->failStart)
        {
            *error = "no such program";
            return false;
        }
        m_state->started++;
        m_state->argv.push_back(argv);
        return true;
    }
    bool Poll(std::string* output) override
    {
        m_polls++;
        if (!m_state->chunks.empty())
        {
            output->append(m_state->chunks.front());
            m_state->chunks.erase(m_state->chunks.begin());
        }
        return m_polls < m_state->finishAfter;
    }
    int ExitStatus() const override
    {
        return m_state->status;
    }
    void Kill() override
    {
        m_state->killed++;
    }

private:
    FakeState* m_state;
    int m_polls = 0;
};

SwiftChecker Make(FakeState* state)
{
    return SwiftChecker([state] { return std::unique_ptr<CheckProcess>(new FakeProcess(state)); },
                        500);
}

SwiftCheckPlan Plan()
{
    SwiftCheckPlan plan;
    plan.argv = {"swift-frontend", "-typecheck", "a.swift"};
    plan.directory = "/p";
    return plan;
}

} // namespace

TEST_CASE("swift check: the debounce waits for a quiet period", "[swiftdiag]")
{
    FakeState state;
    SwiftChecker checker = Make(&state);
    checker.Request(Plan(), 1000);
    CHECK(checker.Busy());
    CHECK(!checker.Tick(1200));
    CHECK(state.started == 0);
    checker.Request(Plan(), 1300);
    CHECK(!checker.Tick(1600));
    CHECK(state.started == 0);
    CHECK(!checker.Tick(1800));
    CHECK(state.started == 1);
    CHECK(checker.Running());
}

TEST_CASE("swift check: a new request while running kills and restarts", "[swiftdiag]")
{
    FakeState state;
    state.finishAfter = 100;
    SwiftChecker checker = Make(&state);
    checker.Request(Plan(), 0);
    checker.Tick(500);
    REQUIRE(checker.Running());
    checker.Request(Plan(), 600);
    CHECK(state.killed == 1);
    CHECK(!checker.Running());
    checker.Tick(1100);
    CHECK(state.started == 2);
    SwiftCheckResult result;
    CHECK(!checker.TakeResult(&result));
}

TEST_CASE("swift check: a finished check delivers parsed diagnostics", "[swiftdiag]")
{
    FakeState state;
    state.chunks = {"a.swift:2:5: error: cannot find 'x' in scope\nlet y = x\n        ^\n"};
    SwiftChecker checker = Make(&state);
    checker.Request(Plan(), 0);
    CHECK(!checker.Tick(500));
    CHECK(checker.Tick(700));
    SwiftCheckResult result;
    REQUIRE(checker.TakeResult(&result));
    CHECK(result.exitStatus == 1);
    CHECK(result.elapsedMs == 200);
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics[0].line == 2);
    CHECK(result.generation == 1);
    CHECK(!checker.Busy());
    CHECK(!checker.TakeResult(&result));
}

TEST_CASE("swift check: cancel drops a waiting or running check", "[swiftdiag]")
{
    FakeState state;
    state.finishAfter = 100;
    SwiftChecker checker = Make(&state);
    checker.Request(Plan(), 0);
    checker.Cancel();
    CHECK(!checker.Busy());
    CHECK(!checker.Tick(1000));
    CHECK(state.started == 0);
    checker.Request(Plan(), 1000);
    checker.Tick(1500);
    checker.Cancel();
    CHECK(state.killed == 1);
    CHECK(!checker.Tick(2000));
}

TEST_CASE("swift check: a start failure and an empty plan report an error", "[swiftdiag]")
{
    FakeState state;
    state.failStart = true;
    SwiftChecker checker = Make(&state);
    checker.Request(Plan(), 0);
    CHECK(checker.Tick(500));
    SwiftCheckResult result;
    REQUIRE(checker.TakeResult(&result));
    CHECK(result.error == "no such program");

    SwiftCheckPlan none;
    none.note = "no Swift sources";
    checker.Request(none, 1000);
    CHECK(checker.Tick(1500));
    REQUIRE(checker.TakeResult(&result));
    CHECK(result.error == "no Swift sources");
}

TEST_CASE("swift check: output is capped", "[swiftdiag]")
{
    FakeState state;
    state.finishAfter = 3;
    state.chunks = {std::string(SwiftChecker::MaximumOutput, 'x'), "tail"};
    SwiftChecker checker = Make(&state);
    checker.Request(Plan(), 0);
    checker.Tick(500);
    checker.Tick(600);
    CHECK(checker.Tick(700));
    SwiftCheckResult result;
    REQUIRE(checker.TakeResult(&result));
    CHECK(result.output.size() == SwiftChecker::MaximumOutput);
}

TEST_CASE("swift check: response file words", "[swiftdiag]")
{
    CHECK(SplitResponseFile("-a  \"b c\" 'd e' f\\ g\n-h") ==
          std::vector<std::string>{"-a", "b c", "d e", "f g", "-h"});
}

TEST_CASE("swift check: a compile response file becomes a type check", "[swiftdiag]")
{
    const std::string rsp =
        "-frontend -c main.swift -o build/hello.o -target x86_64-unknown-none-elf\n"
        "-resource-dir /opt/lib/swift -wmo -runtime-compatibility-version none\n"
        "-disable-stack-protector -module-name hello -Onone -g\n"
        "-I /opt/swift -Xcc -I/opt/include -module-cache-path /opt/work/.swift-module-cache\n";
    const SwiftCheckPlan plan = PlanFromResponseFile(rsp, "/opt/work/hello-ui-swift");
    REQUIRE(!plan.argv.empty());
    CHECK(plan.argv[0] == "swift-frontend");
    CHECK(plan.argv[1] == "-frontend");
    CHECK(plan.argv[2] == "-typecheck");
    CHECK(plan.directory == "/opt/work/hello-ui-swift");
    const auto has = [&](const char* word)
    { return std::find(plan.argv.begin(), plan.argv.end(), word) != plan.argv.end(); };
    CHECK(!has("-c"));
    CHECK(!has("-o"));
    CHECK(!has("build/hello.o"));
    CHECK(!has("-g"));
    CHECK(!has("-Onone"));
    CHECK(has("main.swift"));
    CHECK(has("-wmo"));
    CHECK(has("-I/opt/include"));
    CHECK(plan.argv.back() == "-diagnostic-style=llvm");
    CHECK(PlanFromResponseFile("  \n", "/x").argv.empty());
}

TEST_CASE("swift check: sources become the swiftc flag set", "[swiftdiag]")
{
    SwiftSourcesOptions options;
    options.triple = "x86_64-unknown-none-elf";
    options.moduleName = "hello";
    options.includes = {"/opt/extra"};
    options.clangArguments = {"-DX=1"};
    const SwiftCheckPlan plan = PlanFromSources({"main.swift", "Util.swift"}, options, "/p");
    REQUIRE(plan.argv.size() > 10);
    CHECK(plan.argv[2] == "-typecheck");
    CHECK(plan.argv[3] == "main.swift");
    CHECK(plan.argv[4] == "Util.swift");
    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "/opt/lib/swift/full") != plan.argv.end());
    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "-DX=1") != plan.argv.end());
    CHECK(PlanFromSources({}, options, "/p").argv.empty());
}
