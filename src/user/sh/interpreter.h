#ifndef FEATHEROS_USER_SH_INTERPRETER_H
#define FEATHEROS_USER_SH_INTERPRETER_H

#include "user/sh/syntax.h"
#include "user/sh/words.h"

#include <map>
#include <string>
#include <sys/types.h>
#include <vector>

namespace FeatherOS::User::Sh
{

struct Stream
{
    int fd = -1;
    // When set, output is collected here instead of written to fd.
    std::string* capture = nullptr;
};

struct Io
{
    int in = 0;
    Stream out = {1, nullptr};
    Stream err = {2, nullptr};
};

struct Variable
{
    std::string value;
    bool exported = false;
};

struct Options
{
    bool errexit = false;
    bool nounset = false;
    bool noglob = false;
    bool trace = false;
};

struct State
{
    std::map<std::string, Variable> variables;
    std::map<std::string, std::shared_ptr<Command>> functions;
    std::vector<std::string> positional;
    std::string name = "sh";
    Options options;
    int last_status = 0;
    size_t getopts_offset = 0;
};

class Shell : public ExpansionHost
{
public:
    Shell();

    void LoadEnvironment(char** environment);
    void SetArguments(const std::string& name, const std::vector<std::string>& arguments);
    Options& MutableOptions()
    {
        return state_.options;
    }

    // Runs a script with the process's own descriptors, then the EXIT trap. Returns its status.
    int Execute(const std::string& text);
    // Runs a script with its standard output collected in output.
    int ExecuteCaptured(const std::string& text, std::string* output);

    bool Get(const std::string& name, std::string* value) override;
    bool Set(const std::string& name, const std::string& value) override;
    std::vector<std::string> Positionals() override
    {
        return state_.positional;
    }
    std::string Substitute(const std::string& script) override;
    bool NoUnset() override
    {
        return state_.options.nounset;
    }
    bool NoGlob() override
    {
        return state_.options.noglob;
    }

private:
    struct SavedVariable
    {
        std::string name;
        bool existed;
        Variable value;
    };

    class RedirectScope;

    int Run(const std::string& text, const Io& io);
    int ExecList(const List& list, const Io& io);
    int ExecAndOr(const AndOr& item, const Io& io);
    int ExecPipeline(const Pipeline& pipeline, const Io& io, bool background);
    int ExecCommand(const Command& command, const Io& io, pid_t* child, int* capture_read);
    int ExecSimple(const Command& command, const Io& io, pid_t* child, int* capture_read);
    int ExecIf(const Command& command, const Io& io);
    int ExecFor(const Command& command, const Io& io);
    int ExecWhile(const Command& command, const Io& io);
    int ExecCase(const Command& command, const Io& io);
    int RunIsolated(const List& list, const Io& io);
    int CallFunction(const std::shared_ptr<Command>& function,
                     const std::vector<std::string>& arguments, const Io& io);
    int RunWords(const std::vector<std::string>& words,
                 const std::vector<std::pair<std::string, std::string>>& environment, const Io& io,
                 pid_t* child, int* capture_read, bool allow_functions);
    bool RunBuiltin(const std::vector<std::string>& words, const Io& io, int* status);
    static bool IsBuiltin(const std::string& name);
    int RunExternal(const std::vector<std::string>& words,
                    const std::vector<std::pair<std::string, std::string>>& environment,
                    const Io& io, pid_t* child, int* capture_read);
    bool ApplyRedirects(const std::vector<Redirect>& redirects, Io* io, RedirectScope* scope);
    bool ExpandWords(const std::vector<std::string>& raw, std::vector<std::string>* words);
    std::string FindProgram(const std::string& name);
    std::vector<std::string>
    BuildEnvironment(const std::vector<std::pair<std::string, std::string>>& extra);
    int WaitFor(pid_t child);
    void Drain(int descriptor, std::string* output);
    void Write(const Stream& stream, const std::string& text);
    void Error(const Io& io, const std::string& message);
    void SetVariable(const std::string& name, const std::string& value);
    void Remember(const std::string& name, std::vector<SavedVariable>* saved);
    void Restore(const std::vector<SavedVariable>& saved);

    int BuiltinEcho(const std::vector<std::string>& words, const Io& io);
    int BuiltinPrintf(const std::vector<std::string>& words, const Io& io);
    int BuiltinRead(const std::vector<std::string>& words, const Io& io);
    int BuiltinGetopts(const std::vector<std::string>& words, const Io& io);
    int BuiltinUmask(const std::vector<std::string>& words, const Io& io);
    int BuiltinCd(const std::vector<std::string>& words, const Io& io);
    int BuiltinSet(const std::vector<std::string>& words, const Io& io);
    int BuiltinExport(const std::vector<std::string>& words, const Io& io, bool export_it);
    int BuiltinCommand(const std::vector<std::string>& words, const Io& io);
    int BuiltinTrap(const std::vector<std::string>& words);
    int BuiltinWait(const std::vector<std::string>& words);
    int BuiltinSource(const std::vector<std::string>& words, const Io& io);

    State state_;
    const Io* current_io_ = nullptr;
    bool exit_ = false;
    bool return_ = false;
    int break_ = 0;
    int continue_ = 0;
    int suppress_ = 0;
    int function_depth_ = 0;
    int substitution_status_ = 0;
    pid_t last_background_ = 0;
    std::vector<pid_t> background_;
    std::vector<std::vector<SavedVariable>> local_frames_;
    std::string exit_trap_;
    int here_counter_ = 0;
};

// printf's formatting, with the shell's escapes; shared with the tests.
std::string FormatPrintf(const std::vector<std::string>& words, size_t first);

} // namespace FeatherOS::User::Sh

#endif
