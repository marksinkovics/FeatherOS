#include "lsp_session.h"

#include "../checker.h"
#include "lsp_process.h"

#include <unistd.h>

namespace FeatherOS::Editor::Lsp
{

namespace
{

std::string BaseName(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool IsHeader(const std::string& path)
{
    const size_t dot = path.rfind('.');
    if (dot == std::string::npos)
    {
        return false;
    }
    const std::string ext = path.substr(dot);
    return ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".hxx";
}

std::string Driver(const std::string& name)
{
    if (name == "c++" || name == "g++" || name == "clang++")
    {
        return "/opt/bin/clang++";
    }
    if (name == "cc" || name == "gcc" || name == "clang")
    {
        return "/opt/bin/clang";
    }
    return std::string();
}

bool Matches(const std::string& folder, const CompileEntry& entry, const std::string& path,
             std::string* directory)
{
    *directory = entry.directory.empty() ? folder : entry.directory;
    return ResolvePath(*directory, entry.file) == path;
}

size_t ByteOfUtf16(const std::string& line, size_t units)
{
    size_t at = 0;
    while (at < line.size() && units > 0)
    {
        const unsigned char lead = static_cast<unsigned char>(line[at]);
        const size_t length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        const size_t cost = length == 4 ? 2 : 1;
        if (cost > units)
        {
            break;
        }
        units -= cost;
        at += length;
    }
    return at < line.size() ? at : line.size();
}

std::string LineOf(const std::string& text, size_t line)
{
    size_t start = 0;
    for (size_t index = 0; index < line; ++index)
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

} // namespace

CompileFlags FlagsFor(Language language, const std::string& path, const std::string& folder,
                      const ReadFn& read_all, const ExistsFn& exists)
{
    CompileFlags flags;
    flags.directory = folder;
    for (const std::string& where : {folder, folder + "/build"})
    {
        const std::string database = where + "/compile_commands.json";
        std::string text;
        if (folder.empty() || !exists(database) || !read_all(database, &text))
        {
            continue;
        }
        for (const CompileEntry& entry : ParseCompileCommands(text))
        {
            std::string directory;
            if (Matches(where, entry, path, &directory))
            {
                flags.directory = directory;
                flags.command = entry.arguments;
                const std::string driver = Driver(BaseName(flags.command[0]));
                if (!driver.empty())
                {
                    flags.command[0] = driver;
                }
                return flags;
            }
        }
    }
    flags.command.push_back(language == Language::C ? "/opt/bin/clang" : "/opt/bin/clang++");
    if (IsHeader(path))
    {
        flags.command.push_back(language == Language::C ? "-xc-header" : "-xc++-header");
    }
    flags.command.push_back(path);
    return flags;
}

LspSession::LspSession(ReadFn read_all, ExistsFn exists)
    : m_read(std::move(read_all)), m_exists(std::move(exists))
{
    m_client.SetNotificationHandler([this](const std::string& method, const Json& params)
                                    { OnNotification(method, params); });
    m_factory = [](const std::string& folder, std::string* error)
    {
        auto process = std::make_unique<LspProcess>();
        const std::string program =
            access(ClangdLauncher, X_OK) == 0 ? ClangdLauncher : ClangdProgram;
        if (!process->Start({program, "--background-index=false", "--pch-storage=memory", "-j=1",
                             "--resource-dir=/opt/lib/clang/21", "--log=error"},
                            folder, std::vector<std::string>(), error))
        {
            return std::unique_ptr<LspChannel>();
        }
        return std::unique_ptr<LspChannel>(std::move(process));
    };
}

void LspSession::SetChannelFactory(ChannelFactory factory)
{
    m_factory = std::move(factory);
}

void LspSession::SetDiagnosticsHandler(DiagnosticsFn handler)
{
    m_diagnostics = std::move(handler);
}

void LspSession::SetEnabled(bool enabled)
{
    m_enabled = enabled;
}

void LspSession::SetFolder(const std::string& folder, uint64_t now_ms)
{
    if (folder == m_folder)
    {
        return;
    }
    Stop(now_ms);
    m_folder = folder;
    m_documents.clear();
    m_restarts = 0;
    m_error.clear();
}

bool LspSession::Serves(Language language) const
{
    return m_enabled && !m_folder.empty() &&
           (language == Language::C || language == Language::Cpp) && m_exists(ClangdProgram);
}

bool LspSession::StartServer(uint64_t now_ms)
{
    std::string error;
    std::unique_ptr<LspChannel> channel = m_factory(m_folder, &error);
    if (channel == nullptr)
    {
        m_error = error;
        return false;
    }
    m_error.clear();
    m_started = m_client.Start(std::move(channel), m_folder, Json(), now_ms);
    return m_started;
}

void LspSession::SendOpen(const std::string& path, Document& document)
{
    const CompileFlags flags = FlagsFor(document.language, path, m_folder, m_read, m_exists);
    Json command = Json::Object();
    command.Set("workingDirectory", flags.directory);
    Json arguments = Json::Array();
    for (const std::string& argument : flags.command)
    {
        arguments.Push(argument);
    }
    command.Set("compilationCommand", std::move(arguments));
    Json changes = Json::Object();
    changes.Set(path, std::move(command));
    Json settings = Json::Object();
    settings.Set("compilationDatabaseChanges", std::move(changes));
    Json configuration = Json::Object();
    configuration.Set("settings", std::move(settings));
    m_client.Notify("workspace/didChangeConfiguration", std::move(configuration));

    Json item = Json::Object();
    item.Set("uri", PathToUri(path));
    item.Set("languageId", document.language == Language::C ? "c" : "cpp");
    item.Set("version", document.version);
    item.Set("text", document.text);
    Json params = Json::Object();
    params.Set("textDocument", std::move(item));
    m_client.Notify("textDocument/didOpen", std::move(params));
}

void LspSession::Open(const std::string& path, Language language, const std::string& text,
                      uint64_t now_ms)
{
    if (!Serves(language) || path.empty())
    {
        return;
    }
    const auto known = m_documents.find(path);
    if (known != m_documents.end())
    {
        Change(path, text);
        return;
    }
    Document& document = m_documents[path];
    document.language = language;
    document.text = text;
    document.version = 1;
    const LspClient::State state = m_client.GetState();
    if (state == LspClient::State::Initialising || state == LspClient::State::Ready)
    {
        SendOpen(path, document);
    }
    else if (state == LspClient::State::Stopped && m_restarts <= MaxRestarts && StartServer(now_ms))
    {
        for (auto& entry : m_documents)
        {
            SendOpen(entry.first, entry.second);
        }
    }
}

void LspSession::Change(const std::string& path, const std::string& text)
{
    const auto found = m_documents.find(path);
    if (found == m_documents.end() || found->second.text == text)
    {
        return;
    }
    Document& document = found->second;
    document.text = text;
    ++document.version;
    Json item = Json::Object();
    item.Set("uri", PathToUri(path));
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

void LspSession::Save(const std::string& path)
{
    if (m_documents.count(path) == 0)
    {
        return;
    }
    Json item = Json::Object();
    item.Set("uri", PathToUri(path));
    Json params = Json::Object();
    params.Set("textDocument", std::move(item));
    m_client.Notify("textDocument/didSave", std::move(params));
}

void LspSession::Close(const std::string& path)
{
    if (m_documents.erase(path) == 0)
    {
        return;
    }
    Json item = Json::Object();
    item.Set("uri", PathToUri(path));
    Json params = Json::Object();
    params.Set("textDocument", std::move(item));
    m_client.Notify("textDocument/didClose", std::move(params));
}

void LspSession::Tick(uint64_t now_ms)
{
    m_client.Tick(now_ms);
    if (m_client.GetState() == LspClient::State::Stopped && !m_documents.empty() &&
        m_restarts <= MaxRestarts && StartServer(now_ms))
    {
        for (auto& entry : m_documents)
        {
            SendOpen(entry.first, entry.second);
        }
    }
    if (m_client.GetState() == LspClient::State::Failed)
    {
        m_error = m_client.Error();
        if (m_restarts < MaxRestarts && !m_documents.empty())
        {
            ++m_restarts;
            if (StartServer(now_ms))
            {
                for (auto& entry : m_documents)
                {
                    SendOpen(entry.first, entry.second);
                }
            }
        }
    }
}

void LspSession::Stop(uint64_t now_ms)
{
    m_client.Shutdown(now_ms);
}

bool LspSession::Covers(const std::string& path) const
{
    return m_client.GetState() == LspClient::State::Ready && m_documents.count(path) != 0;
}

bool LspSession::Busy() const
{
    const LspClient::State state = m_client.GetState();
    return state == LspClient::State::Initialising || state == LspClient::State::Ready ||
           state == LspClient::State::ShuttingDown;
}

LspClient::State LspSession::GetState() const
{
    return m_client.GetState();
}

std::string LspSession::StatusText() const
{
    if (!m_enabled || !m_started)
    {
        return std::string();
    }
    switch (m_client.GetState())
    {
    case LspClient::State::Initialising:
        return "Language server: Starting";
    case LspClient::State::Ready:
        return "Language server: Ready";
    case LspClient::State::Failed:
        return "Language server: Failed (" + m_error + ")";
    default:
        return std::string();
    }
}

std::string LspSession::ConvertDiagnostics(const Json& params, const std::string& text,
                                           std::vector<Diagnostic>* out)
{
    const Json* uri = params.Find("uri");
    const Json* list = params.Find("diagnostics");
    if (uri == nullptr || !uri->IsString() || list == nullptr || !list->IsArray())
    {
        return std::string();
    }
    const std::string path = UriToPath(uri->AsString());
    for (const Json& item : list->Items())
    {
        const Json* severity = item.Find("severity");
        const Json* message = item.Find("message");
        const Json* range = item.Find("range");
        const Json* start = range != nullptr ? range->Find("start") : nullptr;
        if (message == nullptr || start == nullptr)
        {
            continue;
        }
        const int64_t level = severity != nullptr ? severity->AsInt(1) : 1;
        if (level > 2)
        {
            continue;
        }
        const Json* line = start->Find("line");
        const Json* character = start->Find("character");
        Diagnostic diagnostic;
        diagnostic.file = path;
        diagnostic.line = static_cast<size_t>(line != nullptr ? line->AsInt() : 0) + 1;
        const size_t units = static_cast<size_t>(character != nullptr ? character->AsInt() : 0);
        diagnostic.column = ByteOfUtf16(LineOf(text, diagnostic.line - 1), units) + 1;
        diagnostic.severity = level == 2 ? Severity::Warning : Severity::Error;
        diagnostic.message = message->AsString();
        out->push_back(std::move(diagnostic));
    }
    return path;
}

void LspSession::OnNotification(const std::string& method, const Json& params)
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
    const auto known = m_documents.find(UriToPath(uri->AsString()));
    if (known == m_documents.end())
    {
        return;
    }
    std::vector<Diagnostic> found;
    ConvertDiagnostics(params, known->second.text, &found);
    m_diagnostics(known->first, std::move(found));
}

} // namespace FeatherOS::Editor::Lsp
