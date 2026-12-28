#include "debug_session.h"

#include <algorithm>
#include <chrono>

namespace FeatherOS::Editor
{

namespace
{

std::string Where(const DebugLocation& where)
{
    return where.file + ":" + std::to_string(where.line + 1);
}

std::string ShortWhere(const DebugLocation& where)
{
    const size_t slash = where.file.find_last_of('/');
    return (slash == std::string::npos ? where.file : where.file.substr(slash + 1)) + ":" +
           std::to_string(where.line + 1);
}

} // namespace

DebugSession::DebugSession(Factory factory) : m_factory(std::move(factory)) {}

DebugSession::~DebugSession()
{
    Stop();
    Join();
}

void DebugSession::Join()
{
    if (m_worker.joinable())
    {
        m_worker.join();
    }
}

bool DebugSession::Start(std::string* error)
{
    if (Active())
    {
        *error = "already running";
        return false;
    }
    Join();
    m_backend = m_factory ? m_factory() : nullptr;
    if (m_backend == nullptr)
    {
        *error = "no debugger";
        return false;
    }
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_queue.clear();
        m_stopping = false;
        m_applied.clear();
        const uint64_t generation = m_shared.generation + 1;
        m_shared = Published{};
        m_shared.state = State::Running;
        m_shared.summary = "Running";
        m_shared.generation = generation;
    }
    m_seen = Published{};
    m_seen.generation = 0;
    m_output.clear();
    m_file.clear();
    m_line = 0;
    m_worker = std::thread([this, backend = m_backend.get(), initial = m_breakpoints]
                           { Work(backend, initial); });
    Tick();
    return true;
}

bool DebugSession::Restart(std::string* error)
{
    Stop();
    Join();
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_shared.state = State::Ended;
    }
    m_seen.state = State::Ended;
    return Start(error);
}

void DebugSession::Stop()
{
    if (m_backend == nullptr || !m_worker.joinable())
    {
        return;
    }
    {
        std::lock_guard<std::mutex> guard(m_lock);
        if (m_shared.state == State::Ended)
        {
            return;
        }
        m_stopping = true;
        m_queue.clear();
        Command kill;
        kill.kind = Command::Kind::Kill;
        m_queue.push_back(kill);
    }
    m_backend->Interrupt();
    m_wake.notify_all();
}

void DebugSession::Post(Command command)
{
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_queue.push_back(std::move(command));
    }
    m_wake.notify_all();
}

bool DebugSession::Resume(Command::Kind kind)
{
    if (m_seen.state != State::Stopped)
    {
        return false;
    }
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_shared.state = State::Running;
        m_shared.summary = "Running";
        m_shared.frames.clear();
        m_shared.variables.clear();
        m_shared.registers.clear();
        for (DebugWatch& watch : m_shared.watches)
        {
            watch = DebugWatch{watch.expression, "", "", true, false};
        }
        ++m_shared.generation;
        Command command;
        command.kind = kind;
        m_queue.push_back(command);
    }
    m_wake.notify_all();
    Tick();
    return true;
}

bool DebugSession::Continue()
{
    return Resume(Command::Kind::Continue);
}

bool DebugSession::StepOver()
{
    return Resume(Command::Kind::StepOver);
}

bool DebugSession::StepInto()
{
    return Resume(Command::Kind::StepInto);
}

bool DebugSession::Finish()
{
    return Resume(Command::Kind::Finish);
}

bool DebugSession::RunToCursor(const std::string& file, size_t line)
{
    if (m_seen.state != State::Stopped)
    {
        return false;
    }
    {
        std::lock_guard<std::mutex> guard(m_lock);
        Command command;
        command.kind = Command::Kind::RunTo;
        command.where = {file, line};
        m_queue.push_back(command);
        m_shared.state = State::Running;
        m_shared.summary = "Running";
        m_shared.frames.clear();
        m_shared.variables.clear();
        m_shared.registers.clear();
        ++m_shared.generation;
    }
    m_wake.notify_all();
    Tick();
    return true;
}

void DebugSession::SelectFrame(size_t frame)
{
    if (m_seen.state != State::Stopped || frame >= m_seen.frames.size() || frame == m_seen.selected)
    {
        return;
    }
    Command command;
    command.kind = Command::Kind::Select;
    command.frame = frame;
    Post(command);
}

void DebugSession::SetBreakpoints(std::vector<DebugLocation> breakpoints)
{
    const bool live = m_worker.joinable() && m_seen.state != State::Ended;
    if (live)
    {
        for (const DebugLocation& old : m_breakpoints)
        {
            if (std::find(breakpoints.begin(), breakpoints.end(), old) == breakpoints.end())
            {
                Command command;
                command.kind = Command::Kind::ClearBreakpoint;
                command.where = old;
                Post(command);
            }
        }
        for (const DebugLocation& added : breakpoints)
        {
            if (std::find(m_breakpoints.begin(), m_breakpoints.end(), added) == m_breakpoints.end())
            {
                Command command;
                command.kind = Command::Kind::SetBreakpoint;
                command.where = added;
                Post(command);
            }
        }
    }
    m_breakpoints = std::move(breakpoints);
}

const std::vector<DebugLocation>& DebugSession::Breakpoints() const
{
    return m_breakpoints;
}

bool DebugSession::AddWatch(const std::string& expression)
{
    if (expression.empty() ||
        std::find(m_watches.begin(), m_watches.end(), expression) != m_watches.end())
    {
        return false;
    }
    m_watches.push_back(expression);
    SetWatches(m_watches);
    return true;
}

void DebugSession::RemoveWatch(size_t index)
{
    if (index < m_watches.size())
    {
        std::vector<std::string> next = m_watches;
        next.erase(next.begin() + static_cast<std::ptrdiff_t>(index));
        SetWatches(std::move(next));
    }
}

void DebugSession::SetWatches(std::vector<std::string> expressions)
{
    m_watches = expressions;
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_watch_list = std::move(expressions);
    }
    if (m_seen.state == State::Stopped)
    {
        Command command;
        command.kind = Command::Kind::Watches;
        Post(command);
    }
}

const std::vector<std::string>& DebugSession::WatchExpressions() const
{
    return m_watches;
}

const std::vector<DebugWatch>& DebugSession::WatchValues() const
{
    return m_seen.watches;
}

bool DebugSession::LockBackend(std::unique_lock<std::mutex>* hold)
{
    for (int attempt = 0; attempt < 50; ++attempt)
    {
        *hold = std::unique_lock<std::mutex>(m_backend_lock, std::try_to_lock);
        if (hold->owns_lock())
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

bool DebugSession::Inspect(const std::string& expression, DebugValue* value)
{
    std::unique_lock<std::mutex> hold;
    if (m_backend == nullptr || m_seen.state != State::Stopped || !LockBackend(&hold))
    {
        return false;
    }
    *value = m_backend->Evaluate(m_seen.selected, expression);
    return true;
}

bool DebugSession::Children(const std::string& expression, size_t first, size_t limit,
                            std::vector<DebugValue>* rows, size_t* total)
{
    std::unique_lock<std::mutex> hold;
    if (m_backend == nullptr || m_seen.state != State::Stopped || !LockBackend(&hold))
    {
        return false;
    }
    *rows = m_backend->Children(m_seen.selected, expression, first, limit, total);
    return true;
}

bool DebugSession::Definition(const std::string& name, std::string* file, size_t* line)
{
    std::unique_lock<std::mutex> hold;
    if (m_backend == nullptr || (m_seen.state != State::Stopped && m_seen.state != State::Ended) ||
        !LockBackend(&hold))
    {
        return false;
    }
    size_t at = 0;
    if (!m_backend->Definition(m_seen.state == State::Stopped ? m_seen.selected : 0, name, file,
                               &at) ||
        at == 0)
    {
        return false;
    }
    *line = at - 1;
    return true;
}

std::vector<DebugLocation> DebugSession::Pending() const
{
    std::vector<DebugLocation> pending;
    if (!m_worker.joinable() || (m_seen.state != State::Running && m_seen.state != State::Stopped))
    {
        return pending;
    }
    std::lock_guard<std::mutex> guard(m_lock);
    for (const DebugLocation& wanted : m_breakpoints)
    {
        if (std::find(m_applied.begin(), m_applied.end(), wanted) == m_applied.end())
        {
            pending.push_back(wanted);
        }
    }
    for (const DebugLocation& applied : m_applied)
    {
        if (std::find(m_breakpoints.begin(), m_breakpoints.end(), applied) == m_breakpoints.end())
        {
            pending.push_back(applied);
        }
    }
    return pending;
}

void DebugSession::Applied(const DebugLocation& where, bool applied)
{
    std::lock_guard<std::mutex> guard(m_lock);
    const auto found = std::find(m_applied.begin(), m_applied.end(), where);
    if (applied && found == m_applied.end())
    {
        m_applied.push_back(where);
    }
    else if (!applied && found != m_applied.end())
    {
        m_applied.erase(found);
    }
}

std::vector<DebugWatch> DebugSession::EvaluateWatches(DebugBackend* backend, size_t frame)
{
    std::vector<std::string> list;
    {
        std::lock_guard<std::mutex> guard(m_lock);
        list = m_watch_list;
    }
    std::vector<DebugWatch> rows;
    for (const std::string& expression : list)
    {
        const DebugValue value = backend->Evaluate(frame, expression);
        rows.push_back({expression, value.type, value.value, value.ok, value.expandable});
    }
    return rows;
}

bool DebugSession::SendInput(const std::string& text)
{
    return m_backend != nullptr && m_seen.state != State::Ended && m_seen.state != State::Idle &&
           m_backend->WriteInput(text);
}

void DebugSession::Note(const std::string& text)
{
    if (text.empty())
    {
        return;
    }
    std::lock_guard<std::mutex> guard(m_lock);
    m_shared.notes += text;
    ++m_shared.generation;
}

void DebugSession::SetProblem(const std::string& text)
{
    std::lock_guard<std::mutex> guard(m_lock);
    m_shared.problem = text;
    ++m_shared.generation;
}

void DebugSession::MarkUnverified(const DebugLocation& where, bool unverified)
{
    std::lock_guard<std::mutex> guard(m_lock);
    auto& list = m_shared.unverified;
    const auto found = std::find(list.begin(), list.end(), where);
    if (unverified && found == list.end())
    {
        list.push_back(where);
    }
    else if (!unverified && found != list.end())
    {
        list.erase(found);
    }
    ++m_shared.generation;
}

void DebugSession::PublishStop(DebugBackend* backend, const DebugEvent& event)
{
    Published next;
    bool stopping;
    {
        std::lock_guard<std::mutex> guard(m_lock);
        stopping = m_stopping;
    }
    if (event.Alive())
    {
        next.state = State::Stopped;
        next.frames = backend->Frames();
        next.variables = backend->Variables(0);
        next.registers = backend->Registers();
        next.watches = EvaluateWatches(backend, 0);
        next.summary = event.kind == DebugStop::Breakpoint ? "Stopped at breakpoint"
                       : event.kind == DebugStop::Signal   ? "Stopped by a signal"
                                                           : "Stopped";
    }
    else
    {
        next.state = State::Ended;
        next.exited = event.kind == DebugStop::Exited && !stopping;
        next.status = event.value;
        switch (event.kind)
        {
        case DebugStop::Exited:
            next.summary = "Exited with status " + std::to_string(event.value);
            break;
        case DebugStop::Signaled:
            next.summary = "Terminated by signal " + std::to_string(event.value);
            break;
        case DebugStop::Crashed:
            next.summary = "Crashed";
            break;
        default:
            next.summary = "Program lost";
            break;
        }
        if (stopping)
        {
            next.summary = "Stopped";
        }
    }
    const std::string messages = backend->TakeMessages();
    std::lock_guard<std::mutex> guard(m_lock);
    next.notes = std::move(m_shared.notes);
    next.unverified = std::move(m_shared.unverified);
    next.problem = std::move(m_shared.problem);
    if (!event.Alive() && !messages.empty())
    {
        next.notes += messages;
    }
    next.generation = m_shared.generation + 1;
    next.stops = m_shared.stops + (event.Alive() ? 1 : 0);
    m_shared = std::move(next);
}

void DebugSession::Execute(DebugBackend* backend, const Command& command, bool* alive)
{
    std::string error;
    DebugEvent event;
    switch (command.kind)
    {
    case Command::Kind::SetBreakpoint:
        Applied(command.where, true);
        if (!backend->SetBreakpoint(command.where.file, command.where.line + 1, &error))
        {
            Note("Breakpoint " + Where(command.where) + " not set: " + error + "\n");
            SetProblem("breakpoint " + ShortWhere(command.where) + " not set: " + error);
            MarkUnverified(command.where, true);
        }
        else
        {
            MarkUnverified(command.where, false);
        }
        return;
    case Command::Kind::ClearBreakpoint:
        Applied(command.where, false);
        MarkUnverified(command.where, false);
        backend->ClearBreakpoint(command.where.file, command.where.line + 1);
        return;
    case Command::Kind::Select:
    {
        std::vector<DebugVariable> variables = backend->Variables(command.frame);
        std::vector<DebugWatch> watches = EvaluateWatches(backend, command.frame);
        std::lock_guard<std::mutex> guard(m_lock);
        if (m_shared.state == State::Stopped)
        {
            m_shared.selected = command.frame;
            m_shared.variables = std::move(variables);
            m_shared.watches = std::move(watches);
            ++m_shared.generation;
        }
        return;
    }
    case Command::Kind::Watches:
    {
        size_t frame = 0;
        {
            std::lock_guard<std::mutex> guard(m_lock);
            frame = m_shared.selected;
        }
        std::vector<DebugWatch> watches = EvaluateWatches(backend, frame);
        std::lock_guard<std::mutex> guard(m_lock);
        if (m_shared.state == State::Stopped)
        {
            m_shared.watches = std::move(watches);
            ++m_shared.generation;
        }
        return;
    }
    case Command::Kind::Kill:
        backend->Kill();
        event = {DebugStop::Signaled, 9};
        break;
    case Command::Kind::Continue:
        event = backend->Continue();
        break;
    case Command::Kind::StepOver:
        event = backend->StepOver();
        break;
    case Command::Kind::StepInto:
        event = backend->StepInto();
        break;
    case Command::Kind::Finish:
        event = backend->Finish();
        break;
    case Command::Kind::RunTo:
        event = backend->RunTo(command.where.file, command.where.line + 1, &error);
        if (!error.empty())
        {
            Note(error + "\n");
        }
        break;
    }
    PublishStop(backend, event);
    *alive = event.Alive();
}

// The analysis cannot follow a unique_lock handed to a condition variable.
DebugSession::Command DebugSession::NextCommand() NO_THREAD_SAFETY_ANALYSIS
{
    std::unique_lock<std::mutex> guard(m_lock);
    while (m_queue.empty())
    {
        m_wake.wait(guard);
    }
    Command command = m_queue.front();
    m_queue.pop_front();
    return command;
}

void DebugSession::Work(DebugBackend* backend, const std::vector<DebugLocation>& initial)
{
    std::string error;
    std::unique_lock<std::mutex> use(m_backend_lock);
    if (!backend->Launch(&error))
    {
        Note("Cannot start the program: " + error + "\n");
        SetProblem("cannot start the program: " + error);
        PublishStop(backend, {DebugStop::Lost, 0});
        return;
    }
    const std::string launched = backend->TakeMessages();
    if (!launched.empty())
    {
        Note(launched);
        const size_t at = launched.find("no debug info");
        if (at != std::string::npos)
        {
            SetProblem(launched.substr(at, launched.find('\n', at) - at));
        }
    }
    size_t unset = 0;
    for (const DebugLocation& where : initial)
    {
        Applied(where, true);
        if (!backend->SetBreakpoint(where.file, where.line + 1, &error))
        {
            ++unset;
            Note("Breakpoint " + Where(where) + " not set: " + error + "\n");
            SetProblem("breakpoint " + ShortWhere(where) + " not set: " + error);
            MarkUnverified(where, true);
        }
    }
    Note(initial.empty() ? std::string("No breakpoints set\n")
                         : std::to_string(initial.size() - unset) + " of " +
                               std::to_string(initial.size()) + " breakpoints set\n");
    const DebugEvent first = backend->Run();
    PublishStop(backend, first);
    bool alive = first.Alive();
    use.unlock();
    while (alive)
    {
        const Command command = NextCommand();
        use.lock();
        Execute(backend, command, &alive);
        use.unlock();
    }
}

bool DebugSession::Tick()
{
    std::string fresh_output = m_backend != nullptr ? m_backend->TakeOutput() : std::string();
    bool changed = !fresh_output.empty();
    {
        std::lock_guard<std::mutex> guard(m_lock);
        if (m_shared.generation != m_seen.generation)
        {
            m_output += m_shared.notes;
            m_shared.notes.clear();
            m_seen = m_shared;
            changed = true;
        }
    }
    if (!fresh_output.empty())
    {
        m_output += fresh_output;
    }
    if (changed)
    {
        if (m_output.size() > 1 << 20)
        {
            m_output.erase(0, m_output.size() - (1 << 19));
        }
        m_file.clear();
        m_line = 0;
        if (m_seen.selected < m_seen.frames.size())
        {
            const DebugFrame& frame = m_seen.frames[m_seen.selected];
            m_file = frame.file;
            m_line = frame.line > 0 ? frame.line - 1 : 0;
        }
    }
    return changed;
}

DebugSession::State DebugSession::GetState() const
{
    return m_seen.state;
}

bool DebugSession::Active() const
{
    return m_seen.state == State::Running || m_seen.state == State::Stopped;
}

const std::vector<DebugFrame>& DebugSession::Frames() const
{
    return m_seen.frames;
}

size_t DebugSession::SelectedFrame() const
{
    return m_seen.selected;
}

const std::vector<DebugVariable>& DebugSession::Variables() const
{
    return m_seen.variables;
}

const std::vector<DebugRegister>& DebugSession::Registers() const
{
    return m_seen.registers;
}

const std::string& DebugSession::CurrentFile() const
{
    return m_file;
}

size_t DebugSession::CurrentLine() const
{
    return m_line;
}

const std::string& DebugSession::Output() const
{
    return m_output;
}

const std::string& DebugSession::Summary() const
{
    return m_seen.summary;
}

const std::string& DebugSession::Problem() const
{
    return m_seen.problem;
}

const std::vector<DebugLocation>& DebugSession::Unverified() const
{
    return m_seen.unverified;
}

bool DebugSession::Exited() const
{
    return m_seen.exited;
}

uint64_t DebugSession::ExitStatus() const
{
    return m_seen.status;
}

uint64_t DebugSession::Generation() const
{
    return m_seen.generation;
}

uint64_t DebugSession::StopSerial() const
{
    return m_seen.stops;
}

} // namespace FeatherOS::Editor
