#include "user/desktop/wire/messages.h"

#include "user/keymap/keymap.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

constexpr int32_t MaxLayerOffset = static_cast<int32_t>(MaxBufferSide);
constexpr int32_t MaxIconRectPosition = 65536;
constexpr int32_t MaxIconRectSide = 16384;

size_t StringLength(const char* field, size_t length)
{
    size_t at = 0;
    while (at < length && field[at] != 0)
    {
        ++at;
    }
    return at;
}

size_t Count(const char* field, size_t length, char wanted)
{
    size_t count = 0;
    for (size_t at = 0; at < length && field[at] != 0; ++at)
    {
        count += field[at] == wanted ? 1 : 0;
    }
    return count;
}

uint32_t BitCount(uint32_t value)
{
    uint32_t count = 0;
    for (; value != 0; value &= value - 1)
    {
        ++count;
    }
    return count;
}

} // namespace

void CleanDisplayString(char* field, size_t length, bool allow_tab, bool allow_newline)
{
    if (length == 0)
    {
        return;
    }
    // A field with no zero in it loses its last byte to the terminator.
    size_t end = 0;
    while (end < length - 1 && field[end] != 0)
    {
        ++end;
    }
    size_t write = 0;
    for (size_t read = 0; read < end;)
    {
        const size_t used = Utf8SequenceLength(field + read, end - read);
        if (used == 0)
        {
            field[write++] = '?';
            ++read;
            continue;
        }
        const uint32_t code = Utf8CodePoint(field + read, used);
        const bool kept_control = (code == '\t' && allow_tab) || (code == '\n' && allow_newline);
        if ((code < 0x20 && !kept_control) || code == 0x7F)
        {
            field[write++] = ' ';
        }
        else if (code >= 0x80 && code <= 0x9F)
        {
            field[write++] = ' ';
            field[write++] = ' ';
        }
        else if (!IsDirectionOrInvisible(code))
        {
            for (size_t index = 0; index < used; ++index)
            {
                field[write++] = field[read + index];
            }
        }
        read += used;
    }
    for (size_t index = write; index < length; ++index)
    {
        field[index] = 0;
    }
}

void CleanMenuItem(MenuItem* item)
{
    if (item->kind == MenuKindSeparator)
    {
        for (char& byte : item->text)
        {
            byte = 0;
        }
        return;
    }
    const bool shortcut = item->menu != 0 && item->kind == MenuKindItem;
    CleanDisplayString(item->text, MenuTextLength, shortcut, false);
    // ValidMenuItem wants a label before the tab.
    if (item->text[0] == 0 || item->text[0] == '\t')
    {
        item->text[0] = ' ';
    }
    bool seen = false;
    for (size_t at = 0; at < MenuTextLength && item->text[at] != 0; ++at)
    {
        if (item->text[at] == '\t')
        {
            item->text[at] = seen ? ' ' : '\t';
            seen = true;
        }
    }
}

void CleanNotify(Notify* notify)
{
    CleanDisplayString(notify->text, NoticeTextLength, false, true);
    if (notify->text[0] == 0 || notify->text[0] == '\n')
    {
        notify->text[0] = ' ';
    }
}

bool ValidMenuFlags(uint32_t flags)
{
    if ((flags & ~(MenuEnabled | MenuCheck | MenuChecked)) != 0)
    {
        return false;
    }
    return (flags & MenuChecked) == 0 || (flags & MenuCheck) != 0;
}

bool ValidMenuBegin(const MenuBegin& begin)
{
    return begin.count <= MaxMenuItems;
}

bool ValidMenuItem(const MenuItem& item)
{
    if (item.index >= MaxMenuItems || item.menu > MaxMenus || item.kind > MenuKindHeader ||
        !ValidMenuFlags(item.flags) || !ValidGlyph(item.glyph) ||
        !ValidDisplayString(item.text, MenuTextLength, true, false))
    {
        return false;
    }
    const size_t length = StringLength(item.text, MenuTextLength);
    const size_t tabs = Count(item.text, MenuTextLength, '\t');
    if (item.menu == 0 && item.kind != MenuKindItem)
    {
        return false;
    }
    if (item.kind == MenuKindSeparator)
    {
        return length == 0 && item.glyph == 0;
    }
    if (length == 0 || item.text[0] == '\t')
    {
        return false;
    }
    if (item.menu == 0)
    {
        return tabs == 0 && item.glyph == 0;
    }
    return item.kind == MenuKindItem ? tabs <= 1 : tabs == 0;
}

bool ValidMenuState(const MenuState& state)
{
    return ValidMenuFlags(state.flags);
}

bool ValidNoticeText(const char* field, size_t length)
{
    return ValidDisplayString(field, length, false, true) && field[0] != 0 && field[0] != '\n';
}

bool ValidNotify(const Notify& notify)
{
    return (notify.flags & ~(NoticeReplaces | NoticeShowFolder | NoticeShowFile)) == 0 &&
           ValidGlyph(notify.glyph) && ValidNoticeText(notify.text, NoticeTextLength);
}

bool ValidLayer(const SetLayer& layer)
{
    if (layer.layer < LayerDesktop || layer.layer > LayerLock || layer.edges > 15 ||
        layer.keyboard > KeyboardWhileMapped ||
        (layer.flags & ~(LayerDismissable | LayerNoInput | LayerScrim | LayerHidesInViews)) != 0)
    {
        return false;
    }
    for (size_t side = 0; side < 4; ++side)
    {
        if (layer.margin[side] < -MaxLayerOffset || layer.margin[side] > MaxLayerOffset ||
            layer.inset[side] < 0 || layer.inset[side] > MaxLayerOffset)
        {
            return false;
        }
    }
    // A lock layer reserves no edge, is not dismissed and has the keyboard always or never.
    if (layer.layer == LayerLock && (layer.exclusive != 0 || layer.keyboard == KeyboardOnDemand ||
                                     (layer.flags & (LayerDismissable | LayerHidesInViews)) != 0))
    {
        return false;
    }
    // A scrim is painted under a modal or a lock layer and under no other.
    if ((layer.flags & LayerScrim) != 0 && layer.layer != LayerModal && layer.layer != LayerLock)
    {
        return false;
    }
    if ((layer.flags & LayerScrim) == 0 && layer.scrim != 0)
    {
        return false;
    }
    if (layer.exclusive == 0)
    {
        return true;
    }
    // One edge, or three of which the odd one is the reserved edge: the box spans the other axis.
    if (layer.exclusive > MaxLayerExclusive)
    {
        return false;
    }
    const uint32_t edges = BitCount(layer.edges);
    if (edges == 1)
    {
        return true;
    }
    if (edges != 3)
    {
        return false;
    }
    const bool horizontal = (layer.edges & (EdgeLeft | EdgeRight)) == (EdgeLeft | EdgeRight);
    const bool vertical = (layer.edges & (EdgeTop | EdgeBottom)) == (EdgeTop | EdgeBottom);
    return horizontal != vertical;
}

bool ValidShellFocus(const ShellFocus& focus)
{
    return focus.focus <= 1;
}

bool ValidShortcut(const RegisterShortcut& shortcut)
{
    return shortcut.code >= 1 && shortcut.code <= MaxKeyCode &&
           (shortcut.modifiers & ~(ModShift | ModControl | ModAlt)) == 0 &&
           (shortcut.flags & ~ShortcutInDialog) == 0;
}

bool ValidShellAction(const ShellAction& action)
{
    switch (action.action)
    {
    case ActionSnap:
        return action.value <= MaxSnapZone;
    case ActionMoveToWorkspace:
    case ActionSetWorkspace:
    case ActionSetWorkspaceCount:
    case ActionRemoveWorkspace:
        return action.value >= 1 && action.value <= MaxWorkspaces;
    case ActionActivate:
    case ActionMinimize:
    case ActionRestore:
    case ActionClose:
    case ActionShowDesktop:
    case ActionSwitcher:
    case ActionOverview:
    case ActionWindowMenu:
    case ActionOpenWindow:
    case ActionQuit:
    case ActionForceQuit:
    case ActionHideApp:
    case ActionLock:
        return action.value == 0;
    case ActionNotifyActivated:
        return true;
    default:
        return false;
    }
}

bool ValidSetIconRect(const SetIconRect& rect)
{
    return rect.x >= -MaxIconRectPosition && rect.x <= MaxIconRectPosition &&
           rect.y >= -MaxIconRectPosition && rect.y <= MaxIconRectPosition && rect.width >= 0 &&
           rect.width <= MaxIconRectSide && rect.height >= 0 && rect.height <= MaxIconRectSide;
}

bool ValidSetLook(const SetLook& look)
{
    const uint32_t delay = (look.flags >> LookRepeatDelayShift) & 0xFF;
    const uint32_t rate = (look.flags >> LookRepeatRateShift) & 0xFF;
    return look.theme < ThemeCount && look.accent < AccentCount && (look.flags >> 29) == 0 &&
           ((look.flags & LookLayoutMask) >> LookLayoutShift) < Keymap::LayoutCount &&
           (delay == 0 || (delay * 10 >= MinRepeatDelayMs && delay * 10 <= MaxRepeatDelayMs)) &&
           (rate == 0 || (rate >= MinRepeatRate && rate <= MaxRepeatRate)) &&
           look.workspace_count >= 1 && look.workspace_count <= MaxWorkspaces &&
           look.pointer_size >= 1 && look.pointer_size <= static_cast<uint32_t>(MaxPointerSize) &&
           (look.pointer_speed == 0 ||
            (look.pointer_speed >= MinPointerSpeed && look.pointer_speed <= MaxPointerSpeed)) &&
           (look.idle_seconds == 0 ||
            (look.idle_seconds >= MinIdleSeconds && look.idle_seconds <= MaxIdleSeconds));
}

bool ValidSetAppFlags(const SetAppFlags& flags)
{
    return (flags.flags & ~(AppOpensWindows | AppQuitsWithLastWindow | AppTakesDocuments)) == 0;
}

namespace
{

// A key of 1 to MaxSettingKey bytes of [a-z0-9._-] (the shell's own rule), then the end or `=`.
// `needs_value` is the answer's form, which always has the `=`.
bool ValidSettingText(const char* text, bool needs_value)
{
    if (!ValidDisplayString(text, SettingTextLength, false, false))
    {
        return false;
    }
    size_t at = 0;
    while (at < SettingTextLength && text[at] != 0 && text[at] != '=')
    {
        const char letter = text[at];
        const bool key = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') ||
                         letter == '.' || letter == '-' || letter == '_';
        if (!key)
        {
            return false;
        }
        ++at;
    }
    if (at == 0 || at > MaxSettingKey || at >= SettingTextLength)
    {
        return false;
    }
    return !needs_value || text[at] == '=';
}

} // namespace

bool ValidSetting(const SettingSet& setting)
{
    return ValidSettingText(setting.text, false);
}

bool ValidSettingValue(const SettingValue& value)
{
    return ValidSettingText(value.text, true);
}

} // namespace FeatherOS::Desktop::Wire
