#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_SOCKETS_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_SOCKETS_H

#include "user/desktop/session/session_server.h"

#include <poll.h>
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace FeatherOS::Desktop::Session
{

// Everything `desktop` opens is at this number or above, close-on-exec, so that no program it
// starts can see one (design 1.2, I4); its spawns act on 0 to 3 only.
constexpr int OwnDescriptorBase = 16;

int MoveToOwnRange(int descriptor);

constexpr size_t MaxAcceptsPerRound = 8;
// One document comes with each frame; a read that brings more is a connection to end.
constexpr size_t MaxRightsPerRead = 4;
constexpr int64_t AcceptPauseMs = 100;

// The descriptors of `feather-session`'s connections, over a SessionServer. Nothing in here
// blocks: every read and write is non-blocking, the listener is accepted from a bounded number of
// times per round, and a listener that fails to accept is left out of the poll set for a while
// instead of spinning the loop.
class SessionSockets
{
public:
    explicit SessionSockets(SessionServer& server);
    SessionSockets(const SessionSockets&) = delete;
    SessionSockets& operator=(const SessionSockets&) = delete;
    ~SessionSockets();

    void Prepare(int listener, int64_t now, std::vector<pollfd>* entries);
    // Call it after every poll, ready or not: it is what closes connections that are late.
    void Dispatch(int listener, const std::vector<pollfd>& entries, int64_t now);
    int64_t NextDeadline() const;

    size_t Count() const;

private:
    void AcceptSome(int listener, int64_t now);
    void Read(int slot, int64_t now);
    void Write(int slot);
    void Sweep(int64_t now);
    void Drop(int slot);

    SessionServer& m_server;
    int m_descriptors[MaxSessionConnections];
    size_t m_base = 0;
    bool m_listener_entry = false;
    int m_prepared[MaxSessionConnections];
    size_t m_prepared_count = 0;
    int64_t m_paused_until = -1;
};

} // namespace FeatherOS::Desktop::Session

#endif
