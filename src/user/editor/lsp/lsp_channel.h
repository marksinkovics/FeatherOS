#ifndef FEATHEROS_USER_EDITOR_LSP_LSP_CHANNEL_H
#define FEATHEROS_USER_EDITOR_LSP_LSP_CHANNEL_H

#include <string>

namespace FeatherOS::Editor::Lsp
{

// The two byte streams to a language server; LspProcess is the real one, tests use a fake.
class LspChannel
{
public:
    virtual ~LspChannel() = default;
    virtual void Write(const std::string& bytes) = 0;
    // Moves what fits in either direction without waiting; true while the server runs.
    virtual bool Pump() = 0;
    virtual std::string TakeOutput() = 0;
    virtual void CloseInput() = 0;
    virtual bool Running() const = 0;
    virtual void Kill() = 0;
};

} // namespace FeatherOS::Editor::Lsp

#endif
