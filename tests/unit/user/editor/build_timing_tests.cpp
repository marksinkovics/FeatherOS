#include <catch2/catch_test_macros.hpp>

#include "user/editor/build_timing.h"

#include <string>

using namespace FeatherOS::Editor;

TEST_CASE("build timing: seconds format", "[editor][build]")
{
    CHECK(FormatSeconds(190300) == "190.3 s");
    CHECK(FormatSeconds(190300, true) == "190 s");
    CHECK(FormatSecondsMs(5) == "0.005");
    CHECK(FormatSecondsMs(12345) == "12.345");
}

TEST_CASE("build timing: the phase clock restarts when the run starts", "[editor][build]")
{
    PhaseClock clock;
    CHECK(clock.ElapsedText(0) == "0 s");
    clock.StartBuild(1000);
    CHECK(clock.ElapsedText(4000) == "3 s");
    CHECK(clock.BuiltText().empty());
    clock.StartRun(191000);
    CHECK(clock.GetPhase() == PhaseClock::Phase::Running);
    CHECK(clock.ElapsedText(191000) == "0 s");
    CHECK(clock.ElapsedText(194000) == "3 s");
    CHECK(clock.BuiltText() == "built in 190 s");
    clock.Finish(203300);
    CHECK(clock.ElapsedText(999999) == "ran 12.3 s");
    CHECK(clock.BuiltText() == "built in 190 s");
}

TEST_CASE("build timing: a build without a run keeps its own time", "[editor][build]")
{
    PhaseClock clock;
    clock.StartBuild(0);
    clock.Finish(7500);
    CHECK(clock.ElapsedText(100000) == "7 s");
    CHECK(clock.BuiltText().empty());
    clock.StartRun(8000);
    clock.Finish(9000);
    CHECK(clock.ElapsedText(100000) == "ran 1.0 s");
    CHECK(clock.BuiltText() == "built in 7 s");
    clock.StartBuild(20000);
    CHECK(clock.GetPhase() == PhaseClock::Phase::Building);
    CHECK_FALSE(clock.Ran());
}

TEST_CASE("build timing: step labels", "[editor][build]")
{
    CHECK(ShortStep("/usr/bin/clang++ -O0 -g -c src/foo.cpp -o CMakeFiles/app.dir/foo.o") ==
          "clang++ CMakeFiles/app.dir/foo.o");
    CHECK(ShortStep("cd /w && cc -c main.c") == "cc main.c");
    CHECK(ShortStep("swiftc -emit-module a.swift b.swift") == "swiftc b.swift");
    CHECK(ShortStep("Linking CXX executable app") == "Linking CXX executable app");
    CHECK(ShortStep("ld.lld a.o b.o -o ./app") == "ld.lld app");
    CHECK(ShortStep("").empty());
}

TEST_CASE("build timing: ninja progress lines take the gap since the previous one",
          "[editor][build]")
{
    StepTimer timer;
    timer.Reset(100);
    timer.AddLine("[1/3] cc -c a.c -o a.o", 1100);
    timer.AddLine("[2/3] cc -c b.c -o b.o", 8100);
    timer.AddLine("FAILED: b.o", 8100);
    timer.AddLine("a noise line", 9000);
    timer.AddLine("[3/3] cc a.o b.o -o app", 9500);
    const std::vector<Step> steps = timer.Finish(9500);
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].ms == 1000);
    CHECK(steps[0].label == "cc a.o");
    CHECK(steps[1].ms == 7000);
    CHECK(steps[1].failed);
    CHECK_FALSE(steps[2].failed);
    CHECK(steps[2].ms == 1400);
}

TEST_CASE("build timing: make echoes a command as it starts, so it runs until the next",
          "[editor][build]")
{
    StepTimer timer;
    timer.Reset(0);
    timer.AddLine("make: Entering directory 'x'", 10);
    timer.AddLine("cc -c a.c -o a.o", 100);
    timer.AddLine("cc -c b.c -o b.o", 2100);
    timer.AddLine("clang++ a.o b.o -o app", 2600);
    const std::vector<Step> steps = timer.Finish(3000);
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].ms == 2000);
    CHECK(steps[1].ms == 500);
    CHECK(steps[2].ms == 400);
}

TEST_CASE("build timing: a phase closes the configure stretch as one step", "[editor][build]")
{
    StepTimer timer;
    timer.Reset(0);
    timer.AddLine("-- Configuring done", 900);
    timer.AddPhase("configure", 1000);
    timer.AddLine("[1/1] cc -c a.c -o a.o", 1600);
    const std::vector<Step> steps = timer.Finish(1600);
    REQUIRE(steps.size() == 2);
    CHECK(steps[0].label == "configure");
    CHECK(steps[0].ms == 1000);
    CHECK(steps[1].ms == 600);
}

TEST_CASE("build timing: the system sample parsers", "[editor][build]")
{
    SystemSample sample;
    ParseStat("UptimeMs:\t5000\nCpus:\t2\nCredentials:\t3\nCpu0BusyMs:\t1000\nCpu1BusyMs:\t500\n",
              &sample);
    CHECK(sample.uptime_ms == 5000);
    CHECK(sample.cpus == 2);
    CHECK(sample.busy_ms == 1500);
    ParseDiskStats("sda 512 100 20\nsdb 4096 1 2\n", &sample);
    CHECK(sample.read_bytes == 51200 + 4096);
    CHECK(sample.written_bytes == 10240 + 8192);
    ParseBatteryText("battery 0 present 1 percent 80\nac 0\n", &sample);
    CHECK(sample.on_battery == 1);
    ParseBatteryText("ac 1\n", &sample);
    CHECK(sample.on_battery == 0);
    ParseBatteryText("absent\n", &sample);
    CHECK(sample.on_battery == -1);
}

TEST_CASE("build timing: the report lists slow steps and the kernel lines", "[editor][build]")
{
    std::vector<Step> steps;
    steps.push_back({"cc a.o", "", 500, false});
    steps.push_back({"clang++ big.o", "", 120300, false});
    steps.push_back({"cc b.o", "", 2000, false});
    steps.push_back({"ld.lld app", "", 6000, true});
    steps.push_back({"cc c.o", "", 100, false});
    SystemSample before;
    SystemSample after;
    after.uptime_ms = 1000;
    after.busy_ms = 500;
    after.cpus = 1;
    after.read_bytes = 2000000;
    after.on_battery = 1;
    const BuildReport report =
        MakeReport("my proj", "Debug", false, 190312, steps, before, after);
    CHECK(report.summary.find("Build times for my_proj (Debug): 190.3 s in 5 steps, failed") == 0);
    CHECK(report.summary.find("1 CPU, 50% busy, 2.0 MB read, 0 KB written, on battery") !=
          std::string::npos);
    CHECK(report.summary.find("120.3 s  ok     clang++ big.o  <- slowest 1") != std::string::npos);
    CHECK(report.summary.find("FAILED ld.lld app  <- slowest 2") != std::string::npos);
    CHECK(report.summary.find("cc a.o") == std::string::npos);
    CHECK(report.summary.find("1 other step: 0.1 s") == std::string::npos);
    CHECK(report.summary.find("2 other steps: 0.6 s") != std::string::npos);
    REQUIRE(report.kernel_lines.size() == 3);
    CHECK(report.kernel_lines[0] ==
          "build: my_proj Debug total=190.312 steps=5 slowest=clang++_big.o:120.3 battery=1 "
          "cpus=1 busy=50 status=failed");
    CHECK(report.kernel_lines[1] == "build: slow clang++_big.o 120.300 status=ok");
    CHECK(report.kernel_lines[2] == "build: slow ld.lld_app 6.000 status=failed");
}

TEST_CASE("build timing: a report with no steps and no samples", "[editor][build]")
{
    const BuildReport report = MakeReport("p", "Release", true, 50, {}, {}, {});
    REQUIRE(report.kernel_lines.size() == 1);
    CHECK(report.kernel_lines[0] ==
          "build: p Release total=0.050 steps=0 slowest=- battery=?");
    CHECK(report.summary.find("power unknown") != std::string::npos);
}
