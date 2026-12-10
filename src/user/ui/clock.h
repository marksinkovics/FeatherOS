#ifndef FEATHEROS_USER_UI_CLOCK_H
#define FEATHEROS_USER_UI_CLOCK_H

#include <stdint.h>

namespace FeatherOS::Desktop
{
class Connection;
}

namespace FeatherOS::UI
{

// The time the toolkit's timers, frames and events run on.
class Clock
{
public:
    virtual ~Clock() = default;
    virtual uint64_t NowMs() = 0;
};

// The connection's own clock, the default of a ConnectionHub.
class PeerClock final : public Clock
{
public:
    explicit PeerClock(Desktop::Connection& connection);
    uint64_t NowMs() override;

private:
    Desktop::Connection& m_connection;
};

// The compositor's time (docs/design/compositor-time.md 2): the latest Time heard, which only a
// test build's compositor sends.
class CompositorClock final : public Clock
{
public:
    explicit CompositorClock(Desktop::Connection& connection);
    uint64_t NowMs() override;

private:
    Desktop::Connection& m_connection;
};

} // namespace FeatherOS::UI

#endif
