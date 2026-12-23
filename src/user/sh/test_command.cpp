#include "user/sh/test_command.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::User::Sh
{

namespace
{

bool IsUnary(const std::string& op)
{
    return op.size() == 2 && op[0] == '-' && strchr("efdrwxszLhnp", op[1]) != nullptr;
}

bool IsBinary(const std::string& op)
{
    static const char* const Operators[] = {"=",   "==",  "!=",  "-eq", "-ne",
                                            "-lt", "-le", "-gt", "-ge"};
    for (const char* known : Operators)
    {
        if (op == known)
        {
            return true;
        }
    }
    return false;
}

class Evaluator
{
public:
    explicit Evaluator(const std::vector<std::string>& arguments) : arguments_(arguments) {}

    int Run(std::string* error)
    {
        if (arguments_.empty())
        {
            return 1;
        }
        const bool value = Or();
        if (error_.empty() && position_ < arguments_.size())
        {
            error_ = "unexpected argument '" + arguments_[position_] + "'";
        }
        *error = error_;
        return !error_.empty() ? 2 : (value ? 0 : 1);
    }

private:
    bool More() const
    {
        return position_ < arguments_.size();
    }
    const std::string& Peek(size_t ahead = 0) const
    {
        return arguments_[position_ + ahead];
    }

    bool Or()
    {
        bool value = And();
        while (More() && Peek() == "-o")
        {
            ++position_;
            const bool right = And();
            value = value || right;
        }
        return value;
    }

    bool And()
    {
        bool value = Not();
        while (More() && Peek() == "-a")
        {
            ++position_;
            const bool right = Not();
            value = value && right;
        }
        return value;
    }

    bool Not()
    {
        if (More() && Peek() == "!" && position_ + 1 < arguments_.size())
        {
            ++position_;
            return !Not();
        }
        return Primary();
    }

    bool Primary()
    {
        if (!More())
        {
            error_ = "argument expected";
            return false;
        }
        if (Peek() == "(" && position_ + 1 < arguments_.size())
        {
            ++position_;
            const bool value = Or();
            if (!More() || Peek() != ")")
            {
                error_ = "missing ')'";
                return false;
            }
            ++position_;
            return value;
        }
        if (position_ + 2 < arguments_.size() && IsBinary(Peek(1)))
        {
            const std::string left = Peek();
            const std::string op = Peek(1);
            const std::string right = Peek(2);
            position_ += 3;
            return Compare(left, op, right);
        }
        if (IsUnary(Peek()) && position_ + 1 < arguments_.size())
        {
            const std::string op = Peek();
            const std::string operand = Peek(1);
            position_ += 2;
            return Unary(op, operand);
        }
        return !arguments_[position_++].empty();
    }

    bool Compare(const std::string& left, const std::string& op, const std::string& right)
    {
        if (op == "=" || op == "==")
        {
            return left == right;
        }
        if (op == "!=")
        {
            return left != right;
        }
        char* left_end = nullptr;
        char* right_end = nullptr;
        const long long a = strtoll(left.c_str(), &left_end, 10);
        const long long b = strtoll(right.c_str(), &right_end, 10);
        if (left.empty() || right.empty() || *left_end != '\0' || *right_end != '\0')
        {
            error_ = "integer expression expected";
            return false;
        }
        if (op == "-eq")
        {
            return a == b;
        }
        if (op == "-ne")
        {
            return a != b;
        }
        if (op == "-lt")
        {
            return a < b;
        }
        if (op == "-le")
        {
            return a <= b;
        }
        return op == "-gt" ? a > b : a >= b;
    }

    static bool Unary(const std::string& op, const std::string& operand)
    {
        const char kind = op[1];
        if (kind == 'n')
        {
            return !operand.empty();
        }
        if (kind == 'z')
        {
            return operand.empty();
        }
        struct stat status;
        const bool link = kind == 'L' || kind == 'h';
        if ((link ? lstat(operand.c_str(), &status) : stat(operand.c_str(), &status)) != 0)
        {
            return false;
        }
        switch (kind)
        {
        case 'e':
            return true;
        case 'f':
            return S_ISREG(status.st_mode);
        case 'd':
            return S_ISDIR(status.st_mode);
        case 's':
            return status.st_size > 0;
        case 'L':
        case 'h':
            return S_ISLNK(status.st_mode);
        case 'p':
            return S_ISFIFO(status.st_mode);
        case 'r':
            return access(operand.c_str(), R_OK) == 0;
        case 'w':
            return access(operand.c_str(), W_OK) == 0;
        default:
            return access(operand.c_str(), X_OK) == 0;
        }
    }

    const std::vector<std::string>& arguments_;
    size_t position_ = 0;
    std::string error_;
};

} // namespace

int EvaluateTest(const std::vector<std::string>& arguments, std::string* error)
{
    Evaluator evaluator(arguments);
    return evaluator.Run(error);
}

} // namespace FeatherOS::User::Sh
