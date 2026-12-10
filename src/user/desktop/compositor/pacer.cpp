#include "user/desktop/compositor/pacer.h"

namespace FeatherOS::Desktop
{

int64_t Pacer::Now(int64_t real)
{
    if (!m_held && real + m_offset > m_last)
    {
        m_last = real + m_offset;
    }
    return m_last;
}

void Pacer::Hold(int64_t real)
{
    Now(real);
    m_held = true;
}

void Pacer::Release(int64_t real)
{
    if (!m_held)
    {
        return;
    }
    m_held = false;
    m_offset = m_last - real;
}

void Pacer::Set(int64_t ui)
{
    if (m_held && ui > m_last)
    {
        m_last = ui;
    }
}

int64_t Pacer::RealOf(int64_t ui, int64_t real_now) const
{
    if (m_held)
    {
        return Never;
    }
    const int64_t real = ui - m_offset;
    return real > real_now ? real : real_now;
}

} // namespace FeatherOS::Desktop
