#include "user/desktop/shell/bar_tracking.h"

#include <algorithm>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

BarTracking::BarTracking(const BarModel& model) : m_model(model) {}

BarMode BarTracking::Mode() const
{
    return m_mode;
}

size_t BarTracking::Item() const
{
    return m_item;
}

bool BarTracking::Set(BarMode mode, size_t item)
{
    if (mode == BarMode::Idle)
    {
        item = NoBarItem;
    }
    const bool changed = mode != m_mode || item != m_item;
    m_mode = mode;
    m_item = item;
    return changed;
}

bool BarTracking::Step(int delta)
{
    const std::vector<size_t> items = m_model.MenuItems();
    if (items.empty())
    {
        return Set(BarMode::Idle, NoBarItem);
    }
    const auto at = std::find(items.begin(), items.end(), m_item);
    const auto count = static_cast<int64_t>(items.size());
    const int64_t from = at == items.end() ? 0 : at - items.begin();
    const int64_t to = ((from + delta) % count + count) % count;
    return Set(m_mode, items[static_cast<size_t>(to)]);
}

bool BarTracking::Press(size_t item)
{
    if (m_model.MenuOf(item) == nullptr)
    {
        return Set(BarMode::Idle, NoBarItem);
    }
    if (m_mode == BarMode::Open && m_item == item)
    {
        return Set(BarMode::Idle, NoBarItem);
    }
    return Set(BarMode::Open, item);
}

bool BarTracking::Hover(size_t item)
{
    if (m_mode != BarMode::Open || m_model.MenuOf(item) == nullptr)
    {
        return false;
    }
    return Set(BarMode::Open, item);
}

bool BarTracking::Focus()
{
    switch (m_mode)
    {
    case BarMode::Idle:
    {
        const std::vector<size_t> items = m_model.MenuItems();
        return !items.empty() && Set(BarMode::Focused, items.front());
    }
    case BarMode::Open:
        return Set(BarMode::Focused, m_item);
    case BarMode::Focused:
        return false;
    }
    return false;
}

bool BarTracking::ToggleFeather()
{
    const std::vector<size_t> items = m_model.MenuItems();
    if (items.empty() || m_model.Items()[items.front()].kind != BarItemKind::Feather)
    {
        return false;
    }
    if (m_mode == BarMode::Open && m_item == items.front())
    {
        return Set(BarMode::Idle, NoBarItem);
    }
    return Set(BarMode::Open, items.front());
}

bool BarTracking::Move(int delta)
{
    return m_mode == BarMode::Focused && Step(delta);
}

bool BarTracking::Edge(bool right)
{
    return m_mode == BarMode::Open && Step(right ? 1 : -1);
}

bool BarTracking::Enter()
{
    return m_mode == BarMode::Focused && Set(BarMode::Open, m_item);
}

bool BarTracking::Leave()
{
    return m_mode == BarMode::Focused && Set(BarMode::Idle, NoBarItem);
}

bool BarTracking::MenuClosed()
{
    return m_mode == BarMode::Open && Set(BarMode::Idle, NoBarItem);
}

bool BarTracking::Reconcile()
{
    if (m_mode == BarMode::Idle)
    {
        return false;
    }
    const std::vector<size_t> items = m_model.MenuItems();
    if (std::find(items.begin(), items.end(), m_item) != items.end())
    {
        return false;
    }
    return Set(BarMode::Idle, NoBarItem);
}

} // namespace FeatherOS::Desktop::Shell
