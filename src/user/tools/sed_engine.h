#ifndef FEATHEROS_USER_TOOLS_SED_ENGINE_H
#define FEATHEROS_USER_TOOLS_SED_ENGINE_H

#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::User::Tools
{

struct SedProgram;

// A sed script: s y p P d D n N g G h H x a i c = q Q b t T : { }, addresses N, $, /re/, N,M,
// /re/,/re/, first~step, addr,+N and !. Not supported: r, w, l, e, F, z, & case conversion.
class Sed
{
public:
    Sed();
    ~Sed();
    Sed(const Sed&) = delete;
    Sed& operator=(const Sed&) = delete;

    // script holds the -e and -f texts joined by newlines. False sets error.
    bool Compile(const std::string& script, bool extended, std::string* error);
    // Runs over input; quiet is -n. Line numbers continue across calls only when continuous.
    bool Run(const std::string& input, bool quiet, std::string* output, std::string* error);
    // True after q or Q.
    bool Quit() const;
    void ResetLineNumbers();

private:
    std::unique_ptr<SedProgram> m_program;
};

} // namespace FeatherOS::User::Tools

#endif
