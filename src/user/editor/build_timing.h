#ifndef FEATHEROS_USER_EDITOR_BUILD_TIMING_H
#define FEATHEROS_USER_EDITOR_BUILD_TIMING_H

#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

// "12.3 s" for a time in milliseconds; whole seconds with `whole`.
std::string FormatSeconds(uint64_t ms, bool whole = false);
// "12.345", the form the kernel log line uses.
std::string FormatSecondsMs(uint64_t ms);

// Which part of a build-and-run the elapsed chip counts: the build, then the run from zero.
class PhaseClock
{
public:
    enum class Phase
    {
        Idle,
        Building,
        Running,
        Done,
    };

    void Reset();
    void StartBuild(uint64_t now_ms);
    // The program started (or the debugger launched it): the run timer begins at zero.
    void StartRun(uint64_t now_ms);
    void Finish(uint64_t now_ms);

    Phase GetPhase() const;
    bool Ran() const;
    uint64_t BuildMs(uint64_t now_ms) const;
    uint64_t RunMs(uint64_t now_ms) const;
    // "0 s", "12 s" while building or running, "ran 12.3 s" after a run, the build's "190 s"
    // after a build without one.
    std::string ElapsedText(uint64_t now_ms) const;
    // "built in 190 s" while a run shows or after it; empty before the build ends.
    std::string BuiltText() const;

private:
    Phase m_phase = Phase::Idle;
    bool m_ran = false;
    bool m_build_ended = false;
    uint64_t m_build_start = 0;
    uint64_t m_build_end = 0;
    uint64_t m_run_start = 0;
    uint64_t m_run_end = 0;
};

struct Step
{
    std::string label;
    std::string command;
    uint64_t ms = 0;
    bool failed = false;
};

// "clang++ main.o" from a ninja or make command line, or a ninja description cut to a length.
std::string ShortStep(const std::string& text);

// Times the steps of one build from when their output lines arrive: a `[n/m]` line (ninja prints
// it as the step ends) takes the time since the previous one, and without such lines a line that
// starts a compiler or linker takes the time until the next one (make echoes a command as it
// starts). With parallel jobs the times are the gaps between completions, not each job's own.
class StepTimer
{
public:
    void Reset(uint64_t now_ms);
    void AddLine(const std::string& line, uint64_t now_ms);
    // A separate stretch (the CMake configure) closed as one step.
    void AddPhase(const std::string& label, uint64_t now_ms);
    std::vector<Step> Finish(uint64_t now_ms);

private:
    struct Event
    {
        uint64_t at = 0;
        Step step;
        bool progress = false;
    };

    uint64_t m_base = 0;
    std::vector<Step> m_phases;
    std::vector<Event> m_events;
};

// What the machine says about itself at one moment; -1 or 0 for a source that is missing.
struct SystemSample
{
    uint64_t uptime_ms = 0;
    uint64_t busy_ms = 0;
    uint64_t cpus = 0;
    uint64_t read_bytes = 0;
    uint64_t written_bytes = 0;
    // 1 on the battery, 0 on AC, -1 not known.
    int on_battery = -1;
};

// /proc/stat, /proc/diskstats and /proc/battery.
void ParseStat(std::string_view text, SystemSample* sample);
void ParseDiskStats(std::string_view text, SystemSample* sample);
void ParseBatteryText(std::string_view text, SystemSample* sample);

struct BuildReport
{
    std::string project;
    std::string config;
    bool ok = true;
    uint64_t total_ms = 0;
    std::vector<Step> steps;
    // The block added to the Build output and appended to the project's log.
    std::string summary;
    // The lines for the kernel log: one total line, then one per step slower than 5 s.
    std::vector<std::string> kernel_lines;
};

constexpr uint64_t SlowStepMs = 5000;

BuildReport MakeReport(const std::string& project, const std::string& config, bool ok,
                       uint64_t total_ms, std::vector<Step> steps, const SystemSample& before,
                       const SystemSample& after);

} // namespace FeatherOS::Editor

#endif
