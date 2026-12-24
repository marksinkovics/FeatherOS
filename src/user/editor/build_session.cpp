#include "build_session.h"

#include <stdlib.h>
#include <unistd.h>

extern char** environ;

namespace FeatherOS::Editor
{

namespace
{

std::vector<std::string> ToolEnvironment()
{
    std::vector<std::string> variables;
    bool path = false;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        std::string variable = *entry;
        if (variable.rfind("PATH=", 0) == 0)
        {
            path = true;
            if (variable.find("/opt/dev") == std::string::npos)
            {
                variable += ":/opt/dev:/opt/bin";
            }
        }
        variables.push_back(std::move(variable));
    }
    if (!path)
    {
        variables.push_back("PATH=/bin:/sbin:/system:/opt/dev:/opt/bin");
    }
    return variables;
}

std::string Seconds(uint64_t ms)
{
    return std::to_string(ms / 1000) + "." + std::to_string(ms % 1000 / 100) + " s";
}

} // namespace

BuildSession::BuildSession(ExistsFn exists, ReadFn read)
    : m_exists(std::move(exists)), m_read(std::move(read))
{
}

void BuildSession::SetFolder(const std::string& folder)
{
    m_folder = folder;
    m_plan = DetectBackend(folder, m_exists);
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

bool BuildSession::Start(bool then_run, uint64_t now_ms)
{
    if (Active())
    {
        return false;
    }
    m_plan = DetectBackend(m_folder, m_exists);
    ++m_generation;
    m_output.clear();
    m_partial.clear();
    m_kinds.clear();
    m_diagnostic_of.clear();
    m_diagnostics.clear();
    m_errors = m_warnings = m_done = m_total = 0;
    m_truncated = false;
    m_started = m_ended = now_ms;
    m_then_run = then_run;
    if (!m_plan.Runnable())
    {
        Say(m_plan.note, LineKind::Failed);
        m_state = State::Failed;
        return false;
    }
    std::string error;
    std::string command;
    for (const std::string& word : m_plan.argv)
    {
        command += (command.empty() ? "" : " ") + word;
    }
    Say("$ " + command, LineKind::Plain);
    if (!m_process.Start(m_plan.argv, m_folder, ToolEnvironment(), &error))
    {
        Say(error, LineKind::Failed);
        m_state = State::Failed;
        return false;
    }
    m_state = State::Building;
    return true;
}

bool BuildSession::BeginRun(uint64_t now_ms)
{
    const RunTarget target = ResolveRunTarget(m_folder, m_read, m_exists);
    if (target.argv.empty())
    {
        Finish(State::Failed, target.error, now_ms);
        return false;
    }
    std::string error;
    std::string command;
    for (const std::string& word : target.argv)
    {
        command += (command.empty() ? "" : " ") + word;
    }
    Say("$ " + command, LineKind::Plain);
    if (!m_process.Start(target.argv, m_folder, ToolEnvironment(), &error))
    {
        Finish(State::Failed, error, now_ms);
        return false;
    }
    m_state = State::Running;
    return true;
}

void BuildSession::Stop(uint64_t now_ms)
{
    if (!Active())
    {
        return;
    }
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
    if (ParseDiagnostic(line, m_folder, &diagnostic))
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
    m_state = state;
    Say(line, state == State::Succeeded ? LineKind::Plain : LineKind::Failed);
}

bool BuildSession::Tick(uint64_t now_ms)
{
    if (!Active())
    {
        return false;
    }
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
    if (m_state == State::Building)
    {
        if (status != 0)
        {
            Finish(State::Failed,
                   "Build failed" + (status > 0 ? " (exit " + std::to_string(status) + ")" : "") +
                       " in " + Seconds(now_ms - m_started),
                   now_ms);
        }
        else if (m_then_run)
        {
            BeginRun(now_ms);
        }
        else
        {
            Finish(State::Succeeded, "Build succeeded in " + Seconds(now_ms - m_started), now_ms);
        }
    }
    else
    {
        Finish(status == 0 ? State::Succeeded : State::Failed,
               "Program exited " + std::to_string(status), now_ms);
    }
    return true;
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
        return m_total != 0 ? "Building " + std::to_string(m_done) + "/" + std::to_string(m_total)
                            : "Building";
    case State::Running:
        return "Running";
    case State::Succeeded:
        return "Done";
    case State::Failed:
        return "Failed";
    case State::Stopped:
        return "Stopped";
    }
    return "";
}

} // namespace FeatherOS::Editor
