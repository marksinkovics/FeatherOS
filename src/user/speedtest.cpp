#include "command_line.h"
#include "http_download.h"
#include "transfer_rate.h"

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

namespace Http = FeatherOS::User::Http;

constexpr char Usage[] = "usage: speedtest [-4 | -6] [-t seconds] url";
constexpr char Help[] =
    "Downloads an http URL, discards the body and prints its size, time and rate, with a line\n"
    "each second on standard error. -t stops after that many seconds. MB and Mb are 10^6.";

namespace
{

constexpr unsigned long long Second = 1000000;

unsigned long long Microseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<unsigned long long>(now.tv_sec) * Second + now.tv_nsec / 1000;
}

class Meter final : public Http::DownloadSink
{
public:
    // 0 for no limit.
    explicit Meter(unsigned long long limit) : m_limit(limit) {}

    bool Begin() override
    {
        return true;
    }

    bool Write(const char*, size_t length) override
    {
        m_bytes += length;
        return true;
    }

    // The clock starts at the first wait, once the request is sent.
    int Wait() override
    {
        if (m_start == 0)
        {
            m_start = Microseconds();
        }
        const unsigned long long elapsed = Elapsed();
        if (m_limit != 0 && elapsed >= m_limit)
        {
            return 0;
        }
        if (elapsed >= m_report)
        {
            char line[128];
            FeatherOS::User::FormatTransfer(m_bytes, elapsed, line, sizeof(line));
            fprintf(stderr, "%s\n", line);
            m_report = (elapsed / Second + 1) * Second;
        }
        unsigned long long next = m_report;
        if (m_limit != 0 && m_limit < next)
        {
            next = m_limit;
        }
        return static_cast<int>((next - elapsed) / 1000) + 1;
    }

    unsigned long long Bytes() const
    {
        return m_bytes;
    }

    unsigned long long Elapsed() const
    {
        return m_start == 0 ? 0 : Microseconds() - m_start;
    }

private:
    unsigned long long m_limit;
    unsigned long long m_start = 0;
    unsigned long long m_report = Second;
    unsigned long long m_bytes = 0;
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
    unsigned long long limit = 0;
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
        else if (strcmp(argv[first], "-t") == 0 && first + 1 < argc &&
                 FeatherOS::User::ParseSeconds(argv[first + 1], &limit) && limit >= 1000)
        {
            limit /= 1000;
            ++first;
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

    Meter meter(limit);
    if (Http::Download("speedtest", argv[first], family, &meter) == Http::DownloadResult::Failed)
    {
        return 1;
    }
    char line[128];
    FeatherOS::User::FormatTransfer(meter.Bytes(), meter.Elapsed(), line, sizeof(line));
    printf("speedtest: %s\n", line);
    return 0;
}
