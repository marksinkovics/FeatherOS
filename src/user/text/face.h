#ifndef FEATHEROS_USER_TEXT_FACE_H
#define FEATHEROS_USER_TEXT_FACE_H

#include "font_data.h"
#include "style.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Text
{

// One font file as the shaper sees it: its glyphs, and the language whose forms it draws. Borrows
// the view, which must outlive every FontSet that holds the face.
class Face
{
public:
    Face() = default;
    explicit Face(const FontView* view, LanguageId language = 0);

    bool Valid() const;
    const FontView& View() const;
    LanguageId Language() const;
    // The record for the code point; false when the face lacks it.
    bool Locate(char32_t code_point, uint32_t* record) const;

private:
    const FontView* m_view = nullptr;
    LanguageId m_language = 0;
};

// The style's own font first, then up to three fallbacks, in the order the language gives.
class FontSet
{
public:
    static constexpr size_t MaximumFaces = 4;

    FontSet() = default;
    explicit FontSet(const FontView& primary);

    // False when the set is full or the face is not valid.
    bool Add(const Face& face);
    size_t Count() const;
    const Face& At(size_t index) const;
    const Face& Primary() const;
    bool Monospace() const;
    int32_t LineHeight() const;
    int32_t Ascent() const;

    // Fills `out` with face indexes: the first face always, then those whose language is
    // `language`, then the rest in order. Returns how many.
    size_t Order(LanguageId language, uint8_t out[MaximumFaces]) const;

private:
    Face m_faces[MaximumFaces];
    size_t m_count = 0;
};

} // namespace FeatherOS::Text

#endif
