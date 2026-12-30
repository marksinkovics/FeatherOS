#ifndef FEATHEROS_USER_APPS_CODE_TREE_VIEW_H
#define FEATHEROS_USER_APPS_CODE_TREE_VIEW_H

#include "tree.h"
#include "user/ui/layout.h"
#include "user/ui/text_cache.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::UI
{
class Window;
}

namespace FeatherOS::CodeApp
{

class TreeView;

// One visible row of the project tree: an indent, a chevron for a folder, a swatch for the kind of
// file, the name. The open file's row is `raised` with a 3 px `accent` bar on its left edge.
class TreeRowView : public UI::Widget
{
public:
    static constexpr int32_t Height = 24;
    static constexpr int32_t Indent = 14;
    static constexpr int32_t PaddingX = 8;
    static constexpr int32_t ChevronSize = 12;
    static constexpr int32_t SwatchSize = 8;
    static constexpr int32_t BarWidth = 3;

    TreeRowView(TreeView& owner, size_t index, const TreeRow& data);

    void SetOpen(bool open);
    void SetCursor(bool cursor);
    UI::Rectangle ChevronRectangle() const;

    UI::Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const UI::PointerEvent& event) override;
    bool Describe(uint32_t sub, UI::SemanticNode* node) const override;
    bool Perform(uint32_t sub, UI::Action action, int32_t value, std::string_view text) override;

private:
    TreeView& m_owner;
    size_t m_index;
    TreeRow m_data;
    bool m_open = false;
    bool m_cursor = false;
    mutable UI::TextCache m_cache;
};

// The tree's rows in a column, with the keys of a file tree: Up, Down, Home and End move the
// cursor, Left closes a folder or goes to its parent, Right opens a folder or goes to its first
// row, Enter opens a file or toggles a folder. A click opens a file; a double click toggles a
// folder, a click on its chevron too. Rows are made again from the model on Rebuild.
class TreeView : public UI::Box
{
public:
    TreeView(UI::Window& window, FileTree& tree);

    void Rebuild();
    void SetOpenPath(const std::string& path);
    size_t Cursor() const;
    void SetCursor(size_t row);
    void SetOnOpenFile(std::function<void(const std::string&)> callback);
    // The user moved the cursor to a row (not the tree following the active tab).
    void SetOnSelect(std::function<void(const std::string&)> callback);

    void RowPressed(size_t row, uint8_t clicks, bool on_chevron);
    void ActivateRow(size_t row);

    bool Focusable() const override;
    bool StateAffectsPaint() const override;
    bool OnKey(const UI::KeyEvent& event) override;
    void OnFocus(bool focused) override;

private:
    void MarkCursor();

    UI::Window& m_window;
    FileTree& m_tree;
    std::string m_open_path;
    std::string m_cursor_path;
    size_t m_cursor = FileTree::None;
    std::function<void(const std::string&)> m_on_open;
    std::function<void(const std::string&)> m_on_select;
    bool m_following = false;
};

} // namespace FeatherOS::CodeApp

#endif
