#include "foreign.h"

#include "segment.h"

namespace FeatherOS::Text
{

Foreign::Foreign(std::string_view bytes, size_t cap)
{
    size_t size = bytes.size();
    if (size > cap)
    {
        size = ClusterStart(bytes, cap);
    }
    m_bytes = std::string(bytes.substr(0, size));
}

std::string_view Foreign::Bytes() const
{
    return m_bytes;
}

size_t Foreign::Size() const
{
    return m_bytes.size();
}

bool Foreign::Empty() const
{
    return m_bytes.empty();
}

} // namespace FeatherOS::Text
