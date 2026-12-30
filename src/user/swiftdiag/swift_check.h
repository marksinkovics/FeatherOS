#ifndef FEATHEROS_USER_SWIFTDIAG_SWIFT_CHECK_H
#define FEATHEROS_USER_SWIFTDIAG_SWIFT_CHECK_H

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "swift_diagnostics.h"

namespace FeatherOS::SwiftDiag
{

// A type check to run: `argv[0]` is "swift-frontend", found through PATH. On the device the
// toolchain disk's /opt/dev/swift-frontend link starts it under its page limit (98,304 pages).
struct SwiftCheckPlan
{
    std::vector<std::string> argv;
    std::string directory;
    // Why there is nothing to run, when `argv` is empty.
    std::string note;
};

// Words of a response file: blanks separate, "..." and '...' quote, a backslash escapes.
std::vector<std::string> SplitResponseFile(std::string_view text);

// The compile response file of a project (`swift-frontend @compile.rsp`) turned into a type
// check: -c, -o, -emit-*, -g and -O* dropped, -typecheck and -diagnostic-style=llvm added. The
// other options (target, -I, -Xcc, module name, -wmo) are what Build passes, so the check sees
// the same modules and flags.
SwiftCheckPlan PlanFromResponseFile(std::string_view responseText, const std::string& directory);

struct SwiftSourcesOptions
{
    std::string triple;
    std::string moduleName = "main";
    bool embedded = false;
    std::vector<std::string> includes;
    std::vector<std::string> clangArguments;
    // Add -parse-as-library (a source with @main).
    bool parseAsLibrary = false;
};

// The flags `swiftc a.swift b.swift` hands to swift-frontend, with -typecheck instead of -c.
SwiftCheckPlan PlanFromSources(const std::vector<std::string>& sources,
                               const SwiftSourcesOptions& options, const std::string& directory);

struct SwiftCheckResult
{
    std::vector<SwiftDiagnostic> diagnostics;
    // The exit status, or -1 when the process was killed or did not start.
    int exitStatus = -1;
    // Time from the start of the process to its end.
    uint64_t elapsedMs = 0;
    // The unparsed output, capped at MaximumOutput bytes.
    std::string output;
    // Set when the process could not be started.
    std::string error;
    uint64_t generation = 0;
};

class CheckProcess
{
public:
    virtual ~CheckProcess() = default;
    virtual bool Start(const std::vector<std::string>& argv, const std::string& directory,
                       std::string* error) = 0;
    // Appends output; true while the process runs.
    virtual bool Poll(std::string* output) = 0;
    virtual int ExitStatus() const = 0;
    virtual void Kill() = 0;
};

// Type check on save: Request() after each save; the check starts once `debounceMs` pass with no
// further request, and a request while one runs kills it and starts over. Tick() from a timer
// does the work without blocking: it only polls a non-blocking pipe.
class SwiftChecker
{
public:
    static constexpr size_t MaximumOutput = 1u << 20;
    using Factory = std::function<std::unique_ptr<CheckProcess>()>;

    explicit SwiftChecker(Factory factory, uint64_t debounceMs = 500);

    void Request(const SwiftCheckPlan& plan, uint64_t nowMs);
    // Kills a running check and forgets a waiting request. No result is produced for them.
    void Cancel();
    // True when a new result can be taken.
    bool Tick(uint64_t nowMs);
    bool TakeResult(SwiftCheckResult* result);
    bool Busy() const
    {
        return m_waiting || m_process != nullptr;
    }
    bool Running() const
    {
        return m_process != nullptr;
    }
    // Number of the latest request; a result carries the number of the request it answers.
    uint64_t Generation() const
    {
        return m_generation;
    }

private:
    void Start(uint64_t nowMs);
    void Finish(uint64_t nowMs, int status);

    Factory m_factory;
    uint64_t m_debounce;
    SwiftCheckPlan m_plan;
    bool m_waiting = false;
    uint64_t m_due = 0;
    uint64_t m_generation = 0;
    uint64_t m_runGeneration = 0;
    uint64_t m_started = 0;
    std::unique_ptr<CheckProcess> m_process;
    std::string m_output;
    bool m_ready = false;
    SwiftCheckResult m_result;
};

// The checker's default process: the editor's ProcessRun with the toolchain on PATH.
SwiftChecker::Factory DefaultCheckProcessFactory();

} // namespace FeatherOS::SwiftDiag

#endif
