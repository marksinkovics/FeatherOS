#include "user/desktop/compositor/stage.h"

#include "user/graphics/canvas.h"
#include "user/ui/art.h"

namespace FeatherOS::Desktop
{

Stage::Stage()
    : m_background(m_scene.Add(Layer::Background)), m_curtain(&m_scene), m_wallpaper(0, 0)
{
}

void Stage::SetOutput(int32_t width, int32_t height)
{
    if (width != m_width || height != m_height)
    {
        m_width = width;
        m_height = height;
        m_wallpaper_current = false;
    }
    m_curtain.SetOutput(width, height);
    m_scene.SetOutput(width, height);
}

void Stage::SetTheme(UI::ThemeId theme, UI::AccentId accent)
{
    if (theme != m_theme || accent != m_accent)
    {
        m_theme = theme;
        m_accent = accent;
        m_wallpaper_current = false;
        m_scene.SetOutput(m_width, m_height);
    }
    m_cursor.SetAccent(UI::WithAccent(UI::BaseTheme(theme), accent).accent);
}

void Stage::SetPlainWallpaper(bool plain)
{
    if (plain != m_plain)
    {
        m_plain = plain;
        m_wallpaper_current = false;
        m_scene.SetOutput(m_width, m_height);
    }
}

Scene& Stage::GetScene()
{
    return m_scene;
}

Cursor& Stage::GetCursor()
{
    return m_cursor;
}

Curtain& Stage::GetCurtain()
{
    return m_curtain;
}

bool Stage::Pending() const
{
    return !m_scene.Damaged().Empty() || m_cursor.Changed();
}

void Stage::DrawWallpaper()
{
    m_scene.SetSource(m_background, nullptr);
    m_curtain.SetWallpaper(nullptr);
    m_wallpaper = Graphics::Surface(m_width, m_height);
    const UI::Theme theme = UI::WithAccent(UI::BaseTheme(m_theme), m_accent);
    if (m_plain)
    {
        Graphics::Canvas(m_wallpaper).FillRectangle({0, 0, m_width, m_height}, theme.desk);
    }
    else
    {
        UI::DrawWallpaper(&m_wallpaper, theme);
    }
    m_scene.SetSource(m_background, &m_wallpaper);
    m_curtain.SetWallpaper(&m_wallpaper);
    m_wallpaper_current = true;
}

void Stage::SetBlank(bool blank)
{
    if (blank != m_blank)
    {
        m_blank = blank;
        m_scene.SetOutput(m_width, m_height);
    }
}

bool Stage::Blank() const
{
    return m_blank;
}

Graphics::Region Stage::Compose(Graphics::Surface* target)
{
    if (!m_wallpaper_current)
    {
        DrawWallpaper();
    }
    Graphics::Region changed;
    changed.Add(m_cursor.Restore(target));
    changed.Add(m_scene.Paint(target));
    changed.Add(m_cursor.Draw(target));
    if (m_blank && !changed.Empty())
    {
        Graphics::Canvas(*target).FillRectangle(changed.Bounds(), Graphics::Rgb(0, 0, 0));
    }
    return changed;
}

} // namespace FeatherOS::Desktop
