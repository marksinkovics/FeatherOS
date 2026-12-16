#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_STAGE_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_STAGE_H

#include "user/desktop/compositor/cursor.h"
#include "user/desktop/compositor/curtain.h"
#include "user/desktop/scene/scene.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"
#include "user/ui/tokens.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// What the compositor shows: the scene with the wallpaper as its one Background node, and the
// pointer over it. The compositor's frame and `guirender desktop` both go through Compose, so the
// host's picture is the program's by construction.
//
// The wallpaper is drawn once per size and theme, when Compose first needs it.
class Stage
{
public:
    Stage();
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    // Damages everything; the wallpaper is drawn again on the next Compose if the size changed.
    void SetOutput(int32_t width, int32_t height);
    // The pointer is drawn in the theme's accent.
    void SetTheme(UI::ThemeId theme, UI::AccentId accent);
    // The desk's colour alone, with no feather (the shell's `wallpaper=plain`, M42 1.12).
    void SetPlainWallpaper(bool plain);

    // The screen shows black and no pointer until it is unblanked; the scene keeps its state.
    void SetBlank(bool blank);
    bool Blank() const;

    Scene& GetScene();
    Cursor& GetCursor();
    // Built with the scene, shown only while the session is not open; it borrows the wallpaper.
    Curtain& GetCurtain();

    // True when Compose would write something: damage in the scene, or a pointer that is not drawn
    // as wanted.
    bool Pending() const;

    // Restore the pointer's pixels (I10), paint the damage, draw the pointer. Returns everything
    // that changed in the target, for presenting. The target is the output's back buffer.
    Graphics::Region Compose(Graphics::Surface* target);

private:
    void DrawWallpaper();

    Scene m_scene;
    Cursor m_cursor;
    NodeId m_background;
    Curtain m_curtain;
    Graphics::Surface m_wallpaper;
    int32_t m_width = 0;
    int32_t m_height = 0;
    UI::ThemeId m_theme = UI::ThemeId::Dusk;
    UI::AccentId m_accent = UI::AccentId::Default;
    bool m_plain = false;
    bool m_blank = false;
    bool m_wallpaper_current = false;
};

} // namespace FeatherOS::Desktop

#endif
