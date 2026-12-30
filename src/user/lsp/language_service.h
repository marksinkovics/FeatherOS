#ifndef FEATHEROS_USER_LSP_LANGUAGE_SERVICE_H
#define FEATHEROS_USER_LSP_LANGUAGE_SERVICE_H

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Lsp
{

// Lines and columns are 1-based and count bytes of the file's UTF-8 text; a service converts
// to its protocol's units.
enum class Severity
{
    Error = 1,
    Warning = 2,
    Information = 3,
    Hint = 4,
};

struct Diagnostic
{
    std::string path;
    int line = 1;
    int column = 1;
    Severity severity = Severity::Error;
    std::string message;
};

struct CompletionItem
{
    std::string label;
    std::string detail;
    // What replaces the word before the caret.
    std::string insert_text;
    int kind = 0;
};

struct Location
{
    std::string path;
    int line = 1;
    int column = 1;
    int end_line = 1;
    int end_column = 1;
};

enum class ServiceState
{
    Off,
    Starting,
    Ready,
    Restarting,
    Failed,
};

enum class RequestStatus
{
    Ok,
    // No answer within the request's time; the server was told to drop it.
    TimedOut,
    // No server, or it ended before it answered.
    Unavailable,
    Error,
};

// A language server seen from an editor. Nothing here blocks: every call returns at once,
// answers arrive from Tick on the caller's timer, and a callback runs exactly once per request.
// A Swift service implements the same interface.
class LanguageService
{
public:
    using DiagnosticsFn = std::function<void(const std::string& path, std::vector<Diagnostic>)>;
    using CompletionFn = std::function<void(RequestStatus, std::vector<CompletionItem>)>;
    // Plain text, empty when there is nothing under the caret.
    using HoverFn = std::function<void(RequestStatus, std::string)>;
    using LocationsFn = std::function<void(RequestStatus, std::vector<Location>)>;

    virtual ~LanguageService() = default;

    virtual void SetDiagnosticsHandler(DiagnosticsFn handler) = 0;

    // False when this service cannot run here (no server program, switched off).
    virtual bool Available() const = 0;
    virtual void Start(const std::string& folder, uint64_t now_ms) = 0;
    virtual void Stop(uint64_t now_ms) = 0;

    virtual void Open(const std::string& path, const std::string& language_id,
                      const std::string& text) = 0;
    virtual void Change(const std::string& path, const std::string& text) = 0;
    virtual void Save(const std::string& path) = 0;
    virtual void Close(const std::string& path) = 0;

    // Each returns an id for Cancel, or 0 when the request was answered at once with
    // Unavailable.
    virtual uint64_t Complete(const std::string& path, int line, int column, CompletionFn done) = 0;
    virtual uint64_t Hover(const std::string& path, int line, int column, HoverFn done) = 0;
    virtual uint64_t Definition(const std::string& path, int line, int column,
                                LocationsFn done) = 0;
    // Drops the callback without calling it.
    virtual void Cancel(uint64_t id) = 0;

    virtual void Tick(uint64_t now_ms) = 0;

    virtual ServiceState State() const = 0;
    // "Language server: Ready" and so on; empty when off.
    virtual std::string StatusText() const = 0;
};

} // namespace FeatherOS::Lsp

#endif
