#include "user/desktop/compositor/output.h"

#include "libc/include/featheros/framebuffer.h"

namespace FeatherOS::Desktop
{

using Graphics::Status;

Status Output::Open()
{
    const Status status = m_display.Open(FB_ACQUIRE_RAW_KEYS | FB_ACQUIRE_KEEP_SCREEN);
    if (status == Status::Ok)
    {
        m_dropped = 0;
        m_shown = false;
        m_unpresented.Clear();
    }
    return status;
}

void Output::Close()
{
    m_display.Close();
    m_unpresented.Clear();
}

bool Output::IsOpen() const
{
    return m_display.IsOpen();
}

int Output::Descriptor() const
{
    return m_display.Descriptor();
}

int Output::Error() const
{
    return m_display.Error();
}

int32_t Output::Width() const
{
    return m_display.Width();
}

int32_t Output::Height() const
{
    return m_display.Height();
}

Graphics::Surface* Output::Screen()
{
    return m_display.Screen();
}

Output::Read Output::Next(Graphics::Event* event)
{
    const Status status = m_display.WaitEvent(0, event);
    if (status == Status::Ok)
    {
        return Read::Event;
    }
    return status == Status::Timeout || status == Status::Interrupted ? Read::Empty : Read::Failed;
}

bool Output::LostEvents()
{
    uint32_t dropped = 0;
    if (m_display.DroppedEvents(&dropped) != Status::Ok || dropped == m_dropped)
    {
        return false;
    }
    m_dropped = dropped;
    return true;
}

bool Output::Shown() const
{
    return m_shown;
}

void Output::SetShown(bool shown)
{
    m_shown = shown;
    m_unpresented.Clear();
}

void Output::Resized()
{
    m_unpresented.Clear();
}

Status Output::ListModes(Graphics::Modes* modes)
{
    return m_display.ListModes(modes);
}

Status Output::SetMode(int32_t width, int32_t height)
{
    return m_display.SetMode(width, height);
}

Status Output::Present(const Graphics::Region& region)
{
    m_unpresented.Add(region);
    const Status status = m_display.Present(m_unpresented);
    if (status == Status::Ok)
    {
        m_unpresented.Clear();
    }
    return status;
}

bool Output::Behind() const
{
    return !m_unpresented.Empty();
}

} // namespace FeatherOS::Desktop
