#include "user/debug/expression.h"

#include "user/debug/value_formatters.h"

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

using Kind = TypeInfo::Kind;

constexpr size_t MaximumValueBytes = 1U << 20;
constexpr size_t MaximumElements = 200;
constexpr size_t RepeatThreshold = 10;
constexpr size_t MaximumStringBytes = 200;
constexpr int MaximumDepth = 16;
constexpr size_t MaximumPreviewElements = 12;
constexpr uint64_t MaximumPreviewBytes = 4096;

std::string HexText(uint64_t value)
{
    char text[24];
    snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

struct Bytes
{
    const uint8_t* data;
    size_t size;
    size_t position = 0;
    bool failed = false;

    uint64_t Fixed(size_t count)
    {
        uint64_t value = 0;
        if (count > size - position)
        {
            failed = true;
            return 0;
        }
        memcpy(&value, data + position, count);
        position += count;
        return value;
    }
    uint64_t Uleb()
    {
        uint64_t value = 0;
        unsigned shift = 0;
        while (position < size)
        {
            const uint8_t byte = data[position++];
            if (shift < 64)
            {
                value |= static_cast<uint64_t>(byte & 0x7f) << shift;
            }
            shift += 7;
            if ((byte & 0x80) == 0)
            {
                return value;
            }
        }
        failed = true;
        return 0;
    }
    int64_t Sleb()
    {
        int64_t value = 0;
        unsigned shift = 0;
        while (position < size)
        {
            const uint8_t byte = data[position++];
            if (shift < 64)
            {
                value |= static_cast<int64_t>(byte & 0x7f) << shift;
            }
            shift += 7;
            if ((byte & 0x80) == 0)
            {
                if (shift < 64 && (byte & 0x40) != 0)
                {
                    value |= -(static_cast<int64_t>(1) << shift);
                }
                return value;
            }
        }
        failed = true;
        return 0;
    }
};

struct Location
{
    enum class Kind
    {
        Memory,
        Register,
        Immediate,
    };
    Kind kind = Kind::Memory;
    uint64_t value = 0;
};

bool ReadRegisterValue(const Scope& scope, uint32_t number, uint64_t* value, std::string* error)
{
    if (!scope.context->ReadRegister(number, value))
    {
        *error = "Cannot read register " + std::to_string(number) + ".";
        return false;
    }
    return true;
}

bool RunLocation(const Scope& scope, const uint8_t* code, size_t size, Location* out,
                 std::string* error, int depth);

bool FrameBase(const Scope& scope, uint64_t* value, std::string* error, int depth)
{
    if (scope.function == nullptr || scope.function->frame_base.empty() || depth > 2)
    {
        *error = "No frame base for this function.";
        return false;
    }
    Location location;
    if (!RunLocation(scope, scope.function->frame_base.data(), scope.function->frame_base.size(),
                     &location, error, depth + 1))
    {
        return false;
    }
    if (location.kind == Location::Kind::Register)
    {
        return ReadRegisterValue(scope, static_cast<uint32_t>(location.value), value, error);
    }
    *value = location.value;
    return true;
}

bool RunLocation(const Scope& scope, const uint8_t* code, size_t size, Location* out,
                 std::string* error, int depth)
{
    std::vector<uint64_t> stack;
    Bytes reader{code, size};
    out->kind = Location::Kind::Memory;
    auto pop = [&](uint64_t* value)
    {
        if (stack.empty())
        {
            return false;
        }
        *value = stack.back();
        stack.pop_back();
        return true;
    };
    while (reader.position < size && !reader.failed)
    {
        const uint8_t op = code[reader.position++];
        uint64_t left = 0;
        uint64_t right = 0;
        uint64_t register_value = 0;
        if (op >= 0x30 && op <= 0x4f)
        {
            stack.push_back(op - 0x30);
        }
        else if (op >= 0x50 && op <= 0x6f)
        {
            out->kind = Location::Kind::Register;
            out->value = op - 0x50;
            return reader.position == size;
        }
        else if (op >= 0x70 && op <= 0x8f)
        {
            const int64_t offset = reader.Sleb();
            if (!ReadRegisterValue(scope, op - 0x70, &register_value, error))
            {
                return false;
            }
            stack.push_back(register_value + static_cast<uint64_t>(offset));
        }
        else
        {
            switch (op)
            {
            case 0x03:
                stack.push_back(reader.Fixed(8) + scope.base);
                break;
            case 0x06:
                if (!pop(&left) || !scope.context->ReadMemory(left, &right, 8))
                {
                    *error = "Cannot dereference in a location expression.";
                    return false;
                }
                stack.push_back(right);
                break;
            case 0x08:
                stack.push_back(reader.Fixed(1));
                break;
            case 0x09:
                stack.push_back(static_cast<uint64_t>(static_cast<int8_t>(reader.Fixed(1))));
                break;
            case 0x0a:
                stack.push_back(reader.Fixed(2));
                break;
            case 0x0b:
                stack.push_back(static_cast<uint64_t>(static_cast<int16_t>(reader.Fixed(2))));
                break;
            case 0x0c:
                stack.push_back(reader.Fixed(4));
                break;
            case 0x0d:
                stack.push_back(static_cast<uint64_t>(static_cast<int32_t>(reader.Fixed(4))));
                break;
            case 0x0e:
            case 0x0f:
                stack.push_back(reader.Fixed(8));
                break;
            case 0x10:
                stack.push_back(reader.Uleb());
                break;
            case 0x11:
                stack.push_back(static_cast<uint64_t>(reader.Sleb()));
                break;
            case 0x12:
                if (stack.empty())
                {
                    *error = "Empty location stack.";
                    return false;
                }
                stack.push_back(stack.back());
                break;
            case 0x13:
                pop(&left);
                break;
            case 0x1c:
            case 0x22:
                if (!pop(&right) || !pop(&left))
                {
                    *error = "Empty location stack.";
                    return false;
                }
                stack.push_back(op == 0x22 ? left + right : left - right);
                break;
            case 0x23:
                if (!pop(&left))
                {
                    *error = "Empty location stack.";
                    return false;
                }
                stack.push_back(left + reader.Uleb());
                break;
            case 0x90:
                out->kind = Location::Kind::Register;
                out->value = reader.Uleb();
                return reader.position == size;
            case 0x91:
            {
                const int64_t offset = reader.Sleb();
                if (!FrameBase(scope, &register_value, error, depth))
                {
                    return false;
                }
                stack.push_back(register_value + static_cast<uint64_t>(offset));
                break;
            }
            case 0x92:
            {
                const uint32_t number = static_cast<uint32_t>(reader.Uleb());
                const int64_t offset = reader.Sleb();
                if (!ReadRegisterValue(scope, number, &register_value, error))
                {
                    return false;
                }
                stack.push_back(register_value + static_cast<uint64_t>(offset));
                break;
            }
            case 0x9c:
            {
                uint32_t number = 0;
                int64_t offset = 0;
                if (!scope.dwarf->FrameRule(scope.pc, &number, &offset) ||
                    !ReadRegisterValue(scope, number, &register_value, error))
                {
                    *error = "No call frame information for this address.";
                    return false;
                }
                stack.push_back(register_value + static_cast<uint64_t>(offset));
                break;
            }
            case 0x9f:
                out->kind = Location::Kind::Immediate;
                if (!pop(&out->value))
                {
                    *error = "Empty location stack.";
                    return false;
                }
                return true;
            default:
                *error = "<optimized out>";
                return false;
            }
        }
    }
    if (reader.failed || stack.empty())
    {
        *error = "<optimized out>";
        return false;
    }
    out->value = stack.back();
    return true;
}

const TypeInfo* Stripped(const Scope& scope, uint64_t type)
{
    return scope.dwarf->Strip(type);
}

bool IsFloat(const TypeInfo* type)
{
    return type != nullptr && type->kind == Kind::Base && type->encoding == EncodingFloat;
}

bool IsSignedType(const TypeInfo* type)
{
    if (type == nullptr)
    {
        return false;
    }
    return type->kind == Kind::Base &&
           (type->encoding == EncodingSigned || type->encoding == EncodingSignedChar);
}

bool IsScalar(const TypeInfo* type)
{
    return type != nullptr && (type->kind == Kind::Base || type->kind == Kind::Pointer ||
                               type->kind == Kind::Enum || type->kind == Kind::Reference);
}

bool Integer(const Scope& scope, const Value& value, int64_t* result)
{
    const TypeInfo* type = Stripped(scope, value.type);
    if (!IsScalar(type) || value.bytes.empty() || value.bytes.size() > 8)
    {
        return false;
    }
    if (IsFloat(type))
    {
        if (value.bytes.size() == 4)
        {
            float number;
            memcpy(&number, value.bytes.data(), 4);
            *result = static_cast<int64_t>(number);
        }
        else if (value.bytes.size() == 8)
        {
            double number;
            memcpy(&number, value.bytes.data(), 8);
            *result = static_cast<int64_t>(number);
        }
        else
        {
            return false;
        }
        return true;
    }
    uint64_t raw = 0;
    memcpy(&raw, value.bytes.data(), value.bytes.size());
    bool is_signed = IsSignedType(type);
    if (type->kind == Kind::Enum)
    {
        const TypeInfo* underlying = type->target != 0 ? Stripped(scope, type->target) : nullptr;
        is_signed = IsSignedType(underlying);
    }
    if (is_signed && value.bytes.size() < 8)
    {
        const unsigned shift = static_cast<unsigned>(64 - value.bytes.size() * 8);
        *result = static_cast<int64_t>(raw << shift) >> shift;
    }
    else
    {
        *result = static_cast<int64_t>(raw);
    }
    return true;
}

bool Number(const Scope& scope, const Value& value, double* result, bool* floating)
{
    const TypeInfo* type = Stripped(scope, value.type);
    *floating = IsFloat(type);
    if (*floating)
    {
        if (value.bytes.size() == 4)
        {
            float number;
            memcpy(&number, value.bytes.data(), 4);
            *result = number;
            return true;
        }
        if (value.bytes.size() == 8)
        {
            memcpy(result, value.bytes.data(), 8);
            return true;
        }
        return false;
    }
    int64_t integer = 0;
    if (!Integer(scope, value, &integer))
    {
        return false;
    }
    *result = static_cast<double>(integer);
    return true;
}

Value MakeInteger(uint64_t type, uint64_t size, int64_t number)
{
    Value value;
    value.type = type;
    value.bytes.resize(size);
    memcpy(value.bytes.data(), &number, size);
    return value;
}

Value MakeDouble(double number)
{
    Value value;
    value.type = TypeDouble;
    value.bytes.resize(8);
    memcpy(value.bytes.data(), &number, 8);
    return value;
}

void ClearBits(const std::vector<uint8_t>& clear, std::vector<uint8_t>* bytes)
{
    for (size_t index = 0; index < clear.size() && index < bytes->size(); ++index)
    {
        (*bytes)[index] = static_cast<uint8_t>((*bytes)[index] & ~clear[index]);
    }
}

bool Fetch(const Scope& scope, uint64_t type, uint64_t address, Value* value, std::string* error)
{
    const uint64_t size = scope.dwarf->SizeOf(type);
    if (size > MaximumValueBytes)
    {
        *error = "The value is too large to print.";
        return false;
    }
    value->type = type;
    value->bytes.assign(size, 0);
    value->in_memory = true;
    value->address = address;
    if (size != 0 && !scope.context->ReadMemory(address, value->bytes.data(), size))
    {
        *error = "Cannot access memory at address " + HexText(address);
        return false;
    }
    return true;
}

struct Token
{
    enum class Kind
    {
        End,
        Number,
        Identifier,
        Register,
        Punctuation,
    };
    Kind kind = Kind::End;
    std::string text;
    uint64_t number = 0;
};

bool Tokenize(const std::string& text, std::vector<Token>* tokens, std::string* error)
{
    size_t at = 0;
    while (at < text.size())
    {
        const char letter = text[at];
        if (letter == ' ' || letter == '\t')
        {
            ++at;
            continue;
        }
        Token token;
        if (letter >= '0' && letter <= '9')
        {
            char* end = nullptr;
            token.kind = Token::Kind::Number;
            token.number = strtoull(text.c_str() + at, &end, 0);
            at = static_cast<size_t>(end - text.c_str());
        }
        else if (letter == '\'' && at + 2 < text.size() && text[at + 2] == '\'')
        {
            token.kind = Token::Kind::Number;
            token.number = static_cast<unsigned char>(text[at + 1]);
            at += 3;
        }
        else if (letter == '_' || (letter >= 'a' && letter <= 'z') ||
                 (letter >= 'A' && letter <= 'Z') || letter == '$')
        {
            size_t end = at + 1;
            while (end < text.size() &&
                   (text[end] == '_' || (text[end] >= 'a' && text[end] <= 'z') ||
                    (text[end] >= 'A' && text[end] <= 'Z') ||
                    (text[end] >= '0' && text[end] <= '9') ||
                    (text[end] == ':' && end + 1 < text.size() && text[end + 1] == ':')))
            {
                end += text[end] == ':' ? 2 : 1;
            }
            token.kind = letter == '$' ? Token::Kind::Register : Token::Kind::Identifier;
            token.text = text.substr(letter == '$' ? at + 1 : at, end - at - (letter == '$'));
            at = end;
        }
        else
        {
            static const char* const Two[] = {"->", "==", "!=", "<=", ">=", "&&", "||", "<<", ">>"};
            token.kind = Token::Kind::Punctuation;
            token.text = std::string(1, letter);
            for (const char* two : Two)
            {
                if (text.compare(at, 2, two) == 0)
                {
                    token.text = two;
                }
            }
            if (strchr("+-*/%&|^~!()[].<>", letter) == nullptr && token.text.size() == 1)
            {
                *error = std::string("Invalid character '") + letter + "' in expression.";
                return false;
            }
            at += token.text.size();
        }
        tokens->push_back(token);
    }
    tokens->push_back(Token());
    return true;
}

class Parser
{
public:
    Parser(const Scope& scope, std::vector<Token> tokens)
        : scope_(scope), tokens_(std::move(tokens))
    {
    }

    bool Parse(Value* value, std::string* error)
    {
        error_ = error;
        if (!Binary(0, value))
        {
            return false;
        }
        if (Current().kind != Token::Kind::End)
        {
            return Fail("A syntax error in expression, near `" + Current().text + "'.");
        }
        return true;
    }

private:
    const Token& Current() const
    {
        return tokens_[position_];
    }
    bool Is(const char* text) const
    {
        return Current().kind == Token::Kind::Punctuation && Current().text == text;
    }
    bool Fail(const std::string& message)
    {
        *error_ = message;
        return false;
    }

    static int Precedence(const std::string& text)
    {
        static const struct
        {
            const char* text;
            int level;
        } Table[] = {{"||", 1}, {"&&", 2}, {"|", 3}, {"^", 4},  {"&", 5},  {"==", 6},
                     {"!=", 6}, {"<", 7},  {">", 7}, {"<=", 7}, {">=", 7}, {"<<", 8},
                     {">>", 8}, {"+", 9},  {"-", 9}, {"*", 10}, {"/", 10}, {"%", 10}};
        for (const auto& entry : Table)
        {
            if (text == entry.text)
            {
                return entry.level;
            }
        }
        return 0;
    }

    bool Binary(int minimum, Value* result)
    {
        if (!Unary(result))
        {
            return false;
        }
        while (Current().kind == Token::Kind::Punctuation)
        {
            const std::string op = Current().text;
            const int level = Precedence(op);
            if (level == 0 || level <= minimum)
            {
                break;
            }
            ++position_;
            Value right;
            if (!Binary(level, &right) || !Apply(op, *result, right, result))
            {
                return false;
            }
        }
        return true;
    }

    bool Decay(Value* value)
    {
        const TypeInfo* type = Stripped(scope_, value->type);
        if (type != nullptr && type->kind == Kind::Array && value->in_memory)
        {
            *value = MakeInteger(scope_.dwarf->PointerTo(type->target), 8,
                                 static_cast<int64_t>(value->address));
        }
        return true;
    }

    bool Apply(const std::string& op, Value left, Value right, Value* result)
    {
        Decay(&left);
        Decay(&right);
        const TypeInfo* left_type = Stripped(scope_, left.type);
        const TypeInfo* right_type = Stripped(scope_, right.type);
        if (!IsScalar(left_type) || !IsScalar(right_type))
        {
            return Fail("Argument to arithmetic operation not a number or boolean.");
        }
        const bool left_pointer = left_type->kind == Kind::Pointer;
        const bool right_pointer = right_type->kind == Kind::Pointer;
        int64_t a = 0;
        int64_t b = 0;
        if ((left_pointer || right_pointer) && (op == "+" || op == "-"))
        {
            if (left_pointer && right_pointer && op == "-")
            {
                Integer(scope_, left, &a);
                Integer(scope_, right, &b);
                const uint64_t step =
                    std::max<uint64_t>(1, scope_.dwarf->SizeOf(left_type->target));
                *result = MakeInteger(TypeLong, 8, (a - b) / static_cast<int64_t>(step));
                return true;
            }
            const Value& pointer = left_pointer ? left : right;
            const Value& offset = left_pointer ? right : left;
            const TypeInfo* pointer_type = left_pointer ? left_type : right_type;
            if (!Integer(scope_, pointer, &a) || !Integer(scope_, offset, &b))
            {
                return Fail("Invalid pointer arithmetic.");
            }
            const int64_t step = static_cast<int64_t>(
                std::max<uint64_t>(1, scope_.dwarf->SizeOf(pointer_type->target)));
            *result = MakeInteger(pointer.type, 8, a + (op == "+" ? b : -b) * step);
            return true;
        }
        double x;
        double y;
        bool left_float;
        bool right_float;
        if (!Number(scope_, left, &x, &left_float) || !Number(scope_, right, &y, &right_float))
        {
            return Fail("Argument to arithmetic operation not a number or boolean.");
        }
        if (left_float || right_float)
        {
            if (op == "+" || op == "-" || op == "*" || op == "/")
            {
                if (op == "/" && y == 0)
                {
                    return Fail("Division by zero");
                }
                *result = MakeDouble(op == "+"   ? x + y
                                     : op == "-" ? x - y
                                     : op == "*" ? x * y
                                                 : x / y);
                return true;
            }
            if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=")
            {
                const bool truth = op == "=="   ? x == y
                                   : op == "!=" ? x != y
                                   : op == "<"  ? x < y
                                   : op == ">"  ? x > y
                                   : op == "<=" ? x <= y
                                                : x >= y;
                *result = MakeInteger(TypeInt, 4, truth);
                return true;
            }
            return Fail("Integer operands are required for " + op + ".");
        }
        Integer(scope_, left, &a);
        Integer(scope_, right, &b);
        if ((op == "/" || op == "%") && b == 0)
        {
            return Fail("Division by zero");
        }
        int64_t number = 0;
        bool logical = false;
        if (op == "+")
        {
            number = static_cast<int64_t>(static_cast<uint64_t>(a) + static_cast<uint64_t>(b));
        }
        else if (op == "-")
        {
            number = static_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b));
        }
        else if (op == "*")
        {
            number = static_cast<int64_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b));
        }
        else if (op == "/")
        {
            number = a / b;
        }
        else if (op == "%")
        {
            number = a % b;
        }
        else if (op == "&")
        {
            number = a & b;
        }
        else if (op == "|")
        {
            number = a | b;
        }
        else if (op == "^")
        {
            number = a ^ b;
        }
        else if (op == "<<")
        {
            number = b < 0 || b > 63 ? 0 : static_cast<int64_t>(static_cast<uint64_t>(a) << b);
        }
        else if (op == ">>")
        {
            number = b < 0 || b > 63 ? 0 : a >> b;
        }
        else
        {
            logical = true;
            number = op == "=="   ? a == b
                     : op == "!=" ? a != b
                     : op == "<"  ? a < b
                     : op == ">"  ? a > b
                     : op == "<=" ? a <= b
                     : op == ">=" ? a >= b
                     : op == "&&" ? (a != 0 && b != 0)
                                  : (a != 0 || b != 0);
        }
        const bool wide = !logical && (left.bytes.size() > 4 || right.bytes.size() > 4);
        *result = wide ? MakeInteger(TypeLong, 8, number) : MakeInteger(TypeInt, 4, number);
        return true;
    }

    bool Dereference(const Value& pointer, Value* result)
    {
        Value value = pointer;
        Decay(&value);
        const TypeInfo* type = Stripped(scope_, value.type);
        if (type == nullptr || (type->kind != Kind::Pointer && type->kind != Kind::Reference))
        {
            return Fail("Attempt to take contents of a non-pointer value.");
        }
        if (type->target == 0 || Stripped(scope_, type->target) == nullptr)
        {
            return Fail("Attempt to take contents of a non-pointer value.");
        }
        int64_t address;
        Integer(scope_, value, &address);
        return Fetch(scope_, type->target, static_cast<uint64_t>(address), result, error_);
    }

    bool Component(const Value& base, const std::string& name, Value* result)
    {
        Value value = base;
        const TypeInfo* type = Stripped(scope_, value.type);
        if (type != nullptr && (type->kind == Kind::Pointer || type->kind == Kind::Reference))
        {
            if (!Dereference(value, &value))
            {
                return false;
            }
            type = Stripped(scope_, value.type);
        }
        if (type != nullptr && type->kind == Kind::Struct && type->object != 0 &&
            name.rfind(LibraryChildPrefix, 0) != 0)
        {
            uint64_t object = 0;
            memcpy(&object, value.bytes.data(), std::min<size_t>(8, value.bytes.size()));
            if (!Fetch(scope_, SwiftObjectType(scope_, type->object, object), object, &value,
                       error_))
            {
                return false;
            }
            type = Stripped(scope_, value.type);
        }
        if (type == nullptr || type->kind != Kind::Struct)
        {
            return Fail("Attempt to extract a component of a value that is not a structure.");
        }
        if (name.rfind(LibraryChildPrefix, 0) == 0)
        {
            LibraryChild child;
            if (!LibraryChildAt(scope_, value.type, *type, value.bytes.data(), value.bytes.size(),
                                value.in_memory ? value.address : 0,
                                strtoull(name.c_str() + strlen(LibraryChildPrefix), nullptr, 10),
                                &child))
            {
                return Fail("The value has no such element.");
            }
            if (!Fetch(scope_, child.type, child.address, result, error_))
            {
                return false;
            }
            ClearBits(child.clear, &result->bytes);
            return true;
        }
        if (FindMember(value, *type, name, 0, result, 0))
        {
            return true;
        }
        return Fail("There is no member named " + name + ".");
    }

    bool FindMember(const Value& base, const TypeInfo& type, const std::string& name,
                    uint64_t offset, Value* result, int depth)
    {
        if (depth > MaximumDepth)
        {
            return false;
        }
        for (const Member& member : type.members)
        {
            const uint64_t size = scope_.dwarf->SizeOf(member.type);
            const uint64_t at = offset + member.offset;
            if (member.name.empty() || (member.base && member.name != name))
            {
                const TypeInfo* inner = Stripped(scope_, member.type);
                if (inner != nullptr && inner->kind == Kind::Struct &&
                    FindMember(base, *inner, name, at, result, depth + 1))
                {
                    return true;
                }
                continue;
            }
            if (member.name != name)
            {
                continue;
            }
            if (member.bit_size != 0)
            {
                const uint64_t bit = member.bit_offset;
                uint64_t raw = 0;
                for (uint64_t index = 0; index < 8 && bit / 8 + index < base.bytes.size(); ++index)
                {
                    raw |= static_cast<uint64_t>(base.bytes[bit / 8 + index]) << (8 * index);
                }
                raw >>= bit % 8;
                raw &= member.bit_size >= 64 ? ~0ULL : (1ULL << member.bit_size) - 1;
                const TypeInfo* member_type = Stripped(scope_, member.type);
                if (IsSignedType(member_type) && (raw >> (member.bit_size - 1)) != 0)
                {
                    raw |= member.bit_size < 64 ? ~0ULL << member.bit_size : 0;
                }
                *result = MakeInteger(member.type, std::max<uint64_t>(size, 1),
                                      static_cast<int64_t>(raw));
                return true;
            }
            if (at + size > base.bytes.size())
            {
                return false;
            }
            result->type = member.type;
            result->bytes.assign(base.bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                 base.bytes.begin() + static_cast<std::ptrdiff_t>(at + size));
            result->in_memory = base.in_memory;
            result->address = base.address + at;
            return true;
        }
        return false;
    }

    bool Index(const Value& base, const Value& index_value, Value* result)
    {
        const TypeInfo* type = Stripped(scope_, base.type);
        int64_t index = 0;
        if (!Integer(scope_, index_value, &index))
        {
            return Fail("Argument to arithmetic operation not a number or boolean.");
        }
        if (type == nullptr || (type->kind != Kind::Array && type->kind != Kind::Pointer))
        {
            return Fail("Cannot subscript something of type `" +
                        TypeName(*scope_.dwarf, base.type) + "'");
        }
        uint64_t element_type = type->target;
        if (type->kind == Kind::Array && type->dimensions.size() > 1)
        {
            element_type = scope_.dwarf->ArrayOf(
                type->target,
                std::vector<uint64_t>(type->dimensions.begin() + 1, type->dimensions.end()));
        }
        const uint64_t size = std::max<uint64_t>(1, scope_.dwarf->SizeOf(element_type));
        uint64_t address;
        if (type->kind == Kind::Array)
        {
            if (!base.in_memory)
            {
                return Fail("Cannot subscript a value that is not in memory.");
            }
            address = base.address;
        }
        else
        {
            int64_t pointer;
            Integer(scope_, base, &pointer);
            address = static_cast<uint64_t>(pointer);
        }
        return Fetch(scope_, element_type, address + static_cast<uint64_t>(index) * size, result,
                     error_);
    }

    bool Unary(Value* result)
    {
        if (Current().kind == Token::Kind::Punctuation)
        {
            const std::string op = Current().text;
            if (op == "-" || op == "!" || op == "~" || op == "*" || op == "&")
            {
                ++position_;
                Value operand;
                if (!Unary(&operand))
                {
                    return false;
                }
                if (op == "*")
                {
                    return Dereference(operand, result);
                }
                if (op == "&")
                {
                    if (!operand.in_memory)
                    {
                        return Fail("Attempt to take address of value not located in memory.");
                    }
                    *result = MakeInteger(scope_.dwarf->PointerTo(operand.type), 8,
                                          static_cast<int64_t>(operand.address));
                    return true;
                }
                Decay(&operand);
                double number;
                bool floating;
                if (!Number(scope_, operand, &number, &floating))
                {
                    return Fail("Argument to arithmetic operation not a number or boolean.");
                }
                if (floating)
                {
                    if (op == "-")
                    {
                        *result = MakeDouble(-number);
                        return true;
                    }
                    if (op == "!")
                    {
                        *result = MakeInteger(TypeInt, 4, number == 0);
                        return true;
                    }
                    return Fail("Integer operand required for ~.");
                }
                int64_t integer = 0;
                Integer(scope_, operand, &integer);
                const uint64_t size = operand.bytes.size() > 4 ? 8 : 4;
                const uint64_t type = size == 8 ? TypeLong : TypeInt;
                *result = MakeInteger(type, size,
                                      op == "-"   ? -integer
                                      : op == "!" ? integer == 0
                                                  : ~integer);
                return true;
            }
        }
        return Postfix(result);
    }

    bool Primary(Value* result)
    {
        const Token token = Current();
        if (token.kind == Token::Kind::Number)
        {
            ++position_;
            const bool wide = token.number > 0x7fffffffULL;
            *result = MakeInteger(wide ? TypeLong : TypeInt, wide ? 8 : 4,
                                  static_cast<int64_t>(token.number));
            return true;
        }
        if (token.kind == Token::Kind::Register)
        {
            ++position_;
            uint64_t value;
            if (!scope_.context->NamedRegister(token.text, &value))
            {
                return Fail("Invalid register `" + token.text + "'");
            }
            *result = MakeInteger(TypeLong, 8, static_cast<int64_t>(value));
            return true;
        }
        if (token.kind == Token::Kind::Identifier)
        {
            ++position_;
            return Lookup(token.text, result);
        }
        if (Is("("))
        {
            ++position_;
            if (!Binary(0, result))
            {
                return false;
            }
            if (!Is(")"))
            {
                return Fail("A syntax error in expression, near `" + Current().text + "'.");
            }
            ++position_;
            return true;
        }
        return Fail("A syntax error in expression, near `" + Current().text + "'.");
    }

    bool Lookup(const std::string& name, Value* result)
    {
        if (scope_.function != nullptr)
        {
            for (const Variable& variable : scope_.dwarf->Variables(*scope_.function, scope_.pc))
            {
                if (variable.name == name)
                {
                    return ReadVariable(scope_, variable, result, error_);
                }
            }
        }
        if (const Variable* global = scope_.dwarf->FindGlobal(name); global != nullptr)
        {
            return ReadVariable(scope_, *global, result, error_);
        }
        return Fail("No symbol \"" + name + "\" in current context.");
    }

    bool Postfix(Value* result)
    {
        if (!Primary(result))
        {
            return false;
        }
        for (;;)
        {
            if (Is("["))
            {
                ++position_;
                Value index;
                if (!Binary(0, &index))
                {
                    return false;
                }
                if (!Is("]"))
                {
                    return Fail("A syntax error in expression, near `" + Current().text + "'.");
                }
                ++position_;
                if (!Index(*result, index, result))
                {
                    return false;
                }
            }
            else if (Is(".") || Is("->"))
            {
                ++position_;
                if (Current().kind != Token::Kind::Identifier)
                {
                    return Fail("A syntax error in expression, near `" + Current().text + "'.");
                }
                const std::string name = Current().text;
                ++position_;
                if (!Component(*result, name, result))
                {
                    return false;
                }
            }
            else
            {
                return true;
            }
        }
    }

    const Scope& scope_;
    std::vector<Token> tokens_;
    size_t position_ = 0;
    std::string* error_ = nullptr;
};

std::string Escaped(unsigned char letter, char quote)
{
    switch (letter)
    {
    case '\n':
        return "\\n";
    case '\t':
        return "\\t";
    case '\r':
        return "\\r";
    case '\\':
        return "\\\\";
    default:
        break;
    }
    if (letter == static_cast<unsigned char>(quote))
    {
        return std::string("\\") + quote;
    }
    if (letter < 0x20 || letter >= 0x7f)
    {
        char text[8];
        snprintf(text, sizeof(text), "\\%03o", letter);
        return text;
    }
    return std::string(1, static_cast<char>(letter));
}

std::string FormatInteger(const TypeInfo& type, uint64_t raw, size_t size, bool is_signed,
                          char format)
{
    char text[40];
    if (format == 'x')
    {
        const uint64_t mask = size >= 8 ? ~0ULL : (1ULL << (size * 8)) - 1;
        snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(raw & mask));
        return text;
    }
    if (is_signed || format == 'd')
    {
        const unsigned shift = static_cast<unsigned>(64 - size * 8);
        const int64_t extended =
            size >= 8 ? static_cast<int64_t>(raw) : static_cast<int64_t>(raw << shift) >> shift;
        snprintf(text, sizeof(text), "%lld", static_cast<long long>(extended));
    }
    else
    {
        snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(raw));
    }
    std::string result = text;
    const bool character =
        type.kind == Kind::Base && size == 1 &&
        (type.encoding == EncodingSignedChar || type.encoding == EncodingUnsignedChar);
    if (character && format == 0)
    {
        result += " '" + Escaped(static_cast<unsigned char>(raw), '\'') + "'";
    }
    return result;
}

std::string FormatAt(const Scope& scope, uint64_t type_id, const uint8_t* data, size_t size,
                     char format, bool top_level, int depth);

std::string FormatString(const uint8_t* data, size_t size, bool truncated)
{
    std::string text = "\"";
    for (size_t index = 0; index < size; ++index)
    {
        text += Escaped(data[index], '"');
    }
    text += truncated ? "\"..." : "\"";
    return text;
}

std::string FormatArray(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size,
                        char format, int depth)
{
    uint64_t element_type = type.target;
    if (type.dimensions.size() > 1)
    {
        element_type = scope.dwarf->ArrayOf(
            type.target, std::vector<uint64_t>(type.dimensions.begin() + 1, type.dimensions.end()));
    }
    const uint64_t element_size = scope.dwarf->SizeOf(element_type);
    const uint64_t count = type.dimensions.empty() ? 0 : type.dimensions[0];
    if (element_size == 0 || count == 0 || element_size * count > size)
    {
        return "{}";
    }
    const TypeInfo* element = scope.dwarf->Strip(type.target);
    if (element != nullptr && element->kind == Kind::Base && element_size == 1 && format == 0 &&
        (element->encoding == EncodingSignedChar || element->encoding == EncodingUnsignedChar) &&
        type.dimensions.size() == 1)
    {
        size_t length = 0;
        while (length < count && data[length] != 0)
        {
            ++length;
        }
        const bool truncated = length > MaximumStringBytes;
        return FormatString(data, std::min<size_t>(length, MaximumStringBytes), truncated);
    }
    std::string text = "{";
    size_t shown = 0;
    for (uint64_t index = 0; index < count;)
    {
        if (shown >= MaximumElements)
        {
            text += "...";
            break;
        }
        uint64_t run = 1;
        while (index + run < count &&
               memcmp(data + index * element_size, data + (index + run) * element_size,
                      element_size) == 0)
        {
            ++run;
        }
        if (shown != 0)
        {
            text += ", ";
        }
        text += FormatAt(scope, element_type, data + index * element_size, element_size, format,
                         false, depth + 1);
        if (run >= RepeatThreshold)
        {
            text += " <repeats " + std::to_string(run) + " times>";
            index += run;
            shown += RepeatThreshold;
        }
        else
        {
            ++index;
            ++shown;
        }
    }
    return text + "}";
}

bool ReadString(const Scope& scope, uint64_t address, std::string* out, bool* truncated)
{
    *truncated = false;
    for (size_t index = 0; index < MaximumStringBytes; ++index)
    {
        uint8_t letter;
        if (!scope.context->ReadMemory(address + index, &letter, 1))
        {
            return index != 0;
        }
        if (letter == 0)
        {
            return true;
        }
        out->push_back(static_cast<char>(letter));
    }
    *truncated = true;
    return true;
}

const Member* FindMember(const TypeInfo& type, const char* name)
{
    for (const Member& member : type.members)
    {
        if (member.name == name)
        {
            return &member;
        }
    }
    return nullptr;
}

uint64_t LoadWord(const uint8_t* data, size_t size, size_t offset)
{
    uint64_t value = 0;
    if (offset < size)
    {
        memcpy(&value, data + offset, std::min<size_t>(8, size - offset));
    }
    return value;
}

// Our libcxx keeps a local buffer or a heap pointer in m_storage (local when the capacity is
// 15); libstdc++ keeps _M_p, which always points at the characters.
bool ReadLibraryString(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size,
                       std::string* content, bool* truncated)
{
    if (type.name.rfind("basic_string<char,", 0) != 0 &&
        type.name.rfind("basic_string<char>", 0) != 0)
    {
        return false;
    }
    uint64_t length = 0;
    uint64_t address = 0;
    const Member* length_member = FindMember(type, "_M_string_length");
    const Member* pointer_member = FindMember(type, "_M_dataplus");
    const Member* storage = FindMember(type, "m_storage");
    const Member* own_size = FindMember(type, "m_size");
    const Member* capacity = FindMember(type, "m_capacity");
    if (length_member != nullptr && pointer_member != nullptr)
    {
        length = LoadWord(data, size, length_member->offset);
        address = LoadWord(data, size, pointer_member->offset);
    }
    else if (storage != nullptr && own_size != nullptr && capacity != nullptr)
    {
        length = LoadWord(data, size, own_size->offset);
        const bool local = LoadWord(data, size, capacity->offset) == 15;
        if (local)
        {
            length = std::min<uint64_t>(length, 15);
            const size_t shown = std::min<uint64_t>(length, MaximumStringBytes);
            if (storage->offset + shown <= size)
            {
                content->assign(reinterpret_cast<const char*>(data + storage->offset), shown);
                return true;
            }
            return false;
        }
        address = LoadWord(data, size, storage->offset);
    }
    else if (type.members.empty() && size == 32)
    {
        return DecodeFeatherString(*scope.context, data, size, content, truncated);
    }
    else
    {
        return false;
    }
    const size_t shown = std::min<uint64_t>(length, MaximumStringBytes);
    *truncated = length > MaximumStringBytes;
    content->resize(shown);
    return address != 0 &&
           (shown == 0 || scope.context->ReadMemory(address, content->data(), shown));
}

std::string FormatLibraryText(const Scope& scope, uint64_t type_id, const TypeInfo& type,
                              const uint8_t* data, size_t size, char format, int depth,
                              bool* handled)
{
    LibraryValue library;
    *handled = FormatLibraryValue(scope, type_id, type, data, size, &library);
    if (!*handled)
    {
        return "";
    }
    if (!library.fields.empty() && depth == 0)
    {
        std::string text = library.summary + " {";
        for (size_t index = 0; index < library.fields.size(); ++index)
        {
            const LibraryChild& field = library.fields[index];
            const uint64_t width = scope.dwarf->SizeOf(field.type);
            std::vector<uint8_t> bytes(width);
            const bool ok = width != 0 && width <= MaximumPreviewBytes &&
                            scope.context->ReadMemory(field.address, bytes.data(), width);
            text +=
                (index != 0 ? ", " : "") +
                (field.name.empty() ? std::string() : field.name + (field.keyed ? ": " : " = ")) +
                (ok ? FormatAt(scope, field.type, bytes.data(), width, format, false, depth + 1)
                    : std::string("<invalid>"));
        }
        return text + (library.more_fields ? ", ...}" : "}");
    }
    const uint64_t stride =
        library.element_type != 0 ? scope.dwarf->SizeOf(library.element_type) : 0;
    if (stride == 0 || stride > MaximumPreviewBytes || library.count == 0)
    {
        return library.summary.empty() ? "<value>" : library.summary;
    }
    std::string text = library.bare ? (library.summary.empty() ? "" : library.summary + " ")
                                    : library.summary + " {";
    const size_t shown = std::min(library.count, MaximumPreviewElements);
    std::vector<uint8_t> bytes(stride);
    for (size_t index = 0; index < shown; ++index)
    {
        const uint64_t at = library.element_address + index * library.element_stride;
        bool ok = true;
        if (library.payload_inside)
        {
            ok = library.payload_offset + stride <= size;
            if (ok)
            {
                memcpy(bytes.data(), data + library.payload_offset, stride);
                ClearBits(library.clear, &bytes);
            }
        }
        else
        {
            ok = scope.context->ReadMemory(at, bytes.data(), stride);
        }
        text += (index != 0 ? ", " : "") + (ok ? FormatAt(scope, library.element_type, bytes.data(),
                                                          stride, format, false, depth + 1)
                                               : std::string("<invalid>"));
    }
    if (library.bare)
    {
        return text;
    }
    return text + (library.count > shown ? ", ...}" : "}");
}

std::string FormatAt(const Scope& scope, uint64_t type_id, const uint8_t* data, size_t size,
                     char format, bool top_level, int depth)
{
    const TypeInfo* type = scope.dwarf->Strip(type_id);
    if (type == nullptr || depth > MaximumDepth)
    {
        return "void";
    }
    switch (type->kind)
    {
    case Kind::Base:
    {
        if (type->encoding == EncodingFloat && format == 0)
        {
            char text[40];
            if (size == 4)
            {
                float number;
                memcpy(&number, data, 4);
                snprintf(text, sizeof(text), "%.9g", static_cast<double>(number));
                return text;
            }
            if (size == 8)
            {
                double number;
                memcpy(&number, data, 8);
                snprintf(text, sizeof(text), "%.17g", number);
                return text;
            }
            return "<unsupported float size>";
        }
        if (size > 8)
        {
            return "<unsupported size>";
        }
        uint64_t raw = 0;
        memcpy(&raw, data, size);
        if (type->encoding == EncodingBoolean && format == 0)
        {
            return raw == 0 ? "false" : raw == 1 ? "true" : std::to_string(raw);
        }
        return FormatInteger(*type, raw, size, IsSignedType(type), format);
    }
    case Kind::Enum:
    {
        uint64_t raw = 0;
        memcpy(&raw, data, std::min<size_t>(size, 8));
        const TypeInfo* underlying = type->target != 0 ? scope.dwarf->Strip(type->target) : nullptr;
        const bool is_signed = IsSignedType(underlying);
        const unsigned shift = static_cast<unsigned>(64 - std::min<size_t>(size, 8) * 8);
        const int64_t value = is_signed && size < 8 ? static_cast<int64_t>(raw << shift) >> shift
                                                    : static_cast<int64_t>(raw);
        if (format == 0)
        {
            for (const Enumerator& enumerator : type->enumerators)
            {
                if (enumerator.value == value)
                {
                    return enumerator.name;
                }
            }
        }
        return FormatInteger(*type, raw, size, is_signed, format);
    }
    case Kind::Pointer:
    case Kind::Reference:
    {
        uint64_t address = 0;
        memcpy(&address, data, std::min<size_t>(size, 8));
        std::string text = HexText(address);
        const TypeInfo* target = type->target != 0 ? scope.dwarf->Strip(type->target) : nullptr;
        const bool character =
            target != nullptr && target->kind == Kind::Base && target->size == 1 &&
            (target->encoding == EncodingSignedChar || target->encoding == EncodingUnsignedChar);
        if (format != 0)
        {
            return text;
        }
        if (type->kind == Kind::Reference && target != nullptr && address != 0 &&
            target->kind != Kind::Function)
        {
            const uint64_t width = scope.dwarf->SizeOf(type->target);
            std::vector<uint8_t> bytes(width);
            if (width != 0 && width <= MaximumPreviewBytes &&
                scope.context->ReadMemory(address, bytes.data(), width))
            {
                text += ": " + FormatAt(scope, type->target, bytes.data(), width, format, false,
                                        depth + 1);
            }
            return top_level ? "(" + TypeName(*scope.dwarf, type_id) + ") @" + text : "@" + text;
        }
        if (character)
        {
            std::string content;
            bool truncated = false;
            if (address != 0 && ReadString(scope, address, &content, &truncated))
            {
                text += " " + FormatString(reinterpret_cast<const uint8_t*>(content.data()),
                                           content.size(), truncated);
            }
            return text;
        }
        const std::string symbol = address != 0 ? scope.context->Describe(address) : "";
        if (!symbol.empty())
        {
            text += " " + symbol;
        }
        if (top_level)
        {
            text = "(" + TypeName(*scope.dwarf, type_id) + ") " + text;
        }
        return text;
    }
    case Kind::Struct:
    {
        if (format == 0)
        {
            std::string content;
            bool truncated = false;
            bool handled = false;
            std::string library =
                FormatLibraryText(scope, type_id, *type, data, size, format, depth, &handled);
            if (handled)
            {
                return library;
            }
            if (ReadLibraryString(scope, *type, data, size, &content, &truncated))
            {
                return FormatString(reinterpret_cast<const uint8_t*>(content.data()),
                                    content.size(), truncated);
            }
            if (type->name == "String" && FindMember(*type, "_guts") != nullptr)
            {
                return "<Swift String: unsupported>";
            }
        }
        if (format == 0 && type->members.size() == 1 && type->members[0].name == "__elements" &&
            type->members[0].offset + scope.dwarf->SizeOf(type->members[0].type) <= size)
        {
            return FormatAt(scope, type->members[0].type, data + type->members[0].offset,
                            scope.dwarf->SizeOf(type->members[0].type), format, false, depth + 1);
        }
        std::string text = "{";
        bool first = true;
        for (const Member& member : type->members)
        {
            const uint64_t member_size = scope.dwarf->SizeOf(member.type);
            std::string content;
            if (member.bit_size != 0)
            {
                uint64_t raw = 0;
                for (uint64_t index = 0; index < 8 && member.bit_offset / 8 + index < size; ++index)
                {
                    raw |= static_cast<uint64_t>(data[member.bit_offset / 8 + index])
                           << (8 * index);
                }
                raw = (raw >> (member.bit_offset % 8)) &
                      (member.bit_size >= 64 ? ~0ULL : (1ULL << member.bit_size) - 1);
                const TypeInfo* field = scope.dwarf->Strip(member.type);
                if (IsSignedType(field) && member.bit_size < 64 &&
                    (raw >> (member.bit_size - 1)) != 0)
                {
                    content =
                        std::to_string(static_cast<int64_t>(raw | (~0ULL << member.bit_size)));
                }
                else
                {
                    content = std::to_string(raw);
                }
            }
            else if (member.offset + member_size > size)
            {
                content = "<invalid>";
            }
            else
            {
                content = FormatAt(scope, member.type, data + member.offset, member_size, format,
                                   false, depth + 1);
            }
            if (!first)
            {
                text += ", ";
            }
            first = false;
            text += (member.base           ? "<" + member.name + "> = "
                     : member.name.empty() ? ""
                                           : member.name + " = ") +
                    content;
        }
        return text + "}";
    }
    case Kind::Array:
        return FormatArray(scope, *type, data, size, format, depth);
    case Kind::Function:
        return "{" + TypeName(*scope.dwarf, type_id) + "}";
    case Kind::PointerToMember:
        return "unsupported: pointer to member";
    default:
        return "unsupported: " + (type->name.empty() ? std::string("unknown type") : type->name);
    }
}

} // namespace

std::string TypeName(const DwarfInfo& dwarf, uint64_t id)
{
    const TypeInfo* type = dwarf.Type(id);
    if (type == nullptr)
    {
        return "void";
    }
    switch (type->kind)
    {
    case Kind::Base:
    case Kind::Typedef:
        return type->name.empty() ? "?" : type->name;
    case Kind::Struct:
        return std::string(type->is_union ? "union " : "struct ") +
               (type->name.empty() ? "{...}" : type->name);
    case Kind::Enum:
        return "enum " + (type->name.empty() ? "{...}" : type->name);
    case Kind::Qualifier:
    {
        const TypeInfo* inner = dwarf.Type(type->target);
        if (inner != nullptr && (inner->kind == Kind::Pointer || inner->kind == Kind::Reference))
        {
            return TypeName(dwarf, type->target) + " " + type->qualifier;
        }
        return type->qualifier + " " + TypeName(dwarf, type->target);
    }
    case Kind::Pointer:
    case Kind::Reference:
    {
        const TypeInfo* inner = dwarf.Type(type->target);
        const char* mark = type->kind == Kind::Pointer ? "*" : type->rvalue ? "&&" : "&";
        if (inner != nullptr && inner->kind == Kind::Function)
        {
            return TypeName(dwarf, inner->target) + " (" + mark + ")(...)";
        }
        const std::string base = TypeName(dwarf, type->target);
        return base + (base.back() == '*' ? "" : " ") + mark;
    }
    case Kind::Array:
    {
        std::string text = TypeName(dwarf, type->target) + " ";
        for (const uint64_t dimension : type->dimensions)
        {
            text += "[" + (dimension == 0 ? "" : std::to_string(dimension)) + "]";
        }
        return text;
    }
    case Kind::Function:
        return TypeName(dwarf, type->target) + " (...)";
    default:
        return "?";
    }
}

bool ReadVariable(const Scope& scope, const Variable& variable, Value* value, std::string* error)
{
    if (variable.location.empty())
    {
        *error = "Variable \"" + variable.name + "\" is optimized out.";
        return false;
    }
    Location location;
    std::string reason;
    if (!RunLocation(scope, variable.location.data(), variable.location.size(), &location, &reason,
                     0))
    {
        *error = "Variable \"" + variable.name + "\": " + reason;
        return false;
    }
    if (location.kind == Location::Kind::Memory)
    {
        return Fetch(scope, variable.type, location.value, value, error);
    }
    uint64_t raw = location.value;
    if (location.kind == Location::Kind::Register &&
        !ReadRegisterValue(scope, static_cast<uint32_t>(location.value), &raw, error))
    {
        return false;
    }
    const uint64_t size =
        std::min<uint64_t>(std::max<uint64_t>(scope.dwarf->SizeOf(variable.type), 1), 8);
    *value = MakeInteger(variable.type, size, static_cast<int64_t>(raw));
    return true;
}

bool Evaluate(const std::string& expression, const Scope& scope, Value* value, std::string* error)
{
    std::vector<Token> tokens;
    if (!Tokenize(expression, &tokens, error))
    {
        return false;
    }
    if (tokens.size() == 1)
    {
        *error = "Argument required (expression to compute).";
        return false;
    }
    Parser parser(scope, std::move(tokens));
    return parser.Parse(value, error);
}

bool DecodeFeatherString(EvalContext& context, const uint8_t* data, size_t size,
                         std::string* content, bool* truncated)
{
    if (size < 32)
    {
        return false;
    }
    const uint64_t length = LoadWord(data, size, 16);
    if (LoadWord(data, size, 24) == 15)
    {
        const size_t shown = std::min<uint64_t>(std::min<uint64_t>(length, 15), MaximumStringBytes);
        content->assign(reinterpret_cast<const char*>(data), shown);
        return true;
    }
    const uint64_t address = LoadWord(data, size, 0);
    const size_t shown = std::min<uint64_t>(length, MaximumStringBytes);
    *truncated = length > MaximumStringBytes;
    content->resize(shown);
    return address != 0 && (shown == 0 || context.ReadMemory(address, content->data(), shown));
}

std::string FormatValue(const Scope& scope, const Value& value, char format, bool top_level)
{
    return FormatAt(scope, value.type, value.bytes.data(), value.bytes.size(), format, top_level,
                    0);
}

} // namespace FeatherOS::Debug
