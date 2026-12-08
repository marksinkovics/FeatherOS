#include "user/desktop/compositor/settings_relay.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

constexpr int64_t Whole = 1000;

} // namespace

bool SettingsRelay::Accept(uint32_t app, const Wire::SettingSet& set, int64_t now)
{
    const auto found =
        m_buckets.try_emplace(app, Bucket{int64_t{Wire::SettingsPerSecond} * Whole, now});
    Bucket& bucket = found.first->second;
    // SettingsPerSecond a second is that many thousandths a millisecond.
    bucket.tokens = std::min(int64_t{Wire::SettingsPerSecond} * Whole,
                             bucket.tokens + std::max<int64_t>(0, now - bucket.at) *
                                                 int64_t{Wire::SettingsPerSecond});
    bucket.at = now;
    if (bucket.tokens < Whole || Pending(app) >= Wire::MaxPendingSettings)
    {
        ++m_dropped;
        return false;
    }
    bucket.tokens -= Whole;
    Wire::SettingSet relayed = set;
    relayed.serial = m_next;
    // 0 is the shell's own changes, so a wrapped number skips it.
    m_next = m_next == UINT32_MAX ? 1 : m_next + 1;
    m_asks.push_back(
        {app, relayed.serial, set.serial, now + Wire::SettingAnswerMs, false, relayed});
    return true;
}

const SettingsRelay::Ask* SettingsRelay::Unsent() const
{
    for (const Ask& ask : m_asks)
    {
        if (!ask.sent)
        {
            return &ask;
        }
    }
    return nullptr;
}

void SettingsRelay::MarkSent()
{
    for (Ask& ask : m_asks)
    {
        if (!ask.sent)
        {
            ask.sent = true;
            return;
        }
    }
}

size_t SettingsRelay::UnsentCount() const
{
    return static_cast<size_t>(
        std::count_if(m_asks.begin(), m_asks.end(), [](const Ask& ask) { return !ask.sent; }));
}

bool SettingsRelay::Answer(uint32_t relay, uint32_t* app, uint32_t* serial)
{
    for (auto at = m_asks.begin(); at != m_asks.end(); ++at)
    {
        if (at->relay == relay)
        {
            *app = at->app;
            *serial = at->serial;
            m_asks.erase(at);
            return true;
        }
    }
    return false;
}

void SettingsRelay::Expire(int64_t now)
{
    m_asks.erase(std::remove_if(m_asks.begin(), m_asks.end(),
                                [now](const Ask& ask) { return now >= ask.due; }),
                 m_asks.end());
}

int64_t SettingsRelay::Deadline() const
{
    int64_t next = -1;
    for (const Ask& ask : m_asks)
    {
        next = next < 0 ? ask.due : std::min(next, ask.due);
    }
    return next;
}

void SettingsRelay::DropClient(uint32_t app)
{
    m_asks.erase(std::remove_if(m_asks.begin(), m_asks.end(),
                                [app](const Ask& ask) { return ask.app == app; }),
                 m_asks.end());
    m_buckets.erase(app);
}

void SettingsRelay::Clear()
{
    m_asks.clear();
}

size_t SettingsRelay::Pending(uint32_t app) const
{
    return static_cast<size_t>(std::count_if(m_asks.begin(), m_asks.end(),
                                             [app](const Ask& ask) { return ask.app == app; }));
}

} // namespace FeatherOS::Desktop
