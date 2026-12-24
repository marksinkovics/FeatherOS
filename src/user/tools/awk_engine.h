#ifndef FEATHEROS_USER_TOOLS_AWK_ENGINE_H
#define FEATHEROS_USER_TOOLS_AWK_ENGINE_H

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace FeatherOS::User::Tools
{

struct AwkImpl;

// A POSIX awk: patterns and ranges, BEGIN/END, fields, arrays, user functions, printf, getline
// in all forms, redirections to files and commands, and the string and math built-ins. Regular
// expressions are POSIX EREs from regcomp. Not supported: regex dynamic-from-string for
// RS, uninitialised-array passing by name in recursion beyond one level, srand's seed return.
class Awk
{
public:
    Awk();
    ~Awk();
    Awk(const Awk&) = delete;
    Awk& operator=(const Awk&) = delete;

    bool Compile(const std::string& program, std::string* error);
    void SetFieldSeparator(const std::string& separator);
    void Assign(const std::string& name, const std::string& value);
    // Operands are file names, "-" or name=value. stdin_text, when not null, replaces standard
    // input; captured, when not null, replaces standard output. Returns the exit status.
    int Run(const std::vector<std::string>& operands, const std::string* stdin_text,
            std::string* captured);
    const std::string& Error() const;

private:
    std::unique_ptr<AwkImpl> m_impl;
};

} // namespace FeatherOS::User::Tools

#endif
