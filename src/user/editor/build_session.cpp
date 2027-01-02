#include "build_session.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::Editor
{

namespace
{

std::string Seconds(uint64_t ms)
{
    return std::to_string(ms / 1000) + "." + std::to_string(ms % 1000 / 100) + " s";
}

} // namespace

BuildSession::BuildSession(ExistsFn exists, ReadFn read, NewerFn newer)
    : m_exists(std::move(exists)), m_read(std::move(read)), m_newer(std::move(newer))
{
}

void BuildSession::SetFolder(const std::string& folder)
{
    m_folder = folder;
    m_plan = DetectBackend(folder, m_exists, m_newer, m_read, m_config);
}

void BuildSession::SetLabel(const std::string& label)
{
    m_label = label;
}

void BuildSession::SetConfig(BuildConfig config)
{
    m_config = config;
    if (!Active() && !m_folder.empty())
    {
        m_plan = DetectBackend(m_folder, m_exists, m_newer, m_read, m_config);
    }
}

BuildConfig BuildSession::Config() const
{
    return m_config;
}

const std::string& BuildSession::Folder() const
{
    return m_folder;
}

const BuildPlan& BuildSession::Plan() const
{
    return m_plan;
}

void BuildSession::Say(const std::string& line, LineKind kind)
{
    if (!m_partial.empty())
    {
        Line(m_partial);
        m_partial.clear();
    }
    m_output += line + "\n";
    m_kinds.push_back(kind);
    m_diagnostic_of.push_back(SIZE_MAX);
}

void BuildSession::Annotate(const std::string& line, LineKind kind)
{
    Say(line, kind);
}

void BuildSession::Reset(uint64_t now_ms)
{
    ++m_generation;
    m_clean_run = false;
    m_output.clear();
    m_partial.clear();
    m_kinds.clear();
    m_diagnostic_of.clear();
    m_diagnostics.clear();
    m_errors = m_warnings = m_done = m_total = 0;
    m_truncated = false;
    m_started = m_ended = now_ms;
    m_now = now_ms;
    m_clock.StartBuild(now_ms);
    m_timer.Reset(now_ms);
    m_report = BuildReport();
    m_before = m_sampler ? m_sampler() : SystemSample();
}

bool BuildSession::Start(bool then_run, uint64_t now_ms, std::vector<std::string> run_prefix)
{
    if (Active())
    {
        return false;
    }
    m_plan = DetectBackend(m_folder, m_exists, m_newer, m_read, m_config);
    Reset(now_ms);
    if (!m_label.empty())
    {
        Say("Root: " + m_label, LineKind::Plain);
    }
    m_then_run = then_run;
    m_run_prefix = std::move(run_prefix);
    m_cleaning = false;
    m_preparing = !m_plan.prepare.empty();
    if (!m_plan.Runnable())
    {
        Say(m_plan.note, LineKind::Failed);
        m_state = State::Failed;
        return false;
    }
    Say(m_plan.ConfigLine(), LineKind::Plain);
    return BeginBuild(now_ms);
}

bool BuildSession::BeginBuild(uint64_t now_ms)
{
    const std::vector<std::string>& argv = m_preparing ? m_plan.prepare : m_plan.argv;
    std::string error;
    std::string command;
    for (const std::string& word : argv)
    {
        command += (command.empty() ? "" : " ") + word;
    }
    Say("$ " + command, LineKind::Plain);
    if (!m_process.Start(argv, m_folder, ToolEnvironment(), &error))
    {
        Finish(State::Failed, error, now_ms);
        return false;
    }
    m_state = State::Building;
    return true;
}

namespace
{

bool RemoveTree(const std::string& path)
{
    struct stat status;
    if (lstat(path.c_str(), &status) != 0)
    {
        return errno == ENOENT;
    }
    if (!S_ISDIR(status.st_mode))
    {
        return unlink(path.c_str()) == 0;
    }
    DIR* dir = opendir(path.c_str());
    if (dir == nullptr)
    {
        return false;
    }
    std::vector<std::string> names;
    while (const dirent* entry = readdir(dir))
    {
        const std::string name = entry->d_name;
        if (name != "." && name != "..")
        {
            names.push_back(name);
        }
    }
    closedir(dir);
    bool ok = true;
    for (const std::string& name : names)
    {
        std::string child = path;
        child += '/';
        child += name;
        ok = RemoveTree(child) && ok;
    }
    return rmdir(path.c_str()) == 0 && ok;
}

} // namespace

bool BuildSession::Clean(uint64_t now_ms)
{
    if (Active())
    {
        return false;
    }
    m_plan = DetectBackend(m_folder, m_exists, m_newer, m_read, m_config);
    Reset(now_ms);
    m_then_run = false;
    m_clean_run = true;
    if (m_plan.clean_path.empty() && !m_plan.clean_argv.empty())
    {
        std::string command;
        for (const std::string& word : m_plan.clean_argv)
        {
            command += (command.empty() ? "" : " ") + word;
        }
        Say("Cleaning " + m_folder + "...", LineKind::Plain);
        Say("$ " + command, LineKind::Plain);
        std::string error;
        if (!m_process.Start(m_plan.clean_argv, m_folder, ToolEnvironment(), &error))
        {
            Finish(State::Failed, error, now_ms);
            return false;
        }
        m_cleaning = true;
        m_preparing = false;
        m_state = State::Building;
        return true;
    }
    if (m_plan.clean_path.empty() || !m_exists(m_plan.clean_path))
    {
        Say("nothing to clean in " + m_folder, LineKind::Failed);
        m_state = State::Failed;
        return false;
    }
    Say("Cleaning " + m_folder + "...", LineKind::Plain);
    Say("$ rm -r " + m_plan.clean_path, LineKind::Plain);
    if (!RemoveTree(m_plan.clean_path))
    {
        Finish(State::Failed, "Clean failed: " + m_plan.clean_path, now_ms);
        return false;
    }
    Finish(State::Succeeded, "Clean succeeded: " + m_plan.clean_path, now_ms);
    return true;
}

bool BuildSession::BeginRun(uint64_t now_ms)
{
    const RunTarget target = ResolveRunTarget(m_folder, m_read, m_exists, m_config);
    if (target.argv.empty())
    {
        Finish(State::Failed, target.error, now_ms);
        return false;
    }
    std::string error;
    std::string command;
    std::vector<std::string> argv = m_run_prefix;
    argv.insert(argv.end(), target.argv.begin(), target.argv.end());
    for (const std::string& word : argv)
    {
        command += (command.empty() ? "" : " ") + word;
    }
    Say("$ " + command, LineKind::Plain);
    if (!m_process.Start(argv, m_folder, ToolEnvironment(), &error))
    {
        Finish(State::Failed, error, now_ms);
        return false;
    }
    m_run_label = target.label;
    m_clock.StartRun(now_ms);
    m_state = State::Running;
    return true;
}

RunTarget BuildSession::Target() const
{
    return ResolveRunTarget(m_folder, m_read, m_exists, m_config);
}

void BuildSession::Stop(uint64_t now_ms)
{
    if (!Active())
    {
        return;
    }
    m_now = now_ms;
    m_process.Kill();
    std::string rest;
    for (int attempt = 0; attempt < 50 && m_process.Poll(&rest); ++attempt)
    {
        usleep(2000);
    }
    Append(rest);
    Finish(State::Stopped, "Stopped", now_ms);
}

void BuildSession::Append(const std::string& text)
{
    if (text.empty())
    {
        return;
    }
    const std::string clean = StripAnsi(text);
    m_partial += clean;
    size_t start = 0;
    for (;;)
    {
        const size_t end = m_partial.find('\n', start);
        if (end == std::string::npos)
        {
            break;
        }
        std::string line = m_partial.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        Line(line);
        start = end + 1;
    }
    m_partial.erase(0, start);
}

void BuildSession::Line(const std::string& line)
{
    if (m_state == State::Building && !m_cleaning)
    {
        m_timer.AddLine(line, m_now);
    }
    if (m_output.size() >= OutputLimit)
    {
        if (!m_truncated)
        {
            m_truncated = true;
            m_output += "[output truncated]\n";
            m_kinds.push_back(LineKind::Note);
            m_diagnostic_of.push_back(SIZE_MAX);
        }
        return;
    }
    m_output += line + "\n";
    const LineKind kind = Classify(line);
    m_kinds.push_back(kind);
    Diagnostic diagnostic;
    size_t index = SIZE_MAX;
    if (ParseDiagnostic(line, m_plan.directory.empty() ? m_folder : m_plan.directory, &diagnostic))
    {
        if (diagnostic.severity == Severity::Error)
        {
            ++m_errors;
        }
        else if (diagnostic.severity == Severity::Warning)
        {
            ++m_warnings;
        }
        if (diagnostic.severity != Severity::Note)
        {
            index = m_diagnostics.size();
            m_diagnostics.push_back(std::move(diagnostic));
        }
    }
    m_diagnostic_of.push_back(index);
    size_t done = 0;
    size_t total = 0;
    if (ParseProgress(line, &done, &total))
    {
        m_done = done;
        m_total = total;
    }
}

void BuildSession::Finish(State state, const std::string& line, uint64_t now_ms)
{
    m_ended = now_ms;
    m_clock.Finish(now_ms);
    m_state = state;
    Say(line, state == State::Succeeded ? LineKind::Plain : LineKind::Failed);
}

bool BuildSession::Tick(uint64_t now_ms)
{
    if (!Active())
    {
        return false;
    }
    m_now = now_ms;
    std::string text;
    const bool running = m_process.Poll(&text);
    const size_t before = m_output.size() + m_partial.size();
    Append(text);
    bool changed = m_output.size() + m_partial.size() != before;
    if (running)
    {
        return changed;
    }
    if (!m_partial.empty())
    {
        Line(m_partial);
        m_partial.clear();
    }
    const int status = m_process.ExitStatus();
    if (m_state == State::Building && m_cleaning)
    {
        m_cleaning = false;
        if (status == 0)
        {
            Finish(State::Succeeded, "Clean succeeded: " + m_folder, now_ms);
        }
        else
        {
            Finish(State::Failed,
                   "Clean failed in " + m_folder + " (exit " + std::to_string(status) + ")",
                   now_ms);
        }
        return true;
    }
    if (m_state == State::Building && m_preparing && status == 0)
    {
        m_preparing = false;
        m_timer.AddPhase("configure", now_ms);
        BeginBuild(now_ms);
        return true;
    }
    if (m_state == State::Building)
    {
        if (status != 0)
        {
            Finish(State::Failed,
                   (m_preparing ? "Configure failed" : "Build failed") +
                       (status > 0 ? " (exit " + std::to_string(status) + ")" : "") + " in " +
                       Seconds(now_ms - m_started),
                   now_ms);
            Report(false, now_ms);
        }
        else if (m_then_run)
        {
            Report(true, now_ms);
            BeginRun(now_ms);
        }
        else
        {
            Finish(State::Succeeded, "Build succeeded in " + Seconds(now_ms - m_started), now_ms);
            Report(true, now_ms);
        }
    }
    else
    {
        const int signal = m_process.TermSignal();
        if (signal != 0)
        {
            const std::string text = "Program exited with signal " + std::to_string(signal) +
                                     " (fault address: see dmesg)";
            Line(text);
            Finish(State::Failed, text, now_ms);
        }
        else
        {
            Finish(status == 0 ? State::Succeeded : State::Failed,
                   "Program exited " + std::to_string(status), now_ms);
        }
    }
    return true;
}

void BuildSession::Report(bool ok, uint64_t now_ms)
{
    std::string project = m_folder;
    while (project.size() > 1 && project.back() == '/')
    {
        project.pop_back();
    }
    const size_t slash = project.rfind('/');
    if (slash != std::string::npos && project.size() > 1)
    {
        project.erase(0, slash + 1);
    }
    m_report =
        MakeReport(project, ConfigName(m_plan.config), ok, now_ms - m_started,
                   m_timer.Finish(now_ms), m_before, m_sampler ? m_sampler() : SystemSample());
    size_t start = 0;
    while (start < m_report.summary.size())
    {
        const size_t end = m_report.summary.find('\n', start);
        Say(m_report.summary.substr(start, end - start), LineKind::Plain);
        start = end + 1;
    }
    if (m_reporter)
    {
        m_reporter(m_report);
    }
}

void BuildSession::SetSampler(std::function<SystemSample()> sampler)
{
    m_sampler = std::move(sampler);
}

void BuildSession::SetReporter(std::function<void(const BuildReport&)> reporter)
{
    m_reporter = std::move(reporter);
}

const BuildReport& BuildSession::LastReport() const
{
    return m_report;
}

void BuildSession::RunStarted(uint64_t now_ms)
{
    m_clock.StartRun(now_ms);
}

void BuildSession::RunEnded(uint64_t now_ms)
{
    m_clock.Finish(now_ms);
}

std::string BuildSession::ElapsedText(uint64_t now_ms) const
{
    return m_clock.ElapsedText(now_ms);
}

std::string BuildSession::BuiltText() const
{
    return m_clock.BuiltText();
}

BuildSession::State BuildSession::GetState() const
{
    return m_state;
}

bool BuildSession::Active() const
{
    return m_state == State::Building || m_state == State::Running;
}

const std::string& BuildSession::Output() const
{
    return m_output;
}

size_t BuildSession::LineCount() const
{
    return m_kinds.size();
}

LineKind BuildSession::KindOf(size_t line) const
{
    return line < m_kinds.size() ? m_kinds[line] : LineKind::Plain;
}

size_t BuildSession::DiagnosticOf(size_t line) const
{
    return line < m_diagnostic_of.size() ? m_diagnostic_of[line] : SIZE_MAX;
}

const std::vector<Diagnostic>& BuildSession::Diagnostics() const
{
    return m_diagnostics;
}

size_t BuildSession::Errors() const
{
    return m_errors;
}

size_t BuildSession::Warnings() const
{
    return m_warnings;
}

size_t BuildSession::ProgressDone() const
{
    return m_done;
}

size_t BuildSession::ProgressTotal() const
{
    return m_total;
}

uint64_t BuildSession::ElapsedMs(uint64_t now_ms) const
{
    return (Active() ? now_ms : m_ended) - m_started;
}

uint64_t BuildSession::Generation() const
{
    return m_generation;
}

std::string BuildSession::StatusText() const
{
    switch (m_state)
    {
    case State::Idle:
        return "";
    case State::Building:
        if (m_cleaning)
        {
            return "Cleaning...";
        }
        return m_total != 0 ? "Building " + std::to_string(m_done) + "/" + std::to_string(m_total)
                            : "Building";
    case State::Running:
        return m_run_label.empty() ? "Running" : "Running " + m_run_label;
    case State::Succeeded:
        return m_clean_run ? "Clean succeeded" : "Done";
    case State::Failed:
        return m_clean_run ? "Clean failed" : "Failed";
    case State::Stopped:
        return "Stopped";
    }
    return "";
}

} // namespace FeatherOS::Editor
