#include "find_expr.h"
#include "tool_io.h"

#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

using namespace FeatherOS::User::Tools;

namespace
{

struct State
{
    FindExpr expr;
    FindContext context;
    int status = 0;
    struct Batch
    {
        const std::vector<std::string>* words;
        std::vector<std::string> files;
    };
    std::vector<Batch> batches;
};

int Run(const std::vector<std::string>& words)
{
    std::vector<char*> args;
    args.reserve(words.size() + 1);
    for (const std::string& word : words)
    {
        args.push_back(const_cast<char*>(word.c_str()));
    }
    args.push_back(nullptr);
    pid_t pid;
    if (posix_spawnp(&pid, args[0], nullptr, nullptr, args.data(), environ) != 0)
    {
        return 127;
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

std::vector<std::string> Substitute(const std::vector<std::string>& words, const std::string& path)
{
    std::vector<std::string> out;
    for (std::string word : words)
    {
        for (size_t at = word.find("{}"); at != std::string::npos;
             at = word.find("{}", at + path.size()))
        {
            word.replace(at, 2, path);
        }
        out.push_back(word);
    }
    return out;
}

bool Exec(const std::vector<std::string>& words, bool batch, const FindFile& file, void* data)
{
    auto* state = static_cast<State*>(data);
    if (!batch)
    {
        return Run(Substitute(words, file.path)) == 0;
    }
    for (auto& entry : state->batches)
    {
        if (entry.words == &words)
        {
            entry.files.push_back(file.path);
            return true;
        }
    }
    state->batches.push_back({&words, {file.path}});
    return true;
}

void Print(const FindFile& file, bool nul, void*)
{
    const std::string text = file.path + (nul ? '\0' : '\n');
    WriteAll(1, text);
}

int64_t NewerThan(const std::string& path, void*)
{
    struct stat status;
    return stat(path.c_str(), &status) == 0 ? status.st_mtime : 0;
}

bool Visit(const WalkEntry& entry, void* data)
{
    auto* state = static_cast<State*>(data);
    if (entry.depth < state->expr.MinDepth())
    {
        return true;
    }
    struct stat status;
    lstat(entry.path.c_str(), &status);
    FindFile file;
    file.path = entry.path;
    const size_t slash = entry.path.find_last_of('/');
    file.name = entry.depth == 0 ? entry.path : entry.path.substr(slash + 1);
    file.type = entry.link ? 'l' : entry.directory ? 'd' : S_ISREG(status.st_mode) ? 'f' : 'o';
    file.mtime = status.st_mtime;
    file.size = status.st_size;
    file.depth = entry.depth;
    state->expr.Evaluate(file, &state->context);
    return !state->context.pruned;
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> paths;
    int i = 1;
    while (i < argc && argv[i][0] != '-' && strcmp(argv[i], "!") != 0 && strcmp(argv[i], "(") != 0)
    {
        paths.push_back(argv[i++]);
    }
    if (paths.empty())
    {
        paths.push_back(".");
    }
    State state;
    std::string error;
    if (!state.expr.Parse(std::vector<std::string>(argv + i, argv + argc), &error))
    {
        fprintf(stderr, "find: %s\n", error.c_str());
        return 1;
    }
    state.context.now = time(nullptr);
    state.context.newer_than = NewerThan;
    state.context.run = Exec;
    state.context.print = Print;
    state.context.data = &state;
    const int max_depth = state.expr.MaxDepth() < 0 ? 1 << 20 : state.expr.MaxDepth();
    for (const std::string& path : paths)
    {
        if (!Walk(path, state.expr.DepthFirst(), Visit, &state, max_depth))
        {
            ReportError("find", path, errno);
            state.status = 1;
        }
    }
    for (const auto& batch : state.batches)
    {
        std::vector<std::string> words;
        for (const std::string& word : *batch.words)
        {
            if (word == "{}")
            {
                words.insert(words.end(), batch.files.begin(), batch.files.end());
            }
            else
            {
                words.push_back(word);
            }
        }
        if (Run(words) != 0)
        {
            state.status = 1;
        }
    }
    return state.status;
}
