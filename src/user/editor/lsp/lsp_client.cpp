#include "lsp_client.h"

#include <ctype.h>
#include <stdio.h>
#include <unistd.h>

namespace FeatherOS::Editor::Lsp
{

namespace
{

constexpr int MethodNotFound = -32601;

int HexValue(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

Json Envelope()
{
    Json message = Json::Object();
    message.Set("jsonrpc", "2.0");
    return message;
}

} // namespace

std::string PathToUri(const std::string& path)
{
    std::string uri = "file://";
    for (const char raw : path)
    {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || c == '/')
        {
            uri.push_back(raw);
        }
        else
        {
            char escape[4];
            snprintf(escape, sizeof(escape), "%%%02X", c);
            uri += escape;
        }
    }
    return uri;
}

std::string UriToPath(const std::string& uri)
{
    std::string text = uri.compare(0, 7, "file://") == 0 ? uri.substr(7) : uri;
    std::string path;
    for (size_t at = 0; at < text.size(); ++at)
    {
        if (text[at] == '%' && at + 2 < text.size() && HexValue(text[at + 1]) >= 0 &&
            HexValue(text[at + 2]) >= 0)
        {
            path.push_back(static_cast<char>(HexValue(text[at + 1]) * 16 + HexValue(text[at + 2])));
            at += 2;
        }
        else
        {
            path.push_back(text[at]);
        }
    }
    return path;
}

bool LspClient::Start(std::unique_ptr<LspChannel> channel, const std::string& root,
                      const Json& options, uint64_t now_ms)
{
    (void)now_ms;
    if (m_state == State::Initialising || m_state == State::Ready ||
        m_state == State::ShuttingDown || channel == nullptr)
    {
        return false;
    }
    m_channel = std::move(channel);
    m_reader = FrameReader();
    m_pending.clear();
    m_waiting.clear();
    m_error.clear();
    m_capabilities = Json();
    m_next_id = 1;
    m_state = State::Initialising;

    Json completion = Json::Object();
    Json item = Json::Object();
    item.Set("snippetSupport", false);
    completion.Set("completionItem", std::move(item));
    Json text_document = Json::Object();
    text_document.Set("completion", std::move(completion));
    text_document.Set("publishDiagnostics", Json::Object());
    Json capabilities = Json::Object();
    capabilities.Set("textDocument", std::move(text_document));

    Json params = Json::Object();
    params.Set("processId", static_cast<int64_t>(getpid()));
    params.Set("rootUri", root.empty() ? Json() : Json(PathToUri(root)));
    params.Set("capabilities", std::move(capabilities));
    if (options.IsObject())
    {
        params.Set("initializationOptions", options);
    }
    Json message = Envelope();
    message.Set("id", static_cast<int64_t>(m_next_id));
    message.Set("method", "initialize");
    message.Set("params", std::move(params));
    m_pending[m_next_id++] = [this](const Json& result, const Json* error)
    { OnInitialized(result, error); };
    Send(message);
    return true;
}

void LspClient::Send(const Json& message)
{
    m_channel->Write(Frame(message.Dump()));
}

uint64_t LspClient::Request(const std::string& method, Json params, ResponseFn done)
{
    if (m_state != State::Initialising && m_state != State::Ready)
    {
        return 0;
    }
    const uint64_t id = m_next_id++;
    Json message = Envelope();
    message.Set("id", static_cast<int64_t>(id));
    message.Set("method", method);
    if (!params.IsNull())
    {
        message.Set("params", std::move(params));
    }
    m_pending[id] = std::move(done);
    if (m_state == State::Ready)
    {
        Send(message);
    }
    else
    {
        m_waiting.push_back(std::move(message));
    }
    return id;
}

void LspClient::Notify(const std::string& method, Json params)
{
    if (m_state != State::Initialising && m_state != State::Ready)
    {
        return;
    }
    Json message = Envelope();
    message.Set("method", method);
    if (!params.IsNull())
    {
        message.Set("params", std::move(params));
    }
    if (m_state == State::Ready)
    {
        Send(message);
    }
    else
    {
        m_waiting.push_back(std::move(message));
    }
}

void LspClient::Cancel(uint64_t id)
{
    if (m_pending.erase(id) == 0)
    {
        return;
    }
    Json params = Json::Object();
    params.Set("id", static_cast<int64_t>(id));
    Notify("$/cancelRequest", std::move(params));
}

void LspClient::SetNotificationHandler(NotificationFn handler)
{
    m_notification = std::move(handler);
}

void LspClient::Shutdown(uint64_t now_ms)
{
    if (m_state == State::Initialising)
    {
        m_channel->Kill();
        m_state = State::ShuttingDown;
        m_kill_at = now_ms;
        return;
    }
    if (m_state != State::Ready)
    {
        return;
    }
    Request("shutdown", Json(),
            [this](const Json&, const Json*)
            {
                Json exit = Envelope();
                exit.Set("method", "exit");
                Send(exit);
                m_channel->CloseInput();
            });
    m_state = State::ShuttingDown;
    m_kill_at = now_ms + ShutdownGraceMs;
}

void LspClient::OnInitialized(const Json& result, const Json* error)
{
    if (error != nullptr || !result.IsObject())
    {
        const Json* text = error != nullptr ? error->Find("message") : nullptr;
        Fail("initialize failed: " +
             (text != nullptr ? text->AsString() : std::string("no result")));
        return;
    }
    const Json* capabilities = result.Find("capabilities");
    m_capabilities = capabilities != nullptr ? *capabilities : Json::Object();
    Json initialized = Envelope();
    initialized.Set("method", "initialized");
    initialized.Set("params", Json::Object());
    Send(initialized);
    m_state = State::Ready;
    std::vector<Json> waiting;
    waiting.swap(m_waiting);
    for (const Json& message : waiting)
    {
        Send(message);
    }
}

void LspClient::Fail(const std::string& why)
{
    m_error = why;
    m_state = State::Failed;
    m_pending.clear();
    m_waiting.clear();
    if (m_channel != nullptr)
    {
        m_channel->Kill();
    }
}

void LspClient::Handle(const std::string& body)
{
    Json message;
    if (!Json::Parse(body, &message) || !message.IsObject())
    {
        return;
    }
    const Json* method = message.Find("method");
    const Json* id = message.Find("id");
    if (method != nullptr && method->IsString())
    {
        const Json* params = message.Find("params");
        const Json none;
        if (id == nullptr)
        {
            if (m_notification)
            {
                m_notification(method->AsString(), params != nullptr ? *params : none);
            }
            return;
        }
        Json reply = Envelope();
        reply.Set("id", *id);
        if (method->AsString() == "client/registerCapability" ||
            method->AsString() == "client/unregisterCapability" ||
            method->AsString() == "window/workDoneProgress/create")
        {
            reply.Set("result", Json());
        }
        else
        {
            Json error = Json::Object();
            error.Set("code", MethodNotFound);
            error.Set("message", "method not found");
            reply.Set("error", std::move(error));
        }
        Send(reply);
        return;
    }
    if (id == nullptr || !id->IsNumber())
    {
        return;
    }
    const auto entry = m_pending.find(static_cast<uint64_t>(id->AsInt()));
    if (entry == m_pending.end())
    {
        return;
    }
    ResponseFn done = std::move(entry->second);
    m_pending.erase(entry);
    const Json* error = message.Find("error");
    const Json* result = message.Find("result");
    const Json none;
    if (done)
    {
        done(result != nullptr ? *result : none, error);
    }
}

bool LspClient::Tick(uint64_t now_ms)
{
    if (m_channel == nullptr || m_state == State::Stopped)
    {
        return false;
    }
    if (m_state == State::Failed)
    {
        if (!m_channel->Pump())
        {
            m_channel.reset();
        }
        return false;
    }
    const State before = m_state;
    const bool running = m_channel->Pump();
    const std::string received = m_channel->TakeOutput();
    m_reader.Append(received.data(), received.size());
    std::string body;
    while (m_state != State::Failed && m_reader.Next(&body))
    {
        Handle(body);
    }
    if (m_reader.Broken() && m_state != State::Failed)
    {
        Fail("the server sent a malformed message");
    }
    if (!running && m_state != State::Failed)
    {
        if (m_state == State::ShuttingDown)
        {
            m_state = State::Stopped;
        }
        else
        {
            Fail("the server exited");
        }
    }
    if (m_state == State::ShuttingDown && now_ms >= m_kill_at)
    {
        m_channel->Kill();
    }
    return m_state != before;
}

LspClient::State LspClient::GetState() const
{
    return m_state;
}

const std::string& LspClient::Error() const
{
    return m_error;
}

const Json& LspClient::Capabilities() const
{
    return m_capabilities;
}

} // namespace FeatherOS::Editor::Lsp
