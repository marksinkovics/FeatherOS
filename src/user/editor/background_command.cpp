#include "background_command.h"

namespace FeatherOS::Editor
{

bool BackgroundCommand::Start(const std::vector<std::string>& argv, const std::string& directory,
                              uint64_t now_ms, uint64_t timeout_ms)
{
    Cancel();
    ++m_generation;
    m_output.clear();
    m_error.clear();
    m_status = -1;
    m_process = std::make_unique<ProcessRun>();
    if (!m_process->Start(argv, directory, ToolEnvironment(), &m_error))
    {
        m_process.reset();
        m_state = State::Failed;
        return false;
    }
    m_deadline = now_ms + timeout_ms;
    m_state = State::Running;
    return true;
}

void BackgroundCommand::Cancel()
{
    m_process.reset();
    m_output.clear();
    m_state = State::Idle;
}

bool BackgroundCommand::Tick(uint64_t now_ms)
{
    if (m_state != State::Running)
    {
        return false;
    }
    std::string chunk;
    const bool running = m_process->Poll(&chunk);
    if (m_output.size() < OutputLimit)
    {
        m_output.append(chunk, 0, OutputLimit - m_output.size());
    }
    if (running)
    {
        if (now_ms < m_deadline)
        {
            return false;
        }
        m_process->Kill();
        m_error = "timed out";
        m_state = State::Failed;
        m_process.reset();
        return true;
    }
    m_status = m_process->ExitStatus();
    m_process.reset();
    m_state = State::Done;
    return true;
}

BackgroundCommand::State BackgroundCommand::GetState() const
{
    return m_state;
}

bool BackgroundCommand::Running() const
{
    return m_state == State::Running;
}

const std::string& BackgroundCommand::Output() const
{
    return m_output;
}

int BackgroundCommand::ExitStatus() const
{
    return m_status;
}

const std::string& BackgroundCommand::Error() const
{
    return m_error;
}

uint64_t BackgroundCommand::Generation() const
{
    return m_generation;
}

} // namespace FeatherOS::Editor
