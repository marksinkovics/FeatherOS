#ifndef FEATHEROS_USER_EDITOR_BACKGROUND_COMMAND_H
#define FEATHEROS_USER_EDITOR_BACKGROUND_COMMAND_H

#include "process_run.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Editor
{

// One short command run off the UI thread: the caller polls Tick from a timer. Starting a new
// command kills the running one, and its output is dropped.
class BackgroundCommand
{
public:
    static constexpr size_t OutputLimit = 256 * 1024;

    enum class State
    {
        Idle,
        Running,
        Done,
        Failed,
    };

    // False with Error() set when the program cannot start.
    bool Start(const std::vector<std::string>& argv, const std::string& directory, uint64_t now_ms,
               uint64_t timeout_ms);
    void Cancel();
    // True when the command ended during this call.
    bool Tick(uint64_t now_ms);

    State GetState() const;
    bool Running() const;
    const std::string& Output() const;
    // The exit status, -1 when killed or timed out.
    int ExitStatus() const;
    const std::string& Error() const;
    // Bumped by every start.
    uint64_t Generation() const;

private:
    std::unique_ptr<ProcessRun> m_process;
    State m_state = State::Idle;
    std::string m_output;
    std::string m_error;
    int m_status = -1;
    uint64_t m_deadline = 0;
    uint64_t m_generation = 0;
};

} // namespace FeatherOS::Editor

#endif
