#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SETTINGS_RELAY_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SETTINGS_RELAY_H

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <map>

namespace FeatherOS::Desktop
{

// The asks of the Settings role that the shell has not answered (M44 1.6, D23, I16). Who may ask
// and what the text is are the server's checks; this bounds what is kept: Wire::MaxPendingSettings
// a client, Wire::SettingsPerSecond a client, Wire::SettingAnswerMs for the shell to answer. Pure;
// time is the loop's milliseconds.
class SettingsRelay
{
public:
    struct Ask
    {
        uint32_t app;
        // The compositor's number, which the shell's answer carries back.
        uint32_t relay;
        uint32_t serial;
        int64_t due;
        bool sent;
        Wire::SettingSet body;
    };

    // False when the ask is dropped: over the client's pending or rate.
    bool Accept(uint32_t app, const Wire::SettingSet& set, int64_t now);
    // The oldest ask the shell has not been sent, null when none; valid until the next change.
    const Ask* Unsent() const;
    void MarkSent();
    size_t UnsentCount() const;
    // The ask the number names is forgotten: its client and serial. False when it is not pending
    // (answered, expired, or a change of the shell's own).
    bool Answer(uint32_t relay, uint32_t* app, uint32_t* serial);
    void Expire(int64_t now);
    int64_t Deadline() const;
    void DropClient(uint32_t app);
    void Clear();
    size_t Pending(uint32_t app) const;
    size_t Count() const
    {
        return m_asks.size();
    }
    uint64_t Dropped() const
    {
        return m_dropped;
    }

private:
    struct Bucket
    {
        int64_t tokens;
        int64_t at;
    };

    std::deque<Ask> m_asks;
    std::map<uint32_t, Bucket> m_buckets;
    uint32_t m_next = 1;
    uint64_t m_dropped = 0;
};

} // namespace FeatherOS::Desktop

#endif
