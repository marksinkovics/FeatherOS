#ifndef FEATHEROS_APPS_TERMINAL_SYSTEM_PTY_H
#define FEATHEROS_APPS_TERMINAL_SYSTEM_PTY_H

#include <sys/types.h>

#include <string>
#include <vector>

#include "user/apps/terminal/session.h"

namespace FeatherOS::Apps::Terminal
{

// A pseudo-terminal of the system with a shell (or `run`) spawned on its slave in its own session.
class SystemPty final : public Pty
{
public:
    ~SystemPty() override;

    // `cwd` is the working folder of the child, null for the home folder; the caller's own working
    // folder is unchanged. `run` replaces the shell when not empty.
    bool Start(uint32_t rows, uint32_t columns, const char* cwd = nullptr,
               const std::vector<std::string>& run = {});
    int Master() const;

    Io Read(char* buffer, size_t capacity, size_t* count) override;
    Io Write(const char* bytes, size_t length, size_t* count) override;
    void SetSize(uint32_t rows, uint32_t columns) override;
    int64_t ForegroundGroup() override;
    int64_t ShellGroup() override;
    std::string ForegroundName() override;
    bool Poll(int* status) override;

private:
    int m_master = -1;
    pid_t m_child = 0;
    int64_t m_foreground = 0;
    bool m_reaped = false;

    bool Spawn(int slave, const char* cwd, const std::vector<std::string>& run);
};

} // namespace FeatherOS::Apps::Terminal

#endif
