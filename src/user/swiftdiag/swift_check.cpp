#include "swift_check.h"

namespace FeatherOS::SwiftDiag
{

std::vector<std::string> SplitResponseFile(std::string_view text)
{
    std::vector<std::string> words;
    std::string current;
    bool inWord = false;
    char quote = 0;
    for (size_t i = 0; i < text.size(); i++)
    {
        const char c = text[i];
        if (quote != 0)
        {
            if (c == quote)
            {
                quote = 0;
            }
            else if (c == '\\' && quote == '"' && i + 1 < text.size())
            {
                current += text[++i];
            }
            else
            {
                current += c;
            }
        }
        else if (c == '"' || c == '\'')
        {
            quote = c;
            inWord = true;
        }
        else if (c == '\\' && i + 1 < text.size())
        {
            current += text[++i];
            inWord = true;
        }
        else if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        {
            if (inWord)
            {
                words.push_back(std::move(current));
                current.clear();
                inWord = false;
            }
        }
        else
        {
            current += c;
            inWord = true;
        }
    }
    if (inWord)
    {
        words.push_back(std::move(current));
    }
    return words;
}

namespace
{

bool StartsWith(const std::string& text, std::string_view prefix)
{
    return text.compare(0, prefix.size(), prefix) == 0;
}

} // namespace

SwiftCheckPlan PlanFromResponseFile(std::string_view responseText, const std::string& directory)
{
    SwiftCheckPlan plan;
    plan.directory = directory;
    const std::vector<std::string> words = SplitResponseFile(responseText);
    if (words.empty())
    {
        plan.note = "the response file is empty";
        return plan;
    }
    plan.argv.push_back("swift-frontend");
    bool typecheck = false;
    for (size_t i = 0; i < words.size(); i++)
    {
        const std::string& word = words[i];
        if (word == "-c" || word == "-g" || word == "-gline-tables-only" || word == "-O" ||
            word == "-Onone" || word == "-Osize" || word == "-Ounchecked" ||
            StartsWith(word, "-emit-") || word == "-typecheck")
        {
            continue;
        }
        if (word == "-o" || word == "-emit-module-path" || word == "-emit-objc-header-path" ||
            word == "-serialize-diagnostics-path")
        {
            i++;
            continue;
        }
        plan.argv.push_back(word);
        if (word == "-frontend" && !typecheck)
        {
            plan.argv.push_back("-typecheck");
            typecheck = true;
        }
    }
    if (!typecheck)
    {
        plan.argv.insert(plan.argv.begin() + 1, "-typecheck");
        plan.argv.insert(plan.argv.begin() + 1, "-frontend");
    }
    plan.argv.push_back("-diagnostic-style=llvm");
    return plan;
}

SwiftCheckPlan PlanFromSources(const std::vector<std::string>& sources,
                               const SwiftSourcesOptions& options, const std::string& directory)
{
    SwiftCheckPlan plan;
    plan.directory = directory;
    if (sources.empty())
    {
        plan.note = "no Swift sources";
        return plan;
    }
    std::vector<std::string>& out = plan.argv;
    out = {"swift-frontend", "-frontend", "-typecheck"};
    for (const std::string& source : sources)
    {
        out.push_back(source);
    }
    for (const char* word : {"-target"})
    {
        out.push_back(word);
    }
    out.push_back(options.triple);
    for (const char* word : {"-wmo", "-disable-stack-protector", "-resource-dir", "/opt/lib/swift"})
    {
        out.push_back(word);
    }
    out.push_back("-module-name");
    out.push_back(options.moduleName);
    if (options.parseAsLibrary)
    {
        out.push_back("-parse-as-library");
    }
    if (options.embedded)
    {
        for (const char* word : {"-enable-experimental-feature", "Embedded", "-I", "/opt/swift",
                                 "-I", "/opt/lib/swift/embedded"})
        {
            out.push_back(word);
        }
    }
    else
    {
        for (const char* word : {"-runtime-compatibility-version", "none", "-I", "/opt/swift", "-I",
                                 "/opt/lib/swift/full"})
        {
            out.push_back(word);
        }
    }
    for (const std::string& directoryName : options.includes)
    {
        out.push_back("-I");
        out.push_back(directoryName);
    }
    for (const char* word : {"-Xcc", "-I/opt/include", "-Xcc", "-ffreestanding"})
    {
        out.push_back(word);
    }
    if (!options.embedded)
    {
        out.push_back("-Xcc");
        out.push_back("-D__featheros__");
    }
    for (const std::string& argument : options.clangArguments)
    {
        out.push_back("-Xcc");
        out.push_back(argument);
    }
    for (const char* word :
         {"-module-cache-path", "/opt/work/.swift-module-cache", "-diagnostic-style=llvm"})
    {
        out.push_back(word);
    }
    return plan;
}

SwiftChecker::SwiftChecker(Factory factory, uint64_t debounceMs)
    : m_factory(std::move(factory)), m_debounce(debounceMs)
{
}

void SwiftChecker::Request(const SwiftCheckPlan& plan, uint64_t nowMs)
{
    if (m_process != nullptr)
    {
        m_process->Kill();
        m_process.reset();
    }
    m_generation++;
    m_plan = plan;
    m_waiting = true;
    m_due = nowMs + m_debounce;
}

void SwiftChecker::Cancel()
{
    if (m_process != nullptr)
    {
        m_process->Kill();
        m_process.reset();
    }
    m_waiting = false;
    m_generation++;
}

void SwiftChecker::Start(uint64_t nowMs)
{
    m_waiting = false;
    m_output.clear();
    m_runGeneration = m_generation;
    m_started = nowMs;
    if (m_plan.argv.empty())
    {
        m_result = SwiftCheckResult();
        m_result.error = m_plan.note;
        m_result.generation = m_runGeneration;
        m_ready = true;
        return;
    }
    std::unique_ptr<CheckProcess> process = m_factory();
    std::string error;
    if (!process->Start(m_plan.argv, m_plan.directory, &error))
    {
        m_result = SwiftCheckResult();
        m_result.error = error.empty() ? "cannot start swift-frontend" : error;
        m_result.generation = m_runGeneration;
        m_ready = true;
        return;
    }
    m_process = std::move(process);
}

void SwiftChecker::Finish(uint64_t nowMs, int status)
{
    m_result = SwiftCheckResult();
    m_result.output = std::move(m_output);
    m_result.diagnostics = ParseSwiftDiagnostics(m_result.output);
    m_result.exitStatus = status;
    m_result.elapsedMs = nowMs - m_started;
    m_result.generation = m_runGeneration;
    m_output.clear();
    m_process.reset();
    m_ready = true;
}

bool SwiftChecker::Tick(uint64_t nowMs)
{
    if (m_waiting && nowMs >= m_due)
    {
        Start(nowMs);
    }
    if (m_process != nullptr)
    {
        std::string chunk;
        const bool running = m_process->Poll(&chunk);
        const size_t room = m_output.size() < MaximumOutput ? MaximumOutput - m_output.size() : 0;
        m_output.append(chunk, 0, room);
        if (!running)
        {
            Finish(nowMs, m_process->ExitStatus());
        }
    }
    return m_ready;
}

bool SwiftChecker::TakeResult(SwiftCheckResult* result)
{
    if (!m_ready)
    {
        return false;
    }
    *result = std::move(m_result);
    m_ready = false;
    return true;
}

} // namespace FeatherOS::SwiftDiag
