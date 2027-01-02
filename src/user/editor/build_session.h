#ifndef FEATHEROS_USER_EDITOR_BUILD_SESSION_H
#define FEATHEROS_USER_EDITOR_BUILD_SESSION_H

#include "build_timing.h"
#include "builder.h"
#include "diagnostics.h"
#include "process_run.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Editor
{

// One build (and optionally the run after it): the child's output, its lines classified, the
// diagnostics found, progress and elapsed time. The caller polls Tick from a timer.
class BuildSession
{
public:
    enum class State
    {
        Idle,
        Building,
        Running,
        Succeeded,
        Failed,
        Stopped,
    };

    static constexpr size_t OutputLimit = 1 << 20;

    BuildSession(ExistsFn exists, ReadFn read, NewerFn newer = {});
    BuildSession(const BuildSession&) = delete;
    BuildSession& operator=(const BuildSession&) = delete;

    // Detects the backend again; the output of an earlier build stays.
    void SetFolder(const std::string& folder);
    const std::string& Folder() const;
    // A name for the project, said as the first line of each build; empty says nothing. Set when
    // several folders are open.
    void SetLabel(const std::string& label);
    // Debug unless set; takes effect on the next detection (Start, Clean, Target).
    void SetConfig(BuildConfig config);
    BuildConfig Config() const;
    const BuildPlan& Plan() const;
    // What Run would start for the folder, with `error` set when there is nothing.
    RunTarget Target() const;

    // False when nothing was started; `Output` then ends with the reason.
    // `run_prefix` goes before the run target's command line, to run it under another program.
    bool Start(bool then_run, uint64_t now_ms, std::vector<std::string> run_prefix = {});
    void Stop(uint64_t now_ms);
    // Removes the plan's build folder, or runs the tool's own clean for a make or ninja file in the
    // project folder; false when there is nothing to clean or it could not start.
    bool Clean(uint64_t now_ms);
    // Reads the child's output; true when anything shown changed.
    bool Tick(uint64_t now_ms);

    // Reads the machine's counters before and after a build, for the report.
    void SetSampler(std::function<SystemSample()> sampler);
    // Gets the report of every finished build (not a clean or a stopped one).
    void SetReporter(std::function<void(const BuildReport&)> reporter);
    const BuildReport& LastReport() const;
    // The caller started the program itself (the debugger) and tells when it ends.
    void RunStarted(uint64_t now_ms);
    void RunEnded(uint64_t now_ms);
    std::string ElapsedText(uint64_t now_ms) const;
    std::string BuiltText() const;

    State GetState() const;
    bool Active() const;
    const std::string& Output() const;
    size_t LineCount() const;
    LineKind KindOf(size_t line) const;
    // The index into Diagnostics() of the diagnostic on an output line, or SIZE_MAX.
    size_t DiagnosticOf(size_t line) const;
    const std::vector<Diagnostic>& Diagnostics() const;
    size_t Errors() const;
    size_t Warnings() const;
    size_t ProgressDone() const;
    size_t ProgressTotal() const;
    uint64_t ElapsedMs(uint64_t now_ms) const;
    // Bumped by every start, so a view can drop marks of the earlier build.
    uint64_t Generation() const;
    std::string StatusText() const;
    // Adds a closing line to the output of the last build.
    void Annotate(const std::string& line, LineKind kind);

private:
    void Append(const std::string& text);
    void Line(const std::string& line);
    void Say(const std::string& line, LineKind kind);
    void Finish(State state, const std::string& line, uint64_t now_ms);
    bool BeginRun(uint64_t now_ms);
    bool BeginBuild(uint64_t now_ms);
    void Reset(uint64_t now_ms);
    void Report(bool ok, uint64_t now_ms);

    ExistsFn m_exists;
    ReadFn m_read;
    NewerFn m_newer;
    std::string m_folder;
    std::string m_label;
    BuildPlan m_plan;
    BuildConfig m_config = BuildConfig::Debug;
    ProcessRun m_process;
    State m_state = State::Idle;
    bool m_then_run = false;
    std::vector<std::string> m_run_prefix;
    bool m_preparing = false;
    bool m_cleaning = false;
    bool m_clean_run = false;
    std::string m_output;
    std::string m_partial;
    std::string m_run_label;
    std::vector<LineKind> m_kinds;
    std::vector<size_t> m_diagnostic_of;
    std::vector<Diagnostic> m_diagnostics;
    size_t m_errors = 0;
    size_t m_warnings = 0;
    size_t m_done = 0;
    size_t m_total = 0;
    uint64_t m_started = 0;
    uint64_t m_ended = 0;
    uint64_t m_generation = 0;
    bool m_truncated = false;
    uint64_t m_now = 0;
    PhaseClock m_clock;
    StepTimer m_timer;
    SystemSample m_before;
    std::function<SystemSample()> m_sampler;
    std::function<void(const BuildReport&)> m_reporter;
    BuildReport m_report;
};

} // namespace FeatherOS::Editor

#endif
