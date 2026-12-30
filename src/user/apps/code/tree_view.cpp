#include "tree_view.h"

#include "user/ui/art.h"
#include "user/ui/fonts.h"
#include "user/ui/window.h"

#include <algorithm>

namespace FeatherOS::CodeApp
{

namespace
{

namespace U = FeatherOS::UI;

constexpr uint16_t KeyKeypadEnter = 96;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint32_t HiddenAlpha = 150;

Graphics::Color SwatchColor(const U::Theme& theme, FileKind kind)
{
    switch (kind)
    {
    case FileKind::Source:
        return theme.info;
    case FileKind::Header:
        return theme.ok;
    case FileKind::Build:
        return theme.warn;
    case FileKind::Doc:
        return theme.muted;
    case FileKind::Folder:
    case FileKind::Other:
        break;
    }
    return theme.line;
}

} // namespace

TreeRowView::TreeRowView(TreeView& owner, size_t index, const TreeRow& data)
    : m_owner(owner), m_index(index), m_data(data)
{
    SetRole(U::Role::ListItem);
    SetLabel(data.name);
}

void TreeRowView::SetOpen(bool open)
{
    if (m_open != open)
    {
        m_open = open;
        Invalidate();
    }
}

void TreeRowView::SetCursor(bool cursor)
{
    if (m_cursor != cursor)
    {
        m_cursor = cursor;
        Invalidate();
    }
}

U::Rectangle TreeRowView::ChevronRectangle() const
{
    const int32_t size = Px(ChevronSize);
    return {Px(PaddingX) + static_cast<int32_t>(m_data.depth) * Px(Indent),
            (Bounds().height - size) / 2, size, size};
}

U::Size TreeRowView::Measure(int32_t available_width)
{
    const Text::Style style = TextStyle(U::TypeRole::Body);
    const int32_t height = std::max(Px(Height), U::FontSetOf(style).LineHeight() + Px(8));
    const int32_t width = ChevronRectangle().x + Px(ChevronSize) + Px(16) +
                          m_cache.Width(m_data.name, style) + Px(PaddingX);
    return {available_width == U::Unbounded ? width : std::min(width, available_width), height};
}

void TreeRowView::Paint(Graphics::Canvas& canvas, const U::PaintContext& context)
{
    const U::Theme& theme = context.theme;
    const U::Rectangle bounds = Bounds();
    if (m_open)
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.raised);
        canvas.FillRectangle({0, 0, Px(BarWidth), bounds.height}, theme.accent);
    }
    else if (m_cursor && GetRoot() != nullptr && m_owner.Focused())
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.accent_soft);
    }
    else if (Hovered())
    {
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.raised);
    }
    const U::Rectangle chevron = ChevronRectangle();
    if (m_data.folder)
    {
        U::DrawGlyph(canvas, m_data.expanded ? U::GlyphId::Chevdown : U::GlyphId::Forward, chevron,
                     theme.muted);
    }
    const int32_t swatch = Px(SwatchSize);
    const int32_t x = chevron.x + chevron.width + Px(6);
    Graphics::Color color = SwatchColor(theme, m_data.kind);
    Graphics::Color text = theme.text;
    if (m_data.hidden)
    {
        color = Graphics::WithAlpha(color, HiddenAlpha);
        text = theme.muted;
    }
    if (m_data.folder)
    {
        canvas.StrokeRoundedRectangle({x, (bounds.height - swatch) / 2, swatch, swatch}, Px(2),
                                      std::max(1, Px(1)), theme.muted);
    }
    else
    {
        canvas.FillRoundedRectangle({x, (bounds.height - swatch) / 2, swatch, swatch}, Px(2),
                                    color);
    }
    const Text::Style style = TextStyle(U::TypeRole::Body);
    const int32_t left = x + swatch + Px(8);
    const int32_t width = std::max(0, bounds.width - left - Px(PaddingX));
    const int32_t line = U::FontSetOf(style).LineHeight();
    canvas.DrawLayout(m_cache.Line(m_data.name, style, width),
                      {left, (bounds.height - line) / 2, width, line}, text);
}

bool TreeRowView::StateAffectsPaint() const
{
    return true;
}

bool TreeRowView::OnPointer(const U::PointerEvent& event)
{
    if (event.kind != U::PointerKind::Press || event.button != U::Button::Left)
    {
        return false;
    }
    const U::Rectangle chevron = ChevronRectangle();
    const bool on_chevron = m_data.folder && event.position.x >= chevron.x - Px(4) &&
                            event.position.x < chevron.x + chevron.width + Px(4);
    m_owner.RowPressed(m_index, event.click_count, on_chevron);
    return true;
}

bool TreeRowView::Describe(uint32_t sub, U::SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->states |= (m_open ? U::Mask(U::State::Selected) : 0) |
                    (m_data.folder && m_data.expanded ? U::Mask(U::State::Expanded) : 0);
    node->actions |= AllowedActions(U::Mask(U::Action::Press));
    return true;
}

bool TreeRowView::Perform(uint32_t sub, U::Action action, int32_t value, std::string_view text)
{
    if (sub == 0 && action == U::Action::Press)
    {
        m_owner.RowPressed(m_index, 2, false);
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

TreeView::TreeView(U::Window& window, FileTree& tree)
    : Box(Direction::Column), m_window(window), m_tree(tree)
{
    SetRole(U::Role::List);
    SetLabel("Files");
}

void TreeView::SetOnOpenFile(std::function<void(const std::string&)> callback)
{
    m_on_open = std::move(callback);
}

void TreeView::SetOnSelect(std::function<void(const std::string&)> callback)
{
    m_on_select = std::move(callback);
}

void TreeView::Rebuild()
{
    while (ChildCount() > 0)
    {
        Remove(*ChildAt(0));
    }
    const std::vector<TreeRow>& rows = m_tree.Rows();
    const size_t kept = m_cursor_path.empty() ? FileTree::None : m_tree.IndexOf(m_cursor_path);
    m_cursor = kept != FileTree::None ? kept : (rows.empty() ? FileTree::None : 0);
    if (m_cursor != FileTree::None && kept == FileTree::None)
    {
        m_cursor_path = rows[m_cursor].path;
    }
    for (size_t index = 0; index < rows.size(); ++index)
    {
        auto row = std::make_unique<TreeRowView>(*this, index, rows[index]);
        row->SetOpen(!m_open_path.empty() && rows[index].path == m_open_path);
        row->SetCursor(index == m_cursor);
        Add(std::move(row));
    }
    InvalidateLayout();
}

void TreeView::SetOpenPath(const std::string& path)
{
    m_open_path = path;
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        static_cast<TreeRowView*>(ChildAt(index))
            ->SetOpen(!path.empty() && m_tree.Rows()[index].path == path);
    }
    const size_t row = path.empty() ? FileTree::None : m_tree.IndexOf(path);
    if (row != FileTree::None)
    {
        m_following = true;
        SetCursor(row);
        m_following = false;
    }
}

size_t TreeView::Cursor() const
{
    return m_cursor;
}

void TreeView::MarkCursor()
{
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        static_cast<TreeRowView*>(ChildAt(index))->SetCursor(index == m_cursor);
    }
}

void TreeView::SetCursor(size_t row)
{
    if (row >= m_tree.Rows().size())
    {
        return;
    }
    m_cursor = row;
    m_cursor_path = m_tree.Rows()[row].path;
    MarkCursor();
    if (row < ChildCount())
    {
        const U::Rectangle bounds = ChildAt(row)->Bounds();
        ChildAt(row)->Reveal({0, 0, bounds.width, bounds.height});
    }
    if (m_on_select && !m_following)
    {
        const std::function<void(const std::string&)> callback = m_on_select;
        callback(m_cursor_path);
    }
}

void TreeView::ActivateRow(size_t row)
{
    if (row >= m_tree.Rows().size())
    {
        return;
    }
    const TreeRow data = m_tree.Rows()[row];
    SetCursor(row);
    if (data.folder)
    {
        m_tree.Toggle(row);
        Rebuild();
    }
    else if (m_on_open)
    {
        const std::function<void(const std::string&)> callback = m_on_open;
        callback(data.path);
    }
}

void TreeView::RowPressed(size_t row, uint8_t clicks, bool on_chevron)
{
    if (row >= m_tree.Rows().size())
    {
        return;
    }
    m_window.SetFocus(this);
    const bool folder = m_tree.Rows()[row].folder;
    if (folder && (on_chevron || clicks >= 2))
    {
        ActivateRow(row);
    }
    else if (folder)
    {
        SetCursor(row);
    }
    else
    {
        ActivateRow(row);
    }
}

bool TreeView::Focusable() const
{
    return true;
}

bool TreeView::StateAffectsPaint() const
{
    return false;
}

void TreeView::OnFocus(bool)
{
    MarkCursor();
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        ChildAt(index)->Invalidate();
    }
}

bool TreeView::OnKey(const U::KeyEvent& event)
{
    if (event.action == U::KeyAction::Release)
    {
        return false;
    }
    const uint8_t blockers =
        U::Mask(U::Modifier::Control) | U::Mask(U::Modifier::Alt) | U::Mask(U::Modifier::Super);
    if ((event.modifiers & blockers) != 0)
    {
        return false;
    }
    const std::vector<TreeRow>& rows = m_tree.Rows();
    if (rows.empty())
    {
        return false;
    }
    const size_t last = rows.size() - 1;
    const size_t at = m_cursor == FileTree::None ? 0 : m_cursor;
    switch (event.code)
    {
    case KeyUp:
        SetCursor(at > 0 ? at - 1 : 0);
        return true;
    case KeyDown:
        SetCursor(std::min(at + 1, last));
        return true;
    case KeyHome:
        SetCursor(0);
        return true;
    case KeyEnd:
        SetCursor(last);
        return true;
    case KeyLeft:
        if (rows[at].expanded)
        {
            m_tree.Collapse(at);
            Rebuild();
        }
        else if (const size_t parent = m_tree.ParentOf(at); parent != FileTree::None)
        {
            SetCursor(parent);
        }
        return true;
    case KeyRight:
        if (rows[at].folder && !rows[at].expanded)
        {
            m_tree.Expand(at);
            Rebuild();
        }
        else if (rows[at].expanded && at + 1 < rows.size() &&
                 rows[at + 1].depth == rows[at].depth + 1)
        {
            SetCursor(at + 1);
        }
        return true;
    case U::KeyEnter:
    case KeyKeypadEnter:
        ActivateRow(at);
        return true;
    default:
        return false;
    }
}

} // namespace FeatherOS::CodeApp
