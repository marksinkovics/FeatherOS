#include "face.h"

namespace FeatherOS::Text
{

Face::Face(const FontView* view, LanguageId language) : m_view(view), m_language(language) {}

bool Face::Valid() const
{
    return m_view != nullptr && m_view->Valid();
}

const FontView& Face::View() const
{
    return *m_view;
}

LanguageId Face::Language() const
{
    return m_language;
}

bool Face::Locate(char32_t code_point, uint32_t* record) const
{
    return Valid() && m_view->Locate(code_point, record);
}

FontSet::FontSet(const FontView& primary)
{
    Add(Face(&primary));
}

bool FontSet::Add(const Face& face)
{
    if (!face.Valid() || m_count == MaximumFaces)
    {
        return false;
    }
    m_faces[m_count++] = face;
    return true;
}

size_t FontSet::Count() const
{
    return m_count;
}

const Face& FontSet::At(size_t index) const
{
    return m_faces[index < m_count ? index : 0];
}

const Face& FontSet::Primary() const
{
    return m_faces[0];
}

bool FontSet::Monospace() const
{
    return m_count != 0 && m_faces[0].View().Monospace();
}

int32_t FontSet::LineHeight() const
{
    return m_count != 0 ? m_faces[0].View().LineHeight() : 0;
}

int32_t FontSet::Ascent() const
{
    return m_count != 0 ? m_faces[0].View().Ascent() : 0;
}

size_t FontSet::Order(LanguageId language, uint8_t out[MaximumFaces]) const
{
    size_t used = 0;
    if (m_count == 0)
    {
        return 0;
    }
    out[used++] = 0;
    if (language != 0)
    {
        for (size_t index = 1; index < m_count; ++index)
        {
            if (m_faces[index].Language() == language)
            {
                out[used++] = static_cast<uint8_t>(index);
            }
        }
    }
    for (size_t index = 1; index < m_count; ++index)
    {
        if (language == 0 || m_faces[index].Language() != language)
        {
            out[used++] = static_cast<uint8_t>(index);
        }
    }
    return used;
}

} // namespace FeatherOS::Text
