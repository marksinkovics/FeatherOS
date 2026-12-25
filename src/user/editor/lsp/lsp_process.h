#ifndef FEATHEROS_USER_EDITOR_LSP_LSP_PROCESS_H
#define FEATHEROS_USER_EDITOR_LSP_LSP_PROCESS_H

#include <stddef.h>
#include <sys/types.h>

#include "lsp_channel.h"

#include <string>
#include <vector>

namespace FeatherOS::Editor::Lsp
{

// A child with pipes on all three standard streams, driven from a timer: Pump moves what fits
// in either direction and never waits. Standard error is kept apart from standard output, which
// carries the protocol.
class LspProcess : public LspChannel
{
public:
    static constexpr size_t LogLimit = 16 * 1024;

    LspProcess() = default;
    LspProcess(const LspProcess&) = delete;
    LspProcess& operator=(const LspProcess&) = delete;
    ~LspProcess() override;

    bool Start(const std::vector<std::string>& argv, const std::string& directory,
               const std::vector<std::string>& environment, std::string* error);
    void Write(const std::string& bytes) override;
    // Writes the queue, reads both streams and reaps the child; true while it runs.
    bool Pump() override;
    // Takes what standard output delivered so far.
    std::string TakeOutput() override;
    const std::string& Log() const;
    // Closes the child's input after the queue is written.
    void CloseInput() override;
    bool Running() const override;
    // -1 for a child that was killed or did not exit normally.
    int ExitStatus() const;
    void Kill() override;

private:
    void Flush();
    void Read(int descriptor, std::string* into, size_t limit);
    void CloseAll();
    void KillChild();

    int m_input = -1;
    int m_output = -1;
    int m_errors = -1;
    pid_t m_child = 0;
    int m_status = -1;
    bool m_close_input = false;
    std::string m_queue;
    std::string m_received;
    std::string m_log;
};

} // namespace FeatherOS::Editor::Lsp

#endif
