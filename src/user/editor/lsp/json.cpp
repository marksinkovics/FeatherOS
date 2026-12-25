#include "json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

namespace FeatherOS::Editor::Lsp
{

namespace
{

constexpr int MaxDepth = 64;

void AppendUtf8(std::string* out, uint32_t code)
{
    if (code < 0x80)
    {
        out->push_back(static_cast<char>(code));
    }
    else if (code < 0x800)
    {
        out->push_back(static_cast<char>(0xC0 | (code >> 6)));
        out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
    else if (code < 0x10000)
    {
        out->push_back(static_cast<char>(0xE0 | (code >> 12)));
        out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
    else
    {
        out->push_back(static_cast<char>(0xF0 | (code >> 18)));
        out->push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

void DumpString(const std::string& text, std::string* out)
{
    out->push_back('"');
    for (const char raw : text)
    {
        const unsigned char c = static_cast<unsigned char>(raw);
        switch (c)
        {
        case '"':
            *out += "\\\"";
            break;
        case '\\':
            *out += "\\\\";
            break;
        case '\n':
            *out += "\\n";
            break;
        case '\r':
            *out += "\\r";
            break;
        case '\t':
            *out += "\\t";
            break;
        default:
            if (c < 0x20)
            {
                char escape[8];
                snprintf(escape, sizeof(escape), "\\u%04x", c);
                *out += escape;
            }
            else
            {
                out->push_back(raw);
            }
        }
    }
    out->push_back('"');
}

class Reader
{
public:
    explicit Reader(std::string_view text) : m_text(text) {}

    bool Value(Json* out, int depth)
    {
        if (depth > MaxDepth)
        {
            return false;
        }
        Blanks();
        if (m_at >= m_text.size())
        {
            return false;
        }
        const char c = m_text[m_at];
        if (c == '{')
        {
            return Object(out, depth);
        }
        if (c == '[')
        {
            return Array(out, depth);
        }
        if (c == '"')
        {
            std::string text;
            if (!String(&text))
            {
                return false;
            }
            *out = Json(std::move(text));
            return true;
        }
        if (Word("true"))
        {
            *out = Json(true);
            return true;
        }
        if (Word("false"))
        {
            *out = Json(false);
            return true;
        }
        if (Word("null"))
        {
            *out = Json();
            return true;
        }
        return Number(out);
    }

    bool AtEnd()
    {
        Blanks();
        return m_at == m_text.size();
    }

private:
    void Blanks()
    {
        while (m_at < m_text.size() && (m_text[m_at] == ' ' || m_text[m_at] == '\n' ||
                                        m_text[m_at] == '\r' || m_text[m_at] == '\t'))
        {
            ++m_at;
        }
    }

    bool Word(std::string_view word)
    {
        if (m_text.compare(m_at, word.size(), word) != 0)
        {
            return false;
        }
        m_at += word.size();
        return true;
    }

    bool Number(Json* out)
    {
        const size_t start = m_at;
        while (m_at < m_text.size() &&
               (m_text[m_at] == '-' || m_text[m_at] == '+' || m_text[m_at] == '.' ||
                m_text[m_at] == 'e' || m_text[m_at] == 'E' ||
                (m_text[m_at] >= '0' && m_text[m_at] <= '9')))
        {
            ++m_at;
        }
        if (m_at == start)
        {
            return false;
        }
        const std::string digits(m_text.substr(start, m_at - start));
        char* end = nullptr;
        const double value = strtod(digits.c_str(), &end);
        if (end != digits.c_str() + digits.size())
        {
            return false;
        }
        *out = Json(value);
        return true;
    }

    bool Hex4(uint32_t* out)
    {
        if (m_at + 4 > m_text.size())
        {
            return false;
        }
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = m_text[m_at++];
            value <<= 4;
            if (c >= '0' && c <= '9')
            {
                value |= static_cast<uint32_t>(c - '0');
            }
            else if (c >= 'a' && c <= 'f')
            {
                value |= static_cast<uint32_t>(c - 'a' + 10);
            }
            else if (c >= 'A' && c <= 'F')
            {
                value |= static_cast<uint32_t>(c - 'A' + 10);
            }
            else
            {
                return false;
            }
        }
        *out = value;
        return true;
    }

    bool String(std::string* out)
    {
        ++m_at;
        while (m_at < m_text.size())
        {
            const char c = m_text[m_at++];
            if (c == '"')
            {
                return true;
            }
            if (c != '\\')
            {
                out->push_back(c);
                continue;
            }
            if (m_at >= m_text.size())
            {
                return false;
            }
            const char escape = m_text[m_at++];
            switch (escape)
            {
            case '"':
            case '\\':
            case '/':
                out->push_back(escape);
                break;
            case 'b':
                out->push_back('\b');
                break;
            case 'f':
                out->push_back('\f');
                break;
            case 'n':
                out->push_back('\n');
                break;
            case 'r':
                out->push_back('\r');
                break;
            case 't':
                out->push_back('\t');
                break;
            case 'u':
            {
                uint32_t code = 0;
                if (!Hex4(&code))
                {
                    return false;
                }
                if (code >= 0xD800 && code < 0xDC00 && m_at + 1 < m_text.size() &&
                    m_text[m_at] == '\\' && m_text[m_at + 1] == 'u')
                {
                    m_at += 2;
                    uint32_t low = 0;
                    if (!Hex4(&low) || low < 0xDC00 || low > 0xDFFF)
                    {
                        return false;
                    }
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                AppendUtf8(out, code);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool Array(Json* out, int depth)
    {
        ++m_at;
        *out = Json::Array();
        Blanks();
        if (m_at < m_text.size() && m_text[m_at] == ']')
        {
            ++m_at;
            return true;
        }
        for (;;)
        {
            Json item;
            if (!Value(&item, depth + 1))
            {
                return false;
            }
            out->Push(std::move(item));
            Blanks();
            if (m_at >= m_text.size())
            {
                return false;
            }
            const char c = m_text[m_at++];
            if (c == ']')
            {
                return true;
            }
            if (c != ',')
            {
                return false;
            }
        }
    }

    bool Object(Json* out, int depth)
    {
        ++m_at;
        *out = Json::Object();
        Blanks();
        if (m_at < m_text.size() && m_text[m_at] == '}')
        {
            ++m_at;
            return true;
        }
        for (;;)
        {
            Blanks();
            std::string key;
            if (m_at >= m_text.size() || m_text[m_at] != '"' || !String(&key))
            {
                return false;
            }
            Blanks();
            if (m_at >= m_text.size() || m_text[m_at] != ':')
            {
                return false;
            }
            ++m_at;
            Json value;
            if (!Value(&value, depth + 1))
            {
                return false;
            }
            out->Set(std::move(key), std::move(value));
            Blanks();
            if (m_at >= m_text.size())
            {
                return false;
            }
            const char c = m_text[m_at++];
            if (c == '}')
            {
                return true;
            }
            if (c != ',')
            {
                return false;
            }
        }
    }

    std::string_view m_text;
    size_t m_at = 0;
};

void DumpValue(const Json& value, std::string* out)
{
    switch (value.GetType())
    {
    case Json::Type::Null:
        *out += "null";
        break;
    case Json::Type::Bool:
        *out += value.AsBool() ? "true" : "false";
        break;
    case Json::Type::Number:
    {
        const double number = value.AsNumber();
        char text[40];
        if (number == floor(number) && fabs(number) < 9e15)
        {
            snprintf(text, sizeof(text), "%lld", static_cast<long long>(number));
        }
        else
        {
            snprintf(text, sizeof(text), "%.17g", number);
        }
        *out += text;
        break;
    }
    case Json::Type::String:
        DumpString(value.AsString(), out);
        break;
    case Json::Type::Array:
    {
        out->push_back('[');
        bool first = true;
        for (const Json& item : value.Items())
        {
            if (!first)
            {
                out->push_back(',');
            }
            first = false;
            DumpValue(item, out);
        }
        out->push_back(']');
        break;
    }
    case Json::Type::Object:
    {
        out->push_back('{');
        bool first = true;
        for (const auto& member : value.Members())
        {
            if (!first)
            {
                out->push_back(',');
            }
            first = false;
            DumpString(member.first, out);
            out->push_back(':');
            DumpValue(member.second, out);
        }
        out->push_back('}');
        break;
    }
    }
}

} // namespace

Json::Json(bool value) : m_type(Type::Bool), m_bool(value) {}
Json::Json(int value) : m_type(Type::Number), m_number(value) {}
Json::Json(int64_t value) : m_type(Type::Number), m_number(static_cast<double>(value)) {}
Json::Json(size_t value) : m_type(Type::Number), m_number(static_cast<double>(value)) {}
Json::Json(double value) : m_type(Type::Number), m_number(value) {}
Json::Json(const char* value) : m_type(Type::String), m_string(value) {}
Json::Json(std::string value) : m_type(Type::String), m_string(std::move(value)) {}

Json Json::Array()
{
    Json json;
    json.m_type = Type::Array;
    return json;
}

Json Json::Object()
{
    Json json;
    json.m_type = Type::Object;
    return json;
}

Json::Type Json::GetType() const
{
    return m_type;
}

bool Json::IsNull() const
{
    return m_type == Type::Null;
}

bool Json::IsNumber() const
{
    return m_type == Type::Number;
}

bool Json::IsString() const
{
    return m_type == Type::String;
}

bool Json::IsArray() const
{
    return m_type == Type::Array;
}

bool Json::IsObject() const
{
    return m_type == Type::Object;
}

bool Json::AsBool(bool fallback) const
{
    return m_type == Type::Bool ? m_bool : fallback;
}

double Json::AsNumber(double fallback) const
{
    return m_type == Type::Number ? m_number : fallback;
}

int64_t Json::AsInt(int64_t fallback) const
{
    return m_type == Type::Number ? static_cast<int64_t>(m_number) : fallback;
}

const std::string& Json::AsString() const
{
    return m_string;
}

const std::vector<Json>& Json::Items() const
{
    return m_items;
}

const std::vector<std::pair<std::string, Json>>& Json::Members() const
{
    return m_members;
}

const Json* Json::Find(std::string_view key) const
{
    if (m_type != Type::Object)
    {
        return nullptr;
    }
    for (const auto& member : m_members)
    {
        if (member.first == key)
        {
            return &member.second;
        }
    }
    return nullptr;
}

Json& Json::Set(std::string key, Json value)
{
    if (m_type == Type::Null)
    {
        m_type = Type::Object;
    }
    for (auto& member : m_members)
    {
        if (member.first == key)
        {
            member.second = std::move(value);
            return *this;
        }
    }
    m_members.emplace_back(std::move(key), std::move(value));
    return *this;
}

Json& Json::Push(Json value)
{
    if (m_type == Type::Null)
    {
        m_type = Type::Array;
    }
    m_items.push_back(std::move(value));
    return *this;
}

std::string Json::Dump() const
{
    std::string out;
    DumpValue(*this, &out);
    return out;
}

bool Json::Parse(std::string_view text, Json* out)
{
    Reader reader(text);
    Json value;
    if (!reader.Value(&value, 0) || !reader.AtEnd())
    {
        return false;
    }
    *out = std::move(value);
    return true;
}

} // namespace FeatherOS::Editor::Lsp
