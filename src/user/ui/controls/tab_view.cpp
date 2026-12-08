#include "tab_view.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

class TabPanelBox final : public Widget
{
public:
    TabPanelBox(std::string_view name, std::unique_ptr<Widget> page)
    {
        SetRole(Role::TabPanel);
        SetLabel(std::string(name));
        m_page = &Add(std::move(page));
    }

    Widget* Page() const
    {
        return m_page;
    }

    Size Measure(int32_t available_width) override
    {
        return m_page->Measure(available_width);
    }

    void Arrange(const Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        m_page->Arrange({0, 0, bounds.width, bounds.height});
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

private:
    Widget* m_page;
};

} // namespace

TabView::TabView()
{
    auto bar = std::make_unique<TabBar>();
    m_bar = bar.get();
    m_bar->SetOnChanged(
        [this](size_t index)
        {
            ShowSelected();
            if (m_on_changed)
            {
                const std::function<void(size_t)> callback = m_on_changed;
                callback(index);
            }
        });
    Add(std::move(bar));
}

size_t TabView::AddTab(std::string_view text, std::unique_ptr<Widget> page)
{
    const size_t index = m_bar->AddTab(text);
    auto panel = std::make_unique<TabPanelBox>(text, std::move(page));
    m_panels.push_back(panel.get());
    Add(std::move(panel));
    ShowSelected();
    InvalidateLayout();
    return index;
}

size_t TabView::TabCount() const
{
    return m_panels.size();
}

Widget* TabView::PageAt(size_t index) const
{
    return index < m_panels.size() ? static_cast<TabPanelBox*>(m_panels[index])->Page() : nullptr;
}

TabBar& TabView::Bar() const
{
    return *m_bar;
}

size_t TabView::Selected() const
{
    return m_bar->Selected();
}

void TabView::SetSelected(size_t index)
{
    m_bar->SetSelected(index);
    ShowSelected();
}

TabPosition TabView::Position() const
{
    return m_bar->Position();
}

void TabView::SetPosition(TabPosition position)
{
    m_bar->SetPosition(position);
    InvalidateLayout();
}

void TabView::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

void TabView::ShowSelected()
{
    for (size_t index = 0; index < m_panels.size(); ++index)
    {
        m_panels[index]->SetVisible(index == m_bar->Selected());
    }
}

Size TabView::Measure(int32_t available_width)
{
    const bool vertical = Position() == TabPosition::Left || Position() == TabPosition::Right;
    const Size bar = m_bar->Measure(vertical ? Unbounded : available_width);
    const int32_t page_width = available_width == Unbounded
                                   ? Unbounded
                                   : std::max(0, available_width - (vertical ? bar.width : 0));
    Size pages{0, 0};
    for (Widget* panel : m_panels)
    {
        const Size size = panel->Measure(page_width);
        pages.width = std::max(pages.width, size.width);
        pages.height = std::max(pages.height, size.height);
    }
    if (vertical)
    {
        return {Saturate(int64_t{bar.width} + pages.width), std::max(bar.height, pages.height)};
    }
    return {std::max(bar.width, pages.width), Saturate(int64_t{bar.height} + pages.height)};
}

void TabView::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const Size bar = m_bar->Measure(Unbounded);
    Rectangle bar_area;
    Rectangle pages;
    switch (Position())
    {
    case TabPosition::Top:
        bar_area = {0, 0, bounds.width, bar.height};
        pages = {0, bar.height, bounds.width, std::max(0, bounds.height - bar.height)};
        break;
    case TabPosition::Bottom:
        bar_area = {0, std::max(0, bounds.height - bar.height), bounds.width, bar.height};
        pages = {0, 0, bounds.width, std::max(0, bounds.height - bar.height)};
        break;
    case TabPosition::Left:
        bar_area = {0, 0, bar.width, bounds.height};
        pages = {bar.width, 0, std::max(0, bounds.width - bar.width), bounds.height};
        break;
    default:
        bar_area = {std::max(0, bounds.width - bar.width), 0, bar.width, bounds.height};
        pages = {0, 0, std::max(0, bounds.width - bar.width), bounds.height};
        break;
    }
    m_bar->Arrange(bar_area);
    for (Widget* panel : m_panels)
    {
        panel->Arrange(pages);
    }
}

bool TabView::StateAffectsPaint() const
{
    return false;
}

} // namespace FeatherOS::UI
