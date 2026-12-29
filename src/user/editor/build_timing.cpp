#include "build_timing.h"

#include "diagnostics.h"

#include <algorithm>
#include <cstdlib>

namespace FeatherOS::Editor
{

namespace
{

constexpr size_t MaximumListed = 40;
constexpr size_t MaximumSlowLines = 20;
constexpr uint64_t ListedMs = 1000;

std::vector<std::string_view> Words(std::string_view text)
{
    std::vector<std::string_view> words;
    size_t start = 0;
    while (start < text.size())
    {
        while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
        {
            ++start;
        }
        size_t end = start;
        while (end < text.size() && text[end] != ' ' && text[end] != '\t')
        {
            ++end;
        }
        if (end > start)
        {
            words.push_back(text.substr(start, end - start));
        }
        start = end;
    }
    return words;
}

std::string_view Base(std::string_view path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool Number(std::string_view text, uint64_t* value)
{
    if (text.empty() || text.size() > 19)
    {
        return false;
    }
    uint64_t result = 0;
    for (const char letter : text)
    {
        if (letter < '0' || letter > '9')
        {
            return false;
        }
        result = result * 10 + static_cast<uint64_t>(letter - '0');
    }
    *value = result;
    return true;
}

// The part of a line after any `cd dir &&`.
std::string_view AfterAnd(std::string_view text)
{
    const size_t found = text.rfind("&&");
    if (found != std::string_view::npos)
    {
        text.remove_prefix(found + 2);
    }
    return text;
}

bool IsTool(std::string_view name)
{
    static constexpr std::string_view Exact[] = {"cc", "c++", "ar", "as", "ld", "ranlib", "lld"};
    static constexpr std::string_view Prefixes[] = {"clang", "gcc",   "g++",   "swift",
                                                    "ld.",   "llvm-", "ccache"};
    for (const std::string_view item : Exact)
    {
        if (name == item)
        {
            return true;
        }
    }
    for (const std::string_view item : Prefixes)
    {
        if (name.starts_with(item))
        {
            return true;
        }
    }
    return false;
}

bool IsSource(std::string_view word)
{
    static constexpr std::string_view Extensions[] = {".c", ".cc", ".cpp",   ".cxx",
                                                      ".m", ".S",  ".swift", ".s"};
    for (const std::string_view extension : Extensions)
    {
        if (word.ends_with(extension))
        {
            return true;
        }
    }
    return false;
}

std::string Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
    {
        text.remove_suffix(1);
    }
    return std::string(text);
}

std::string Tail(std::string text, size_t limit)
{
    if (text.size() > limit)
    {
        text = "..." + text.substr(text.size() - (limit - 3));
    }
    return text;
}

std::string Bytes(uint64_t bytes)
{
    if (bytes < 1000000)
    {
        return std::to_string(bytes / 1000) + " KB";
    }
    return std::to_string(bytes / 1000000) + "." + std::to_string(bytes % 1000000 / 100000) + " MB";
}

std::string Tenths(uint64_t ms)
{
    return std::to_string(ms / 1000) + "." + std::to_string(ms % 1000 / 100);
}

std::string Underscored(std::string text)
{
    for (char& letter : text)
    {
        if (letter == ' ' || static_cast<unsigned char>(letter) < 0x20)
        {
            letter = '_';
        }
    }
    return text;
}

std::string PadRight(std::string text, size_t width)
{
    if (text.size() < width)
    {
        text.append(width - text.size(), ' ');
    }
    return text;
}

} // namespace

std::string FormatSeconds(uint64_t ms, bool whole)
{
    if (whole)
    {
        return std::to_string(ms / 1000) + " s";
    }
    return std::to_string(ms / 1000) + "." + std::to_string(ms % 1000 / 100) + " s";
}

std::string FormatSecondsMs(uint64_t ms)
{
    std::string fraction = std::to_string(ms % 1000);
    fraction.insert(0, 3 - fraction.size(), '0');
    return std::to_string(ms / 1000) + "." + fraction;
}

void PhaseClock::Reset()
{
    *this = PhaseClock();
}

void PhaseClock::StartBuild(uint64_t now_ms)
{
    *this = PhaseClock();
    m_phase = Phase::Building;
    m_build_start = now_ms;
}

void PhaseClock::StartRun(uint64_t now_ms)
{
    if (m_phase == Phase::Idle)
    {
        return;
    }
    if (m_phase == Phase::Building)
    {
        m_build_end = now_ms;
        m_build_ended = true;
    }
    m_ran = true;
    m_phase = Phase::Running;
    m_run_start = m_run_end = now_ms;
}

void PhaseClock::Finish(uint64_t now_ms)
{
    if (m_phase == Phase::Running)
    {
        m_run_end = now_ms;
    }
    else if (m_phase == Phase::Building)
    {
        m_build_end = now_ms;
        m_build_ended = true;
    }
    if (m_phase == Phase::Running || m_phase == Phase::Building)
    {
        m_phase = Phase::Done;
    }
}

PhaseClock::Phase PhaseClock::GetPhase() const
{
    return m_phase;
}

bool PhaseClock::Ran() const
{
    return m_ran;
}

uint64_t PhaseClock::BuildMs(uint64_t now_ms) const
{
    return (m_phase == Phase::Building ? now_ms : m_build_end) - m_build_start;
}

uint64_t PhaseClock::RunMs(uint64_t now_ms) const
{
    if (!m_ran)
    {
        return 0;
    }
    return (m_phase == Phase::Running ? now_ms : m_run_end) - m_run_start;
}

std::string PhaseClock::ElapsedText(uint64_t now_ms) const
{
    switch (m_phase)
    {
    case Phase::Idle:
        return "0 s";
    case Phase::Building:
        return FormatSeconds(BuildMs(now_ms), true);
    case Phase::Running:
        return FormatSeconds(RunMs(now_ms), true);
    case Phase::Done:
        return m_ran ? "ran " + FormatSeconds(RunMs(now_ms)) : FormatSeconds(BuildMs(now_ms), true);
    }
    return "";
}

std::string PhaseClock::BuiltText() const
{
    if (!m_ran || !m_build_ended)
    {
        return "";
    }
    return "built in " + FormatSeconds(m_build_end - m_build_start, true);
}

std::string ShortStep(const std::string& text)
{
    const std::string line = Trim(AfterAnd(text));
    const std::vector<std::string_view> words = Words(line);
    if (words.empty())
    {
        return "";
    }
    const std::string_view tool = Base(words[0]);
    bool output = false;
    for (const std::string_view word : words)
    {
        output = output || word == "-o";
    }
    if (!IsTool(tool) && !(output && words[0].find('/') != std::string_view::npos))
    {
        return Tail(line, 60);
    }
    std::string_view target;
    for (size_t index = 1; index + 1 < words.size(); ++index)
    {
        if (words[index] == "-o")
        {
            target = words[index + 1];
            break;
        }
    }
    for (size_t index = words.size(); target.empty() && index > 1; --index)
    {
        if (IsSource(words[index - 1]))
        {
            target = words[index - 1];
        }
    }
    if (target.empty() && words.size() > 1)
    {
        target = words.back();
    }
    if (target.starts_with("./"))
    {
        target.remove_prefix(2);
    }
    return Tail(std::string(tool) + (target.empty() ? "" : " " + std::string(target)), 60);
}

void StepTimer::Reset(uint64_t now_ms)
{
    m_base = now_ms;
    m_phases.clear();
    m_events.clear();
}

void StepTimer::AddLine(const std::string& line, uint64_t now_ms)
{
    if (line.starts_with("FAILED:"))
    {
        if (!m_events.empty())
        {
            m_events.back().step.failed = true;
        }
        return;
    }
    size_t done = 0;
    size_t total = 0;
    Event event;
    event.at = now_ms;
    if (ParseProgress(line, &done, &total))
    {
        event.progress = true;
        event.step.command = Trim(std::string_view(line).substr(line.find(']') + 1));
    }
    else
    {
        const std::vector<std::string_view> words = Words(AfterAnd(line));
        if (words.empty() || !IsTool(Base(words[0])))
        {
            return;
        }
        event.step.command = Trim(AfterAnd(line));
    }
    event.step.label = ShortStep(event.step.command);
    m_events.push_back(std::move(event));
}

void StepTimer::AddPhase(const std::string& label, uint64_t now_ms)
{
    Step step;
    step.label = label;
    step.command = label;
    step.ms = now_ms - m_base;
    m_phases.push_back(std::move(step));
    m_events.clear();
    m_base = now_ms;
}

std::vector<Step> StepTimer::Finish(uint64_t now_ms)
{
    std::vector<Step> steps = m_phases;
    bool progress = false;
    for (const Event& event : m_events)
    {
        progress = progress || event.progress;
    }
    uint64_t previous = m_base;
    for (size_t index = 0; index < m_events.size(); ++index)
    {
        const Event& event = m_events[index];
        if (progress && !event.progress)
        {
            continue;
        }
        Step step = event.step;
        if (progress)
        {
            step.ms = event.at - previous;
            previous = event.at;
        }
        else
        {
            step.ms = (index + 1 < m_events.size() ? m_events[index + 1].at : now_ms) - event.at;
        }
        steps.push_back(std::move(step));
    }
    return steps;
}

void ParseStat(std::string_view text, SystemSample* sample)
{
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = std::min(text.find('\n', start), text.size());
        const std::string_view line = text.substr(start, end - start);
        start = end + 1;
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos)
        {
            continue;
        }
        const std::string_view name = line.substr(0, colon);
        const std::vector<std::string_view> value = Words(line.substr(colon + 1));
        uint64_t number = 0;
        if (value.empty() || !Number(value[0], &number))
        {
            continue;
        }
        if (name == "UptimeMs")
        {
            sample->uptime_ms = number;
        }
        else if (name == "Cpus")
        {
            sample->cpus = number;
        }
        else if (name.starts_with("Cpu") && name.ends_with("BusyMs"))
        {
            sample->busy_ms += number;
        }
    }
}

void ParseDiskStats(std::string_view text, SystemSample* sample)
{
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = std::min(text.find('\n', start), text.size());
        const std::vector<std::string_view> words = Words(text.substr(start, end - start));
        start = end + 1;
        uint64_t sector = 0;
        uint64_t read = 0;
        uint64_t written = 0;
        if (words.size() >= 4 && Number(words[1], &sector) && Number(words[2], &read) &&
            Number(words[3], &written))
        {
            sample->read_bytes += sector * read;
            sample->written_bytes += sector * written;
        }
    }
}

void ParseBatteryText(std::string_view text, SystemSample* sample)
{
    sample->on_battery = -1;
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = std::min(text.find('\n', start), text.size());
        const std::vector<std::string_view> words = Words(text.substr(start, end - start));
        start = end + 1;
        if (words.size() >= 2 && words[0] == "ac")
        {
            sample->on_battery = words[1] == "1" ? 0 : 1;
        }
    }
}

BuildReport MakeReport(const std::string& project, const std::string& config, bool ok,
                       uint64_t total_ms, std::vector<Step> steps, const SystemSample& before,
                       const SystemSample& after)
{
    BuildReport report;
    report.project = Underscored(project);
    report.config = config;
    report.ok = ok;
    report.total_ms = total_ms;
    report.steps = std::move(steps);

    std::vector<size_t> order(report.steps.size());
    for (size_t index = 0; index < order.size(); ++index)
    {
        order[index] = index;
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t left, size_t right)
                     { return report.steps[left].ms > report.steps[right].ms; });
    std::vector<size_t> rank(order.size());
    for (size_t index = 0; index < order.size(); ++index)
    {
        rank[order[index]] = index + 1;
    }

    std::string facts;
    const uint64_t uptime = after.uptime_ms - before.uptime_ms;
    int busy = -1;
    if (after.uptime_ms > before.uptime_ms && after.cpus != 0 && after.busy_ms >= before.busy_ms)
    {
        busy = static_cast<int>(std::min<uint64_t>(100, (after.busy_ms - before.busy_ms) * 100 /
                                                            (uptime * after.cpus)));
        facts += std::to_string(after.cpus) + (after.cpus == 1 ? " CPU, " : " CPUs, ") +
                 std::to_string(busy) + "% busy, ";
    }
    if (after.read_bytes >= before.read_bytes && after.written_bytes >= before.written_bytes &&
        (after.read_bytes != 0 || after.written_bytes != 0))
    {
        facts += Bytes(after.read_bytes - before.read_bytes) + " read, " +
                 Bytes(after.written_bytes - before.written_bytes) + " written, ";
    }
    const int battery = after.on_battery;
    facts += battery < 0 ? "power unknown" : battery == 1 ? "on battery" : "on AC";

    report.summary = "Build times for " + report.project + " (" + config +
                     "): " + FormatSeconds(total_ms) + " in " +
                     std::to_string(report.steps.size()) +
                     (report.steps.size() == 1 ? " step" : " steps") + (ok ? "" : ", failed") +
                     "\n  Machine: " + facts + "\n";
    size_t listed = 0;
    uint64_t rest_ms = 0;
    size_t rest = 0;
    for (size_t index = 0; index < report.steps.size(); ++index)
    {
        const Step& step = report.steps[index];
        if (step.ms < ListedMs && !step.failed && rank[index] > 3)
        {
            rest_ms += step.ms;
            ++rest;
            continue;
        }
        if (listed == MaximumListed)
        {
            rest_ms += step.ms;
            ++rest;
            continue;
        }
        ++listed;
        report.summary += "  " + PadRight(FormatSeconds(step.ms), 9) +
                          PadRight(step.failed ? "FAILED" : "ok", 7) + step.label;
        if (rank[index] <= 3 && step.ms != 0)
        {
            report.summary += "  <- slowest " + std::to_string(rank[index]);
        }
        report.summary += '\n';
    }
    if (rest != 0)
    {
        report.summary += "  " + std::to_string(rest) +
                          (rest == 1 ? " other step: " : " other steps: ") +
                          FormatSeconds(rest_ms) + "\n";
    }

    const Step* slowest = order.empty() ? nullptr : &report.steps[order[0]];
    std::string line =
        "build: " + report.project + " " + config + " total=" + FormatSecondsMs(total_ms) +
        " steps=" + std::to_string(report.steps.size()) + " slowest=" +
        (slowest == nullptr ? "-" : Underscored(slowest->label) + ":" + Tenths(slowest->ms)) +
        " battery=" + (battery < 0 ? "?" : std::to_string(battery));
    if (busy >= 0)
    {
        line += " cpus=" + std::to_string(after.cpus) + " busy=" + std::to_string(busy);
    }
    if (!ok)
    {
        line += " status=failed";
    }
    report.kernel_lines.push_back(line.substr(0, 200));
    size_t slow_lines = 0;
    for (const Step& step : report.steps)
    {
        if (step.ms > SlowStepMs && slow_lines++ < MaximumSlowLines)
        {
            report.kernel_lines.push_back(("build: slow " + Underscored(step.label) + " " +
                                           FormatSecondsMs(step.ms) +
                                           (step.failed ? " status=failed" : " status=ok"))
                                              .substr(0, 200));
        }
    }
    return report;
}

} // namespace FeatherOS::Editor
