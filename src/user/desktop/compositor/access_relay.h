#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_ACCESS_RELAY_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_ACCESS_RELAY_H

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <map>
#include <vector>

namespace FeatherOS::Desktop
{

// What the reader's queries and the apps' events are held to (design 2.3, rules 4, 6 and 7): the
// queries waiting for an app, with the server's serial; the replies nobody waits for; the events
// and announcements an app may pass on. Who may ask and what a message holds are the server's
// checks. Pure; time is the loop's milliseconds. Every table is bounded by a constant here and
// by the clients' number, and an app's entries go when it does.
class AccessRelay
{
public:
    static constexpr size_t ReaderPending = 32;
    static constexpr size_t AppPending = 8;
    static constexpr int64_t TimeoutMs = 500;
    static constexpr uint32_t MaxUnmatched = 16;
    static constexpr uint32_t EventsPerWindow = 32;
    static constexpr int64_t EventWindowMs = 20;
    static constexpr uint32_t AnnouncesPerSecond = 4;
    static constexpr size_t ExpiredKept = 64;

    // The reply a query is answered by; an action is answered by Done.
    enum class Reply : uint8_t
    {
        Node,
        Children,
        String,
        Range,
        Done,
    };

    struct Pending
    {
        uint32_t serial;
        uint32_t reader_serial;
        uint32_t app;
        uint32_t surface;
        Reply reply;
        int64_t due;
    };

    enum class Start : uint8_t
    {
        Ok,
        ReaderFull,
        AppFull,
    };

    Start Begin(uint32_t app, uint32_t surface, uint32_t reader_serial, Reply reply, int64_t now,
                uint32_t* serial);
    // The query an app's reply answers: its serial, its surface and its kind of reply must agree.
    // It is forgotten.
    bool Match(uint32_t app, uint32_t surface, uint32_t serial, Reply reply, Pending* out);
    // A reply that answers a query that timed out: true once for each, so an honest slow app is
    // not counted for it. The last ExpiredKept are remembered.
    bool Late(uint32_t app, uint32_t surface, uint32_t serial);
    // Counts a reply nobody waits for; true once the app has sent more than MaxUnmatched in a row
    // (a matched reply resets the count).
    bool Unmatched(uint32_t app);
    void Expire(int64_t now, std::vector<Pending>* expired);
    void DropApp(uint32_t app, std::vector<Pending>* dropped);
    // The reader's end: nothing waits for an answer any more.
    void Clear();
    int64_t Deadline() const;
    size_t Count() const
    {
        return m_pending.size();
    }
    size_t PendingOf(uint32_t app) const;

    enum class Pass : uint8_t
    {
        Send,
        Reset,
        Drop,
    };
    // 32 events in each 20 ms, then one Reset and nothing until the next window.
    Pass Event(uint32_t app, int64_t now);
    bool Announce(uint32_t app, int64_t now);

private:
    struct Rate
    {
        int64_t start = INT64_MIN / 4;
        uint32_t count = 0;
        bool reset_sent = false;
        int64_t announce_start = INT64_MIN / 4;
        uint32_t announces = 0;
    };

    std::deque<Pending> m_pending;
    std::deque<Pending> m_expired;
    std::map<uint32_t, uint32_t> m_unmatched;
    std::map<uint32_t, Rate> m_rates;
    uint32_t m_serial = 0;
};

// The part of a rectangle that lies inside a surface of that size; with none, a rectangle of no
// area at the surface's nearest corner of the clamp.
void ClampToSurface(uint32_t across, uint32_t down, int32_t* x, int32_t* y, int32_t* width,
                    int32_t* height);

} // namespace FeatherOS::Desktop

#endif
