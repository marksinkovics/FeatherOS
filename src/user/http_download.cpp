#include "http_download.h"

#include "http_message.h"
#include "tcp_client.h"
#include "user/tls/tls_client.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

namespace FeatherOS::User::Http
{

namespace
{

constexpr int MaximumRedirects = 5;
constexpr long ReceiveTimeoutSeconds = 30;

enum class Outcome
{
    Done,
    Redirected,
    Stopped,
    Failed,
};

long long Milliseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

bool IsRedirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

const char* UrlStatusText(Http::UrlStatus status)
{
    switch (status)
    {
    case Http::UrlStatus::Ok:
        return "no error";
    case Http::UrlStatus::UnsupportedScheme:
        return "only http and https URLs are supported";
    case Http::UrlStatus::Malformed:
        return "malformed URL";
    case Http::UrlStatus::TooLong:
        return "URL too long";
    }
    return "bad URL";
}

// One request and its response. A redirect leaves its target in next.
Outcome Get(const char* program, const Url& url, int family, DownloadSink* sink, Url* next,
            const Tls::Settings& tls)
{
    char buffer[4096];
    const size_t request_length = BuildRequest(url, buffer, sizeof(buffer));
    if (request_length == 0)
    {
        fprintf(stderr, "%s: URL too long\n", program);
        return Outcome::Failed;
    }
    const int connection =
        FeatherOS::User::Connect(program, url.host, url.port, family, SOCK_STREAM);
    if (connection < 0)
    {
        return Outcome::Failed;
    }
    const timeval timeout = {.tv_sec = ReceiveTimeoutSeconds, .tv_usec = 0};
    setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    Tls::Session* secure = nullptr;
    if (url.secure)
    {
        char error[200];
        secure = Tls::Session::Open(connection, url.host, tls, error, sizeof(error));
        if (secure == nullptr)
        {
            fprintf(stderr, "%s: %s\n", program, error);
            close(connection);
            return Outcome::Failed;
        }
    }
    if (secure != nullptr ? !secure->Write(buffer, request_length)
                          : !FeatherOS::User::SendAll(connection, buffer, request_length))
    {
        fprintf(stderr, "%s: %s\n", program, secure != nullptr ? secure->Error() : strerror(errno));
        if (secure != nullptr)
        {
            secure->Close();
        }
        close(connection);
        return Outcome::Failed;
    }

    ResponseParser parser;
    Outcome outcome = Outcome::Failed;
    bool begun = false;
    long long last_received = Milliseconds();
    for (;;)
    {
        const int wait = sink->Wait();
        if (wait == 0)
        {
            outcome = Outcome::Stopped;
            break;
        }
        if (wait > 0 && (secure == nullptr || !secure->HasPending()))
        {
            pollfd descriptor = {.fd = connection, .events = POLLIN, .revents = 0};
            if (poll(&descriptor, 1, wait) == 0)
            {
                if (Milliseconds() - last_received < ReceiveTimeoutSeconds * 1000)
                {
                    continue;
                }
                fprintf(stderr, "%s: timed out\n", program);
                break;
            }
        }
        const ssize_t received = secure != nullptr ? secure->Read(buffer, sizeof(buffer))
                                                   : recv(connection, buffer, sizeof(buffer), 0);
        if (received < 0)
        {
            fprintf(stderr, "%s: %s\n", program,
                    secure != nullptr ? secure->Error()
                                      : (errno == EAGAIN ? "timed out" : strerror(errno)));
            break;
        }
        last_received = Milliseconds();
        const size_t body = received == 0 ? 0 : parser.Feed(buffer, static_cast<size_t>(received));
        if (received == 0 ? !parser.Finish() : parser.Error() != ResponseError::None)
        {
            fprintf(stderr, "%s: %s\n", program, ResponseErrorText(parser.Error()));
            break;
        }
        if (parser.HeadersComplete() && !begun)
        {
            const int status = parser.Status();
            if (IsRedirect(status) && parser.Location()[0] != '\0')
            {
                const UrlStatus resolved = ResolveUrl(url, parser.Location(), next);
                if (resolved == UrlStatus::Ok)
                {
                    outcome = Outcome::Redirected;
                }
                else
                {
                    fprintf(stderr, "%s: redirect to %s: %s\n", program, parser.Location(),
                            UrlStatusText(resolved));
                }
                break;
            }
            if (status < 200 || status > 299)
            {
                fprintf(stderr, "%s: %d %s\n", program, status, parser.Reason());
                break;
            }
            if (!sink->Begin())
            {
                break;
            }
            begun = true;
        }
        if (body > 0 && !sink->Write(buffer, body))
        {
            break;
        }
        if (parser.Done())
        {
            outcome = Outcome::Done;
            break;
        }
    }
    if (secure != nullptr)
    {
        secure->Close();
    }
    close(connection);
    return outcome;
}

} // namespace

DownloadResult Download(const char* program, const char* argument, int family, DownloadSink* sink,
                        const Tls::Settings& tls)
{
    char text[MaximumHostLength + MaximumPathLength + 32];
    const bool has_scheme = strstr(argument, "://") != nullptr;
    if (snprintf(text, sizeof(text), "%s%s", has_scheme ? "" : "http://", argument) >=
        static_cast<int>(sizeof(text)))
    {
        fprintf(stderr, "%s: %s\n", program, UrlStatusText(UrlStatus::TooLong));
        return DownloadResult::Failed;
    }
    Url url;
    const UrlStatus status = ParseUrl(text, &url);
    if (status != UrlStatus::Ok)
    {
        fprintf(stderr, "%s: %s: %s\n", program, argument, UrlStatusText(status));
        return DownloadResult::Failed;
    }

    for (int redirects = 0; redirects <= MaximumRedirects; ++redirects)
    {
        Url next;
        switch (Get(program, url, family, sink, &next, tls))
        {
        case Outcome::Done:
            return DownloadResult::Done;
        case Outcome::Stopped:
            return DownloadResult::Stopped;
        case Outcome::Failed:
            return DownloadResult::Failed;
        case Outcome::Redirected:
            if (url.secure && !next.secure)
            {
                fprintf(stderr, "%s: refusing a redirect from https to http (%s)\n", program,
                        next.host);
                return DownloadResult::Failed;
            }
            url = next;
            break;
        }
    }
    fprintf(stderr, "%s: too many redirects\n", program);
    return DownloadResult::Failed;
}

} // namespace FeatherOS::User::Http
