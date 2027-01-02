#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

constexpr ObjectRule None = ObjectRule::None;
constexpr ObjectRule Numbered = ObjectRule::Numbered;
constexpr Direction Request = Direction::Requests;
constexpr Direction Event = Direction::Events;

constexpr uint16_t NoString = 0;

constexpr Layout Layouts[] = {
    {Opcode::Hello, Request, None, sizeof(Hello), offsetof(Hello, app_id), AppIdLength},
    {Opcode::CreateSurface, Request, Numbered, sizeof(CreateSurface), 0, NoString},
    {Opcode::DestroySurface, Request, Numbered, 0, 0, NoString},
    {Opcode::SetTitle, Request, Numbered, sizeof(SetTitle), offsetof(SetTitle, title), TitleLength},
    {Opcode::SetSizeLimits, Request, Numbered, sizeof(SetSizeLimits), 0, NoString},
    {Opcode::CreateBuffer, Request, Numbered, sizeof(CreateBuffer), 0, NoString},
    {Opcode::DestroyBuffer, Request, Numbered, 0, 0, NoString},
    {Opcode::Attach, Request, Numbered, sizeof(Attach), 0, NoString},
    {Opcode::Damage, Request, Numbered, sizeof(Damage), 0, NoString},
    {Opcode::SetOpaque, Request, Numbered, sizeof(SetOpaque), 0, NoString},
    {Opcode::RequestFrame, Request, Numbered, 0, 0, NoString},
    {Opcode::Commit, Request, Numbered, sizeof(Commit), 0, NoString},
    {Opcode::SetPointer, Request, Numbered, sizeof(SetPointer), 0, NoString},
    {Opcode::Pong, Request, None, sizeof(Pong), 0, NoString},
    {Opcode::PlacePopup, Request, Numbered, sizeof(PlacePopup), 0, NoString},

    {Opcode::MenuBegin, Request, None, sizeof(MenuBegin), 0, NoString},
    {Opcode::MenuItem, Request, None, sizeof(MenuItem), offsetof(MenuItem, text), MenuTextLength},
    {Opcode::MenuEnd, Request, None, sizeof(MenuEnd), 0, NoString},
    {Opcode::MenuState, Request, None, sizeof(MenuState), 0, NoString},
    {Opcode::Notify, Request, None, sizeof(Notify), offsetof(Notify, text), NoticeTextLength},
    {Opcode::SetLayer, Request, Numbered, sizeof(SetLayer), 0, NoString},
    {Opcode::ShellFocus, Request, Numbered, sizeof(ShellFocus), 0, NoString},
    {Opcode::RegisterShortcut, Request, None, sizeof(RegisterShortcut), 0, NoString},
    {Opcode::ShellAttach, Request, None, sizeof(ShellAttach), 0, NoString},
    {Opcode::ShellAction, Request, None, sizeof(ShellAction), 0, NoString},
    {Opcode::SetIconRect, Request, None, sizeof(SetIconRect), 0, NoString},
    {Opcode::SetLook, Request, None, sizeof(SetLook), 0, NoString},
    {Opcode::QuitRefuse, Request, None, 0, 0, NoString},
    {Opcode::SetAppFlags, Request, None, sizeof(SetAppFlags), 0, NoString},
    {Opcode::ClipboardSet, Request, None, sizeof(ClipboardSet), 0, NoString},
    {Opcode::AppMenuChoose, Request, None, sizeof(AppMenuChoose), 0, NoString},
    {Opcode::ClipboardGet, Request, None, sizeof(ClipboardGet), 0, NoString},
    {Opcode::SetFullscreen, Request, Numbered, sizeof(SetFullscreen), 0, NoString},
    {Opcode::TasksAttach, Request, None, 0, 0, NoString},
    {Opcode::DocumentDropped, Request, None, 0, 0, NoString},
    {Opcode::Wait, Request, None, sizeof(Wait), 0, NoString},
    {Opcode::Advance, Request, None, sizeof(Advance), 0, NoString},
    {Opcode::Capture, Request, None, sizeof(Capture), 0, NoString},
    {Opcode::InjectKey, Request, None, sizeof(InjectKey), 0, NoString},
    {Opcode::InjectPointer, Request, None, sizeof(InjectPointer), 0, NoString},
    {Opcode::SettingSet, Request, None, sizeof(SettingSet), offsetof(SettingSet, text),
     SettingTextLength},
    {Opcode::SettingValue, Request, None, sizeof(SettingValue), offsetof(SettingValue, text),
     SettingTextLength},
    {Opcode::DragStart, Request, None, sizeof(DragStart), 0, NoString},
    {Opcode::DragAccept, Request, Numbered, sizeof(DragAccept), 0, NoString},
    {Opcode::DragCancel, Request, None, sizeof(DragCancel), 0, NoString},
    {Opcode::DragTypes, Request, Numbered, sizeof(DragTypes), offsetof(DragTypes, extensions),
     DragTypesLength},
    {Opcode::SetGuarded, Request, Numbered, 0, 0, NoString},

    // Replies of an app are requests of its surface; a reader's own requests have no object.
    {Opcode::AccessAttach, Request, None, sizeof(AccessAttach), 0, NoString},
    {Opcode::AccessQuery, Request, None, sizeof(AccessQuery), 0, NoString},
    {Opcode::AccessAction, Request, None, sizeof(AccessAction), offsetof(AccessAction, text),
     AccessTextLength},
    {Opcode::AccessHighlight, Request, None, sizeof(AccessHighlight), 0, NoString},
    {Opcode::AccessNode, Request, Numbered, sizeof(AccessNode), offsetof(AccessNode, identifier),
     AccessTextLength},
    {Opcode::AccessChildren, Request, Numbered, sizeof(AccessChildren), 0, NoString},
    {Opcode::AccessString, Request, Numbered, sizeof(AccessString), offsetof(AccessString, text),
     AccessTextLength},
    {Opcode::AccessRange, Request, Numbered, sizeof(AccessRange), 0, NoString},
    {Opcode::AccessDone, Request, Numbered, sizeof(AccessDone), 0, NoString},
    {Opcode::AccessEvent, Request, Numbered, sizeof(AccessEvent), 0, NoString},
    {Opcode::AccessAnnounce, Request, Numbered, sizeof(AccessAnnounce),
     offsetof(AccessAnnounce, text), AccessTextLength},
    {Opcode::ModesGet, Request, None, 0, 0, NoString},
    {Opcode::ModeSet, Request, None, sizeof(ModeSet), 0, NoString},
    {Opcode::ModeAnswer, Request, None, sizeof(ModeAnswer), 0, NoString},
    {Opcode::RaiseWindow, Request, None, sizeof(RaiseWindow), 0, NoString},

    {Opcode::Welcome, Event, None, sizeof(Welcome), 0, NoString},
    {Opcode::Output, Event, None, sizeof(Output), 0, NoString},
    {Opcode::Theme, Event, None, sizeof(Theme), 0, NoString},
    {Opcode::Configure, Event, Numbered, sizeof(Configure), 0, NoString},
    {Opcode::Close, Event, Numbered, 0, 0, NoString},
    {Opcode::Release, Event, Numbered, 0, 0, NoString},
    {Opcode::Frame, Event, Numbered, sizeof(Frame), 0, NoString},
    {Opcode::PointerEnter, Event, Numbered, sizeof(PointerEnter), 0, NoString},
    {Opcode::PointerLeave, Event, Numbered, 0, 0, NoString},
    {Opcode::PointerMotion, Event, Numbered, sizeof(PointerMotion), 0, NoString},
    {Opcode::PointerButton, Event, Numbered, sizeof(PointerButton), 0, NoString},
    {Opcode::PointerScroll, Event, Numbered, sizeof(PointerScroll), 0, NoString},
    {Opcode::KeyEnter, Event, Numbered, sizeof(KeyEnter), 0, NoString},
    {Opcode::KeyLeave, Event, Numbered, 0, 0, NoString},
    {Opcode::Key, Event, Numbered, sizeof(Key), 0, NoString},
    {Opcode::Ping, Event, None, sizeof(Ping), 0, NoString},
    {Opcode::Error, Event, None, sizeof(Error), offsetof(Error, text), ErrorTextLength},
    {Opcode::PopupDone, Event, Numbered, 0, 0, NoString},

    {Opcode::MenuChosen, Event, None, sizeof(MenuChosen), 0, NoString},
    {Opcode::LayerDone, Event, Numbered, 0, 0, NoString},
    {Opcode::QuitRequested, Event, None, 0, 0, NoString},
    {Opcode::NotifyActivated, Event, None, sizeof(NotifyActivated), 0, NoString},
    {Opcode::SettingChanged, Event, None, sizeof(SettingValue), offsetof(SettingValue, text),
     SettingTextLength},
    {Opcode::OpenWindow, Event, None, 0, 0, NoString},
    {Opcode::Shortcut, Event, None, sizeof(Shortcut), 0, NoString},
    {Opcode::BackgroundPress, Event, None, sizeof(BackgroundPress), 0, NoString},
    {Opcode::ShellState, Event, None, sizeof(ShellState), 0, NoString},
    {Opcode::ShellWindow, Event, Numbered, sizeof(ShellWindow), offsetof(ShellWindow, title),
     TitleLength},
    {Opcode::AppMenuBegin, Event, Numbered, sizeof(MenuBegin), 0, NoString},
    {Opcode::AppMenuItem, Event, Numbered, sizeof(MenuItem), offsetof(MenuItem, text),
     MenuTextLength},
    {Opcode::AppMenuEnd, Event, Numbered, sizeof(MenuEnd), 0, NoString},
    {Opcode::AppMenuState, Event, Numbered, sizeof(MenuState), 0, NoString},
    {Opcode::ShellApp, Event, Numbered, sizeof(ShellApp), offsetof(ShellApp, app_id), AppIdLength},
    {Opcode::Notification, Event, Numbered, sizeof(Notify), offsetof(Notify, text),
     NoticeTextLength},
    {Opcode::ShellWindowGone, Event, Numbered, 0, 0, NoString},
    {Opcode::ShellAppGone, Event, Numbered, 0, 0, NoString},
    {Opcode::ShellHint, Event, None, sizeof(ShellHint), 0, NoString},
    {Opcode::AppSetting, Event, Numbered, sizeof(SettingSet), offsetof(SettingSet, text),
     SettingTextLength},
    {Opcode::OpenDocument, Event, None, sizeof(OpenDocument), offsetof(OpenDocument, text),
     OpenDocumentTextLength},
    {Opcode::ClipboardData, Event, None, sizeof(ClipboardSet), 0, NoString},
    {Opcode::TaskApp, Event, Numbered, sizeof(TaskApp), offsetof(TaskApp, app_id), AppIdLength},
    {Opcode::TaskAppGone, Event, Numbered, 0, 0, NoString},
    {Opcode::Time, Event, None, sizeof(Time), 0, NoString},
    {Opcode::Advanced, Event, None, sizeof(Advanced), offsetof(Advanced, app_id), AppIdLength},
    {Opcode::Captured, Event, None, sizeof(Captured), 0, NoString},
    {Opcode::Injected, Event, None, sizeof(Injected), 0, NoString},

    {Opcode::AccessState, Event, None, sizeof(AccessState), 0, NoString},
    {Opcode::AccessKey, Event, None, sizeof(AccessKey), 0, NoString},
    {Opcode::RelayAccessQuery, Event, Numbered, sizeof(AccessQuery), 0, NoString},
    {Opcode::RelayAccessAction, Event, Numbered, sizeof(AccessAction), offsetof(AccessAction, text),
     AccessTextLength},
    {Opcode::RelayAccessNode, Event, None, sizeof(AccessNode), offsetof(AccessNode, identifier),
     AccessTextLength},
    {Opcode::RelayAccessChildren, Event, None, sizeof(AccessChildren), 0, NoString},
    {Opcode::RelayAccessString, Event, None, sizeof(AccessString), offsetof(AccessString, text),
     AccessTextLength},
    {Opcode::RelayAccessRange, Event, None, sizeof(AccessRange), 0, NoString},
    {Opcode::RelayAccessDone, Event, None, sizeof(AccessDone), 0, NoString},
    {Opcode::RelayAccessEvent, Event, None, sizeof(AccessEvent), 0, NoString},
    {Opcode::RelayAccessAnnounce, Event, None, sizeof(AccessAnnounce),
     offsetof(AccessAnnounce, text), AccessTextLength},
    {Opcode::DragEnter, Event, Numbered, sizeof(DragEnter), 0, NoString},
    {Opcode::DragMotion, Event, Numbered, sizeof(DragMotion), 0, NoString},
    {Opcode::DragLeave, Event, Numbered, sizeof(DragLeave), 0, NoString},
    {Opcode::DragDrop, Event, Numbered, sizeof(DragDrop), 0, NoString},
    {Opcode::DragEnd, Event, None, sizeof(DragEnd), 0, NoString},
    {Opcode::Modes, Event, None, sizeof(Modes), 0, NoString},
    {Opcode::ModeResult, Event, None, sizeof(ModeResult), 0, NoString},
};

constexpr size_t LayoutCount = sizeof(Layouts) / sizeof(Layouts[0]);

constexpr bool Continuation(uint8_t byte)
{
    return byte >= 0x80 && byte <= 0xBF;
}

// The length of the valid sequence at bytes[0], or 0. Reads no byte past available.
size_t SequenceLength(const uint8_t* bytes, size_t available)
{
    const uint8_t lead = bytes[0];
    if (lead < 0x80)
    {
        return 1;
    }
    size_t length = 0;
    uint8_t low = 0x80;
    uint8_t high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF)
    {
        length = 2;
    }
    else if (lead >= 0xE0 && lead <= 0xEF)
    {
        length = 3;
        if (lead == 0xE0)
        {
            low = 0xA0;
        }
        else if (lead == 0xED)
        {
            high = 0x9F;
        }
    }
    else if (lead >= 0xF0 && lead <= 0xF4)
    {
        length = 4;
        if (lead == 0xF0)
        {
            low = 0x90;
        }
        else if (lead == 0xF4)
        {
            high = 0x8F;
        }
    }
    else
    {
        return 0;
    }
    if (available < length || bytes[1] < low || bytes[1] > high)
    {
        return 0;
    }
    for (size_t index = 2; index < length; ++index)
    {
        if (!Continuation(bytes[index]))
        {
            return 0;
        }
    }
    return length;
}

} // namespace

const Layout* FindLayout(uint16_t opcode)
{
    for (size_t index = 0; index < LayoutCount; ++index)
    {
        if (static_cast<uint16_t>(Layouts[index].opcode) == opcode)
        {
            return &Layouts[index];
        }
    }
    return nullptr;
}

bool ValidFrameSize(uint32_t size)
{
    return size >= HeaderSize && size <= MaxMessageSize && size % 4 == 0;
}

bool ValidString(const char* field, size_t length)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(field);
    size_t end = 0;
    while (end < length && bytes[end] != 0)
    {
        ++end;
    }
    if (end == length)
    {
        return false;
    }
    for (size_t index = end; index < length; ++index)
    {
        if (bytes[index] != 0)
        {
            return false;
        }
    }
    size_t at = 0;
    while (at < end)
    {
        const size_t used = SequenceLength(bytes + at, end - at);
        if (used == 0)
        {
            return false;
        }
        at += used;
    }
    return true;
}

void CopyString(char* field, size_t length, const char* text)
{
    if (length == 0)
    {
        return;
    }
    for (size_t index = 0; index < length; ++index)
    {
        field[index] = 0;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(text);
    size_t at = 0;
    while (bytes[at] != 0)
    {
        const size_t used = SequenceLength(bytes + at, SIZE_MAX);
        if (used == 0 || at + used > length - 1)
        {
            break;
        }
        at += used;
    }
    for (size_t index = 0; index < at; ++index)
    {
        field[index] = text[index];
    }
}

bool ValidBody(const Layout& layout, uint32_t object, const uint8_t* body, size_t body_size)
{
    if (body_size != layout.body_size)
    {
        return false;
    }
    if ((layout.object == ObjectRule::None) != (object == 0))
    {
        return false;
    }
    if (layout.string_length != 0)
    {
        return body != nullptr &&
               ValidString(reinterpret_cast<const char*>(body) + layout.string_offset,
                           layout.string_length);
    }
    return true;
}

bool ValidUtf8(const char* bytes, size_t length)
{
    const auto* data = reinterpret_cast<const uint8_t*>(bytes);
    size_t at = 0;
    while (at < length)
    {
        const size_t used = SequenceLength(data + at, length - at);
        if (used == 0)
        {
            return false;
        }
        at += used;
    }
    return true;
}

size_t Utf8SequenceLength(const char* bytes, size_t available)
{
    return available == 0 ? 0 : SequenceLength(reinterpret_cast<const uint8_t*>(bytes), available);
}

uint32_t Utf8CodePoint(const char* bytes, size_t length)
{
    const auto* data = reinterpret_cast<const uint8_t*>(bytes);
    if (length == 1)
    {
        return data[0];
    }
    uint32_t code = data[0] & (0xFFU >> (length + 1));
    for (size_t index = 1; index < length; ++index)
    {
        code = code << 6 | (data[index] & 0x3FU);
    }
    return code;
}

bool IsDirectionOrInvisible(uint32_t code_point)
{
    return (code_point >= 0x202A && code_point <= 0x202E) ||
           (code_point >= 0x2066 && code_point <= 0x2069) || code_point == 0x200B ||
           code_point == 0x200E || code_point == 0x200F || code_point == 0x061C ||
           code_point == 0x2028 || code_point == 0x2029 || code_point == 0xFEFF;
}

bool IsBlank(uint32_t code_point)
{
    return code_point == 0x20 || code_point == 0xA0 || code_point == 0x1680 ||
           (code_point >= 0x2000 && code_point <= 0x200A) || code_point == 0x202F ||
           code_point == 0x205F || code_point == 0x3000;
}

bool ValidDisplayString(const char* field, size_t length, bool allow_tab, bool allow_newline)
{
    if (!ValidString(field, length))
    {
        return false;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(field);
    for (size_t at = 0; at < length && bytes[at] != 0; ++at)
    {
        const uint8_t byte = bytes[at];
        if (byte == 0x7F ||
            (byte < 0x20 && !(byte == '\t' && allow_tab) && !(byte == '\n' && allow_newline)))
        {
            return false;
        }
        // U+0080 to U+009F are 0xC2 0x80 to 0xC2 0x9F; ValidString has checked the sequence.
        if (byte == 0xC2 && bytes[at + 1] < 0xA0)
        {
            return false;
        }
    }
    return true;
}

bool ValidPointerShape(uint32_t shape)
{
    return shape >= static_cast<uint32_t>(PointerShape::Arrow) &&
           shape <= static_cast<uint32_t>(PointerShape::None);
}

bool ValidRole(uint32_t role)
{
    return role >= RoleWindow && role <= RoleLayer;
}

bool ValidSide(uint32_t side)
{
    return side >= SideBelow && side <= SideLeft;
}

bool ValidBufferFormat(uint32_t format)
{
    return format == FormatXrgb || format == FormatPremultipliedArgb;
}

size_t ReadCharge(size_t bytes, size_t descriptors)
{
    return descriptors != 0 && bytes < MinReadChargeWithDescriptor ? MinReadChargeWithDescriptor
                                                                   : bytes;
}

bool BufferBytes(uint32_t width, uint32_t height, uint64_t* bytes)
{
    if (width < 1 || width > MaxBufferSide || height < 1 || height > MaxBufferSide)
    {
        return false;
    }
    const uint64_t pixels = static_cast<uint64_t>(width) * height;
    if (pixels > MaxBufferPixels)
    {
        return false;
    }
    *bytes = pixels * 4;
    return true;
}

const char* DisplayName(const char* given, const char* from_environment, bool set_id)
{
    if (given != nullptr && given[0] != '\0')
    {
        return given;
    }
    if (!set_id && from_environment != nullptr && from_environment[0] != '\0')
    {
        return from_environment;
    }
    return DefaultDisplayName;
}

} // namespace FeatherOS::Desktop::Wire
