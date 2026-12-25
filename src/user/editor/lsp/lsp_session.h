#ifndef FEATHEROS_USER_EDITOR_LSP_LSP_SESSION_H
#define FEATHEROS_USER_EDITOR_LSP_LSP_SESSION_H

#include "../builder.h"
#include "../diagnostics.h"
#include "../lexer.h"
#include "lsp_client.h"

#include <stdint.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Editor::Lsp
{

constexpr const char* ClangdProgram = "/opt/bin/clangd";
// The toolrun link that starts clangd under its page limit.
constexpr const char* ClangdLauncher = "/opt/dev/clangd";

struct CompileFlags
{
    std::string directory;
    std::vector<std::string> command;
};

// The project's compile_commands.json entry for `path` (in `folder` or `folder`/build), else
// the default clang or clang++ command. The driver is always an absolute /opt/bin path: clangd
// finds clang.cfg, with the SDK include paths, beside it.
CompileFlags FlagsFor(Language language, const std::string& path, const std::string& folder,
                      const ReadFn& read_all, const ExistsFn& exists);

// The editor's side of one language server for one project folder: starts it on the first C or
// C++ file, keeps its copy of every open file in step, and turns publishDiagnostics into
// Diagnostic lists. Everything runs from Tick.
class LspSession
{
public:
    static constexpr int MaxRestarts = 3;

    using ChannelFactory =
        std::function<std::unique_ptr<LspChannel>(const std::string& folder, std::string* error)>;
    using DiagnosticsFn =
        std::function<void(const std::string& path, std::vector<Diagnostic> found)>;

    LspSession(ReadFn read_all, ExistsFn exists);

    // Replaces the process start (tests).
    void SetChannelFactory(ChannelFactory factory);
    void SetDiagnosticsHandler(DiagnosticsFn handler);
    void SetEnabled(bool enabled);
    // A new folder stops the server; the next Open starts one there.
    void SetFolder(const std::string& folder, uint64_t now_ms);

    // False when this file is not served: another language, no folder, the server missing or
    // switched off.
    bool Serves(Language language) const;
    void Open(const std::string& path, Language language, const std::string& text, uint64_t now_ms);
    void Change(const std::string& path, const std::string& text);
    void Save(const std::string& path);
    void Close(const std::string& path);
    void Tick(uint64_t now_ms);
    void Stop(uint64_t now_ms);

    // Ready and the file is open: its diagnostics come from the server.
    bool Covers(const std::string& path) const;
    // A server process is alive: the caller keeps its timer running to hear from it.
    bool Busy() const;
    LspClient::State GetState() const;
    // "Language server: Ready", "...: Starting", "...: Failed (why)"; empty when off.
    std::string StatusText() const;

    // `path` of `uri` with its diagnostics converted; empty path for a malformed message.
    static std::string ConvertDiagnostics(const Json& params, const std::string& text,
                                          std::vector<Diagnostic>* out);

private:
    struct Document
    {
        Language language = Language::Plain;
        std::string text;
        int64_t version = 0;
    };

    bool StartServer(uint64_t now_ms);
    void SendOpen(const std::string& path, Document& document);
    void OnNotification(const std::string& method, const Json& params);

    ReadFn m_read;
    ExistsFn m_exists;
    ChannelFactory m_factory;
    DiagnosticsFn m_diagnostics;
    LspClient m_client;
    std::string m_folder;
    std::string m_error;
    std::map<std::string, Document> m_documents;
    bool m_enabled = true;
    bool m_started = false;
    int m_restarts = 0;
};

} // namespace FeatherOS::Editor::Lsp

#endif
