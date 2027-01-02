#include <catch2/catch_test_macros.hpp>

#include "user/editor/build_session.h"
#include "user/editor/process_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <string>

using namespace FeatherOS::Editor;

namespace
{

bool Exists(const std::string& path)
{
    struct stat status;
    return stat(path.c_str(), &status) == 0;
}

bool Read(const std::string& path, std::string* text)
{
    std::ifstream in(path);
    if (!in)
    {
        return false;
    }
    text->assign(std::istreambuf_iterator<char>(in), {});
    return true;
}

std::string TempFolder()
{
    char name[] = "/tmp/featheros-build-XXXXXX";
    REQUIRE(mkdtemp(name) != nullptr);
    return name;
}

void Write(const std::string& path, const std::string& text)
{
    std::ofstream(path) << text;
}

bool HasMake()
{
    return system("make --version > /dev/null 2>&1") == 0;
}

uint64_t Pump(BuildSession& session)
{
    uint64_t now = 0;
    for (int i = 0; i < 2000 && session.Active(); ++i)
    {
        session.Tick(now);
        now += 10;
        usleep(5000);
    }
    return now;
}

} // namespace

TEST_CASE("process run: output of both streams and the exit status", "[editor][build]")
{
    ProcessRun run;
    std::string error;
    REQUIRE(run.Start({"sh", "-c", "echo out; echo err >&2; exit 3"}, "/", {}, &error));
    std::string text;
    for (int i = 0; i < 2000 && run.Poll(&text); ++i)
    {
        usleep(5000);
    }
    CHECK(text.find("out\n") != std::string::npos);
    CHECK(text.find("err\n") != std::string::npos);
    CHECK(run.ExitStatus() == 3);
    CHECK_FALSE(run.Running());
}

TEST_CASE("process run: kill ends a child and a missing program fails", "[editor][build]")
{
    ProcessRun run;
    std::string error;
    REQUIRE(run.Start({"sh", "-c", "sleep 30"}, "/", {}, &error));
    CHECK(run.Running());
    run.Kill();
    std::string text;
    for (int i = 0; i < 2000 && run.Poll(&text); ++i)
    {
        usleep(5000);
    }
    CHECK(run.ExitStatus() == -1);
    ProcessRun missing;
    CHECK_FALSE(missing.Start({"no-such-program-here"}, "/", {}, &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("process run: the child starts in the directory", "[editor][build]")
{
    const std::string folder = TempFolder();
    ProcessRun run;
    std::string error;
    REQUIRE(run.Start({"pwd"}, folder, {}, &error));
    std::string text;
    for (int i = 0; i < 2000 && run.Poll(&text); ++i)
    {
        usleep(5000);
    }
    CHECK(text.find("featheros-build-") != std::string::npos);
    rmdir(folder.c_str());
}

TEST_CASE("build session: nothing to build", "[editor][build]")
{
    const std::string folder = TempFolder();
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    CHECK_FALSE(session.Start(false, 0));
    CHECK(session.GetState() == BuildSession::State::Failed);
    CHECK(session.Output() == "nothing to build in " + folder + "\n");
    rmdir(folder.c_str());
}

TEST_CASE("build session: a failing build gathers diagnostics", "[editor][build]")
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    const std::string folder = TempFolder();
    Write(folder + "/Makefile",
          "all:\n\t@echo 'main.c:5:12: error: expected something'\n"
          "\t@echo 'main.c:2:1: warning: careful'\n\t@exit 1\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    REQUIRE(session.Start(false, 0));
    CHECK(session.GetState() == BuildSession::State::Building);
    const uint64_t end = Pump(session);
    CHECK(session.GetState() == BuildSession::State::Failed);
    CHECK(session.Errors() == 1);
    CHECK(session.Warnings() == 1);
    REQUIRE(session.Diagnostics().size() == 2);
    CHECK(session.Diagnostics()[0].file == folder + "/main.c");
    CHECK(session.Diagnostics()[0].line == 5);
    CHECK(session.Diagnostics()[0].column == 12);
    CHECK(session.Output().find("Build failed") != std::string::npos);
    size_t error_line = SIZE_MAX;
    for (size_t line = 0; line < session.LineCount(); ++line)
    {
        if (session.KindOf(line) == LineKind::Error)
        {
            error_line = line;
        }
    }
    REQUIRE(error_line != SIZE_MAX);
    CHECK(session.DiagnosticOf(error_line) == 0);
    CHECK(session.ElapsedMs(end) <= end);
    unlink((folder + "/Makefile").c_str());
    rmdir(folder.c_str());
}

TEST_CASE("build session: run after a build, and no run target", "[editor][build]")
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    const std::string folder = TempFolder();
    Write(folder + "/Makefile", "all:\n\t@echo built\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    REQUIRE(session.Start(true, 0));
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Failed);
    CHECK(session.Output().find("no run target: create .code/run") != std::string::npos);

    mkdir((folder + "/.code").c_str(), 0755);
    Write(folder + "/.code/run", "echo ran-it\n");
    REQUIRE(session.Start(true, 0));
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Succeeded);
    CHECK(session.Output().find("ran-it\n") != std::string::npos);
    CHECK(session.Output().find("Program exited 0") != std::string::npos);
    unlink((folder + "/.code/run").c_str());
    rmdir((folder + "/.code").c_str());
    unlink((folder + "/Makefile").c_str());
    rmdir(folder.c_str());
}

TEST_CASE("build session: a run target killed by a signal is reported", "[editor][build]")
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    const std::string folder = TempFolder();
    Write(folder + "/Makefile", "all:\n\t@echo built\n");
    mkdir((folder + "/.code").c_str(), 0755);
    Write(folder + "/crash.sh", "#!/bin/sh\nkill -SEGV $$\n");
    chmod((folder + "/crash.sh").c_str(), 0755);
    Write(folder + "/.code/run", "./crash.sh\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    REQUIRE(session.Start(true, 0));
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Failed);
    CHECK(session.Output().find("exited with signal") != std::string::npos);
    unlink((folder + "/crash.sh").c_str());
    unlink((folder + "/.code/run").c_str());
    rmdir((folder + "/.code").c_str());
    unlink((folder + "/Makefile").c_str());
    rmdir(folder.c_str());
}

TEST_CASE("build session: a run prefix wraps the run target's command line", "[editor][build]")
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    const std::string folder = TempFolder();
    Write(folder + "/Makefile", "all:\n\t@echo built\n");
    mkdir((folder + "/.code").c_str(), 0755);
    Write(folder + "/.code/run", "target one\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    REQUIRE(session.Start(true, 0, {"echo", "under"}));
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Succeeded);
    CHECK(session.Output().find("under target one\n") != std::string::npos);
    unlink((folder + "/.code/run").c_str());
    rmdir((folder + "/.code").c_str());
    unlink((folder + "/Makefile").c_str());
    rmdir(folder.c_str());
}

TEST_CASE("build session: stop kills the build", "[editor][build]")
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    const std::string folder = TempFolder();
    Write(folder + "/Makefile", "all:\n\t@echo start\n\t@sleep 30\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    REQUIRE(session.Start(false, 0));
    usleep(100000);
    session.Tick(100);
    session.Stop(200);
    CHECK(session.GetState() == BuildSession::State::Stopped);
    CHECK_FALSE(session.Active());
    CHECK(session.Output().find("Stopped") != std::string::npos);
    unlink((folder + "/Makefile").c_str());
    rmdir(folder.c_str());
}

namespace
{

void Script(const std::string& path, const std::string& text)
{
    Write(path, text);
    chmod(path.c_str(), 0755);
}

} // namespace

TEST_CASE("build session: cmake configures, builds, reports and cleans", "[editor][build]")
{
    const std::string folder = TempFolder();
    const std::string bin = folder + "/bin";
    mkdir(bin.c_str(), 0755);
    Script(bin + "/cmake",
           "#!/bin/sh\nmkdir -p \"$6\" && echo configured >> \"$6/log\" && "
           "printf 'build app: CXX_EXECUTABLE_LINKER__app_Debug a.o\\n' > \"$6/build.ninja\"\n");
    Script(bin + "/ninja",
           "#!/bin/sh\necho '../main.cpp:4:2: error: oops'\nexit 1\n");
    Write(folder + "/CMakeLists.txt", "project(x)\n");
    const std::string path = getenv("PATH") != nullptr ? getenv("PATH") : "/usr/bin:/bin";
    setenv("PATH", (bin + ":" + path).c_str(), 1);

    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    CHECK(session.Plan().Chip() == "cmake . CMakeLists.txt");
    REQUIRE(session.Start(false, 0));
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Failed);
    CHECK(session.Output().find("-G Ninja -S " + folder + " -B " + folder + "/build") !=
          std::string::npos);
    CHECK(session.Output().find("$ ninja -C " + folder + "/build") != std::string::npos);
    CHECK(session.Output().find("Configuration: Debug (build/)\n") != std::string::npos);
    REQUIRE(session.Diagnostics().size() == 1);
    CHECK(session.Diagnostics()[0].file == folder + "/main.cpp");
    CHECK(session.Diagnostics()[0].line == 4);
    CHECK(Exists(folder + "/build/build.ninja"));

    REQUIRE(session.Start(false, 0));
    CHECK(session.Output().find("cmake") == std::string::npos);
    Pump(session);

    REQUIRE(session.Clean(0));
    CHECK_FALSE(Exists(folder + "/build"));
    CHECK(session.GetState() == BuildSession::State::Succeeded);
    CHECK(session.StatusText() == "Clean succeeded");
    CHECK(session.Output().find("Cleaning " + folder + "...") != std::string::npos);
    CHECK(session.Output().find("Clean succeeded: " + folder + "/build") != std::string::npos);
    CHECK_FALSE(session.Clean(0));

    setenv("PATH", path.c_str(), 1);
    unlink((bin + "/cmake").c_str());
    unlink((bin + "/ninja").c_str());
    rmdir(bin.c_str());
    unlink((folder + "/CMakeLists.txt").c_str());
    rmdir(folder.c_str());
}

TEST_CASE("build session: clean runs the tool's own clean for make and ninja", "[editor][build]")
{
    const std::string folder = TempFolder();
    const std::string bin = folder + "/bin";
    mkdir(bin.c_str(), 0755);
    Script(bin + "/make", "#!/bin/sh\necho \"make $*\" > \"$2/cleaned\"\n");
    Script(bin + "/ninja", "#!/bin/sh\necho \"ninja $*\" > \"$2/cleaned\"\n");
    const std::string path = getenv("PATH") != nullptr ? getenv("PATH") : "/usr/bin:/bin";
    setenv("PATH", (bin + ":" + path).c_str(), 1);

    Write(folder + "/Makefile", "all:\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    REQUIRE(session.Clean(0));
    CHECK(session.StatusText() == "Cleaning...");
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Succeeded);
    CHECK(session.StatusText() == "Clean succeeded");
    CHECK(session.Output().find("Clean succeeded: " + folder) != std::string::npos);
    CHECK(session.Output().find("$ make -C " + folder + " clean") != std::string::npos);
    CHECK(Exists(folder + "/cleaned"));
    unlink((folder + "/cleaned").c_str());
    unlink((folder + "/Makefile").c_str());

    Write(folder + "/build.ninja", "rule x\n");
    session.SetFolder(folder);
    REQUIRE(session.Clean(0));
    Pump(session);
    CHECK(session.GetState() == BuildSession::State::Succeeded);
    CHECK(session.Output().find("$ ninja -C " + folder + " -t clean") != std::string::npos);

    setenv("PATH", path.c_str(), 1);
    for (const char* name : {"/cleaned", "/build.ninja", "/bin/make", "/bin/ninja", "/bin"})
    {
        const std::string target = folder + name;
        unlink(target.c_str());
    }
    rmdir(bin.c_str());
    rmdir(folder.c_str());
}

TEST_CASE("build session: a build reports its steps and the run restarts the timer",
          "[editor][build]")
{
    if (!HasMake())
    {
        SKIP("no make on this host");
    }
    const std::string folder = TempFolder();
    Write(folder + "/Makefile", "all:\n\t@echo 'cc -c a.c -o a.o'\n\t@echo 'cc a.o -o app'\n"
                                "run:\n\t@echo ran\n");
    BuildSession session(Exists, Read);
    session.SetFolder(folder);
    int reports = 0;
    std::string kernel_line;
    session.SetSampler([] { return SystemSample{}; });
    session.SetReporter(
        [&](const BuildReport& report)
        {
            ++reports;
            kernel_line = report.kernel_lines[0];
        });
    REQUIRE(session.Start(true, 0));
    const uint64_t end = Pump(session);
    CHECK(session.GetState() == BuildSession::State::Succeeded);
    CHECK(reports == 1);
    CHECK(kernel_line.find("build: ") == 0);
    CHECK(kernel_line.find(" steps=2 ") != std::string::npos);
    CHECK(session.Output().find("Build times for ") != std::string::npos);
    CHECK(session.ElapsedText(end).find("ran ") == 0);
    CHECK(session.BuiltText().find("built in ") == 0);
    unlink((folder + "/Makefile").c_str());
    rmdir(folder.c_str());
}
