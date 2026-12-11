#include "user/desktop/compositor/server.h"

#include "user/desktop/wire/encoder.h"

#include <string.h>

#include <algorithm>

// Compositor time on the server's side (docs/design/compositor-time.md 3 and 4): what a client
// has acknowledged, the Time messages, and the Tester's Advance. Round::Pace does the stepping.

namespace FeatherOS::Desktop
{

using Wire::ErrorCode;
using Wire::Opcode;

void Server::SetUiNow(int64_t ui)
{
    m_ui = std::max(m_ui, ui);
    m_pacer.Set(m_ui);
}

void Server::SendTime(Client* client)
{
#if FEATHEROS_TEST_BUILD
    if (client->doomed)
    {
        return;
    }
    Wire::Time body = {};
    body.now_low = static_cast<uint32_t>(static_cast<uint64_t>(m_ui));
    body.now_high = static_cast<uint32_t>(static_cast<uint64_t>(m_ui) >> 32);
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, body, message, sizeof(message));
    if (size == 0 || client->out.size() + size > Wire::MaxQueuedOutput)
    {
        client->doomed = true;
        return;
    }
    client->out.insert(client->out.end(), message, message + size);
    client->tail_start = -1;
    ++client->sent;
    client->heard = m_ui;
#else
    (void)client;
#endif
}

void Server::SendAdvanced(Client* client, const Wire::Advanced& body)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Opcode::Advanced, 0, message, size);
    }
}

#if FEATHEROS_TEST_BUILD

namespace
{

int64_t WakeOf(const Wire::Wait& wait)
{
    if (wait.wake_low == Wire::NoWake && wait.wake_high == Wire::NoWake)
    {
        return -1;
    }
    return static_cast<int64_t>((static_cast<uint64_t>(wait.wake_high) << 32) | wait.wake_low);
}

} // namespace

Server::Fault Server::OnWait(Client* client, const Wire::Wait& wait)
{
    if (!Wire::ValidWait(wait))
    {
        return Failure(ErrorCode::BadMessage, "bad wait");
    }
    client->timed = true;
    client->excluded = false;
    client->acked = wait.received;
    client->wake = WakeOf(wait);
    client->quiet = client->acked == client->sent;
    return Fault();
}

Server::Fault Server::OnAdvance(Client* client, const Wire::Advance& advance)
{
    if (!Wire::ValidAdvance(advance))
    {
        return Failure(ErrorCode::BadMessage, "advance too long");
    }
    // One connection holds the hold; another Tester connection meanwhile is told it is busy.
    if (m_advance.active || (m_pacer.Held() && m_hold_owner != client->id))
    {
        Wire::Advanced busy = {};
        busy.serial = advance.serial;
        busy.status = Wire::AdvanceBusy;
        busy.now_low = static_cast<uint32_t>(static_cast<uint64_t>(m_ui));
        busy.now_high = static_cast<uint32_t>(static_cast<uint64_t>(m_ui) >> 32);
        SendAdvanced(client, busy);
        return Fault();
    }
    if (!m_pacer.Held())
    {
        m_pacer.Hold(m_now);
        m_hold_owner = client->id;
        SetUiNow(m_pacer.Value());
    }
    m_advance = ActiveAdvance();
    m_advance.active = true;
    m_advance.tester = client->id;
    m_advance.serial = advance.serial;
    m_advance.target = m_ui + advance.milliseconds;
    m_advance.stall_since = m_now;
    m_advance.timed_base = m_timed_requests;
    m_advance.injections = m_injector.Queued();
    return Fault();
}

#endif

void Server::AnswerAdvance(uint32_t status, uint32_t flags, const char* app_id)
{
    if (!m_advance.active)
    {
        return;
    }
    Client* tester = FindClient(m_advance.tester);
    if (tester != nullptr)
    {
        Wire::Advanced body = {};
        body.serial = m_advance.serial;
        body.status = status;
        body.flags = flags;
        body.now_low = static_cast<uint32_t>(static_cast<uint64_t>(m_ui));
        body.now_high = static_cast<uint32_t>(static_cast<uint64_t>(m_ui) >> 32);
        if (app_id != nullptr)
        {
            Wire::CopyString(body.app_id, Wire::AppIdLength, app_id);
        }
        SendAdvanced(tester, body);
    }
    m_advance = ActiveAdvance();
}

void Server::ReleaseHold(const Client* client)
{
    if (m_advance.active && m_advance.tester == client->id)
    {
        m_advance = ActiveAdvance();
    }
    if (m_hold_owner == client->id)
    {
        m_hold_owner = 0;
        m_pacer.Release(m_now);
    }
}

bool Server::InQuietSet(const Client* client) const
{
    return client->timed && !client->excluded && client->greeted && !client->doomed &&
           !client->tearing;
}

bool Server::TimedQuiet(const Client* client) const
{
    return InQuietSet(client) && client->quiet && client->acked == client->sent;
}

int64_t Server::NextWake() const
{
    int64_t next = -1;
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (InQuietSet(client) && client->wake > client->heard && (next < 0 || client->wake < next))
        {
            next = client->wake;
        }
    }
    return next;
}

bool Server::TimeReached(int64_t ui)
{
    SetUiNow(ui);
    bool sent = false;
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        if (client->timed && !client->doomed && !client->tearing && client->wake >= 0 &&
            client->wake <= m_ui && client->heard < m_ui)
        {
            SendTime(client);
            sent = true;
        }
    }
    return sent;
}

bool Server::AllQuiet() const
{
    return FirstBusy() == 0;
}

ClientId Server::FirstBusy() const
{
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (InQuietSet(client) && !TimedQuiet(client))
        {
            return client->id;
        }
    }
    return 0;
}

bool Server::ExcludeBusy(char (&app_id)[Wire::AppIdLength])
{
    Client* client = FindClient(FirstBusy());
    if (client == nullptr)
    {
        return false;
    }
    client->excluded = true;
    memcpy(app_id, client->app_id, sizeof(app_id));
    return true;
}

bool Server::WakeOwner(int64_t wake, char (&app_id)[Wire::AppIdLength]) const
{
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (InQuietSet(client) && client->wake == wake && wake > client->heard)
        {
            memcpy(app_id, client->app_id, sizeof(app_id));
            return true;
        }
    }
    return false;
}

bool Server::OutputPending() const
{
    for (const auto& entry : m_clients)
    {
        if (!entry.second->out.empty() && !entry.second->doomed)
        {
            return true;
        }
    }
    return false;
}

bool Server::PendingOwner(char (&app_id)[Wire::AppIdLength]) const
{
    for (const auto& entry : m_clients)
    {
        if (!entry.second->out.empty() && !entry.second->doomed)
        {
            memcpy(app_id, entry.second->app_id, sizeof(app_id));
            return true;
        }
    }
    return false;
}

} // namespace FeatherOS::Desktop
