#ifndef FEATHEROS_USER_EDITOR_PROCESS_RUN_H
#define FEATHEROS_USER_EDITOR_PROCESS_RUN_H

#include <stdint.h>
#include <sys/types.h>

#include <string>
#include <vector>

namespace FeatherOS::Editor
{

// The caller's environment with `/opt/dev:/opt/bin` appended to PATH when missing.
std::vector<std::string> ToolEnvironment();

// One child with its standard output and error read through a non-blocking pipe, so the caller
// polls from a timer and never waits. argv[0] is searched in PATH.
class ProcessRun
{
public:
    ProcessRun() = default;
    ProcessRun(const ProcessRun&) = delete;
    ProcessRun& operator=(const ProcessRun&) = delete;
    ~ProcessRun();

    // `directory` becomes the child's working directory; `environment` (NAME=value) replaces the
    // caller's when not empty. On failure `*error` says why.
    bool Start(const std::vector<std::string>& argv, const std::string& directory,
               const std::vector<std::string>& environment, std::string* error);
    // Appends what the child wrote to `*output`; true while the child runs.
    bool Poll(std::string* output);
    bool Running() const;
    // The exit status, or -1 for a child that was killed or did not exit normally.
    int ExitStatus() const;
    // The signal that killed the child, or 0.
    int TermSignal() const;
    void Kill();

private:
    void Drain(std::string* output);
    void Close();

    int m_output = -1;
    pid_t m_child = 0;
    int m_status = -1;
    int m_signal = 0;
};

} // namespace FeatherOS::Editor

#endif
