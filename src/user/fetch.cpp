#include "command_line.h"
#include "http_download.h"
#include "tcp_client.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Http = FeatherOS::User::Http;

constexpr char Usage[] = "usage: fetch [-4 | -6] [-k] [--cacert file] [-o file] url";
constexpr char Help[] =
    "Gets an http or https URL with HTTP/1.1 and writes the body to standard output, or with -o\n"
    "to a file. A URL without a scheme means http. Follows up to 5 redirects (not from https to\n"
    "http), and fails on a status outside 2xx. An https server's certificate must chain to a root\n"
    "in /system/etc/ssl/cert.pem, or in the file --cacert names, and must match the host name\n"
    "and be valid on the clock's date; -k accepts any certificate and any clock.";

namespace
{

// Opens output only once a successful response arrives, so a failure leaves an existing file
// alone.
class Output final : public Http::DownloadSink
{
public:
    explicit Output(const char* path) : m_path(path), m_descriptor(-1), m_bytes(0) {}
    ~Output()
    {
        if (m_descriptor > STDERR_FILENO)
        {
            close(m_descriptor);
        }
    }
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;

    bool Begin() override
    {
        if (m_path == nullptr)
        {
            m_descriptor = STDOUT_FILENO;
            return true;
        }
        m_descriptor = open(m_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (m_descriptor < 0)
        {
            fprintf(stderr, "fetch: %s: %s\n", m_path, strerror(errno));
            return false;
        }
        return true;
    }

    bool Write(const char* data, size_t length) override
    {
        if (!FeatherOS::User::WriteAll(m_descriptor, data, length))
        {
            fprintf(stderr, "fetch: %s: %s\n", m_path != nullptr ? m_path : "output",
                    strerror(errno));
            return false;
        }
        m_bytes += length;
        return true;
    }

    const char* Path() const
    {
        return m_path;
    }

    unsigned long long Bytes() const
    {
        return m_bytes;
    }

private:
    const char* m_path;
    int m_descriptor;
    unsigned long long m_bytes;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Usage);
        puts(Help);
        return 0;
    }
    int family = AF_UNSPEC;
    const char* output_path = nullptr;
    FeatherOS::User::Tls::Settings tls;
    int first = 1;
    for (; first < argc && argv[first][0] == '-'; ++first)
    {
        if (strcmp(argv[first], "-4") == 0)
        {
            family = AF_INET;
        }
        else if (strcmp(argv[first], "-6") == 0)
        {
            family = AF_INET6;
        }
        else if (strcmp(argv[first], "-k") == 0 || strcmp(argv[first], "--insecure") == 0)
        {
            tls.insecure = true;
        }
        else if (strcmp(argv[first], "--cacert") == 0 && first + 1 < argc)
        {
            tls.bundle_path = argv[++first];
        }
        else if (strcmp(argv[first], "-o") == 0 && first + 1 < argc)
        {
            output_path = argv[++first];
        }
        else
        {
            puts(Usage);
            return 2;
        }
    }
    if (argc - first != 1)
    {
        puts(Usage);
        return 2;
    }

    Output output(output_path);
    if (Http::Download("fetch", argv[first], family, &output, tls) != Http::DownloadResult::Done)
    {
        return 1;
    }
    if (output.Path() != nullptr)
    {
        printf("fetch: saved %llu bytes to %s\n", output.Bytes(), output.Path());
    }
    return 0;
}
