#ifndef FEATHEROS_USER_EDITOR_LSP_LSP_CLIENT_H
#define FEATHEROS_USER_EDITOR_LSP_LSP_CLIENT_H

#include "json.h"
#include "json_rpc.h"
#include "lsp_channel.h"

#include <stdint.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Editor::Lsp
{

// The protocol state machine over a channel, driven by Tick from a timer. Messages sent before
// the server answers `initialize` wait and go out in order once it is Ready.
class LspClient
{
public:
    enum class State
    {
        Stopped,
        Initialising,
        Ready,
        ShuttingDown,
        Failed,
    };

    // `error` is null for a result.
    using ResponseFn = std::function<void(const Json& result, const Json* error)>;
    using NotificationFn = std::function<void(const std::string& method, const Json& params)>;

    static constexpr uint64_t ShutdownGraceMs = 2000;

    // `root` is a file path; it is sent as a file URI.
    bool Start(std::unique_ptr<LspChannel> channel, const std::string& root, const Json& options,
               uint64_t now_ms);
    uint64_t Request(const std::string& method, Json params, ResponseFn done);
    void Notify(const std::string& method, Json params);
    // `$/cancelRequest`; the callback is dropped.
    void Cancel(uint64_t id);
    void SetNotificationHandler(NotificationFn handler);
    // Sends `shutdown`, then `exit` once it is answered; the server is killed after the grace time.
    void Shutdown(uint64_t now_ms);
    // Pumps the channel and handles what arrived; true when the state changed.
    bool Tick(uint64_t now_ms);

    State GetState() const;
    const std::string& Error() const;
    // The server's capabilities from the `initialize` result.
    const Json& Capabilities() const;

private:
    void Send(const Json& message);
    void Handle(const std::string& body);
    void Fail(const std::string& why);
    void OnInitialized(const Json& result, const Json* error);

    std::unique_ptr<LspChannel> m_channel;
    FrameReader m_reader;
    State m_state = State::Stopped;
    std::string m_error;
    uint64_t m_next_id = 1;
    std::map<uint64_t, ResponseFn> m_pending;
    std::vector<Json> m_waiting;
    NotificationFn m_notification;
    Json m_capabilities;
    uint64_t m_kill_at = 0;
};

// `file:///path` with the bytes outside the URI-safe set percent-encoded, and back.
std::string PathToUri(const std::string& path);
std::string UriToPath(const std::string& uri);

} // namespace FeatherOS::Editor::Lsp

#endif
