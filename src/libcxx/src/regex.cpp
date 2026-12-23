#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef FEATHEROS_HOST_TEST
#include "libcxx/include/memory"
#include "libcxx/include/regex"
#include "libcxx/include/vector"
#else
#include <memory>
#include <regex>
#include <vector>
#endif

// The matcher is a backtracking machine over a compiled program: byte characters, no look-behind,
// and a step limit that reports error_complexity.
// NOLINTBEGIN(bugprone-std-namespace-modification)
namespace FEATHEROS_STD_NAMESPACE
{

namespace
{
using regex_constants::error_type;
using Flags = unsigned;

enum Op : uint8_t
{
    OpChar,
    OpAny,
    OpClass,
    OpSplit,
    OpJump,
    OpSave,
    OpBegin,
    OpEnd,
    OpWordEdge,
    OpNotWordEdge,
    OpBackRef,
    OpLook,
    OpLookEnd,
    OpLoopMark,
    OpLoopCheck,
    OpMatch
};

struct Inst
{
    Op op;
    int a;
    int b;
};

struct ByteSet
{
    uint8_t bits[32] = {};
    void Add(unsigned c)
    {
        bits[c >> 3] = static_cast<uint8_t>(bits[c >> 3] | (1u << (c & 7)));
    }
    bool Has(unsigned c) const
    {
        return (bits[c >> 3] >> (c & 7)) & 1u;
    }
    void AddRange(unsigned low, unsigned high)
    {
        for (unsigned c = low; c <= high; c++)
        {
            Add(c);
        }
    }
    void Invert()
    {
        for (uint8_t& byte : bits)
        {
            byte = static_cast<uint8_t>(~byte);
        }
    }
};

bool IsWord(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

unsigned char Lower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + 32) : c;
}

unsigned char Upper(unsigned char c)
{
    return (c >= 'a' && c <= 'z') ? static_cast<unsigned char>(c - 32) : c;
}

bool NamedClass(const char* name, size_t length, ByteSet& set)
{
    static const auto alpha = [](unsigned char c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; };
    static const auto digit = [](unsigned char c) { return c >= '0' && c <= '9'; };
    for (unsigned c = 0; c < 256; c++)
    {
        const auto ch = static_cast<unsigned char>(c);
        bool in = false;
        const auto is = [&](const char* word)
        { return strlen(word) == length && memcmp(word, name, length) == 0; };
        if (is("alpha"))
        {
            in = alpha(ch);
        }
        else if (is("digit"))
        {
            in = digit(ch);
        }
        else if (is("alnum"))
        {
            in = alpha(ch) || digit(ch);
        }
        else if (is("upper"))
        {
            in = ch >= 'A' && ch <= 'Z';
        }
        else if (is("lower"))
        {
            in = ch >= 'a' && ch <= 'z';
        }
        else if (is("space"))
        {
            in = ch == ' ' || (ch >= 9 && ch <= 13);
        }
        else if (is("blank"))
        {
            in = ch == ' ' || ch == '\t';
        }
        else if (is("punct"))
        {
            in = ch > 32 && ch < 127 && !alpha(ch) && !digit(ch);
        }
        else if (is("xdigit"))
        {
            in = digit(ch) || ((ch | 32) >= 'a' && (ch | 32) <= 'f');
        }
        else if (is("cntrl"))
        {
            in = ch < 32 || ch == 127;
        }
        else if (is("print"))
        {
            in = ch >= 32 && ch < 127;
        }
        else if (is("graph"))
        {
            in = ch > 32 && ch < 127;
        }
        else if (is("w"))
        {
            in = IsWord(ch);
        }
        else
        {
            return false;
        }
        if (in)
        {
            set.Add(c);
        }
    }
    return true;
}

void AddEscapeClass(char kind, ByteSet& set)
{
    ByteSet part;
    for (unsigned c = 0; c < 256; c++)
    {
        const auto ch = static_cast<unsigned char>(c);
        bool in = false;
        switch (kind | 32)
        {
        case 'd':
            in = ch >= '0' && ch <= '9';
            break;
        case 's':
            in = ch == ' ' || (ch >= 9 && ch <= 13);
            break;
        default:
            in = IsWord(ch);
            break;
        }
        if (in)
        {
            part.Add(c);
        }
    }
    if (kind >= 'A' && kind <= 'Z')
    {
        part.Invert();
    }
    for (unsigned i = 0; i < 32; i++)
    {
        set.bits[i] = static_cast<uint8_t>(set.bits[i] | part.bits[i]);
    }
}

struct Fragment
{
    vector<Inst> code;
    bool nullable = false;
};
} // namespace

struct RegexProgram
{
    vector<Inst> code;
    vector<ByteSet> sets;
    size_t marks = 0;
    size_t loops = 0;
    bool icase = false;
    bool multiline = false;
};

namespace
{
constexpr size_t MaxProgram = 200000;
constexpr int MaxRepeat = 1000;

class Parser
{
public:
    Parser(const char* text, size_t length, Flags flags, RegexProgram& program)
        : p_(text), end_(text + length), flags_(flags), program_(program)
    {
    }

    int Run()
    {
        Fragment body = Disjunction();
        if (error_ == 0 && p_ != end_)
        {
            Fail(regex_constants::error_paren);
        }
        if (error_ == 0 && maxBackRef_ > groups_)
        {
            Fail(regex_constants::error_backref);
        }
        if (error_ != 0)
        {
            return error_ + 1;
        }
        program_.code = static_cast<Fragment&&>(body).code;
        program_.code.push_back({OpMatch, 0, 0});
        program_.marks = (flags_ & regex_constants::nosubs) != 0 ? 0 : static_cast<size_t>(groups_);
        program_.loops = static_cast<size_t>(loops_);
        return 0;
    }

private:
    void Fail(error_type error)
    {
        if (error_ == 0)
        {
            error_ = static_cast<int>(error);
        }
        p_ = end_;
    }
    bool More() const
    {
        return p_ != end_;
    }

    static void Append(Fragment& left, const Fragment& right)
    {
        for (const Inst& inst : right.code)
        {
            left.code.push_back(inst);
        }
    }

    Fragment Disjunction()
    {
        Fragment left = Alternative();
        while (error_ == 0 && More() && *p_ == '|')
        {
            p_++;
            Fragment right = Alternative();
            Fragment joined;
            const int leftSize = static_cast<int>(left.code.size());
            const int rightSize = static_cast<int>(right.code.size());
            joined.code.push_back({OpSplit, 1, leftSize + 2});
            Append(joined, left);
            joined.code.push_back({OpJump, rightSize + 1, 0});
            Append(joined, right);
            joined.nullable = left.nullable || right.nullable;
            left = static_cast<Fragment&&>(joined);
        }
        return left;
    }

    Fragment Alternative()
    {
        Fragment result;
        result.nullable = true;
        while (error_ == 0 && More() && *p_ != '|' && *p_ != ')')
        {
            Fragment term = Term();
            Append(result, term);
            result.nullable = result.nullable && term.nullable;
            if (result.code.size() > MaxProgram)
            {
                Fail(regex_constants::error_complexity);
            }
        }
        return result;
    }

    static Fragment Single(Op op, int a = 0, int b = 0, bool nullable = false)
    {
        Fragment fragment;
        fragment.code.push_back({op, a, b});
        fragment.nullable = nullable;
        return fragment;
    }

    int AddSet(const ByteSet& set)
    {
        program_.sets.push_back(set);
        return static_cast<int>(program_.sets.size() - 1);
    }

    bool Icase() const
    {
        return (flags_ & regex_constants::icase) != 0;
    }

    void FoldCase(ByteSet& set) const
    {
        if (!Icase())
        {
            return;
        }
        ByteSet folded = set;
        for (unsigned c = 0; c < 256; c++)
        {
            if (set.Has(c))
            {
                folded.Add(Lower(static_cast<unsigned char>(c)));
                folded.Add(Upper(static_cast<unsigned char>(c)));
            }
        }
        set = folded;
    }

    static int HexValue(char c)
    {
        if (c >= '0' && c <= '9')
        {
            return c - '0';
        }
        if ((c | 32) >= 'a' && (c | 32) <= 'f')
        {
            return (c | 32) - 'a' + 10;
        }
        return -1;
    }

    // After the backslash; returns the character for the escapes that are one, or -1 and sets
    // kind when it is a class escape such as \d.
    int CharacterEscape(char& kind)
    {
        kind = 0;
        if (!More())
        {
            Fail(regex_constants::error_escape);
            return 0;
        }
        const char c = *p_++;
        switch (c)
        {
        case 'n':
            return '\n';
        case 't':
            return '\t';
        case 'r':
            return '\r';
        case 'f':
            return '\f';
        case 'v':
            return '\v';
        case '0':
            return 0;
        case 'd':
        case 'D':
        case 's':
        case 'S':
        case 'w':
        case 'W':
            kind = c;
            return -1;
        case 'x':
        case 'u':
        {
            const int digits = c == 'x' ? 2 : 4;
            int value = 0;
            for (int i = 0; i < digits; i++)
            {
                const int digit = More() ? HexValue(*p_) : -1;
                if (digit < 0)
                {
                    Fail(regex_constants::error_escape);
                    return 0;
                }
                value = value * 16 + digit;
                p_++;
            }
            if (value > 255)
            {
                Fail(regex_constants::error_escape);
            }
            return value;
        }
        case 'c':
            if (More() && (*p_ | 32) >= 'a' && (*p_ | 32) <= 'z')
            {
                return *p_++ % 32;
            }
            Fail(regex_constants::error_escape);
            return 0;
        default:
            if ((c | 32) >= 'a' && (c | 32) <= 'z')
            {
                Fail(regex_constants::error_escape);
            }
            return static_cast<unsigned char>(c);
        }
    }

    Fragment Bracket()
    {
        ByteSet set;
        bool negate = false;
        if (More() && *p_ == '^')
        {
            negate = true;
            p_++;
        }
        bool closed = false;
        while (More())
        {
            if (*p_ == ']')
            {
                p_++;
                closed = true;
                break;
            }
            int low = -1;
            if (*p_ == '[' && p_ + 1 != end_ && p_[1] == ':')
            {
                const char* name = p_ + 2;
                const char* close = name;
                while (close + 1 < end_ && !(close[0] == ':' && close[1] == ']'))
                {
                    close++;
                }
                if (close + 1 >= end_ || !NamedClass(name, static_cast<size_t>(close - name), set))
                {
                    Fail(regex_constants::error_ctype);
                    return Fragment{};
                }
                p_ = close + 2;
                continue;
            }
            if (*p_ == '\\')
            {
                p_++;
                char kind = 0;
                if (More() && *p_ == 'b')
                {
                    p_++;
                    low = '\b';
                }
                else
                {
                    low = CharacterEscape(kind);
                }
                if (kind != 0)
                {
                    AddEscapeClass(kind, set);
                    continue;
                }
            }
            else
            {
                low = static_cast<unsigned char>(*p_++);
            }
            int high = low;
            if (More() && *p_ == '-' && p_ + 1 != end_ && p_[1] != ']')
            {
                p_++;
                if (*p_ == '\\')
                {
                    p_++;
                    char kind = 0;
                    high = CharacterEscape(kind);
                    if (kind != 0)
                    {
                        Fail(regex_constants::error_range);
                    }
                }
                else
                {
                    high = static_cast<unsigned char>(*p_++);
                }
                if (high < low)
                {
                    Fail(regex_constants::error_range);
                }
            }
            if (error_ != 0)
            {
                return Fragment{};
            }
            set.AddRange(static_cast<unsigned>(low), static_cast<unsigned>(high));
        }
        if (!closed)
        {
            Fail(regex_constants::error_brack);
            return Fragment{};
        }
        FoldCase(set);
        if (negate)
        {
            set.Invert();
        }
        return Single(OpClass, AddSet(set));
    }

    Fragment ClassEscape(char kind)
    {
        ByteSet set;
        AddEscapeClass(kind, set);
        return Single(OpClass, AddSet(set));
    }

    Fragment Literal(unsigned char c)
    {
        return Single(OpChar, Icase() ? Lower(c) : c);
    }

    Fragment Group()
    {
        bool capture = true;
        bool look = false;
        bool negate = false;
        if (More() && *p_ == '?')
        {
            if (p_ + 1 == end_)
            {
                Fail(regex_constants::error_paren);
                return Fragment{};
            }
            const char kind = p_[1];
            if (kind == ':' || kind == '=' || kind == '!')
            {
                capture = false;
                look = kind != ':';
                negate = kind == '!';
                p_ += 2;
            }
            else
            {
                Fail(regex_constants::error_paren);
                return Fragment{};
            }
        }
        const int index = capture ? ++groups_ : 0;
        Fragment body = Disjunction();
        if (error_ != 0)
        {
            return Fragment{};
        }
        if (!More() || *p_ != ')')
        {
            Fail(regex_constants::error_paren);
            return Fragment{};
        }
        p_++;
        Fragment result;
        const bool record = capture && (flags_ & regex_constants::nosubs) == 0;
        if (look)
        {
            result.code.push_back({OpLook, static_cast<int>(body.code.size()) + 2, negate});
            Append(result, body);
            result.code.push_back({OpLookEnd, 0, 0});
            result.nullable = true;
            return result;
        }
        if (record)
        {
            result.code.push_back({OpSave, 2 * index, 0});
        }
        Append(result, body);
        if (record)
        {
            result.code.push_back({OpSave, 2 * index + 1, 0});
        }
        result.nullable = body.nullable;
        return result;
    }

    bool ParseCount(int& low, int& high)
    {
        const char* q = p_;
        if (q == end_ || *q != '{')
        {
            return false;
        }
        q++;
        auto number = [&](int& value)
        {
            if (q == end_ || *q < '0' || *q > '9')
            {
                return false;
            }
            value = 0;
            while (q != end_ && *q >= '0' && *q <= '9')
            {
                value = value * 10 + (*q - '0');
                if (value > 100000)
                {
                    value = 100000;
                }
                q++;
            }
            return true;
        };
        if (!number(low))
        {
            return false;
        }
        high = low;
        if (q != end_ && *q == ',')
        {
            q++;
            if (q != end_ && *q == '}')
            {
                high = -1;
            }
            else if (!number(high))
            {
                return false;
            }
        }
        if (q == end_ || *q != '}')
        {
            return false;
        }
        p_ = q + 1;
        return true;
    }

    Fragment Term()
    {
        Fragment atom;
        const char c = *p_;
        if (c == '*' || c == '+' || c == '?')
        {
            Fail(regex_constants::error_badrepeat);
            return atom;
        }
        p_++;
        switch (c)
        {
        case '^':
            atom = Single(OpBegin, 0, 0, true);
            break;
        case '$':
            atom = Single(OpEnd, 0, 0, true);
            break;
        case '.':
            atom = Single(OpAny);
            break;
        case '[':
            atom = Bracket();
            break;
        case '(':
            atom = Group();
            break;
        case '\\':
        {
            if (!More())
            {
                Fail(regex_constants::error_escape);
                break;
            }
            if (*p_ == 'b' || *p_ == 'B')
            {
                atom = Single(*p_ == 'b' ? OpWordEdge : OpNotWordEdge, 0, 0, true);
                p_++;
                break;
            }
            if (*p_ >= '1' && *p_ <= '9')
            {
                int number = 0;
                while (More() && *p_ >= '0' && *p_ <= '9' && number < 1000)
                {
                    number = number * 10 + (*p_++ - '0');
                }
                if (number > maxBackRef_)
                {
                    maxBackRef_ = number;
                }
                atom = Single(OpBackRef, number, 0, true);
                break;
            }
            char kind = 0;
            const int value = CharacterEscape(kind);
            if (error_ != 0)
            {
                break;
            }
            atom = kind != 0 ? ClassEscape(kind) : Literal(static_cast<unsigned char>(value));
            break;
        }
        default:
            atom = Literal(static_cast<unsigned char>(c));
            break;
        }
        if (error_ != 0)
        {
            return Fragment{};
        }
        return Quantify(static_cast<Fragment&&>(atom));
    }

    Fragment Repeat(const Fragment& body, int low, int high, bool lazy)
    {
        Fragment result;
        result.nullable = body.nullable || low == 0;
        const int size = static_cast<int>(body.code.size());
        if (static_cast<size_t>(size) * static_cast<size_t>(high < 0 ? low + 1 : high) > MaxProgram)
        {
            Fail(regex_constants::error_complexity);
            return Fragment{};
        }
        for (int i = 0; i < low; i++)
        {
            Append(result, body);
        }
        const auto split = [&](int skip)
        { return lazy ? Inst{OpSplit, skip, 1} : Inst{OpSplit, 1, skip}; };
        if (high < 0)
        {
            if (body.nullable)
            {
                const int loop = loops_++;
                result.code.push_back(split(size + 4));
                result.code.push_back({OpLoopMark, loop, 0});
                Append(result, body);
                result.code.push_back({OpLoopCheck, loop, 0});
                result.code.push_back({OpJump, -(size + 3), 0});
            }
            else
            {
                result.code.push_back(split(size + 2));
                Append(result, body);
                result.code.push_back({OpJump, -(size + 1), 0});
            }
            return result;
        }
        const int extra = high - low;
        for (int i = 0; i < extra; i++)
        {
            result.code.push_back(split((size + 1) * (extra - i)));
            Append(result, body);
        }
        return result;
    }

    Fragment Quantify(Fragment atom)
    {
        int low = 1;
        int high = 1;
        if (!More())
        {
            return atom;
        }
        if (*p_ == '*')
        {
            low = 0;
            high = -1;
            p_++;
        }
        else if (*p_ == '+')
        {
            low = 1;
            high = -1;
            p_++;
        }
        else if (*p_ == '?')
        {
            low = 0;
            high = 1;
            p_++;
        }
        else if (*p_ == '{')
        {
            if (!ParseCount(low, high))
            {
                return atom;
            }
            if (high >= 0 && high < low)
            {
                Fail(regex_constants::error_badbrace);
                return Fragment{};
            }
            if (low > MaxRepeat || high > MaxRepeat)
            {
                Fail(regex_constants::error_badbrace);
                return Fragment{};
            }
        }
        else
        {
            return atom;
        }
        bool lazy = false;
        if (More() && *p_ == '?')
        {
            lazy = true;
            p_++;
        }
        if (low == 1 && high == 1)
        {
            return atom;
        }
        return Repeat(atom, low, high, lazy);
    }

    const char* p_;
    const char* end_;
    Flags flags_;
    RegexProgram& program_;
    int error_ = 0;
    int groups_ = 0;
    int loops_ = 0;
    int maxBackRef_ = 0;
};

constexpr size_t StepLimit = 20000000;

struct Frame
{
    enum Kind : uint8_t
    {
        Branch,
        Capture,
        Mark
    } kind;
    int slot;
    const char* where;
};

class Machine
{
public:
    Machine(const RegexProgram& program, const char* base, const char* end, unsigned flags,
            bool full, const char** captures)
        : program_(program), base_(base), end_(end), flags_(flags), full_(full),
          captures_(captures), marks_(program.loops, nullptr)
    {
    }

    bool exhausted() const
    {
        return steps_ > StepLimit;
    }

    bool Start(const char* position)
    {
        const size_t slots = 2 * (program_.marks + 1);
        for (size_t i = 0; i < slots; i++)
        {
            captures_[i] = nullptr;
        }
        const char* finish = nullptr;
        if (!Run(0, position, finish))
        {
            return false;
        }
        captures_[0] = position;
        captures_[1] = finish;
        return true;
    }

private:
    bool Boundary(const char* position) const
    {
        const bool before = position > base_ && IsWord(static_cast<unsigned char>(position[-1]));
        const bool after = position < end_ && IsWord(static_cast<unsigned char>(*position));
        return before != after;
    }

    bool Run(int start, const char* position, const char*& finish)
    {
        vector<Frame> stack;
        int pc = start;
        const bool icase = program_.icase;
        for (;;)
        {
            bool ok = true;
            if (++steps_ > StepLimit)
            {
                return false;
            }
            const Inst& inst = program_.code[static_cast<size_t>(pc)];
            switch (inst.op)
            {
            case OpChar:
                if (position < end_ && (icase ? Lower(static_cast<unsigned char>(*position))
                                              : static_cast<unsigned char>(*position)) == inst.a)
                {
                    position++;
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            case OpAny:
                if (position < end_ && *position != '\n' && *position != '\r')
                {
                    position++;
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            case OpClass:
                if (position < end_ && program_.sets[static_cast<size_t>(inst.a)].Has(
                                           static_cast<unsigned char>(*position)))
                {
                    position++;
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            case OpSplit:
                stack.push_back({Frame::Branch, pc + inst.b, position});
                pc += inst.a;
                break;
            case OpJump:
                pc += inst.a;
                break;
            case OpSave:
                stack.push_back({Frame::Capture, inst.a, captures_[inst.a]});
                captures_[inst.a] = position;
                pc++;
                break;
            case OpLoopMark:
                stack.push_back({Frame::Mark, inst.a, marks_[static_cast<size_t>(inst.a)]});
                marks_[static_cast<size_t>(inst.a)] = position;
                pc++;
                break;
            case OpLoopCheck:
                if (marks_[static_cast<size_t>(inst.a)] == position)
                {
                    ok = false;
                }
                else
                {
                    pc++;
                }
                break;
            case OpBegin:
                if ((position == base_ && (flags_ & regex_constants::match_not_bol) == 0) ||
                    (program_.multiline && position > base_ &&
                     (position[-1] == '\n' || position[-1] == '\r')))
                {
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            case OpEnd:
                if ((position == end_ && (flags_ & regex_constants::match_not_eol) == 0) ||
                    (program_.multiline && position < end_ &&
                     (*position == '\n' || *position == '\r')))
                {
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            case OpWordEdge:
            case OpNotWordEdge:
                if (Boundary(position) == (inst.op == OpWordEdge))
                {
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            case OpBackRef:
            {
                const bool known = static_cast<size_t>(inst.a) <= program_.marks;
                const char* from = known ? captures_[2 * static_cast<size_t>(inst.a)] : nullptr;
                const char* to = known ? captures_[2 * static_cast<size_t>(inst.a) + 1] : nullptr;
                if (static_cast<size_t>(inst.a) > program_.marks || from == nullptr ||
                    to == nullptr)
                {
                    pc++;
                    break;
                }
                const auto length = static_cast<size_t>(to - from);
                bool same = static_cast<size_t>(end_ - position) >= length;
                for (size_t i = 0; same && i < length; i++)
                {
                    same = icase ? Lower(static_cast<unsigned char>(from[i])) ==
                                       Lower(static_cast<unsigned char>(position[i]))
                                 : from[i] == position[i];
                }
                if (same)
                {
                    position += length;
                    pc++;
                }
                else
                {
                    ok = false;
                }
                break;
            }
            case OpLook:
            {
                const size_t slots = 2 * (program_.marks + 1);
                vector<const char*> saved(captures_, captures_ + slots);
                const char* unused = nullptr;
                const bool found = Run(pc + 1, position, unused);
                if (inst.b != 0)
                {
                    for (size_t i = 0; i < slots; i++)
                    {
                        captures_[i] = saved[i];
                    }
                }
                if (found != (inst.b != 0))
                {
                    pc += inst.a;
                }
                else
                {
                    ok = false;
                }
                break;
            }
            case OpLookEnd:
                finish = position;
                return true;
            case OpMatch:
                if (full_ && position != end_)
                {
                    ok = false;
                    break;
                }
                if ((flags_ & regex_constants::match_not_null) != 0 && position == lastStart_)
                {
                    ok = false;
                    break;
                }
                finish = position;
                return true;
            }
            if (ok)
            {
                continue;
            }
            for (;;)
            {
                if (stack.empty())
                {
                    return false;
                }
                const Frame frame = stack.back();
                stack.pop_back();
                if (frame.kind == Frame::Capture)
                {
                    captures_[frame.slot] = frame.where;
                }
                else if (frame.kind == Frame::Mark)
                {
                    marks_[static_cast<size_t>(frame.slot)] = frame.where;
                }
                else
                {
                    pc = frame.slot;
                    position = frame.where;
                    break;
                }
            }
        }
    }

public:
    void SetStart(const char* position)
    {
        lastStart_ = position;
    }

private:
    const RegexProgram& program_;
    const char* base_;
    const char* end_;
    unsigned flags_;
    bool full_;
    const char** captures_;
    vector<const char*> marks_;
    size_t steps_ = 0;
    const char* lastStart_ = nullptr;
};
} // namespace

namespace __detail
{
int RegexCompile(const char* pattern, size_t length, unsigned flags,
                 shared_ptr<RegexProgram>& program, size_t& marks)
{
    auto built = make_shared<RegexProgram>();
    built->icase = (flags & regex_constants::icase) != 0;
    built->multiline = (flags & regex_constants::multiline) != 0;
    Parser parser(pattern, length, flags, *built);
    if (const int error = parser.Run(); error != 0)
    {
        return error;
    }
    marks = built->marks;
    program = static_cast<shared_ptr<RegexProgram>&&>(built);
    return 0;
}

int RegexExec(const RegexProgram& program, const char* base, const char* end, const char* from,
              unsigned flags, bool full, const char** captures)
{
    Machine machine(program, base, end, flags, full, captures);
    for (const char* start = from;; start++)
    {
        machine.SetStart(start);
        if (machine.Start(start))
        {
            return 1;
        }
        if (machine.exhausted())
        {
            return -static_cast<int>(regex_constants::error_complexity) - 1;
        }
        if (start == end || full || (flags & regex_constants::match_continuous) != 0)
        {
            return 0;
        }
    }
}

} // namespace __detail
} // namespace FEATHEROS_STD_NAMESPACE
// NOLINTEND(bugprone-std-namespace-modification)
