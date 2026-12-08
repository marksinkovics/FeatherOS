#ifndef FEATHEROS_USER_DESKTOP_SHELL_QUILL_VIEW_H
#define FEATHEROS_USER_DESKTOP_SHELL_QUILL_VIEW_H

#include "user/desktop/shell/quill_state.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/geometry.h"
#include "user/ui/window.h"

#include <stdint.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

constexpr int32_t QuillMaxWidth = 700;
constexpr int32_t QuillMaxHeight = 418;
constexpr int32_t QuillInputHeight = 52;
constexpr int32_t QuillChipsHeight = 32;
constexpr int32_t QuillFooterHeight = 36;
constexpr int32_t QuillRowHeight = 36;
constexpr int32_t QuillDetailWidth = 220;
constexpr int32_t QuillDetailMinimumBox = 640;
constexpr uint32_t QuillScrim = 0x3805080EU;

// Design 1.8: the modal layer of Quill, the field, the list and its detail. The layer is the
// box and its shadow, so a key damages that much; the compositor ends it on a press outside.
class QuillPanel final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<void(UI::Window* window)> close;
        // After the panel closed: the row and whether Shift+Enter chose it.
        std::function<void(const Item& item, bool alternate)> run;
        std::function<void()> closed;
        std::function<void(const std::string& line)> say;
    };

    explicit QuillPanel(Hooks hooks);
    ~QuillPanel();
    QuillPanel(const QuillPanel&) = delete;
    QuillPanel& operator=(const QuillPanel&) = delete;

    // The box inside an output, and where its top is: device pixels at `scale`.
    static UI::Size BoxSize(UI::Size output, int32_t scale = 1000);
    static int32_t TopFor(int32_t output_height, int32_t scale = 1000);
    static UI::Insets ShadowInset(int32_t scale = 1000);

    // Before Open.
    void SetScale(int32_t scale);

    bool Open(Pools pools, std::string_view text, UI::Size output);
    void Close();
    bool IsOpen() const;
    // Windows or apps changed under an open Quill: the same text, the same row if it is there.
    void Refresh(Pools pools);

    const QuillState& State() const;
    UI::Window* Surface() const;
    const Wire::SetLayer& Placement() const;
    UI::Size BufferSize() const;

private:
    class Box;
    class Field;
    class Row;

    void Build();
    void Retext();
    void Fill();
    void ShowSelection(bool reveal);
    void FillDetail();
    void FillFooter();
    void Choose(bool alternate);
    void Complete();
    void Escape();
    void Select(size_t flat);
    void Ended();
    void Say(const std::string& line) const;

    Hooks m_hooks;
    int32_t m_scale = 1000;
    UI::Window* m_window = nullptr;
    Wire::SetLayer m_placement = {};
    UI::Size m_size{0, 0};
    UI::Size m_box{0, 0};
    QuillState m_state;
    Box* m_frame = nullptr;
    Field* m_field = nullptr;
    UI::Widget* m_chips = nullptr;
    UI::Widget* m_scroll = nullptr;
    UI::Widget* m_list = nullptr;
    UI::Widget* m_detail = nullptr;
    UI::Widget* m_footer = nullptr;
    std::vector<Row*> m_rows;
};

} // namespace FeatherOS::Desktop::Shell

#endif
