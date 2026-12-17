#include "user/desktop/wm/manager.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

namespace
{

constexpr size_t NotFound = static_cast<size_t>(-1);

} // namespace

Manager::Manager() = default;

size_t Manager::Find(WindowId window) const
{
    if (window == 0)
    {
        return NotFound;
    }
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        if (m_windows[index].id == window)
        {
            return index;
        }
    }
    return NotFound;
}

bool Manager::VisibleAt(size_t index) const
{
    const Window& window = m_windows[index];
    return window.workspace == m_workspace && !window.minimized;
}

Rectangle Manager::Fit(const Rectangle& rectangle) const
{
    // ClampToArea alone leaves a window lower than ReachableHeight with its title below I4's line.
    return Reachable(ClampToArea(rectangle, m_area), m_area, m_style.scale);
}

Rectangle Manager::FrameAt(size_t index) const
{
    const Window& window = m_windows[index];
    return window.zone == Zone::None ? window.floating : ZoneRect(window.zone, m_area);
}

void Manager::RaiseAt(size_t index)
{
    if (index == 0)
    {
        return;
    }
    const Window window = m_windows[index];
    m_windows.erase(m_windows.begin() + static_cast<std::ptrdiff_t>(index));
    m_windows.insert(m_windows.begin(), window);
}

void Manager::FocusAt(size_t index)
{
    m_focus = m_windows[index].id;
    RaiseAt(index);
}

void Manager::FocusTop()
{
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        if (VisibleAt(index))
        {
            FocusAt(index);
            return;
        }
    }
    m_focus = 0;
}

void Manager::Settle()
{
    const size_t focused = Find(m_focus);
    if (focused == NotFound || !VisibleAt(focused))
    {
        FocusTop();
    }
}

void Manager::SetOutput(Size output, const Reserved& reserved)
{
    m_output = output;
    m_reserved = reserved;
    m_area = Area(output, reserved);
    for (Window& window : m_windows)
    {
        if (window.zone == Zone::None)
        {
            window.floating = Fit(window.floating);
        }
    }
}

void Manager::SetStyle(const FrameStyle& style)
{
    const int64_t change = 2 * (static_cast<int64_t>(BorderOf(style)) - BorderOf(m_style));
    m_style = style;
    for (Window& window : m_windows)
    {
        window.floating.width = UI::Saturate(std::max<int64_t>(0, window.floating.width + change));
        window.floating.height =
            UI::Saturate(std::max<int64_t>(0, window.floating.height + change));
        if (window.zone == Zone::None)
        {
            window.floating = Fit(window.floating);
        }
    }
}

void Manager::SetHold(bool held)
{
    m_held = held;
}

bool Manager::Add(WindowId window, const Rectangle& place)
{
    if (window == 0 || Find(window) != NotFound || m_windows.size() >= MaximumWindows)
    {
        return false;
    }
    const Window added{window, m_workspace, false, Zone::None, Fit(place), {}};
    const size_t focused = m_held ? Find(m_focus) : NotFound;
    if (focused != NotFound)
    {
        m_windows.insert(m_windows.begin() + static_cast<std::ptrdiff_t>(focused) + 1, added);
    }
    else
    {
        m_windows.insert(m_windows.begin(), added);
        m_focus = window;
    }
    Settle();
    return true;
}

bool Manager::Open(WindowId window, Size wanted)
{
    const Size minimum = MinimumFrame(m_style);
    const Size size{std::max(wanted.width, minimum.width), std::max(wanted.height, minimum.height)};
    return Add(window, Place(size, static_cast<uint32_t>(m_windows.size()), m_area, m_style.scale));
}

bool Manager::OpenAt(WindowId window, Size wanted, int32_t x, int32_t y)
{
    const Size minimum = MinimumFrame(m_style);
    const Size size{std::max(wanted.width, minimum.width), std::max(wanted.height, minimum.height)};
    return Add(window, PlaceAt(size, x, y, m_area, m_style.scale));
}

bool Manager::Remove(WindowId window)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    m_windows.erase(m_windows.begin() + static_cast<std::ptrdiff_t>(index));
    if (m_focus == window)
    {
        m_focus = 0;
    }
    if (m_cover == window)
    {
        m_cover = 0;
    }
    Settle();
    return true;
}

bool Manager::SetLimits(WindowId window, const ContentLimits& limits)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    m_windows[index].limits = limits;
    return true;
}

bool Manager::SetFrame(WindowId window, const Rectangle& wanted)
{
    const size_t index = Find(window);
    if (index == NotFound || m_windows[index].zone != Zone::None)
    {
        return false;
    }
    const FrameLimits hard{MinimumFrame(m_style), {INT32_MAX, INT32_MAX}};
    const Size size = ClampFrameSize({wanted.width, wanted.height}, hard, m_area);
    m_windows[index].floating =
        Reachable({wanted.x, wanted.y, size.width, size.height}, m_area, m_style.scale);
    return true;
}

bool Manager::Focus(WindowId window)
{
    const size_t index = Find(window);
    if (index == NotFound || !VisibleAt(index))
    {
        return false;
    }
    FocusAt(index);
    return true;
}

bool Manager::Raise(WindowId window)
{
    const size_t index = Find(window);
    if (index == NotFound || !VisibleAt(index))
    {
        return false;
    }
    RaiseAt(index);
    return true;
}

bool Manager::Activate(WindowId window)
{
    size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    if (m_windows[index].workspace != m_workspace)
    {
        m_workspace = m_windows[index].workspace;
        m_focus = 0;
        FocusTop();
        index = Find(window);
    }
    m_windows[index].minimized = false;
    FocusAt(index);
    return true;
}

bool Manager::Minimize(WindowId window)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    m_windows[index].minimized = true;
    Settle();
    return true;
}

bool Manager::Restore(WindowId window)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    m_windows[index].minimized = false;
    if (VisibleAt(index))
    {
        FocusAt(index);
    }
    Settle();
    return true;
}

void Manager::ShowDesktop()
{
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        if (m_windows[index].workspace == m_workspace)
        {
            m_windows[index].minimized = true;
        }
    }
    Settle();
}

bool Manager::SetSnap(WindowId window, Zone zone)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    Window& target = m_windows[index];
    if (zone == Zone::None || zone == target.zone)
    {
        if (target.zone != Zone::None)
        {
            target.zone = Zone::None;
            const Rectangle& floating = target.floating;
            target.floating =
                Reachable({floating.x, floating.y, std::min(floating.width, m_area.width),
                           std::min(floating.height, m_area.height)},
                          m_area, m_style.scale);
        }
        return true;
    }
    target.zone = zone;
    return true;
}

bool Manager::SetDrawn(WindowId window, const Rectangle* drawn)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    Window& target = m_windows[index];
    target.has_drawn = drawn != nullptr;
    target.drawn = drawn != nullptr ? *drawn : Rectangle{0, 0, 0, 0};
    return true;
}

bool Manager::Float(WindowId window)
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    Window& target = m_windows[index];
    if (target.zone != Zone::None)
    {
        target.floating = ZoneRect(target.zone, m_area);
        target.zone = Zone::None;
    }
    return true;
}

bool Manager::SetWorkspace(uint32_t workspace)
{
    if (workspace == m_workspace || workspace < 1 || workspace > m_workspace_count)
    {
        return false;
    }
    m_workspace = workspace;
    m_focus = 0;
    FocusTop();
    return true;
}

bool Manager::MoveToWorkspace(WindowId window, uint32_t workspace)
{
    const size_t index = Find(window);
    if (index == NotFound || workspace < 1 || workspace > m_workspace_count)
    {
        return false;
    }
    m_windows[index].workspace = workspace;
    Settle();
    return true;
}

void Manager::SetWorkspaceCount(uint32_t count)
{
    m_workspace_count = std::clamp<uint32_t>(count, 1, MaximumWorkspaces);
    for (Window& window : m_windows)
    {
        window.workspace = std::min(window.workspace, m_workspace_count);
    }
    if (m_workspace > m_workspace_count)
    {
        m_workspace = m_workspace_count;
        m_focus = 0;
    }
    Settle();
}

bool Manager::RemoveWorkspace(uint32_t workspace)
{
    if (m_workspace_count <= 1 || workspace < 1 || workspace > m_workspace_count)
    {
        return false;
    }
    const uint32_t neighbour = workspace > 1 ? workspace - 1 : 1;
    const auto renumber = [&](uint32_t number)
    {
        if (number == workspace)
        {
            return neighbour;
        }
        return number > workspace ? number - 1 : number;
    };
    for (Window& window : m_windows)
    {
        window.workspace = renumber(window.workspace);
    }
    --m_workspace_count;
    if (m_workspace == workspace)
    {
        m_focus = 0;
    }
    m_workspace = renumber(m_workspace);
    Settle();
    return true;
}

bool Manager::Contains(WindowId window) const
{
    return Find(window) != NotFound;
}

bool Manager::Info(WindowId window, WindowInfo* info) const
{
    const size_t index = Find(window);
    if (index == NotFound)
    {
        return false;
    }
    if (info != nullptr)
    {
        const Window& source = m_windows[index];
        info->id = source.id;
        info->frame = FrameAt(index);
        info->floating = source.floating;
        info->zone = source.zone;
        info->workspace = source.workspace;
        info->minimized = source.minimized;
        info->focused = source.id == m_focus;
        info->visible = VisibleAt(index);
    }
    return true;
}

void Manager::Infos(std::vector<WindowInfo>* infos) const
{
    infos->clear();
    infos->reserve(m_windows.size());
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        const Window& source = m_windows[index];
        WindowInfo info;
        info.id = source.id;
        info.frame = FrameAt(index);
        info.floating = source.floating;
        info.zone = source.zone;
        info.workspace = source.workspace;
        info.minimized = source.minimized;
        info.focused = source.id == m_focus;
        info.visible = VisibleAt(index);
        infos->push_back(info);
    }
}

size_t Manager::Count() const
{
    return m_windows.size();
}

WindowId Manager::StackAt(size_t index) const
{
    return index < m_windows.size() ? m_windows[index].id : 0;
}

std::vector<WindowId> Manager::Stack() const
{
    std::vector<WindowId> stack;
    stack.reserve(m_windows.size());
    for (const Window& window : m_windows)
    {
        stack.push_back(window.id);
    }
    return stack;
}

WindowId Manager::Focused() const
{
    return m_focus;
}

uint32_t Manager::Workspace() const
{
    return m_workspace;
}

uint32_t Manager::WorkspaceCount() const
{
    return m_workspace_count;
}

const Rectangle& Manager::GetArea() const
{
    return m_area;
}

Size Manager::GetOutput() const
{
    return m_output;
}

const FrameStyle& Manager::GetStyle() const
{
    return m_style;
}

bool Manager::Held() const
{
    return m_held;
}

FrameLimits Manager::Limits(WindowId window) const
{
    const size_t index = Find(window);
    return LimitsOf(index == NotFound ? ContentLimits{} : m_windows[index].limits, m_style, m_area);
}

void Manager::SetCover(WindowId window)
{
    m_cover = window;
}

WindowId Manager::Cover() const
{
    return m_cover;
}

Hit Manager::At(int32_t x, int32_t y) const
{
    if (m_cover != 0 && m_cover == m_focus && x >= 0 && y >= 0 && x < m_output.width &&
        y < m_output.height)
    {
        const size_t covering = Find(m_cover);
        if (covering != NotFound && VisibleAt(covering))
        {
            return {m_cover, Part::Content};
        }
    }
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        if (!VisibleAt(index))
        {
            continue;
        }
        const Rectangle frame =
            m_windows[index].has_drawn ? m_windows[index].drawn : FrameAt(index);
        const Part part = PartAt(UI::Saturate(static_cast<int64_t>(x) - frame.x),
                                 UI::Saturate(static_cast<int64_t>(y) - frame.y),
                                 {frame.width, frame.height}, m_style);
        if (part != Part::None)
        {
            return {m_windows[index].id, part};
        }
    }
    return {};
}

} // namespace FeatherOS::Desktop::Wm
