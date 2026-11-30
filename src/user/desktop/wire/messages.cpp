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

bool ValidPointerShape(uint32_t shape)
{
    return shape >= static_cast<uint32_t>(PointerShape::Arrow) &&
           shape <= static_cast<uint32_t>(PointerShape::Precise);
}

bool ValidRole(uint32_t role)
{
    return role >= RoleWindow && role <= RoleTooltip;
}

bool ValidSide(uint32_t side)
{
    return side >= SideBelow && side <= SideAbove;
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

} // namespace FeatherOS::Desktop::Wire
