#include "git_pktline.h"
#include "git_remote_support.h"
#include "http_message.h"
#include "tcp_client.h"
#include "user/tls/tls_client.h"

#include <algorithm>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace Http = FeatherOS::User::Http;
namespace Git = FeatherOS::User::Git;
namespace Tls = FeatherOS::User::Tls;
using FeatherOS::User::WriteAll;

// A git remote helper for http and https (git's own needs libcurl): smart HTTP only, with
// protocol v2 fetches done by "stateless-connect" and everything else by git send-pack and
// fetch-pack in their stateless-rpc mode, as git's remote-curl does.
namespace
{

constexpr char Program[] = "git-remote-https";
constexpr char UserAgent[] = "git/2.56.1 (FeatherOS)";
constexpr int MaximumRedirects = 5;
constexpr long ReceiveTimeoutSeconds = 120;
constexpr size_t MaximumDiscoveryBytes = 64UL << 20;
constexpr size_t MaximumRequestBytes = 128UL << 20;
constexpr int FailureExit = 128;

void Complain(const char* text)
{
    fprintf(stderr, "%s: %s\n", Program, text);
}

class Reader
{
public:
    explicit Reader(int descriptor) : m_descriptor(descriptor) {}

    // Bytes read: fewer than length at the end of the stream or on an error.
    size_t ReadFull(char* out, size_t length)
    {
        size_t done = 0;
        while (done < length)
        {
            if (m_position == m_length && !Fill())
            {
                break;
            }
            const size_t chunk = std::min(length - done, m_length - m_position);
            memcpy(out + done, m_buffer + m_position, chunk);
            m_position += chunk;
            done += chunk;
        }
        return done;
    }

    bool ReadLine(std::string* line)
    {
        line->clear();
        for (;;)
        {
            char character = 0;
            if (ReadFull(&character, 1) == 0)
            {
                return !line->empty();
            }
            if (character == '\n')
            {
                return true;
            }
            line->push_back(character);
        }
    }

private:
    bool Fill()
    {
        for (;;)
        {
            const ssize_t count = read(m_descriptor, m_buffer, sizeof(m_buffer));
            if (count < 0 && errno == EINTR)
            {
                continue;
            }
            if (count <= 0)
            {
                return false;
            }
            m_position = 0;
            m_length = static_cast<size_t>(count);
            return true;
        }
    }

    int m_descriptor;
    char m_buffer[16384] = {};
    size_t m_position = 0;
    size_t m_length = 0;
};

enum class ReadStatus
{
    Packet,
    EndOfStream,
    Failed,
};

// One packet, header included, appended to raw.
ReadStatus ReadPacket(Reader* reader, std::string* raw, Git::PacketKind* kind)
{
    char header[4];
    const size_t got = reader->ReadFull(header, sizeof(header));
    if (got == 0)
    {
        return ReadStatus::EndOfStream;
    }
    size_t length = 0;
    *kind = got < sizeof(header) ? Git::PacketKind::Invalid : Git::DecodeHeader(header, &length);
    if (*kind == Git::PacketKind::Invalid)
    {
        Complain("bad packet from git");
        return ReadStatus::Failed;
    }
    raw->append(header, sizeof(header));
    if (*kind == Git::PacketKind::Data)
    {
        const size_t start = raw->size();
        raw->resize(start + length - 4);
        if (reader->ReadFull(&(*raw)[start], length - 4) != length - 4)
        {
            Complain("cut-short packet from git");
            return ReadStatus::Failed;
        }
    }
    return ReadStatus::Packet;
}

struct Child
{
    pid_t pid = 0;
    int input = -1;
    int output = -1;
};

bool Spawn(const std::vector<std::string>& arguments, bool capture_output, Child* child)
{
    int to_child[2];
    int from_child[2] = {-1, -1};
    if (pipe2(to_child, O_CLOEXEC) != 0 || (capture_output && pipe2(from_child, O_CLOEXEC) != 0))
    {
        fprintf(stderr, "%s: pipe: %s\n", Program, strerror(errno));
        return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, to_child[0], STDIN_FILENO);
    if (capture_output)
    {
        posix_spawn_file_actions_adddup2(&actions, from_child[1], STDOUT_FILENO);
    }
    std::vector<char*> argv(arguments.size() + 1, nullptr);
    for (size_t i = 0; i < arguments.size(); ++i)
    {
        argv[i] = const_cast<char*>(arguments[i].c_str());
    }
    const int error = posix_spawnp(&child->pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(to_child[0]);
    if (capture_output)
    {
        close(from_child[1]);
    }
    if (error != 0)
    {
        fprintf(stderr, "%s: cannot run %s: %s\n", Program, argv[0], strerror(error));
        close(to_child[1]);
        if (capture_output)
        {
            close(from_child[0]);
        }
        return false;
    }
    child->input = to_child[1];
    child->output = from_child[0];
    return true;
}

// The child's exit status, or -1.
int Finish(Child* child)
{
    if (child->input >= 0)
    {
        close(child->input);
        child->input = -1;
    }
    if (child->output >= 0)
    {
        close(child->output);
        child->output = -1;
    }
    int status = 0;
    if (waitpid(child->pid, &status, 0) < 0)
    {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

std::string ReadFile(const std::string& path)
{
    std::string text;
    const int descriptor = open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
    {
        return text;
    }
    char buffer[1024];
    ssize_t count = 0;
    while ((count = read(descriptor, buffer, sizeof(buffer))) > 0)
    {
        text.append(buffer, static_cast<size_t>(count));
    }
    close(descriptor);
    return text;
}

std::string ReadAll(int descriptor)
{
    std::string text;
    char buffer[4096];
    ssize_t count = 0;
    while ((count = read(descriptor, buffer, sizeof(buffer))) > 0)
    {
        text.append(buffer, static_cast<size_t>(count));
    }
    return text;
}

class BodySink
{
public:
    virtual bool Write(const char* data, size_t length) = 0;

protected:
    ~BodySink() = default;
};

class StringSink final : public BodySink
{
public:
    explicit StringSink(size_t limit) : m_limit(limit) {}

    bool Write(const char* data, size_t length) override
    {
        if (m_text.size() + length > m_limit)
        {
            Complain("response too large");
            return false;
        }
        m_text.append(data, length);
        return true;
    }

    std::string& Text()
    {
        return m_text;
    }

private:
    std::string m_text;
    size_t m_limit;
};

class DescriptorSink final : public BodySink
{
public:
    explicit DescriptorSink(int descriptor) : m_descriptor(descriptor) {}

    bool Write(const char* data, size_t length) override
    {
        if (!WriteAll(m_descriptor, data, length))
        {
            fprintf(stderr, "%s: write: %s\n", Program, strerror(errno));
            return false;
        }
        return true;
    }

private:
    int m_descriptor;
};

struct Request
{
    const char* method = "GET";
    std::string path;
    std::string headers;
    const std::string* body = nullptr;
};

struct Reply
{
    int status = 0;
    std::string reason;
    std::string location;
};

struct Options
{
    int verbosity = 1;
    bool progress = false;
    bool thin = true;
    bool followtags = false;
    bool dry_run = false;
    bool atomic = false;
    bool cloning = false;
    bool update_shallow = false;
    bool check_connectivity = false;
    bool force_if_includes = false;
    std::string depth;
    std::string filter;
    std::vector<std::string> push_options;
    std::vector<std::string> cas;
};

class Remote
{
public:
    Remote(const std::string& url_text, Tls::Settings tls) : m_tls(tls)
    {
        std::string stripped;
        Git::SplitUserInfo(url_text, &stripped, &m_info);
        while (stripped.size() > 0 && stripped.back() == '/')
        {
            stripped.pop_back();
        }
        m_valid = Http::ParseUrl((stripped + "/").c_str(), &m_url) == Http::UrlStatus::Ok;
        m_base_path = m_url.path;
        if (m_info.has_user && m_info.has_password)
        {
            m_authorization = Git::BasicAuthorization(m_info.user, m_info.password);
        }
    }

    bool Valid() const
    {
        return m_valid;
    }

    Options& Settings()
    {
        return m_options;
    }

    int Serve();

private:
    void LoadConfig();

    struct Discovery
    {
        std::string service;
        int version = -1;
        std::string body;
        size_t offset = 0;
    };

    bool Call(const Request& request, BodySink* sink, Reply* reply);
    bool Send(const Request& request, BodySink* sink, Reply* reply);
    bool Authenticate();
    bool Prompt();
    bool Discover(const char* service, bool want_v2);
    bool Post(const char* service, const std::string& body, const char* protocol, BodySink* sink);
    bool RunRpc(const char* service, const std::vector<std::string>& arguments,
                const std::string& preamble, std::string* result);
    void List(bool for_push);
    int StatelessConnect(const std::string& service, Reader* input);
    int Fetch(const std::vector<std::string>& lines);
    int Push(const std::vector<std::string>& lines);
    void SetOption(const std::string& text);
    std::string PublicUrl() const;
    void ExplainStatus(const Reply& reply, const char* what) const;

    Tls::Settings m_tls;
    Http::Url m_url = {};
    Git::UserInfo m_info;
    std::string m_base_path;
    std::string m_authorization;
    std::string m_bundle;
    std::string m_extra_headers;
    bool m_valid = false;
    bool m_authentication_tried = false;
    Options m_options;
    Discovery m_discovery;
};

std::string Remote::PublicUrl() const
{
    return std::string(m_url.secure ? "https://" : "http://") + m_url.host +
           (strcmp(m_url.port, m_url.secure ? "443" : "80") == 0 ? ""
                                                                 : std::string(":") + m_url.port) +
           m_base_path;
}

bool Remote::Prompt()
{
    std::string request =
        "protocol=" + std::string(m_url.secure ? "https" : "http") + "\nhost=" + m_url.host;
    if (strcmp(m_url.port, m_url.secure ? "443" : "80") != 0)
    {
        request += std::string(":") + m_url.port;
    }
    request += '\n';
    if (m_info.has_user)
    {
        request += "username=" + m_info.user + "\n";
    }
    request += '\n';
    Child child;
    if (!Spawn({"git", "credential", "fill"}, true, &child))
    {
        return false;
    }
    WriteAll(child.input, request.data(), request.size());
    close(child.input);
    child.input = -1;
    const std::string reply = ReadAll(child.output);
    if (Finish(&child) != 0)
    {
        return false;
    }
    Git::UserInfo given;
    size_t start = 0;
    while (start < reply.size())
    {
        size_t end = reply.find('\n', start);
        if (end == std::string::npos)
        {
            end = reply.size();
        }
        const std::string line = reply.substr(start, end - start);
        start = end + 1;
        if (line.compare(0, 9, "username=") == 0)
        {
            given.user = line.substr(9);
            given.has_user = true;
        }
        else if (line.compare(0, 9, "password=") == 0)
        {
            given.password = line.substr(9);
            given.has_password = true;
        }
    }
    if (!given.has_user || !given.has_password)
    {
        return false;
    }
    m_authorization = Git::BasicAuthorization(given.user, given.password);
    return true;
}

bool Remote::Authenticate()
{
    if (m_authentication_tried)
    {
        return false;
    }
    m_authentication_tried = true;
    if (!m_authorization.empty())
    {
        return false;
    }
    Git::UserInfo stored = m_info;
    std::string file;
    const char* home = getenv("HOME");
    const char* config = getenv("XDG_CONFIG_HOME");
    std::vector<std::string> candidates;
    if (home != nullptr)
    {
        candidates.push_back(std::string(home) + "/.git-credentials");
    }
    candidates.push_back(
        std::string(config != nullptr
                        ? config
                        : (home != nullptr ? std::string(home) + "/.config" : std::string())) +
        "/git/credentials");
    for (const std::string& candidate : candidates)
    {
        file = ReadFile(candidate);
        if (!file.empty() &&
            Git::LookupStoredCredential(file, m_url.secure, m_url.host, m_url.port, &stored))
        {
            m_authorization = Git::BasicAuthorization(stored.user, stored.password);
            return true;
        }
    }
    return Prompt();
}

bool Remote::Call(const Request& request, BodySink* sink, Reply* reply)
{
    for (;;)
    {
        *reply = Reply();
        if (!Send(request, sink, reply))
        {
            return false;
        }
        if (reply->status != 401 || !Authenticate())
        {
            return true;
        }
    }
}

bool Remote::Send(const Request& request, BodySink* sink, Reply* reply)
{
    const bool literal_ipv6 = strchr(m_url.host, ':') != nullptr;
    const bool default_port = strcmp(m_url.port, m_url.secure ? "443" : "80") == 0;
    std::string head = std::string(request.method) + " " + request.path +
                       " HTTP/1.1\r\nHost: " + (literal_ipv6 ? "[" : "") + m_url.host +
                       (literal_ipv6 ? "]" : "") +
                       (default_port ? "" : std::string(":") + m_url.port) +
                       "\r\nUser-Agent: " + UserAgent + "\r\nAccept: */*\r\n";
    if (!m_authorization.empty())
    {
        head += "Authorization: " + m_authorization + "\r\n";
    }
    head += m_extra_headers + request.headers;
    if (request.body != nullptr)
    {
        head += "Content-Length: " +
                std::to_string(static_cast<unsigned long long>(request.body->size())) + "\r\n";
    }
    head += "Connection: close\r\n\r\n";
    if (m_options.verbosity > 1)
    {
        fprintf(stderr, "%s %s\n", request.method, request.path.c_str());
    }

    const int connection =
        FeatherOS::User::Connect(Program, m_url.host, m_url.port, AF_UNSPEC, SOCK_STREAM);
    if (connection < 0)
    {
        return false;
    }
    const timeval timeout = {.tv_sec = ReceiveTimeoutSeconds, .tv_usec = 0};
    setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    Tls::Session* secure = nullptr;
    if (m_url.secure)
    {
        char error[200];
        secure = Tls::Session::Open(connection, m_url.host, m_tls, error, sizeof(error));
        if (secure == nullptr)
        {
            fprintf(stderr, "%s: %s\n", Program, error);
            close(connection);
            return false;
        }
    }
    const auto send_all = [&](const char* data, size_t length)
    {
        return secure != nullptr ? secure->Write(data, length)
                                 : FeatherOS::User::SendAll(connection, data, length);
    };
    bool ok = send_all(head.data(), head.size()) &&
              (request.body == nullptr || send_all(request.body->data(), request.body->size()));
    if (!ok)
    {
        fprintf(stderr, "%s: %s\n", Program, secure != nullptr ? secure->Error() : strerror(errno));
    }

    Http::ResponseParser parser;
    char buffer[8192];
    bool reported = false;
    while (ok && !parser.Done())
    {
        const ssize_t received = secure != nullptr ? secure->Read(buffer, sizeof(buffer))
                                                   : recv(connection, buffer, sizeof(buffer), 0);
        if (received < 0)
        {
            fprintf(stderr, "%s: %s\n", Program,
                    secure != nullptr ? secure->Error()
                                      : (errno == EAGAIN ? "timed out" : strerror(errno)));
            ok = false;
            break;
        }
        const size_t body = received == 0 ? 0 : parser.Feed(buffer, static_cast<size_t>(received));
        if (received == 0 ? !parser.Finish() : parser.Error() != Http::ResponseError::None)
        {
            fprintf(stderr, "%s: %s\n", Program, Http::ResponseErrorText(parser.Error()));
            ok = false;
            break;
        }
        if (parser.HeadersComplete() && !reported)
        {
            reported = true;
            reply->status = parser.Status();
            reply->reason = parser.Reason();
            reply->location = parser.Location();
        }
        if (body > 0 && reply->status >= 200 && reply->status <= 299 && !sink->Write(buffer, body))
        {
            ok = false;
        }
        if (received == 0)
        {
            break;
        }
    }
    if (secure != nullptr)
    {
        secure->Close();
    }
    close(connection);
    return ok;
}

void Remote::ExplainStatus(const Reply& reply, const char* what) const
{
    if (reply.status == 404)
    {
        fprintf(stderr, "fatal: repository '%s' not found\n", PublicUrl().c_str());
    }
    else if (reply.status == 401 || reply.status == 403)
    {
        fprintf(stderr, "fatal: Authentication failed for '%s'\n", PublicUrl().c_str());
    }
    else
    {
        fprintf(stderr, "fatal: unable to access '%s': %s: %d %s\n", PublicUrl().c_str(), what,
                reply.status, reply.reason.c_str());
    }
}

bool Remote::Discover(const char* service, bool want_v2)
{
    if (m_discovery.service == service && (m_discovery.version == 2) == want_v2)
    {
        return true;
    }
    for (int redirects = 0; redirects <= MaximumRedirects; ++redirects)
    {
        StringSink sink(MaximumDiscoveryBytes);
        Request request;
        request.path = Git::DiscoveryPath(m_base_path, service);
        request.headers = "Pragma: no-cache\r\n";
        if (want_v2)
        {
            request.headers += "Git-Protocol: version=2\r\n";
        }
        Reply reply;
        if (!Call(request, &sink, &reply))
        {
            return false;
        }
        const bool redirect = reply.status == 301 || reply.status == 302 || reply.status == 303 ||
                              reply.status == 307 || reply.status == 308;
        if (redirect && !reply.location.empty())
        {
            Http::Url target;
            Http::Url here = m_url;
            snprintf(here.path, sizeof(here.path), "%s", request.path.c_str());
            if (Http::ResolveUrl(here, reply.location.c_str(), &target) != Http::UrlStatus::Ok ||
                (m_url.secure && !target.secure))
            {
                fprintf(stderr, "%s: refusing the redirect to %s\n", Program,
                        reply.location.c_str());
                return false;
            }
            std::string base;
            if (!Git::BaseFromDiscoveryPath(target.path, service, &base))
            {
                fprintf(stderr, "%s: redirect to %s is not a repository\n", Program,
                        reply.location.c_str());
                return false;
            }
            if (strcmp(target.host, m_url.host) != 0 || strcmp(target.port, m_url.port) != 0)
            {
                m_authorization.clear();
                m_authentication_tried = false;
            }
            m_url = target;
            m_base_path = base;
            continue;
        }
        if (reply.status < 200 || reply.status > 299)
        {
            ExplainStatus(reply, "info/refs");
            return false;
        }
        Git::Advertisement advertisement = {};
        const Git::AdvertisementStatus status =
            Git::ParseAdvertisement(sink.Text(), service, &advertisement);
        if (status == Git::AdvertisementStatus::NotSmart)
        {
            fprintf(stderr,
                    "fatal: '%s' is not a smart HTTP git server (dumb HTTP is not supported)\n",
                    PublicUrl().c_str());
            return false;
        }
        if (status != Git::AdvertisementStatus::Ok)
        {
            Complain("malformed ref advertisement");
            return false;
        }
        m_discovery.service = service;
        m_discovery.version = advertisement.version;
        m_discovery.body = std::move(sink.Text());
        m_discovery.offset = advertisement.body_offset;
        return true;
    }
    Complain("too many redirects");
    return false;
}

bool Remote::Post(const char* service, const std::string& body, const char* protocol,
                  BodySink* sink)
{
    Request request;
    request.method = "POST";
    request.path = m_base_path + service;
    request.headers = std::string("Content-Type: application/x-") + service +
                      "-request\r\nAccept: application/x-" + service + "-result\r\n";
    if (protocol != nullptr)
    {
        request.headers += std::string("Git-Protocol: ") + protocol + "\r\n";
    }
    request.body = &body;
    if (m_options.verbosity > 1)
    {
        fprintf(stderr, "POST %s (%zu bytes)\n", service, body.size());
    }
    Reply reply;
    if (!Call(request, sink, &reply))
    {
        return false;
    }
    if (reply.status < 200 || reply.status > 299)
    {
        ExplainStatus(reply, service);
        return false;
    }
    return true;
}

bool Remote::RunRpc(const char* service, const std::vector<std::string>& arguments,
                    const std::string& preamble, std::string* result)
{
    Child child;
    if (!Spawn(arguments, true, &child))
    {
        return false;
    }
    bool ok = WriteAll(child.input, preamble.data(), preamble.size()) &&
              WriteAll(child.input, m_discovery.body.data() + m_discovery.offset,
                       m_discovery.body.size() - m_discovery.offset);
    Reader reader(child.output);
    DescriptorSink to_child(child.input);
    // send-pack ends its commands with a flush and the pack with another one; both belong to one
    // POST.
    while (ok)
    {
        std::string request;
        bool ended = false;
        bool any = false;
        for (;;)
        {
            Git::PacketKind kind = Git::PacketKind::Data;
            std::string packet;
            const ReadStatus status = ReadPacket(&reader, &packet, &kind);
            if (status == ReadStatus::Failed)
            {
                ok = false;
                break;
            }
            if (status == ReadStatus::EndOfStream)
            {
                ended = true;
                break;
            }
            if (kind == Git::PacketKind::Flush)
            {
                ended = !any;
                break;
            }
            // The child wraps each request chunk in a packet; the server wants the bare payload.
            request.append(packet, 4, std::string::npos);
            any = true;
            if (request.size() > MaximumRequestBytes)
            {
                Complain("request too large (limit 128 MiB)");
                ok = false;
                break;
            }
        }
        if (!ok || ended)
        {
            break;
        }
        ok = Post(service, request, nullptr, &to_child);
    }
    close(child.input);
    child.input = -1;
    if (ok)
    {
        *result = ReadAll(child.output);
    }
    const int status = Finish(&child);
    return ok && status == 0;
}

void Remote::List(bool for_push)
{
    const char* service = for_push ? "git-receive-pack" : "git-upload-pack";
    if (!Discover(service, false))
    {
        exit(FailureExit);
    }
    Git::RefList list;
    if (m_discovery.version == 2 || !Git::ParseRefs(m_discovery.body, m_discovery.offset, &list))
    {
        fprintf(stderr, "fatal: %s\n",
                list.error.empty() ? "malformed ref advertisement" : list.error.c_str());
        exit(FailureExit);
    }
    const std::string text = Git::FormatRefList(list);
    WriteAll(STDOUT_FILENO, text.data(), text.size());
}

int Remote::StatelessConnect(const std::string& service, Reader* input)
{
    if (service != "git-upload-pack")
    {
        WriteAll(STDOUT_FILENO, "fallback\n", 9);
        return -1;
    }
    if (!Discover("git-upload-pack", true))
    {
        return FailureExit;
    }
    if (m_discovery.version != 2)
    {
        WriteAll(STDOUT_FILENO, "fallback\n", 9);
        return -1;
    }
    WriteAll(STDOUT_FILENO, "\n", 1);
    DescriptorSink to_git(STDOUT_FILENO);
    if (!to_git.Write(m_discovery.body.data(), m_discovery.body.size()))
    {
        return FailureExit;
    }
    for (;;)
    {
        std::string request;
        bool any = false;
        for (;;)
        {
            Git::PacketKind kind = Git::PacketKind::Data;
            const ReadStatus status = ReadPacket(input, &request, &kind);
            if (status == ReadStatus::Failed)
            {
                return FailureExit;
            }
            if (status == ReadStatus::EndOfStream)
            {
                return 0;
            }
            if (kind == Git::PacketKind::Flush)
            {
                break;
            }
            any = true;
            if (request.size() > MaximumRequestBytes)
            {
                Complain("request too large (limit 128 MiB)");
                return FailureExit;
            }
        }
        if (!any)
        {
            return 0;
        }
        if (!Post("git-upload-pack", request, "version=2", &to_git))
        {
            return FailureExit;
        }
        WriteAll(STDOUT_FILENO, "0002", 4);
    }
}

int Remote::Fetch(const std::vector<std::string>& lines)
{
    if (!Discover("git-upload-pack", false))
    {
        return FailureExit;
    }
    if (m_discovery.version == 2)
    {
        Complain("this server needs protocol v2, which the fetch command cannot speak");
        return FailureExit;
    }
    std::vector<std::string> arguments = {"git", "fetch-pack", "--stateless-rpc", "--stdin",
                                          "--lock-pack"};
    if (m_options.followtags)
    {
        arguments.push_back("--include-tag");
    }
    if (m_options.thin)
    {
        arguments.push_back("--thin");
    }
    if (m_options.verbosity >= 3)
    {
        arguments.push_back("-v");
        arguments.push_back("-v");
    }
    if (m_options.check_connectivity)
    {
        arguments.push_back("--check-self-contained-and-connected");
    }
    if (m_options.cloning)
    {
        arguments.push_back("--cloning");
    }
    if (m_options.update_shallow)
    {
        arguments.push_back("--update-shallow");
    }
    if (!m_options.progress)
    {
        arguments.push_back("--no-progress");
    }
    if (!m_options.depth.empty())
    {
        arguments.push_back("--depth=" + m_options.depth);
    }
    if (!m_options.filter.empty())
    {
        arguments.push_back("--filter=" + m_options.filter);
    }
    arguments.push_back(PublicUrl());
    std::string preamble;
    for (const std::string& line : lines)
    {
        if (line.compare(0, 6, "fetch ") != 0)
        {
            fprintf(stderr, "%s: unknown command '%s'\n", Program, line.c_str());
            return FailureExit;
        }
        const std::string spec = line.substr(6) + "\n";
        Git::AppendPacket(&preamble, spec.data(), spec.size());
    }
    Git::AppendFlush(&preamble);
    std::string result;
    if (!RunRpc("git-upload-pack", arguments, preamble, &result))
    {
        return FailureExit;
    }
    WriteAll(STDOUT_FILENO, result.data(), result.size());
    WriteAll(STDOUT_FILENO, "\n", 1);
    return 0;
}

int Remote::Push(const std::vector<std::string>& lines)
{
    if (!Discover("git-receive-pack", false))
    {
        return FailureExit;
    }
    std::vector<std::string> arguments = {"git", "send-pack", "--stateless-rpc", "--helper-status"};
    if (m_options.thin)
    {
        arguments.push_back("--thin");
    }
    if (m_options.dry_run)
    {
        arguments.push_back("--dry-run");
    }
    if (m_options.atomic)
    {
        arguments.push_back("--atomic");
    }
    if (m_options.verbosity == 0)
    {
        arguments.push_back("--quiet");
    }
    else if (m_options.verbosity > 1)
    {
        arguments.push_back("--verbose");
    }
    for (const std::string& option : m_options.push_options)
    {
        arguments.push_back("--push-option=" + option);
    }
    arguments.push_back(m_options.progress ? "--progress" : "--no-progress");
    for (const std::string& lease : m_options.cas)
    {
        arguments.push_back(lease);
    }
    arguments.push_back(PublicUrl());
    if (m_options.force_if_includes)
    {
        arguments.push_back("--force-if-includes");
    }
    arguments.push_back("--stdin");
    std::string preamble;
    for (const std::string& line : lines)
    {
        if (line.compare(0, 5, "push ") != 0)
        {
            fprintf(stderr, "%s: unknown command '%s'\n", Program, line.c_str());
            return FailureExit;
        }
        const std::string spec = line.substr(5) + "\n";
        Git::AppendPacket(&preamble, spec.data(), spec.size());
    }
    Git::AppendFlush(&preamble);
    std::string result;
    const bool ok = RunRpc("git-receive-pack", arguments, preamble, &result);
    WriteAll(STDOUT_FILENO, result.data(), result.size());
    WriteAll(STDOUT_FILENO, "\n", 1);
    return ok ? 0 : FailureExit;
}

void Remote::SetOption(const std::string& text)
{
    const size_t space = text.find(' ');
    const std::string name = text.substr(0, space);
    const std::string value = space == std::string::npos ? "true" : text.substr(space + 1);
    const bool truth = value == "true";
    const bool boolean = value == "true" || value == "false";
    const char* answer = "ok\n";
    const auto flag = [&](bool* target)
    {
        if (boolean)
        {
            *target = truth;
        }
        else
        {
            answer = "error invalid value\n";
        }
    };
    if (name == "verbosity")
    {
        m_options.verbosity = static_cast<int>(strtol(value.c_str(), nullptr, 10));
    }
    else if (name == "progress")
    {
        flag(&m_options.progress);
    }
    else if (name == "followtags")
    {
        flag(&m_options.followtags);
    }
    else if (name == "dry-run")
    {
        flag(&m_options.dry_run);
    }
    else if (name == "atomic")
    {
        flag(&m_options.atomic);
    }
    else if (name == "cloning")
    {
        flag(&m_options.cloning);
    }
    else if (name == "update-shallow")
    {
        flag(&m_options.update_shallow);
    }
    else if (name == "check-connectivity")
    {
        flag(&m_options.check_connectivity);
    }
    else if (name == "force-if-includes")
    {
        flag(&m_options.force_if_includes);
    }
    else if (name == "depth")
    {
        m_options.depth = value;
    }
    else if (name == "filter")
    {
        m_options.filter = value;
    }
    else if (name == "push-option")
    {
        m_options.push_options.push_back(value);
    }
    else if (name == "cas")
    {
        m_options.cas.push_back("--force-with-lease=" + value);
    }
    else
    {
        answer = "unsupported\n";
    }
    WriteAll(STDOUT_FILENO, answer, strlen(answer));
}

void Remote::LoadConfig()
{
    Child child;
    if (!Spawn({"git", "config", "--get-regexp", "^http\\."}, true, &child))
    {
        return;
    }
    close(child.input);
    child.input = -1;
    const std::string text = ReadAll(child.output);
    Finish(&child);
    Git::HttpConfig config;
    Git::ParseHttpConfig(text, &config);
    if (getenv("GIT_SSL_CAINFO") == nullptr && !config.ca_info.empty())
    {
        m_bundle = config.ca_info;
        m_tls.bundle_path = m_bundle.c_str();
    }
    if (getenv("GIT_SSL_NO_VERIFY") == nullptr && !config.verify)
    {
        m_tls.insecure = true;
    }
    for (const std::string& header : config.extra_headers)
    {
        m_extra_headers += header + "\r\n";
    }
}

int Remote::Serve()
{
    LoadConfig();
    Reader input(STDIN_FILENO);
    std::string line;
    while (input.ReadLine(&line) && !line.empty())
    {
        if (line == "capabilities")
        {
            constexpr char Capabilities[] = "stateless-connect\nfetch\noption\npush\n\n";
            WriteAll(STDOUT_FILENO, Capabilities, sizeof(Capabilities) - 1);
        }
        else if (line.compare(0, 7, "option ") == 0)
        {
            SetOption(line.substr(7));
        }
        else if (line == "list" || line.compare(0, 5, "list ") == 0)
        {
            List(line.find("for-push") != std::string::npos);
        }
        else if (line.compare(0, 6, "fetch ") == 0 || line.compare(0, 5, "push ") == 0)
        {
            const bool fetching = line[0] == 'f';
            std::vector<std::string> lines;
            do
            {
                lines.push_back(line);
            } while (input.ReadLine(&line) && !line.empty());
            const int status = fetching ? Fetch(lines) : Push(lines);
            if (status != 0)
            {
                return status;
            }
        }
        else if (line.compare(0, 18, "stateless-connect ") == 0)
        {
            const int status = StatelessConnect(line.substr(18), &input);
            if (status >= 0)
            {
                return status;
            }
        }
        else
        {
            fprintf(stderr, "%s: unknown command '%s' from git\n", Program, line.c_str());
            return 1;
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s <remote> [<url>]\n", Program);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    const char* url = argc > 2 ? argv[2] : argv[1];
    Tls::Settings tls;
    if (const char* bundle = getenv("GIT_SSL_CAINFO"); bundle != nullptr && bundle[0] != '\0')
    {
        tls.bundle_path = bundle;
    }
    if (const char* insecure = getenv("GIT_SSL_NO_VERIFY");
        insecure != nullptr && insecure[0] != '\0')
    {
        tls.insecure = true;
    }
    Remote remote(url, tls);
    if (!remote.Valid())
    {
        fprintf(stderr, "%s: %s: not an http or https URL\n", Program, url);
        return 1;
    }
    return remote.Serve();
}
