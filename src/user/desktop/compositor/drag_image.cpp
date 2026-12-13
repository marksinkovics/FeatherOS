#include "user/desktop/compositor/drag_image.h"

#include "user/graphics/canvas.h"
#include "user/ui/art.h"
#include "user/ui/file_list.h"
#include "user/ui/fonts.h"

#include <vector>

namespace FeatherOS::Desktop
{

using Graphics::Rectangle;

namespace
{

constexpr int32_t Height = 30;
constexpr int32_t Padding = 8;
constexpr int32_t Gap = 6;
constexpr int32_t Icon = 16;
constexpr int32_t Offset = 12;

int32_t Scaled(int32_t value, int32_t scale)
{
    return (value * scale + 500) / 1000;
}

std::string CountText(uint32_t more)
{
    return "+ " + std::to_string(more);
}

int32_t WidthOf(const DragLook& look, const Text::Layout& name)
{
    int32_t width = Scaled(2 * Padding + Icon + Gap, look.scale) + name.Extent().width;
    if (look.more != 0)
    {
        width +=
            Scaled(Gap, look.scale) +
            UI::FontOf(UI::TypeRole::Mono, look.scale).MeasureText(CountText(look.more).c_str());
    }
    return width;
}

} // namespace

DragLook MakeDragLook(std::string_view content, bool files, int32_t scale, const UI::Theme& theme)
{
    DragLook look;
    look.files = files;
    look.scale = scale;
    look.theme = theme;
    std::vector<UI::FileListEntry> entries;
    std::string_view name = content;
    if (files && UI::DecodeFileList(content, &entries))
    {
        name = entries.front().path;
        name.remove_prefix(name.rfind('/') + 1);
        look.more = static_cast<uint32_t>(entries.size() - 1);
    }
    name = name.substr(0, name.find_first_of("\r\n"));
    // Far more bytes than 24 clusters need, so the loop below is what cuts.
    const Text::Foreign foreign(name, 1024);
    const std::string_view bytes = foreign.Bytes();
    const Text::Style style = UI::StyleOf(UI::TypeRole::Body, scale);
    std::vector<Text::Cluster> clusters;
    uint64_t work = 0;
    Text::NextLineStart(bytes, 0, Text::Unbounded, false, UI::FontSetOf(style), style,
                        Text::Policy::Untrusted, &clusters, &work);
    const bool cut = clusters.size() > MaxDragLabelClusters;
    look.label = bytes.substr(0, cut ? clusters[MaxDragLabelClusters].offset : bytes.size());
    if (cut)
    {
        look.label += "\xE2\x80\xA6";
    }
    return look;
}

void DragPainter::Paint(Graphics::Canvas& canvas) const
{
    const DragLook& look = m_look;
    const int32_t scale = look.scale;
    const Rectangle box{0, 0, WidthOf(look, m_name), Scaled(Height, scale)};
    const int32_t radius = Scaled(UI::RadiusMedium, scale);
    const int32_t border = Scaled(1, scale);
    canvas.FillRoundedRectangle(box, radius, look.theme.line);
    canvas.FillRoundedRectangle({border, border, box.width - 2 * border, box.height - 2 * border},
                                radius - border, look.theme.raised);
    const int32_t icon = Scaled(Icon, scale);
    int32_t x = Scaled(Padding, scale);
    UI::DrawGlyph(canvas, look.files ? UI::GlyphId::File : UI::GlyphId::Note,
                  {x, (box.height - icon) / 2, icon, icon}, look.theme.text);
    x += icon + Scaled(Gap, scale);
    const Text::Size extent = m_name.Extent();
    canvas.DrawLayout(m_name, {x, (box.height - extent.height) / 2, extent.width, extent.height},
                      look.theme.text);
    if (look.more != 0)
    {
        x += extent.width + Scaled(Gap, scale);
        const Graphics::Font& mono = UI::FontOf(UI::TypeRole::Mono, scale);
        canvas.DrawText(mono, x, (box.height - mono.LineHeight()) / 2, CountText(look.more).c_str(),
                        look.theme.muted);
    }
}

void DragImage::Set(Scene& scene, NodeId node, const DragLook& look)
{
    m_painter.m_look = look;
    const Text::Style style = UI::StyleOf(UI::TypeRole::Body, look.scale);
    m_painter.m_name.Set(Text::Foreign(look.label), UI::FontSetOf(style), style, {});
    const int32_t width = WidthOf(look, m_painter.m_name);
    const int32_t height = Scaled(Height, look.scale);
    scene.SetPainter(node, &m_painter, width, height);
    scene.SetInput(node, false);
    scene.SetVisible(node, true);
    scene.Damage(node, {0, 0, width, height});
}

void DragImage::Move(Scene& scene, NodeId node, int32_t x, int32_t y) const
{
    const int32_t offset = Scaled(Offset, m_painter.m_look.scale);
    scene.SetPosition(node, x + offset, y + offset);
}

} // namespace FeatherOS::Desktop
