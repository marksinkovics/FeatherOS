#ifndef FEATHEROS_USER_UI_WINDOW_H
#define FEATHEROS_USER_UI_WINDOW_H

#include "dialog.h"
#include "event.h"
#include "file_dialog.h"
#include "glyph_ids.h"
#include "host.h"
#include "menu.h"
#include "root.h"
#include "timer.h"
#include "toast.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::UI
{

class PopupSurface;

enum class FocusSource : uint8_t
{
    // Shows the ring when the last input was a key.
    Program,
    Keyboard,
    Pointer,
};

// The character a key types, 0 for none; A2a's KeyToCodePoint.
using KeyTextFunction = char32_t (*)(uint16_t code, uint8_t modifiers);

// A root drawn through a host, with the keyboard focus, timers, shortcuts and animations. It
// asks for a frame when damage, a layout or an animation is pending, one request at a time, and
// draws it when the host says the frame is ready.
//
// Every entry point is safe against handlers that remove widgets, replace the content or call
// Quit: a removed widget gets nothing more and is destroyed once the outermost call returns, and
// after Quit nothing is delivered. The owner destroys the Window after the call that quit it.
class Window : private Root::Observer
{
public:
    // Two presses of a button count as a double click within this time and distance.
    static constexpr uint64_t ClickIntervalMs = 400;
    static constexpr int32_t ClickDistance = 4;
    static constexpr uint8_t MaximumClickCount = 3;

    explicit Window(Host& host);
    ~Window() override;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    Root& GetRoot();
    const Root& GetRoot() const;
    void SetTheme(const Theme& theme);
    void SetReduceMotion(bool reduce);
    bool ReduceMotion() const;
    void SetTextSource(KeyTextFunction source);
    // Called on CloseRequested; without one the window quits.
    void SetCloseHandler(std::function<void()> handler);
    // The host's size changed; everything is drawn again.
    void Resized();

    // Delivers one host event at the host's time `now_ms`: pointer routing, keys, focus, the
    // frame event and the rest.
    void Dispatch(const HostEvent& event, uint64_t now_ms);
    // The host's frame event: runs the animations, lays out and paints the damage, and returns
    // true when a frame was ended. Without damage the host is not asked for a surface; when it has
    // none, the damage stays and the host signals again.
    bool Frame(uint64_t now_ms);
    bool RequestOutstanding() const;

    // Fires the timers due at `now_ms` (see TimerQueue::Run); returns how many.
    size_t Run(uint64_t now_ms);
    // When the next timer is due; false with none. An application also wakes for animations.
    bool NextTimerDeadline(uint64_t* deadline_ms) const;
    bool Animating() const;
    // A timer owned by a widget is cancelled when the widget leaves the tree. The delay counts from
    // the time of the call that is running, or the host's clock outside one.
    uint32_t AddTimer(uint32_t delay_ms, std::function<void()> callback,
                      const Widget* owner = nullptr);
    uint32_t AddRepeating(uint32_t interval_ms, std::function<void()> callback,
                          const Widget* owner = nullptr);
    void CancelTimer(uint32_t id);
    // The time of the call that is running, or the host's clock outside one.
    uint64_t NowMs();

    // A shortcut fires on the press of `code` with exactly `modifiers` (Caps Lock aside) when no
    // widget took the key. Repeats of it are swallowed. An owner's leaving the tree removes it.
    uint32_t AddShortcut(uint16_t code, uint8_t modifiers, std::function<void()> callback,
                         const Widget* owner = nullptr);
    void RemoveShortcut(uint32_t id);

    Widget& AddLayer(std::unique_ptr<Widget> layer, const LayerOptions& options);
    // The layer's focus goes back to what had it when a trapping layer was added, if that can
    // still take it. Null while a pass runs.
    std::unique_ptr<Widget> RemoveLayer(Widget& layer);

    // A reader's listener: every node that changed (design 2.2), by id. None by default, and then
    // the tree builds no event.
    using AccessListener = std::function<void(NodeId, SemanticEvent)>;
    void SetAccessListener(AccessListener listener);

    Widget* Focus() const;
    // False when `widget` cannot take the focus now (hidden, disabled, not focusable, outside the
    // trapping layer); null clears it.
    bool SetFocus(Widget* widget, FocusSource source = FocusSource::Program);
    // Whether the root draws the ring.
    bool FocusRingShown() const;

    // Menus (design 1.8.2) are popup surfaces of the host, one at a time; opening one closes the
    // one before and any tooltip. Keys go to the menu first, whatever has the focus: Up, Down,
    // Home and End move, Enter and Space choose, Escape closes, Left and Right call the model's
    // OnEdge, and every other key is taken. A press on the window while a menu is open closes it
    // and is swallowed, with its release. Choosing a row closes the menu and then runs the row's
    // action. A host that cannot make a popup, and an anchor outside the window, give false.
    //
    // The menu is placed 3 px below `anchor` (a widget of this window), or at `position` in the
    // window's pixels, as a context menu.
    //
    // A row with a child menu opens it beside the row: after SubmenuDelayMs under the pointer, at
    // once on a press, Enter, Space or Right (the last three select its first row). Left and
    // Escape close the deepest child; Left and Right otherwise reach the first menu's OnEdge.
    static constexpr uint32_t SubmenuDelayMs = 200;
    bool OpenMenu(MenuModel model, Widget& anchor);
    bool OpenMenuAt(MenuModel model, Point position);
    void CloseMenu();
    bool MenuOpen() const;
    // Called after an open menu closed, whoever closed it and before a chosen row's action runs;
    // also when another menu replaces it.
    void SetOnMenuClosed(std::function<void()> callback);
    // Called with true when the window gets the keyboard and with false when it loses it, after
    // the focused widget heard of it.
    void SetOnActive(std::function<void(bool)> callback);
    // Each time the window gets the keyboard, beside SetOnActive: what the program, not the view,
    // does then (a program with several windows shows the menus of the active one).
    void SetOnKeyboardGained(std::function<void()> callback);
    // The pointer came onto the window (true) or left it.
    void SetOnPointerCrossing(std::function<void(bool)> callback);
    bool HasKeyboard() const;
    // The compositor ended this layer (a press elsewhere, a view opening): it is unmapped and only
    // to be closed.
    void SetOnLayerDone(std::function<void()> callback);
    // The open menu, for tests; null with none.
    Menu* OpenedMenu() const;
    // The open child menus, outermost first.
    std::vector<Menu*> OpenedSubmenus() const;
    // What a reader sees of the open popups (semantic.h): the menu's anchor, 0 for a menu opened at
    // a point, and the tooltip's view, null with none.
    uint32_t MenuAnchorId() const;
    const Widget* OpenedTooltip() const;

    // A tooltip shows after TooltipView::DelayMs of the pointer resting on a widget with a tip,
    // only while the window has the key focus, and goes at the pointer's leaving the widget, a
    // press, a key press, a lost focus or a menu. It shows once for each visit to the widget. None
    // shows while a menu is open.
    bool TooltipShown() const;
    const Widget* TooltipTarget() const;
    // Starts the tooltip's delay again, for a widget whose tip changed while the pointer rests.
    void RestartTooltip();
    // A layer of the shell has the keyboard only for a moment, if ever, and still shows its tips.
    void SetTooltipsWithoutFocus(bool enabled);
    // Where tips go in relation to their widget: Above (the default), Right or Left.
    void SetTooltipSide(PopupSide side);

    // Dialogs and alerts (design 1.8.2) are layers over the window that take the pointer and trap
    // the keyboard focus. The call returns at once; one dialog is open at a time and the rest wait
    // behind it, in order. The primary button (an alert's first) has the focus; a button closes the
    // dialog and then runs its action. Escape closes a dialog (an alert ignores it) and then runs
    // `on_cancel`; the focus goes back to what had it. Opening one closes a menu.
    // Extensions without the dot. A confined app gets a files drag only of one file of these types.
    void SetDropTypes(const std::vector<std::string>& extensions);
    void ShowDialog(std::string title, std::string body, std::vector<DialogButton> buttons,
                    std::function<void()> on_cancel = {});
    // False for a surface that is little more than the dialog's box, where the scrim would show
    // as a darker rectangle. Counts for the dialogs opened afterwards.
    void SetDialogScrim(bool shown);
    void ShowAlert(std::string title, std::string body, std::vector<DialogButton> buttons,
                   AlertType type = AlertType::None);
    // A dialog with a widget of its own between the title and the buttons (the file dialogs).
    void ShowContentDialog(std::string title, DialogContent content,
                           std::vector<DialogButton> buttons, std::function<void()> on_cancel);
    // Design 1.11: the callback gets the chosen file, null for Cancel. In-window layers, queued
    // with the other dialogs.
    void ShowOpenDialog(const FileDialogOptions& options,
                        std::function<void(std::unique_ptr<Document>)> done);
    void ShowSaveDialog(const FileDialogOptions& options,
                        std::function<void(std::unique_ptr<Document>)> done);
    // The callback gets the chosen folder's path, empty for Cancel.
    void ShowFolderDialog(const FileDialogOptions& options,
                          std::function<void(const std::string&)> done);
    bool DialogOpen() const;
    size_t DialogsWaiting() const;
    // The open dialog, for tests; null with none.
    DialogBox* OpenDialog() const;

    // Toasts are layers in the window's top right corner, at most four, the oldest leaving first;
    // each leaves after 4.5 s or at its close button.
    void ShowToast(GlyphId glyph, const std::string& title, const std::string& body);
    // Those in the window, the ones on their way out included.
    size_t ToastCount() const;
    ToastView* ToastAt(size_t index) const;

    void Quit();
    bool Quitting() const;

private:
    struct Entry
    {
        Widget* widget;
        bool active;
    };

    struct Shortcut
    {
        uint32_t id;
        uint16_t code;
        uint8_t modifiers;
        std::function<void()> callback;
        const Widget* owner;
    };

    struct LayerFocus
    {
        const Widget* layer;
        Widget* returns_to;
        bool trap;
    };

    struct Held
    {
        uint16_t code;
        Widget* target;
    };

    void OnRemoved(Widget& subtree) override;
    void OnPress(const std::vector<Widget*>& chain) override;
    void OnSettle() override;
    void OnAnimate(Widget& widget) override;
    bool OnDragStart(const DragData& data) override;

    void Changed();
    uint64_t Now();
    void DispatchPointer(const HostEvent& event);
    void DispatchDrag(const HostEvent& event);
    void DispatchPopupPointer(const HostEvent& event);
    bool OpenPopupMenu(MenuModel model, const Rectangle& anchor, PopupSide side,
                       uint32_t anchor_id = 0);
    void HandleMenuKey(const KeyEvent& key);
    // Level 0 is the menu, level n the n-th child.
    Menu* MenuLevel(size_t level) const;
    PopupSurface* MenuSurface(size_t level) const;
    size_t MenuLevels() const;
    std::unique_ptr<PopupSurface> MakeMenuPopup(MenuModel model, const Rectangle& anchor,
                                                PopupSide side, const SurfaceHost* parent,
                                                size_t level, bool first_row, Menu** view);
    bool OpenSubmenu(size_t level, size_t row, bool first_row);
    void CloseSubmenus(size_t keep);
    void SubmenuPointerMoved(size_t level);
    void SubmenuTimer(size_t level);
    void CancelSubmenuTimer();
    void FinishMenuChoice(bool from_keyboard);
    void PopupEnded(const SurfaceHost* surface);
    bool PaintPopups(uint64_t now_ms);
    bool PopupsPending() const;
    void SyncPopupTheme();
    Rectangle RootRectangle(const Widget& widget) const;
    void UpdateTooltip();
    void ShowTooltip(Widget* target);
    void DismissTooltip();
    void CancelTooltip();
    void DispatchKey(const KeyEvent& key);
    void DispatchPreedit(const HostEvent& event);
    void DispatchCommit(const HostEvent& event);
    // Tells the host what the focused widget's TextInput says, when it changed.
    void UpdateTextInput();
    void KeyFocusChanged(bool gained);
    uint8_t CountClick(const HostEvent& event);
    void UpdateShape();
    void StepAnimations(uint64_t now_ms);

    const Widget* TrapLayer() const;
    std::vector<Entry> Order() const;
    bool IsEligible(const Widget* widget) const;
    Widget* EligibleAfter(const Widget* anchor, const Widget* skip) const;
    Widget* EligibleFrom(Widget* start) const;
    std::vector<Widget*> KeyChain() const;
    void MoveFocus(bool forward);
    // `reveal` scrolls the new focus into view; a pointer press does not.
    void ApplyFocus(Widget* next, bool reveal = true);
    void RepairFocus();
    void UpdateRing();

    Host& m_host;
    Root m_root;
    bool m_outstanding;
    bool m_in_frame;
    bool m_quit;
    bool m_clocked;
    uint64_t m_clock;
    KeyTextFunction m_text;
    std::function<void()> m_close;

    TimerQueue m_timers;
    std::vector<Shortcut> m_shortcuts;
    uint32_t m_last_shortcut;
    std::vector<Widget*> m_animating;

    Widget* m_focus;
    bool m_active;
    bool m_ring_on;
    bool m_keyboard_input;
    bool m_orphan;
    Widget* m_successor;
    Widget* m_prefer;
    int m_focus_depth;
    std::vector<LayerFocus> m_returns;
    std::vector<Held> m_held;
    bool m_text_input_set = false;
    TextInputInfo m_text_input;

    std::unique_ptr<PopupSurface> m_menu;
    struct Submenu
    {
        std::unique_ptr<PopupSurface> popup;
        Menu* view;
        // The parent's row it belongs to.
        size_t row;
    };
    std::vector<Submenu> m_submenus;
    uint32_t m_submenu_timer = 0;
    std::function<void()> m_on_menu_closed;
    std::function<void(bool)> m_on_active;
    std::function<void()> m_on_keyboard_gained;
    std::function<void(bool)> m_on_crossing;
    std::function<void()> m_on_layer_done;
    Menu* m_menu_view;
    uint32_t m_menu_anchor = 0;
    size_t m_menu_choice;
    size_t m_menu_choice_level = 0;
    // The row of a child menu asked for by the event being dispatched, with its level.
    size_t m_menu_expand = SIZE_MAX;
    size_t m_menu_expand_level = 0;
    uint8_t m_menu_buttons;
    // Buttons whose press closed a menu: they and their release go no further.
    uint8_t m_swallowed;
    std::unique_ptr<PopupSurface> m_tip;
    Widget* m_tip_target;
    uint32_t m_tip_timer;
    bool m_tip_done;
    bool m_tips_without_focus = false;
    PopupSide m_tip_side = PopupSide::Above;

    uint8_t m_buttons;
    // A drag that started here has not ended, and what was last answered to one over this window.
    bool m_dragging = false;
    uint32_t m_drag_answered = 0;
    uint32_t m_drag_answer = 0;
    bool m_click_valid;
    uint64_t m_click_time;
    Point m_click_position;
    Button m_click_button;
    uint8_t m_click_count;
    bool m_shape_known;
    PointerId m_shape;

    std::unique_ptr<DialogQueue> m_dialogs;
    std::unique_ptr<ToastStack> m_toasts;
};

} // namespace FeatherOS::UI

#endif
