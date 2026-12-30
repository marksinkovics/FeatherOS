#ifndef FEATHEROS_USER_LSP_CLANGD_SERVICE_H
#define FEATHEROS_USER_LSP_CLANGD_SERVICE_H

#include "../editor/lsp/lsp_client.h"
#include "clang_flags.h"
#include "language_service.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Lsp
{

constexpr const char* ClangdBinary = "/opt/bin/clangd";
// The toolrun link that starts clangd under its page limit (98304 pages).
constexpr const char* ClangdLauncher = "/opt/dev/clangd";

// clangd over the editor's LspClient. Restarts the server once after a crash or a malformed
// stream; after the second failure it stays Failed and every request answers Unavailable.
class ClangdService : public LanguageService
{
public:
    static constexpr int MaxRestarts = 1;
    static constexpr uint64_t CompletionTimeoutMs = 8000;
    static constexpr uint64_t HoverTimeoutMs = 8000;
    static constexpr uint64_t DefinitionTimeoutMs = 15000;

    using ChannelFactory = std::function<std::unique_ptr<Editor::Lsp::LspChannel>(
        const std::string& folder, const std::vector<std::string>& extra_arguments,
        std::string* error)>;

    ClangdService(ReadFn read, ExistsFn exists, WriteFn write);

    // Tests replace the process start.
    void SetChannelFactory(ChannelFactory factory);
    void SetBuildFolder(const std::string& name);
    void SetToolchain(const ToolchainFlags& flags);

    void SetDiagnosticsHandler(DiagnosticsFn handler) override;
    bool Available() const override;
    void Start(const std::string& folder, uint64_t now_ms) override;
    void Stop(uint64_t now_ms) override;
    void Open(const std::string& path, const std::string& language_id,
              const std::string& text) override;
    void Change(const std::string& path, const std::string& text) override;
    void Save(const std::string& path) override;
    void Close(const std::string& path) override;
    uint64_t Complete(const std::string& path, int line, int column, CompletionFn done) override;
    uint64_t Hover(const std::string& path, int line, int column, HoverFn done) override;
    uint64_t Definition(const std::string& path, int line, int column, LocationsFn done) override;
    void Cancel(uint64_t id) override;
    void Tick(uint64_t now_ms) override;
    ServiceState State() const override;
    std::string StatusText() const override;

    // Text of a `textDocument/hover` result without markdown fences.
    static std::string HoverText(const Editor::Lsp::Json& result);
    static std::vector<Location> ParseLocations(const Editor::Lsp::Json& result);
    static std::vector<CompletionItem> ParseCompletion(const Editor::Lsp::Json& result);
    static std::vector<Diagnostic> ParseDiagnostics(const Editor::Lsp::Json& params,
                                                    const std::string& text, std::string* path);

private:
    struct Document
    {
        std::string language_id;
        std::string text;
        int64_t version = 1;
    };
    struct Pending
    {
        uint64_t client_id = 0;
        uint64_t deadline = 0;
        // Called with no result when the request cannot be answered.
        std::function<void(RequestStatus)> fail;
    };

    bool Launch(uint64_t now_ms);
    void SendOpen(const std::string& path, const Document& document);
    void FailPending(RequestStatus status);
    uint64_t Issue(const std::string& method, const std::string& path, int line, int column,
                   uint64_t timeout_ms,
                   std::function<void(const Editor::Lsp::Json&, const Editor::Lsp::Json*)> parse,
                   std::function<void(RequestStatus)> fail);
    void OnNotification(const std::string& method, const Editor::Lsp::Json& params);

    ReadFn m_read;
    ExistsFn m_exists;
    WriteFn m_write;
    ChannelFactory m_factory;
    DiagnosticsFn m_diagnostics;
    Editor::Lsp::LspClient m_client;
    ToolchainFlags m_toolchain;
    std::string m_build_folder;
    std::string m_folder;
    std::string m_error;
    std::map<std::string, Document> m_documents;
    std::map<uint64_t, Pending> m_pending;
    uint64_t m_now = 0;
    uint64_t m_next_id = 1;
    int m_restarts = 0;
    bool m_wanted = false;
    bool m_restarting = false;
};

} // namespace FeatherOS::Lsp

#endif
