#include "user/desktop/compositor/access_relay.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

AccessRelay::Start AccessRelay::Begin(uint32_t app, uint32_t surface, uint32_t reader_serial,
                                      Reply reply, int64_t now, uint32_t* serial)
{
    if (m_pending.size() >= ReaderPending)
    {
        return Start::ReaderFull;
    }
    if (PendingOf(app) >= AppPending)
    {
        return Start::AppFull;
    }
    bool taken = true;
    while (taken)
    {
        m_serial = m_serial == UINT32_MAX ? 1 : m_serial + 1;
        taken = std::any_of(m_pending.begin(), m_pending.end(),
                            [this](const Pending& entry) { return entry.serial == m_serial; });
    }
    m_pending.push_back({m_serial, reader_serial, app, surface, reply, now + TimeoutMs});
    *serial = m_serial;
    return Start::Ok;
}

bool AccessRelay::Match(uint32_t app, uint32_t surface, uint32_t serial, Reply reply, Pending* out)
{
    const auto found = std::find_if(m_pending.begin(), m_pending.end(),
                                    [&](const Pending& entry)
                                    {
                                        return entry.serial == serial && entry.app == app &&
                                               entry.surface == surface && entry.reply == reply;
                                    });
    if (found == m_pending.end())
    {
        return false;
    }
    *out = *found;
    m_pending.erase(found);
    m_unmatched.erase(app);
    return true;
}

bool AccessRelay::Late(uint32_t app, uint32_t surface, uint32_t serial)
{
    const auto found = std::find_if(
        m_expired.begin(), m_expired.end(), [&](const Pending& entry)
        { return entry.serial == serial && entry.app == app && entry.surface == surface; });
    if (found == m_expired.end())
    {
        return false;
    }
    m_expired.erase(found);
    return true;
}

bool AccessRelay::Unmatched(uint32_t app)
{
    uint32_t& count = m_unmatched[app];
    if (count <= MaxUnmatched)
    {
        ++count;
    }
    return count > MaxUnmatched;
}

void AccessRelay::Expire(int64_t now, std::vector<Pending>* expired)
{
    for (auto at = m_pending.begin(); at != m_pending.end();)
    {
        if (at->due <= now)
        {
            expired->push_back(*at);
            m_expired.push_back(*at);
            if (m_expired.size() > ExpiredKept)
            {
                m_expired.pop_front();
            }
            at = m_pending.erase(at);
        }
        else
        {
            ++at;
        }
    }
}

void AccessRelay::DropApp(uint32_t app, std::vector<Pending>* dropped)
{
    for (auto at = m_pending.begin(); at != m_pending.end();)
    {
        if (at->app == app)
        {
            dropped->push_back(*at);
            at = m_pending.erase(at);
        }
        else
        {
            ++at;
        }
    }
    m_unmatched.erase(app);
    m_rates.erase(app);
    m_expired.erase(std::remove_if(m_expired.begin(), m_expired.end(),
                                   [app](const Pending& entry) { return entry.app == app; }),
                    m_expired.end());
}

void AccessRelay::Clear()
{
    m_pending.clear();
}

int64_t AccessRelay::Deadline() const
{
    int64_t next = -1;
    for (const Pending& entry : m_pending)
    {
        if (next < 0 || entry.due < next)
        {
            next = entry.due;
        }
    }
    return next;
}

size_t AccessRelay::PendingOf(uint32_t app) const
{
    return static_cast<size_t>(std::count_if(m_pending.begin(), m_pending.end(),
                                             [app](const Pending& entry)
                                             { return entry.app == app; }));
}

AccessRelay::Pass AccessRelay::Event(uint32_t app, int64_t now)
{
    Rate& rate = m_rates[app];
    if (now - rate.start >= EventWindowMs || now < rate.start)
    {
        rate.start = now;
        rate.count = 0;
        rate.reset_sent = false;
    }
    if (rate.count < EventsPerWindow)
    {
        ++rate.count;
        return Pass::Send;
    }
    if (!rate.reset_sent)
    {
        rate.reset_sent = true;
        return Pass::Reset;
    }
    return Pass::Drop;
}

bool AccessRelay::Announce(uint32_t app, int64_t now)
{
    Rate& rate = m_rates[app];
    if (now - rate.announce_start >= 1000 || now < rate.announce_start)
    {
        rate.announce_start = now;
        rate.announces = 0;
    }
    if (rate.announces >= AnnouncesPerSecond)
    {
        return false;
    }
    ++rate.announces;
    return true;
}

void ClampToSurface(uint32_t across, uint32_t down, int32_t* x, int32_t* y, int32_t* width,
                    int32_t* height)
{
    const int64_t right_limit = std::min<int64_t>(across, INT32_MAX);
    const int64_t bottom_limit = std::min<int64_t>(down, INT32_MAX);
    const int64_t left = std::clamp<int64_t>(*x, 0, right_limit);
    const int64_t top = std::clamp<int64_t>(*y, 0, bottom_limit);
    const int64_t right = std::clamp<int64_t>(int64_t{*x} + std::max(*width, 0), left, right_limit);
    const int64_t bottom =
        std::clamp<int64_t>(int64_t{*y} + std::max(*height, 0), top, bottom_limit);
    *x = static_cast<int32_t>(left);
    *y = static_cast<int32_t>(top);
    *width = static_cast<int32_t>(right - left);
    *height = static_cast<int32_t>(bottom - top);
}

} // namespace FeatherOS::Desktop
