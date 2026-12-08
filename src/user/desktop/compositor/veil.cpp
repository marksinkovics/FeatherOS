#include "user/desktop/compositor/veil.h"

#include "user/boot_picture/painter.h"

#include <string.h>

namespace FeatherOS::Desktop
{

namespace
{

class SurfaceTarget final : public BootPicture::Target
{
public:
    explicit SurfaceTarget(Graphics::Surface& surface) : m_surface(surface) {}

    void PutRow(int32_t x, int32_t y, const uint32_t* colors, uint32_t count) override
    {
        memcpy(m_surface.Pixels() + static_cast<size_t>(y) * m_surface.Width() + x, colors,
               count * sizeof(uint32_t));
    }

    void Flush(int32_t, int32_t, uint32_t, uint32_t) override {}

private:
    Graphics::Surface& m_surface;
};

} // namespace

Veil::Veil(Scene* scene) : m_scene(scene) {}

Veil::~Veil()
{
    Drop();
}

void Veil::Arm(Loader load, int32_t hold)
{
    Drop();
    m_load = load;
    m_hold = hold;
    m_state = State::Armed;
}

void Veil::ScreenHidden(int32_t width, int32_t height)
{
    if (m_state != State::Armed)
    {
        return;
    }
    m_state = Raise(width, height) ? State::Raised : State::Off;
}

void Veil::ScreenShown(int64_t now)
{
    if (m_state == State::Armed)
    {
        m_state = State::Off;
    }
    else if (m_state == State::Raised)
    {
        m_state = State::Covering;
        m_since = now;
    }
}

void Veil::Presented()
{
    m_presented = m_state == State::Covering || m_state == State::Lifting;
}

bool Veil::Raise(int32_t width, int32_t height)
{
    std::vector<uint8_t> bytes;
    BootPicture::FileView file;
    if (m_load == nullptr || width <= 0 || height <= 0 || !m_load(&bytes) ||
        BootPicture::FileView::Parse(bytes.data(), bytes.size(), &file) !=
            BootPicture::FileStatus::Ok)
    {
        return false;
    }
    auto picture = std::make_unique<Graphics::Surface>(width, height);
    if (!picture->Valid())
    {
        return false;
    }
    picture->Fill(BootPicture::BackgroundColor);
    auto painter = std::make_unique<BootPicture::Painter>(file, static_cast<uint32_t>(width),
                                                          static_cast<uint32_t>(height));
    SurfaceTarget target(*picture);
    painter->PaintAll(BootPicture::FinalState(painter->GetLayout()), target);
    m_picture = std::move(picture);
    m_node = m_scene->Add(Layer::Veil);
    m_scene->SetSource(m_node, m_picture.get());
    m_scene->SetInput(m_node, false);
    m_scene->SetVisible(m_node, true);
    SetOpacity(m_hold == NoHold ? 255 : static_cast<uint8_t>(m_hold));
    return true;
}

void Veil::Advance(bool ready, int64_t now)
{
    if (m_state == State::Covering && m_hold == NoHold && m_presented &&
        (ready || now >= m_since + TimeoutMs))
    {
        m_state = State::Lifting;
        m_since = now;
    }
    if (m_state != State::Lifting)
    {
        return;
    }
    const int64_t step = (now - m_since) / StepMs;
    if (step >= Steps)
    {
        Drop();
        return;
    }
    SetOpacity(static_cast<uint8_t>(255 * (Steps - (step > 0 ? step : 0)) / Steps));
}

void Veil::Drop()
{
    if (m_node != 0)
    {
        m_scene->Remove(m_node);
        m_node = 0;
    }
    m_picture.reset();
    m_opacity = 0;
    m_presented = false;
    m_state = State::Off;
}

void Veil::SetOpacity(uint8_t opacity)
{
    m_opacity = opacity;
    m_scene->SetOpacity(m_node, opacity);
}

bool Veil::Up() const
{
    return m_picture != nullptr;
}

bool Veil::Lifting() const
{
    return m_state == State::Lifting;
}

int64_t Veil::Deadline() const
{
    return m_state == State::Covering && m_hold == NoHold && m_presented ? m_since + TimeoutMs : -1;
}

uint8_t Veil::Opacity() const
{
    return m_opacity;
}

size_t Veil::Differences(const Graphics::Surface& screen) const
{
    if (m_picture == nullptr || screen.Width() != m_picture->Width() ||
        screen.Height() != m_picture->Height())
    {
        return 0;
    }
    const size_t count = static_cast<size_t>(screen.Width()) * static_cast<size_t>(screen.Height());
    size_t different = 0;
    for (size_t index = 0; index < count; ++index)
    {
        different += ((screen.Pixels()[index] ^ m_picture->Pixels()[index]) & 0xFFFFFF) != 0;
    }
    return different;
}

} // namespace FeatherOS::Desktop
