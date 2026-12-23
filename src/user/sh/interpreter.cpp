#include "user/sh/interpreter.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace FeatherOS::User::Sh
{

namespace
{

int MakePipe(int descriptors[2])
{
    if (pipe(descriptors) != 0)
    {
        return -1;
    }
    fcntl(descriptors[0], F_SETFD, FD_CLOEXEC);
    fcntl(descriptors[1], F_SETFD, FD_CLOEXEC);
    return 0;
}

constexpr int MaximumFunctionDepth = 200;
constexpr char DefaultPath[] = "/bin:/sbin:/system:/opt/dev:/opt/bin";

int StatusFromWait(int status)
{
    if (WIFEXITED(status))
    {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status))
    {
        return 128 + WTERMSIG(status);
    }
    return WIFSTOPPED(status) ? 128 + WSTOPSIG(status) : 1;
}

} // namespace

// Descriptors and files a command's redirections made, released when it is over.
class Shell::RedirectScope
{
public:
    RedirectScope() = default;
    RedirectScope(const RedirectScope&) = delete;
    RedirectScope& operator=(const RedirectScope&) = delete;
    ~RedirectScope()
    {
        for (const int descriptor : descriptors)
        {
            close(descriptor);
        }
        for (const std::string& path : paths)
        {
            unlink(path.c_str());
        }
    }

    std::vector<int> descriptors;
    std::vector<std::string> paths;
};

Shell::Shell()
{
    char directory[1024];
    if (getcwd(directory, sizeof(directory)) != nullptr)
    {
        state_.variables["PWD"] = {directory, false};
    }
}

void Shell::LoadEnvironment(char** environment)
{
    for (char** entry = environment; entry != nullptr && *entry != nullptr; ++entry)
    {
        const char* equals = strchr(*entry, '=');
        if (equals != nullptr)
        {
            state_.variables[std::string(*entry, static_cast<size_t>(equals - *entry))] = {
                equals + 1, true};
        }
    }
}

void Shell::SetArguments(const std::string& name, const std::vector<std::string>& arguments)
{
    state_.name = name;
    state_.positional = arguments;
}

bool Shell::Get(const std::string& name, std::string* value)
{
    if (name == "?")
    {
        *value = std::to_string(state_.last_status);
        return true;
    }
    if (name == "#")
    {
        *value = std::to_string(state_.positional.size());
        return true;
    }
    if (name == "$")
    {
        *value = std::to_string(getpid());
        return true;
    }
    if (name == "!")
    {
        *value = std::to_string(last_background_);
        return last_background_ != 0;
    }
    if (name == "-")
    {
        *value = std::string(state_.options.errexit ? "e" : "") +
                 (state_.options.nounset ? "u" : "") + (state_.options.noglob ? "f" : "") +
                 (state_.options.trace ? "x" : "");
        return true;
    }
    if (name == "0")
    {
        *value = state_.name;
        return true;
    }
    if (isdigit(static_cast<unsigned char>(name[0])) != 0)
    {
        const size_t index = static_cast<size_t>(ParseInteger(name));
        if (index >= 1 && index <= state_.positional.size())
        {
            *value = state_.positional[index - 1];
            return true;
        }
        value->clear();
        return false;
    }
    const auto found = state_.variables.find(name);
    if (found == state_.variables.end())
    {
        value->clear();
        return false;
    }
    *value = found->second.value;
    return true;
}

bool Shell::Set(const std::string& name, const std::string& value)
{
    SetVariable(name, value);
    return true;
}

void Shell::SetVariable(const std::string& name, const std::string& value)
{
    state_.variables[name].value = value;
}

void Shell::Remember(const std::string& name, std::vector<SavedVariable>* saved)
{
    SavedVariable entry;
    entry.name = name;
    const auto found = state_.variables.find(name);
    entry.existed = found != state_.variables.end();
    if (entry.existed)
    {
        entry.value = found->second;
    }
    saved->push_back(std::move(entry));
}

void Shell::Restore(const std::vector<SavedVariable>& saved)
{
    for (auto entry = saved.rbegin(); entry != saved.rend(); ++entry)
    {
        if (entry->existed)
        {
            state_.variables[entry->name] = entry->value;
        }
        else
        {
            state_.variables.erase(entry->name);
        }
    }
}

void Shell::Write(const Stream& stream, const std::string& text)
{
    if (stream.capture != nullptr)
    {
        *stream.capture += text;
        return;
    }
    size_t done = 0;
    while (done < text.size())
    {
        const ssize_t count = write(stream.fd, text.data() + done, text.size() - done);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            return;
        }
        done += static_cast<size_t>(count);
    }
}

void Shell::Error(const Io& io, const std::string& message)
{
    Write(io.err, "sh: " + message + "\n");
}

void Shell::Drain(int descriptor, std::string* output)
{
    char buffer[1024];
    for (;;)
    {
        const ssize_t count = read(descriptor, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            return;
        }
        output->append(buffer, static_cast<size_t>(count));
    }
}

int Shell::WaitFor(pid_t child)
{
    int status = 0;
    while (waitpid(child, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            return 1;
        }
    }
    return StatusFromWait(status);
}

int Shell::Execute(const std::string& text)
{
    Io io;
    int status = Run(text, io);
    if (!exit_trap_.empty())
    {
        const std::string trap = exit_trap_;
        exit_trap_.clear();
        exit_ = false;
        state_.last_status = status;
        Run(trap, io);
        status = state_.last_status;
    }
    return status;
}

int Shell::ExecuteCaptured(const std::string& text, std::string* output)
{
    Io io;
    io.out.capture = output;
    return Run(text, io);
}

int Shell::Run(const std::string& text, const Io& io)
{
    ParseError error;
    const std::shared_ptr<List> list = Parse(text, &error);
    if (list == nullptr)
    {
        Error(io, "line " + std::to_string(error.line) + ": syntax error: " + error.message);
        state_.last_status = 2;
        return 2;
    }
    const Io* saved = current_io_;
    current_io_ = &io;
    const int status = ExecList(*list, io);
    current_io_ = saved;
    state_.last_status = status;
    return status;
}

int Shell::ExecList(const List& list, const Io& io)
{
    int status = state_.last_status;
    for (const AndOr& item : list.items)
    {
        status = ExecAndOr(item, io);
        state_.last_status = status;
        if (exit_ || return_ || break_ > 0 || continue_ > 0)
        {
            break;
        }
    }
    return status;
}

int Shell::ExecAndOr(const AndOr& item, const Io& io)
{
    if (item.rest.empty())
    {
        return ExecPipeline(item.first, io, item.background);
    }
    ++suppress_;
    int status = ExecPipeline(item.first, io, false);
    --suppress_;
    state_.last_status = status;
    for (size_t index = 0; index < item.rest.size() && !exit_; ++index)
    {
        const AndOrStep& step = item.rest[index];
        if ((status == 0) != step.on_success)
        {
            continue;
        }
        const bool last = index + 1 == item.rest.size();
        suppress_ += last ? 0 : 1;
        status = ExecPipeline(step.pipeline, io, false);
        suppress_ -= last ? 0 : 1;
        state_.last_status = status;
        if (return_ || break_ > 0 || continue_ > 0)
        {
            break;
        }
    }
    return status;
}

int Shell::ExecPipeline(const Pipeline& pipeline, const Io& io, bool background)
{
    const size_t count = pipeline.commands.size();
    if (pipeline.negate)
    {
        ++suppress_;
    }
    int status = 0;
    if (count == 1 && !background)
    {
        pid_t child = 0;
        int capture_read = -1;
        status = ExecCommand(*pipeline.commands[0], io, &child, &capture_read);
        if (capture_read >= 0)
        {
            Drain(capture_read, io.out.capture);
            close(capture_read);
        }
        if (child > 0)
        {
            status = WaitFor(child);
        }
    }
    else
    {
        std::vector<pid_t> children(count, 0);
        std::vector<int> statuses(count, 0);
        int read_end = -1;
        int capture_read = -1;
        for (size_t index = 0; index < count; ++index)
        {
            Io stage = io;
            if (index > 0)
            {
                stage.in = read_end;
            }
            int pipes[2] = {-1, -1};
            if (index + 1 < count)
            {
                if (MakePipe(pipes) != 0)
                {
                    Error(io, "cannot create a pipe");
                    statuses[index] = 1;
                    break;
                }
                stage.out = {pipes[1], nullptr};
            }
            int stage_capture = -1;
            statuses[index] =
                ExecCommand(*pipeline.commands[index], stage, &children[index], &stage_capture);
            if (stage_capture >= 0)
            {
                capture_read = stage_capture;
            }
            if (pipes[1] >= 0)
            {
                close(pipes[1]);
            }
            if (read_end >= 0)
            {
                close(read_end);
            }
            read_end = pipes[0];
        }
        if (read_end >= 0)
        {
            close(read_end);
        }
        if (capture_read >= 0)
        {
            Drain(capture_read, io.out.capture);
            close(capture_read);
        }
        if (background)
        {
            for (size_t index = count; index > 0; --index)
            {
                if (children[index - 1] > 0)
                {
                    last_background_ = children[index - 1];
                    background_.push_back(children[index - 1]);
                    break;
                }
            }
            status = 0;
        }
        else
        {
            for (size_t index = 0; index < count; ++index)
            {
                if (children[index] > 0)
                {
                    statuses[index] = WaitFor(children[index]);
                }
            }
            status = statuses[count - 1];
        }
    }
    if (pipeline.negate)
    {
        --suppress_;
        status = status == 0 ? 1 : 0;
    }
    else if (status != 0 && state_.options.errexit && suppress_ == 0 && !exit_ && !background)
    {
        exit_ = true;
    }
    return status;
}

bool Shell::ExpandWords(const std::vector<std::string>& raw, std::vector<std::string>* words)
{
    for (const std::string& word : raw)
    {
        std::string error;
        if (!ExpandWord(*this, word, words, &error))
        {
            Error(*current_io_, error);
            state_.last_status = 1;
            exit_ = true;
            return false;
        }
    }
    return true;
}

int Shell::ExecCommand(const Command& command, const Io& io, pid_t* child, int* capture_read)
{
    const Io* saved = current_io_;
    current_io_ = &io;
    int status = 0;
    if (command.kind == CommandKind::Simple)
    {
        status = ExecSimple(command, io, child, capture_read);
    }
    else if (command.kind == CommandKind::Function)
    {
        state_.functions[command.name] = std::make_shared<Command>(command);
    }
    else
    {
        Io local = io;
        RedirectScope scope;
        if (!ApplyRedirects(command.redirects, &local, &scope))
        {
            current_io_ = saved;
            return 1;
        }
        current_io_ = &local;
        switch (command.kind)
        {
        case CommandKind::If:
            status = ExecIf(command, local);
            break;
        case CommandKind::For:
            status = ExecFor(command, local);
            break;
        case CommandKind::While:
            status = ExecWhile(command, local);
            break;
        case CommandKind::Case:
            status = ExecCase(command, local);
            break;
        case CommandKind::Group:
            status = ExecList(*command.body, local);
            break;
        default:
            status = RunIsolated(*command.body, local);
            break;
        }
    }
    current_io_ = saved;
    return status;
}

int Shell::RunIsolated(const List& list, const Io& io)
{
    const State saved = state_;
    char directory[1024];
    const bool have_directory = getcwd(directory, sizeof(directory)) != nullptr;
    const std::string trap = exit_trap_;
    const int status = ExecList(list, io);
    state_ = saved;
    exit_trap_ = trap;
    if (have_directory)
    {
        if (chdir(directory) != 0)
        {
            Error(io, "cannot return to " + std::string(directory));
        }
    }
    exit_ = false;
    return_ = false;
    break_ = 0;
    continue_ = 0;
    return status;
}

std::string Shell::Substitute(const std::string& script)
{
    std::string output;
    Io io;
    if (current_io_ != nullptr)
    {
        io = *current_io_;
    }
    io.out = {1, &output};
    ParseError error;
    const std::shared_ptr<List> list = Parse(script, &error);
    if (list == nullptr)
    {
        Error(io, "line " + std::to_string(error.line) + ": syntax error: " + error.message);
        substitution_status_ = 2;
        return output;
    }
    const int saved_suppress = suppress_;
    const Io* saved = current_io_;
    current_io_ = &io;
    substitution_status_ = RunIsolated(*list, io);
    current_io_ = saved;
    suppress_ = saved_suppress;
    return output;
}

int Shell::ExecIf(const Command& command, const Io& io)
{
    for (const IfClause& clause : command.clauses)
    {
        ++suppress_;
        const int condition = ExecList(*clause.condition, io);
        --suppress_;
        if (exit_ || return_ || break_ > 0 || continue_ > 0)
        {
            return condition;
        }
        if (condition == 0)
        {
            return ExecList(*clause.body, io);
        }
    }
    return command.otherwise != nullptr ? ExecList(*command.otherwise, io) : 0;
}

int Shell::ExecFor(const Command& command, const Io& io)
{
    std::vector<std::string> values;
    if (command.has_words)
    {
        if (!ExpandWords(command.words, &values))
        {
            return 1;
        }
    }
    else
    {
        values = state_.positional;
    }
    int status = 0;
    for (const std::string& value : values)
    {
        SetVariable(command.name, value);
        status = ExecList(*command.body, io);
        if (exit_ || return_)
        {
            break;
        }
        if (break_ > 0)
        {
            --break_;
            break;
        }
        if (continue_ > 0)
        {
            --continue_;
        }
        if (continue_ > 0)
        {
            break;
        }
    }
    return status;
}

int Shell::ExecWhile(const Command& command, const Io& io)
{
    int status = 0;
    for (;;)
    {
        ++suppress_;
        const int condition = ExecList(*command.condition, io);
        --suppress_;
        if (exit_ || return_ || break_ > 0 || continue_ > 0)
        {
            return condition;
        }
        if ((condition == 0) == command.until)
        {
            break;
        }
        status = ExecList(*command.body, io);
        if (exit_ || return_)
        {
            break;
        }
        if (break_ > 0)
        {
            --break_;
            break;
        }
        if (continue_ > 0)
        {
            --continue_;
        }
        if (continue_ > 0)
        {
            break;
        }
    }
    return status;
}

int Shell::ExecCase(const Command& command, const Io& io)
{
    std::string subject;
    std::string error;
    if (!ExpandString(*this, command.words[0], &subject, &error))
    {
        Error(io, error);
        exit_ = true;
        return 1;
    }
    for (const CaseItem& item : command.items)
    {
        for (const std::string& raw : item.patterns)
        {
            std::string pattern;
            if (!ExpandPattern(*this, raw, &pattern, &error))
            {
                Error(io, error);
                exit_ = true;
                return 1;
            }
            if (MatchPattern(pattern, subject))
            {
                return ExecList(*item.body, io);
            }
        }
    }
    return 0;
}

bool Shell::ApplyRedirects(const std::vector<Redirect>& redirects, Io* io, RedirectScope* scope)
{
    for (const Redirect& redirect : redirects)
    {
        std::string target;
        std::string error;
        if (redirect.op != RedirectOp::HereDocument &&
            !ExpandString(*this, redirect.target, &target, &error))
        {
            Error(*io, error);
            return false;
        }
        int flags = O_RDONLY;
        if (redirect.op == RedirectOp::DuplicateInput || redirect.op == RedirectOp::DuplicateOutput)
        {
            if (target == "-")
            {
                continue;
            }
            const bool input = redirect.op == RedirectOp::DuplicateInput;
            if ((input && target != "0") || (!input && target != "1" && target != "2") ||
                (!input && redirect.descriptor == 0))
            {
                Error(*io, "unsupported descriptor duplication: " + target);
                return false;
            }
            if (!input)
            {
                const Stream source = target == "1" ? io->out : io->err;
                (redirect.descriptor == 1 ? io->out : io->err) = source;
            }
            continue;
        }
        int descriptor = -1;
        if (redirect.op == RedirectOp::HereDocument)
        {
            std::string body = redirect.here->body;
            if (redirect.here->expand &&
                !ExpandHereDocument(*this, redirect.here->body, &body, &error))
            {
                Error(*io, error);
                return false;
            }
            const std::string path =
                "/tmp/.sh-" + std::to_string(getpid()) + "-" + std::to_string(here_counter_++);
            const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (file < 0)
            {
                Error(*io, path + ": " + strerror(errno));
                return false;
            }
            size_t done = 0;
            while (done < body.size())
            {
                const ssize_t count = write(file, body.data() + done, body.size() - done);
                if (count <= 0)
                {
                    break;
                }
                done += static_cast<size_t>(count);
            }
            close(file);
            scope->paths.push_back(path);
            descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC);
            target = path;
        }
        else
        {
            if (redirect.op == RedirectOp::ReadWrite)
            {
                flags = O_RDWR | O_CREAT;
            }
            else if (redirect.op == RedirectOp::Output)
            {
                flags = O_WRONLY | O_CREAT | O_TRUNC;
            }
            else if (redirect.op == RedirectOp::Append)
            {
                flags = O_WRONLY | O_CREAT | O_APPEND;
            }
            descriptor = open(target.c_str(), flags | O_CLOEXEC, 0666);
        }
        if (descriptor < 0)
        {
            Error(*io, target + ": " + strerror(errno));
            return false;
        }
        scope->descriptors.push_back(descriptor);
        if (redirect.descriptor == 0)
        {
            io->in = descriptor;
        }
        else if (redirect.descriptor == 1)
        {
            io->out = {descriptor, nullptr};
        }
        else if (redirect.descriptor == 2)
        {
            io->err = {descriptor, nullptr};
        }
        else
        {
            Error(*io, "unsupported descriptor: " + std::to_string(redirect.descriptor));
            return false;
        }
    }
    return true;
}

int Shell::ExecSimple(const Command& command, const Io& io, pid_t* child, int* capture_read)
{
    substitution_status_ = 0;
    std::vector<std::string> words;
    if (!ExpandWords(command.words, &words))
    {
        return 1;
    }
    std::vector<std::pair<std::string, std::string>> assignments;
    for (const Assignment& assignment : command.assignments)
    {
        std::string value;
        std::string error;
        if (!ExpandString(*this, assignment.value, &value, &error))
        {
            Error(io, error);
            state_.last_status = 1;
            exit_ = true;
            return 1;
        }
        assignments.emplace_back(assignment.name, value);
    }
    Io local = io;
    RedirectScope scope;
    if (!ApplyRedirects(command.redirects, &local, &scope))
    {
        return 1;
    }
    if (words.empty())
    {
        for (const auto& assignment : assignments)
        {
            SetVariable(assignment.first, assignment.second);
        }
        return substitution_status_;
    }
    if (state_.options.trace)
    {
        std::string line = "+";
        for (const std::string& word : words)
        {
            line += " " + word;
        }
        Write(local.err, line + "\n");
    }
    const Io* saved = current_io_;
    current_io_ = &local;
    const int status = RunWords(words, assignments, local, child, capture_read, true);
    current_io_ = saved;
    return status;
}

int Shell::RunWords(const std::vector<std::string>& words,
                    const std::vector<std::pair<std::string, std::string>>& environment,
                    const Io& io, pid_t* child, int* capture_read, bool allow_functions)
{
    std::vector<SavedVariable> saved;
    const auto apply = [&]()
    {
        for (const auto& assignment : environment)
        {
            Remember(assignment.first, &saved);
            SetVariable(assignment.first, assignment.second);
        }
    };
    if (allow_functions)
    {
        const auto function = state_.functions.find(words[0]);
        if (function != state_.functions.end())
        {
            apply();
            const int status = CallFunction(
                function->second, std::vector<std::string>(words.begin() + 1, words.end()), io);
            Restore(saved);
            return status;
        }
    }
    int status = 0;
    apply();
    const bool builtin = RunBuiltin(words, io, &status);
    Restore(saved);
    if (builtin)
    {
        return status;
    }
    return RunExternal(words, environment, io, child, capture_read);
}

int Shell::CallFunction(const std::shared_ptr<Command>& function,
                        const std::vector<std::string>& arguments, const Io& io)
{
    if (function_depth_ >= MaximumFunctionDepth)
    {
        Error(io, "function nesting too deep");
        exit_ = true;
        return 1;
    }
    const std::vector<std::string> saved = state_.positional;
    state_.positional = arguments;
    ++function_depth_;
    local_frames_.emplace_back();
    const int status = ExecCommand(*function->function_body, io, nullptr, nullptr);
    Restore(local_frames_.back());
    local_frames_.pop_back();
    --function_depth_;
    state_.positional = saved;
    return_ = false;
    return status;
}

std::string Shell::FindProgram(const std::string& name)
{
    if (name.find('/') != std::string::npos)
    {
        return name;
    }
    std::string path = DefaultPath;
    const auto found = state_.variables.find("PATH");
    if (found != state_.variables.end())
    {
        path = found->second.value;
    }
    size_t start = 0;
    while (start <= path.size())
    {
        size_t end = path.find(':', start);
        if (end == std::string::npos)
        {
            end = path.size();
        }
        if (end > start)
        {
            const std::string candidate = path.substr(start, end - start) + "/" + name;
            struct stat status;
            if (stat(candidate.c_str(), &status) == 0 && S_ISREG(status.st_mode))
            {
                return candidate;
            }
        }
        start = end + 1;
    }
    return "";
}

std::vector<std::string>
Shell::BuildEnvironment(const std::vector<std::pair<std::string, std::string>>& extra)
{
    std::map<std::string, std::string> merged;
    for (const auto& entry : state_.variables)
    {
        if (entry.second.exported)
        {
            merged[entry.first] = entry.second.value;
        }
    }
    for (const auto& entry : extra)
    {
        merged[entry.first] = entry.second;
    }
    std::vector<std::string> strings;
    strings.reserve(merged.size());
    for (const auto& entry : merged)
    {
        strings.push_back(entry.first + "=" + entry.second);
    }
    return strings;
}

int Shell::RunExternal(const std::vector<std::string>& words,
                       const std::vector<std::pair<std::string, std::string>>& environment,
                       const Io& io, pid_t* child, int* capture_read)
{
    const std::string path = FindProgram(words[0]);
    if (path.empty())
    {
        Error(io, words[0] + ": not found");
        return 127;
    }
    const std::vector<std::string> strings = BuildEnvironment(environment);
    std::vector<char*> envp;
    envp.reserve(strings.size() + 1);
    for (const std::string& entry : strings)
    {
        envp.push_back(const_cast<char*>(entry.c_str()));
    }
    envp.push_back(nullptr);
    std::vector<char*> argv;
    argv.reserve(words.size() + 1);
    for (const std::string& word : words)
    {
        argv.push_back(const_cast<char*>(word.c_str()));
    }
    argv.push_back(nullptr);

    int capture_pipe[2] = {-1, -1};
    int out_fd = io.out.fd;
    int err_fd = io.err.fd;
    if (io.out.capture != nullptr)
    {
        if (MakePipe(capture_pipe) != 0)
        {
            Error(io, "cannot create a pipe");
            return 1;
        }
        out_fd = capture_pipe[1];
        if (io.err.capture == io.out.capture)
        {
            err_fd = out_fd;
        }
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (io.in != 0)
    {
        posix_spawn_file_actions_adddup2(&actions, io.in, 0);
    }
    if (out_fd != 1)
    {
        posix_spawn_file_actions_adddup2(&actions, out_fd, 1);
    }
    if (err_fd != 2)
    {
        posix_spawn_file_actions_adddup2(&actions, err_fd, 2);
    }
    pid_t pid = 0;
    const int error = posix_spawn(&pid, path.c_str(), &actions, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    if (capture_pipe[1] >= 0)
    {
        close(capture_pipe[1]);
    }
    if (error != 0)
    {
        if (capture_pipe[0] >= 0)
        {
            close(capture_pipe[0]);
        }
        Error(io, words[0] + ": " + strerror(error));
        return error == ENOENT ? 127 : 126;
    }
    if (capture_read != nullptr)
    {
        *capture_read = capture_pipe[0];
    }
    else if (capture_pipe[0] >= 0)
    {
        Drain(capture_pipe[0], io.out.capture);
        close(capture_pipe[0]);
    }
    if (child != nullptr)
    {
        *child = pid;
        return 0;
    }
    return WaitFor(pid);
}

} // namespace FeatherOS::User::Sh
