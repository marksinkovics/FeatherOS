#include "clangd_service.h"

#include "../editor/lsp/lsp_process.h"

#include <unistd.h>

#include <utility>

namespace FeatherOS::Lsp
{

using Editor::Lsp::Json;
using Editor::Lsp::LspChannel;
using Editor::Lsp::LspClient;
using Editor::Lsp::LspProcess;
using Editor::Lsp::PathToUri;
using Editor::Lsp::UriToPath;

namespace
{

std::string LineOf(const std::string& text, int line)
{
    size_t start = 0;
    for (int at = 0; at < line; ++at)
    {
        const size_t newline = text.find('\n', start);
        if (newline == std::string::npos)
        {
            return std::string();
        }
        start = newline + 1;
    }
    const size_t end = text.find('\n', start);
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

size_t SequenceLength(unsigned char lead)
{
    return lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
}

size_t Utf16Of(const std::string& line, size_t bytes)
{
    size_t units = 0;
    for (size_t at = 0; at < line.size() && at < bytes;)
    {
        const size_t length = SequenceLength(static_cast<unsigned char>(line[at]));
        units += length == 4 ? 2 : 1;
        at += length;
    }
    return units;
}

size_t ByteOf(const std::string& line, size_t units)
{
    size_t at = 0;
    while (at < line.size() && units > 0)
    {
        const size_t length = SequenceLength(static_cast<unsigned char>(line[at]));
        const size_t cost = length == 4 ? 2 : 1;
        if (cost > units)
        {
            break;
        }
        units -= cost;
        at += length;
    }
    return at;
}

std::string Text(const Json* value)
{
    return value != nullptr && value->IsString() ? value->AsString() : std::string();
}

Json Identifier(const std::string& path)
{
    Json item = Json::Object();
    item.Set("uri", PathToUri(path));
    return item;
}

int OneBased(int64_t zero)
{
    return static_cast<int>(zero) + 1;
}

void PositionOf(const Json& position, const std::string& text, int* line, int* column)
{
    const Json* l = position.Find("line");
    const Json* c = position.Find("character");
    const int line0 = l != nullptr ? static_cast<int>(l->AsInt()) : 0;
    const size_t units = c != nullptr ? static_cast<size_t>(c->AsInt()) : 0;
    *line = line0 + 1;
    *column = static_cast<int>(ByteOf(LineOf(text, line0), units)) + 1;
}

std::string StripFences(const std::string& markdown)
{
    std::string out;
    size_t start = 0;
    while (start <= markdown.size())
    {
        size_t end = markdown.find('\n', start);
        if (end == std::string::npos)
        {
            end = markdown.size();
        }
        const std::string line = markdown.substr(start, end - start);
        if (line.compare(0, 3, "```") != 0)
        {
            out += line;
            out += '\n';
        }
        start = end + 1;
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' '))
    {
        out.pop_back();
    }
    return out;
}

std::string MarkedText(const Json& value)
{
    if (value.IsString())
    {
        return value.AsString();
    }
    if (value.IsObject())
    {
        return Text(value.Find("value"));
    }
    if (value.IsArray())
    {
        std::string out;
        for (const Json& part : value.Items())
        {
            const std::string text = MarkedText(part);
            if (!text.empty())
            {
                out += out.empty() ? "" : "\n\n";
                out += text;
            }
        }
        return out;
    }
    return std::string();
}

} // namespace

ClangdService::ClangdService(ReadFn read, ExistsFn exists, WriteFn write)
    : m_read(std::move(read)), m_exists(std::move(exists)), m_write(std::move(write)),
      m_toolchain(ToolchainFlags::Device())
{
    m_client.SetNotificationHandler([this](const std::string& method, const Json& params)
                                    { OnNotification(method, params); });
    m_factory =
        [this](const std::string& folder, const std::vector<std::string>& extra, std::string* error)
    {
        auto process = std::make_unique<LspProcess>();
        std::vector<std::string> argv = {m_exists(ClangdLauncher) ? ClangdLauncher : ClangdBinary,
                                         "--background-index=false",
                                         "--pch-storage=memory",
                                         "-j=1",
                                         "--resource-dir=" + m_toolchain.resource_dir,
                                         "--log=error"};
        argv.insert(argv.end(), extra.begin(), extra.end());
        if (!process->Start(argv, folder, std::vector<std::string>(), error))
        {
            return std::unique_ptr<LspChannel>();
        }
        return std::unique_ptr<LspChannel>(std::move(process));
    };
}

void ClangdService::SetChannelFactory(ChannelFactory factory)
{
    m_factory = std::move(factory);
}

void ClangdService::SetBuildFolder(const std::string& name)
{
    m_build_folder = name;
}

void ClangdService::SetToolchain(const ToolchainFlags& flags)
{
    m_toolchain = flags;
}

void ClangdService::SetDiagnosticsHandler(DiagnosticsFn handler)
{
    m_diagnostics = std::move(handler);
}

bool ClangdService::Available() const
{
    return m_exists(ClangdBinary);
}

bool ClangdService::Launch(uint64_t now_ms)
{
    const FlagsPlan plan =
        PrepareFlags(m_folder, m_build_folder, m_toolchain, m_read, m_exists, m_write);
    std::string error;
    std::unique_ptr<LspChannel> channel = m_factory(m_folder, plan.server_arguments, &error);
    if (channel == nullptr)
    {
        m_error = error.empty() ? "cannot start clangd" : error;
        return false;
    }
    m_error.clear();
    if (!m_client.Start(std::move(channel), m_folder, Json(), now_ms))
    {
        m_error = "cannot start clangd";
        return false;
    }
    for (const auto& entry : m_documents)
    {
        SendOpen(entry.first, entry.second);
    }
    return true;
}

void ClangdService::Start(const std::string& folder, uint64_t now_ms)
{
    m_now = now_ms;
    if (m_wanted && folder == m_folder)
    {
        return;
    }
    if (m_wanted)
    {
        Stop(now_ms);
    }
    if (!Available())
    {
        return;
    }
    m_folder = folder;
    m_wanted = true;
    m_restarts = 0;
    m_restarting = false;
    Launch(now_ms);
}

void ClangdService::Stop(uint64_t now_ms)
{
    m_now = now_ms;
    FailPending(RequestStatus::Unavailable);
    m_client.Shutdown(now_ms);
    m_wanted = false;
    m_documents.clear();
    m_folder.clear();
    m_error.clear();
}

void ClangdService::SendOpen(const std::string& path, const Document& document)
{
    Json item = Identifier(path);
    item.Set("languageId", document.language_id);
    item.Set("version", document.version);
    item.Set("text", document.text);
    Json params = Json::Object();
    params.Set("textDocument", std::move(item));
    m_client.Notify("textDocument/didOpen", std::move(params));
}

void ClangdService::Open(const std::string& path, const std::string& language_id,
                         const std::string& text)
{
    if (m_documents.count(path) != 0)
    {
        Change(path, text);
        return;
    }
    Document& document = m_documents[path];
    document.language_id = language_id;
    document.text = text;
    if (m_wanted)
    {
        SendOpen(path, document);
    }
}

void ClangdService::Change(const std::string& path, const std::string& text)
{
    const auto found = m_documents.find(path);
    if (found == m_documents.end() || found->second.text == text)
    {
        return;
    }
    Document& document = found->second;
    document.text = text;
    ++document.version;
    Json item = Identifier(path);
    item.Set("version", document.version);
    Json change = Json::Object();
    change.Set("text", text);
    Json changes = Json::Array();
    changes.Push(std::move(change));
    Json params = Json::Object();
    params.Set("textDocument", std::move(item));
    params.Set("contentChanges", std::move(changes));
    m_client.Notify("textDocument/didChange", std::move(params));
}

void ClangdService::Save(const std::string& path)
{
    if (m_documents.count(path) == 0)
    {
        return;
    }
    Json params = Json::Object();
    params.Set("textDocument", Identifier(path));
    m_client.Notify("textDocument/didSave", std::move(params));
}

void ClangdService::Close(const std::string& path)
{
    if (m_documents.erase(path) == 0)
    {
        return;
    }
    Json params = Json::Object();
    params.Set("textDocument", Identifier(path));
    m_client.Notify("textDocument/didClose", std::move(params));
}

uint64_t ClangdService::Issue(const std::string& method, const std::string& path, int line,
                              int column, uint64_t timeout_ms,
                              std::function<void(const Json&, const Json*)> parse,
                              std::function<void(RequestStatus)> fail)
{
    const LspClient::State state = m_client.GetState();
    const auto document = m_documents.find(path);
    if (document == m_documents.end() ||
        (state != LspClient::State::Initialising && state != LspClient::State::Ready))
    {
        fail(RequestStatus::Unavailable);
        return 0;
    }
    const int line0 = line > 0 ? line - 1 : 0;
    const std::string text = LineOf(document->second.text, line0);
    const size_t byte = column > 0 ? static_cast<size_t>(column - 1) : 0;
    Json position = Json::Object();
    position.Set("line", line0);
    position.Set("character", static_cast<int64_t>(Utf16Of(text, byte)));
    Json params = Json::Object();
    params.Set("textDocument", Identifier(path));
    params.Set("position", std::move(position));

    const uint64_t id = m_next_id++;
    const uint64_t client_id =
        m_client.Request(method, std::move(params),
                         [this, id, parse = std::move(parse)](const Json& result, const Json* error)
                         {
                             if (m_pending.erase(id) != 0)
                             {
                                 parse(result, error);
                             }
                         });
    if (client_id == 0)
    {
        fail(RequestStatus::Unavailable);
        return 0;
    }
    Pending& pending = m_pending[id];
    pending.client_id = client_id;
    pending.deadline = m_now + timeout_ms;
    pending.fail = std::move(fail);
    return id;
}

uint64_t ClangdService::Complete(const std::string& path, int line, int column, CompletionFn done)
{
    auto shared = std::make_shared<CompletionFn>(std::move(done));
    return Issue(
        "textDocument/completion", path, line, column, CompletionTimeoutMs,
        [shared](const Json& result, const Json* error)
        {
            if (error != nullptr)
            {
                (*shared)(RequestStatus::Error, {});
                return;
            }
            (*shared)(RequestStatus::Ok, ParseCompletion(result));
        },
        [shared](RequestStatus status) { (*shared)(status, {}); });
}

uint64_t ClangdService::Hover(const std::string& path, int line, int column, HoverFn done)
{
    auto shared = std::make_shared<HoverFn>(std::move(done));
    return Issue(
        "textDocument/hover", path, line, column, HoverTimeoutMs,
        [shared](const Json& result, const Json* error)
        {
            if (error != nullptr)
            {
                (*shared)(RequestStatus::Error, std::string());
                return;
            }
            (*shared)(RequestStatus::Ok, HoverText(result));
        },
        [shared](RequestStatus status) { (*shared)(status, std::string()); });
}

uint64_t ClangdService::Definition(const std::string& path, int line, int column, LocationsFn done)
{
    auto shared = std::make_shared<LocationsFn>(std::move(done));
    return Issue(
        "textDocument/definition", path, line, column, DefinitionTimeoutMs,
        [shared, this](const Json& result, const Json* error)
        {
            if (error != nullptr)
            {
                (*shared)(RequestStatus::Error, {});
                return;
            }
            std::vector<Location> found = ParseLocations(result);
            for (Location& place : found)
            {
                std::string text;
                const auto open = m_documents.find(place.path);
                if (open != m_documents.end())
                {
                    text = open->second.text;
                }
                else if (!m_read || !m_read(place.path, &text))
                {
                    continue;
                }
                // ParseLocations left the character offsets in the columns.
                const std::string start = LineOf(text, place.line - 1);
                place.column = static_cast<int>(ByteOf(start, place.column - 1)) + 1;
                const std::string end = LineOf(text, place.end_line - 1);
                place.end_column = static_cast<int>(ByteOf(end, place.end_column - 1)) + 1;
            }
            (*shared)(RequestStatus::Ok, std::move(found));
        },
        [shared](RequestStatus status) { (*shared)(status, {}); });
}

void ClangdService::Cancel(uint64_t id)
{
    const auto found = m_pending.find(id);
    if (found == m_pending.end())
    {
        return;
    }
    m_client.Cancel(found->second.client_id);
    m_pending.erase(found);
}

void ClangdService::FailPending(RequestStatus status)
{
    std::map<uint64_t, Pending> pending;
    pending.swap(m_pending);
    for (auto& entry : pending)
    {
        if (entry.second.fail)
        {
            entry.second.fail(status);
        }
    }
}

void ClangdService::Tick(uint64_t now_ms)
{
    m_now = now_ms;
    if (!m_wanted)
    {
        m_client.Tick(now_ms);
        return;
    }
    m_client.Tick(now_ms);
    if (m_client.GetState() == LspClient::State::Failed)
    {
        FailPending(RequestStatus::Unavailable);
        m_error = m_client.Error();
        if (m_restarts < MaxRestarts)
        {
            ++m_restarts;
            m_restarting = true;
            Launch(now_ms);
        }
        return;
    }
    std::vector<uint64_t> expired;
    for (const auto& entry : m_pending)
    {
        if (now_ms >= entry.second.deadline)
        {
            expired.push_back(entry.first);
        }
    }
    for (const uint64_t id : expired)
    {
        const auto found = m_pending.find(id);
        if (found == m_pending.end())
        {
            continue;
        }
        Pending pending = std::move(found->second);
        m_pending.erase(found);
        m_client.Cancel(pending.client_id);
        pending.fail(RequestStatus::TimedOut);
    }
}

ServiceState ClangdService::State() const
{
    if (!m_wanted)
    {
        return ServiceState::Off;
    }
    switch (m_client.GetState())
    {
    case LspClient::State::Ready:
        return ServiceState::Ready;
    case LspClient::State::Initialising:
        return m_restarting ? ServiceState::Restarting : ServiceState::Starting;
    case LspClient::State::Failed:
        return m_restarts < MaxRestarts ? ServiceState::Restarting : ServiceState::Failed;
    default:
        return m_error.empty() ? ServiceState::Starting : ServiceState::Failed;
    }
}

std::string ClangdService::StatusText() const
{
    switch (State())
    {
    case ServiceState::Off:
        return std::string();
    case ServiceState::Starting:
        return "Language server: Starting";
    case ServiceState::Ready:
        return "Language server: Ready";
    case ServiceState::Restarting:
        return "Language server: Restarting";
    case ServiceState::Failed:
        return "Language server: Failed (" + m_error + ")";
    }
    return std::string();
}

void ClangdService::OnNotification(const std::string& method, const Json& params)
{
    if (method != "textDocument/publishDiagnostics" || !m_diagnostics)
    {
        return;
    }
    const Json* uri = params.Find("uri");
    if (uri == nullptr || !uri->IsString())
    {
        return;
    }
    const std::string path = UriToPath(uri->AsString());
    const auto document = m_documents.find(path);
    if (document == m_documents.end())
    {
        return;
    }
    std::string reported;
    std::vector<Diagnostic> found = ParseDiagnostics(params, document->second.text, &reported);
    m_diagnostics(path, std::move(found));
}

std::vector<Diagnostic> ClangdService::ParseDiagnostics(const Json& params, const std::string& text,
                                                        std::string* path)
{
    std::vector<Diagnostic> out;
    const Json* uri = params.Find("uri");
    *path = uri != nullptr && uri->IsString() ? UriToPath(uri->AsString()) : std::string();
    const Json* list = params.Find("diagnostics");
    if (list == nullptr || !list->IsArray())
    {
        return out;
    }
    for (const Json& item : list->Items())
    {
        const Json* range = item.Find("range");
        const Json* start = range != nullptr ? range->Find("start") : nullptr;
        if (start == nullptr)
        {
            continue;
        }
        Diagnostic diagnostic;
        diagnostic.path = *path;
        PositionOf(*start, text, &diagnostic.line, &diagnostic.column);
        const Json* severity = item.Find("severity");
        const int level = severity != nullptr ? static_cast<int>(severity->AsInt(1)) : 1;
        diagnostic.severity =
            level >= 1 && level <= 4 ? static_cast<Severity>(level) : Severity::Error;
        diagnostic.message = Text(item.Find("message"));
        out.push_back(std::move(diagnostic));
    }
    return out;
}

std::string ClangdService::HoverText(const Json& result)
{
    const Json* contents = result.Find("contents");
    if (contents == nullptr)
    {
        return std::string();
    }
    return StripFences(MarkedText(*contents));
}

std::vector<CompletionItem> ClangdService::ParseCompletion(const Json& result)
{
    std::vector<CompletionItem> out;
    const Json* items = result.IsArray() ? &result : result.Find("items");
    if (items == nullptr || !items->IsArray())
    {
        return out;
    }
    for (const Json& item : items->Items())
    {
        CompletionItem entry;
        entry.label = Text(item.Find("label"));
        while (!entry.label.empty() && entry.label.front() == ' ')
        {
            entry.label.erase(0, 1);
        }
        entry.detail = Text(item.Find("detail"));
        const Json* edit = item.Find("textEdit");
        entry.insert_text = edit != nullptr ? Text(edit->Find("newText")) : std::string();
        if (entry.insert_text.empty())
        {
            entry.insert_text = Text(item.Find("insertText"));
        }
        if (entry.insert_text.empty())
        {
            entry.insert_text = entry.label;
        }
        const Json* kind = item.Find("kind");
        entry.kind = kind != nullptr ? static_cast<int>(kind->AsInt()) : 0;
        if (!entry.label.empty())
        {
            out.push_back(std::move(entry));
        }
    }
    return out;
}

std::vector<Location> ClangdService::ParseLocations(const Json& result)
{
    std::vector<Location> out;
    std::vector<const Json*> entries;
    if (result.IsArray())
    {
        for (const Json& item : result.Items())
        {
            entries.push_back(&item);
        }
    }
    else if (result.IsObject())
    {
        entries.push_back(&result);
    }
    for (const Json* entry : entries)
    {
        const Json* uri = entry->Find("uri");
        const Json* range = entry->Find("range");
        if (uri == nullptr)
        {
            uri = entry->Find("targetUri");
            range = entry->Find("targetSelectionRange");
        }
        const Json* start = range != nullptr ? range->Find("start") : nullptr;
        const Json* end = range != nullptr ? range->Find("end") : nullptr;
        if (uri == nullptr || !uri->IsString() || start == nullptr || end == nullptr)
        {
            continue;
        }
        Location place;
        place.path = UriToPath(uri->AsString());
        place.line = OneBased(start->Find("line") != nullptr ? start->Find("line")->AsInt() : 0);
        place.column =
            OneBased(start->Find("character") != nullptr ? start->Find("character")->AsInt() : 0);
        place.end_line = OneBased(end->Find("line") != nullptr ? end->Find("line")->AsInt() : 0);
        place.end_column =
            OneBased(end->Find("character") != nullptr ? end->Find("character")->AsInt() : 0);
        out.push_back(std::move(place));
    }
    return out;
}

} // namespace FeatherOS::Lsp
