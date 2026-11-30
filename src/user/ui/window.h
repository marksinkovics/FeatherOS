#ifndef FEATHEROS_USER_UI_WINDOW_H
#define FEATHEROS_USER_UI_WINDOW_H

#include "event.h"
#include "host.h"
#include "root.h"
#include "timer.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <vector>

namespace FeatherOS::UI
{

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

    void Changed();
    uint64_t Now();
    void DispatchPointer(const HostEvent& event);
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

    uint8_t m_buttons;
    bool m_click_valid;
    uint64_t m_click_time;
    Point m_click_position;
    Button m_click_button;
    uint8_t m_click_count;
    bool m_shape_known;
    PointerId m_shape;
};

} // namespace FeatherOS::UI

#endif
