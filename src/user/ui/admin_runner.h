#ifndef FEATHEROS_USER_UI_ADMIN_RUNNER_H
#define FEATHEROS_USER_UI_ADMIN_RUNNER_H

#include "user/desktop/session/password_feed.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

struct AdminResult
{
    bool ok = false;
    // On failure sudo's or the program's first line, printable ASCII and bounded.
    std::string line;
};

constexpr size_t AdminLineLimit = 120;
constexpr size_t AdminOutputLimit = 512;

// `status` is the exit status, or -1 when the program did not start, was killed or timed out.
AdminResult AdminConclude(int status, std::string_view output);

// A program with the password on its standard input and its output read back. Start sends the feed
// and forgets it, whether it worked or not.
class AdminRunner
{
public:
    virtual ~AdminRunner() = default;
    virtual bool Start(const std::vector<std::string>& argv,
                       Desktop::Session::PasswordFeed& feed) = 0;
    // False while the program runs; true once it ended, with its status and at most
    // AdminOutputLimit bytes of output.
    virtual bool Finished(int* status, std::string* output) = 0;
    // Ends a program still running and drops what it said.
    virtual void Cancel() = 0;

protected:
    AdminRunner() = default;
    AdminRunner(const AdminRunner&) = default;
    AdminRunner& operator=(const AdminRunner&) = default;
};

// posix_spawn with two pipes; the program gets TimeoutMs to end. Not for tests that need the
// real /system/sudo: they give it another program.
class SystemAdminRunner final : public AdminRunner
{
public:
    static constexpr uint32_t TimeoutMs = 15000;

    explicit SystemAdminRunner(uint32_t timeout_ms = TimeoutMs);
    SystemAdminRunner(const SystemAdminRunner&) = delete;
    SystemAdminRunner& operator=(const SystemAdminRunner&) = delete;
    ~SystemAdminRunner() override;

    bool Start(const std::vector<std::string>& argv, Desktop::Session::PasswordFeed& feed) override;
    bool Finished(int* status, std::string* output) override;
    void Cancel() override;

private:
    void Drain();
    void Close();

    uint32_t m_timeout_ms;
    int m_output = -1;
    int m_child = 0;
    uint64_t m_deadline_ms = 0;
    std::string m_text;
};

} // namespace FeatherOS::UI

#endif
