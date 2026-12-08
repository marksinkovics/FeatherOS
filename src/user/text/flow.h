#ifndef FEATHEROS_USER_TEXT_FLOW_H
#define FEATHEROS_USER_TEXT_FLOW_H

#include "layout.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Text
{

// A long text as lines, kept as the offset each line starts at: TextArea's index. A query shapes
// the line it asks about and no more. The text stays with the caller, who passes the same string
// again after every edit; it must outlive the flow's use of it.
class Flow : public Lines
{
public:
    // `removed` bytes at `begin` of the old text became `inserted` bytes: TextBuffer::Edit.
    struct Edit
    {
        size_t begin = 0;
        size_t removed = 0;
        size_t inserted = 0;
    };

    // Builds the index again: for new text, a new font set or a new style. Newlines always end
    // lines. `width` is Unbounded or the width lines break at.
    void SetText(const std::string& text, const FontSet& fonts, const Style& style, int32_t width);
    void SetWidth(int32_t width);
    // Points the flow at another string with the same content, as when the owner's text moves from
    // one buffer to another.
    void Attach(const std::string& text);
    // Patches the index after an edit that made `text`. It starts again two lines before the edit
    // and stops at the first new line start that the old index has too once shifted, so a key
    // costs the lines it changes. Sets first_line and last_line (when not null) to the lines that
    // changed and returns whether the line count changed.
    bool Apply(const std::string& text, const Edit& edit, size_t* first_line = nullptr,
               size_t* last_line = nullptr);

    int32_t Width() const;
    // Clusters examined to break lines since the flow was made.
    uint64_t Work() const;
    // The offset each line starts at; the first is 0.
    const std::vector<size_t>& LineStarts() const;

    std::string_view Content() const override;
    size_t LineCount() const override;
    size_t LineBegin(size_t line) const override;
    size_t LineStop(size_t line) const override;
    int32_t LineHeight() const override;
    int32_t SpaceWidth() const override;

protected:
    const Cluster* LineClusters(size_t line, size_t* count) const override;
    const FontSet& Fonts() const override;

private:
    void Build();

    const std::string* m_text = nullptr;
    FontSet m_fonts;
    Style m_style;
    int32_t m_width = Unbounded;
    int32_t m_line_height = 0;
    int32_t m_space = 0;
    std::vector<size_t> m_starts = {0};
    mutable std::vector<Cluster> m_scratch;
    mutable uint64_t m_work = 0;
};

} // namespace FeatherOS::Text

#endif
