#include "command_line.h"
#include "lsp/clangd_service.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>

using namespace FeatherOS;

namespace
{

uint64_t NowMs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

bool ReadFile(const std::string& path, std::string* text)
{
    const int descriptor = open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    text->clear();
    char buffer[4096];
    ssize_t count = 0;
    while ((count = read(descriptor, buffer, sizeof(buffer))) > 0)
    {
        text->append(buffer, static_cast<size_t>(count));
    }
    close(descriptor);
    return count == 0;
}

bool WriteFile(const std::string& path, const std::string& text)
{
    FILE* file = fopen(path.c_str(), "w");
    if (file == nullptr)
    {
        return false;
    }
    const bool whole = fwrite(text.data(), 1, text.size(), file) == text.size();
    return fclose(file) == 0 && whole;
}

// The highest PeakPages of any process named clangd, sampled from /proc.
unsigned long ClangdPeak()
{
    unsigned long peak = 0;
    DIR* directory = opendir("/proc");
    if (directory == nullptr)
    {
        return 0;
    }
    while (const dirent* entry = readdir(directory))
    {
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9')
        {
            continue;
        }
        const std::string path = std::string("/proc/") + entry->d_name + "/status";
        FILE* file = fopen(path.c_str(), "r");
        if (file == nullptr)
        {
            continue;
        }
        char line[96];
        bool match = false;
        unsigned long value = 0;
        while (fgets(line, sizeof(line), file) != nullptr)
        {
            if (strncmp(line, "Name:", 5) == 0)
            {
                match = strstr(line, "clangd") != nullptr;
            }
            else if (strncmp(line, "PeakPages:", 10) == 0)
            {
                value = strtoul(line + 10, nullptr, 10);
            }
        }
        fclose(file);
        if (match && value > peak)
        {
            peak = value;
        }
    }
    closedir(directory);
    return peak;
}

std::string FirstLine(const std::string& text)
{
    return text.substr(0, text.find('\n'));
}

} // namespace

// lsp_probe <folder> <file> <line> <column>: starts clangd on the folder, opens the file, prints
// its diagnostics, then the hover text and the definition at line:column (1-based).
int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        printf("usage: lsp_probe <folder> <file> <line> <column>\n");
        return 0;
    }
    if (argc != 5)
    {
        fprintf(stderr, "usage: lsp_probe <folder> <file> <line> <column>\n");
        return 2;
    }
    const std::string folder = argv[1];
    const std::string path = argv[2];
    unsigned long long line = 0;
    unsigned long long column = 0;
    if (!FeatherOS::User::ParseUnsigned(argv[3], &line) ||
        !FeatherOS::User::ParseUnsigned(argv[4], &column))
    {
        fprintf(stderr, "lsp_probe: bad line or column\n");
        return 2;
    }
    const int at_line = static_cast<int>(line);
    const int at_column = static_cast<int>(column);
    std::string text;
    if (!ReadFile(path, &text))
    {
        fprintf(stderr, "lsp_probe: %s: cannot read\n", path.c_str());
        return 1;
    }

    Lsp::ClangdService service(
        ReadFile, [](const std::string& p) { return access(p.c_str(), F_OK) == 0; }, WriteFile);
    if (!service.Available())
    {
        fprintf(stderr, "lsp_probe: %s is missing\n", Lsp::ClangdBinary);
        return 3;
    }
    bool parsed = false;
    uint64_t parsed_at = 0;
    int errors = 0;
    const uint64_t started = NowMs();
    service.SetDiagnosticsHandler(
        [&](const std::string& file, const std::vector<Lsp::Diagnostic>& found)
        {
            parsed = true;
            parsed_at = NowMs() - started;
            for (const Lsp::Diagnostic& item : found)
            {
                printf("lsp_probe: diagnostic %s:%d:%d severity %d: %s\n", file.c_str(), item.line,
                       item.column, static_cast<int>(item.severity),
                       FirstLine(item.message).c_str());
                errors += item.severity == Lsp::Severity::Error ? 1 : 0;
            }
            fflush(stdout);
        });
    service.Start(folder, started);
    const bool cpp = path.size() > 2 && path.compare(path.size() - 2, 2, ".c") != 0;
    service.Open(path, cpp ? "cpp" : "c", text);

    unsigned long peak = 0;
    bool ready_reported = false;
    const uint64_t limit_ms = 900000;
    while (!parsed && NowMs() - started < limit_ms && service.State() != Lsp::ServiceState::Failed)
    {
        service.Tick(NowMs());
        if (!ready_reported && service.State() == Lsp::ServiceState::Ready)
        {
            ready_reported = true;
            printf("lsp_probe: ready after %llu ms\n",
                   static_cast<unsigned long long>(NowMs() - started));
            fflush(stdout);
        }
        const unsigned long now = ClangdPeak();
        peak = now > peak ? now : peak;
        usleep(20000);
    }
    if (!parsed)
    {
        printf("lsp_probe: no diagnostics: %s\n", service.StatusText().c_str());
        return 1;
    }
    printf("lsp_probe: diagnostics after %llu ms\n", static_cast<unsigned long long>(parsed_at));

    bool hovered = false;
    bool located = false;
    bool hover_ok = false;
    bool locate_ok = false;
    int hover_tries = 0;
    int locate_tries = 0;
    auto ask = [&]()
    {
        if (!hovered)
        {
            ++hover_tries;
            hovered = true;
            service.Hover(path, at_line, at_column,
                          [&](Lsp::RequestStatus status, const std::string& hover)
                          {
                              if (status == Lsp::RequestStatus::Ok && !hover.empty())
                              {
                                  printf("lsp_probe: hover %s\n", FirstLine(hover).c_str());
                                  hover_ok = true;
                              }
                              else if (hover_tries < 3)
                              {
                                  hovered = false;
                              }
                              else
                              {
                                  printf("lsp_probe: hover status %d\n", static_cast<int>(status));
                                  hover_ok = false;
                              }
                          });
        }
        if (!located)
        {
            ++locate_tries;
            located = true;
            service.Definition(
                path, at_line, at_column,
                [&](Lsp::RequestStatus status, const std::vector<Lsp::Location>& places)
                {
                    if (status == Lsp::RequestStatus::Ok && !places.empty())
                    {
                        printf("lsp_probe: definition %s:%d:%d\n", places[0].path.c_str(),
                               places[0].line, places[0].column);
                        locate_ok = true;
                    }
                    else if (locate_tries < 3)
                    {
                        located = false;
                    }
                    else
                    {
                        printf("lsp_probe: definition status %d\n", static_cast<int>(status));
                    }
                });
        }
    };
    ask();
    const uint64_t asked = NowMs();
    while (NowMs() - asked < 120000 && !(hover_ok && locate_ok) &&
           !(hover_tries >= 3 && locate_tries >= 3 && hovered && located))
    {
        service.Tick(NowMs());
        ask();
        const unsigned long now = ClangdPeak();
        peak = now > peak ? now : peak;
        usleep(20000);
    }
    const unsigned long final_peak = ClangdPeak();
    peak = final_peak > peak ? final_peak : peak;
    printf("lsp_probe: peak pages %lu\n", peak);
    service.Stop(NowMs());
    for (int step = 0; step < 150 && service.State() != Lsp::ServiceState::Off; ++step)
    {
        service.Tick(NowMs());
        usleep(20000);
    }
    const uint64_t closing = NowMs();
    while (NowMs() - closing < 4000)
    {
        service.Tick(NowMs());
        usleep(20000);
    }
    printf("lsp_probe: done errors %d hover %d definition %d\n", errors, hover_ok ? 1 : 0,
           locate_ok ? 1 : 0);
    return hover_ok && locate_ok && errors > 0 ? 0 : 1;
}
