#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_PACER_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_PACER_H

#include <stdint.h>

namespace FeatherOS::Desktop
{

class Pacer
{
public:
    static constexpr int64_t Never = INT64_MAX;

    int64_t Now(int64_t real);
    void Hold(int64_t real);
    void Release(int64_t real);
    bool Held() const
    {
        return m_held;
    }
    void Set(int64_t ui);
    int64_t Value() const
    {
        return m_last;
    }
    int64_t RealOf(int64_t ui, int64_t real_now) const;
    // ui minus real in Follow mode after a hold ended; 0 before the first.
    int64_t Offset() const
    {
        return m_offset;
    }

private:
    int64_t m_last = 0;
    int64_t m_offset = 0;
    bool m_held = false;
};

} // namespace FeatherOS::Desktop

#endif
