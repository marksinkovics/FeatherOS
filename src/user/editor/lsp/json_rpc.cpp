#include "json_rpc.h"

#include <ctype.h>
#include <stdlib.h>

namespace FeatherOS::Editor::Lsp
{

namespace
{

constexpr size_t MaxHeader = 4096;

bool ContentLength(std::string_view header, size_t* length)
{
    size_t start = 0;
    while (start < header.size())
    {
        size_t end = header.find("\r\n", start);
        end = end == std::string_view::npos ? header.size() : end;
        const std::string_view line = header.substr(start, end - start);
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos && colon == 14)
        {
            std::string name(line.substr(0, colon));
            for (char& c : name)
            {
                c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            }
            if (name == "content-length")
            {
                const std::string digits(line.substr(colon + 1));
                char* stop = nullptr;
                const unsigned long long value = strtoull(digits.c_str(), &stop, 10);
                while (*stop == ' ')
                {
                    ++stop;
                }
                if (stop == digits.c_str() || *stop != '\0')
                {
                    return false;
                }
                *length = static_cast<size_t>(value);
                return true;
            }
        }
        start = end + 2;
    }
    return false;
}

} // namespace

std::string Frame(std::string_view body)
{
    std::string out = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    out.append(body);
    return out;
}

void FrameReader::Append(const char* data, size_t size)
{
    if (!m_broken)
    {
        m_buffer.append(data, size);
    }
}

bool FrameReader::Next(std::string* body)
{
    if (m_broken)
    {
        return false;
    }
    const size_t split = m_buffer.find("\r\n\r\n");
    if (split == std::string::npos)
    {
        if (m_buffer.size() > MaxHeader)
        {
            m_broken = true;
        }
        return false;
    }
    size_t length = 0;
    if (!ContentLength(std::string_view(m_buffer).substr(0, split), &length) || length > MaxBody)
    {
        m_broken = true;
        return false;
    }
    const size_t start = split + 4;
    if (m_buffer.size() - start < length)
    {
        return false;
    }
    body->assign(m_buffer, start, length);
    m_buffer.erase(0, start + length);
    return true;
}

bool FrameReader::Broken() const
{
    return m_broken;
}

} // namespace FeatherOS::Editor::Lsp
