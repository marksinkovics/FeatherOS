#include "user/desktop/compositor/desk.h"

#include "libc/include/featheros/input.h"
#include "user/desktop/wm/shortcuts.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

// Settle repeats while the seat's answers queue more; a pass that leaves work behind leaves it for
// the next call.
constexpr int MaxSettlePasses = 16;

// Linux key codes the open menu answers to.
constexpr uint16_t CodeEscape = 1;
constexpr uint16_t CodeDigit3 = 4;
constexpr uint16_t CodeDigit4 = 5;
constexpr uint16_t CodeTab = 15;
constexpr uint16_t CodeDelete = 111;
constexpr uint16_t CodeEnter = 28;
constexpr uint16_t CodeSpace = 57;
constexpr uint16_t CodeKeypadEnter = 96;
constexpr uint16_t CodeHome = 102;
constexpr uint16_t CodeUp = 103;
constexpr uint16_t CodeLeft = 105;
constexpr uint16_t CodeRight = 106;
constexpr uint16_t CodeEnd = 107;
constexpr uint16_t CodeDown = 108;
constexpr uint16_t CodePrint = 99;

bool SameRectangle(const Wm::Rectangle& a, const Wm::Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

UI::PointerId ShapeOf(Wm::Part part)
{
    switch (part)
    {
    case Wm::Part::North:
    case Wm::Part::South:
        return UI::PointerId::ResizeVertical;
    case Wm::Part::East:
    case Wm::Part::West:
        return UI::PointerId::ResizeHorizontal;
    case Wm::Part::NorthWest:
    case Wm::Part::SouthEast:
        return UI::PointerId::ResizeNwse;
    case Wm::Part::NorthEast:
    case Wm::Part::SouthWest:
        return UI::PointerId::ResizeNesw;
    default:
        return UI::PointerId::Arrow;
    }
}

// The fade of a window that goes (the prototype's `closeWin`).
constexpr uint32_t FadeOwner = UINT32_MAX;
constexpr uint32_t PreviewOwner = UINT32_MAX - 1;
constexpr int64_t CloseFadeMs = 80;
constexpr int64_t OpenFadeMs = 120;
constexpr int32_t OpenRisePx = 6;
constexpr int64_t FlightMs = 140;
constexpr int64_t PreviewMoveMs = 80;
constexpr size_t MaxFlights = 16;
constexpr int32_t DockItemSize = 30;
constexpr int64_t WorkspaceFadeMs = 120;
// 35 percent of 255, and 2 percent of the output's width.
constexpr int32_t WorkspaceOpacity = 89;
constexpr int32_t WorkspaceSlidePercent = 2;
constexpr int64_t SwitcherFadeMs = 90;
constexpr int64_t OverviewInMs = 140;
constexpr int64_t OverviewOutMs = 100;

// A client's SetPointer names a protocol shape; the compositor draws a UI::PointerId.
UI::PointerId PointerOfShape(uint32_t shape)
{
    switch (static_cast<Wire::PointerShape>(shape))
    {
    case Wire::PointerShape::Link:
        return UI::PointerId::Link;
    case Wire::PointerShape::Text:
        return UI::PointerId::Text;
    case Wire::PointerShape::Working:
        return UI::PointerId::Working;
    case Wire::PointerShape::Busy:
        return UI::PointerId::Busy;
    case Wire::PointerShape::Move:
        return UI::PointerId::Move;
    case Wire::PointerShape::Moving:
        return UI::PointerId::Moving;
    case Wire::PointerShape::ResizeVertical:
        return UI::PointerId::ResizeVertical;
    case Wire::PointerShape::ResizeHorizontal:
        return UI::PointerId::ResizeHorizontal;
    case Wire::PointerShape::ResizeNwse:
        return UI::PointerId::ResizeNwse;
    case Wire::PointerShape::ResizeNesw:
        return UI::PointerId::ResizeNesw;
    case Wire::PointerShape::NotAllowed:
        return UI::PointerId::NotAllowed;
    case Wire::PointerShape::Precise:
        return UI::PointerId::Precise;
    case Wire::PointerShape::Arrow:
    default:
        return UI::PointerId::Arrow;
    }
}

bool IsButton(Wm::Part part)
{
    return part == Wm::Part::Close || part == Wm::Part::Minimize || part == Wm::Part::Maximize ||
           part == Wm::Part::Menu;
}

} // namespace

Desk::Desk(Server* server, Scene* scene) : m_server(server), m_scene(scene)
{
    m_manager.SetStyle(Style());
    m_server->SetObserver(this);
}

Desk::~Desk()
{
    m_server->SetObserver(nullptr);
    for (auto& flight : m_flights)
    {
        flight->outline.Hide(*m_scene, flight->node);
        m_scene->Remove(flight->node);
    }
    m_fade.Release(*m_scene, m_fade_node);
    if (m_fade_node != 0)
    {
        m_scene->Remove(m_fade_node);
    }
    for (auto& entry : m_entries)
    {
        m_scene->Remove(entry.second->shadow);
        m_scene->Remove(entry.second->frame);
    }
    if (m_menu_node != 0)
    {
        m_scene->Remove(m_menu_node);
    }
    if (m_drag_node != 0)
    {
        m_scene->Remove(m_drag_node);
    }
    if (m_switcher_node != 0)
    {
        m_scene->Remove(m_switcher_node);
    }
    if (m_overview_node != 0)
    {
        m_scene->Remove(m_overview_node);
    }
    if (m_preview_node != 0)
    {
        m_scene->Remove(m_preview_node);
    }
}

void Desk::SetLog(DeskLog* log)
{
    m_log = log;
}

Wm::FrameStyle Desk::Style() const
{
    return StyleOf(m_theme, m_layout, m_scale);
}

void Desk::SetTheme(UI::ThemeId theme, UI::AccentId accent)
{
    m_theme_id = theme;
    m_accent_id = accent;
    m_theme = UI::WithAccent(UI::BaseTheme(theme), accent);
    EndAnimations();
    m_manager.SetStyle(Style());
    m_dirty = true;
    m_refresh = true;
    m_menu_dirty = true;
}

void Desk::SetScale(int32_t scale)
{
    m_scale = scale;
    m_menu.SetScale(scale);
    m_switcher.SetScale(scale);
    m_manager.SetStyle(Style());
    m_dirty = true;
}

void Desk::SetLayout(Wm::ButtonLayout layout)
{
    m_layout = layout;
    EndAnimations();
    m_manager.SetStyle(Style());
    m_dirty = true;
    m_refresh = true;
}

void Desk::SetReserved(const Wm::Reserved& reserved)
{
    m_reserved = reserved;
    m_manager.SetOutput(m_manager.GetOutput(), Applied());
    m_dirty = true;
    m_refresh = true;
}

Wm::Reserved Desk::Wanted() const
{
    Wm::Reserved wanted;
    wanted.top = std::max(m_reserved.top, m_layer_reserved.top);
    wanted.right = std::max(m_reserved.right, m_layer_reserved.right);
    wanted.bottom = std::max(m_reserved.bottom, m_layer_reserved.bottom);
    wanted.left = std::max(m_reserved.left, m_layer_reserved.left);
    return wanted;
}

void Desk::FollowZones()
{
    const Wm::Reserved zones = m_server->LayerReserved();
    if (zones == m_layer_reserved)
    {
        return;
    }
    m_layer_reserved = zones;
    EndAnimations();
    CancelGrab();
    m_manager.SetOutput(m_manager.GetOutput(), Applied());
    m_dirty = true;
    m_refresh = true;
}

void Desk::SetWorkspaceCount(uint32_t count)
{
    m_manager.SetWorkspaceCount(count);
    m_dirty = true;
    m_refresh = true;
}

bool Desk::RemoveWorkspace(uint32_t workspace)
{
    if (!m_manager.RemoveWorkspace(workspace))
    {
        return false;
    }
    m_switch_pending = false;
    m_server->EndPopups(0);
    m_dirty = true;
    m_refresh = true;
    return true;
}

void Desk::SetOutput(int32_t width, int32_t height)
{
    EndAnimations();
    m_fade.Trim();
    CancelGrab();
    CloseMenu();
    EndSwitcher(false);
    m_manager.SetOutput({width, height}, Wm::ClampReserved({width, height}, Wanted()));
    m_server->EndPopups(0);
    EndShellLayers();
    m_dirty = true;
    m_refresh = true;
}

void Desk::EndShellLayers()
{
    m_server->EndLayers(LayerEnd::Dismissable);
    m_server->ReturnShellFocus();
}

SurfaceId Desk::KeyboardOwner() const
{
    if (m_server->Closed())
    {
        return m_server->LockKeyboardOwner();
    }
    if (const SurfaceId layer = m_server->PopupLayerParent(); layer != 0)
    {
        return layer;
    }
    if (const SurfaceId layer = m_server->ModalLayer(); layer != 0)
    {
        return layer;
    }
    if (const SurfaceId layer = m_server->PopoverWithKeyboard(); layer != 0)
    {
        return layer;
    }
    if (const SurfaceId layer = m_server->ShellFocusLayer(); layer != 0)
    {
        return layer;
    }
    return m_manager.Focused();
}

bool Desk::LayerHasKeyboard() const
{
    const SurfaceId owner = KeyboardOwner();
    return owner != 0 && m_server->RoleOf(owner) == Wire::RoleLayer;
}

// What a change of the area does to a drag or a resize in progress: it ends where the window is
// (Reachable, no zone applied) and the seat is told once.
void Desk::CancelGrab()
{
    if (m_grab.active)
    {
        m_grab = Grab();
        m_manager.SetHold(false);
        m_cancel_grab = true;
    }
    CancelOverviewGrab();
}

// A shell cannot take the whole screen: what it asks for is cut so that windows stay reachable
// (I4), whatever the output's size becomes.
Wm::Reserved Desk::Applied() const
{
    return Wm::ClampReserved(m_manager.GetOutput(), Wanted());
}

const Wm::Manager& Desk::GetManager() const
{
    return m_manager;
}

bool Desk::Grabbing() const
{
    return m_grab.active || m_overview_grab.active;
}

Activity Desk::CurrentActivity() const
{
    if (m_overview.IsOpen() || m_overview_grab.active)
    {
        return Activity::Overview;
    }
    if (m_switcher.IsOpen())
    {
        return Activity::Switcher;
    }
    if (m_grab.active && Wm::IsHandle(m_grab.part))
    {
        return Activity::Resize;
    }
    if (m_grab.active && (m_grab.part == Wm::Part::Title || m_grab.part == Wm::Part::None))
    {
        return Activity::Drag;
    }
    return Animating() ? Activity::Transition : Activity::None;
}

void Desk::RecordResizeAnswers(bool on)
{
    m_record_answers = on;
    m_answers.clear();
    if (on)
    {
        m_answers.reserve(MaxResizeAnswers);
    }
}

size_t Desk::ResizeAnswerCount() const
{
    return m_answers.size();
}

int64_t Desk::ResizeAnswerAt(size_t index) const
{
    return m_answers[index];
}

void Desk::ClearResizeAnswers()
{
    m_answers.clear();
}

const Wm::Menu& Desk::GetMenu() const
{
    return m_menu;
}

Wm::Rectangle Desk::MenuBox() const
{
    return m_menu.IsOpen() ? m_menu_box : Wm::Rectangle{0, 0, 0, 0};
}

NodeId Desk::MenuNodeOf() const
{
    return m_menu_node;
}

Wm::Zone Desk::PreviewZone() const
{
    return m_grab.active && m_grab.part == Wm::Part::Title ? m_grab.zone : Wm::Zone::None;
}

NodeId Desk::PreviewNodeOf() const
{
    return m_preview_node;
}

Wm::Rectangle Desk::PreviewRect() const
{
    return m_preview_shown;
}

bool Desk::Restore(SurfaceId window)
{
    if (!m_manager.Restore(window))
    {
        return false;
    }
    m_dirty = true;
    m_refresh = true;
    return true;
}

void Desk::Hidden()
{
    m_server->CancelDrag(DragReason::Hidden);
    EndShellLayers();
    CloseMenu();
    EndSwitcher(false);
    EndOverview(false);
    EndAnimations();
    m_fade.Trim();
    m_shown = false;
}

Wm::Rectangle Desk::DockRect() const
{
    const Wm::Size output = m_manager.GetOutput();
    return {output.width / 2, output.height - 30, DockItemSize, DockItemSize};
}

void Desk::Shown()
{
    m_shown = true;
}

void Desk::SetMotion(bool reduce_motion, int64_t hold_ms)
{
    if (reduce_motion && !m_animator.ReduceMotion())
    {
        EndAnimations();
    }
    m_hold_ms = hold_ms;
    m_animator.SetReduceMotion(reduce_motion);
    m_animator.SetHold(hold_ms);
    m_spinner.SetReduceMotion(reduce_motion);
    m_spinner.SetHold(hold_ms);
}

void Desk::SetTransitions(uint32_t mask)
{
    m_transitions = mask;
}

void Desk::StartOpens()
{
    std::vector<SurfaceId> windows;
    windows.swap(m_opened);
    if (windows.empty() || (m_transitions & TransitionOpen) == 0)
    {
        return;
    }
    Wm::Timeline timeline;
    timeline.name = "open";
    timeline.duration = OpenFadeMs;
    timeline.from.rectangle = {0, OpenRisePx, 0, 0};
    timeline.from.opacity = 0;
    timeline.to.opacity = 255;
    FadeWindows(windows, timeline);
}

bool Desk::StepWorkspace(int32_t direction)
{
    const int64_t count = m_manager.WorkspaceCount();
    int64_t next = int64_t{m_manager.Workspace()} + direction;
    if (next < 1 || next > count)
    {
        if ((m_look.flags & Wire::LookWrapWorkspaces) == 0)
        {
            return false;
        }
        next = next < 1 ? count : 1;
    }
    return SetWorkspace(static_cast<uint32_t>(next));
}

bool Desk::SetWorkspace(uint32_t workspace)
{
    const uint32_t from = m_manager.Workspace();
    if (!m_manager.SetWorkspace(workspace))
    {
        return false;
    }
    if (!m_switch_pending)
    {
        m_switch_pending = true;
        m_switch_from = from;
    }
    m_server->EndPopups(0);
    m_dirty = true;
    m_refresh = true;
    return true;
}

bool Desk::MoveToWorkspace(SurfaceId window, uint32_t workspace)
{
    Wm::WindowInfo before;
    if (!m_manager.Info(window, &before) || !m_manager.MoveToWorkspace(window, workspace))
    {
        return false;
    }
    if (before.workspace != workspace)
    {
        m_server->EndPopups(window);
    }
    m_dirty = true;
    m_refresh = true;
    return true;
}

// The move, the switch and the focus run in one TakeKey, so CheckGrab never sees the window hidden.
void Desk::CarryToWorkspace(uint32_t workspace)
{
    const SurfaceId window = m_grab.window;
    if (workspace == m_manager.Workspace() || !MoveToWorkspace(window, workspace))
    {
        return;
    }
    EndShellLayers();
    SetWorkspace(workspace);
    m_manager.Focus(window);
    // A release without motion must not maximize on the new workspace.
    m_grab.double_click = false;
    m_click = Click();
}

void Desk::StartSwitch()
{
    if (!m_switch_pending)
    {
        return;
    }
    m_switch_pending = false;
    const uint32_t now = m_manager.Workspace();
    if (now == m_switch_from)
    {
        return;
    }
    if ((m_transitions & TransitionWorkspace) == 0)
    {
        // A fade of the windows that left must not go on over the new view.
        EndFadeTransition();
        return;
    }
    // A window carried by a title drag stays under the pointer.
    const SurfaceId carried = m_grab.active && m_grab.part == Wm::Part::Title ? m_grab.window : 0;
    std::vector<SurfaceId> windows;
    for (const SurfaceId window : m_order)
    {
        const Entry* entry = Find(window);
        if (entry != nullptr && entry->visible && window != carried)
        {
            windows.push_back(window);
        }
    }
    const int32_t slide =
        m_manager.GetOutput().width * WorkspaceSlidePercent / 100 * (now > m_switch_from ? 1 : -1);
    Wm::Timeline timeline;
    timeline.name = "workspace";
    timeline.duration = WorkspaceFadeMs;
    timeline.from.rectangle = {slide, 0, 0, 0};
    timeline.from.opacity = WorkspaceOpacity;
    timeline.to.opacity = 255;
    // Also with no window to show: whatever fade ran for the view that left ends.
    if (!FadeWindows(windows, timeline))
    {
        EndFadeTransition();
    }
}

Wm::Rectangle Desk::BoxOf(const Entry& entry) const
{
    if (entry.covering)
    {
        const Wm::Size output = m_manager.GetOutput();
        return {0, 0, output.width, output.height};
    }
    int64_t left = entry.rectangle.x;
    int64_t top = entry.rectangle.y;
    int64_t right = left + entry.rectangle.width;
    int64_t bottom = top + entry.rectangle.height;
    const FrameLook& look = entry.decoration->Look();
    if (HasShadow(look))
    {
        const Graphics::Rectangle shadow = ShadowRectangle(look);
        left = std::min<int64_t>(left, static_cast<int64_t>(entry.rectangle.x) + shadow.x);
        top = std::min<int64_t>(top, static_cast<int64_t>(entry.rectangle.y) + shadow.y);
        right = std::max<int64_t>(right, entry.rectangle.x + static_cast<int64_t>(shadow.x) +
                                             shadow.width);
        bottom = std::max<int64_t>(bottom, entry.rectangle.y + static_cast<int64_t>(shadow.y) +
                                               shadow.height);
    }
    return {UI::Saturate(left), UI::Saturate(top), UI::Saturate(right - left),
            UI::Saturate(bottom - top)};
}

void Desk::NodesOf(const Entry& entry, std::vector<NodeId>* nodes) const
{
    nodes->push_back(entry.shadow);
    nodes->push_back(entry.frame);
    nodes->push_back(entry.content);
}

bool Desk::CaptureNodes(SurfaceId surface, bool shadow, std::vector<NodeId>* nodes,
                        Graphics::Rectangle* box, bool* opaque) const
{
    const Entry* entry = Find(surface);
    // A veiled window's nodes are hidden while a transition shows its picture.
    if (entry == nullptr || !entry->applied || !entry->visible || entry->veils > 0)
    {
        return false;
    }
    nodes->clear();
    NodesOf(*entry, nodes);
    Wm::Rectangle covered = entry->rectangle;
    *opaque = false;
    if (shadow || entry->covering)
    {
        covered = BoxOf(*entry);
        *opaque = entry->covering && !entry->argb;
    }
    else
    {
        // The shadow node also fills the frame's rounded corners.
        std::erase(*nodes, entry->shadow);
        const FrameLook& look = entry->decoration->Look();
        Graphics::Region clear = FrameShape(look);
        clear.Subtract(FrameOpaque(look));
        *opaque = clear.Empty() && !entry->argb;
    }
    *box = {covered.x, covered.y, covered.width, covered.height};
    return true;
}

bool Desk::FadeWindows(const std::vector<SurfaceId>& windows, const Wm::Timeline& timeline)
{
    if (!m_shown || m_animator.ReduceMotion() || timeline.duration <= 0)
    {
        return false;
    }
    EndFadeTransition();
    std::vector<NodeId> nodes;
    std::vector<SurfaceId> taken;
    int64_t left = INT64_MAX;
    int64_t top = INT64_MAX;
    int64_t right = INT64_MIN;
    int64_t bottom = INT64_MIN;
    for (const SurfaceId window : windows)
    {
        const Entry* entry = Find(window);
        if (entry == nullptr || !entry->applied || !entry->visible ||
            std::find(taken.begin(), taken.end(), window) != taken.end())
        {
            continue;
        }
        const Wm::Rectangle box = BoxOf(*entry);
        left = std::min<int64_t>(left, box.x);
        top = std::min<int64_t>(top, box.y);
        right = std::max<int64_t>(right, static_cast<int64_t>(box.x) + box.width);
        bottom = std::max<int64_t>(bottom, static_cast<int64_t>(box.y) + box.height);
        NodesOf(*entry, &nodes);
        taken.push_back(window);
    }
    if (taken.empty() || !m_fade.Capture(*m_scene, nodes,
                                         {UI::Saturate(left), UI::Saturate(top),
                                          UI::Saturate(right - left), UI::Saturate(bottom - top)},
                                         m_manager.GetOutput().width, m_manager.GetOutput().height))
    {
        return false;
    }
    if (!RunFade(timeline))
    {
        return false;
    }
    for (const SurfaceId window : taken)
    {
        Entry* entry = Find(window);
        ++entry->veils;
        m_scene->SetVisible(entry->shadow, false);
        m_scene->SetVisible(entry->frame, false);
        m_scene->SetVisible(entry->content, false);
    }
    m_veiled = std::move(taken);
    return true;
}

bool Desk::RunFade(const Wm::Timeline& timeline)
{
    if (m_clock != nullptr)
    {
        m_now = std::max(m_now, m_clock());
    }
    if (m_animator.Start(FadeOwner, timeline, m_now) == 0)
    {
        m_fade.Release(*m_scene, m_fade_node);
        return false;
    }
    ++m_started;
    if (m_fade_node == 0)
    {
        m_fade_node = m_scene->Add(Layer::Effect);
    }
    m_fade_running = true;
    ShowFade(timeline.from);
    return true;
}

void Desk::ShowFade(const Wm::Pose& pose)
{
    const Wm::Rectangle& box = m_fade.Box();
    m_fade.Show(*m_scene, m_fade_node, UI::Saturate(static_cast<int64_t>(box.x) + pose.rectangle.x),
                UI::Saturate(static_cast<int64_t>(box.y) + pose.rectangle.y),
                static_cast<uint8_t>(std::clamp(pose.opacity, 0, 255)));
}

void Desk::EndFade()
{
    m_fade.Release(*m_scene, m_fade_node);
    m_fade_pending = false;
    m_fade_running = false;
    m_fade_window = 0;
    if (m_panel_veil != 0)
    {
        const bool open = (m_panel_veil == m_switcher_node && m_switcher.IsOpen()) ||
                          (m_panel_veil == m_overview_node && m_overview.IsOpen());
        m_scene->SetVisible(m_panel_veil, open);
        m_panel_veil = 0;
    }
    for (const SurfaceId window : m_veiled)
    {
        Entry* entry = Find(window);
        if (entry == nullptr)
        {
            continue;
        }
        Unveil(entry);
    }
    m_veiled.clear();
}

void Desk::Unveil(Entry* entry)
{
    if (entry->veils == 0)
    {
        return;
    }
    --entry->veils;
    if (entry->veils == 0)
    {
        m_scene->SetVisible(entry->shadow, entry->visible);
        m_scene->SetVisible(entry->frame, entry->visible);
        m_scene->SetVisible(entry->content, entry->visible);
    }
}

// A new snapshot transition ends the running one; flights and the preview's move go on.
void Desk::EndFadeTransition()
{
    std::vector<Wm::Step> ended;
    m_animator.End(FadeOwner, &ended);
    ApplySteps(ended);
    EndFade();
}

void Desk::ApplySteps(const std::vector<Wm::Step>& steps)
{
    for (const Wm::Step& step : steps)
    {
        if (step.owner == PreviewOwner)
        {
            // A zone that went meanwhile is not shown again by the move that was heading there.
            if (m_preview_moving)
            {
                m_preview_shown = step.pose.rectangle;
                m_preview.Show(*m_scene, m_preview_node, m_preview_shown, m_theme, m_scale);
                m_preview_moving = !step.ended;
            }
        }
        else if (step.owner != FadeOwner)
        {
            if (step.ended)
            {
                EndFlight(step.owner);
            }
            else
            {
                ShowFlight(step.owner, step.pose.rectangle);
            }
        }
        else if (step.ended)
        {
            EndFade();
        }
        else if (m_fade_running)
        {
            ShowFade(step.pose);
        }
        if (step.held_now)
        {
            m_held.emplace_back(step.name);
        }
    }
}

void Desk::Advance(int64_t now)
{
    std::vector<Wm::Step> steps;
    m_animator.Advance(now, &steps);
    ApplySteps(steps);
    if (m_spinner.TakeHeld(now))
    {
        m_held.emplace_back("working");
    }
    m_thumbnails.Advance(*m_scene, now);
    const std::vector<SurfaceId> finished = m_thumbnails.TakeFinished();
    if (!finished.empty())
    {
        m_thumbnails_done.insert(m_thumbnails_done.end(), finished.begin(), finished.end());
        if (m_switcher.IsOpen() && m_switcher_node != 0)
        {
            m_switcher_view.Invalidate(*m_scene, m_switcher_node);
        }
        if (m_overview.IsOpen() && m_overview_node != 0)
        {
            m_overview_view.Invalidate(*m_scene, m_overview_node);
        }
    }
}

static_assert(ThumbnailInterval == ThumbnailFrameInterval);

void Desk::SetThumbnails(const std::vector<ThumbnailWant>& wants)
{
    m_thumbnail_wants = wants;
    RefreshThumbnails();
}

void Desk::RefreshThumbnails()
{
    std::vector<ThumbnailSpec> specs;
    for (const ThumbnailWant& want : m_thumbnail_wants)
    {
        const Entry* entry = Find(want.window);
        if (entry == nullptr || !entry->applied)
        {
            continue;
        }
        ThumbnailSpec spec;
        spec.window = want.window;
        spec.content = entry->content;
        spec.look = entry->decoration->Look();
        spec.look.buffer = entry->buffer;
        spec.box = want.box;
        specs.push_back(std::move(spec));
    }
    m_thumbnails.Set(specs);
    std::vector<SurfaceId> shown;
    for (const ThumbnailSpec& spec : specs)
    {
        if (m_thumbnails.Admitted(spec.window))
        {
            shown.push_back(spec.window);
        }
    }
    m_server->SetThumbnailed(shown);
}

bool Desk::ThumbnailAdmitted(SurfaceId window) const
{
    return m_thumbnails.Admitted(window);
}

const Graphics::Surface* Desk::ThumbnailOf(SurfaceId window) const
{
    return m_thumbnails.Finished(window);
}

Wm::Size Desk::ThumbnailSizeOf(SurfaceId window) const
{
    return m_thumbnails.SizeOf(window);
}

std::vector<SurfaceId> Desk::TakeThumbnails()
{
    std::vector<SurfaceId> done;
    done.swap(m_thumbnails_done);
    done.erase(std::remove_if(done.begin(), done.end(), [this](SurfaceId window)
                              { return m_thumbnails.Finished(window) == nullptr; }),
               done.end());
    return done;
}

bool Desk::ThumbnailsWorking(int64_t now) const
{
    return m_thumbnails.Working(now);
}

int64_t Desk::ThumbnailWake(int64_t now) const
{
    return m_thumbnails.NextWake(now);
}

bool Desk::ThumbnailsPending() const
{
    return m_thumbnails.Pending();
}

const Thumbnails& Desk::GetThumbnails() const
{
    return m_thumbnails;
}

void Desk::FrameDone(bool ran, int64_t took_ms)
{
    std::vector<Wm::Step> ended;
    if (m_animator.FrameDone(ran, took_ms, &ended))
    {
        ApplySteps(ended);
    }
}

void Desk::EndAnimations()
{
    std::vector<Wm::Step> ended;
    m_animator.EndAll(&ended);
    ApplySteps(ended);
    // A snapshot taken for a window that has not gone yet has no timeline.
    EndFade();
    m_spinner.End();
}

bool Desk::Animating() const
{
    return m_animator.Active();
}

bool Desk::AnimationsPending() const
{
    return m_animator.Any() || m_spinner.Running(m_now);
}

int64_t Desk::AnimationWake(int64_t now) const
{
    const int64_t animation = m_animator.NextWake(now);
    const int64_t spinner = m_spinner.NextWake(now);
    return animation < 0 || (spinner >= 0 && spinner < animation) ? spinner : animation;
}

bool Desk::HoldDue() const
{
    return m_spinner.HoldDue(m_now);
}

uint64_t Desk::Started() const
{
    return m_started;
}

uint32_t Desk::PointerFrame() const
{
    return m_spinner.Frame(m_now);
}

size_t Desk::FlightCount() const
{
    return m_flights.size();
}

NodeId Desk::FlightNodeOf(SurfaceId window) const
{
    for (const auto& flight : m_flights)
    {
        if (flight->window == window)
        {
            return flight->node;
        }
    }
    return 0;
}

bool Desk::PreviewMoving() const
{
    return m_preview_moving;
}

bool Desk::CanFly() const
{
    return (m_transitions & TransitionFlight) != 0 && m_shown && !m_animator.ReduceMotion() &&
           m_flights.size() < MaxFlights;
}

bool Desk::StartFlight(SurfaceId window, const Wm::Rectangle& from, const Wm::Rectangle& to,
                       bool veil)
{
    std::vector<Wm::Step> ended;
    m_animator.End(window, &ended);
    ApplySteps(ended);
    Wm::Timeline timeline;
    timeline.name = "flight";
    timeline.curve = Wm::Curve::Flight;
    timeline.duration = FlightMs;
    timeline.from.rectangle = from;
    timeline.to.rectangle = to;
    if (!CanFly() || m_animator.Start(window, timeline, m_now) == 0)
    {
        return false;
    }
    ++m_started;
    auto flight = std::make_unique<Flight>();
    flight->window = window;
    flight->veils = veil;
    flight->node = m_scene->Add(Layer::Flight);
    m_flights.push_back(std::move(flight));
    ShowFlight(window, from);
    return true;
}

void Desk::ShowFlight(SurfaceId window, const Wm::Rectangle& rectangle)
{
    for (auto& flight : m_flights)
    {
        if (flight->window == window)
        {
            flight->outline.Show(*m_scene, flight->node, rectangle, m_theme, m_scale);
            return;
        }
    }
}

void Desk::EndFlight(SurfaceId window)
{
    bool veiled = false;
    for (auto at = m_flights.begin(); at != m_flights.end(); ++at)
    {
        if ((*at)->window != window)
        {
            continue;
        }
        veiled = (*at)->veils;
        (*at)->outline.Hide(*m_scene, (*at)->node);
        m_scene->Remove((*at)->node);
        m_flights.erase(at);
        break;
    }
    // A window restored by a flight shows when it lands; one that is gone has nothing to show.
    Entry* entry = Find(window);
    if (veiled && entry != nullptr)
    {
        Unveil(entry);
    }
}

std::vector<std::string> Desk::TakeHeld()
{
    std::vector<std::string> names;
    names.swap(m_held);
    return names;
}

uint64_t Desk::BudgetEnds() const
{
    return m_animator.BudgetEnds();
}

NodeId Desk::FadeNodeOf() const
{
    return m_fade_node;
}

const SnapshotFade& Desk::Fade() const
{
    return m_fade;
}

void Desk::SetClock(Clock clock)
{
    m_clock = clock;
}

void Desk::MemoryTight()
{
    m_fade.Trim();
}

void Desk::Tick(int64_t now)
{
    m_now = std::max(m_now, now);
    for (auto& entry : m_entries)
    {
        if (entry.second->resize.Tick(m_now))
        {
            m_dirty = true;
            m_refresh = true;
        }
    }
}

int64_t Desk::NextDeadline() const
{
    int64_t next = -1;
    for (const auto& entry : m_entries)
    {
        const int64_t deadline = entry.second->resize.Deadline();
        if (deadline >= 0 && (next < 0 || deadline < next))
        {
            next = deadline;
        }
    }
    return next;
}

bool Desk::ResizeWaiting() const
{
    for (const auto& entry : m_entries)
    {
        if (entry.second->resize.Waiting())
        {
            return true;
        }
    }
    return false;
}

UI::PointerId Desk::Pointer() const
{
    if (m_server->CurrentDrag().State() == DragState::Dragging)
    {
        return m_server->CurrentDrag().Accepted() != 0 ? UI::PointerId::Moving
                                                       : UI::PointerId::NotAllowed;
    }
    if (m_spinner.Running(m_now))
    {
        return UI::PointerId::Working;
    }
    if (m_grab.active && Wm::IsHandle(m_grab.part))
    {
        return ShapeOf(m_grab.part);
    }
    if (m_overview_grab.active && m_overview_grab.moving)
    {
        return UI::PointerId::Moving;
    }
    // Over a client's surface its own shape; it may change while the pointer rests there. A
    // surface that is gone or unmapped has no say.
    if (m_pointer_surface != 0 && m_server->IsMapped(m_pointer_surface))
    {
        return PointerOfShape(m_server->PointerShapeOf(m_pointer_surface));
    }
    return m_hover_shape;
}

bool Desk::PointerHidden() const
{
    if (m_server->DragGrabbing() || m_spinner.Running(m_now) || m_grab.active ||
        m_overview_grab.active || m_pointer_surface == 0 || !m_server->IsMapped(m_pointer_surface))
    {
        return false;
    }
    // Honoured over the window that covers the screen only: anywhere else the arrow shows (I27).
    return m_server->PointerShapeOf(m_pointer_surface) ==
               static_cast<uint32_t>(Wire::PointerShape::None) &&
           Covering(m_pointer_surface);
}

size_t Desk::QueuedEvents() const
{
    return m_events.size();
}

Desk::Entry* Desk::Find(SurfaceId surface) const
{
    const auto found = m_entries.find(surface);
    return found == m_entries.end() ? nullptr : found->second.get();
}

bool Desk::FullscreenOf(SurfaceId window) const
{
    const Entry* entry = Find(window);
    return entry != nullptr && entry->fullscreen;
}

bool Desk::Covering(SurfaceId window) const
{
    const Entry* entry = Find(window);
    return entry != nullptr && entry->covering;
}

// I27: the layer is held by the focus, the visibility and the committed size, never by the state
// alone.
bool Desk::Covers(const Entry& entry, const Wm::WindowInfo& info) const
{
    const Wm::Size output = m_manager.GetOutput();
    return entry.fullscreen && info.focused && info.visible && entry.buffer == output;
}

void Desk::TakeFullscreen(Entry* entry)
{
    bool on = false;
    if (!m_server->TakeFullscreen(entry->id, &on))
    {
        return;
    }
    Wm::WindowInfo info;
    if (!m_manager.Info(entry->id, &info))
    {
        return;
    }
    const Wm::FrameStyle style = m_manager.GetStyle();
    const Wm::Size frame{info.frame.width, info.frame.height};
    const auto leave = [&](Entry* leaving)
    {
        Wm::WindowInfo left;
        if (!leaving->fullscreen || !m_manager.Info(leaving->id, &left))
        {
            return;
        }
        leaving->fullscreen = false;
        const Wm::Size size{left.frame.width, left.frame.height};
        leaving->resize.Start(size, size != Wm::NaturalFrame(leaving->buffer, style),
                              Wm::CapRequest(Wm::ContentSize(size, style)), m_now);
    };
    if (!on)
    {
        leave(entry);
    }
    else if (m_manager.Focused() == entry->id && !entry->fullscreen)
    {
        // One at a time: a second request takes the state over.
        for (auto& other : m_entries)
        {
            if (other.second.get() != entry)
            {
                leave(other.second.get());
            }
        }
        entry->fullscreen = true;
        entry->resize.Start(frame, false, {0, 0}, m_now);
    }
    m_dirty = true;
    m_refresh = true;
}

bool Desk::FrameOf(SurfaceId surface, Wm::Rectangle* frame) const
{
    const Entry* entry = Find(surface);
    Wm::WindowInfo info;
    if (entry == nullptr || !m_manager.Info(surface, &info))
    {
        return false;
    }
    *frame = ShownFrame(*entry, info);
    return true;
}

bool Desk::WantedFrameOf(SurfaceId surface, Wm::Rectangle* frame) const
{
    const Entry* entry = Find(surface);
    Wm::WindowInfo info;
    if (entry == nullptr || !m_manager.Info(surface, &info))
    {
        return false;
    }
    *frame = WantedFrame(*entry, info);
    return true;
}

const Wm::ResizeTracker* Desk::ResizeOf(SurfaceId surface) const
{
    const Entry* entry = Find(surface);
    return entry == nullptr ? nullptr : &entry->resize;
}

Wm::Rectangle Desk::WantedFrame(const Entry& entry, const Wm::WindowInfo& info) const
{
    return m_grab.active && m_grab.window == entry.id ? m_grab.rectangle : info.frame;
}

Wm::Rectangle Desk::ShownFrame(const Entry& entry, const Wm::WindowInfo& info) const
{
    return entry.resize.Draw(WantedFrame(entry, info));
}

NodeId Desk::ShadowNodeOf(SurfaceId surface) const
{
    const Entry* entry = Find(surface);
    return entry == nullptr ? 0 : entry->shadow;
}

NodeId Desk::FrameNodeOf(SurfaceId surface) const
{
    const Entry* entry = Find(surface);
    return entry == nullptr ? 0 : entry->frame;
}

Wm::ContentLimits Desk::LimitsOf(SurfaceId surface) const
{
    uint32_t limits[4] = {};
    m_server->SizeLimitsOf(surface, limits);
    Wm::ContentLimits result;
    result.min_width = limits[0];
    result.min_height = limits[1];
    result.max_width = limits[2];
    result.max_height = limits[3];
    return result;
}

// Following the policy

bool Desk::Follow(Entry* entry)
{
    Wm::WindowInfo info;
    if (!m_manager.Info(entry->id, &info))
    {
        return false;
    }
    const Wm::FrameStyle style = m_manager.GetStyle();
    const Wm::Rectangle rectangle = ShownFrame(*entry, info);
    const bool cover = Covers(*entry, info);
    const bool leaving = entry->covering && !cover;
    if (cover)
    {
        m_manager.SetCover(entry->id);
    }
    else if (m_manager.Cover() == entry->id)
    {
        m_manager.SetCover(0);
    }
    // Where the pointer finds the window is where it is drawn, also while the client's old size is.
    m_manager.SetDrawn(entry->id, entry->resize.Waiting() ? &rectangle : nullptr);
    FrameLook look;
    look.frame = {rectangle.width, rectangle.height};
    look.buffer = entry->buffer;
    look.title = entry->title;
    look.glyph = GlyphForApp(entry->app.c_str());
    look.theme = m_theme;
    look.style = style;
    look.focused = info.focused;
    look.zone = info.zone;
    look.hovered = m_hover_window == entry->id ? m_hover_part : Wm::Part::None;
    look.pressed =
        m_grab.active && m_grab.window == entry->id && m_grab.shown ? m_grab.part : Wm::Part::None;
    if (entry->applied && cover == entry->covering && info.visible == entry->visible &&
        SameRectangle(rectangle, entry->rectangle) && entry->decoration->Look().SameAs(look))
    {
        return false;
    }
    // A minimize or a restore of a window on the screen is an outline flying to or from the dock;
    // a restored window stays hidden until the outline lands.
    const bool minimizing =
        entry->applied && entry->visible && !info.visible && info.minimized && !entry->minimized;
    const bool restoring =
        entry->applied && !entry->visible && info.visible && entry->minimized && !info.minimized;
    const Wm::Rectangle flown_from = entry->rectangle;
    const bool restore_flight = restoring && CanFly();
    if (restore_flight)
    {
        ++entry->veils;
    }
    if (entry->applied &&
        (rectangle.width != entry->rectangle.width || rectangle.height != entry->rectangle.height))
    {
        m_server->EndPopups(entry->id);
    }
    entry->decoration->Apply(*m_scene, {entry->shadow, entry->frame, 0}, rectangle.x, rectangle.y,
                             look, nullptr);
    const Wm::Rectangle area = Wm::ContentRect(look.frame, style);
    const int32_t content_x = UI::Saturate(static_cast<int64_t>(rectangle.x) + area.x);
    const int32_t content_y = UI::Saturate(static_cast<int64_t>(rectangle.y) + area.y);
    if (cover)
    {
        // Edge to edge from the screen's corner, square, with nothing around it.
        const Wm::Size output = m_manager.GetOutput();
        if (!entry->covering)
        {
            m_scene->SetLayer(entry->content, Layer::Fullscreen);
            m_server->PlaceSurface(entry->id, 0, 0);
        }
        m_scene->SetSourceOffset(entry->content, 0, 0, output.width, output.height);
        m_scene->SetBottomRadius(entry->content, 0);
    }
    else
    {
        if (leaving)
        {
            m_scene->SetLayer(entry->content, Layer::Normal);
            // The node came back on top of its layer: the stacking is raised anew.
            m_order.clear();
        }
        if (!entry->applied || leaving || content_x != entry->content_x ||
            content_y != entry->content_y)
        {
            m_server->PlaceSurface(entry->id, content_x, content_y);
        }
        // What a mapping leaves on the node (an offset, a radius, hidden) is set anew every time.
        m_scene->SetSourceOffset(entry->content, 0, 0, area.width, area.height);
        m_scene->SetBottomRadius(entry->content, ContentRadius(look));
    }
    if (!entry->applied || info.visible != entry->visible || cover != entry->covering)
    {
        const bool shown = info.visible && entry->veils == 0;
        m_scene->SetVisible(entry->shadow, shown && !cover);
        m_scene->SetVisible(entry->frame, shown && !cover);
        m_scene->SetVisible(entry->content, shown);
    }
    entry->covering = cover;
    entry->applied = true;
    entry->visible = info.visible;
    entry->minimized = info.minimized;
    entry->rectangle = rectangle;
    entry->content_x = cover ? 0 : content_x;
    entry->content_y = cover ? 0 : content_y;
    if (minimizing && !entry->quiet_minimize)
    {
        StartFlight(entry->id, flown_from, FlightTarget(entry->id), false);
    }
    else if (restore_flight && !StartFlight(entry->id, FlightTarget(entry->id), rectangle, true))
    {
        Unveil(entry);
    }
    if (info.minimized)
    {
        entry->quiet_minimize = false;
    }
    m_refresh = true;
    return true;
}

bool Desk::FollowAll()
{
    bool changed = false;
    for (auto& entry : m_entries)
    {
        changed = Follow(entry.second.get()) || changed;
    }
    return changed;
}

bool Desk::FollowOrder()
{
    std::vector<SurfaceId> wanted;
    const std::vector<Wm::WindowId> stack = m_manager.Stack();
    wanted.reserve(stack.size());
    for (size_t index = stack.size(); index > 0; --index)
    {
        if (Find(stack[index - 1]) != nullptr)
        {
            wanted.push_back(stack[index - 1]);
        }
    }
    size_t first = 0;
    while (first < wanted.size() && first < m_order.size() && wanted[first] == m_order[first])
    {
        ++first;
    }
    const bool changed = first < wanted.size() || wanted.size() != m_order.size();
    for (size_t index = first; index < wanted.size(); ++index)
    {
        const Entry* entry = Find(wanted[index]);
        WindowDecoration::Raise(*m_scene, {entry->shadow, entry->frame, entry->content});
    }
    m_order = std::move(wanted);
    if (changed)
    {
        m_refresh = true;
    }
    return changed;
}

void Desk::PhaseChanged(Seat* seat, bool closed)
{
    if (closed)
    {
        CancelGrab();
        CloseMenu();
        CloseSwitcher();
        CloseOverview();
        m_server->EndPopupsOutsideLock();
        EndShellLayers();
        // Every press and key the seat sent ends here; the focus leaves in the pass that follows.
        seat->LostInput(m_time);
    }
    m_refresh = true;
}

void Desk::Settle(Seat* seat)
{
    if (const bool closed = m_server->Closed(); closed != m_closed_seen)
    {
        m_closed_seen = closed;
        PhaseChanged(seat, closed);
    }
    m_pointer_x = seat->X();
    m_pointer_y = seat->Y();
    m_pointer_seen = seat->PointerSeen();
    if (m_menu_sync)
    {
        m_menu_sync = false;
        m_menu_pointer_x = seat->X();
        m_menu_pointer_y = seat->Y();
    }
    if (m_switcher_sync)
    {
        m_switcher_sync = false;
        m_switcher_pointer_x = seat->X();
        m_switcher_pointer_y = seat->Y();
    }
    for (int pass = 0; pass < MaxSettlePasses; ++pass)
    {
        FollowZones();
        while (!m_force_quits.empty())
        {
            // The menu's row was fixed when it opened; the client may have answered since.
            const SurfaceId window = m_force_quits.front();
            m_force_quits.erase(m_force_quits.begin());
            m_server->ForceQuitWindow(window);
        }
        m_server->ApplySeatActions(seat);
        while (!m_events.empty())
        {
            const Event event = m_events.front();
            m_events.pop_front();
            Handle(event);
        }
        if (ReconcileAll())
        {
            m_dirty = true;
        }
        if (m_dirty)
        {
            m_dirty = false;
            FollowAll();
            FollowOrder();
        }
        if (m_server->ModalLayer() != 0)
        {
            // A modal layer has the keyboard and every press: no view stays open under it.
            CloseMenu();
            CloseSwitcher();
            CloseOverview();
        }
        CheckMenu();
        CheckSwitcher();
        CheckGrab();
        CheckOverview();
        FollowPreview();
        m_server->SetLayerPopupsBlocked(seat->IsGrabbing() || m_grab.active ||
                                        m_overview_grab.active || m_menu.IsOpen() ||
                                        m_switcher.IsOpen() || m_overview.IsOpen());
        if (m_menu_dirty)
        {
            m_menu_dirty = false;
            FollowMenu();
        }
        if (m_cancel_grab)
        {
            m_cancel_grab = false;
            seat->CancelGrab(m_time);
        }
        if (seat->Focus() != KeyboardOwner())
        {
            seat->SetFocus(KeyboardOwner());
        }
        if (m_refresh)
        {
            m_refresh = false;
            seat->Refresh();
        }
        if (m_events.empty() && !m_dirty && !m_menu_dirty && !m_cancel_grab && !m_refresh &&
            m_force_quits.empty() && !m_server->SeatActionsPending() &&
            seat->Focus() == KeyboardOwner())
        {
            break;
        }
    }
    StartOpens();
    StartSwitch();
    if (!m_thumbnail_wants.empty())
    {
        RefreshThumbnails();
    }
    FollowSwitcher();
    FollowOverview();
    FollowDrag(seat);
}

SurfaceId Desk::DragTargetAt(int32_t x, int32_t y)
{
    const SurfaceId under = SurfaceAt(x, y);
    const SurfaceId modal = m_server->ModalLayer();
    const bool inside = under == modal || (under != 0 && m_server->PopupOwnerOf(under) == modal);
    return modal == 0 || inside ? under : 0;
}

void Desk::FollowDrag(Seat* seat)
{
    const Drag& drag = m_server->CurrentDrag();
    if (m_server->DragGrabbing() && !drag.Active())
    {
        // Ended by something else than its button: the seat swallows the release.
        seat->CancelGrab(m_time);
    }
    if (drag.State() != DragState::Dragging)
    {
        if (m_drag_node != 0)
        {
            m_scene->Remove(m_drag_node);
            m_drag_node = 0;
        }
        return;
    }
    const int32_t x = seat->X();
    const int32_t y = seat->Y();
    m_server->DragOver(DragTargetAt(x, y), x, y, seat->Modifiers());
    if (m_drag_node == 0 || m_drag_shown != drag.Offer().drag)
    {
        if (m_drag_node == 0)
        {
            m_drag_node = m_scene->Add(Layer::Top);
        }
        m_drag_shown = drag.Offer().drag;
        m_drag_image.Set(
            *m_scene, m_drag_node,
            MakeDragLook(drag.Label(),
                         drag.Offer().kind == static_cast<uint32_t>(Wire::ClipboardKind::Files),
                         m_scale, m_theme));
    }
    m_drag_image.Move(*m_scene, m_drag_node, x, y);
}

NodeId Desk::DragNodeOf() const
{
    return m_drag_node;
}

bool Desk::DragBlocked() const
{
    return Grabbing() || m_menu.IsOpen() || m_switcher.IsOpen() || m_overview.IsOpen();
}

void Desk::DragRaise(SurfaceId surface)
{
    const SurfaceId window = surface != 0 && m_server->RoleOf(surface) == Wire::RolePopup
                                 ? m_server->PopupOwnerOf(surface)
                                 : surface;
    if (m_manager.Raise(window))
    {
        m_dirty = true;
        m_refresh = true;
    }
}

void Desk::Describe(SceneFile* file) const
{
    file->has_theme = true;
    file->theme = m_theme_id;
    file->accent = m_accent_id;
    file->buttons = m_layout;
    file->reserve = Applied();
    file->workspace = m_manager.Workspace();
    file->windows.clear();
    const std::vector<Wm::WindowId> stack = m_manager.Stack();
    for (size_t index = stack.size(); index > 0; --index)
    {
        const Entry* entry = Find(stack[index - 1]);
        Wm::WindowInfo info;
        if (entry == nullptr || !m_manager.Info(entry->id, &info))
        {
            continue;
        }
        SceneWindow window;
        window.id = entry->id;
        window.frame = ShownFrame(*entry, info);
        window.zone = info.zone;
        window.workspace = info.workspace;
        window.focused = info.focused;
        window.minimized = info.minimized;
        window.hovered = m_hover_window == entry->id ? m_hover_part : Wm::Part::None;
        window.pressed = m_grab.active && m_grab.window == entry->id && m_grab.shown
                             ? m_grab.part
                             : Wm::Part::None;
        window.has_buffer = true;
        window.buffer = entry->buffer;
        window.argb = entry->argb;
        window.app = entry->app;
        window.title = entry->title;
        file->windows.push_back(std::move(window));
    }
    std::vector<Server::LayerInfo> layers;
    m_server->LayersOf(&layers);
    file->layers.clear();
    for (const Server::LayerInfo& layer : layers)
    {
        if (file->layers.size() >= SceneFile::MaximumLayers)
        {
            break;
        }
        SceneLayer described;
        described.id = layer.surface;
        described.kind = layer.layer;
        described.buffer = layer.buffer;
        described.box = layer.box;
        described.flags = layer.flags;
        described.scrim = (layer.flags & Wire::LayerScrim) != 0 ? layer.scrim : 0;
        described.keyboard = layer.keyboard;
        described.exclusive = layer.exclusive;
        file->layers.push_back(described);
    }
    const Wm::Zone preview = PreviewZone();
    file->has_preview = preview != Wm::Zone::None;
    if (file->has_preview)
    {
        file->preview = Wm::ZoneRect(preview, m_manager.GetArea());
    }
    file->has_menu = m_menu.IsOpen();
    if (file->has_menu)
    {
        file->menu.window = m_menu.Window();
        file->menu.x = m_menu_box.x;
        file->menu.y = m_menu_box.y;
        file->menu.selected = m_menu.Selected();
        file->menu.scroll = m_menu.Scroll();
        file->menu.workspaces = m_manager.WorkspaceCount();
        file->menu.force_quit = m_menu.HasForceQuit();
    }
    file->has_switcher = m_switcher.IsOpen() && m_switcher.Placed();
    if (file->has_switcher)
    {
        file->switcher.selected = m_switcher.Selected();
        file->switcher.scroll = m_switcher.Scroll();
        file->switcher.windows = m_switcher.Windows();
    }
    file->has_overview = m_overview.IsOpen() && m_overview.Placed();
    if (file->has_overview)
    {
        file->overview.scroll = m_overview.Scroll();
        file->overview.strip_scroll = m_overview.StripScroll();
        file->overview.workspaces = m_manager.WorkspaceCount();
        file->overview.windows = m_overview.Windows();
        file->overview.hover = m_overview.Hover();
        file->overview.focus = m_overview.Focus();
        if (m_overview.Dragging())
        {
            const Wm::Rectangle panel = m_overview.Plan().panel;
            file->overview.drag_window = m_overview.DragWindow();
            file->overview.drag_x = UI::Saturate(int64_t{m_overview.DragX()} + panel.x);
            file->overview.drag_y = UI::Saturate(int64_t{m_overview.DragY()} + panel.y);
        }
    }
}

// Events

void Desk::Queue(const Event& event)
{
    // A flood of titles or commits is one redraw: a newer event of the kind replaces the last
    // queued one of its surface.
    if (event.kind == Event::Kind::Committed || event.kind == Event::Kind::Changed)
    {
        for (size_t index = m_events.size(); index > 0; --index)
        {
            Event& queued = m_events[index - 1];
            if (queued.surface != event.surface)
            {
                continue;
            }
            if (queued.kind == event.kind)
            {
                // A client's acknowledgement never goes back: a commit that named a lower serial
                // than an earlier one still counts for the earlier.
                const uint32_t serial = std::max(queued.serial, event.serial);
                queued = event;
                queued.serial = serial;
                return;
            }
            break;
        }
    }
    m_events.push_back(event);
}

void Desk::WindowMapped(SurfaceId surface, uint32_t width, uint32_t height)
{
    m_thumbnails.Touch(surface,
                       {static_cast<int32_t>(std::min<uint32_t>(width, Wire::MaxBufferSide)),
                        static_cast<int32_t>(std::min<uint32_t>(height, Wire::MaxBufferSide))});
    Event event{Event::Kind::Mapped, surface};
    event.width = width;
    event.height = height;
    Queue(event);
}

void Desk::WindowCommitted(SurfaceId surface, uint32_t serial, uint32_t width, uint32_t height)
{
    m_thumbnails.Touch(surface,
                       {static_cast<int32_t>(std::min<uint32_t>(width, Wire::MaxBufferSide)),
                        static_cast<int32_t>(std::min<uint32_t>(height, Wire::MaxBufferSide))});
    Event event{Event::Kind::Committed, surface};
    event.serial = serial;
    event.width = width;
    event.height = height;
    Queue(event);
}

void Desk::WindowChanged(SurfaceId surface)
{
    Queue(Event{Event::Kind::Changed, surface});
}

// The one event during which a window's pixels can be drawn (design 1.6): a snapshot of a window
// that goes is taken here and shown from its Unmapped event on, so nothing refers to the buffer
// after this returns.
void Desk::WindowUnmapping(SurfaceId surface)
{
    m_thumbnails.Gone(surface);
    if ((m_transitions & TransitionClose) == 0 || !m_shown || m_animator.ReduceMotion())
    {
        return;
    }
    const Entry* entry = Find(surface);
    if (entry == nullptr || !entry->applied || !entry->visible)
    {
        return;
    }
    // The running snapshot transition ends first: its hidden windows must be in the picture, and
    // only one snapshot is held.
    EndFadeTransition();
    std::vector<NodeId> nodes;
    NodesOf(*entry, &nodes);
    if (m_fade.Capture(*m_scene, nodes, BoxOf(*entry), m_manager.GetOutput().width,
                       m_manager.GetOutput().height))
    {
        m_fade_pending = true;
        m_fade_window = surface;
    }
}

void Desk::WindowUnmapped(SurfaceId surface)
{
    m_thumbnails.Gone(surface);
    Queue(Event{Event::Kind::Unmapped, surface});
}

void Desk::PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    Event event{Event::Kind::PopupMapped, surface};
    event.x = x;
    event.y = y;
    event.width = width;
    event.height = height;
    Queue(event);
}

void Desk::Handle(const Event& event)
{
    switch (event.kind)
    {
    case Event::Kind::Mapped:
        OnMapped(event);
        break;
    case Event::Kind::Committed:
        OnCommitted(event);
        break;
    case Event::Kind::Changed:
        OnChanged(event);
        break;
    case Event::Kind::Unmapped:
        OnUnmapped(event);
        break;
    case Event::Kind::PopupMapped:
        if (m_log != nullptr)
        {
            m_log->PopupMapped(event.surface, event.x, event.y, event.width, event.height);
        }
        break;
    case Event::Kind::ShellAction:
        DoShellAction(event);
        break;
    case Event::Kind::Look:
        DoLook(event.look);
        break;
    }
}

void Desk::ShellLooked(const Wire::SetLook& look)
{
    Event event{Event::Kind::Look, 0};
    event.look = look;
    Queue(event);
}

// The server checked the look (Wire::ValidSetLook): every number is in range.
void Desk::DoLook(const Wire::SetLook& look)
{
    const auto theme = static_cast<UI::ThemeId>(look.theme);
    const auto accent = static_cast<UI::AccentId>(look.accent);
    if (theme != m_theme_id || accent != m_accent_id)
    {
        SetTheme(theme, accent);
    }
    const Wm::ButtonLayout layout = (look.flags & Wire::LookButtonsRight) != 0
                                        ? Wm::ButtonLayout::Right
                                        : Wm::ButtonLayout::Left;
    if (layout != m_layout)
    {
        SetLayout(layout);
    }
    if (look.workspace_count != m_manager.WorkspaceCount())
    {
        SetWorkspaceCount(look.workspace_count);
    }
    const bool reduce = (look.flags & Wire::LookReduceMotion) != 0;
    if (reduce != m_animator.ReduceMotion())
    {
        SetMotion(reduce, m_hold_ms);
    }
    m_look = look;
    m_look_pending = true;
}

bool Desk::TakeLook(Wire::SetLook* look)
{
    if (!m_look_pending)
    {
        return false;
    }
    m_look_pending = false;
    *look = m_look;
    return true;
}

void Desk::WindowRaiseRequested(SurfaceId surface)
{
    Event event{Event::Kind::ShellAction, surface};
    event.action = Wire::ActionActivate;
    Queue(event);
}

void Desk::ShellActed(const Wire::ShellAction& action)
{
    Event event{Event::Kind::ShellAction, action.window};
    event.action = action.action;
    event.app = action.app;
    event.value = action.value;
    Queue(event);
}

bool Desk::AccessWindows(std::vector<AccessWindow>* windows) const
{
    windows->clear();
    std::vector<Wm::WindowInfo> infos;
    m_manager.Infos(&infos);
    for (auto info = infos.rbegin(); info != infos.rend(); ++info)
    {
        AccessWindow window;
        window.surface = info->id;
        window.focused = info->focused;
        window.hidden = !info->visible;
        window.frame = info->frame;
        const auto button = [&](Wm::Part part)
        {
            const Wm::Rectangle inside =
                Wm::ButtonRect(part, {info->frame.width, info->frame.height}, m_manager.GetStyle());
            return Wm::Rectangle{UI::Saturate(static_cast<int64_t>(info->frame.x) + inside.x),
                                 UI::Saturate(static_cast<int64_t>(info->frame.y) + inside.y),
                                 inside.width, inside.height};
        };
        window.close = button(Wm::Part::Close);
        window.minimize = button(Wm::Part::Minimize);
        window.maximize = button(Wm::Part::Maximize);
        windows->push_back(window);
    }
    return true;
}

bool Desk::ViewOpen() const
{
    return m_switcher.IsOpen() || m_overview.IsOpen() || m_menu.IsOpen();
}

Wm::Rectangle Desk::FlightTarget(SurfaceId window) const
{
    Graphics::Rectangle icon;
    if (m_server->IconRectOf(m_server->ClientOf(window), &icon))
    {
        return icon;
    }
    return DockRect();
}

// What the shell asked of the windows. A window or an app that is gone does nothing (the shell's
// list may be a step behind); while a grab or a view is on only Close acts (M42 1.5).
void Desk::DoShellAction(const Event& event)
{
    const SurfaceId window = event.surface;
    const bool busy = m_grab.active || m_overview_grab.active || ViewOpen();
    if (busy && event.action != Wire::ActionClose)
    {
        return;
    }
    // A view opened under the curtain would be the first thing on the desk after the unlock.
    if (m_server->Closed() &&
        (event.action == Wire::ActionSwitcher || event.action == Wire::ActionOverview ||
         event.action == Wire::ActionWindowMenu))
    {
        return;
    }
    Wm::WindowInfo info;
    const bool known = Find(window) != nullptr && m_manager.Info(window, &info);
    switch (event.action)
    {
    case Wire::ActionActivate:
        if (known)
        {
            if (info.workspace != m_manager.Workspace())
            {
                SetWorkspace(info.workspace);
            }
            GoToWindow(window);
        }
        break;
    case Wire::ActionMinimize:
        if (known && m_manager.Minimize(window))
        {
            m_server->EndPopups(window);
            m_dirty = true;
            m_refresh = true;
        }
        break;
    case Wire::ActionRestore:
        if (known)
        {
            Restore(window);
        }
        break;
    case Wire::ActionClose:
        if (known)
        {
            CloseWindow(window);
        }
        break;
    case Wire::ActionSnap:
        if (known)
        {
            SnapKey(window, static_cast<Wm::Zone>(event.value));
        }
        break;
    case Wire::ActionMoveToWorkspace:
        if (known)
        {
            MoveToWorkspace(window, event.value);
        }
        break;
    case Wire::ActionSetWorkspace:
        SetWorkspace(event.value);
        break;
    case Wire::ActionSetWorkspaceCount:
        SetWorkspaceCount(event.value);
        break;
    case Wire::ActionRemoveWorkspace:
        RemoveWorkspace(event.value);
        break;
    case Wire::ActionShowDesktop:
        m_manager.ShowDesktop();
        m_server->EndPopups(0);
        m_dirty = true;
        m_refresh = true;
        break;
    case Wire::ActionSwitcher:
        OpenSwitcher(false, false);
        break;
    case Wire::ActionOverview:
        OpenOverview();
        break;
    case Wire::ActionWindowMenu:
        if (known)
        {
            OpenMenu(window, false);
        }
        break;
    case Wire::ActionHideApp:
    {
        std::vector<SurfaceId> windows;
        m_server->WindowsOf(event.app, &windows);
        for (const SurfaceId hidden : windows)
        {
            Entry* entry = Find(hidden);
            if (entry != nullptr && !entry->minimized)
            {
                entry->quiet_minimize = true;
            }
            if (m_manager.Minimize(hidden))
            {
                m_server->EndPopups(hidden);
                m_dirty = true;
                m_refresh = true;
            }
        }
        break;
    }
    default:
        break;
    }
}

void Desk::OnMapped(const Event& event)
{
    const SurfaceId id = event.surface;
    // The window may be gone again by now: its Unmapped event follows.
    if (Find(id) != nullptr || !m_server->IsMapped(id) || m_server->RoleOf(id) != Wire::RoleWindow)
    {
        return;
    }
    auto created = std::make_unique<Entry>();
    Entry* entry = created.get();
    entry->id = id;
    entry->content = m_server->NodeOf(id);
    entry->buffer = {static_cast<int32_t>(std::min<uint32_t>(event.width, Wire::MaxBufferSide)),
                     static_cast<int32_t>(std::min<uint32_t>(event.height, Wire::MaxBufferSide))};
    entry->argb = m_server->ArgbOf(id);
    entry->title = m_server->TitleOf(id);
    entry->app = m_server->AppIdOf(id);
    const Wm::Size wanted = Wm::FrameSize(entry->buffer, m_manager.GetStyle());
    // With a shell, a window that may not take the focus opens just below the focused one, as one
    // that maps during a grab or a view does (M42 1.4).
    const bool was_held = m_manager.Held();
    const bool takes_focus = m_server->FocusOnMap(id, m_manager.Focused());
    m_manager.SetHold(was_held || !takes_focus);
    const bool opened = m_manager.Open(id, wanted);
    m_manager.SetHold(was_held);
    if (!opened)
    {
        // More windows than the policy keeps (the protocol's limits make it impossible): the
        // window is left hidden.
        m_scene->SetVisible(entry->content, false);
        return;
    }
    m_manager.SetLimits(id, LimitsOf(id));
    {
        // The frame the policy gave may be a cut of the buffer's own; the client is asked for it.
        Wm::WindowInfo placed;
        if (m_manager.Info(id, &placed))
        {
            const Wm::FrameStyle style = m_manager.GetStyle();
            const Wm::Size frame{placed.frame.width, placed.frame.height};
            entry->resize.Start(frame, frame != Wm::NaturalFrame(entry->buffer, style),
                                Wm::CapRequest(Wm::ContentSize(frame, style)), m_now);
        }
    }
    entry->shadow = m_scene->Add(Layer::Normal);
    entry->frame = m_scene->Add(Layer::Normal);
    m_entries[id] = std::move(created);
    TakeFullscreen(entry);
    Follow(entry);
    if (m_shown)
    {
        if ((m_transitions & TransitionOpen) != 0)
        {
            m_opened.push_back(id);
        }
        if ((m_transitions & TransitionPointer) != 0)
        {
            m_spinner.Start(m_now);
        }
    }
    m_dirty = true;
    m_refresh = true;
    if (m_log != nullptr)
    {
        Wm::WindowInfo info;
        if (m_manager.Info(id, &info))
        {
            const Wm::Rectangle area =
                Wm::ContentRect({info.frame.width, info.frame.height}, m_manager.GetStyle());
            m_log->WindowMapped(id, info.frame.x + area.x, info.frame.y + area.y,
                                static_cast<uint32_t>(area.width),
                                static_cast<uint32_t>(area.height));
        }
    }
}

void Desk::OnCommitted(const Event& event)
{
    Entry* entry = Find(event.surface);
    if (entry == nullptr)
    {
        return;
    }
    const Wm::Size buffer{
        static_cast<int32_t>(std::min<uint32_t>(event.width, Wire::MaxBufferSide)),
        static_cast<int32_t>(std::min<uint32_t>(event.height, Wire::MaxBufferSide))};
    const bool argb = m_server->ArgbOf(entry->id);
    const bool resized = !(buffer == entry->buffer);
    if (resized || argb != entry->argb)
    {
        m_dirty = true;
    }
    entry->buffer = buffer;
    entry->argb = argb;
    Wm::WindowInfo info;
    if (!m_manager.Info(entry->id, &info))
    {
        return;
    }
    if (entry->fullscreen)
    {
        // The buffer is the output's; the policy's frame stays what it was before the state.
        m_dirty = true;
        return;
    }
    // The frame the buffer makes by itself, as far as the policy lets a window go: a buffer larger
    // than the work area is clipped, not shown at its own size.
    const Wm::FrameStyle style = m_manager.GetStyle();
    const Wm::Size natural =
        Wm::ClampFrameSize(Wm::NaturalFrame(buffer, style),
                           {Wm::MinimumFrame(style), {INT32_MAX, INT32_MAX}}, m_manager.GetArea());
    if (entry->resize.Pending())
    {
        // A commit with or without a buffer answers the request when its serial reaches it; any
        // other only shows its size (design 1.5 rules 2 and 4).
        const Wm::ResizeTracker::Outcome outcome =
            entry->resize.Commit(event.serial, natural, info.visible, m_now);
        m_dirty = true;
        if (outcome.resolved && m_record_answers && m_answers.size() < MaxResizeAnswers)
        {
            m_answers.push_back(outcome.asked_at);
        }
        if (outcome.resolved && !outcome.resend && info.zone == Wm::Zone::None)
        {
            AdoptAnswer(entry, info);
        }
        return;
    }
    if (!resized || info.zone != Wm::Zone::None)
    {
        return;
    }
    // A floating window with no request waiting takes the size its client commits (rule 7).
    const Wm::Rectangle wanted = WantedFrame(*entry, info);
    if (m_manager.SetFrame(entry->id, {wanted.x, wanted.y, natural.width, natural.height}))
    {
        Wm::WindowInfo now;
        if (m_manager.Info(entry->id, &now))
        {
            if (m_grab.active && m_grab.window == entry->id)
            {
                m_grab.rectangle.width = now.frame.width;
                m_grab.rectangle.height = now.frame.height;
            }
            entry->resize.Adopt({now.frame.width, now.frame.height});
        }
    }
}

void Desk::AdoptAnswer(Entry* entry, const Wm::WindowInfo& info)
{
    const Wm::Rectangle wanted = WantedFrame(*entry, info);
    const Wm::Size shown = entry->resize.Shown();
    const Wm::Rectangle answer = entry->resize.Anchored(wanted);
    if (m_grab.active && m_grab.window == entry->id)
    {
        m_grab.rectangle = answer;
        entry->resize.Adopt(shown);
        return;
    }
    if (m_manager.SetFrame(entry->id, answer))
    {
        Wm::WindowInfo now;
        if (m_manager.Info(entry->id, &now))
        {
            entry->resize.Adopt({now.frame.width, now.frame.height});
        }
    }
}

// Design 1.5. Level-triggered: each settle compares what the policy wants with what the window
// asked its client for, so a zone, a handle, an output change and a theme all go the same way.
bool Desk::ReconcileAll()
{
    bool changed = false;
    for (auto& entry : m_entries)
    {
        changed = Reconcile(entry.second.get()) || changed;
    }
    return changed;
}

Wm::ResizeAnchor Desk::AnchorOf(SurfaceId window) const
{
    return m_grab.active && m_grab.window == window ? m_grab.anchor : Wm::ResizeAnchor{};
}

bool Desk::Reconcile(Entry* entry)
{
    Wm::WindowInfo info;
    if (!m_manager.Info(entry->id, &info))
    {
        return false;
    }
    bool changed = false;
    if (!info.visible && entry->resize.Waiting())
    {
        // A window that is not on the screen does not wait (rule 8).
        entry->resize.Force();
        changed = true;
    }
    if (entry->fullscreen)
    {
        // The output's size is not the policy's frame, which waits for the state to end.
        return SendConfigure(entry, info) || changed;
    }
    const Wm::FrameStyle style = m_manager.GetStyle();
    const Wm::Rectangle wanted = WantedFrame(*entry, info);
    const Wm::Size size{wanted.width, wanted.height};
    if (!(size == entry->resize.Wanted()))
    {
        // No request when the client's own buffer already is that size.
        const bool request = !(size == Wm::NaturalFrame(entry->buffer, style));
        entry->resize.Want(size, request, Wm::CapRequest(Wm::ContentSize(size, style)),
                           AnchorOf(entry->id), info.visible, m_now);
        changed = true;
    }
    return SendConfigure(entry, info) || changed;
}

// Rules 9 and 10: the size is the pending request's, or the zone's, else 0x0 (the client's
// choice, which a change of focus must not undo); a state change is a Configure of its own.
bool Desk::SendConfigure(Entry* entry, const Wm::WindowInfo& info)
{
    uint32_t state = info.focused ? Wire::StateFocused : 0;
    state |= info.zone == Wm::Zone::Max ? Wire::StateMaximized : 0;
    state |= info.zone != Wm::Zone::None ? Wire::StateSnapped : 0;
    state |= entry->fullscreen ? Wire::StateFullscreen : 0;
    Wm::Size size{0, 0};
    if (entry->fullscreen)
    {
        size = m_manager.GetOutput();
    }
    else if (entry->resize.Pending())
    {
        size = entry->resize.Content();
    }
    else if (info.zone != Wm::Zone::None)
    {
        size = Wm::CapRequest(
            Wm::ContentSize({info.frame.width, info.frame.height}, m_manager.GetStyle()));
    }
    const bool sized = size.width > 0 && size.height > 0;
    if (!entry->resize.Unsent() && state == entry->sent_state &&
        (!sized || size == entry->sent_size))
    {
        return false;
    }
    const uint32_t serial =
        m_server->Configure(entry->id, sized ? static_cast<uint32_t>(size.width) : 0,
                            sized ? static_cast<uint32_t>(size.height) : 0, state);
    if (serial == 0)
    {
        return false;
    }
    entry->sent_state = state;
    entry->sent_size = sized ? size : Wm::Size{0, 0};
    entry->resize.Sent(serial);
    return false;
}

void Desk::OnChanged(const Event& event)
{
    Entry* entry = Find(event.surface);
    if (entry == nullptr)
    {
        return;
    }
    entry->title = m_server->TitleOf(entry->id);
    m_manager.SetLimits(entry->id, LimitsOf(entry->id));
    TakeFullscreen(entry);
    m_dirty = true;
}

void Desk::OnUnmapped(const Event& event)
{
    Entry* entry = Find(event.surface);
    if (entry == nullptr)
    {
        return;
    }
    const SurfaceId id = entry->id;
    if (m_grab.active && m_grab.window == id)
    {
        m_grab = Grab();
        m_manager.SetHold(false);
        m_cancel_grab = true;
    }
    if (m_hover_window == id)
    {
        m_hover_window = 0;
        m_hover_part = Wm::Part::None;
    }
    m_scene->Remove(entry->shadow);
    m_scene->Remove(entry->frame);
    m_manager.Remove(id);
    m_order.erase(std::remove(m_order.begin(), m_order.end(), id), m_order.end());
    m_entries.erase(id);
    SwitcherRemove(id);
    if (m_fade_pending && m_fade_window == id)
    {
        Wm::Timeline fade;
        fade.name = "close";
        fade.duration = CloseFadeMs;
        fade.from.opacity = 255;
        fade.to.opacity = 0;
        m_fade_pending = false;
        m_fade_window = 0;
        RunFade(fade);
    }
    m_dirty = true;
    m_refresh = true;
    if (m_log != nullptr)
    {
        m_log->WindowUnmapped(id);
    }
}

// The seat's host

SurfaceId Desk::SurfaceAt(int32_t x, int32_t y)
{
    if (m_server->Closed())
    {
        return m_server->SurfaceAt(x, y);
    }
    if (InMenu(x, y) || InSwitcher(x, y) || InOverview(x, y))
    {
        return 0;
    }
    const SurfaceId top = m_server->SurfaceAt(x, y);
    const uint32_t role = top != 0 ? m_server->RoleOf(top) : 0;
    // A layer above the windows is the shell's bar, dock, popover or notice; the desktop's icons
    // are below them, and the scene already puts a window over those.
    if (top != 0 && (role == Wire::RolePopup ||
                     (role == Wire::RoleLayer && m_server->LayerKindOf(top) != Wire::LayerDesktop)))
    {
        return top;
    }
    const Wm::Hit hit = m_manager.At(x, y);
    if (hit.window != 0 && hit.part == Wm::Part::Content && Find(hit.window) != nullptr &&
        m_server->IsMapped(hit.window))
    {
        return hit.window;
    }
    return role == Wire::RoleLayer ? top : 0;
}

SurfaceId Desk::WindowAt(int32_t x, int32_t y)
{
    const Wm::Hit hit = m_manager.At(x, y);
    return hit.window != 0 && Find(hit.window) != nullptr ? hit.window : 0;
}

bool Desk::SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y)
{
    return m_server->SurfaceOrigin(surface, x, y);
}

void Desk::PointerEnter(SurfaceId surface, int32_t x, int32_t y)
{
    m_pointer_surface = surface;
    m_hover_shape = UI::PointerId::Arrow;
    if (m_hover_window != 0)
    {
        m_hover_window = 0;
        m_hover_part = Wm::Part::None;
        m_dirty = true;
    }
    m_server->SendPointerEnter(surface, x, y);
}

void Desk::PointerLeave(SurfaceId surface)
{
    if (m_pointer_surface == surface)
    {
        m_pointer_surface = 0;
    }
    m_server->SendPointerLeave(surface);
}

void Desk::PointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms)
{
    m_server->SendPointerMotion(surface, x, y, time_ms);
}

void Desk::PointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                         uint32_t modifiers)
{
    m_server->SendPointerButton(surface, button, pressed, time_ms, modifiers);
    if (!pressed)
    {
        m_server->DragButtonReleased(button);
    }
}

void Desk::PointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical, uint32_t time_ms)
{
    m_server->SendPointerScroll(surface, horizontal, vertical, time_ms);
}

void Desk::KeyEnter(SurfaceId surface, uint32_t modifiers)
{
    m_server->SendKeyEnter(surface, modifiers);
}

void Desk::KeyLeave(SurfaceId surface)
{
    m_server->SendKeyLeave(surface);
}

void Desk::Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers, uint32_t time_ms)
{
    m_server->SendKey(surface, code, kind, modifiers, time_ms);
}

PressResult Desk::ModalPress(int32_t x, int32_t y, SurfaceId modal)
{
    const SurfaceId under = SurfaceAt(x, y);
    const bool inside = under == modal || (under != 0 && m_server->PopupOwnerOf(under) == modal);
    if (!inside)
    {
        // Swallowed; a dismissable one (Quill) also ends.
        m_server->EndTooltips();
        m_server->EndLayers(LayerEnd::Modals);
        return {PressAction::Swallow, false, 0};
    }
    if (m_server->DismissPopups(under))
    {
        return {PressAction::Swallow, false, 0};
    }
    return {PressAction::Deliver, false, 0};
}

PressResult Desk::Press(int32_t x, int32_t y, uint32_t button, uint32_t modifiers, uint32_t time_ms)
{
    m_time = time_ms;
    if (m_server->Closed())
    {
        // Only the lock's layers and their popups hear a press; any other goes nowhere.
        const SurfaceId under = SurfaceAt(x, y);
        if (m_server->DismissPopups(under) || under == 0)
        {
            return {PressAction::Swallow, false, 0};
        }
        return {PressAction::Deliver, false, 0};
    }
    if (const SurfaceId modal = m_server->ModalLayer(); modal != 0)
    {
        return ModalPress(x, y, modal);
    }
    if (m_switcher.IsOpen())
    {
        // A press on an item chooses it, one outside cancels, and none goes to a client.
        if (!InSwitcher(x, y))
        {
            CloseSwitcher();
        }
        else
        {
            const Wm::Rectangle box = m_switcher.Box();
            const int item = m_switcher.ItemAt(x - box.x, y - box.y);
            if (item >= 0 && m_switcher.Select(item))
            {
                CommitSwitcher();
            }
        }
        return {PressAction::Swallow, false, 0};
    }
    if (InOverview(x, y))
    {
        return OverviewPress(x, y, button);
    }
    if (m_menu.IsOpen())
    {
        // A press outside closes the menu and goes nowhere; one on a row is its choice.
        if (InMenu(x, y))
        {
            MenuPress(x, y);
        }
        else
        {
            CloseMenu();
        }
        return {PressAction::Swallow, false, 0};
    }
    const Click previous = m_click;
    m_click = Click();
    const SurfaceId under = SurfaceAt(x, y);
    // A press elsewhere than on the layer that was given the keyboard, or on its popup, returns it.
    if (const SurfaceId held = m_server->ShellFocusLayer();
        held != 0 && under != held && !(under != 0 && m_server->PopupOwnerOf(under) == held))
    {
        m_server->ReturnShellFocus();
    }
    if (m_server->DismissPopups(under))
    {
        return {PressAction::Swallow, false, 0};
    }
    // The shell's own surfaces take a press without moving the windows' focus (1.3).
    if (under != 0 && m_server->RoleOf(under) == Wire::RoleLayer)
    {
        return {PressAction::Deliver, false, 0};
    }
    SurfaceId window = 0;
    if (under != 0 && m_server->RoleOf(under) == Wire::RolePopup)
    {
        window = m_server->PopupOwnerOf(under);
        // A popup of a layer is the shell's own, whatever the windows' focus is.
        if (m_server->RoleOf(window) == Wire::RoleLayer)
        {
            return {PressAction::Deliver, false, 0};
        }
    }
    else
    {
        window = m_manager.At(x, y).window;
    }
    // A press on the desktop changes nothing but tells the shell, which may have a menu for it.
    if (window == 0 || !m_manager.Focus(window))
    {
        if (window == 0 && under == 0)
        {
            m_server->SendBackgroundPress(x, y, button, modifiers);
        }
        return {PressAction::Swallow, false, 0};
    }
    m_dirty = true;
    m_refresh = true;
    const Wm::Hit hit = m_manager.At(x, y);
    if (button == BTN_LEFT && !m_super_held && under == 0 && hit.window == window &&
        IsButton(hit.part))
    {
        Wm::WindowInfo info;
        if (m_manager.Info(window, &info))
        {
            m_grab.active = true;
            m_grab.window = window;
            m_grab.part = hit.part;
            m_grab.shown = true;
            m_grab.last_x = x;
            m_grab.last_y = y;
            // The frame stays where it is: it is what Follow and FrameOf show during any grab.
            m_grab.rectangle = info.frame;
            m_manager.SetHold(true);
            return {PressAction::Grab, true, window};
        }
    }
    if (button == BTN_LEFT && !m_super_held && under == 0 && hit.window == window &&
        Wm::IsHandle(hit.part))
    {
        StartResizeGrab(window, hit.part, x, y);
        return {PressAction::Grab, true, window};
    }
    if (button == BTN_LEFT && !m_super_held && under == 0 && hit.window == window &&
        hit.part == Wm::Part::Title)
    {
        Wm::WindowInfo info;
        if (m_manager.Info(window, &info))
        {
            StartTitleGrab(window, info, x, y);
            m_grab.double_click =
                previous.valid && previous.window == window &&
                Wm::DoubleClick(previous.time, previous.x, previous.y, time_ms, x, y, m_scale);
            // A third press starts a new pair.
            if (!m_grab.double_click)
            {
                m_click = {true, window, time_ms, x, y};
            }
            return {PressAction::Grab, true, window};
        }
    }
    // The window over the whole screen is not moved by the pointer.
    if (button == BTN_LEFT && m_super_held && window != m_manager.Cover())
    {
        Wm::WindowInfo info;
        if (m_manager.Info(window, &info))
        {
            m_grab.active = true;
            m_grab.window = window;
            m_grab.part = Wm::Part::None;
            m_grab.shown = false;
            m_grab.last_x = x;
            m_grab.last_y = y;
            m_grab.rectangle = info.frame;
            m_manager.SetHold(true);
            return {PressAction::Grab, true, window};
        }
    }
    return {under != 0 ? PressAction::Deliver : PressAction::Swallow, true, window};
}

void Desk::StartTitleGrab(SurfaceId window, const Wm::WindowInfo& info, int32_t x, int32_t y)
{
    m_grab = Grab();
    m_grab.active = true;
    m_grab.window = window;
    m_grab.part = Wm::Part::Title;
    m_grab.press_x = x;
    m_grab.press_y = y;
    m_grab.last_x = x;
    m_grab.last_y = y;
    m_grab.offset_x = UI::Saturate(static_cast<int64_t>(x) - info.frame.x);
    m_grab.offset_y = UI::Saturate(static_cast<int64_t>(y) - info.frame.y);
    m_grab.rectangle = info.frame;
    m_manager.SetHold(true);
}

// A press alone changes nothing: a window in a zone leaves it, at the zone's rectangle, with the
// first motion that changes the frame (DragHandle), so a click on a handle keeps what a restore
// gives back.
void Desk::StartResizeGrab(SurfaceId window, Wm::Part part, int32_t x, int32_t y)
{
    Wm::WindowInfo info;
    if (!m_manager.Info(window, &info))
    {
        return;
    }
    m_grab = Grab();
    m_grab.active = true;
    m_grab.window = window;
    m_grab.part = part;
    // The grab's own end (FinishGrab, CheckGrab) is the move's.
    m_grab.moving = true;
    m_grab.press_x = x;
    m_grab.press_y = y;
    m_grab.last_x = x;
    m_grab.last_y = y;
    m_grab.start = info.frame;
    m_grab.rectangle = info.frame;
    const bool west =
        part == Wm::Part::West || part == Wm::Part::NorthWest || part == Wm::Part::SouthWest;
    const bool north =
        part == Wm::Part::North || part == Wm::Part::NorthWest || part == Wm::Part::NorthEast;
    m_grab.anchor = {west ? 1000 : 0, north ? 1000 : 0};
    m_manager.SetHold(true);
    m_click = Click();
    m_dirty = true;
}

void Desk::DragHandle(int32_t x, int32_t y)
{
    const Wm::Rectangle frame = Wm::Resize(
        m_grab.part, m_grab.start, UI::Saturate(static_cast<int64_t>(x) - m_grab.press_x),
        UI::Saturate(static_cast<int64_t>(y) - m_grab.press_y), m_manager.Limits(m_grab.window),
        m_manager.GetArea(), m_scale);
    if (!SameRectangle(frame, m_grab.rectangle))
    {
        if (!m_grab.floated)
        {
            m_grab.floated = true;
            m_manager.Float(m_grab.window);
        }
        m_grab.rectangle = frame;
        m_dirty = true;
    }
}

void Desk::DragTitle(int32_t x, int32_t y)
{
    const SurfaceId window = m_grab.window;
    if (!m_grab.moving)
    {
        if (!Wm::MoveStarted(UI::Saturate(static_cast<int64_t>(x) - m_grab.press_x),
                             UI::Saturate(static_cast<int64_t>(y) - m_grab.press_y), m_scale))
        {
            return;
        }
        m_grab.moving = true;
        m_grab.double_click = false;
        m_click = Click();
        Wm::WindowInfo info;
        if (m_manager.Info(window, &info) && info.zone != Wm::Zone::None)
        {
            // The window leaves its zone under the pointer, at the floating size.
            m_manager.SetSnap(window, Wm::Zone::None);
            m_server->EndPopups(window);
            Wm::WindowInfo now;
            if (m_manager.Info(window, &now))
            {
                m_grab.rectangle =
                    Wm::LeaveZone(now.frame, info.frame, m_grab.press_x, x, y, m_scale);
                // The shown frame, the zone's size until the client has drawn the floating one,
                // is as far across the pointer as the press was.
                const int64_t across = int64_t{m_grab.press_x} - info.frame.x;
                m_grab.anchor.x = info.frame.width > 0
                                      ? static_cast<int32_t>(std::clamp<int64_t>(
                                            across * 1000 / info.frame.width, 0, 1000))
                                      : 0;
                m_grab.offset_x = UI::Saturate(static_cast<int64_t>(x) - m_grab.rectangle.x);
                m_grab.offset_y = UI::Saturate(static_cast<int64_t>(y) - m_grab.rectangle.y);
            }
        }
    }
    m_grab.rectangle = Wm::MovedFrame(m_grab.rectangle, m_grab.offset_x, m_grab.offset_y, x, y,
                                      m_manager.GetArea());
    m_grab.zone = (m_look.flags & Wire::LookNoSnapping) != 0
                      ? Wm::Zone::None
                      : Wm::DetectZone(x, y, m_manager.GetArea(), m_scale);
    m_dirty = true;
}

void Desk::EndTitleGrab(bool cancelled)
{
    const SurfaceId window = m_grab.window;
    const bool toggle = m_grab.double_click && !m_grab.moving && !cancelled;
    if (m_grab.moving)
    {
        FinishGrab(cancelled ? Wm::Zone::None : m_grab.zone);
    }
    else
    {
        m_grab = Grab();
        m_manager.SetHold(false);
        m_dirty = true;
        m_refresh = true;
    }
    if (toggle && m_manager.Contains(window) && m_manager.SetSnap(window, Wm::Zone::Max))
    {
        m_server->EndPopups(window);
    }
}

void Desk::CheckGrab()
{
    if (!m_grab.active)
    {
        return;
    }
    Wm::WindowInfo info;
    if (m_manager.Info(m_grab.window, &info) && info.visible)
    {
        return;
    }
    if (m_grab.moving)
    {
        FinishGrab();
    }
    else
    {
        m_grab = Grab();
        m_manager.SetHold(false);
    }
    m_cancel_grab = true;
    m_dirty = true;
    m_refresh = true;
}

void Desk::GrabMotion(int32_t x, int32_t y, uint32_t time_ms)
{
    if (m_server->DragGrabbing())
    {
        m_time = time_ms;
        m_pointer_x = x;
        m_pointer_y = y;
        m_server->DragOver(DragTargetAt(x, y), x, y, m_modifiers);
        return;
    }
    m_time = time_ms;
    if (m_overview_grab.active)
    {
        OverviewMotion(x, y);
        return;
    }
    if (!m_grab.active)
    {
        return;
    }
    if (m_grab.part == Wm::Part::Title)
    {
        DragTitle(x, y);
        return;
    }
    if (Wm::IsHandle(m_grab.part))
    {
        DragHandle(x, y);
        return;
    }
    if (m_grab.part != Wm::Part::None)
    {
        m_grab.last_x = x;
        m_grab.last_y = y;
        const Wm::Hit hit = m_manager.At(x, y);
        const bool on = hit.window == m_grab.window && hit.part == m_grab.part;
        if (on != m_grab.shown)
        {
            m_grab.shown = on;
            m_dirty = true;
        }
        return;
    }
    m_grab.rectangle.x = UI::Saturate(static_cast<int64_t>(m_grab.rectangle.x) + x - m_grab.last_x);
    m_grab.rectangle.y = UI::Saturate(static_cast<int64_t>(m_grab.rectangle.y) + y - m_grab.last_y);
    m_grab.last_x = x;
    m_grab.last_y = y;
    m_dirty = true;
}

void Desk::CloseWindow(SurfaceId window)
{
    m_server->RequestClose(window);
    if (m_log != nullptr)
    {
        m_log->WindowCloseRequested(window);
    }
}

void Desk::PressButton(SurfaceId window, Wm::Part part)
{
    switch (part)
    {
    case Wm::Part::Close:
        CloseWindow(window);
        break;
    case Wm::Part::Minimize:
        if (m_manager.Minimize(window))
        {
            m_server->EndPopups(window);
        }
        break;
    case Wm::Part::Maximize:
        if (m_manager.SetSnap(window, Wm::Zone::Max))
        {
            m_server->EndPopups(window);
        }
        break;
    case Wm::Part::Menu:
        OpenMenu(window, false);
        break;
    default:
        break;
    }
    m_dirty = true;
    m_refresh = true;
}

void Desk::FinishGrab(Wm::Zone zone)
{
    const SurfaceId window = m_grab.window;
    const Wm::Rectangle rectangle = m_grab.rectangle;
    m_grab = Grab();
    m_manager.SetHold(false);
    if (zone != Wm::Zone::None && m_manager.SetSnap(window, zone))
    {
        // The rectangle the drag began with is the one a restore gives back (I5).
        m_server->EndPopups(window);
    }
    else
    {
        // Outside a grab every window can be reached (I4).
        m_manager.SetFrame(window, rectangle);
    }
    m_dirty = true;
    m_refresh = true;
}

void Desk::FollowPreview()
{
    const Wm::Zone zone = PreviewZone();
    if (zone == Wm::Zone::None)
    {
        if (m_preview_moving)
        {
            m_preview_moving = false;
            std::vector<Wm::Step> ended;
            m_animator.End(PreviewOwner, &ended);
        }
        if (m_preview.Shown())
        {
            m_preview.Hide(*m_scene, m_preview_node);
        }
        return;
    }
    if (m_preview_node == 0)
    {
        m_preview_node = m_scene->Add(Layer::Effect);
    }
    const Wm::Rectangle target = Wm::ZoneRect(zone, m_manager.GetArea());
    if (m_preview.Shown() && SameRectangle(target, m_preview_target))
    {
        if (!m_preview_moving)
        {
            m_preview.Show(*m_scene, m_preview_node, m_preview_shown, m_theme, m_scale);
        }
        return;
    }
    // The edges of a preview that is already up move to the new zone; one that appears does not.
    const bool move = m_preview.Shown();
    const Wm::Rectangle from = m_preview_shown;
    m_preview_target = target;
    if (m_preview_moving)
    {
        m_preview_moving = false;
        std::vector<Wm::Step> ended;
        m_animator.End(PreviewOwner, &ended);
    }
    if (move && (m_transitions & TransitionPreview) != 0 && m_shown)
    {
        Wm::Timeline timeline;
        timeline.name = "preview";
        timeline.curve = Wm::Curve::Preview;
        timeline.duration = PreviewMoveMs;
        timeline.from.rectangle = from;
        timeline.to.rectangle = target;
        if (m_animator.Start(PreviewOwner, timeline, m_now) != 0)
        {
            ++m_started;
            m_preview_moving = true;
            return;
        }
    }
    m_preview_shown = target;
    m_preview.Show(*m_scene, m_preview_node, target, m_theme, m_scale);
}

void Desk::SnapKey(SurfaceId window, Wm::Zone zone)
{
    Wm::WindowInfo before;
    Wm::WindowInfo after;
    if (!m_manager.Info(window, &before) || !m_manager.SetSnap(window, zone) ||
        !m_manager.Info(window, &after) || after.zone == before.zone)
    {
        return;
    }
    m_server->EndPopups(window);
    if (m_menu.IsOpen() && m_menu.Window() == window)
    {
        CloseMenu();
    }
    m_dirty = true;
    m_refresh = true;
}

void Desk::GrabEnd(bool cancelled, uint32_t time_ms)
{
    m_time = time_ms;
    if (m_server->DragGrabbing())
    {
        m_server->DragGrabEnded(cancelled, DragTargetAt(m_pointer_x, m_pointer_y), m_pointer_x,
                                m_pointer_y, m_modifiers);
        return;
    }
    if (m_overview_grab.active)
    {
        OverviewRelease(cancelled);
        return;
    }
    if (!m_grab.active)
    {
        return;
    }
    if (m_grab.part == Wm::Part::Title)
    {
        EndTitleGrab(cancelled);
        return;
    }
    if (Wm::IsHandle(m_grab.part))
    {
        FinishGrab();
        return;
    }
    if (m_grab.part != Wm::Part::None)
    {
        const SurfaceId window = m_grab.window;
        const Wm::Part part = m_grab.part;
        const bool released_on_it = m_grab.shown && !cancelled;
        m_grab = Grab();
        m_manager.SetHold(false);
        m_dirty = true;
        m_refresh = true;
        if (released_on_it && m_manager.Contains(window))
        {
            PressButton(window, part);
        }
        return;
    }
    FinishGrab();
}

void Desk::Hover(int32_t x, int32_t y)
{
    // The seat asks where the pointer is only when it is over no surface.
    m_pointer_surface = 0;
    if (m_server->Closed())
    {
        m_hover_shape = UI::PointerId::Arrow;
        return;
    }
    if (m_switcher.IsOpen())
    {
        const bool moved = x != m_switcher_pointer_x || y != m_switcher_pointer_y;
        m_switcher_pointer_x = x;
        m_switcher_pointer_y = y;
        if (InSwitcher(x, y))
        {
            const Wm::Rectangle box = m_switcher.Box();
            const int item = m_switcher.ItemAt(x - box.x, y - box.y);
            if (moved && item >= 0 && item != m_switcher.Selected())
            {
                m_switcher.Select(item);
            }
            m_hover_shape = UI::PointerId::Arrow;
            if (m_hover_window != 0)
            {
                m_hover_window = 0;
                m_hover_part = Wm::Part::None;
                m_dirty = true;
            }
            return;
        }
    }
    if (InOverview(x, y))
    {
        m_hover_shape = UI::PointerId::Arrow;
        if (m_hover_window != 0)
        {
            m_hover_window = 0;
            m_hover_part = Wm::Part::None;
            m_dirty = true;
        }
        return;
    }
    const bool moved = m_menu.IsOpen() && (x != m_menu_pointer_x || y != m_menu_pointer_y);
    if (m_menu.IsOpen())
    {
        m_menu_pointer_x = x;
        m_menu_pointer_y = y;
    }
    if (InMenu(x, y))
    {
        const int row = m_menu.ItemAt(y - m_menu_box.y);
        if (moved && row >= 0 && row != m_menu.Selected())
        {
            m_menu.Select(row);
            m_menu_dirty = true;
        }
        m_hover_shape = UI::PointerId::Arrow;
        if (m_hover_window != 0)
        {
            m_hover_window = 0;
            m_hover_part = Wm::Part::None;
            m_dirty = true;
        }
        return;
    }
    const Wm::Hit hit = m_manager.At(x, y);
    m_hover_shape = ShapeOf(hit.window != 0 ? hit.part : Wm::Part::None);
    const bool button = hit.window != 0 && IsButton(hit.part);
    const SurfaceId window = button ? hit.window : 0;
    const Wm::Part part = button ? hit.part : Wm::Part::None;
    if (window != m_hover_window || part != m_hover_part)
    {
        m_hover_window = window;
        m_hover_part = part;
        m_dirty = true;
    }
}

bool Desk::TakeKey(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time_ms)
{
    m_time = time_ms;
    const Wm::Shortcut shortcut = Wm::LookupShortcut(code, modifiers, m_super_held);
    if (m_server->CurrentDrag().Active())
    {
        if (code == CodeEscape)
        {
            if (kind == KeyKind::Press)
            {
                m_server->CancelDrag(DragReason::Escape);
            }
            return true;
        }
        if (shortcut == Wm::Shortcut::Overview || shortcut == Wm::Shortcut::WindowMenu)
        {
            return true;
        }
    }
    if (m_server->Closed())
    {
        return TakeClosedKey(shortcut, kind);
    }
    if (shortcut == Wm::Shortcut::Lock)
    {
        m_server->EndTooltips();
        if (kind == KeyKind::Press)
        {
            m_server->CloseForLock();
        }
        return true;
    }
    // The compositor's own key, whatever is open: it makes `desktop` end a shell that still
    // answers.
    if (shortcut == Wm::Shortcut::EndShell)
    {
        m_server->EndTooltips();
        if (kind == KeyKind::Press)
        {
            m_server->ReportShellStuck();
        }
        return true;
    }
    uint32_t shortcut_id = 0;
    uint32_t shortcut_flags = 0;
    if (m_super_held && m_server->MatchShortcut(code, Wm::ModifiersBesideSuper(modifiers),
                                                &shortcut_id, &shortcut_flags))
    {
        return TakeRegistered(shortcut_id, shortcut_flags, kind, time_ms);
    }
    // Print stands for Super+Shift+3 and Shift+Print for Super+Shift+4.
    // Not ModifiersBesideSuper: without Super it drops Control and Alt.
    if (const uint32_t held = modifiers & ~Wm::KeyModCapsLock;
        code == CodePrint && (held == 0 || held == Wm::KeyModShift) &&
        m_server->MatchShortcut(held == 0 ? CodeDigit3 : CodeDigit4, Wm::KeyModShift, &shortcut_id,
                                &shortcut_flags))
    {
        return TakeRegistered(shortcut_id, shortcut_flags, kind, time_ms);
    }
    // A dialog takes and ignores the whole table; its other keys go to it, as the keyboard owner.
    if (const SurfaceId modal = m_server->ModalLayer();
        modal != 0 && (m_server->LayerFlagsOf(modal) & Wire::LayerDismissable) == 0)
    {
        if (shortcut == Wm::Shortcut::None)
        {
            return false;
        }
        m_server->EndTooltips();
        return true;
    }
    if (m_switcher.IsOpen())
    {
        return SwitcherKey(code, kind, modifiers);
    }
    if (shortcut == Wm::Shortcut::None && m_overview.IsOpen())
    {
        return OverviewKey(code, kind, modifiers);
    }
    if (shortcut == Wm::Shortcut::None)
    {
        // The open menu takes every key but the table's.
        if (!m_menu.IsOpen())
        {
            return false;
        }
        m_server->EndTooltips();
        if (kind != KeyKind::Release)
        {
            MenuKey(code, kind);
        }
        return true;
    }
    m_server->EndTooltips();
    // Repeats and releases are taken and do nothing; so is every key of the table during a grab,
    // but a workspace key in a title drag.
    if (kind != KeyKind::Press)
    {
        return true;
    }
    if (m_grab.active)
    {
        if (shortcut == Wm::Shortcut::SwitchWorkspace && m_grab.part == Wm::Part::Title)
        {
            CarryToWorkspace(Wm::WorkspaceOfKey(code));
        }
        return true;
    }
    // Tab, Grave, O, F5 and the digits open or change a view: what a press on the shell's popovers
    // and Quill would end by itself ends first, and then the key acts.
    if (shortcut == Wm::Shortcut::Overview || shortcut == Wm::Shortcut::Switcher ||
        shortcut == Wm::Shortcut::WindowMenu || shortcut == Wm::Shortcut::SwitchWorkspace ||
        shortcut == Wm::Shortcut::WorkspaceBack || shortcut == Wm::Shortcut::WorkspaceForward)
    {
        EndShellLayers();
    }
    else if (Wm::ActsOnWindow(shortcut) && LayerHasKeyboard())
    {
        return true;
    }
    if (shortcut == Wm::Shortcut::Overview)
    {
        ToggleOverview();
        return true;
    }
    // The open overview takes the table's keys but the digits, O, Tab and Grave.
    if (m_overview.IsOpen() && shortcut != Wm::Shortcut::SwitchWorkspace &&
        shortcut != Wm::Shortcut::WorkspaceBack && shortcut != Wm::Shortcut::WorkspaceForward &&
        shortcut != Wm::Shortcut::Switcher)
    {
        return true;
    }
    if (shortcut == Wm::Shortcut::SwitchWorkspace)
    {
        SetWorkspace(Wm::WorkspaceOfKey(code));
        return true;
    }
    if (shortcut == Wm::Shortcut::WorkspaceBack || shortcut == Wm::Shortcut::WorkspaceForward)
    {
        StepWorkspace(shortcut == Wm::Shortcut::WorkspaceForward ? 1 : -1);
        return true;
    }
    if (shortcut == Wm::Shortcut::Switcher)
    {
        OpenSwitcher((modifiers & Wm::KeyModShift) != 0, true);
        return true;
    }
    const SurfaceId focused = m_manager.Focused();
    if (focused == 0)
    {
        return true;
    }
    Wm::WindowInfo info;
    const bool zoned = m_manager.Info(focused, &info) && info.zone != Wm::Zone::None;
    if (shortcut == Wm::Shortcut::SnapLeft)
    {
        SnapKey(focused, Wm::Zone::Left);
    }
    else if (shortcut == Wm::Shortcut::SnapRight)
    {
        SnapKey(focused, Wm::Zone::Right);
    }
    else if (shortcut == Wm::Shortcut::SnapUp)
    {
        SnapKey(focused, Wm::Zone::Max);
    }
    else if (shortcut == Wm::Shortcut::RestoreOrMinimize && zoned)
    {
        SnapKey(focused, Wm::Zone::None);
    }
    else if (shortcut == Wm::Shortcut::Minimize || shortcut == Wm::Shortcut::RestoreOrMinimize)
    {
        if (m_manager.Minimize(focused))
        {
            m_server->EndPopups(focused);
            m_dirty = true;
            m_refresh = true;
        }
    }
    else if (shortcut == Wm::Shortcut::Close)
    {
        CloseWindow(focused);
    }
    else if (shortcut == Wm::Shortcut::WindowMenu)
    {
        const bool was_open = m_menu.IsOpen();
        CloseMenu();
        if (!was_open)
        {
            OpenMenu(focused, true);
        }
    }
    return true;
}

// Neither table of M40 and M42 is consulted: a key that is not the compositor's own goes to the
// lock's layer, the one place a key can go.
bool Desk::TakeClosedKey(Wm::Shortcut shortcut, KeyKind kind)
{
    if (shortcut == Wm::Shortcut::EndShell)
    {
        if (kind == KeyKind::Press)
        {
            m_server->ReportShellStuck();
        }
        return true;
    }
    return shortcut == Wm::Shortcut::Lock;
}

// A key the shell registered is taken as a key of the table is: the press goes to the shell once,
// the repeats and the release go nowhere. Nothing is sent during a grab, in a view, or under a
// dialog the registration did not name (M42 1.4, 4).
bool Desk::TakeRegistered(uint32_t id, uint32_t flags, KeyKind kind, uint32_t time_ms)
{
    m_server->EndTooltips();
    if (kind != KeyKind::Press || m_grab.active || m_overview_grab.active || m_switcher.IsOpen() ||
        m_overview.IsOpen())
    {
        return true;
    }
    if (const SurfaceId modal = m_server->ModalLayer();
        modal != 0 && (m_server->LayerFlagsOf(modal) & Wire::LayerDismissable) == 0 &&
        (flags & Wire::ShortcutInDialog) == 0)
    {
        return true;
    }
    CloseMenu();
    m_server->SendShortcut(id, time_ms);
    return true;
}

// The window menu

bool Desk::InMenu(int32_t x, int32_t y) const
{
    return m_menu.IsOpen() && x >= m_menu_box.x && y >= m_menu_box.y &&
           static_cast<int64_t>(x) < static_cast<int64_t>(m_menu_box.x) + m_menu_box.width &&
           static_cast<int64_t>(y) < static_cast<int64_t>(m_menu_box.y) + m_menu_box.height;
}

void Desk::OpenMenu(SurfaceId window, bool keyboard)
{
    Wm::WindowInfo info;
    if (!m_manager.Info(window, &info) || !info.visible || Find(window) == nullptr)
    {
        return;
    }
    CloseMenu();
    // A menu over a popup would hide part of it; popups end when the menu opens (design 1.4).
    m_server->EndPopups(0);
    EndShellLayers();
    Wm::MenuContext context;
    context.zone = info.zone;
    context.workspace = info.workspace;
    context.workspace_count = m_manager.WorkspaceCount();
    context.unresponsive = m_server->SurfaceUnresponsive(window);
    m_menu.Open(window, context, keyboard, m_manager.GetOutput());
    m_menu_sync = true;
    // A window that maps while the menu is open goes below the focused one.
    m_manager.SetHold(true);
    const Wm::Rectangle button =
        Wm::ButtonRect(Wm::Part::Menu, {info.frame.width, info.frame.height}, m_manager.GetStyle());
    const Wm::Rectangle anchor{UI::Saturate(static_cast<int64_t>(info.frame.x) + button.x),
                               UI::Saturate(static_cast<int64_t>(info.frame.y) + button.y),
                               button.width, button.height};
    m_menu_box = m_menu.Place(anchor, MenuWidth(m_menu.Items(), m_scale), Applied().top);
    m_menu_dirty = true;
    m_refresh = true;
}

void Desk::CloseMenu()
{
    if (!m_menu.IsOpen())
    {
        return;
    }
    m_menu.Close();
    if (!m_grab.active)
    {
        m_manager.SetHold(false);
    }
    m_menu_box = {0, 0, 0, 0};
    m_menu_dirty = true;
    m_refresh = true;
}

void Desk::CheckMenu()
{
    if (!m_menu.IsOpen())
    {
        return;
    }
    Wm::WindowInfo info;
    const SurfaceId window = m_menu.Window();
    if (Find(window) == nullptr || !m_manager.Info(window, &info) || !info.visible ||
        m_manager.Focused() != window)
    {
        CloseMenu();
    }
}

void Desk::MenuPress(int32_t, int32_t y)
{
    const int row = m_menu.ItemAt(y - m_menu_box.y);
    if (row < 0)
    {
        return;
    }
    ChooseMenu(m_menu.ChoiceOf(row), m_menu.Window());
}

void Desk::MenuKey(uint16_t code, KeyKind kind)
{
    switch (code)
    {
    case CodeDown:
        m_menu.Next();
        break;
    case CodeUp:
        m_menu.Previous();
        break;
    case CodeHome:
        m_menu.First();
        break;
    case CodeEnd:
        m_menu.Last();
        break;
    case CodeEnter:
    case CodeKeypadEnter:
    case CodeSpace:
        // A held key does not choose twice, and the menu is gone after the first.
        if (kind == KeyKind::Press)
        {
            ChooseMenu(m_menu.Choice(), m_menu.Window());
        }
        return;
    case CodeEscape:
        CloseMenu();
        return;
    default:
        return;
    }
    m_menu_dirty = true;
}

void Desk::ChooseMenu(const Wm::MenuChoice& choice, SurfaceId window)
{
    CloseMenu();
    if (choice.action == Wm::MenuAction::None || !m_manager.Contains(window))
    {
        return;
    }
    switch (choice.action)
    {
    case Wm::MenuAction::Minimize:
        if (m_manager.Minimize(window))
        {
            m_server->EndPopups(window);
        }
        break;
    case Wm::MenuAction::Snap:
        if (m_manager.SetSnap(window, choice.zone))
        {
            m_server->EndPopups(window);
        }
        break;
    case Wm::MenuAction::MoveToWorkspace:
        MoveToWorkspace(window, choice.workspace);
        break;
    case Wm::MenuAction::Close:
        CloseWindow(window);
        break;
    case Wm::MenuAction::ForceQuit:
        m_force_quits.push_back(window);
        break;
    case Wm::MenuAction::None:
        break;
    }
    m_dirty = true;
    m_refresh = true;
}

void Desk::FollowMenu()
{
    if (!m_menu.IsOpen())
    {
        if (m_menu_node != 0)
        {
            m_menu_view.Hide(*m_scene, m_menu_node);
        }
        return;
    }
    if (m_menu_node == 0)
    {
        m_menu_node = m_scene->Add(Layer::Top);
    }
    const MenuLook look = MakeMenuLook(m_menu, m_menu_box.width, m_theme);
    m_menu_view.Apply(*m_scene, m_menu_node, m_menu_box.x, m_menu_box.y, look);
    m_refresh = true;
}

void Desk::ModifiersChanged(uint32_t modifiers, bool super_held)
{
    m_modifiers = modifiers;
    m_super_held = super_held;
    // The release of the key that opened the switcher commits it.
    if (!super_held && m_switcher.Held())
    {
        CommitSwitcher();
    }
}

void Desk::InputReset()
{
    // The release of Super that follows is not the user's: the switcher is cancelled, not
    // committed (the prototype's `blur` commits it).
    CloseSwitcher();
}

// The switcher

bool Desk::SwitcherOpen() const
{
    return m_switcher.IsOpen();
}

const Wm::Switcher& Desk::GetSwitcher() const
{
    return m_switcher;
}

Wm::Rectangle Desk::SwitcherBox() const
{
    return m_switcher.IsOpen() ? m_switcher.Box() : Wm::Rectangle{0, 0, 0, 0};
}

NodeId Desk::SwitcherNodeOf() const
{
    return m_switcher_node;
}

bool Desk::InSwitcher(int32_t x, int32_t y) const
{
    if (!m_switcher.IsOpen())
    {
        return false;
    }
    const Wm::Rectangle box = m_switcher.Box();
    return x >= box.x && y >= box.y &&
           static_cast<int64_t>(x) < static_cast<int64_t>(box.x) + box.width &&
           static_cast<int64_t>(y) < static_cast<int64_t>(box.y) + box.height;
}

std::vector<SwitcherEntry> Desk::SwitcherEntries() const
{
    std::vector<SwitcherEntry> entries;
    for (const uint32_t window : m_switcher.Windows())
    {
        SwitcherEntry entry;
        entry.window = window;
        const Entry* found = Find(window);
        Wm::WindowInfo info;
        if (found != nullptr && m_manager.Info(window, &info))
        {
            entry.minimized = info.minimized;
            entry.name = found->title.empty() ? found->app : found->title;
            entry.app = found->app;
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

void Desk::LayoutSwitcher()
{
    m_switcher.Place(SwitcherSizes(SwitcherEntries(), m_thumbnails, m_scale),
                     m_manager.GetOutput());
}

bool Desk::OpenSwitcher(bool back, bool held)
{
    if (m_switcher.IsOpen())
    {
        m_switcher.Step(back);
        m_refresh = true;
        return true;
    }
    std::vector<uint32_t> windows;
    const uint32_t workspace = m_manager.Workspace();
    for (const Wm::WindowId window : m_manager.Stack())
    {
        Wm::WindowInfo info;
        if (Find(window) != nullptr && m_manager.Info(window, &info) && info.workspace == workspace)
        {
            windows.push_back(window);
        }
    }
    CloseMenu();
    EndOverview(false);
    if (!m_switcher.Open(windows, back, held))
    {
        return false;
    }
    // A switcher over a popup would hide part of it; popups end when it opens (design 1.4).
    m_server->EndPopups(0);
    EndShellLayers();
    m_switcher_shown = true;
    m_switcher_sync = true;
    m_switcher_fade_in = true;
    m_manager.SetHold(true);
    std::vector<ThumbnailWant> wants;
    wants.reserve(windows.size());
    for (const uint32_t window : windows)
    {
        wants.push_back(
            {window,
             {Wm::Px(Wm::SwitcherThumbWidth, m_scale), Wm::Px(Wm::SwitcherThumbHeight, m_scale)}});
    }
    SetThumbnails(wants);
    LayoutSwitcher();
    m_refresh = true;
    return true;
}

void Desk::CloseSwitcher()
{
    EndSwitcher(true);
}

void Desk::EndSwitcher(bool fade)
{
    if (!m_switcher_shown)
    {
        return;
    }
    // The picture goes before the model does: the fade is a snapshot of the node as it is.
    if (fade && m_switcher_rect.width > 0)
    {
        FadePanel(m_switcher_node, m_switcher_rect, false, SwitcherFadeMs, "switcher");
    }
    m_switcher_shown = false;
    m_switcher_fade_in = false;
    m_switcher_rect = {0, 0, 0, 0};
    m_switcher.Close();
    if (!m_grab.active && !m_menu.IsOpen() && !m_overview.IsOpen())
    {
        m_manager.SetHold(false);
    }
    if (m_switcher_node != 0)
    {
        m_switcher_view.Hide(*m_scene, m_switcher_node);
    }
    SetThumbnails({});
    m_refresh = true;
}

bool Desk::CommitSwitcher()
{
    if (!m_switcher.IsOpen())
    {
        return false;
    }
    const uint32_t window = m_switcher.SelectedWindow();
    CloseSwitcher();
    if (window != 0)
    {
        // Also when the chosen window already had the windows' focus.
        m_server->ReturnShellFocus();
        GoToWindow(window);
    }
    return true;
}

void Desk::GoToWindow(SurfaceId window)
{
    Wm::WindowInfo info;
    if (!m_manager.Info(window, &info))
    {
        return;
    }
    if (info.minimized)
    {
        Restore(window);
    }
    else if (m_manager.Focus(window))
    {
        m_dirty = true;
        m_refresh = true;
    }
}

void Desk::SwitcherRemove(SurfaceId window)
{
    if (!m_switcher.IsOpen() || !m_switcher.Remove(window))
    {
        return;
    }
    if (!m_switcher.IsOpen())
    {
        CloseSwitcher();
        return;
    }
    std::vector<ThumbnailWant> wants;
    for (const uint32_t remaining : m_switcher.Windows())
    {
        wants.push_back(
            {remaining,
             {Wm::Px(Wm::SwitcherThumbWidth, m_scale), Wm::Px(Wm::SwitcherThumbHeight, m_scale)}});
    }
    SetThumbnails(wants);
    m_refresh = true;
}

void Desk::CheckSwitcher()
{
    if (!m_switcher.IsOpen())
    {
        return;
    }
    const uint32_t workspace = m_manager.Workspace();
    const std::vector<uint32_t> windows = m_switcher.Windows();
    for (const uint32_t window : windows)
    {
        Wm::WindowInfo info;
        if (Find(window) == nullptr || !m_manager.Info(window, &info) ||
            info.workspace != workspace)
        {
            SwitcherRemove(window);
        }
    }
}

void Desk::FollowSwitcher()
{
    if (!m_switcher.IsOpen())
    {
        return;
    }
    LayoutSwitcher();
    if (m_switcher_node == 0)
    {
        m_switcher_node = m_scene->Add(Layer::Top);
    }
    const Wm::Rectangle box = m_switcher.Box();
    const SwitcherLook look =
        MakeSwitcherLook(m_switcher, SwitcherEntries(), m_theme, &m_thumbnails);
    if (m_switcher_view.Apply(*m_scene, m_switcher_node, box.x, box.y, look))
    {
        m_refresh = true;
    }
    const Graphics::Rectangle bounds = SwitcherNodeRectangle(look);
    m_switcher_rect = {UI::Saturate(static_cast<int64_t>(box.x) + bounds.x),
                       UI::Saturate(static_cast<int64_t>(box.y) + bounds.y), bounds.width,
                       bounds.height};
    if (m_switcher_fade_in)
    {
        m_switcher_fade_in = false;
        FadePanel(m_switcher_node, m_switcher_rect, true, SwitcherFadeMs, "switcher");
    }
    if (m_panel_veil == m_switcher_node)
    {
        m_scene->SetVisible(m_switcher_node, false);
    }
}

bool Desk::SwitcherKey(uint16_t code, KeyKind kind, uint32_t modifiers)
{
    m_server->EndTooltips();
    const bool press = kind == KeyKind::Press;
    const bool step = kind != KeyKind::Release;
    if (Wm::LookupShortcut(code, modifiers, m_super_held) == Wm::Shortcut::Switcher)
    {
        if (step)
        {
            m_switcher.Step((modifiers & Wm::KeyModShift) != 0);
            m_refresh = true;
        }
        return true;
    }
    switch (code)
    {
    case CodeLeft:
    case CodeRight:
        if (step)
        {
            m_switcher.Step(code == CodeLeft);
        }
        break;
    case CodeEnter:
    case CodeKeypadEnter:
        if (press)
        {
            CommitSwitcher();
        }
        break;
    case CodeEscape:
        if (press)
        {
            CloseSwitcher();
        }
        break;
    default:
        break;
    }
    return true;
}

// Panels

void Desk::FadePanel(NodeId node, const Graphics::Rectangle& rectangle, bool in, int64_t duration,
                     const char* name)
{
    if ((m_transitions & TransitionPanel) == 0 || !m_shown || m_animator.ReduceMotion() ||
        node == 0)
    {
        return;
    }
    EndFadeTransition();
    const Wm::Size output = m_manager.GetOutput();
    if (!m_fade.Capture(*m_scene, {node}, rectangle, output.width, output.height))
    {
        return;
    }
    Wm::Timeline timeline;
    timeline.name = name;
    timeline.duration = duration;
    timeline.from.opacity = in ? 0 : 255;
    timeline.to.opacity = in ? 255 : 0;
    if (!RunFade(timeline))
    {
        return;
    }
    if (in)
    {
        m_panel_veil = node;
        m_scene->SetVisible(node, false);
    }
}

// The overview

bool Desk::OverviewOpen() const
{
    return m_overview.IsOpen();
}

const Wm::Overview& Desk::GetOverview() const
{
    return m_overview;
}

NodeId Desk::OverviewNodeOf() const
{
    return m_overview_node;
}

bool Desk::InOverview(int32_t x, int32_t y) const
{
    if (!m_overview.IsOpen() || !m_overview.Placed())
    {
        return false;
    }
    const Wm::Rectangle panel = m_overview.Plan().panel;
    return x >= panel.x && y >= panel.y &&
           static_cast<int64_t>(x) < static_cast<int64_t>(panel.x) + panel.width &&
           static_cast<int64_t>(y) < static_cast<int64_t>(panel.y) + panel.height;
}

std::vector<OverviewEntry> Desk::OverviewEntries() const
{
    std::vector<OverviewEntry> entries;
    for (const uint32_t window : m_overview.Windows())
    {
        OverviewEntry entry;
        entry.window = window;
        const Entry* found = Find(window);
        Wm::WindowInfo info;
        if (found != nullptr && m_manager.Info(window, &info))
        {
            entry.minimized = info.minimized;
            entry.name = found->title.empty() ? found->app : found->title;
            entry.app = found->app;
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::vector<std::vector<OverviewSpaceWindow>> Desk::OverviewSpaces() const
{
    std::vector<std::vector<OverviewSpaceWindow>> spaces(m_manager.WorkspaceCount());
    const std::vector<Wm::WindowId> stack = m_manager.Stack();
    for (size_t index = stack.size(); index > 0; --index)
    {
        const Entry* entry = Find(stack[index - 1]);
        Wm::WindowInfo info;
        if (entry == nullptr || !m_manager.Info(entry->id, &info) || info.minimized ||
            info.workspace == 0 || info.workspace > spaces.size())
        {
            continue;
        }
        spaces[info.workspace - 1].push_back({ShownFrame(*entry, info), entry->app});
    }
    return spaces;
}

void Desk::LayoutOverview()
{
    const uint32_t workspace = m_manager.Workspace();
    std::vector<uint32_t> windows;
    for (const auto& entry : m_entries)
    {
        Wm::WindowInfo info;
        if (m_manager.Info(entry.first, &info) && info.workspace == workspace)
        {
            windows.push_back(entry.first);
        }
    }
    Wm::OverviewConfig config;
    config.output = m_manager.GetOutput();
    config.top = Applied().top;
    config.workspaces = m_manager.WorkspaceCount();
    config.current = workspace;
    config.add_label_width = OverviewAddLabelWidth(m_scale);
    config.scale = m_scale;
    m_overview.SetWindows(windows);
    m_overview.Configure(config);
    const Wm::Size box = m_overview.ThumbnailBox();
    std::vector<ThumbnailWant> wants;
    wants.reserve(windows.size());
    for (const uint32_t window : windows)
    {
        wants.push_back({window, box});
    }
    const bool same = wants.size() == m_thumbnail_wants.size() &&
                      std::equal(wants.begin(), wants.end(), m_thumbnail_wants.begin(),
                                 [](const ThumbnailWant& a, const ThumbnailWant& b)
                                 {
                                     return a.window == b.window && a.box.width == b.box.width &&
                                            a.box.height == b.box.height;
                                 });
    if (!same)
    {
        SetThumbnails(wants);
    }
    m_overview.Place(OverviewSizes(OverviewEntries(), m_thumbnails, box, m_scale));
}

bool Desk::OpenOverview()
{
    if (m_overview.IsOpen())
    {
        return false;
    }
    CloseMenu();
    EndSwitcher(false);
    // An overview over a popup would hide part of it; popups end when it opens (design 1.4).
    m_server->EndPopups(0);
    EndShellLayers();
    m_overview.Open();
    m_overview_shown = true;
    m_overview_fade_in = true;
    m_manager.SetHold(true);
    LayoutOverview();
    m_refresh = true;
    return true;
}

void Desk::CloseOverview()
{
    EndOverview(true);
}

void Desk::ToggleOverview()
{
    if (m_overview.IsOpen())
    {
        CloseOverview();
    }
    else
    {
        OpenOverview();
    }
}

void Desk::EndOverview(bool fade)
{
    if (!m_overview_shown)
    {
        return;
    }
    if (fade && m_overview_rect.width > 0)
    {
        FadePanel(m_overview_node, m_overview_rect, false, OverviewOutMs, "overview");
    }
    CancelOverviewGrab();
    m_overview_shown = false;
    m_overview_fade_in = false;
    m_overview_rect = {0, 0, 0, 0};
    m_overview.Close();
    if (!m_grab.active && !m_menu.IsOpen() && !m_switcher.IsOpen())
    {
        m_manager.SetHold(false);
    }
    if (m_overview_node != 0)
    {
        m_overview_view.Hide(*m_scene, m_overview_node);
    }
    SetThumbnails({});
    m_refresh = true;
}

void Desk::FollowOverview()
{
    if (!m_overview.IsOpen())
    {
        return;
    }
    LayoutOverview();
    FollowOverviewPointer();
    if (m_overview_node == 0)
    {
        m_overview_node = m_scene->Add(Layer::Top);
    }
    const Wm::Rectangle panel = m_overview.Plan().panel;
    const OverviewLook look =
        MakeOverviewLook(m_overview, OverviewEntries(), OverviewSpaces(), m_theme, &m_thumbnails);
    if (m_overview_view.Apply(*m_scene, m_overview_node, panel.x, panel.y, look))
    {
        m_refresh = true;
    }
    m_overview_rect = panel;
    if (m_overview_fade_in)
    {
        m_overview_fade_in = false;
        FadePanel(m_overview_node, m_overview_rect, true, OverviewInMs, "overview");
    }
    if (m_panel_veil == m_overview_node)
    {
        m_scene->SetVisible(m_overview_node, false);
    }
}

Wm::OverviewTarget Desk::OverviewTargetAt(int32_t x, int32_t y) const
{
    if (!InOverview(x, y))
    {
        return {};
    }
    const Wm::Rectangle panel = m_overview.Plan().panel;
    return m_overview.TargetAt(x - panel.x, y - panel.y);
}

void Desk::FollowOverviewPointer()
{
    if (m_overview_grab.active || !m_overview.Placed())
    {
        return;
    }
    m_overview.SetHover(m_pointer_seen ? OverviewTargetAt(m_pointer_x, m_pointer_y)
                                       : Wm::OverviewTarget());
}

PressResult Desk::OverviewPress(int32_t x, int32_t y, uint32_t button)
{
    if (button != BTN_LEFT)
    {
        return {PressAction::Swallow, false, 0};
    }
    const Wm::OverviewPlan& plan = m_overview.Plan();
    const Wm::OverviewTarget target = m_overview.TargetAt(x - plan.panel.x, y - plan.panel.y);
    const int32_t local_y = y - plan.panel.y;
    m_overview_grab = OverviewGrab();
    m_overview_grab.active = true;
    m_overview_grab.target = target;
    m_overview_grab.background = target.kind == Wm::OverviewKind::None && local_y >= plan.main.y &&
                                 local_y < plan.main.y + plan.main.height;
    m_overview_grab.press_x = m_overview_grab.last_x = x;
    m_overview_grab.press_y = m_overview_grab.last_y = y;
    m_overview.SetHover(target);
    m_refresh = true;
    return {PressAction::Grab, false, 0};
}

void Desk::OverviewMotion(int32_t x, int32_t y)
{
    OverviewGrab& grab = m_overview_grab;
    grab.last_x = x;
    grab.last_y = y;
    if (grab.target.kind != Wm::OverviewKind::Window)
    {
        return;
    }
    const Wm::Rectangle panel = m_overview.Plan().panel;
    if (!grab.moving)
    {
        const int64_t dx = int64_t{x} - grab.press_x;
        const int64_t dy = int64_t{y} - grab.press_y;
        if (dx * dx + dy * dy < int64_t{Wm::Px(Wm::OverviewDragDistance, m_scale)} *
                                    Wm::Px(Wm::OverviewDragDistance, m_scale) ||
            !m_overview.BeginDrag(grab.target.id, x - panel.x, y - panel.y))
        {
            return;
        }
        grab.moving = true;
        return;
    }
    m_overview.MoveDrag(x - panel.x, y - panel.y);
}

void Desk::OverviewRelease(bool cancelled)
{
    const OverviewGrab grab = m_overview_grab;
    const uint32_t drop = m_overview.DropWorkspace();
    m_overview_grab = OverviewGrab();
    m_overview.EndDrag();
    m_refresh = true;
    if (cancelled || !m_overview.IsOpen())
    {
        return;
    }
    const Wm::OverviewTarget at = OverviewTargetAt(grab.last_x, grab.last_y);
    switch (grab.target.kind)
    {
    case Wm::OverviewKind::None:
        if (grab.background)
        {
            CloseOverview();
        }
        break;
    case Wm::OverviewKind::Window:
        if (!grab.moving)
        {
            ActivateOverview(grab.target);
        }
        else if (drop != 0 && drop != m_manager.Workspace())
        {
            MoveToWorkspace(grab.target.id, drop);
        }
        break;
    case Wm::OverviewKind::Space:
    case Wm::OverviewKind::Add:
    case Wm::OverviewKind::Close:
    case Wm::OverviewKind::Remove:
        if (at == grab.target)
        {
            ActivateOverview(grab.target);
        }
        break;
    }
}

void Desk::CancelOverviewGrab()
{
    if (!m_overview_grab.active)
    {
        return;
    }
    m_overview_grab = OverviewGrab();
    m_overview.EndDrag();
    m_cancel_grab = true;
    m_refresh = true;
}

void Desk::CheckOverview()
{
    if (!m_overview_grab.active)
    {
        return;
    }
    const OverviewGrab& grab = m_overview_grab;
    if (grab.target.kind != Wm::OverviewKind::Window && grab.target.kind != Wm::OverviewKind::Close)
    {
        return;
    }
    Wm::WindowInfo info;
    if (Find(grab.target.id) == nullptr || !m_manager.Info(grab.target.id, &info) ||
        info.workspace != m_manager.Workspace())
    {
        CancelOverviewGrab();
    }
}

void Desk::ActivateOverview(const Wm::OverviewTarget& target)
{
    switch (target.kind)
    {
    case Wm::OverviewKind::Window:
        CloseOverview();
        GoToWindow(target.id);
        break;
    case Wm::OverviewKind::Space:
        SetWorkspace(target.id);
        break;
    case Wm::OverviewKind::Add:
        if (m_manager.WorkspaceCount() < Wm::Manager::MaximumWorkspaces)
        {
            SetWorkspaceCount(m_manager.WorkspaceCount() + 1);
            m_overview.RevealStripEnd();
        }
        break;
    case Wm::OverviewKind::Close:
        CloseWindow(target.id);
        break;
    case Wm::OverviewKind::Remove:
        RemoveWorkspace(target.id);
        break;
    case Wm::OverviewKind::None:
        break;
    }
}

void Desk::Wheel(int32_t x, int32_t y, int32_t horizontal, int32_t vertical, uint32_t time_ms)
{
    m_time = time_ms;
    if (m_server->Closed() || !InOverview(x, y))
    {
        return;
    }
    const Wm::OverviewPlan& plan = m_overview.Plan();
    if (y - plan.panel.y < plan.strip.y + plan.strip.height)
    {
        // Up and left go back along the strip, as down goes on in the grid.
        m_overview.SetStripScroll(
            UI::Saturate(int64_t{m_overview.StripScroll()} +
                         int64_t{horizontal - vertical} * Wm::Px(Wm::OverviewWheelStep, m_scale)));
    }
    else
    {
        m_overview.SetScroll(
            UI::Saturate(int64_t{m_overview.Scroll()} -
                         int64_t{vertical} * Wm::Px(Wm::OverviewWheelStep, m_scale)));
    }
    m_refresh = true;
}

bool Desk::OverviewKey(uint16_t code, KeyKind kind, uint32_t modifiers)
{
    m_server->EndTooltips();
    if (kind == KeyKind::Release)
    {
        return true;
    }
    if (code == CodeEscape && kind == KeyKind::Press)
    {
        CloseOverview();
        return true;
    }
    if (m_overview_grab.active)
    {
        return true;
    }
    if (code == CodeTab)
    {
        m_overview.StepFocus((modifiers & Wm::KeyModShift) != 0);
        return true;
    }
    if (kind != KeyKind::Press)
    {
        return true;
    }
    const Wm::OverviewTarget focus = m_overview.Focus();
    if (code == CodeEnter || code == CodeKeypadEnter || code == CodeSpace)
    {
        ActivateOverview(focus);
    }
    else if (code == CodeDelete && focus.kind == Wm::OverviewKind::Space)
    {
        RemoveWorkspace(focus.id);
    }
    else if (code == CodeDelete && focus.kind == Wm::OverviewKind::Window)
    {
        CloseWindow(focus.id);
    }
    return true;
}

} // namespace FeatherOS::Desktop
