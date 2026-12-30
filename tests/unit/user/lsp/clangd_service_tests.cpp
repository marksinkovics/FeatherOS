#include <catch2/catch_test_macros.hpp>

#include "user/editor/lsp/json.h"
#include "user/editor/lsp/json_rpc.h"
#include "user/lsp/clangd_service.h"

#include <functional>
#include <map>

using namespace FeatherOS::Lsp;
using FeatherOS::Editor::Lsp::Frame;
using FeatherOS::Editor::Lsp::FrameReader;
using FeatherOS::Editor::Lsp::Json;
using FeatherOS::Editor::Lsp::LspChannel;

namespace
{

Json Parsed(const std::string& text)
{
    Json json;
    REQUIRE(Json::Parse(text, &json));
    return json;
}

std::string Method(const Json& message)
{
    const Json* method = message.Find("method");
    return method != nullptr ? method->AsString() : std::string();
}

class Server : public LspChannel
{
public:
    std::function<void(Server&, const Json&)> on_message;
    std::vector<Json> received;
    bool running = true;
    bool killed = false;

    void Write(const std::string& bytes) override
    {
        m_reader.Append(bytes.data(), bytes.size());
        std::string body;
        while (m_reader.Next(&body))
        {
            received.push_back(Parsed(body));
            if (on_message)
            {
                on_message(*this, received.back());
            }
        }
    }
    bool Pump() override
    {
        return running;
    }
    std::string TakeOutput() override
    {
        std::string taken;
        taken.swap(m_output);
        return taken;
    }
    void CloseInput() override {}
    bool Running() const override
    {
        return running;
    }
    void Kill() override
    {
        killed = true;
        running = false;
    }
    void Reply(const std::string& body)
    {
        m_output += Frame(body);
    }
    void Raw(const std::string& bytes)
    {
        m_output += bytes;
    }
    int Count(const std::string& method) const
    {
        int count = 0;
        for (const Json& message : received)
        {
            count += Method(message) == method ? 1 : 0;
        }
        return count;
    }

private:
    FrameReader m_reader;
    std::string m_output;
};

void Answers(Server& server, const Json& message)
{
    const Json* id = message.Find("id");
    const std::string method = Method(message);
    if (id == nullptr)
    {
        return;
    }
    if (method == "initialize")
    {
        server.Reply("{\"jsonrpc\":\"2.0\",\"id\":" + id->Dump() +
                     ",\"result\":{\"capabilities\":{}}}");
    }
    else if (method == "shutdown")
    {
        server.Reply("{\"jsonrpc\":\"2.0\",\"id\":" + id->Dump() + ",\"result\":null}");
    }
}

struct Rig
{
    std::map<std::string, std::string> files;
    std::vector<Server*> servers;
    std::vector<std::vector<std::string>> arguments;
    std::function<void(Server&, const Json&)> behaviour = Answers;
    bool refuse = false;
    ClangdService service;
    std::map<std::string, std::vector<Diagnostic>> diagnostics;

    Rig()
        : service([this](const std::string& p, std::string* t)
                  { return files.count(p) != 0 && (*t = files[p], true); },
                  [this](const std::string& p) { return p == ClangdBinary || files.count(p) != 0; },
                  [this](const std::string& p, const std::string& t)
                  {
                      files[p] = t;
                      return true;
                  })
    {
        service.SetChannelFactory(
            [this](const std::string&, const std::vector<std::string>& extra, std::string* error)
            {
                if (refuse)
                {
                    *error = "no such program";
                    return std::unique_ptr<LspChannel>();
                }
                auto server = std::make_unique<Server>();
                server->on_message = behaviour;
                servers.push_back(server.get());
                arguments.push_back(extra);
                return std::unique_ptr<LspChannel>(std::move(server));
            });
        service.SetDiagnosticsHandler([this](const std::string& path, std::vector<Diagnostic> found)
                                      { diagnostics[path] = std::move(found); });
    }
    Server& Current()
    {
        return *servers.back();
    }
};

} // namespace

TEST_CASE("clangd service: start, open and diagnostics with 1-based positions", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    CHECK(rig.service.State() == ServiceState::Starting);
    rig.service.Open("/p/a.cpp", "cpp", "int x;\n\xC3\xA9 y = ;\n");
    rig.service.Tick(1);
    CHECK(rig.service.State() == ServiceState::Ready);
    CHECK(rig.service.StatusText() == "Language server: Ready");
    CHECK(rig.Current().Count("textDocument/didOpen") == 1);
    CHECK(rig.files.count("/p/.clangd") == 1);

    rig.Current().Reply(
        "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":"
        "{\"uri\":\"file:///p/a.cpp\",\"diagnostics\":[{\"range\":{\"start\":{\"line\":1,"
        "\"character\":6},\"end\":{\"line\":1,\"character\":8}},\"severity\":2,\"message\":\"bad\"}"
        ","
        "{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":1}},"
        "\"message\":\"worse\"}]}}");
    rig.service.Tick(2);
    const std::vector<Diagnostic>& found = rig.diagnostics["/p/a.cpp"];
    REQUIRE(found.size() == 2);
    CHECK(found[0].line == 2);
    CHECK(found[0].column == 8);
    CHECK(found[0].severity == Severity::Warning);
    CHECK(found[1].severity == Severity::Error);
    CHECK(found[1].message == "worse");
}

TEST_CASE("clangd service: a CMake database is handed to clangd", "[lsp][service]")
{
    Rig rig;
    rig.files["/p/build/compile_commands.json"] = "[]";
    rig.service.Start("/p", 0);
    REQUIRE(rig.arguments.size() == 1);
    REQUIRE(rig.arguments[0].size() == 1);
    CHECK(rig.arguments[0][0] == "--compile-commands-dir=/p/build");
    CHECK(rig.files.count("/p/.clangd") == 0);
}

TEST_CASE("clangd service: changes are versioned, save and close are sent", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "a");
    rig.service.Tick(1);
    rig.service.Change("/p/a.cpp", "ab");
    rig.service.Change("/p/a.cpp", "ab");
    rig.service.Save("/p/a.cpp");
    rig.service.Close("/p/a.cpp");
    CHECK(rig.Current().Count("textDocument/didChange") == 1);
    CHECK(rig.Current().Count("textDocument/didSave") == 1);
    CHECK(rig.Current().Count("textDocument/didClose") == 1);
    for (const Json& message : rig.Current().received)
    {
        if (Method(message) == "textDocument/didChange")
        {
            CHECK(message.Find("params")->Find("textDocument")->Find("version")->AsInt() == 2);
        }
    }
}

TEST_CASE("clangd service: completion, hover and definition", "[lsp][service]")
{
    Rig rig;
    rig.behaviour = [](Server& server, const Json& message)
    {
        Answers(server, message);
        const Json* id = message.Find("id");
        const std::string method = Method(message);
        const std::string head = "{\"jsonrpc\":\"2.0\",\"id\":" + (id ? id->Dump() : "0");
        const Json* position =
            message.Find("params") != nullptr ? message.Find("params")->Find("position") : nullptr;
        if (method == "textDocument/completion")
        {
            REQUIRE(position != nullptr);
            CHECK(position->Find("line")->AsInt() == 0);
            // "\xC3\xA9" is one UTF-16 unit and two bytes: byte column 3 is character 1.
            CHECK(position->Find("character")->AsInt() == 1);
            server.Reply(head +
                         ",\"result\":{\"isIncomplete\":false,\"items\":[{\"label\":\" size\","
                         "\"kind\":2,\"detail\":\"size_t\",\"textEdit\":{\"newText\":\"size()\"}},"
                         "{\"label\":\"push\",\"insertText\":\"push_back\"},{\"label\":\"x\"}]}}");
        }
        else if (method == "textDocument/hover")
        {
            server.Reply(head + ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":"
                                "\"### function\\n```cpp\\nint Twice(int)\\n```\"}}}");
        }
        else if (method == "textDocument/definition")
        {
            server.Reply(head +
                         ",\"result\":[{\"uri\":\"file:///p/b.cpp\",\"range\":{\"start\":"
                         "{\"line\":2,\"character\":4},\"end\":{\"line\":2,\"character\":9}}}]}");
        }
    };
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "\xC3\xA9.\n");
    rig.service.Tick(1);

    RequestStatus status = RequestStatus::Error;
    std::vector<CompletionItem> items;
    CHECK(rig.service.Complete("/p/a.cpp", 1, 3,
                               [&](RequestStatus s, std::vector<CompletionItem> found)
                               {
                                   status = s;
                                   items = std::move(found);
                               }) != 0);
    rig.service.Tick(2);
    CHECK(status == RequestStatus::Ok);
    REQUIRE(items.size() == 3);
    CHECK(items[0].label == "size");
    CHECK(items[0].insert_text == "size()");
    CHECK(items[0].kind == 2);
    CHECK(items[1].insert_text == "push_back");
    CHECK(items[2].insert_text == "x");

    std::string hover;
    rig.service.Hover("/p/a.cpp", 1, 3, [&](RequestStatus, std::string text) { hover = text; });
    rig.service.Tick(3);
    CHECK(hover == "### function\nint Twice(int)");

    std::vector<Location> places;
    rig.service.Definition("/p/a.cpp", 1, 3,
                           [&](RequestStatus, std::vector<Location> found) { places = found; });
    rig.service.Tick(4);
    REQUIRE(places.size() == 1);
    CHECK(places[0].path == "/p/b.cpp");
    CHECK(places[0].line == 3);
    CHECK(places[0].column == 5);
    CHECK(places[0].end_column == 10);
}

TEST_CASE("clangd service: a silent server times a request out and gets a cancel", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "a");
    rig.service.Tick(1);
    RequestStatus status = RequestStatus::Ok;
    int calls = 0;
    const uint64_t id = rig.service.Hover("/p/a.cpp", 1, 1,
                                          [&](RequestStatus s, std::string)
                                          {
                                              status = s;
                                              ++calls;
                                          });
    CHECK(id != 0);
    rig.service.Tick(1000);
    CHECK(calls == 0);
    rig.service.Tick(1 + ClangdService::HoverTimeoutMs);
    CHECK(calls == 1);
    CHECK(status == RequestStatus::TimedOut);
    CHECK(rig.Current().Count("$/cancelRequest") == 1);
    rig.service.Tick(100000);
    CHECK(calls == 1);
}

TEST_CASE("clangd service: a cancelled request never calls back", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "a");
    rig.service.Tick(1);
    int calls = 0;
    const uint64_t id =
        rig.service.Hover("/p/a.cpp", 1, 1, [&](RequestStatus, std::string) { ++calls; });
    rig.service.Cancel(id);
    rig.service.Tick(100000);
    CHECK(calls == 0);
}

TEST_CASE("clangd service: a request on a file that is not open is unavailable", "[lsp][service]")
{
    Rig rig;
    RequestStatus status = RequestStatus::Ok;
    CHECK(rig.service.Hover("/p/a.cpp", 1, 1, [&](RequestStatus s, std::string) { status = s; }) ==
          0);
    CHECK(status == RequestStatus::Unavailable);
}

TEST_CASE("clangd service: one crash restarts and reopens, the second gives up", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "a");
    rig.service.Tick(1);
    RequestStatus status = RequestStatus::Ok;
    rig.service.Hover("/p/a.cpp", 1, 1, [&](RequestStatus s, std::string) { status = s; });

    rig.Current().running = false;
    rig.service.Tick(2);
    CHECK(status == RequestStatus::Unavailable);
    REQUIRE(rig.servers.size() == 2);
    CHECK(rig.service.State() == ServiceState::Restarting);
    rig.service.Tick(3);
    CHECK(rig.service.State() == ServiceState::Ready);
    CHECK(rig.Current().Count("textDocument/didOpen") == 1);

    rig.Current().running = false;
    rig.service.Tick(4);
    CHECK(rig.servers.size() == 2);
    CHECK(rig.service.State() == ServiceState::Failed);
    CHECK(rig.service.StatusText() == "Language server: Failed (the server exited)");
    rig.service.Tick(5000);
    CHECK(rig.servers.size() == 2);
    CHECK(rig.service.Hover("/p/a.cpp", 1, 1, [&](RequestStatus s, std::string) { status = s; }) ==
          0);
    CHECK(status == RequestStatus::Unavailable);
}

TEST_CASE("clangd service: garbage from the server counts as a crash", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "a");
    rig.service.Tick(1);
    rig.Current().Raw("Content-Length: nope\r\n\r\n");
    rig.service.Tick(2);
    CHECK(rig.service.State() == ServiceState::Restarting);
    CHECK(rig.servers.size() == 2);
}

TEST_CASE("clangd service: a start that fails is reported", "[lsp][service]")
{
    Rig rig;
    rig.refuse = true;
    rig.service.Start("/p", 0);
    CHECK(rig.service.State() == ServiceState::Failed);
    CHECK(rig.service.StatusText() == "Language server: Failed (no such program)");
}

TEST_CASE("clangd service: stop shuts down and fails what is pending", "[lsp][service]")
{
    Rig rig;
    rig.service.Start("/p", 0);
    rig.service.Open("/p/a.cpp", "cpp", "a");
    rig.service.Tick(1);
    RequestStatus status = RequestStatus::Ok;
    rig.service.Hover("/p/a.cpp", 1, 1, [&](RequestStatus s, std::string) { status = s; });
    rig.service.Stop(2);
    CHECK(status == RequestStatus::Unavailable);
    CHECK(rig.service.State() == ServiceState::Off);
    CHECK(rig.service.StatusText().empty());
    CHECK(rig.Current().Count("shutdown") == 1);
}

TEST_CASE("clangd service: result parsers accept the protocol's variants", "[lsp][service]")
{
    CHECK(ClangdService::HoverText(Parsed("{\"contents\":\"plain\"}")) == "plain");
    CHECK(ClangdService::HoverText(Parsed("{\"contents\":[\"a\",{\"value\":\"b\"}]}")) == "a\n\nb");
    CHECK(ClangdService::HoverText(Parsed("null")).empty());
    const auto links = ClangdService::ParseLocations(
        Parsed("[{\"targetUri\":\"file:///p/c.h\",\"targetSelectionRange\":{\"start\":{\"line\":0,"
               "\"character\":1},\"end\":{\"line\":0,\"character\":2}}}]"));
    REQUIRE(links.size() == 1);
    CHECK(links[0].path == "/p/c.h");
    CHECK(ClangdService::ParseLocations(Parsed("null")).empty());
    CHECK(ClangdService::ParseCompletion(Parsed("[{\"label\":\"a\"},{\"x\":1}]")).size() == 1);
}
