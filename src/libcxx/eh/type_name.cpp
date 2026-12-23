#include "type_name.h"

#include <string.h>

namespace FeatherOS::Eh
{

namespace
{

struct Writer
{
    char* out;
    size_t capacity;
    size_t size = 0;
    bool fits = true;

    void Append(const char* text, size_t length)
    {
        if (size + length + 1 > capacity)
        {
            fits = false;
            return;
        }
        memcpy(out + size, text, length);
        size += length;
        out[size] = '\0';
    }

    void Append(const char* text)
    {
        Append(text, strlen(text));
    }
};

bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool SourceName(const char*& cursor, Writer& writer)
{
    if (!IsDigit(*cursor))
    {
        return false;
    }
    size_t length = 0;
    while (IsDigit(*cursor))
    {
        length = length * 10 + static_cast<size_t>(*cursor - '0');
        if (length > 4096)
        {
            return false;
        }
        ++cursor;
    }
    for (size_t index = 0; index < length; ++index)
    {
        if (cursor[index] == '\0')
        {
            return false;
        }
    }
    if (length >= 9 && memcmp(cursor, "_GLOBAL__", 9) == 0)
    {
        writer.Append("(anonymous namespace)");
    }
    else
    {
        writer.Append(cursor, length);
    }
    cursor += length;
    return true;
}

bool ClassName(const char*& cursor, Writer& writer)
{
    const bool nested = *cursor == 'N';
    if (nested)
    {
        ++cursor;
    }
    for (bool first = true;; first = false)
    {
        if (!first)
        {
            writer.Append("::");
        }
        if (cursor[0] == 'S' && cursor[1] == 't')
        {
            cursor += 2;
            writer.Append("std::");
        }
        if (!SourceName(cursor, writer))
        {
            return false;
        }
        if (nested)
        {
            if (*cursor == 'E')
            {
                ++cursor;
                return true;
            }
        }
        else
        {
            return true;
        }
    }
}

const char* Builtin(char code)
{
    switch (code)
    {
    case 'v':
        return "void";
    case 'b':
        return "bool";
    case 'c':
        return "char";
    case 'a':
        return "signed char";
    case 'h':
        return "unsigned char";
    case 's':
        return "short";
    case 't':
        return "unsigned short";
    case 'i':
        return "int";
    case 'j':
        return "unsigned int";
    case 'l':
        return "long";
    case 'm':
        return "unsigned long";
    case 'x':
        return "long long";
    case 'y':
        return "unsigned long long";
    case 'f':
        return "float";
    case 'd':
        return "double";
    default:
        return nullptr;
    }
}

bool Type(const char*& cursor, Writer& writer, int depth)
{
    if (depth > 8)
    {
        return false;
    }
    if (*cursor == 'P')
    {
        ++cursor;
        if (!Type(cursor, writer, depth + 1))
        {
            return false;
        }
        writer.Append("*");
        return true;
    }
    if (*cursor == 'K')
    {
        ++cursor;
        writer.Append("const ");
        return Type(cursor, writer, depth + 1);
    }
    if (const char* name = Builtin(*cursor))
    {
        ++cursor;
        writer.Append(name);
        return true;
    }
    return ClassName(cursor, writer);
}

} // namespace

void DemangleTypeName(const char* mangled, char* out, size_t capacity)
{
    if (capacity == 0)
    {
        return;
    }
    Writer writer{out, capacity};
    out[0] = '\0';
    const char* cursor = mangled;
    if (Type(cursor, writer, 0) && *cursor == '\0' && writer.fits)
    {
        return;
    }
    writer.size = 0;
    out[0] = '\0';
    const size_t length = strlen(mangled);
    writer.Append(mangled, length < capacity ? length : capacity - 1);
}

} // namespace FeatherOS::Eh
