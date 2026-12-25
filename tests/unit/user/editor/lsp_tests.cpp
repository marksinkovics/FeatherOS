#include <catch2/catch_test_macros.hpp>

#include "user/editor/lsp/json.h"
#include "user/editor/lsp/json_rpc.h"
#include "user/editor/lsp/lsp_client.h"
#include "user/editor/lsp/lsp_process.h"
#include "user/editor/lsp/lsp_session.h"

#include <unistd.h>

#include <deque>
#include <functional>
#include <map>

using namespace FeatherOS::Editor;
using namespace FeatherOS::Editor::Lsp;

namespace
{

Json Parsed(const std::string& text)
{
    Json json;
    REQUIRE(Json::Parse(text, &json));
    return json;
}

// A server in memory: `on_message` sees each whole message the client sends and may answer
// with Reply.
class FakeChannel : public LspChannel
{
public:
    std::function<void(FakeChannel&, const Json&)> on_message;
    std::vector<Json> received;
    bool running = true;
    bool killed = false;
    bool input_closed = false;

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
    void CloseInput() override
    {
        input_closed = true;
    }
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

private:
    FrameReader m_reader;
    std::string m_output;
};

std::string Method(const Json& message)
{
    const Json* method = message.Find("method");
    return method != nullptr ? method->AsString() : std::string();
}

// Answers initialize and shutdown like a real server.
void Polite(FakeChannel& channel, const Json& message)
{
    const Json* id = message.Find("id");
    if (Method(message) == "initialize")
    {
        channel.Reply("{\"jsonrpc\":\"2.0\",\"id\":" + id->Dump() +
                      ",\"result\":{\"capabilities\":{\"hoverProvider\":true}}}");
    }
    else if (Method(message) == "shutdown")
    {
        channel.Reply("{\"jsonrpc\":\"2.0\",\"id\":" + id->Dump() + ",\"result\":null}");
    }
    else if (Method(message) == "exit")
    {
        channel.running = false;
    }
}

} // namespace

TEST_CASE("lsp json: values round trip", "[editor][lsp]")
{
    const Json json = Parsed(
        " {\"a\":[1,2.5,-3e2,true,false,null],\"s\":\"x\\n\\\"\\u00e9\\ud83d\\ude00\",\"o\":{}} ");
    REQUIRE(json.IsObject());
    CHECK(json.Find("a")->Items().size() == 6);
    CHECK(json.Find("a")->Items()[2].AsNumber() == -300);
    CHECK(json.Find("a")->Items()[3].AsBool());
    CHECK(json.Find("a")->Items()[5].IsNull());
    CHECK(json.Find("s")->AsString() == "x\n\"\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(json.Find("missing") == nullptr);
    Json again;
    REQUIRE(Json::Parse(json.Dump(), &again));
    CHECK(again.Dump() == json.Dump());
}

TEST_CASE("lsp json: dump escapes and keeps integers whole", "[editor][lsp]")
{
    Json json = Json::Object();
    json.Set("n", 42).Set("t", "a\tb\x01").Set("n", 7);
    CHECK(json.Dump() == "{\"n\":7,\"t\":\"a\\tb\\u0001\"}");
}

TEST_CASE("lsp json: malformed input is refused", "[editor][lsp]")
{
    Json json;
    for (const char* text : {"", "{", "[1,]", "{\"a\" 1}", "{\"a\":1} x", "\"abc", "tru", "[1 2]",
                             "\"\\ud800\\u0041\"", "\"\\q\""})
    {
        INFO(text);
        CHECK_FALSE(Json::Parse(text, &json));
    }
    CHECK_FALSE(Json::Parse(std::string(200, '['), &json));
}

TEST_CASE("lsp framing: a message in pieces and two in one chunk", "[editor][lsp]")
{
    const std::string both = Frame("{\"a\":1}") + Frame("{\"b\":2}");
    FrameReader reader;
    std::string body;
    for (size_t at = 0; at + 1 < both.size(); at += 5)
    {
        reader.Append(both.data() + at, 5);
    }
    CHECK(reader.Next(&body));
    CHECK(body == "{\"a\":1}");
    CHECK_FALSE(reader.Next(&body));
    reader.Append(both.data() + (both.size() / 5) * 5, both.size() % 5);
    CHECK(reader.Next(&body));
    CHECK(body == "{\"b\":2}");
    CHECK_FALSE(reader.Broken());
}

TEST_CASE("lsp framing: extra headers, any case, and a bad length", "[editor][lsp]")
{
    FrameReader reader;
    std::string body;
    const std::string text =
        "Content-Type: application/vscode-jsonrpc; charset=utf-8\r\ncontent-length: 2\r\n\r\n{}";
    reader.Append(text.data(), text.size());
    CHECK(reader.Next(&body));
    CHECK(body == "{}");

    FrameReader broken;
    const std::string bad = "Content-Length: abc\r\n\r\n{}";
    broken.Append(bad.data(), bad.size());
    CHECK_FALSE(broken.Next(&body));
    CHECK(broken.Broken());

    FrameReader none;
    const std::string missing = "X: 1\r\n\r\n";
    none.Append(missing.data(), missing.size());
    CHECK_FALSE(none.Next(&body));
    CHECK(none.Broken());
}

TEST_CASE("lsp uri: paths are percent-encoded and decoded", "[editor][lsp]")
{
    CHECK(PathToUri("/opt/work/a b#c.cpp") == "file:///opt/work/a%20b%23c.cpp");
    CHECK(UriToPath("file:///opt/work/a%20b%23c.cpp") == "/opt/work/a b#c.cpp");
    CHECK(UriToPath("file:///x%2") == "/x%2");
}

TEST_CASE("lsp client: initialize, queued messages, a response and a notification", "[editor][lsp]")
{
    LspClient client;
    auto owned = std::make_unique<FakeChannel>();
    FakeChannel* channel = owned.get();
    channel->on_message = Polite;
    REQUIRE(client.Start(std::move(owned), "/opt/work", Json(), 0));
    CHECK(client.GetState() == LspClient::State::Initialising);

    int answers = 0;
    std::string seen;
    client.SetNotificationHandler([&](const std::string& method, const Json& params)
                                  { seen = method + params.Dump(); });
    client.Notify("textDocument/didOpen", Parsed("{\"x\":1}"));
    const uint64_t id = client.Request("textDocument/hover", Parsed("{}"),
                                       [&](const Json& result, const Json* error)
                                       {
                                           CHECK(error == nullptr);
                                           CHECK(result.Dump() == "{\"v\":1}");
                                           ++answers;
                                       });
    CHECK(id == 2);
    REQUIRE(channel->received.size() == 1);
    const Json& initialize = channel->received[0];
    CHECK(Method(initialize) == "initialize");
    CHECK(initialize.Find("params")->Find("rootUri")->AsString() == "file:///opt/work");

    CHECK(client.Tick(1));
    CHECK(client.GetState() == LspClient::State::Ready);
    CHECK(client.Capabilities().Find("hoverProvider")->AsBool());
    REQUIRE(channel->received.size() == 4);
    CHECK(Method(channel->received[1]) == "initialized");
    CHECK(Method(channel->received[2]) == "textDocument/didOpen");
    CHECK(Method(channel->received[3]) == "textDocument/hover");

    channel->Reply("{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"v\":1}}");
    channel->Reply("{\"jsonrpc\":\"2.0\",\"method\":\"window/logMessage\",\"params\":{\"m\":1}}");
    client.Tick(2);
    CHECK(answers == 1);
    CHECK(seen == "window/logMessage{\"m\":1}");
}

TEST_CASE("lsp client: server requests are answered", "[editor][lsp]")
{
    LspClient client;
    auto owned = std::make_unique<FakeChannel>();
    FakeChannel* channel = owned.get();
    channel->on_message = Polite;
    client.Start(std::move(owned), "", Json(), 0);
    client.Tick(0);
    channel->Reply(
        "{\"jsonrpc\":\"2.0\",\"id\":\"p1\",\"method\":\"window/workDoneProgress/create\"}");
    channel->Reply("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"workspace/unknown\"}");
    client.Tick(1);
    const size_t count = channel->received.size();
    REQUIRE(count >= 2);
    const Json& second_last = channel->received[count - 2];
    CHECK(second_last.Find("id")->AsString() == "p1");
    CHECK(second_last.Find("result") != nullptr);
    const Json& last = channel->received[count - 1];
    CHECK(last.Find("error")->Find("code")->AsInt() == -32601);
}

TEST_CASE("lsp client: cancel drops the callback and tells the server", "[editor][lsp]")
{
    LspClient client;
    auto owned = std::make_unique<FakeChannel>();
    FakeChannel* channel = owned.get();
    channel->on_message = Polite;
    client.Start(std::move(owned), "", Json(), 0);
    client.Tick(0);
    bool called = false;
    const uint64_t id = client.Request("textDocument/completion", Parsed("{}"),
                                       [&](const Json&, const Json*) { called = true; });
    client.Cancel(id);
    channel->Reply("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"result\":[]}");
    client.Tick(1);
    CHECK_FALSE(called);
    CHECK(Method(channel->received.back()) == "$/cancelRequest");
}

TEST_CASE("lsp client: shutdown, exit and the kill after the grace time", "[editor][lsp]")
{
    LspClient client;
    auto owned = std::make_unique<FakeChannel>();
    FakeChannel* channel = owned.get();
    channel->on_message = Polite;
    client.Start(std::move(owned), "", Json(), 0);
    client.Tick(0);
    client.Shutdown(100);
    CHECK(client.GetState() == LspClient::State::ShuttingDown);
    client.Tick(101);
    CHECK(Method(channel->received.back()) == "exit");
    CHECK(channel->input_closed);
    client.Tick(102);
    CHECK(client.GetState() == LspClient::State::Stopped);
    CHECK_FALSE(channel->killed);

    LspClient stuck;
    auto silent = std::make_unique<FakeChannel>();
    FakeChannel* quiet = silent.get();
    quiet->on_message = [](FakeChannel& channel, const Json& message)
    {
        if (Method(message) == "initialize")
        {
            Polite(channel, message);
        }
    };
    stuck.Start(std::move(silent), "", Json(), 0);
    stuck.Tick(0);
    stuck.Shutdown(100);
    stuck.Tick(1000);
    CHECK_FALSE(quiet->killed);
    stuck.Tick(100 + LspClient::ShutdownGraceMs);
    CHECK(quiet->killed);
    stuck.Tick(100 + LspClient::ShutdownGraceMs + 1);
    CHECK(stuck.GetState() == LspClient::State::Stopped);
}

TEST_CASE("lsp client: a crash, a refusal and garbage fail the client", "[editor][lsp]")
{
    {
        LspClient client;
        auto owned = std::make_unique<FakeChannel>();
        FakeChannel* channel = owned.get();
        client.Start(std::move(owned), "", Json(), 0);
        channel->running = false;
        CHECK(client.Tick(1));
        CHECK(client.GetState() == LspClient::State::Failed);
        CHECK(client.Error() == "the server exited");
    }
    {
        LspClient client;
        auto owned = std::make_unique<FakeChannel>();
        FakeChannel* channel = owned.get();
        client.Start(std::move(owned), "", Json(), 0);
        channel->Reply("{\"jsonrpc\":\"2.0\",\"id\":1,\"error\":{\"code\":-1,\"message\":\"no\"}}");
        client.Tick(1);
        CHECK(client.GetState() == LspClient::State::Failed);
        CHECK(client.Error() == "initialize failed: no");
        CHECK(client.Request("x", Json(), nullptr) == 0);
    }
    {
        LspClient client;
        auto owned = std::make_unique<FakeChannel>();
        FakeChannel* channel = owned.get();
        client.Start(std::move(owned), "", Json(), 0);
        channel->Raw("Nonsense\r\n\r\n");
        client.Tick(1);
        CHECK(client.GetState() == LspClient::State::Failed);
    }
}

TEST_CASE("lsp process: cat echoes what is written and ends on closed input", "[editor][lsp]")
{
    LspProcess process;
    std::string error;
    REQUIRE(process.Start({"/bin/sh", "-c", "cat; echo logged >&2"}, "/", {}, &error));
    const std::string message = Frame("{\"a\":1}");
    process.Write(message);
    std::string output;
    for (int i = 0; i < 1000 && output.size() < message.size(); ++i)
    {
        process.Pump();
        output += process.TakeOutput();
        usleep(2000);
    }
    CHECK(output == message);
    process.CloseInput();
    for (int i = 0; i < 1000 && process.Pump(); ++i)
    {
        usleep(2000);
    }
    CHECK_FALSE(process.Running());
    CHECK(process.ExitStatus() == 0);
    CHECK(process.Log() == "logged\n");
    CHECK(process.TakeOutput().empty());
}

TEST_CASE("lsp process: a large write is queued and a dead child is survived", "[editor][lsp]")
{
    LspProcess process;
    std::string error;
    REQUIRE(process.Start({"/bin/sh", "-c", "cat >/dev/null"}, "/", {}, &error));
    process.Write(std::string(1 << 20, 'x'));
    process.CloseInput();
    for (int i = 0; i < 5000 && process.Pump(); ++i)
    {
        usleep(2000);
    }
    CHECK_FALSE(process.Running());

    LspProcess dead;
    REQUIRE(dead.Start({"/bin/sh", "-c", "exit 4"}, "/", {}, &error));
    for (int i = 0; i < 1000 && dead.Pump(); ++i)
    {
        usleep(2000);
    }
    CHECK(dead.ExitStatus() == 4);
    dead.Write("late");
    CHECK_FALSE(dead.Pump());

    LspProcess missing;
    CHECK_FALSE(missing.Start({"/no/such/server"}, "/", {}, &error));
    CHECK(error.find("/no/such/server") == 0);
}

TEST_CASE("lsp process: kill ends a child that ignores its input", "[editor][lsp]")
{
    LspProcess process;
    std::string error;
    REQUIRE(process.Start({"/bin/sh", "-c", "sleep 30"}, "/", {}, &error));
    CHECK(process.Pump());
    process.Kill();
    for (int i = 0; i < 1000 && process.Pump(); ++i)
    {
        usleep(2000);
    }
    CHECK_FALSE(process.Running());
    CHECK(process.ExitStatus() == -1);
}

namespace
{

struct SessionFixture
{
    std::map<std::string, std::string> files;
    FakeChannel* channel = nullptr;
    int starts = 0;
    std::vector<std::pair<std::string, std::vector<Diagnostic>>> published;
    LspSession session;

    SessionFixture()
        : session(
              [this](const std::string& path, std::string* text)
              {
                  const auto found = files.find(path);
                  if (found == files.end())
                  {
                      return false;
                  }
                  *text = found->second;
                  return true;
              },
              [this](const std::string& path) { return files.count(path) != 0; })
    {
        files["/opt/bin/clangd"] = "";
        session.SetChannelFactory(
            [this](const std::string&, std::string*)
            {
                auto owned = std::make_unique<FakeChannel>();
                channel = owned.get();
                channel->on_message = Polite;
                ++starts;
                return std::unique_ptr<LspChannel>(std::move(owned));
            });
        session.SetDiagnosticsHandler([this](const std::string& path, std::vector<Diagnostic> found)
                                      { published.emplace_back(path, std::move(found)); });
        session.SetFolder("/opt/work/p", 0);
    }
};

} // namespace

TEST_CASE("lsp session: flags come from compile_commands.json or the defaults", "[editor][lsp]")
{
    std::map<std::string, std::string> files;
    files["/p/compile_commands.json"] =
        "[{\"directory\":\"/p\",\"command\":\"cc -DX=1 -c a.c -o a.o\",\"file\":\"a.c\"}]";
    const auto read = [&](const std::string& path, std::string* text)
    {
        const auto found = files.find(path);
        if (found == files.end())
        {
            return false;
        }
        *text = found->second;
        return true;
    };
    const auto exists = [&](const std::string& path) { return files.count(path) != 0; };

    const CompileFlags known = FlagsFor(Language::C, "/p/a.c", "/p", read, exists);
    CHECK(known.command[0] == "/opt/bin/clang");
    CHECK(known.command[1] == "-DX=1");
    CHECK(known.directory == "/p");

    const CompileFlags other = FlagsFor(Language::Cpp, "/p/b.cpp", "/p", read, exists);
    CHECK(other.command == std::vector<std::string>({"/opt/bin/clang++", "/p/b.cpp"}));
    const CompileFlags header = FlagsFor(Language::Cpp, "/p/b.h", "/p", read, exists);
    CHECK(header.command[1] == "-xc++-header");
}

TEST_CASE("lsp session: open, change, save, close and diagnostics", "[editor][lsp]")
{
    SessionFixture fixture;
    CHECK_FALSE(fixture.session.Serves(Language::Swift));
    CHECK(fixture.session.Serves(Language::C));
    fixture.session.Open("/opt/work/p/a.c", Language::C, "int main(void) { return 0 }\n", 0);
    CHECK(fixture.session.StatusText() == "Language server: Starting");
    CHECK_FALSE(fixture.session.Covers("/opt/work/p/a.c"));
    fixture.session.Tick(1);
    CHECK(fixture.session.StatusText() == "Language server: Ready");
    CHECK(fixture.session.Covers("/opt/work/p/a.c"));

    std::vector<std::string> methods;
    for (const Json& message : fixture.channel->received)
    {
        methods.push_back(Method(message));
    }
    CHECK(methods ==
          std::vector<std::string>({"initialize", "initialized", "workspace/didChangeConfiguration",
                                    "textDocument/didOpen"}));
    const Json& open = fixture.channel->received[3];
    CHECK(open.Find("params")->Find("textDocument")->Find("languageId")->AsString() == "c");
    CHECK(open.Find("params")->Find("textDocument")->Find("uri")->AsString() ==
          "file:///opt/work/p/a.c");

    fixture.session.Change("/opt/work/p/a.c", "int main(void) { return 0 }\n");
    CHECK(fixture.channel->received.size() == 4);
    fixture.session.Change("/opt/work/p/a.c", "int main(void) { return 0; }\n");
    CHECK(Method(fixture.channel->received.back()) == "textDocument/didChange");
    CHECK(fixture.channel->received.back()
              .Find("params")
              ->Find("textDocument")
              ->Find("version")
              ->AsInt() == 2);
    fixture.session.Save("/opt/work/p/a.c");
    CHECK(Method(fixture.channel->received.back()) == "textDocument/didSave");

    fixture.channel->Reply(
        "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":"
        "{\"uri\":\"file:///opt/work/p/a.c\",\"diagnostics\":["
        "{\"range\":{\"start\":{\"line\":0,\"character\":25},\"end\":{\"line\":0,\"character\":26}}"
        ","
        "\"severity\":1,\"message\":\"expected ';'\"},"
        "{\"range\":{\"start\":{\"line\":0,\"character\":4}},\"severity\":2,\"message\":\"w\"},"
        "{\"range\":{\"start\":{\"line\":0,\"character\":4}},\"severity\":4,\"message\":\"hint\"}]}"
        "}");
    fixture.channel->Reply(
        "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":"
        "{\"uri\":\"file:///elsewhere.c\",\"diagnostics\":[]}}");
    fixture.session.Tick(2);
    REQUIRE(fixture.published.size() == 1);
    CHECK(fixture.published[0].first == "/opt/work/p/a.c");
    const std::vector<Diagnostic>& found = fixture.published[0].second;
    REQUIRE(found.size() == 2);
    CHECK(found[0].line == 1);
    CHECK(found[0].column == 26);
    CHECK(found[0].severity == Severity::Error);
    CHECK(found[0].file == "/opt/work/p/a.c");
    CHECK(found[1].severity == Severity::Warning);

    fixture.session.Close("/opt/work/p/a.c");
    CHECK(Method(fixture.channel->received.back()) == "textDocument/didClose");
    CHECK_FALSE(fixture.session.Covers("/opt/work/p/a.c"));
}

TEST_CASE("lsp session: diagnostic columns count UTF-16 units", "[editor][lsp]")
{
    std::vector<Diagnostic> found;
    const std::string text = "x = \"\xC3\xA9\xF0\x9F\x98\x80z\";\n";
    LspSession::ConvertDiagnostics(
        Parsed("{\"uri\":\"file:///a.c\",\"diagnostics\":[{\"range\":{\"start\":{\"line\":0,"
               "\"character\":9}},\"severity\":1,\"message\":\"m\"}]}"),
        text, &found);
    REQUIRE(found.size() == 1);
    // "x = \"" is 5 units, e-acute 1, the emoji 2: unit 8 is the byte after the emoji.
    CHECK(found[0].column == 5 + 2 + 4 + 1 + 1);
}

TEST_CASE("lsp session: not served without the server, another language or a folder",
          "[editor][lsp]")
{
    SessionFixture fixture;
    fixture.files.erase("/opt/bin/clangd");
    CHECK_FALSE(fixture.session.Serves(Language::C));
    fixture.session.Open("/opt/work/p/a.c", Language::C, "", 0);
    CHECK(fixture.starts == 0);
    fixture.files["/opt/bin/clangd"] = "";
    fixture.session.SetEnabled(false);
    CHECK_FALSE(fixture.session.Serves(Language::C));
    fixture.session.SetEnabled(true);
    fixture.session.SetFolder("", 0);
    CHECK_FALSE(fixture.session.Serves(Language::C));
}

TEST_CASE("lsp session: a crashed server restarts and reopens the files, up to three times",
          "[editor][lsp]")
{
    SessionFixture fixture;
    fixture.session.Open("/opt/work/p/a.c", Language::C, "int x;\n", 0);
    fixture.session.Tick(1);
    for (int crash = 1; crash <= LspSession::MaxRestarts; ++crash)
    {
        fixture.channel->running = false;
        fixture.session.Tick(10 * crash);
        CHECK(fixture.starts == crash + 1);
        fixture.session.Tick(10 * crash + 1);
        CHECK(fixture.session.Covers("/opt/work/p/a.c"));
        CHECK(Method(fixture.channel->received.back()) == "textDocument/didOpen");
    }
    fixture.channel->running = false;
    fixture.session.Tick(100);
    CHECK(fixture.starts == LspSession::MaxRestarts + 1);
    CHECK(fixture.session.GetState() == LspClient::State::Failed);
    CHECK(fixture.session.StatusText() == "Language server: Failed (the server exited)");
}

TEST_CASE("lsp session: a new folder stops the server and starts another", "[editor][lsp]")
{
    SessionFixture fixture;
    fixture.session.Open("/opt/work/p/a.c", Language::C, "int x;\n", 0);
    fixture.session.Tick(1);
    FakeChannel* first = fixture.channel;
    fixture.session.SetFolder("/opt/work/q", 5);
    CHECK(fixture.session.Busy());
    fixture.session.Tick(6);
    fixture.session.Tick(7);
    CHECK(Method(first->received.back()) == "exit");
    fixture.session.Open("/opt/work/q/b.c", Language::C, "int y;\n", 7);
    fixture.session.Tick(8);
    CHECK(fixture.starts == 2);
    fixture.session.Tick(9);
    CHECK(fixture.session.Covers("/opt/work/q/b.c"));
    CHECK_FALSE(fixture.session.Covers("/opt/work/p/a.c"));
}
