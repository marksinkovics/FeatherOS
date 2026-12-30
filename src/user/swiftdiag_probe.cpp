#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "swiftdiag/swift_check.h"
#include "swiftdiag/swift_index.h"

using namespace FeatherOS::SwiftDiag;

namespace
{

bool ReadFile(const std::string& path, std::string* text)
{
    FILE* file = fopen(path.c_str(), "rb");
    if (file == nullptr)
    {
        return false;
    }
    char buffer[4096];
    size_t count = sizeof buffer;
    while (count == sizeof buffer)
    {
        count = fread(buffer, 1, sizeof buffer, file);
        text->append(buffer, count);
    }
    fclose(file);
    return true;
}

uint64_t NowMs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 6)
    {
        fprintf(stderr,
                "usage: swiftdiag_probe <project-dir> <response-file> <source> <line> <col>\n");
        return 2;
    }
    const std::string directory = argv[1];
    std::string response;
    std::string source;
    if (!ReadFile(directory + "/" + argv[2], &response) ||
        !ReadFile(directory + "/" + argv[3], &source))
    {
        fprintf(stderr, "swiftdiag_probe: cannot read the project files\n");
        return 1;
    }

    SwiftChecker checker(DefaultCheckProcessFactory(), 100);
    const SwiftCheckPlan plan = PlanFromResponseFile(response, directory);
    if (plan.argv.empty())
    {
        printf("swiftdiag: no plan: %s\n", plan.note.c_str());
        return 1;
    }
    // Two saves in a row: the debounce must leave exactly one check, numbered 2.
    uint64_t now = NowMs();
    checker.Request(plan, now);
    checker.Request(plan, now + 10);
    SwiftCheckResult result;
    bool have = false;
    while (!have)
    {
        now = NowMs();
        checker.Tick(now);
        have = checker.TakeResult(&result);
        if (!have && !checker.Busy())
        {
            break;
        }
        usleep(20000);
    }
    if (!have)
    {
        printf("swiftdiag: no result\n");
        return 1;
    }
    printf("swiftdiag: generation %llu exit %d typecheck-ms %llu diagnostics %zu\n",
           static_cast<unsigned long long>(result.generation), result.exitStatus,
           static_cast<unsigned long long>(result.elapsedMs), result.diagnostics.size());
    if (!result.error.empty())
    {
        printf("swiftdiag: error: %s\n", result.error.c_str());
    }
    size_t errors = 0;
    for (const SwiftDiagnostic& diagnostic : result.diagnostics)
    {
        errors += diagnostic.severity == Severity::Error ? 1 : 0;
        printf("swiftdiag: %s:%u:%u %s: %s (%zu notes)\n", diagnostic.file.c_str(),
               static_cast<unsigned>(diagnostic.line), static_cast<unsigned>(diagnostic.column),
               SeverityName(diagnostic.severity), diagnostic.message.c_str(),
               diagnostic.notes.size());
    }

    SwiftIndex index;
    const std::string path = directory + "/" + argv[3];
    index.SetFile(path, source);
    const unsigned line = static_cast<unsigned>(strtoul(argv[4], nullptr, 10));
    const unsigned column = static_cast<unsigned>(strtoul(argv[5], nullptr, 10));
    const auto found = index.Definition(path, line, column);
    for (const Symbol& symbol : found)
    {
        printf("swiftdiag: definition %s %s at %u:%u\n", SymbolKindName(symbol.kind),
               symbol.name.c_str(), static_cast<unsigned>(symbol.line),
               static_cast<unsigned>(symbol.column));
    }
    printf("swiftdiag: symbols %zu\n", index.DocumentSymbols(path).size());
    const bool ok = errors > 0 && !found.empty() && result.generation == 2;
    printf("%s\n", ok ? "swiftdiag-ok" : "swiftdiag-fail");
    return ok ? 0 : 1;
}
