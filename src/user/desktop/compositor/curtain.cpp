#include "user/desktop/compositor/curtain.h"

#include "user/graphics/canvas.h"
#include "user/graphics/color.h"
#include "user/graphics/region.h"

namespace FeatherOS::Desktop
{

class Curtain::DarkPainter final : public NodePainter
{
public:
    void Paint(Graphics::Canvas& canvas) const override
    {
        canvas.FillRectangle({0, 0, Graphics::Region::Limit, Graphics::Region::Limit},
                             Graphics::Rgb(0x10, 0x15, 0x1F));
    }
};

Curtain::Curtain(Scene* scene)
    : m_scene(scene), m_node(scene->Add(Layer::Lock)), m_painter(new DarkPainter)
{
}

Curtain::~Curtain()
{
    m_scene->Remove(m_node);
    delete m_painter;
}

void Curtain::SetOutput(int32_t width, int32_t height)
{
    if (width != m_width || height != m_height)
    {
        m_width = width;
        m_height = height;
        Apply();
    }
}

void Curtain::SetWallpaper(const Graphics::Surface* wallpaper)
{
    if (wallpaper != m_wallpaper)
    {
        m_wallpaper = wallpaper;
        Apply();
    }
}

void Curtain::Show(Look look)
{
    if (!m_shown || look != m_look)
    {
        m_shown = true;
        m_look = look;
        Apply();
    }
}

void Curtain::Hide()
{
    if (m_shown)
    {
        m_shown = false;
        Apply();
    }
}

bool Curtain::Shown() const
{
    return m_shown;
}

Curtain::Look Curtain::GetLook() const
{
    return m_look;
}

NodeId Curtain::Node() const
{
    return m_node;
}

void Curtain::Apply()
{
    m_scene->SetVisible(m_node, m_shown);
    m_scene->SetOpaque(m_node, Graphics::Region(Graphics::Rectangle{0, 0, m_width, m_height}));
    if (m_look == Look::Wallpaper && m_wallpaper != nullptr && m_wallpaper->Valid() &&
        m_wallpaper->Width() == m_width && m_wallpaper->Height() == m_height)
    {
        m_scene->SetSource(m_node, m_wallpaper);
    }
    else
    {
        m_scene->SetPainter(m_node, m_painter, m_width, m_height);
    }
    m_scene->SetPosition(m_node, 0, 0);
}

} // namespace FeatherOS::Desktop
