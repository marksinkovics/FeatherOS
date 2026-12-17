#ifndef FEATHEROS_USER_UI_DIALOG_H
#define FEATHEROS_USER_UI_DIALOG_H

#include "animation.h"
#include "controls/button.h"
#include "controls/label.h"
#include "controls/simple.h"
#include "widget.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Window;

// An alert's look: a glyph in the tone of the matching Badge, at the left of the title and body.
// None draws no glyph.
enum class AlertType : uint8_t
{
    None,
    Ok,
    Warning,
    Error,
    Info,
};

struct DialogButton
{
    std::string text;
    ButtonKind kind = ButtonKind::Default;
    // Runs once the dialog is gone; may show another dialog.
    std::function<void()> action;
};

// A widget between a dialog's title and its buttons, and the box it wants: `size` is the whole
// box, not the widget, and the box is higher when the widget measures more. The window's size
// less the margins bounds both. `focus` (inside `widget`) takes the focus when
// the dialog opens, else the default button does.
class DialogBox;

struct DialogContent
{
    std::unique_ptr<Widget> widget;
    Size size{0, 0};
    Widget* focus = nullptr;
    // Asked with a button's index before the dialog closes; false keeps it open and runs no
    // action.
    std::function<bool(size_t)> allowed;
    // Called once the box is in the window, with it.
    std::function<void(DialogBox&)> opened;
};

// The scrim under a dialog (design 1.6): `#05080E` at 115 of 255 over the whole window. It is
// there at once, whatever the dialog's motion.
class DialogScrim final : public Widget
{
public:
    DialogScrim();

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;
};

// A dialog or an alert (design 1.6): a layer as large as the window whose box is centred, 380
// wide or the window's width less 32, `raised` with a 1 px `line` border (`ContrastBorderWidth`
// in a high-contrast theme), radius 10, the `Dialog` shadow, padding 16, gap 10; the title in the
// heading face, the body in `muted`, the buttons below at the right with a gap of 6, wrapping to
// rows when they do not fit. Children are the title, the body and the buttons in Tab order.
//
// A dialog is a layer that takes every pointer event and traps the focus. Escape calls the
// handler given to SetOnCancel (an alert has none, so it ignores Escape). It opens over
// OpenMs, the box fading in while it rises RisePixels; with reduce motion it is whole at once.
// Closing is at once.
class DialogBox final : public Widget
{
public:
    static constexpr int32_t Width = 380;
    static constexpr int32_t EdgeMargin = 16;
    static constexpr int32_t Padding = 16;
    static constexpr int32_t Gap = 10;
    static constexpr int32_t ActionsExtra = 4;
    static constexpr int32_t ButtonGap = 6;
    static constexpr uint32_t OpenMs = 120;
    static constexpr int32_t RisePixels = 6;
    static constexpr int32_t IconSize = 20;

    // `buttons` is never empty (an empty list becomes an "OK"); an alert's first button is
    // primary whatever its kind. `activated` is called with the button's index.
    DialogBox(std::string_view title, std::string_view body, std::vector<DialogButton> buttons,
              bool alert, const std::function<void(size_t)>& activated,
              AlertType type = AlertType::None, std::unique_ptr<Widget> content = {},
              Size content_box = {0, 0});

    const std::string& Title() const;
    size_t ButtonCount() const;
    PushButton& ButtonAt(size_t index) const;
    // What the button runs after the dialog closes; empty for none.
    std::function<void()> ActionOf(size_t index) const;
    // False when the content's guard refuses the button.
    bool Allowed(size_t index) const;
    void SetGuard(std::function<bool(size_t)> allowed);
    // The button that takes the focus when the dialog opens: the first primary one, else the
    // first.
    PushButton& DefaultButton() const;
    bool IsAlert() const;
    AlertType Type() const;
    // The glyph of a typed alert, null for none.
    GlyphView* Icon() const;
    void SetOnCancel(std::function<void()> callback);

    // The box in the layer's coordinates, as of the last layout.
    Rectangle Box() const;
    // Starts the opening motion at the next frame; none under reduce motion.
    void Open();

    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;
    bool OnKey(const KeyEvent& event) override;
    bool OnAnimate(uint64_t now_ms) override;
    bool LayerTransition(uint64_t now_ms, uint8_t* opacity, Point* offset) const override;

private:
    enum class Motion : uint8_t
    {
        Whole,
        Waiting,
        Running,
    };

    UI::Label* m_title;
    UI::Label* m_body;
    GlyphView* m_icon;
    std::vector<PushButton*> m_buttons;
    std::vector<std::function<void()>> m_actions;
    std::function<bool(size_t)> m_guard;
    Widget* m_content;
    Size m_content_box;
    bool m_alert;
    AlertType m_type;
    std::function<void()> m_on_cancel;
    Rectangle m_box;
    Motion m_motion;
    Animation m_animation;
};

// What a window keeps of its dialogs (design 1.8.2): one is open at a time and the rest wait, in
// order, behind it. A dialog's scrim and box are two layers of the window; the box traps the
// focus, which goes back to what had it when the first of a run of dialogs opened.
//
// A button closes its dialog and then runs its action. The next dialog opens from a timer
// 0 ms after, once the window has put the focus back.
class DialogQueue
{
public:
    explicit DialogQueue(Window& window);
    DialogQueue(const DialogQueue&) = delete;
    DialogQueue& operator=(const DialogQueue&) = delete;

    void Show(std::string title, std::string body, std::vector<DialogButton> buttons, bool alert,
              std::function<void()> on_cancel, AlertType type = AlertType::None);
    void ShowContent(std::string title, DialogContent content, std::vector<DialogButton> buttons,
                     std::function<void()> on_cancel);
    bool Open() const;
    size_t Waiting() const;
    void SetScrim(bool shown);
    // The open dialog's box, null with none.
    DialogBox* Current() const;

private:
    struct Request
    {
        std::string title;
        std::string body;
        std::vector<DialogButton> buttons;
        bool alert;
        std::function<void()> on_cancel;
        AlertType type;
        DialogContent content;
    };

    void Enqueue(Request request);
    void OpenNow(Request request);
    void Chosen(size_t index);
    void Finish(const std::function<void()>& action);
    void OpenNext();

    Window& m_window;
    DialogBox* m_box;
    DialogScrim* m_scrim;
    std::deque<Request> m_waiting;
    bool m_closing;
    bool m_timer;
    bool m_scrimmed = true;
};

} // namespace FeatherOS::UI

#endif
