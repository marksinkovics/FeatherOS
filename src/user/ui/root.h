#ifndef FEATHEROS_USER_UI_ROOT_H
#define FEATHEROS_USER_UI_ROOT_H

#include "../graphics/region.h"
#include "../graphics/surface.h"
#include "event.h"
#include "geometry.h"
#include "tokens.h"
#include "widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <vector>

namespace FeatherOS::UI
{

// A tree over the content, as large as the root. Layers stack in the order they were added, the
// last on top.
struct LayerOptions
{
    // Keys go to the layer, and focus stays inside it.
    bool trap_focus = false;
    // The layer takes every pointer event, whether a widget of its own is under the pointer or
    // not; otherwise a point on the layer's own root falls through to what is below.
    bool modal = false;
    bool takes_keys = false;
};

// One surface's tree, layers, theme, damage, hover and pointer capture. Everything starts damaged.
//
// A pass is a layout, a paint or a dispatch of events. While one runs, removing a widget keeps it
// alive in the root, and when the outermost one ends the root settles what the passes left open
// (hover under the pointer, the observer's focus) before destroying what was removed.
class Root
{
public:
    class Pass
    {
    public:
        explicit Pass(Root& root);
        ~Pass();
        Pass(const Pass&) = delete;
        Pass& operator=(const Pass&) = delete;

    private:
        Root& m_root;
    };

    // The window behind a root. None of these may call a widget's handlers except OnSettle and
    // OnPress, and none may remove a widget.
    class Observer
    {
    public:
        virtual ~Observer() = default;
        // `subtree` is about to leave the tree: forget every pointer into it.
        virtual void OnRemoved(Widget& subtree) = 0;
        // A pointer press found `chain` (the deepest widget first); it may move the focus.
        virtual void OnPress(const std::vector<Widget*>& chain) = 0;
        virtual void OnSettle() = 0;
        virtual void OnAnimate(Widget& widget) = 0;
        // A held press became a drag. False when none can be started.
        virtual bool OnDragStart(const DragData& data)
        {
            (void)data;
            return false;
        }
    };

    // More rectangles of damage than this become their bounding box.
    static constexpr size_t MaximumDamageRectangles = 16;
    // How far the focus ring lies outside the widget it surrounds.
    static constexpr int32_t RingGrowth = 3;

    explicit Root(Size size);
    ~Root();
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;

    void SetObserver(Observer* observer);

    Widget& SetContent(std::unique_ptr<Widget> content);
    Widget* Content() const;
    Widget& AddLayer(std::unique_ptr<Widget> layer, const LayerOptions& options);
    // Null when `layer` is not a layer, or while a pass runs (the layer then stays alive until
    // the pass ends).
    std::unique_ptr<Widget> RemoveLayer(Widget& layer);
    size_t LayerCount() const;
    Widget* LayerAt(size_t index) const;
    const LayerOptions& LayerOptionsAt(size_t index) const;
    // The layer's root that holds `widget`, or null for the content and for a removed widget.
    Widget* LayerOf(const Widget& widget) const;
    // In the content or in a layer.
    bool Attached(const Widget& widget) const;
    Size GetSize() const;
    // Sizes are cut to 0 .. MaximumDimension. Resizing damages everything and asks for a layout.
    void Resize(Size size);
    const Theme& GetTheme() const;
    void SetTheme(const Theme& theme);
    void InvalidateAll();
    // A transparent root clears what it paints to 0 instead of filling it with the theme's
    // `surface`, for a popup over a premultiplied surface.
    void SetTransparent(bool transparent);
    bool ReduceMotion() const;
    void SetReduceMotion(bool reduce);
    // The size of text as a share of the type roles' sizes, in thousandths: 1000 is 100%. Nothing
    // changes it yet; set it before the tree is built, since controls keep measured widths.
    int32_t TextScale() const;
    void SetTextScale(int32_t scale);
    // The interface scale in thousandths: 1000 is 100%, 2000 is 200%. Layout constants are design
    // pixels and meet it through Px; text follows it too (Widget::TextScale). Set it before the
    // tree is built, as the text scale.
    int32_t Scale() const;
    void SetScale(int32_t scale);
    // ScalePx(design, Scale()).
    int32_t Px(int32_t design) const;

    bool NeedsLayout() const;
    bool HasDamage() const;
    const Graphics::Region& Damage() const;
    // Called whenever damage or a layout becomes pending, also when it already was.
    void SetPendingListener(std::function<void()> listener);

    // Lays the tree out when a layout is pending, then paints the pending damage rectangle by
    // rectangle, each over `surface` filled with the theme's `surface` colour, and clears it.
    // Returns what was painted. Damage added while painting stays pending.
    Graphics::Region Paint(Graphics::Surface& surface, uint64_t now_ms);
    void Layout();

    // The deepest widget the pointer finds at `position` (see Widget::HitBounds), topmost layer
    // first, then the content; null when nothing takes it.
    Widget* HitTest(Point position) const;
    // Routes a pointer event given in the root's coordinates: hover, capture, bubbling. A press
    // handled by a widget captures the pointer for it until every button is up. Returns whether a
    // widget handled it.
    bool DispatchPointer(const PointerEvent& event);
    // Ends a capture with a Cancel event for the widget.
    void CancelCapture();
    // A drag from any program over `position`: the action the widget under it would take.
    uint32_t DragOver(const DragInfo& info, Point position);
    void DragLeave();
    // False unless the widget at the position takes `action` and the data.
    bool Drop(const DropData& data, const DragInfo& info, Point position, uint32_t action);
    Widget* Captured() const;
    // The hovered widgets, the deepest first.
    const std::vector<Widget*>& HoverChain() const;
    bool PointerInside() const;
    // Stops delivering events to widgets until the outermost pass ends.
    void Abort();

    // A reader's listener (design 2.2): called for every Widget::Notify of this tree, with the
    // widget, the kind and the item. It may describe nodes but must not change the tree. Without
    // one, a Notify builds nothing.
    using SemanticListener = std::function<void(const Widget&, SemanticEvent, uint32_t)>;
    void SetSemanticListener(SemanticListener listener);
    bool SemanticListening() const;

    // The widget the root draws a focus ring around, or null. A ring is drawn after the tree that
    // holds the widget, clipped by its ancestors, and damaged whenever it moves or goes.
    void SetFocusRing(Widget* widget);
    // Damages the old and the new ring when the ring's place changed; Window::Frame calls it after
    // the layout.
    void SyncFocusRing();

private:
    friend class Widget;

    struct Clip
    {
        int64_t left;
        int64_t top;
        int64_t right;
        int64_t bottom;
    };

    struct Layer
    {
        std::unique_ptr<Widget> widget;
        LayerOptions options;
    };

    static constexpr int MaximumSettleRounds = 8;
    static constexpr int32_t RingWidth = 2;

    void AddDamage(int64_t left, int64_t top, int64_t right, int64_t bottom);
    void RequestLayout();
    void NoteStructureChange();
    void NoteRemoval(Widget& subtree);
    // Settles at once when no pass runs, else when the outermost one ends.
    void RequestSettle();
    bool Busy() const;
    void Bury(std::unique_ptr<Widget> widget);
    void BeginPass();
    void EndPass();
    void PaintWidget(Widget& widget, const Clip& parent_clip, int64_t origin_x, int64_t origin_y,
                     Graphics::Surface& surface, const PaintContext& context);
    void PaintTree(Widget& top, const Graphics::Rectangle& area, Graphics::Surface& surface,
                   const PaintContext& context);
    void PaintLayer(Widget& top, const Graphics::Rectangle& area, Graphics::Surface& surface,
                    const PaintContext& context, bool with_ring);
    void PaintRing(Graphics::Canvas& canvas, const Graphics::Rectangle& area,
                   const PaintContext& context);
    // The ring's rectangle cut by the ancestors' clips and the root; false when there is none.
    bool RingRectangle(Graphics::Rectangle* ring, Graphics::Rectangle* clipped) const;
    void Notify();
    void SendSemantic(const Widget& widget, SemanticEvent event, uint32_t sub);

    Widget* DeepestAt(Widget& top, int64_t x, int64_t y) const;
    std::vector<Widget*> HitChain(int64_t x, int64_t y) const;
    static std::vector<Widget*> ChainOf(Widget& widget);
    static Point ToLocal(const Widget& widget, Point position);
    bool Deliver(Widget& widget, const PointerEvent& event);
    bool Bubble(const std::vector<Widget*>& chain, const PointerEvent& event);
    void SetHover(const std::vector<Widget*>& chain, const PointerEvent& event);
    void RefreshHover();
    void BeginCapture(Widget& widget);
    void EndCapture();
    void SettleCapture();
    void StartDrag(Point position);
    void StateChanged(Widget& widget);

    Size m_size;
    Theme m_theme;
    std::unique_ptr<Widget> m_content;
    Graphics::Region m_damage;
    bool m_layout_pending;
    size_t m_busy;
    uint64_t m_structure;
    std::vector<std::unique_ptr<Widget>> m_buried;
    std::function<void()> m_listener;
    std::vector<Layer> m_layers;
    Observer* m_observer;
    bool m_settle_pending;
    bool m_abort;
    bool m_reduce_motion;
    bool m_transparent;
    int32_t m_text_scale = 1000;
    int32_t m_scale = 1000;
    std::vector<Widget*> m_hover;
    Widget* m_capture;
    Widget* m_drop = nullptr;
    bool m_drag_armed = false;
    Point m_drag_from{0, 0};
    bool m_inside;
    Point m_position;
    uint8_t m_buttons;
    uint8_t m_modifiers;
    SemanticListener m_semantic_listener;
    bool m_semantic_listening = false;
    Widget* m_ring;
    bool m_ring_shown;
    Graphics::Rectangle m_ring_rectangle;
};

} // namespace FeatherOS::UI

#endif
